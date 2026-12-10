#pragma once
#include "GovernanceConfig.h"
#include "UpstreamCluster.h"
#include "Connector.h"
#include "EventLoop.h"
#include <map>
#include <unordered_map>
class HealthChecker: public std::enable_shared_from_this<HealthChecker> {
public:
    using Clusters=std::unordered_map<std::string,UpstreamCluster>;
    HealthChecker(EventLoop* loop,Clusters& clusters,HealthOptions options):loop_(loop),clusters_(clusters),options_(options){}
    ~HealthChecker(){stop();}
    void start(); void stop();
private:
    using Key=std::pair<std::string,size_t>;
    void checkAll(); void result(const Key&,bool);
    EventLoop* loop_; Clusters& clusters_; HealthOptions options_;
    TimerId timer_=0; bool running_=false;
    std::map<Key,std::shared_ptr<Connector>> probes_;
};
