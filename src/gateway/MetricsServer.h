#pragma once
#include "Connection.h"
#include <unordered_map>
class MetricsServer:public std::enable_shared_from_this<MetricsServer>{
public:
    MetricsServer(EventLoop* loop,int port,std::function<std::string()> render):loop_(loop),port_(port),render_(std::move(render)){}
    ~MetricsServer(){stop();} void start();void stop();
private:
    struct Client{std::shared_ptr<Connection> conn;TimerId timer=0;bool sent=false;};
    void acceptClients();void onMessage(uint64_t id,Buffer& b);void closeClient(uint64_t id);
    EventLoop* loop_;int port_,fd_=-1;std::function<std::string()> render_;std::shared_ptr<Channel> channel_;
    std::unordered_map<uint64_t,Client> clients_;uint64_t next_=1;
};
