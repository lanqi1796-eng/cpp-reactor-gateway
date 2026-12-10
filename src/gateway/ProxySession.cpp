#include "ProxySession.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <stdexcept>
#include <iostream>
namespace {
std::string errorResponse(int status,const std::string& reason,bool head){
    std::string body=std::to_string(status)+" "+reason+"\n";
    return "HTTP/1.1 "+std::to_string(status)+" "+reason+"\r\nContent-Type: text/plain\r\nContent-Length: "+std::to_string(body.size())+"\r\nConnection: close\r\n\r\n"+(head?"":body);
}
}
ProxySession::ProxySession(EventLoop* loop,std::shared_ptr<Connection> downstream,const sockaddr_in& addr,double timeout):ProxySession(loop,std::move(downstream),addr,TimeoutOptions{3,10,15,timeout,15,5}){}
ProxySession::ProxySession(EventLoop* loop,std::shared_ptr<Connection> downstream,const sockaddr_in& addr,TimeoutOptions timeouts,BackpressureOptions backpressure):backpressure_(backpressure),loop_(loop),downstream_(downstream),upstreamAddr_(addr),timeouts_(timeouts){}
ProxySession::~ProxySession(){cancel();}
bool ProxySession::active()const{return state_==State::Connecting||state_==State::ReceivingResponse;}
std::string ProxySession::buildUpstreamRequest(const HttpRequest& request)const{
    auto hop=http::hopFields(request.headers());
    char ip[INET_ADDRSTRLEN]{};if(!::inet_ntop(AF_INET,&upstreamAddr_.sin_addr,ip,sizeof(ip)))throw std::runtime_error("inet_ntop");
    std::string result=request.getMethod()+" "+request.getTarget()+" HTTP/1.1\r\n";
    result+="Host: "+std::string(ip)+":"+std::to_string(ntohs(upstreamAddr_.sin_port))+"\r\n";
    for(const auto& h:request.headers()){
        if(hop.count(h.first)||h.first=="host"||h.first=="content-length"||h.first=="expect"||h.first=="forwarded"||h.first.rfind("x-forwarded-",0)==0)continue;
        result+=h.first+": "+h.second+"\r\n";
    }
    result+="Via: "+request.getVersion().substr(5)+" reactor-gateway\r\nConnection: close\r\n";
    std::string cl;if(request.getHeader("content-length",cl)||request.getMethod()=="POST"||!request.getBody().empty())result+="Content-Length: "+std::to_string(request.getBody().size())+"\r\n";
    result+="\r\n";result+=request.getBody();return result;
}
void ProxySession::start(const HttpRequest& request){
    loop_->assertInLoopThread();auto self=shared_from_this();if(state_!=State::Idle)throw std::logic_error("session is one-shot");
    state_=State::Connecting;requestMethod_=request.getMethod();parser_.setRequestMethod(requestMethod_);
    auto weak=weak_from_this();
    try{
        if(backpressure_.streamFixedLength)parser_.setFixedLengthStreaming(backpressure_.maxBody,[weak]{if(auto s=weak.lock())return s->startStream();return false;},[weak](std::string_view bytes){if(auto s=weak.lock())return s->streamBody(bytes);return false;});
        auto raw=buildUpstreamRequest(request);
        upstream_=std::make_shared<UpstreamClient>(loop_,upstreamAddr_,timeouts_.connect);
        upstream_->setConnectedCallback([weak]{if(auto s=weak.lock();s&&s->state_==State::Connecting){s->state_=State::ReceivingResponse;s->armPhase(s->timeouts_.requestWrite,"request_write_timeout");}});
        upstream_->setRequestWrittenCallback([weak]{if(auto s=weak.lock();s&&s->active()&&!s->received_)s->armPhase(s->timeouts_.firstByte,"first_byte_timeout");});
        upstream_->setMessageCallback([weak](Buffer& b){if(auto s=weak.lock())s->onUpstreamMessage(b);});
        upstream_->setEofCallback([weak]{if(auto s=weak.lock())s->onUpstreamEof();});
        upstream_->setErrorCallback([weak](int e){if(auto s=weak.lock())s->onUpstreamError(e);});
        timeoutId_=loop_->runAfter(timeouts_.total,[weak]{if(auto s=weak.lock())s->onTimeout();});
        upstream_->start(std::move(raw));
    }catch(const std::exception& e){std::cerr<<"Session start: "<<e.what()<<'\n';if(active())sendError(502,"Bad Gateway");}
}
void ProxySession::onUpstreamMessage(Buffer& b){
    if(!active())return;
    received_=true;armPhase(timeouts_.readIdle,"read_idle_timeout");
    auto r=parser_.parse(b);
    if(r==HttpResponseParser::Result::Complete){if(!b.empty())sendError(502,"Bad Gateway");else if(streamCommitted_)finishStream();else forwardResponse();}
    else if(r!=HttpResponseParser::Result::NeedMore)sendError(502,"Bad Gateway");
}
void ProxySession::onUpstreamEof(){if(!active())return;if(parser_.onEof()==HttpResponseParser::Result::Complete)forwardResponse();else sendError(502,"Bad Gateway");}
void ProxySession::onUpstreamError(int e){if(active()){if(e==ETIMEDOUT){errorReason_="connect_timeout";sendError(504,"Gateway Timeout");}else{errorReason_="upstream_error";sendError(502,"Bad Gateway");}}}
void ProxySession::onTimeout(){if(active()){errorReason_="total_timeout";sendError(504,"Gateway Timeout");}else if(auto c=downstream_.lock()){errorReason_="downstream_write_timeout";c->forceClose();}}
void ProxySession::cancelTimer(){if(timeoutId_){auto id=timeoutId_;timeoutId_=0;loop_->cancelTimer(id);}}
void ProxySession::cancelPhase(){if(phaseId_){auto id=phaseId_;phaseId_=0;loop_->cancelTimer(id);}}
void ProxySession::armPhase(double seconds,const char* reason){cancelPhase();auto weak=weak_from_this();phaseId_=loop_->runAfter(seconds,[weak,reason]{if(auto s=weak.lock();s&&s->active()){s->errorReason_=reason;s->sendError(504,"Gateway Timeout");}});}
std::string ProxySession::responseHead(size_t bodySize)const{
    int status=parser_.statusCode();
    std::string raw="HTTP/1.1 "+std::to_string(status)+" "+parser_.reasonPhrase()+"\r\n";
    auto hop=http::hopFields(parser_.headers());
    for(const auto& h:parser_.headers())if(!hop.count(h.first)&&h.first!="content-length")raw+=h.first+": "+h.second+"\r\n";
    raw+="Via: "+parser_.version().substr(5)+" reactor-gateway\r\nConnection: close\r\n";
    bool noBody=requestMethod_=="HEAD"||status==204||status==304;
    if(status!=204){if(noBody){if(auto n=parser_.contentLength())raw+="Content-Length: "+std::to_string(*n)+"\r\n";}else raw+="Content-Length: "+std::to_string(bodySize)+"\r\n";}
    raw+="\r\n";return raw;
}
void ProxySession::forwardResponse(){
    if(!active())return;
    status_=parser_.statusCode();
    auto raw=responseHead(parser_.body().size());
    if(requestMethod_!="HEAD"&&status_!=204&&status_!=304)raw+=parser_.body();
    deliver(std::move(raw),State::Completed);

}
void ProxySession::sendError(int status,const std::string& reason){if(active()){
    if(errorReason_.empty())errorReason_=reason;
    if(streamCommitted_){state_=State::Failed;cancelTimer();cancelPhase();if(upstream_)upstream_->stop();if(auto c=downstream_.lock())c->forceClose();return;}
    status_=status;deliver(errorResponse(status,reason,requestMethod_=="HEAD"),State::Failed);
}}
void ProxySession::deliver(std::string response,State outcome){
    auto self=shared_from_this();if(!active())return;
    // 先切换状态，stop() 引发的同步回调不再生成第二条响应。
    state_=State::ForwardingResponse;cancelTimer();cancelPhase();if(upstream_)upstream_->stop();
    auto c=downstream_.lock();if(!c||!c->connected()){state_=State::Cancelled;return;}
    state_=outcome;pendingResponse_=std::move(response);responseBytes_=pendingResponse_.size();
    auto weak=weak_from_this();c->setWriteCompleteCallback([weak](Connection*){if(auto s=weak.lock())s->pumpResponse();});
    timeoutId_=loop_->runAfter(timeouts_.downstreamWrite,[weak]{if(auto s=weak.lock())s->onTimeout();});
    pumpResponse();
}
void ProxySession::pumpResponse(){
    auto c=downstream_.lock();if(!c||!c->connected())return;
    // 有界写队列；当前仍为完整响应缓冲模式，不声称上游流式背压。
    constexpr size_t high=1024*1024,chunk=64*1024;
    while(sentOffset_<pendingResponse_.size()&&c->pendingOutputBytes()<high){
        size_t n=std::min({chunk,high-c->pendingOutputBytes(),pendingResponse_.size()-sentOffset_});
        if(!c->trySend(std::string_view(pendingResponse_).substr(sentOffset_,n))){c->forceClose();return;}
        sentOffset_+=n;peakPending_=std::max(peakPending_,c->pendingOutputBytes());
    }
    if(sentOffset_==pendingResponse_.size()){std::string().swap(pendingResponse_);sentOffset_=0;c->setWriteCompleteCallback({});c->shutdownAfterWrite();}
}
void ProxySession::cancel(){loop_->assertInLoopThread();cancelTimer();cancelPhase();if(active()||state_==State::Idle)state_=State::Cancelled;if(upstream_)upstream_->stop();}

bool ProxySession::startStream(){
    auto c=downstream_.lock();if(!active()||!c||!c->connected())return false;
    status_=parser_.statusCode();auto raw=responseHead(*parser_.contentLength());responseBytes_=raw.size()+*parser_.contentLength();
    auto weak=weak_from_this();c->setWriteCompleteCallback([weak](Connection*){if(auto s=weak.lock())s->resumeStream();});
    if(!c->trySend(raw))return false;
    streamCommitted_=true;peakPending_=std::max(peakPending_,c->pendingOutputBytes());return true;
}
bool ProxySession::streamBody(std::string_view bytes){
    auto c=downstream_.lock();if(!active()||!c||!c->connected())return false;
    constexpr size_t high=1024*1024,maxRead=64*1024;
    // Connection 每次最多读 64 KiB；预留下一次读取空间，使队列不超过 1 MiB。
    if(bytes.size()>high-c->pendingOutputBytes()||!c->trySend(bytes))return false;
    peakPending_=std::max(peakPending_,c->pendingOutputBytes());
    if(!streamPaused_&&c->pendingOutputBytes()>=high-maxRead){
        streamPaused_=true;++pauses_;armPhase(timeouts_.downstreamWrite,"downstream_backpressure_timeout");upstream_->pauseReading();
    }
    return active();
}
void ProxySession::resumeStream(){
    if(!active()||!streamPaused_)return;
    streamPaused_=false;armPhase(timeouts_.readIdle,"read_idle_timeout");upstream_->resumeReading();
}
void ProxySession::finishStream(){
    if(!active())return;
    state_=State::Completed;cancelTimer();cancelPhase();if(upstream_)upstream_->stop();
    if(auto c=downstream_.lock();c&&c->connected()){
        c->setWriteCompleteCallback({});auto weak=weak_from_this();timeoutId_=loop_->runAfter(timeouts_.downstreamWrite,[weak]{if(auto s=weak.lock())s->onTimeout();});c->shutdownAfterWrite();
    }
}
