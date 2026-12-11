#include "MetricsServer.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <cerrno>
#include <stdexcept>
#include <system_error>
namespace{struct Guard{int fd;~Guard(){if(fd>=0)::close(fd);}};void check(int rc,const char* msg){if(rc<0)throw std::system_error(errno,std::generic_category(),msg);}}
void MetricsServer::start(){
    if(fd_>=0)return;
    Guard g{::socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0)};check(g.fd,"metrics socket");int yes=1;check(::setsockopt(g.fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes)),"metrics reuseaddr");sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port_);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);check(::bind(g.fd,reinterpret_cast<sockaddr*>(&a),sizeof(a)),"metrics bind");check(::listen(g.fd,16),"metrics listen");
    auto ch=std::make_shared<Channel>(g.fd);auto weak=weak_from_this();ch->tie(shared_from_this());ch->setEvents(EPOLLIN);ch->setReadCallback([weak]{if(auto s=weak.lock())s->acceptClients();});ch->setErrorCallback([weak]{if(auto s=weak.lock())s->stop();});if(!loop_->addChannel(ch.get()))throw std::runtime_error("metrics register");channel_=std::move(ch);fd_=g.fd;g.fd=-1;
}
void MetricsServer::acceptClients(){
    for(int i=0;i<16&&fd_>=0;++i){Guard g{::accept4(fd_,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC)};if(g.fd<0){if(errno==EINTR)continue;return;}if(clients_.size()>=16||next_==0)continue;
        auto c=std::make_shared<Connection>(loop_,g.fd);g.fd=-1;auto id=next_++;auto weak=weak_from_this();
        c->setMessageCallback([weak,id](Connection*,Buffer& b){if(auto s=weak.lock())s->onMessage(id,b);});c->setCloseCallback([weak,id](Connection*){if(auto s=weak.lock())s->closeClient(id);});clients_.emplace(id,Client{c,0,false});
        if(!c->establish()){c->forceClose();continue;}clients_.at(id).timer=loop_->runAfter(3,[weak,id]{if(auto s=weak.lock()){auto it=s->clients_.find(id);if(it!=s->clients_.end()){auto conn=it->second.conn;conn->forceClose();}}});
    }
}
void MetricsServer::onMessage(uint64_t id,Buffer& b){
    auto it=clients_.find(id);if(it==clients_.end()||it->second.sent)return;auto c=it->second.conn;
    if(b.readableBytes()>8192){c->forceClose();return;}auto v=b.view();if(v.find("\r\n\r\n")==v.npos)return;
    bool ok=v.rfind("GET /metrics HTTP/1.1\r\n",0)==0||v.rfind("GET /metrics HTTP/1.0\r\n",0)==0;it->second.sent=true;b.retrieveAll();std::string body=ok?render_():"Not Found\n";
    std::string raw=std::string(ok?"HTTP/1.1 200 OK":"HTTP/1.1 404 Not Found")+"\r\nContent-Type: text/plain; version=0.0.4\r\nConnection: close\r\nContent-Length: "+std::to_string(body.size())+"\r\n\r\n"+body;
    if(c->trySend(raw))c->shutdownAfterWrite();else c->forceClose();
}
void MetricsServer::closeClient(uint64_t id){auto it=clients_.find(id);if(it==clients_.end())return;auto c=std::move(it->second);clients_.erase(it);if(c.timer)loop_->cancelTimer(c.timer);}
void MetricsServer::stop(){if(channel_){loop_->removeChannel(channel_.get());auto ch=std::move(channel_);loop_->queueInLoop([ch]{});}if(fd_>=0){::close(fd_);fd_=-1;}while(!clients_.empty()){auto it=clients_.begin();auto c=it->second.conn;if(it->second.timer)loop_->cancelTimer(it->second.timer);clients_.erase(it);c->forceClose();}}
