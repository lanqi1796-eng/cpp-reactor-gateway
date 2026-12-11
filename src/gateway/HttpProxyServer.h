#pragma once
#include "ProxySession.h"
#include "GatewayConfig.h"
#include "HealthChecker.h"
#include "RateLimiter.h"
#include "Metrics.h"
#include "MetricsServer.h"
#include "AccessLogger.h"
#include <unordered_map>
class HttpProxyServer: public std::enable_shared_from_this<HttpProxyServer> {
public:
    HttpProxyServer(EventLoop* loop,const sockaddr_in& listenAddr,const sockaddr_in& upstreamAddr,double timeoutSeconds=30.0);
    HttpProxyServer(EventLoop* loop,GatewayConfig config);
    ~HttpProxyServer();
    void start();
    void stop();
    size_t connectionCount()const{return clients_.size();}
private:
    struct Client {
        std::shared_ptr<Connection> conn;
        std::shared_ptr<ProxySession> session;
        TimerId timer=0;
        bool responding=false;
        bool counted=false;
        AccessEntry access;
        std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    };
    void acceptConnections();
    void addClient(int fd);
    void onMessage(uint64_t id,Buffer& buffer);
    void onPeerEof(uint64_t id);
    void onClose(uint64_t id);
    void sendError(uint64_t id,int status,const std::string& reason,bool head=false);
    void cancelTimer(Client& client);
    EventLoop* loop_;
    sockaddr_in listenAddr_;
    RouteTable routeTable_;
    std::unordered_map<std::string,UpstreamCluster> clusters_;
    GovernanceOptions governance_;
    RateLimiter limiter_;
    Metrics metrics_;
    AccessLogger logger_;
    std::shared_ptr<HealthChecker> health_;
    std::shared_ptr<MetricsServer> metricsServer_;
    TimerId logTimer_=0;
    void record(Client& client);
    std::string renderMetrics()const;
    int listenFd_=-1;
    std::shared_ptr<Channel> listenChannel_;
    std::unordered_map<uint64_t,Client> clients_;
    uint64_t nextId_=1;
};
