#pragma once
#include "Channel.h"
#include "TimerQueue.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

class EventLoop
{
public:
    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;
    void loop();
    void quit();
    void queueInLoop(std::function<void()> task);
    void runInLoop(std::function<void()> task);
    bool isInLoopThread() const;
    void assertInLoopThread() const;
    bool addChannel(Channel* channel);
    bool removeChannel(Channel* channel);
    bool updateChannel(Channel* channel);
    TimerId runAfter(double seconds, TimerCallback callback);
    TimerId runEvery(double seconds, TimerCallback callback);
    void cancelTimer(TimerId id);
private:
    void wakeup();
    void handleWakeup();
    void doPendingTasks();
    struct Registration { Channel* channel; uint64_t token; };
    int epollfd = -1;
    int wakeupFd_ = -1;
    std::unique_ptr<Channel> wakeupChannel_;
    std::unique_ptr<TimerQueue> timerQueue_;
    std::unordered_map<int, Registration> channels_;
    std::unordered_map<uint64_t, Channel*> tokens_;
    uint64_t nextToken_ = 1;
    std::mutex pendingMutex_;
    std::vector<std::function<void()>> pendingTasks_;
    std::atomic<bool> quit_{false};
    const std::thread::id threadId_ = std::this_thread::get_id();
};