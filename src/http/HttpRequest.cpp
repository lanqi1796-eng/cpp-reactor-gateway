#include "HttpRequest.h"
#include <unordered_set>
namespace { constexpr size_t MAX_HEADER=16*1024, MAX_BODY=1024*1024; }
void HttpRequest::reset(){ method_.clear();path_.clear();version_.clear();target_.clear();body_.clear();headers_.clear(); }
HttpRequest::ParseResult HttpRequest::parse(const std::string& s,size_t& n){ return parseView(s,n); }
HttpRequest::ParseResult HttpRequest::parseView(std::string_view s,size_t& consumed){
    using R=ParseResult; reset(); consumed=0;
    auto end=s.find("\r\n\r\n");
    if(end==s.npos) return s.size()>=MAX_HEADER?R::HeaderTooLarge:R::NeedMore;
    if(end+4>MAX_HEADER) return R::HeaderTooLarge;
    auto e=s.find("\r\n"); auto line=s.substr(0,e);
    auto p=line.find(' '); if(p==line.npos) return R::BadRequest;
    auto q=line.find(' ',p+1); if(q==line.npos) return R::BadRequest;
    auto m=line.substr(0,p), t=line.substr(p+1,q-p-1), v=line.substr(q+1);
    if(!http::token(m)||t.empty()||t.front()!='/'||(v!="HTTP/1.1"&&v!="HTTP/1.0")) return R::BadRequest;
    for(unsigned char c:t) if(c<=32||c>=127||c=='#') return R::BadRequest;
    method_=m;target_=t;version_=v;path_=t.substr(0,t.find('?'));
    size_t pos=e+2,length=0; bool hasLength=false,hasTE=false,hasHost=false;
    while(pos<end){
        auto next=s.find("\r\n",pos); if(next==s.npos||next>end) return R::BadRequest;
        std::pair<std::string,std::string> h;
        if(!http::parseField(s.substr(pos,next-pos),h)) return R::BadRequest;
        if(h.first=="content-length"){if(hasLength||!http::decimal(h.second,length)) return R::BadRequest;hasLength=true;}
        if(h.first=="transfer-encoding") hasTE=true;
        if(h.first=="host"){if(hasHost||h.second.empty()||h.second.find_first_of(" \t,/@?#")!=std::string::npos) return R::BadRequest;hasHost=true;}
        headers_.push_back(std::move(h));pos=next+2;
    }
    std::unordered_set<std::string> options;
    if(!http::connectionTokens(headers_,options)||options.count("content-length")||options.count("transfer-encoding")||options.count("host")) return R::BadRequest;
    if(version_=="HTTP/1.1"&&!hasHost) return R::BadRequest;
    if(hasTE&&hasLength) return R::BadRequest;
    if(hasTE) return R::UnsupportedTransferEncoding;
    if(length>MAX_BODY) return R::PayloadTooLarge;
    // 不等待 Expect: 100-continue 的正文，避免客户端与网关互相等待。
    std::string expect; if(getHeader("expect",expect)) return R::UnsupportedExpectation;
    if(s.size()-end-4<length) return R::NeedMore;
    body_=s.substr(end+4,length); consumed=end+4+length; return R::Complete;
}
const std::string& HttpRequest::getMethod()const{return method_;}
const std::string& HttpRequest::getPath()const{return path_;}
const std::string& HttpRequest::getTarget()const{return target_;}
const std::string& HttpRequest::getVersion()const{return version_;}
const std::string& HttpRequest::getBody()const{return body_;}
const http::Headers& HttpRequest::headers()const{return headers_;}
bool HttpRequest::getHeader(const std::string& key,std::string& value)const{auto k=http::lower(key);for(const auto& h:headers_)if(h.first==k){value=h.second;return true;}return false;}
bool HttpRequest::shouldKeepAlive()const{std::unordered_set<std::string> options; if(!http::connectionTokens(headers_,options)||options.count("close")) return false;return version_=="HTTP/1.1"||(version_=="HTTP/1.0"&&options.count("keep-alive"));}
