#pragma once
#include "Buffer.h"
#include "HttpFields.h"
#include <optional>
#include <functional>
class HttpResponseParser {
public:
    enum class Result { NeedMore, Complete, BadResponse, UnsupportedEncoding, TooLarge };
    enum class State { StatusLine, Headers, FixedLengthBody, ChunkSize, ChunkData, ChunkDataCRLF, ChunkTrailers, UntilClose, Complete, Error };
    static constexpr size_t MAX_BODY=8u*1024*1024;
    static constexpr size_t MAX_HEADER=16u*1024;
    Result parse(Buffer& buffer);
    Result onEof();
    void reset();
    // 仅对大 Content-Length 响应启用：其他消息边界继续使用原解析模式。
    void setFixedLengthStreaming(size_t maxBody,std::function<bool()> headersReady,std::function<bool(std::string_view)> bodySink);
    bool streaming()const{return streaming_;}
    void setRequestMethod(const std::string& method);
    int statusCode() const { return statusCode_; }
    const std::string& reasonPhrase() const { return reason_; }
    const std::string& version() const { return version_; }
    const std::string& body() const { return body_; }
    const http::Headers& headers() const { return headers_; }
    std::optional<size_t> contentLength() const { return contentLength_; }
    State state() const { return state_; }
    bool getHeader(const std::string& key,std::string& value) const;
private:
    Result fail(Result result);
    bool parseStatus(std::string_view line);
    Result finishHeaders();
    void resetMessage();
    State state_=State::StatusLine;
    Result error_=Result::BadResponse;
    int statusCode_=0;
    std::string reason_,version_,requestMethod_,body_;
    http::Headers headers_;
    std::optional<size_t> contentLength_;
    bool streaming_=false;
    size_t streamMax_=0;
    std::function<bool()> headersReady_;
    std::function<bool(std::string_view)> bodySink_;
    size_t remaining_=0,headerBytes_=0,trailerBytes_=0,chunkCount_=0,interimCount_=0;
};
