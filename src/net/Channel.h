#pragma once
#include <functional>
#include <cstdint>
#include <memory>
#include <sys/epoll.h>

class Channel
{
public:
    explicit Channel(int fd);
    int getFd() const;
    uint32_t getEvents() const;
    void setEvents(uint32_t events);
    void setRevents(uint32_t events);
    void setReadCallback(std::function<void()> cb);
    void setWriteCallback(std::function<void()> cb);
    void setErrorCallback(std::function<void()> cb);
    void setCloseCallback(std::function<void()> cb);
    void handleEvent();
    void enableWriting();
    void disableWriting();
    bool isWriting() const;
    void tie(const std::shared_ptr<void>& owner);
private:
    int fd_;
    uint32_t events_ = 0;
    uint32_t revents_ = 0;
    std::function<void()> readCallback_, writeCallback_, errorCallback_, closeCallback_;
    std::weak_ptr<void> owner_;
    bool tied_ = false;
};