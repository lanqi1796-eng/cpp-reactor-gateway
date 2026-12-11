
#pragma once

#include "EventLoopThread.h"

#include <vector>
#include <memory>
#include <string>
#include <cstddef>

class EventLoop;

class EventLoopThreadPool
{
public:
    using ThreadInitCallback =
        EventLoopThread::ThreadInitCallback;

    explicit EventLoopThreadPool(
        EventLoop* baseLoop,
        const std::string& name = "IOThreadPool"
    );

    ~EventLoopThreadPool();

    EventLoopThreadPool(
        const EventLoopThreadPool&
    ) = delete;

    EventLoopThreadPool& operator=(
        const EventLoopThreadPool&
    ) = delete;

    // 设置 I/O 线程数量
    void setThreadNum(int numThreads);

    // 启动全部 I/O 线程
    void start(
        const ThreadInitCallback& cb =
            ThreadInitCallback()
    );

    // 停止全部 I/O 线程
    void stop();

    // 轮询选择 EventLoop
    EventLoop* getNextLoop();

    // 根据 Hash 值选择 EventLoop
    EventLoop* getLoopForHash(size_t hashCode);

    // 获取全部 EventLoop
    std::vector<EventLoop*> getAllLoops() const;

    bool started() const;

    const std::string& name() const;

private:
    EventLoop* baseLoop_;

    std::string name_;

    bool started_ = false;

    int numThreads_ = 0;

    // 轮询索引
    size_t next_ = 0;

    // 管理 I/O 线程的生命周期
    std::vector<
        std::unique_ptr<EventLoopThread>
    > threads_;

    // 保存各个线程中的 EventLoop
    std::vector<EventLoop*> loops_;
};