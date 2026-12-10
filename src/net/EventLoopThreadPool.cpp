
#include "EventLoopThreadPool.h"
#include "EventLoop.h"

#include <stdexcept>
#include <iostream>
#include <utility>

EventLoopThreadPool::EventLoopThreadPool(
    EventLoop* baseLoop,
    const std::string& name)
    : baseLoop_(baseLoop),
      name_(name)
{
}

EventLoopThreadPool::~EventLoopThreadPool()
{
    stop();
}

void EventLoopThreadPool::setThreadNum(
    int numThreads)
{
    baseLoop_->assertInLoopThread();

    if (started_)
    {
        throw std::logic_error(
            "Cannot change thread count after start"
        );
    }

    if (numThreads < 0)
    {
        throw std::invalid_argument(
            "Invalid IO thread count"
        );
    }

    numThreads_ = numThreads;
}

void EventLoopThreadPool::start(
    const ThreadInitCallback& cb)
{
    baseLoop_->assertInLoopThread();

    if (started_)
    {
        throw std::logic_error(
            "EventLoopThreadPool already started"
        );
    }

    threads_.reserve(numThreads_);

    loops_.reserve(numThreads_);

    try
    {
        for (int i = 0; i < numThreads_; ++i)
        {
            auto thread =
                std::make_unique<EventLoopThread>(
                    cb
                );

            // 创建线程并等待 EventLoop 初始化
            EventLoop* loop =
                thread->startLoop();

            threads_.push_back(
                std::move(thread)
            );

            loops_.push_back(loop);
        }

        // 没有子 Reactor 时使用主 Reactor
        if (numThreads_ == 0 && cb)
        {
            cb(baseLoop_);
        }
    }
    catch (...)
    {
        loops_.clear();

        threads_.clear();

        throw;
    }

    next_ = 0;

    started_ = true;

    std::cout
        << name_
        << " started with "
        << numThreads_
        << " IO threads"
        << std::endl;
}

EventLoop* EventLoopThreadPool::getNextLoop()
{
    baseLoop_->assertInLoopThread();

    if (!started_)
    {
        throw std::logic_error(
            "EventLoopThreadPool not started"
        );
    }

    // 如果没有子 Reactor，返回主 Reactor
    if (loops_.empty())
    {
        return baseLoop_;
    }

    EventLoop* loop = loops_[next_];

    // Round Robin
    next_ = (next_ + 1) % loops_.size();

    return loop;
}

EventLoop* EventLoopThreadPool::getLoopForHash(
    size_t hashCode)
{
    baseLoop_->assertInLoopThread();

    if (!started_)
    {
        throw std::logic_error(
            "EventLoopThreadPool not started"
        );
    }

    if (loops_.empty())
    {
        return baseLoop_;
    }

    return loops_[
        hashCode % loops_.size()
    ];
}

std::vector<EventLoop*>
EventLoopThreadPool::getAllLoops() const
{
    baseLoop_->assertInLoopThread();

    if (!started_)
    {
        throw std::logic_error(
            "EventLoopThreadPool not started"
        );
    }

    if (loops_.empty())
    {
        return {baseLoop_};
    }

    return loops_;
}

void EventLoopThreadPool::stop()
{
    baseLoop_->assertInLoopThread();

    // 调用前必须停止新连接分发
    // 并清理各个 EventLoop 所属的连接

    loops_.clear();

    for (auto& thread : threads_)
    {
        thread->stop();
    }

    threads_.clear();

    next_ = 0;

    started_ = false;
}

bool EventLoopThreadPool::started() const
{
    return started_;
}

const std::string&
EventLoopThreadPool::name() const
{
    return name_;
}