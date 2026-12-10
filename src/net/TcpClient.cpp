
#include "TcpClient.h"
#include "EventLoop.h"

#include <unistd.h>
#include <cerrno>
#include <utility>

TcpClient::TcpClient(
    EventLoop* loop,
    const sockaddr_in& serverAddr,double connectTimeout)
    : loop_(loop),
      connector_(
          std::make_shared<Connector>(
              loop,
              serverAddr,connectTimeout
          )
      )
{
}

TcpClient::~TcpClient()
{
    stop();
}

void TcpClient::setConnectionCallback(
    ConnectionCallback cb)
{
    connectionCallback_ = std::move(cb);
}

void TcpClient::setMessageCallback(
    Connection::MessageCallback cb)
{
    messageCallback_ = std::move(cb);
}

void TcpClient::setCloseCallback(
    Connection::CloseCallback cb)
{
    closeCallback_ = std::move(cb);
}

void TcpClient::setErrorCallback(
    ErrorCallback cb)
{
    errorCallback_ = std::move(cb);
}

EventLoop* TcpClient::getLoop() const
{
    return loop_;
}

TcpClient::ConnectionPtr
TcpClient::connection() const
{
    loop_->assertInLoopThread();

    return connection_;
}

void TcpClient::connect()
{
    loop_->assertInLoopThread();

    auto self = shared_from_this();

    if (started_ || stopping_)
    {
        return;
    }

    started_ = true;

    std::weak_ptr<TcpClient> weakSelf = self;

    connector_->setNewConnectionCallback(
        [weakSelf](int fd)
        {
            if (auto client = weakSelf.lock())
            {
                client->newConnection(fd);
            }
            else
            {
                ::close(fd);
            }
        }
    );

    connector_->setErrorCallback(
        [weakSelf](int error)
        {
            if (auto client = weakSelf.lock())
            {
                client->handleConnectError(error);
            }
        }
    );

    connector_->start();
}

void TcpClient::newConnection(int fd)
{
    loop_->assertInLoopThread();

    if (stopping_)
    {
        ::close(fd);

        return;
    }

    ConnectionPtr conn;

    try
    {
        // 创建成功后，Connection 接管 fd
        conn = std::make_shared<Connection>(
            loop_,
            fd
        );
    }
    catch (...)
    {
        ::close(fd);

        handleConnectError(ENOMEM);

        return;
    }

    std::weak_ptr<TcpClient> weakSelf =
        shared_from_this();

    conn->setMessageCallback(messageCallback_);

    conn->setCloseCallback(
        [weakSelf](Connection* connection)
        {
            if (auto client = weakSelf.lock())
            {
                client->removeConnection(connection);
            }
        }
    );

    // 保存连接对象
    connection_ = conn;

    // 注册 Channel
    if (!conn->establish())
    {
        connection_.reset();

        conn->forceClose();

        handleConnectError(EIO);

        return;
    }

    // 通知业务层连接已经建立
    if (connectionCallback_)
    {
        connectionCallback_(conn);
    }
}

void TcpClient::removeConnection(
    Connection* conn)
{
    loop_->assertInLoopThread();

    if (!connection_ ||
        connection_.get() != conn)
    {
        return;
    }

    // 保证关闭回调执行期间 Connection 存活
    auto guard = std::move(connection_);

    if (closeCallback_)
    {
        auto callback = closeCallback_;
        callback(guard.get());
    }

    // 延迟释放连接
    loop_->queueInLoop([guard]()
    {
    });
}

void TcpClient::handleConnectError(int error)
{
    loop_->assertInLoopThread();

    if (!stopping_ && errorCallback_)
    {
        errorCallback_(error);
    }
}

void TcpClient::disconnect()
{
    loop_->assertInLoopThread();

    stopping_ = true;

    connector_->stop();

    auto conn = connection_;

    if (conn)
    {
        conn->shutdownWrite();
    }
}

void TcpClient::stop()
{
    loop_->assertInLoopThread();

    stopping_ = true;

    if (connector_)
    {
        connector_->stop();
    }

    auto conn = connection_;

    if (conn)
    {
        conn->forceClose();

        connection_.reset();
    }
}