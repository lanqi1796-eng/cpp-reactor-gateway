#include "Channel.h"
#include <utility>

Channel::Channel(int fd) : fd_(fd) {}
int Channel::getFd() const { return fd_; }
uint32_t Channel::getEvents() const { return events_; }
void Channel::setEvents(uint32_t events) { events_ = events; }
void Channel::setRevents(uint32_t events) { revents_ = events; }
void Channel::setReadCallback(std::function<void()> cb) { readCallback_ = std::move(cb); }
void Channel::setWriteCallback(std::function<void()> cb) { writeCallback_ = std::move(cb); }
void Channel::setErrorCallback(std::function<void()> cb) { errorCallback_ = std::move(cb); }
void Channel::setCloseCallback(std::function<void()> cb) { closeCallback_ = std::move(cb); }
void Channel::enableWriting() { events_ |= EPOLLOUT; }
void Channel::disableWriting() { events_ &= ~EPOLLOUT; }
bool Channel::isWriting() const { return (events_ & EPOLLOUT) != 0; }
void Channel::tie(const std::shared_ptr<void>& owner) { owner_ = owner; tied_ = true; }

void Channel::handleEvent()
{
    std::shared_ptr<void> guard;
    if (tied_)
    {
        guard = owner_.lock();
        if (!guard) return;
    }
    if (events_ == 0) return;
    if (revents_ & EPOLLERR)
    {
        if (errorCallback_) errorCallback_();
        return;
    }
    // 优先读完已有数据；RDHUP 表示对端关闭写方向。
    if ((events_ & EPOLLIN) &&
        (revents_ & (EPOLLIN | EPOLLRDHUP | EPOLLHUP)))
    {
        if (readCallback_) readCallback_();
    }
    else if (revents_ & EPOLLHUP)
    {
        if (closeCallback_) closeCallback_();
        return;
    }
    // 读回调可能已关闭连接或撤销写事件。
    if ((events_ & EPOLLOUT) && (revents_ & EPOLLOUT))
    {
        if (writeCallback_) writeCallback_();
    }
}