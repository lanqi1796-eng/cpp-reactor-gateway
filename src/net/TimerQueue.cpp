
#include "TimerQueue.h"
#include "EventLoop.h"
#include "Channel.h"

#include <sys/timerfd.h>
#include <unistd.h>
#include <cerrno>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace
{
    std::chrono::milliseconds toDelay(double seconds)
    {
        // 限制异常参数及时间转换溢出
        if (!std::isfinite(seconds) ||
            seconds < 0 ||
            seconds > 31536000.0)
        {
            throw std::invalid_argument(
                "Invalid timer interval"
            );
        }

        return std::chrono::milliseconds(
            static_cast<int64_t>(
                std::ceil(seconds * 1000.0)
            )
        );
    }
}

TimerQueue::TimerQueue(EventLoop* loop)
    : loop_(loop)
{
    loop_->assertInLoopThread();

    timerfd_ = ::timerfd_create(
        CLOCK_MONOTONIC,
        TFD_NONBLOCK | TFD_CLOEXEC
    );

    if (timerfd_ < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "timerfd_create"
        );
    }

    try
    {
        timerChannel_ =
            std::make_unique<Channel>(timerfd_);

        timerChannel_->setEvents(EPOLLIN);

        timerChannel_->setReadCallback([this]()
        {
            handleRead();
        });

        if (!loop_->addChannel(timerChannel_.get()))
        {
            throw std::runtime_error(
                "Register timerfd failed"
            );
        }
    }
    catch (...)
    {
        ::close(timerfd_);
        timerfd_ = -1;

        throw;
    }
}

TimerQueue::~TimerQueue()
{
    loop_->assertInLoopThread();

    if (timerChannel_)
    {
        loop_->removeChannel(
            timerChannel_.get()
        );

        timerChannel_.reset();
    }

    if (timerfd_ >= 0)
    {
        ::close(timerfd_);
    }
}

TimerId TimerQueue::runAfter(
    double seconds,
    TimerCallback callback)
{
    return addTimer(
        Clock::now() + toDelay(seconds),
        std::chrono::milliseconds(0),
        std::move(callback)
    );
}

TimerId TimerQueue::runEvery(
    double seconds,
    TimerCallback callback)
{
    if (seconds <= 0)
    {
        throw std::invalid_argument(
            "Periodic interval must be positive"
        );
    }

    auto interval = toDelay(seconds);

    return addTimer(
        Clock::now() + interval,
        interval,
        std::move(callback)
    );
}

TimerId TimerQueue::runAt(
    TimePoint expiration,
    TimerCallback callback)
{
    return addTimer(
        expiration,
        std::chrono::milliseconds(0),
        std::move(callback)
    );
}

TimerId TimerQueue::addTimer(
    TimePoint expiration,
    std::chrono::milliseconds interval,
    TimerCallback callback)
{
    loop_->assertInLoopThread();

    if (!callback)
    {
        throw std::invalid_argument(
            "Empty timer callback"
        );
    }

    if (nextId_ == 0)
    {
        throw std::overflow_error(
            "TimerId overflow"
        );
    }

    TimerId id = nextId_++;

    TimerKey key(expiration, id);

    insertTimer(
        key,
        Timer{
            std::move(callback),
            interval
        }
    );

    try
    {
        resetTimerfd();
    }
    catch (...)
    {
        timers_.erase(key);
        timerIndex_.erase(id);
        throw;
    }

    return id;
}

void TimerQueue::insertTimer(
    const TimerKey& key,
    Timer timer)
{
    auto result = timers_.emplace(
        key,
        std::move(timer)
    );

    if (!result.second)
    {
        throw std::logic_error(
            "Duplicate timer"
        );
    }

    try
    {
        timerIndex_.emplace(
            key.second,
            key
        );
    }
    catch (...)
    {
        timers_.erase(result.first);

        throw;
    }
}

void TimerQueue::cancel(TimerId id)
{
    loop_->assertInLoopThread();

    // 定时器在自己的回调内部取消自己
    if (id != 0 && id == runningId_)
    {
        cancelRunning_ = true;

        return;
    }

    auto it = timerIndex_.find(id);

    if (it == timerIndex_.end())
    {
        return;
    }

    timers_.erase(it->second);

    timerIndex_.erase(it);

    resetTimerfd();
}

void TimerQueue::handleRead()
{
    loop_->assertInLoopThread();

    uint64_t expirations = 0;

    ssize_t n;

    do
    {
        n = ::read(
            timerfd_,
            &expirations,
            sizeof(expirations)
        );
    }
    while (n < 0 && errno == EINTR);

    if (n < 0 &&
        (errno == EAGAIN || errno == EWOULDBLOCK))
    {
        return;
    }

    if (n != static_cast<ssize_t>(
        sizeof(expirations)))
    {
        throw std::runtime_error(
            "Read timerfd failed"
        );
    }

    const auto now = Clock::now();

    // 取出所有已经到期的任务
    while (!timers_.empty())
    {
        auto it = timers_.begin();

        if (it->first.first > now)
        {
            break;
        }

        TimerId id = it->first.second;

        Timer timer = std::move(it->second);

        timers_.erase(it);

        timerIndex_.erase(id);

        runningId_ = id;

        cancelRunning_ = false;

        try
        {
            timer.callback();
        }
        catch (const std::exception& e)
        {
            std::cerr
                << "Timer callback error: "
                << e.what()
                << std::endl;

            cancelRunning_ = true;
        }
        catch (...)
        {
            std::cerr
                << "Unknown timer callback error"
                << std::endl;

            cancelRunning_ = true;
        }

        bool repeat =
            timer.interval.count() > 0 &&
            !cancelRunning_;

        runningId_ = 0;

        cancelRunning_ = false;

        // 周期性任务重新插入队列
        if (repeat)
        {
            TimerKey key(
                Clock::now() + timer.interval,
                id
            );

            insertTimer(
                key,
                std::move(timer)
            );
        }
    }

    resetTimerfd();
}

void TimerQueue::resetTimerfd()
{
    struct itimerspec newValue{};

    if (!timers_.empty())
    {
        auto expiration = timers_.begin()->first.first;

        auto duration =
            std::chrono::duration_cast<
                std::chrono::nanoseconds
            >(
                expiration - Clock::now()
            ).count();

        // it_value 为零表示关闭定时器
        if (duration <= 0)
        {
            duration = 1000;
        }

        newValue.it_value.tv_sec =
            duration / 1000000000LL;

        newValue.it_value.tv_nsec =
            duration % 1000000000LL;
    }

    // 队列为空时，newValue 为零，解除定时
    if (::timerfd_settime(
        timerfd_,
        0,
        &newValue,
        nullptr) < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "timerfd_settime"
        );
    }
}