#pragma once
#include "UpstreamClient.h"
#include "GovernanceConfig.h"
#include "HttpRequest.h"
#include "HttpResponseParser.h"
class ProxySession: public std::enable_shared_from_this<ProxySession> {
public:
    enum class State { Idle, Connecting, ReceivingResponse, ForwardingResponse, Completed, Failed, Cancelled };
    ProxySession(EventLoop* loop,std::shared_ptr<Connection> downstream,const sockaddr_in& upstreamAddr,double timeoutSeconds=30.0);
    ProxySession(EventLoop* loop,std::shared_ptr<Connection> downstream,const sockaddr_in& upstreamAddr,TimeoutOptions timeouts,BackpressureOptions backpressure={});
    ~ProxySession();
    int status() const {return status_;}
    const std::string& errorReason() const {return errorReason_;}
    size_t responseBytes() const {return responseBytes_;}
    size_t backpressurePauses()const{return pauses_;}
    size_t peakPending()const{return peakPending_;}
    void start(const HttpRequest& request);
    void cancel();
    State state()const{return state_;}
private:
    std::string buildUpstreamRequest(const HttpRequest& request)const;
    void onUpstreamMessage(Buffer& buffer);
    void onUpstreamEof();
    void onUpstreamError(int error);
    void onTimeout();
    void forwardResponse();
    void sendError(int status,const std::string& reason);
    void deliver(std::string response,State outcome);
    void cancelTimer();
    void armPhase(double seconds,const char* reason);
    void cancelPhase();
    void pumpResponse();
    bool startStream();
    bool streamBody(std::string_view bytes);
    void resumeStream();
    void finishStream();
    std::string responseHead(size_t bodySize)const;
    bool streamCommitted_=false,streamPaused_=false;
    size_t pauses_=0,peakPending_=0;
    BackpressureOptions backpressure_;
    bool active()const;
    EventLoop* loop_;
    std::weak_ptr<Connection> downstream_;
    sockaddr_in upstreamAddr_;
    std::shared_ptr<UpstreamClient> upstream_;
    HttpResponseParser parser_;
    State state_=State::Idle;
    TimerId timeoutId_=0;
    TimeoutOptions timeouts_;
    TimerId phaseId_=0;
    bool received_=false;
    int status_=0;
    std::string errorReason_;
    std::string pendingResponse_;
    size_t sentOffset_=0,responseBytes_=0;
    std::string requestMethod_;
};
