
#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <unordered_map>
#include <memory>
#include <cstdint>

class EventLoop;
class Channel;

using TimerId = uint64_t;
using TimerCallback = std::function<void()>;

class TimerQueue
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit TimerQueue(EventLoop* loop);

    ~TimerQueue();

    TimerQueue(const TimerQueue&) = delete;
    TimerQueue& operator=(const TimerQueue&) = delete;

    // 一次性定时任务
    TimerId runAfter(
        double seconds,
        TimerCallback callback
    );

    // 周期性定时任务
    TimerId runEvery(
        double seconds,
        TimerCallback callback
    );

    // 指定时间执行
    TimerId runAt(
        TimePoint expiration,
        TimerCallback callback
    );

    // 取消定时任务
    void cancel(TimerId id);

private:
    struct Timer
    {
        TimerCallback callback;

        std::chrono::milliseconds interval;
    };

    // 同一时间可以存在多个定时器
    using TimerKey = std::pair<TimePoint, TimerId>;

    using TimerMap = std::map<TimerKey, Timer>;

private:
    TimerId addTimer(
        TimePoint expiration,
        std::chrono::milliseconds interval,
        TimerCallback callback
    );

    void insertTimer(
        const TimerKey& key,
        Timer timer
    );

    void handleRead();

    void resetTimerfd();

private:
    EventLoop* loop_;

    int timerfd_ = -1;

    std::unique_ptr<Channel> timerChannel_;

    // 按照到期时间排序
    TimerMap timers_;

    // 根据 TimerId 快速查询定时器
    std::unordered_map<TimerId, TimerKey> timerIndex_;

    TimerId nextId_ = 1;

    // 当前正在执行的定时任务
    TimerId runningId_ = 0;

    bool cancelRunning_ = false;
};