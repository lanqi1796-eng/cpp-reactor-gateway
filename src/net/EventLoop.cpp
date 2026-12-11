#include "EventLoop.h"
#include <sys/eventfd.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <system_error>
#include <utility>

EventLoop::EventLoop()
{
    epollfd = ::epoll_create1(EPOLL_CLOEXEC);
    if (epollfd < 0) throw std::system_error(errno, std::generic_category(), "epoll_create1");
    try
    {
        wakeupFd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (wakeupFd_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
        wakeupChannel_ = std::make_unique<Channel>(wakeupFd_);
        wakeupChannel_->setEvents(EPOLLIN);
        wakeupChannel_->setReadCallback([this] { handleWakeup(); });
        if (!addChannel(wakeupChannel_.get())) throw std::runtime_error("register eventfd failed");
        timerQueue_ = std::make_unique<TimerQueue>(this);
    }
    catch (...)
    {
        if (wakeupFd_ >= 0) ::close(wakeupFd_);
        ::close(epollfd);
        throw;
    }
}

EventLoop::~EventLoop()
{
    assertInLoopThread();
    // 调用方须先停止所有连接及跨线程提交者。释放延迟销毁对象时 timerQueue 仍有效。
    while (!pendingTasks_.empty())
    {
        std::vector<std::function<void()>> pending;
        pending.swap(pendingTasks_);
        pending.clear();
    }
    timerQueue_.reset();
    if (wakeupChannel_) removeChannel(wakeupChannel_.get());
    wakeupChannel_.reset();
    if (wakeupFd_ >= 0) ::close(wakeupFd_);
    if (epollfd >= 0) ::close(epollfd);
}

bool EventLoop::isInLoopThread() const { return threadId_ == std::this_thread::get_id(); }
void EventLoop::assertInLoopThread() const
{
    if (!isInLoopThread()) { std::fputs("EventLoop thread mismatch\n", stderr); std::abort(); }
}
void EventLoop::runInLoop(std::function<void()> task)
{
    if (!task) return;
    if (isInLoopThread()) task(); else queueInLoop(std::move(task));
}
void EventLoop::queueInLoop(std::function<void()> task)
{
    if (!task) return;
    { std::lock_guard<std::mutex> lock(pendingMutex_); pendingTasks_.push_back(std::move(task)); }
    wakeup();
}
void EventLoop::wakeup()
{
    uint64_t one = 1;
    ssize_t n;
    do { n = ::write(wakeupFd_, &one, sizeof(one)); } while (n < 0 && errno == EINTR);
    if (n != sizeof(one) && !(n < 0 && errno == EAGAIN)) std::perror("eventfd write");
}
void EventLoop::handleWakeup()
{
    uint64_t value;
    ssize_t n;
    do { n = ::read(wakeupFd_, &value, sizeof(value)); } while (n < 0 && errno == EINTR);
    if (n != sizeof(value) && !(n < 0 && errno == EAGAIN)) std::perror("eventfd read");
}
void EventLoop::doPendingTasks()
{
    std::vector<std::function<void()>> tasks;
    { std::lock_guard<std::mutex> lock(pendingMutex_); tasks.swap(pendingTasks_); }
    for (auto& task : tasks) if (task) task();
}

bool EventLoop::addChannel(Channel* channel)
{
    assertInLoopThread();
    if (!channel || channel->getFd() < 0 || channels_.count(channel->getFd())) return false;
    if (channel->getEvents() == 0) return true;
    if (nextToken_ == 0) return false;
    const int fd = channel->getFd();
    const uint64_t token = nextToken_++;
    // 先准备索引；失败时回滚，避免 epoll 保存无效注册。
    channels_.emplace(fd, Registration{channel, token});
    try { tokens_.emplace(token, channel); }
    catch (...) { channels_.erase(fd); throw; }
    epoll_event ev{};
    ev.events = channel->getEvents();
    ev.data.u64 = token;
    if (::epoll_ctl(epollfd, EPOLL_CTL_ADD, fd, &ev) < 0)
    {
        std::perror("epoll ADD");
        channels_.erase(fd); tokens_.erase(token); return false;
    }
    return true;
}
bool EventLoop::removeChannel(Channel* channel)
{
    assertInLoopThread();
    if (!channel) return false;
    auto it = channels_.find(channel->getFd());
    if (it == channels_.end()) return true;
    if (it->second.channel != channel) return false;
    int rc = ::epoll_ctl(epollfd, EPOLL_CTL_DEL, channel->getFd(), nullptr);
    int error = errno;
    // 即使内核删除失败，也必须阻止旧事件访问已销毁对象。
    tokens_.erase(it->second.token);
    channels_.erase(it);
    if (rc < 0 && error != ENOENT && error != EBADF) { errno = error; std::perror("epoll DEL"); return false; }
    return true;
}
bool EventLoop::updateChannel(Channel* channel)
{
    assertInLoopThread();
    if (!channel) return false;
    if (channel->getEvents() == 0) return removeChannel(channel);
    auto it = channels_.find(channel->getFd());
    if (it == channels_.end()) return addChannel(channel);
    if (it->second.channel != channel) return false;
    epoll_event ev{};
    ev.events = channel->getEvents();
    ev.data.u64 = it->second.token;
    if (::epoll_ctl(epollfd, EPOLL_CTL_MOD, channel->getFd(), &ev) < 0) { std::perror("epoll MOD"); return false; }
    return true;
}
void EventLoop::loop()
{
    assertInLoopThread();
    epoll_event events[1024];
    while (!quit_.load())
    {
        int n = ::epoll_wait(epollfd, events, 1024, -1);
        if (n < 0) { if (errno == EINTR) continue; throw std::system_error(errno, std::generic_category(), "epoll_wait"); }
        for (int i = 0; i < n; ++i)
        {
            auto it = tokens_.find(events[i].data.u64);
            if (it == tokens_.end()) continue;
            Channel* channel = it->second;
            channel->setRevents(events[i].events);
            channel->handleEvent();
        }
        doPendingTasks();
    }
}
void EventLoop::quit() { quit_.store(true); wakeup(); }
TimerId EventLoop::runAfter(double seconds, TimerCallback cb) { return timerQueue_->runAfter(seconds, std::move(cb)); }
TimerId EventLoop::runEvery(double seconds, TimerCallback cb) { return timerQueue_->runEvery(seconds, std::move(cb)); }
void EventLoop::cancelTimer(TimerId id) { timerQueue_->cancel(id); }
