#include "HttpResponseParser.h"
#include <algorithm>
#include <charconv>
namespace {
// 支持 token 和 quoted-string 形式的 chunk extension；不解释扩展语义。
bool chunkSize(std::string_view line,size_t& n){
    auto p=line.find_first_not_of("0123456789abcdefABCDEF");
    auto digits=line.substr(0,p); if(digits.empty()) return false;
    auto r=std::from_chars(digits.data(),digits.data()+digits.size(),n,16);
    if(r.ec!=std::errc{}||r.ptr!=digits.data()+digits.size()) return false;
    line.remove_prefix(digits.size());
    while(!line.empty()){
        line=http::trim(line); if(line.empty()||line.front()!=';') return false;
        line.remove_prefix(1);line=http::trim(line);
        size_t i=0;while(i<line.size()&&http::token(line.substr(i,1)))++i;
        if(!i)return false;
        line.remove_prefix(i);line=http::trim(line);
        if(!line.empty()&&line.front()=='='){
            line.remove_prefix(1);line=http::trim(line);if(line.empty())return false;
            if(line.front()=='"'){
                line.remove_prefix(1);bool closed=false;
                while(!line.empty()){
                    unsigned char c=line.front();line.remove_prefix(1);
                    if(c=='"'){closed=true;break;}
                    if(c=='\\'){if(line.empty())return false;c=line.front();line.remove_prefix(1);}
                    if((c<32&&c!='\t')||c==127)return false;
                }
                if(!closed)return false;
            }else{size_t j=0;while(j<line.size()&&http::token(line.substr(j,1)))++j;if(!j)return false;line.remove_prefix(j);}
        }
    }
    return true;
}
}
void HttpResponseParser::resetMessage(){streaming_=false;state_=State::StatusLine;statusCode_=0;reason_.clear();version_.clear();headers_.clear();body_.clear();contentLength_.reset();remaining_=headerBytes_=trailerBytes_=chunkCount_=0;}
void HttpResponseParser::reset(){resetMessage();requestMethod_.clear();interimCount_=0;error_=Result::BadResponse;}
void HttpResponseParser::setFixedLengthStreaming(size_t maxBody,std::function<bool()> headersReady,std::function<bool(std::string_view)> bodySink){streamMax_=maxBody;headersReady_=std::move(headersReady);bodySink_=std::move(bodySink);}
void HttpResponseParser::setRequestMethod(const std::string& method){requestMethod_=method;}
HttpResponseParser::Result HttpResponseParser::fail(Result r){state_=State::Error;error_=r;return r;}
bool HttpResponseParser::getHeader(const std::string& key,std::string& value)const{auto k=http::lower(key);for(const auto& h:headers_)if(h.first==k){value=h.second;return true;}return false;}
bool HttpResponseParser::parseStatus(std::string_view line){
    if(line.size()<12||line[8]!=' '||(line.substr(0,8)!="HTTP/1.1"&&line.substr(0,8)!="HTTP/1.0"))return false;
    auto code=line.substr(9,3);size_t n=0;if(!http::decimal(code,n)||n<100||n>599)return false;
    if(line.size()>12&&line[12]!=' ')return false;
    auto reason=line.size()>12?line.substr(13):std::string_view{};if(!http::valueValid(reason))return false;
    version_=line.substr(0,8);statusCode_=static_cast<int>(n);reason_=reason;return true;
}
HttpResponseParser::Result HttpResponseParser::finishHeaders(){
    using R=Result;bool hasTE=false;
    for(const auto& h:headers_){
        if(h.first=="content-length") { size_t n=0;if(contentLength_||!http::decimal(h.second,n))return fail(R::BadResponse);contentLength_=n; }
        if(h.first=="transfer-encoding") { if(hasTE||http::lower(h.second)!="chunked"||version_!="HTTP/1.1")return fail(R::UnsupportedEncoding);hasTE=true; }
    }
    std::unordered_set<std::string> opts;
    if(!http::connectionTokens(headers_,opts)||opts.count("content-length")||opts.count("transfer-encoding")||(hasTE&&contentLength_))return fail(R::BadResponse);
    if(statusCode_==101)return fail(R::UnsupportedEncoding);
    if(statusCode_<200){if(hasTE||contentLength_||++interimCount_>8)return fail(R::BadResponse);resetMessage();return R::NeedMore;}
    if(statusCode_==204){if(hasTE||contentLength_)return fail(R::BadResponse);state_=State::Complete;return R::Complete;}
    if(requestMethod_=="HEAD"||statusCode_==304){state_=State::Complete;return R::Complete;}
    if(hasTE){state_=State::ChunkSize;return R::NeedMore;}
    if(contentLength_){
        // 仅大于原缓冲上限的定长响应进入流式路径；小响应仍可在错误时返回完整 502。
        streaming_=*contentLength_>MAX_BODY && headersReady_ && bodySink_ && streamMax_>=*contentLength_;
        if(*contentLength_>MAX_BODY&&!streaming_)return fail(R::TooLarge);
        remaining_=*contentLength_;state_=remaining_?State::FixedLengthBody:State::Complete;
        if(streaming_&&!headersReady_())return fail(R::BadResponse);
        return remaining_?R::NeedMore:R::Complete;
    }
    state_=State::UntilClose;return R::NeedMore;
}
HttpResponseParser::Result HttpResponseParser::parse(Buffer& b){
    using R=Result;
    while(true){
        if(state_==State::Complete)return R::Complete;
        if(state_==State::Error)return error_;
        if(state_==State::StatusLine||state_==State::Headers||state_==State::ChunkSize||state_==State::ChunkTrailers){
            size_t limit=state_==State::ChunkSize?4096:MAX_HEADER;
            size_t used=state_==State::ChunkTrailers?trailerBytes_:(state_==State::ChunkSize?0:headerBytes_);
            auto p=b.view().find("\r\n");
            if(p==std::string_view::npos)return b.readableBytes()>=limit-used?fail(R::TooLarge):R::NeedMore;
            if(p+2>limit-used)return fail(R::TooLarge);
            std::string line=b.retrieveAsString(p);b.retrieve(2);
            if(state_==State::StatusLine){headerBytes_+=p+2;if(!parseStatus(line))return fail(R::BadResponse);state_=State::Headers;}
            else if(state_==State::Headers){
                headerBytes_+=p+2;
                if(line.empty()){auto result=finishHeaders();if(result!=R::NeedMore)return result;}
                else{std::pair<std::string,std::string> h;if(!http::parseField(line,h))return fail(R::BadResponse);headers_.push_back(std::move(h));}
            }else if(state_==State::ChunkSize){
                size_t n=0;if(++chunkCount_>65536)return fail(R::TooLarge);
                if(!chunkSize(line,n))return fail(R::BadResponse);
                if(n>MAX_BODY-body_.size())return fail(R::TooLarge);
                remaining_=n;state_=n?State::ChunkData:State::ChunkTrailers;
            }else{
                trailerBytes_+=p+2;
                if(line.empty()){state_=State::Complete;return R::Complete;}
                std::pair<std::string,std::string> h;if(!http::parseField(line,h))return fail(R::BadResponse);
                // 本阶段解码后丢弃 trailers；拒绝会改变消息边界或路由的字段。
                if(h.first=="content-length"||h.first=="transfer-encoding"||h.first=="host"||h.first=="connection")return fail(R::BadResponse);
            }
        }else if(state_==State::FixedLengthBody||state_==State::ChunkData){
            auto n=std::min(remaining_,b.readableBytes());
            if(streaming_){if(n&&!bodySink_(std::string_view(b.peek(),n)))return fail(R::BadResponse);}
            else body_.append(b.peek(),n);
            b.retrieve(n);remaining_-=n;
            if(remaining_)return R::NeedMore;
            if(state_==State::FixedLengthBody){state_=State::Complete;return R::Complete;}
            state_=State::ChunkDataCRLF;
        }else if(state_==State::ChunkDataCRLF){
            if(b.readableBytes()<2)return R::NeedMore;
            if(b.view().substr(0,2)!="\r\n")return fail(R::BadResponse);
            b.retrieve(2);state_=State::ChunkSize;
        }else if(state_==State::UntilClose){
            if(b.readableBytes()>MAX_BODY-body_.size())return fail(R::TooLarge);
            body_.append(b.peek(),b.readableBytes());b.retrieveAll();return R::NeedMore;
        }
    }
}
HttpResponseParser::Result HttpResponseParser::onEof(){if(state_==State::UntilClose){state_=State::Complete;return Result::Complete;}if(state_==State::Complete)return Result::Complete;if(state_==State::Error)return error_;return fail(Result::BadResponse);}
