#include "HttpProxyServer.h"
#include <arpa/inet.h>
#include <sys/signalfd.h>
#include <signal.h>
#include <unistd.h>
#include <charconv>
#include <cmath>
#include <iostream>
#include <string>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <utility>
namespace {
int port(const char* str){int value=0;std::string_view s(str);auto r=std::from_chars(s.data(),s.data()+s.size(),value);if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size()||value<1||value>65535)throw std::invalid_argument("invalid port");return value;}
sockaddr_in address(const char* ip,int p){sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(p);if(::inet_pton(AF_INET,ip,&a.sin_addr)!=1)throw std::invalid_argument("IPv4 required");return a;}
struct FdGuard{int fd;~FdGuard(){if(fd>=0)::close(fd);}};
}
int main(int argc,char** argv){
    try{
        GatewayConfig config;
        if(argc>1 && std::string_view(argv[1])=="--config") {
            if(argc!=3) throw std::invalid_argument("Usage: gateway --config <file>");
            config=GatewayConfig::load(argv[2]);
        } else {
            if(argc>5) throw std::invalid_argument("Usage: gateway [listen_port] [upstream_ipv4] [upstream_port] [timeout_seconds]");
            int lp=argc>1?port(argv[1]):9998,up=argc>3?port(argv[3]):9999;
            double timeout=30.0;
            if(argc>4){size_t n=0;timeout=std::stod(argv[4],&n);if(n!=std::string(argv[4]).size()||!std::isfinite(timeout)||timeout<=0||timeout>3600)throw std::invalid_argument("invalid timeout");}
            config=GatewayConfig::singleUpstream(address("127.0.0.1",lp),address(argc>2?argv[2]:"127.0.0.1",up),timeout);
        }
        sigset_t mask;sigemptyset(&mask);sigaddset(&mask,SIGINT);sigaddset(&mask,SIGTERM);
        if(::sigprocmask(SIG_BLOCK,&mask,nullptr)<0)throw std::system_error(errno,std::generic_category(),"sigprocmask");
        EventLoop loop;
        FdGuard signalFd{::signalfd(-1,&mask,SFD_NONBLOCK|SFD_CLOEXEC)};if(signalFd.fd<0)throw std::system_error(errno,std::generic_category(),"signalfd");
        auto gateway=std::make_shared<HttpProxyServer>(&loop,std::move(config));
        Channel signalChannel(signalFd.fd);signalChannel.setEvents(EPOLLIN);signalChannel.setReadCallback([&]{signalfd_siginfo info{};if(::read(signalFd.fd,&info,sizeof(info))==sizeof(info)){gateway->stop();loop.quit();}});
        if(!loop.addChannel(&signalChannel))throw std::runtime_error("signal registration failed");
        try{gateway->start();loop.loop();}catch(...){gateway->stop();loop.removeChannel(&signalChannel);throw;}
        gateway->stop();loop.removeChannel(&signalChannel);return 0;
    }catch(const std::exception& e){std::cerr<<"gateway: "<<e.what()<<'\n';return 1;}
}
