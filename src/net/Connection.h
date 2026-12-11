#pragma once
#include "EventLoop.h"
#include "Channel.h"
#include "Buffer.h"
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class Connection : public std::enable_shared_from_this<Connection>
{
public:
    using MessageCallback = std::function<void(Connection*, Buffer&)>;
    using CloseCallback = std::function<void(Connection*)>;
    using HighWaterMarkCallback = std::function<void(Connection*, size_t)>;
    using WriteCompleteCallback = std::function<void(Connection*)>;
    using PeerShutdownCallback = std::function<void(Connection*)>;
    Connection(EventLoop* loop, int fd);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    bool establish();
    int getFd() const;
    EventLoop* getLoop() const;
    bool connected() const;
    bool drainedClose() const {return drainedClose_;}
    Buffer& inputBuffer();
    size_t pendingOutputBytes() const;
    void setMessageCallback(MessageCallback cb);
    void setCloseCallback(CloseCallback cb);
    void setHighWaterMarkCallback(HighWaterMarkCallback cb, size_t mark);
    void setWriteCompleteCallback(WriteCompleteCallback cb);
    void setPeerShutdownCallback(PeerShutdownCallback cb);
    void consumeInput(size_t len);
    void send(const std::string& data);
    bool trySend(std::string_view data);
    void shutdownAfterWrite();
    void shutdownWrite();
    void forceClose();
    void closeConnection();
    void pauseReading();
    void resumeReading();
    void processBufferedInput();
private:
    void handleRead();
    void handleWrite();
    void handleClose();
    void finishWrite();
    void shutdownWriteNow();
    bool updateEvents();
    EventLoop* loop_;
    int fd_;
    Channel channel_;
    Buffer inputBuffer_, outputBuffer_;
    MessageCallback messageCallback_;
    CloseCallback closeCallback_;
    HighWaterMarkCallback highWaterMarkCallback_;
    WriteCompleteCallback writeCompleteCallback_;
    PeerShutdownCallback peerShutdownCallback_;
    size_t highWaterMark_ = 1024 * 1024;
    // 保留原服务器 32 MiB 静态文件测试空间；Tunnel 自身限制为 1 MiB。
    static constexpr size_t MAX_OUTPUT = 64u * 1024 * 1024;
    static constexpr size_t MAX_INPUT = 2u * 1024 * 1024;
    bool established_ = false;
    bool closed_ = false;
    bool drainedClose_ = false;
    bool closeAfterWrite_ = false;
    bool peerEof_ = false;
    bool writeShutdownRequested_ = false;
    bool writeShutdown_ = false;
};
