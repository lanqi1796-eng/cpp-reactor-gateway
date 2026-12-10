
#include "Connector.h"
#include "EventLoop.h"
#include "Channel.h"

#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cmath>
#include <stdexcept>
#include <utility>

Connector::Connector(
    EventLoop* loop,
    const sockaddr_in& serverAddr,
    double timeoutSeconds)
    : loop_(loop),
      serverAddr_(serverAddr),
      timeoutSeconds_(timeoutSeconds)
{
    if (!std::isfinite(timeoutSeconds_) ||
        timeoutSeconds_ <= 0 ||
        timeoutSeconds_ > 31536000.0)
    {
        throw std::invalid_argument(
            "Invalid connect timeout"
        );
    }
}

Connector::~Connector()
{
    stop();
}

void Connector::setNewConnectionCallback(
    NewConnectionCallback cb)
{
    newConnectionCallback_ = std::move(cb);
}

void Connector::setErrorCallback(
    ErrorCallback cb)
{
    errorCallback_ = std::move(cb);
}

Connector::State Connector::state() const
{
    return state_;
}

void Connector::start()
{
    loop_->assertInLoopThread();

    auto self = shared_from_this();

    if (started_)
    {
        return;
    }

    started_ = true;

    connectSocket();
}

void Connector::connectSocket()
{
    fd_ = ::socket(
        AF_INET,
        SOCK_STREAM |
        SOCK_NONBLOCK |
        SOCK_CLOEXEC,
        IPPROTO_TCP
    );

    if (fd_ < 0)
    {
        fail(errno);

        return;
    }

    int ret = ::connect(
        fd_,
        reinterpret_cast<const sockaddr*>(
            &serverAddr_
        ),
        sizeof(serverAddr_)
    );

    int error = ret == 0 ? 0 : errno;

    switch (error)
    {
        case 0:
        case EISCONN:
        {
            // 连接立即建立
            succeed();

            break;
        }

        case EINPROGRESS:
        case EINTR:
        case EALREADY:
        {
            // 等待异步连接完成
            connecting();

            break;
        }

        default:
        {
            fail(error);

            break;
        }
    }
}

void Connector::connecting()
{
    state_ = State::Connecting;

    channel_ = std::make_shared<Channel>(fd_);

    channel_->tie(shared_from_this());

    channel_->setEvents(EPOLLOUT);

    channel_->setWriteCallback([this]()
    {
        handleWrite();
    });

    channel_->setErrorCallback([this]()
    {
        handleError();
    });

    channel_->setCloseCallback([this]()
    {
        handleWrite();
    });

    if (!loop_->addChannel(channel_.get()))
    {
        channel_.reset();

        fail(EIO);

        return;
    }

    std::weak_ptr<Connector> weakSelf =
        shared_from_this();

    // 启动连接超时定时器
    try
    {
        timeoutId_ = loop_->runAfter(timeoutSeconds_, [weakSelf]()
        {
            if (auto self = weakSelf.lock()) self->handleTimeout();
        });
    }
    catch (...)
    {
        fail(EIO);
    }
}

int Connector::getSocketError() const
{
    int error = 0;

    socklen_t len = sizeof(error);

    if (::getsockopt(
        fd_,
        SOL_SOCKET,
        SO_ERROR,
        &error,
        &len) < 0)
    {
        return errno;
    }

    return error;
}

void Connector::handleWrite()
{
    loop_->assertInLoopThread();

    if (state_ != State::Connecting)
    {
        return;
    }

    int error = getSocketError();

    if (error != 0)
    {
        fail(error);
    }
    else
    {
        succeed();
    }
}

void Connector::handleError()
{
    loop_->assertInLoopThread();

    if (state_ != State::Connecting)
    {
        return;
    }

    int error = getSocketError();

    fail(error != 0 ? error : EIO);
}

void Connector::handleTimeout()
{
    loop_->assertInLoopThread();

    if (state_ == State::Connecting)
    {
        fail(ETIMEDOUT);
    }
}

void Connector::removeChannel()
{
    if (!channel_)
    {
        return;
    }

    channel_->setEvents(0);

    loop_->removeChannel(channel_.get());

    auto retiredChannel = std::move(channel_);

    // 当前 Channel 可能仍然在执行事件回调
    loop_->queueInLoop(
        [retiredChannel]()
        {
            // 延迟销毁 Channel
        }
    );
}

void Connector::cancelTimeout()
{
    if (timeoutId_ != 0)
    {
        loop_->cancelTimer(timeoutId_);

        timeoutId_ = 0;
    }
}

void Connector::succeed()
{
    auto self = shared_from_this();

    removeChannel();

    cancelTimeout();

    state_ = State::Connected;

    // 将 fd 所有权转交给 TcpClient
    int connectedFd = std::exchange(fd_, -1);

    if (newConnectionCallback_)
    {
        newConnectionCallback_(connectedFd);
    }
    else
    {
        ::close(connectedFd);

        state_ = State::Disconnected;
    }
}

void Connector::fail(int error)
{
    auto self = shared_from_this();

    removeChannel();

    cancelTimeout();

    if (fd_ >= 0)
    {
        ::close(fd_);

        fd_ = -1;
    }

    state_ = State::Disconnected;

    if (errorCallback_)
    {
        errorCallback_(error);
    }
}

void Connector::stop()
{
    loop_->assertInLoopThread();

    // stop 后不再允许启动当前 Connector
    started_ = true;

    removeChannel();

    cancelTimeout();

    if (fd_ >= 0)
    {
        ::close(fd_);

        fd_ = -1;
    }

    state_ = State::Disconnected;
}