
#pragma once

#include "TcpClient.h"
#include "Connection.h"
#include "Buffer.h"
#include "TimerQueue.h"

#include <memory>
#include <functional>
#include <chrono>
#include <cstddef>

class EventLoop;

class Tunnel :
    public std::enable_shared_from_this<Tunnel>
{
public:
    using ConnectionPtr =
        std::shared_ptr<Connection>;

    using CloseCallback =
        std::function<void()>;

    Tunnel(
        EventLoop* loop,
        const sockaddr_in& upstreamAddr,
        ConnectionPtr downstream
    );

    ~Tunnel() = default;

    Tunnel(const Tunnel&) = delete;
    Tunnel& operator=(const Tunnel&) = delete;

    void setup();

    void connect();

    void disconnect();

    void setCloseCallback(CloseCallback cb);

private:
    // 上游连接建立回调
    void onUpstreamConnected(
        const ConnectionPtr& conn
    );

    // 下游消息回调
    void onDownstreamMessage(
        Connection* conn,
        Buffer& buffer
    );

    // 上游消息回调
    void onUpstreamMessage(
        Connection* conn,
        Buffer& buffer
    );

    // 绑定高水位、写完成及半关闭回调
    void bindConnectionCallbacks(
        const ConnectionPtr& conn,
        bool upstream
    );

    // 双向数据转发
    void pump(bool fromDownstream);

    // 高水位回调
    void onHighWaterMark(
        bool upstream,
        size_t bytes
    );

    // 写完成回调
    void onWriteComplete(bool upstream);

    // TCP 对端半关闭
    void onPeerShutdown(bool upstream);

    // TCP 连接完全关闭
    void onConnectionClosed();

    void onConnectError(int error);

    // 检查双向传输是否结束
    void maybeFinish();

    // 空闲连接检测
    void onIdleCheck();

    void teardown();

private:
    static constexpr size_t HIGH_WATER_MARK =
        1024 * 1024;

    static constexpr size_t TRANSFER_CHUNK =
        64 * 1024;

    static constexpr int IDLE_TIMEOUT_SECONDS =
        60;

private:
    EventLoop* loop_;

    std::shared_ptr<TcpClient> client_;

    ConnectionPtr downstream_;

    ConnectionPtr upstream_;

    CloseCallback closeCallback_;

    bool setupDone_ = false;

    bool closing_ = false;

    // 是否已经收到对应方向的 FIN
    bool downstreamEof_ = false;

    bool upstreamEof_ = false;

    // 是否已经请求关闭对应写方向
    bool downstreamFinRequested_ = false;

    bool upstreamFinRequested_ = false;

    TimerId idleTimerId_ = 0;

    std::chrono::steady_clock::time_point
        lastActivity_ =
            std::chrono::steady_clock::now();

    size_t lastDownstreamPending_ = 0;

    size_t lastUpstreamPending_ = 0;
};