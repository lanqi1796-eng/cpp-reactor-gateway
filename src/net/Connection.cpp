#include "Connection.h"
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <utility>
#include <algorithm>
#include <stdexcept>

Connection::Connection(EventLoop* loop, int fd)
    : loop_(loop), fd_(fd), channel_(fd)
{
    channel_.setEvents(EPOLLIN | EPOLLRDHUP);
    channel_.setReadCallback([this] { handleRead(); });
    channel_.setWriteCallback([this] { handleWrite(); });
    channel_.setErrorCallback([this] { handleClose(); });
    channel_.setCloseCallback([this] { handleClose(); });
}
Connection::~Connection()
{
    // 正常路径先 forceClose；异常创建路径也必须归还 fd。
    if (!closed_)
    {
        if (established_) { loop_->assertInLoopThread(); loop_->removeChannel(&channel_); }
        ::close(fd_);
    }
}
int Connection::getFd() const { return fd_; }
EventLoop* Connection::getLoop() const { return loop_; }
bool Connection::connected() const { return established_ && !closed_; }
Buffer& Connection::inputBuffer() { return inputBuffer_; }
size_t Connection::pendingOutputBytes() const { return outputBuffer_.readableBytes(); }
void Connection::setMessageCallback(MessageCallback cb) { messageCallback_ = std::move(cb); }
void Connection::setCloseCallback(CloseCallback cb) { closeCallback_ = std::move(cb); }
void Connection::setHighWaterMarkCallback(HighWaterMarkCallback cb, size_t mark)
{
    if (mark == 0) throw std::invalid_argument("zero high water mark");
    highWaterMarkCallback_ = std::move(cb); highWaterMark_ = mark;
}
void Connection::setWriteCompleteCallback(WriteCompleteCallback cb) { writeCompleteCallback_ = std::move(cb); }
void Connection::setPeerShutdownCallback(PeerShutdownCallback cb) { peerShutdownCallback_ = std::move(cb); }

bool Connection::establish()
{
    loop_->assertInLoopThread();
    if (closed_) return false;
    if (established_) return true;
    channel_.tie(shared_from_this());
    established_ = loop_->addChannel(&channel_);
    return established_;
}
bool Connection::updateEvents()
{
    if (!connected()) return false;
    if (loop_->updateChannel(&channel_)) return true;
    handleClose(); return false;
}
void Connection::send(const std::string& data)
{
    if (!trySend(data) && connected()) forceClose();
}
bool Connection::trySend(std::string_view data)
{
    loop_->assertInLoopThread();
    if (!connected() || closeAfterWrite_ || writeShutdownRequested_) return false;
    if (data.empty()) return true;
    size_t oldSize = outputBuffer_.readableBytes();
    if (oldSize > MAX_OUTPUT || data.size() > MAX_OUTPUT - oldSize) return false;
    // Fast path: when nothing is queued, try writing directly to the nonblocking socket.
    // On partial write/EAGAIN, enqueue only the unsent suffix; ordering and watermarks
    // still describe the actual application output queue. Completion stays deferred.
    if (oldSize == 0 && !channel_.isWriting())
    {
        ssize_t n;
        do { n = ::send(fd_, data.data(), data.size(), MSG_NOSIGNAL); }
        while (n < 0 && errno == EINTR);
        if (n > 0)
        {
            data.remove_prefix(static_cast<size_t>(n));
            if (data.empty()) { finishWrite(); return true; }
        }
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
        { handleClose(); return false; }
    }
    outputBuffer_.append(data);
    if (!channel_.isWriting())
    {
        channel_.enableWriting();
        if (!updateEvents()) return false;
    }
    size_t newSize = outputBuffer_.readableBytes();
    if (highWaterMarkCallback_ && oldSize < highWaterMark_ && newSize >= highWaterMark_)
    {
        auto self = shared_from_this();
        loop_->queueInLoop([self, newSize] {
            if (self->connected() && self->highWaterMarkCallback_)
            {
                auto cb = self->highWaterMarkCallback_;
                cb(self.get(), newSize);
            }
        });
    }
    return true;
}
void Connection::handleRead()
{
    if (!connected() || peerEof_ || !(channel_.getEvents() & EPOLLIN)) return;
    size_t used = inputBuffer_.readableBytes();
    if (used >= MAX_INPUT) { handleClose(); return; }
    int savedErrno = 0;
    ssize_t n = inputBuffer_.readFd(fd_, &savedErrno, std::min<size_t>(65536, MAX_INPUT - used));
    if (n > 0)
    {
        // readFd 已经写入 Buffer，无须再次 append。
        if (messageCallback_) { auto cb = messageCallback_; cb(this, inputBuffer_); }
        return;
    }
    if (n == 0)
    {
        peerEof_ = true;
        pauseReading();
        if (!connected()) return;
        if (peerShutdownCallback_) { auto cb = peerShutdownCallback_; cb(this); }
        else shutdownAfterWrite();
        return;
    }
    if (savedErrno == EAGAIN || savedErrno == EWOULDBLOCK) return;
    errno = savedErrno; std::perror("readFd"); handleClose();
}
void Connection::handleWrite()
{
    if (!connected()) return;
    if (outputBuffer_.empty()) { finishWrite(); return; }
    ssize_t n;
    do { n = ::send(fd_, outputBuffer_.peek(), outputBuffer_.readableBytes(), MSG_NOSIGNAL); }
    while (n < 0 && errno == EINTR);
    if (n > 0) outputBuffer_.retrieve(static_cast<size_t>(n));
    else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    else { handleClose(); return; }
    if (outputBuffer_.empty()) finishWrite();
}
void Connection::finishWrite()
{
    if (!connected()) return;
    if (channel_.isWriting()) { channel_.disableWriting(); if (!updateEvents()) return; }
    if (closeAfterWrite_) { drainedClose_=true; handleClose(); return; }
    if (writeShutdownRequested_) shutdownWriteNow();
    if (connected() && writeCompleteCallback_)
    {
        auto self = shared_from_this();
        loop_->queueInLoop([self] {
            if (self->connected() && self->outputBuffer_.empty() && self->writeCompleteCallback_)
            { auto cb = self->writeCompleteCallback_; cb(self.get()); }
        });
    }
}
void Connection::shutdownAfterWrite()
{
    loop_->assertInLoopThread();
    if (!connected()) return;
    closeAfterWrite_ = true;
    pauseReading();
    if (connected() && outputBuffer_.empty()) { drainedClose_=true; handleClose(); }
}
void Connection::shutdownWrite()
{
    loop_->assertInLoopThread();
    if (!connected() || writeShutdownRequested_) return;
    writeShutdownRequested_ = true;
    if (outputBuffer_.empty()) shutdownWriteNow();
}
void Connection::shutdownWriteNow()
{
    if (!connected() || writeShutdown_) return;
    int rc;
    do { rc = ::shutdown(fd_, SHUT_WR); } while (rc < 0 && errno == EINTR);
    if (rc < 0) { handleClose(); return; }
    writeShutdown_ = true;
}
void Connection::closeConnection() { forceClose(); }
void Connection::forceClose() { loop_->assertInLoopThread(); handleClose(); }
void Connection::handleClose()
{
    if (closed_) return;
    auto guard = weak_from_this().lock();
    closed_ = true;
    channel_.setEvents(0);
    if (established_) loop_->removeChannel(&channel_);
    established_ = false;
    ::close(fd_);
    // getFd() 仍返回旧 fd，供原有 connections 容器删除对应项。
    if (closeCallback_) { auto cb = closeCallback_; cb(this); }
}
void Connection::pauseReading()
{
    loop_->assertInLoopThread();
    if (!connected()) return;
    uint32_t events = channel_.getEvents();
    uint32_t next = events & ~(EPOLLIN | EPOLLRDHUP);
    if (next != events) { channel_.setEvents(next); updateEvents(); }
}
void Connection::resumeReading()
{
    loop_->assertInLoopThread();
    if (!connected() || peerEof_ || closeAfterWrite_) return;
    uint32_t events = channel_.getEvents();
    uint32_t next = events | EPOLLIN | EPOLLRDHUP;
    if (next != events) { channel_.setEvents(next); updateEvents(); }
}
void Connection::processBufferedInput()
{
    loop_->assertInLoopThread();
    if (connected() && !closeAfterWrite_ && (channel_.getEvents() & EPOLLIN) && !inputBuffer_.empty() && messageCallback_)
    { auto guard = shared_from_this(); auto cb = messageCallback_; cb(this, inputBuffer_); }
}
void Connection::consumeInput(size_t len) { inputBuffer_.retrieve(len); }
