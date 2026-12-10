
#pragma once

#include "Tunnel.h"

#include <memory>
#include <unordered_map>
#include <netinet/in.h>
#include <cstdint>

class EventLoop;
class Channel;

class ProxyServer :
    public std::enable_shared_from_this<ProxyServer>
{
public:
    ProxyServer(
        EventLoop* loop,
        const sockaddr_in& listenAddr,
        const sockaddr_in& upstreamAddr
    );

    ~ProxyServer();

    ProxyServer(const ProxyServer&) = delete;
    ProxyServer& operator=(const ProxyServer&) = delete;

    // 启动代理服务器
    void start();

    // 停止代理服务器
    void stop();

    // 当前活跃代理会话数量
    size_t connectionCount() const;

private:
    void acceptNewConnections();

    void onNewConnection(int fd);

    void removeTunnel(uint64_t sessionId);

private:
    EventLoop* loop_;

    sockaddr_in listenAddr_;

    sockaddr_in upstreamAddr_;

    int listenFd_ = -1;

    std::shared_ptr<Channel> listenChannel_;

    // 保存所有活跃代理会话
    std::unordered_map<
        uint64_t,
        std::shared_ptr<Tunnel>
    > tunnels_;

    uint64_t nextSessionId_ = 1;

    bool running_ = false;
};