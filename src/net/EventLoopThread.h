
#pragma once

#include "EventLoop.h"

#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <exception>

class EventLoopThread
{
public:
    // EventLoop 初始化完成后的回调函数
    using ThreadInitCallback =
        std::function<void(EventLoop*)>;

    explicit EventLoopThread(
        const ThreadInitCallback& cb = ThreadInitCallback()
    );

    ~EventLoopThread();

    // 禁止拷贝和赋值
    EventLoopThread(const EventLoopThread&) = delete;

    EventLoopThread& operator=(
        const EventLoopThread&
    ) = delete;

    // 启动线程，并返回该线程中的 EventLoop
    EventLoop* startLoop();

    // 停止 EventLoop 并等待线程退出
    void stop();

private:
    // 子线程实际执行的函数
    void threadFunc();

private:
    // 指向子线程创建的 EventLoop，不拥有其所有权
    EventLoop* loop_ = nullptr;

    // I/O 线程
    std::thread thread_;

    // 保护 loop_ 以及线程初始化状态
    std::mutex mutex_;

    // 用于等待 EventLoop 初始化完成
    std::condition_variable cond_;

    // 是否已经启动过线程
    bool started_ = false;

    // EventLoop 初始化是否结束
    bool ready_ = false;

    // 保存初始化过程中发生的异常
    std::exception_ptr initException_;

    // 线程初始化回调
    ThreadInitCallback callback_;
};
