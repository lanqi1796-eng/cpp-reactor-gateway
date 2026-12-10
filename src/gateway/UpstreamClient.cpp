#include "UpstreamClient.h"
#include <cerrno>
#include <stdexcept>
UpstreamClient::UpstreamClient(EventLoop* loop,const sockaddr_in& addr,double connectTimeout):loop_(loop),client_(std::make_shared<TcpClient>(loop,addr,connectTimeout)){}
UpstreamClient::~UpstreamClient(){stop();}
void UpstreamClient::start(std::string request){
    loop_->assertInLoopThread();if(started_||stopped_)throw std::logic_error("UpstreamClient is one-shot");
    started_=true;pendingRequest_=std::move(request);auto weak=weak_from_this();
    client_->setConnectionCallback([weak](const auto& c){if(auto self=weak.lock())self->onConnected(c);});
    client_->setMessageCallback([weak](Connection*,Buffer& b){if(auto self=weak.lock();self&&!self->stopped_&&self->messageCallback_){auto cb=self->messageCallback_;cb(b);}});
    client_->setErrorCallback([weak](int e){if(auto self=weak.lock())self->onError(e);});
    client_->setCloseCallback([weak](Connection*){if(auto self=weak.lock();self&&!self->eof_)self->onError(ECONNRESET);});
    client_->connect();
}
void UpstreamClient::onConnected(const std::shared_ptr<Connection>& conn){
    if(stopped_)return;
    auto weak=weak_from_this();conn->setPeerShutdownCallback([weak](Connection*){if(auto self=weak.lock())self->onPeerShutdown();});
    conn->setWriteCompleteCallback([weak](Connection*){if(auto s=weak.lock();s&&!s->stopped_&&s->writtenCallback_){auto cb=s->writtenCallback_;cb();}});
    // 先入发送队列，后通知事务；trySend 失败可能同步触发关闭回调。
    if(!conn->trySend(pendingRequest_)){onError(EIO);return;}
    pendingRequest_.clear();
    if(!stopped_&&connectedCallback_){auto cb=connectedCallback_;cb();}
}
void UpstreamClient::onPeerShutdown(){if(stopped_||eof_)return;eof_=true;if(eofCallback_){auto cb=eofCallback_;cb();}}
void UpstreamClient::onError(int error){if(stopped_)return;auto cb=errorCallback_;stop();if(cb)cb(error);}
void UpstreamClient::stop(){loop_->assertInLoopThread();if(stopped_)return;stopped_=true;pendingRequest_.clear();client_->stop();}

void UpstreamClient::pauseReading(){if(!stopped_)if(auto c=client_->connection())c->pauseReading();}
void UpstreamClient::resumeReading(){if(!stopped_)if(auto c=client_->connection()){c->resumeReading();c->processBufferedInput();}}
