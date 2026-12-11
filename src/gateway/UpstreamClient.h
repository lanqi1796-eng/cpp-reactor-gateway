#pragma once
#include "TcpClient.h"
class UpstreamClient: public std::enable_shared_from_this<UpstreamClient> {
public:
    using MessageCallback=std::function<void(Buffer&)>;
    using ErrorCallback=std::function<void(int)>;
    using ConnectedCallback=std::function<void()>;
    using EofCallback=std::function<void()>;
    UpstreamClient(EventLoop* loop,const sockaddr_in& addr,double connectTimeout=3.0);
    ~UpstreamClient();
    void start(std::string request);
    void stop();
    void pauseReading();
    void resumeReading();
    void setMessageCallback(MessageCallback cb){messageCallback_=std::move(cb);}
    void setErrorCallback(ErrorCallback cb){errorCallback_=std::move(cb);}
    void setConnectedCallback(ConnectedCallback cb){connectedCallback_=std::move(cb);}
    void setRequestWrittenCallback(ConnectedCallback cb){writtenCallback_=std::move(cb);}
    void setEofCallback(EofCallback cb){eofCallback_=std::move(cb);}
private:
    void onConnected(const std::shared_ptr<Connection>& conn);
    void onError(int error);
    void onPeerShutdown();
    EventLoop* loop_;
    std::shared_ptr<TcpClient> client_;
    std::string pendingRequest_;
    MessageCallback messageCallback_;
    ErrorCallback errorCallback_;
    ConnectedCallback connectedCallback_,writtenCallback_;
    EofCallback eofCallback_;
    bool started_=false,stopped_=false,eof_=false;
};
