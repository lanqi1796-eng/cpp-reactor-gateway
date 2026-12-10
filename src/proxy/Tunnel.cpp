
#include "Tunnel.h"
#include "EventLoop.h"

#include <algorithm>
#include <iostream>
#include <string_view>
#include <utility>

Tunnel::Tunnel(
    EventLoop* loop,
    const sockaddr_in& upstreamAddr,
    ConnectionPtr downstream)
    : loop_(loop),
      client_(
          std::make_shared<TcpClient>(
              loop,
              upstreamAddr
          )
      ),
      downstream_(std::move(downstream))
{
}

void Tunnel::setCloseCallback(
    CloseCallback cb)
{
    closeCallback_ = std::move(cb);
}

void Tunnel::setup()
{
    loop_->assertInLoopThread();

    auto self = shared_from_this();

    if (setupDone_ || closing_)
    {
        return;
    }

    setupDone_ = true;

    std::weak_ptr<Tunnel> weakSelf = self;

    // 下游收到数据
    downstream_->setMessageCallback(
        [weakSelf](Connection* conn, Buffer& buffer)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onDownstreamMessage(
                    conn,
                    buffer
                );
            }
        }
    );

    // 下游连接关闭
    downstream_->setCloseCallback(
        [weakSelf](Connection*)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onConnectionClosed();
            }
        }
    );

    // 上游连接建立
    client_->setConnectionCallback(
        [weakSelf](const ConnectionPtr& conn)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onUpstreamConnected(conn);
            }
        }
    );

    // 上游收到数据
    client_->setMessageCallback(
        [weakSelf](Connection* conn, Buffer& buffer)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onUpstreamMessage(
                    conn,
                    buffer
                );
            }
        }
    );

    // 上游连接关闭
    client_->setCloseCallback(
        [weakSelf](Connection*)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onConnectionClosed();
            }
        }
    );

    // 上游连接失败
    client_->setErrorCallback(
        [weakSelf](int error)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onConnectError(error);
            }
        }
    );

    bindConnectionCallbacks(
        downstream_,
        false
    );

    // 注册下游连接
    if (!downstream_->establish())
    {
        teardown();

        return;
    }

    // 上游连接建立前暂停下游读取
    // 保持局部强引用：pauseReading 失败可能同步触发 teardown。
    auto downstream = downstream_;
    downstream->pauseReading();
    if (closing_) return;

    // 定期检查空闲连接
    idleTimerId_ = loop_->runEvery(
        5.0,
        [weakSelf]()
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onIdleCheck();
            }
        }
    );
}

void Tunnel::connect()
{
    loop_->assertInLoopThread();

    if (setupDone_ && !closing_)
    {
        client_->connect();
    }
}

void Tunnel::disconnect()
{
    loop_->assertInLoopThread();

    teardown();
}

void Tunnel::bindConnectionCallbacks(
    const ConnectionPtr& conn,
    bool upstream)
{
    std::weak_ptr<Tunnel> weakSelf =
        shared_from_this();

    conn->setHighWaterMarkCallback(
        [weakSelf, upstream](
            Connection*,
            size_t bytes)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onHighWaterMark(
                    upstream,
                    bytes
                );
            }
        },
        HIGH_WATER_MARK
    );

    conn->setWriteCompleteCallback(
        [weakSelf, upstream](Connection*)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onWriteComplete(upstream);
            }
        }
    );

    conn->setPeerShutdownCallback(
        [weakSelf, upstream](Connection*)
        {
            if (auto tunnel = weakSelf.lock())
            {
                tunnel->onPeerShutdown(upstream);
            }
        }
    );
}

void Tunnel::onUpstreamConnected(
    const ConnectionPtr& conn)
{
    if (closing_)
    {
        conn->forceClose();

        return;
    }

    upstream_ = conn;

    bindConnectionCallbacks(
        upstream_,
        true
    );

    lastActivity_ =
        std::chrono::steady_clock::now();

    // 处理之前已经保存在 Buffer 中的数据
    pump(true);
}

void Tunnel::onDownstreamMessage(
    Connection* conn,
    Buffer& buffer)
{
    (void)conn;
    (void)buffer;

    if (closing_)
    {
        return;
    }

    lastActivity_ =
        std::chrono::steady_clock::now();

    // 下游 -> 上游
    pump(true);
}

void Tunnel::onUpstreamMessage(
    Connection* conn,
    Buffer& buffer)
{
    (void)conn;
    (void)buffer;

    if (closing_)
    {
        return;
    }

    lastActivity_ =
        std::chrono::steady_clock::now();

    // 上游 -> 下游
    pump(false);
}

void Tunnel::pump(bool fromDownstream)
{
    if (closing_)
    {
        return;
    }

    // 保持两个 Connection 的生命周期
    auto source = fromDownstream
        ? downstream_
        : upstream_;

    auto target = fromDownstream
        ? upstream_
        : downstream_;

    if (!source || !source->connected())
    {
        return;
    }

    if (!target || !target->connected())
    {
        source->pauseReading();

        return;
    }

    Buffer& input = source->inputBuffer();

    bool sourceEof = fromDownstream
        ? downstreamEof_
        : upstreamEof_;

    // 分块转发，避免输出缓冲区无限增长
    while (!input.empty())
    {
        size_t pending =
            target->pendingOutputBytes();

        if (pending >= HIGH_WATER_MARK)
        {
            source->pauseReading();

            return;
        }

        size_t available =
            HIGH_WATER_MARK - pending;

        size_t n = std::min({
            input.readableBytes(),
            TRANSFER_CHUNK,
            available
        });

        if (n == 0)
        {
            source->pauseReading();

            return;
        }

        std::string_view data(
            input.peek(),
            n
        );

        // 数据成功进入目标发送通道后才消费
        if (!target->trySend(data))
        {
            teardown();

            return;
        }

        if (closing_)
        {
            return;
        }

        input.retrieve(n);

        lastActivity_ =
            std::chrono::steady_clock::now();
    }

    // 收到 FIN 且该方向数据已转发完毕
    if (sourceEof)
    {
        bool& finRequested = fromDownstream
            ? upstreamFinRequested_
            : downstreamFinRequested_;

        if (!finRequested)
        {
            finRequested = true;

            target->shutdownWrite();
        }
    }
    else if (
        target->pendingOutputBytes() <
        HIGH_WATER_MARK)
    {
        source->resumeReading();
    }
    else
    {
        source->pauseReading();
    }

    maybeFinish();
}

void Tunnel::onHighWaterMark(
    bool upstream,
    size_t bytes)
{
    (void)bytes;

    if (closing_)
    {
        return;
    }

    // upstream 为 true，说明上游输出积压
    auto target = upstream
        ? upstream_
        : downstream_;

    auto source = upstream
        ? downstream_
        : upstream_;

    if (target &&
        source &&
        target->pendingOutputBytes() >=
            HIGH_WATER_MARK)
    {
        source->pauseReading();
    }
}

void Tunnel::onWriteComplete(bool upstream)
{
    if (closing_)
    {
        return;
    }

    lastActivity_ =
        std::chrono::steady_clock::now();

    // 上游输出清空，恢复下游数据转发
    // 下游输出清空，恢复上游数据转发
    pump(upstream);

    maybeFinish();
}

void Tunnel::onPeerShutdown(bool upstream)
{
    if (closing_)
    {
        return;
    }

    if (upstream)
    {
        upstreamEof_ = true;

        pump(false);
    }
    else
    {
        downstreamEof_ = true;

        pump(true);
    }

    maybeFinish();
}

void Tunnel::onConnectionClosed()
{
    // 异常关闭或外部强制关闭
    teardown();
}

void Tunnel::onConnectError(int error)
{
    std::cerr
        << "Upstream connect failed, errno = "
        << error
        << std::endl;

    teardown();
}

void Tunnel::maybeFinish()
{
    if (closing_ ||
        !downstream_ ||
        !upstream_)
    {
        return;
    }

    // 两个方向均已收到 FIN
    // 且 FIN 转发已经安排
    if (downstreamEof_ &&
        upstreamEof_ &&
        downstreamFinRequested_ &&
        upstreamFinRequested_ &&
        downstream_->inputBuffer().empty() &&
        upstream_->inputBuffer().empty() &&
        downstream_->pendingOutputBytes() == 0 &&
        upstream_->pendingOutputBytes() == 0)
    {
        teardown();
    }
}

void Tunnel::onIdleCheck()
{
    if (closing_)
    {
        return;
    }

    size_t downPending = downstream_
        ? downstream_->pendingOutputBytes()
        : 0;

    size_t upPending = upstream_
        ? upstream_->pendingOutputBytes()
        : 0;

    auto now =
        std::chrono::steady_clock::now();

    // 输出缓冲区发生变化，说明连接仍有活动
    if (downPending != lastDownstreamPending_ ||
        upPending != lastUpstreamPending_)
    {
        lastActivity_ = now;
    }

    lastDownstreamPending_ = downPending;

    lastUpstreamPending_ = upPending;

    auto idleSeconds =
        std::chrono::duration_cast<
            std::chrono::seconds
        >(
            now - lastActivity_
        ).count();

    if (idleSeconds >= IDLE_TIMEOUT_SECONDS)
    {
        std::cout
            << "Tunnel idle timeout"
            << std::endl;

        teardown();
    }
}

void Tunnel::teardown()
{
    loop_->assertInLoopThread();

    if (closing_)
    {
        return;
    }

    auto self = weak_from_this().lock();

    closing_ = true;

    if (idleTimerId_ != 0)
    {
        loop_->cancelTimer(idleTimerId_);

        idleTimerId_ = 0;
    }

    // 关闭上游连接或取消未完成的主动连接
    client_->stop();

    // 关闭下游连接
    if (downstream_)
    {
        downstream_->forceClose();
    }

    upstream_.reset();

    downstream_.reset();

    // 通知 ProxyServer 删除当前 Tunnel
    auto callback = std::move(closeCallback_);

    if (callback)
    {
        callback();
    }
}