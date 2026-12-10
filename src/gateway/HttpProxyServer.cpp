#include "HttpProxyServer.h"
#include <algorithm>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <iostream>
#include <cstdio>
#include <utility>
namespace {
struct FdGuard { int fd; ~FdGuard(){if(fd>=0)::close(fd);} int release(){return std::exchange(fd,-1);} };
void check(int rc,const char* msg){if(rc<0)throw std::system_error(errno,std::generic_category(),msg);}
}
HttpProxyServer::HttpProxyServer(EventLoop* loop,const sockaddr_in& listenAddr,const sockaddr_in& upstreamAddr,double timeout):HttpProxyServer(loop,GatewayConfig::singleUpstream(listenAddr,upstreamAddr,timeout)){}
HttpProxyServer::HttpProxyServer(EventLoop* loop,GatewayConfig config)
    :loop_(loop),listenAddr_(config.listenAddr),routeTable_(std::move(config.routeTable)),
     clusters_(std::move(config.clusters)),governance_(std::move(config.governance)),limiter_(governance_.rate){}
HttpProxyServer::~HttpProxyServer(){stop();}
void HttpProxyServer::start(){
    loop_->assertInLoopThread();if(listenFd_>=0)return;
    auto self=shared_from_this();auto weak=weak_from_this();
    FdGuard fd{::socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,IPPROTO_TCP)};check(fd.fd,"socket");
    int opt=1;check(::setsockopt(fd.fd,SOL_SOCKET,SO_REUSEADDR,&opt,sizeof(opt)),"setsockopt");
    check(::bind(fd.fd,reinterpret_cast<const sockaddr*>(&listenAddr_),sizeof(listenAddr_)),"bind");check(::listen(fd.fd,SOMAXCONN),"listen");
    auto ch=std::make_shared<Channel>(fd.fd);ch->tie(self);ch->setEvents(EPOLLIN);
    ch->setReadCallback([weak]{if(auto s=weak.lock())s->acceptConnections();});
    ch->setErrorCallback([weak]{if(auto s=weak.lock()){s->stop();s->loop_->quit();}});
    ch->setCloseCallback([weak]{if(auto s=weak.lock()){s->stop();s->loop_->quit();}});
    if(!loop_->addChannel(ch.get()))throw std::runtime_error("listen registration failed");
    listenFd_=fd.release();listenChannel_=std::move(ch);
    if(governance_.accessLog){logger_.open(governance_.logPath);logTimer_=loop_->runEvery(1,[weak]{if(auto s=weak.lock())s->logger_.flush();});}
    if(governance_.health.enabled){health_=std::make_shared<HealthChecker>(loop_,clusters_,governance_.health);health_->start();}
    if(governance_.metrics){metricsServer_=std::make_shared<MetricsServer>(loop_,governance_.metricsPort,[weak]{if(auto s=weak.lock())return s->renderMetrics();return std::string{};});metricsServer_->start();}
    std::cout<<"HTTP gateway listening on "<<ntohs(listenAddr_.sin_port)<<", clusters "<<clusters_.size()<<std::endl;
}
void HttpProxyServer::acceptConnections(){
    for(int i=0;i<64&&listenFd_>=0;++i){
        int fd=::accept4(listenFd_,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC);
        if(fd<0){if(errno==EINTR||errno==ECONNABORTED||errno==EPROTO)continue;if(errno!=EAGAIN&&errno!=EWOULDBLOCK){std::perror("accept4");stop();loop_->quit();}return;}
        try{addClient(fd);}catch(const std::exception& e){std::cerr<<"accept client: "<<e.what()<<'\n';}
    }
}
void HttpProxyServer::addClient(int fd){
    FdGuard guard{fd};
    if(clients_.size()>=governance_.maxClients||nextId_==0){++metrics_.connectionRejected;return;}
    auto conn=std::make_shared<Connection>(loop_,fd);guard.release();auto id=nextId_++;auto weak=weak_from_this();
    conn->setMessageCallback([weak,id](Connection*,Buffer& b){if(auto s=weak.lock())s->onMessage(id,b);});
    conn->setPeerShutdownCallback([weak,id](Connection*){if(auto s=weak.lock())s->onPeerEof(id);});
    conn->setCloseCallback([weak,id](Connection*){if(auto s=weak.lock())s->onClose(id);});
    Client client;client.conn=conn;client.access.id=id;clients_.emplace(id,std::move(client));
    try{
        if(!conn->establish()){conn->forceClose();return;}
        clients_.at(id).timer=loop_->runAfter(10.0,[weak,id]{if(auto s=weak.lock())s->sendError(id,408,"Request Timeout");});
    }catch(...){conn->forceClose();throw;}
}
void HttpProxyServer::cancelTimer(Client& c){if(c.timer){auto id=c.timer;c.timer=0;loop_->cancelTimer(id);}}
void HttpProxyServer::onMessage(uint64_t id,Buffer& buffer){
    auto it=clients_.find(id);if(it==clients_.end())return;
    auto& client=it->second;
    // 每条下游连接仅处理第一条请求；后续字节不进入下一次代理。
    if(client.responding||client.session){buffer.retrieveAll();return;}
    HttpRequest request;size_t consumed=0;auto r=request.parseView(buffer.view(),consumed);
    using R=HttpRequest::ParseResult;
    if(r==R::NeedMore)return;
    client.counted=true;++metrics_.requests;
    client.access.method=request.getMethod();client.access.path=request.getPath();
    bool head=request.getMethod()=="HEAD";
    if(r!=R::Complete){
        int status=400;std::string reason="Bad Request";
        if(r==R::PayloadTooLarge){status=413;reason="Content Too Large";}
        else if(r==R::HeaderTooLarge){status=431;reason="Request Header Fields Too Large";}
        else if(r==R::UnsupportedTransferEncoding){status=501;reason="Not Implemented";}
        else if(r==R::UnsupportedExpectation){status=417;reason="Expectation Failed";}
        sendError(id,status,reason,head);return;
    }
    if(request.getMethod()!="GET"&&request.getMethod()!="POST"&&!head){sendError(id,405,"Method Not Allowed");return;}
    std::string upgrade;if(request.getHeader("upgrade",upgrade)){sendError(id,501,"Not Implemented",head);return;}
    // 第三阶段：先匹配服务，再从该服务选择一个可用后端。
    if(!RouteTable::validPath(request.getPath())){sendError(id,400,"Bad Request",head);return;}
    auto route=routeTable_.match(request.getPath());
    if(!route){sendError(id,404,"Not Found",head);return;}
    client.access.cluster=route->clusterName;
    if(!limiter_.allow()){sendError(id,429,"Too Many Requests",head);return;}
    auto cluster=clusters_.find(route->clusterName);
    if(cluster==clusters_.end()){sendError(id,500,"Internal Server Error",head);return;}
    auto endpoint=cluster->second.selectEndpoint();
    if(!endpoint){sendError(id,503,"Service Unavailable",head);return;}
    // 保留原始 Target（含 query），不进行路径重写。
    client.access.upstream=endpoint->ip+":"+std::to_string(endpoint->port);
    buffer.retrieveAll();cancelTimer(client);
    auto session=std::make_shared<ProxySession>(loop_,client.conn,endpoint->address,governance_.timeouts,governance_.backpressure);client.session=session;
    session->start(request);
}
void HttpProxyServer::onPeerEof(uint64_t id){
    auto it=clients_.find(id);if(it==clients_.end())return;
    // FIN 可能只是客户端 shutdown(SHUT_WR)，仍应允许返回当前响应。
    if(it->second.session||it->second.responding)return;
    auto conn=it->second.conn;
    if(conn->inputBuffer().empty())conn->forceClose();else sendError(id,400,"Bad Request");
}
void HttpProxyServer::sendError(uint64_t id,int status,const std::string& reason,bool head){
    auto it=clients_.find(id);if(it==clients_.end()||it->second.session||it->second.responding)return;
    auto& client=it->second;client.responding=true;if(!client.counted){client.counted=true;++metrics_.requests;}client.access.status=status;client.access.error=reason;cancelTimer(client);auto conn=client.conn;
    std::string body=std::to_string(status)+" "+reason+"\n";
    std::string raw="HTTP/1.1 "+std::to_string(status)+" "+reason+"\r\nContent-Type: text/plain\r\nContent-Length: "+std::to_string(body.size())+"\r\nConnection: close\r\n";
    if(status==405)raw+="Allow: GET, POST, HEAD\r\n";
    raw+="\r\n";if(!head)raw+=body;
    client.access.responseBytes=raw.size();
    if(!conn->trySend(raw)){conn->forceClose();return;}
    auto weak=weak_from_this();client.timer=loop_->runAfter(governance_.timeouts.downstreamWrite,[weak,id]{if(auto s=weak.lock()){auto i=s->clients_.find(id);if(i!=s->clients_.end()){auto c=i->second.conn;c->forceClose();}}});
    conn->shutdownAfterWrite();
}
void HttpProxyServer::onClose(uint64_t id){
    auto it=clients_.find(id);if(it==clients_.end())return;
    auto client=std::move(it->second);clients_.erase(it);cancelTimer(client);record(client);if(client.session)client.session->cancel();
}
void HttpProxyServer::record(Client& client){
    if(!client.counted)return;
    auto& e=client.access;e.drained=client.conn->drainedClose();e.seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-client.start).count();
    if(client.session){e.status=client.session->status();e.error=client.session->errorReason();e.responseBytes=client.session->responseBytes();metrics_.backpressurePauses+=client.session->backpressurePauses();metrics_.peakPending=std::max(metrics_.peakPending,client.session->peakPending());}
    if(!e.drained&&e.error.empty())e.error="downstream_aborted";
    metrics_.record(e.status,e.drained,e.seconds);if(governance_.accessLog)logger_.record(e);client.counted=false;
}
std::string HttpProxyServer::renderMetrics()const{size_t sessions=0;for(const auto& item:clients_)if(item.second.session)++sessions;return metrics_.render(clients_.size(),sessions,clusters_);}
void HttpProxyServer::stop(){
    loop_->assertInLoopThread();
    if(health_){health_->stop();health_.reset();}if(metricsServer_){metricsServer_->stop();metricsServer_.reset();}if(logTimer_){loop_->cancelTimer(logTimer_);logTimer_=0;}
    if(listenChannel_){listenChannel_->setEvents(0);loop_->removeChannel(listenChannel_.get());auto retired=std::move(listenChannel_);loop_->queueInLoop([retired]{});}
    if(listenFd_>=0){::close(listenFd_);listenFd_=-1;}
    decltype(clients_) clients;clients.swap(clients_);
    for(auto& entry:clients){auto& c=entry.second;cancelTimer(c);if(c.session)c.session->cancel();c.conn->forceClose();record(c);}
    logger_.flush();
}
