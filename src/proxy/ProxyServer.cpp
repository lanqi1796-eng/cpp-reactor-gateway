
#include "ProxyServer.h"
#include "EventLoop.h"
#include "Channel.h"
#include "Connection.h"

#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <cerrno>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace
{
    // 临时管理尚未转移所有权的 fd
    struct FdGuard
    {
        explicit FdGuard(int value)
            : fd(value)
        {
        }

        ~FdGuard()
        {
            if (fd >= 0)
            {
                ::close(fd);
            }
        }

        FdGuard(const FdGuard&) = delete;

        FdGuard& operator=(const FdGuard&) = delete;

        int release()
        {
            return std::exchange(fd, -1);
        }

        int fd;
    };
}

ProxyServer::ProxyServer(
    EventLoop* loop,
    const sockaddr_in& listenAddr,
    const sockaddr_in& upstreamAddr)
    : loop_(loop),
      listenAddr_(listenAddr),
      upstreamAddr_(upstreamAddr)
{
}

ProxyServer::~ProxyServer()
{
    stop();
}

void ProxyServer::start()
{
    loop_->assertInLoopThread();

    auto self = shared_from_this();

    if (running_)
    {
        return;
    }

    int fd = ::socket(
        AF_INET,
        SOCK_STREAM |
        SOCK_NONBLOCK |
        SOCK_CLOEXEC,
        IPPROTO_TCP
    );

    if (fd < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "ProxyServer socket"
        );
    }

    FdGuard guard(fd);

    int opt = 1;

    if (::setsockopt(
        fd,
        SOL_SOCKET,
        SO_REUSEADDR,
        &opt,
        sizeof(opt)) < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "ProxyServer setsockopt"
        );
    }

    if (::bind(
        fd,
        reinterpret_cast<const sockaddr*>(
            &listenAddr_
        ),
        sizeof(listenAddr_)) < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "ProxyServer bind"
        );
    }

    if (::listen(fd, SOMAXCONN) < 0)
    {
        throw std::system_error(
            errno,
            std::generic_category(),
            "ProxyServer listen"
        );
    }

    auto channel =
        std::make_shared<Channel>(fd);

    channel->tie(self);

    channel->setEvents(EPOLLIN);

    std::weak_ptr<ProxyServer> weakSelf = self;

    channel->setReadCallback(
        [weakSelf]()
        {
            if (auto server = weakSelf.lock())
            {
                server->acceptNewConnections();
            }
        }
    );

    channel->setErrorCallback(
        [weakSelf]()
        {
            if (auto server = weakSelf.lock())
            {
                server->stop();
            }
        }
    );

    channel->setCloseCallback(
        [weakSelf]()
        {
            if (auto server = weakSelf.lock())
            {
                server->stop();
            }
        }
    );

    // 将监听 socket 注册到 epoll
    if (!loop_->addChannel(channel.get()))
    {
        throw std::runtime_error(
            "Register proxy listen channel failed"
        );
    }

    listenFd_ = guard.release();

    listenChannel_ = std::move(channel);

    running_ = true;

    std::cout
        << "ProxyServer listening on port "
        << ntohs(listenAddr_.sin_port)
        << std::endl;
}

void ProxyServer::acceptNewConnections()
{
    loop_->assertInLoopThread();

    // 限制单次事件中的 accept 次数
    constexpr int MAX_ACCEPT_PER_EVENT = 64;

    for (int i = 0;
         i < MAX_ACCEPT_PER_EVENT && running_;
         ++i)
    {
        sockaddr_in clientAddr{};

        socklen_t len = sizeof(clientAddr);

        int fd = ::accept4(
            listenFd_,
            reinterpret_cast<sockaddr*>(
                &clientAddr
            ),
            &len,
            SOCK_NONBLOCK | SOCK_CLOEXEC
        );

        if (fd >= 0)
        {
            try
            {
                onNewConnection(fd);
            }
            catch (const std::exception& e)
            {
                std::cerr
                    << "Create tunnel failed: "
                    << e.what()
                    << std::endl;
            }

            continue;
        }

        if (errno == EINTR ||
            errno == ECONNABORTED ||
            errno == EPROTO)
        {
            continue;
        }

        if (errno == EAGAIN ||
            errno == EWOULDBLOCK)
        {
            break;
        }

        // 第一版遇到严重 accept 错误时停止代理
        std::cerr
            << "accept4 error, errno = "
            << errno
            << std::endl;

        stop();

        break;
    }
}

void ProxyServer::onNewConnection(int fd)
{
    loop_->assertInLoopThread();

    FdGuard guard(fd);

    if (nextSessionId_ == 0)
    {
        throw std::overflow_error(
            "Proxy session ID overflow"
        );
    }

    uint64_t sessionId = nextSessionId_++;

    // 创建下游连接
    auto downstream =
        std::make_shared<Connection>(
            loop_,
            fd
        );

    // Connection 接管 fd
    guard.release();

    // 创建代理会话
    auto tunnel =
        std::make_shared<Tunnel>(
            loop_,
            upstreamAddr_,
            downstream
        );

    std::weak_ptr<ProxyServer> weakSelf =
        shared_from_this();

    tunnel->setCloseCallback(
        [weakSelf, sessionId]()
        {
            if (auto server = weakSelf.lock())
            {
                server->removeTunnel(sessionId);
            }
        }
    );

    tunnels_.emplace(
        sessionId,
        tunnel
    );

    try
    {
        // 设置双向转发相关回调
        tunnel->setup();

        // 主动连接上游服务器
        tunnel->connect();
    }
    catch (...)
    {
        tunnel->disconnect();

        throw;
    }

    if (tunnels_.find(sessionId) != tunnels_.end())
    {
        std::cout
            << "New tunnel: "
            << sessionId
            << ", active tunnels: "
            << tunnels_.size()
            << std::endl;
    }
}

void ProxyServer::removeTunnel(
    uint64_t sessionId)
{
    loop_->assertInLoopThread();

    auto it = tunnels_.find(sessionId);

    if (it == tunnels_.end())
    {
        return;
    }

    auto tunnel = std::move(it->second);

    tunnels_.erase(it);

    // 避免在回调执行期间销毁 Tunnel
    loop_->queueInLoop(
        [tunnel]()
        {
        }
    );

    std::cout
        << "Remove tunnel: "
        << sessionId
        << ", active tunnels: "
        << tunnels_.size()
        << std::endl;
}

size_t ProxyServer::connectionCount() const
{
    loop_->assertInLoopThread();

    return tunnels_.size();
}

void ProxyServer::stop()
{
    loop_->assertInLoopThread();

    if (!running_)
    {
        return;
    }

    running_ = false;

    // 先停止接收新连接
    if (listenChannel_)
    {
        listenChannel_->setEvents(0);

        loop_->removeChannel(
            listenChannel_.get()
        );

        auto retiredChannel =
            std::move(listenChannel_);

        loop_->queueInLoop(
            [retiredChannel]()
            {
            }
        );
    }

    if (listenFd_ >= 0)
    {
        ::close(listenFd_);

        listenFd_ = -1;
    }

    // 将会话容器转移出来
    // 避免关闭回调修改正在遍历的容器
    decltype(tunnels_) activeTunnels;

    activeTunnels.swap(tunnels_);

    for (auto& item : activeTunnels)
    {
        item.second->disconnect();
    }

    activeTunnels.clear();

    std::cout
        << "ProxyServer stopped"
        << std::endl;
}