
#include "EventLoopThread.h"

#include <stdexcept>
#include <memory>
#include <iostream>

// 构造函数
EventLoopThread::EventLoopThread(
    const ThreadInitCallback& cb
)
    : callback_(cb)
{
}


// 析构函数
EventLoopThread::~EventLoopThread()
{
    stop();
}


// 启动 I/O 线程
EventLoop* EventLoopThread::startLoop()
{
    std::unique_lock<std::mutex> lock(mutex_);

    // 防止重复启动线程
    if (started_)
    {
        throw std::logic_error(
            "EventLoopThread already started"
        );
    }

    // 创建子线程，执行 threadFunc()
    thread_ = std::thread(
        &EventLoopThread::threadFunc,
        this
    );

    started_ = true;

    // 等待子线程完成 EventLoop 的初始化
    // wait() 会释放 mutex_，被唤醒后重新获取锁
    cond_.wait(lock, [this]()
    {
        return ready_;
    });

    // 如果子线程初始化失败，则将异常传回调用线程
    if (initException_)
    {
        auto error = initException_;

        lock.unlock();

        thread_.join();

        std::rethrow_exception(error);
    }

    // 防止返回已经退出的 EventLoop
    if (loop_ == nullptr)
    {
        throw std::runtime_error(
            "EventLoop has already exited"
        );
    }

    return loop_;
}


// 子线程执行函数
void EventLoopThread::threadFunc()
{
    std::unique_ptr<EventLoop> loop;

    try
    {
        // 在当前子线程中创建 EventLoop
        // 保证 EventLoop 与 I/O 线程的归属关系
        loop = std::make_unique<EventLoop>();

        // 执行用户设置的初始化回调
        if (callback_)
        {
            callback_(loop.get());
        }
    }
    catch (...)
    {
        // 将初始化异常传递给 startLoop()
        {
            std::lock_guard<std::mutex> lock(mutex_);

            initException_ = std::current_exception();

            ready_ = true;
        }

        cond_.notify_one();

        return;
    }

    // 将初始化完成的 EventLoop 暴露给主线程
    {
        std::lock_guard<std::mutex> lock(mutex_);

        loop_ = loop.get();

        ready_ = true;
    }

    // 通知 startLoop() 可以继续执行
    cond_.notify_one();

    // 开始运行事件循环
    try
    {
        loop->loop();
    }
    catch (const std::exception& e)
    {
        std::cerr
            << "EventLoop exception: "
            << e.what()
            << std::endl;
    }
    catch (...)
    {
        std::cerr
            << "Unknown EventLoop exception"
            << std::endl;
    }

    // EventLoop 退出后，清除对外暴露的指针
    {
        std::lock_guard<std::mutex> lock(mutex_);

        loop_ = nullptr;
    }

    // threadFunc() 结束时，unique_ptr 自动销毁 EventLoop
}


// 停止 I/O 线程
void EventLoopThread::stop()
{
    // 尚未启动，或者已经完成 join()
    if (!thread_.joinable())
    {
        return;
    }

    // 禁止在当前 I/O 线程中等待自身退出
    if (thread_.get_id() == std::this_thread::get_id())
    {
        std::terminate();
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (loop_ != nullptr)
        {
            // 设置退出标志，并通过 eventfd 唤醒 epoll
            loop_->quit();
        }
    }

    // 必须在释放互斥锁之后等待线程退出
    thread_.join();
}
