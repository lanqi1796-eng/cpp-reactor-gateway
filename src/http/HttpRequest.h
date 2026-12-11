#pragma once
#include "HttpFields.h"
#include <string>
class HttpRequest {
public:
    enum class ParseResult { NeedMore,Complete,BadRequest,PayloadTooLarge,HeaderTooLarge,UnsupportedTransferEncoding,UnsupportedExpectation };
    ParseResult parse(const std::string& message,size_t& consumed);
    ParseResult parseView(std::string_view message,size_t& consumed);
    void reset();
    const std::string& getMethod() const;
    const std::string& getPath() const;
    const std::string& getVersion() const;
    const std::string& getTarget() const;
    const std::string& getBody() const;
    const http::Headers& headers() const;
    bool getHeader(const std::string& key,std::string& value) const;
    bool shouldKeepAlive() const;
private:
    std::string method_,path_,version_,target_,body_;
    http::Headers headers_;
};
