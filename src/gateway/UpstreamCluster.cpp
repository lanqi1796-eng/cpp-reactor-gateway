#include "UpstreamCluster.h"
#include <arpa/inet.h>
#include <stdexcept>
#include <utility>

UpstreamCluster::UpstreamCluster(std::string name,LoadBalancer::Strategy strategy)
    :name_(std::move(name)),loadBalancer_(strategy) {
    if(name_.empty()) throw std::invalid_argument("empty cluster name");
}
void UpstreamCluster::addEndpoint(Endpoint endpoint) {
    if(endpoints_.size()>=256||endpoint.port==0||endpoint.weight<1||endpoint.weight>10000) throw std::invalid_argument("invalid endpoint or endpoint limit exceeded");
    endpoint.address={};endpoint.address.sin_family=AF_INET;endpoint.address.sin_port=htons(endpoint.port);
    if(endpoint.ip.find('\0')!=std::string::npos||::inet_pton(AF_INET,endpoint.ip.c_str(),&endpoint.address.sin_addr)!=1||endpoint.address.sin_addr.s_addr==INADDR_ANY) throw std::invalid_argument("invalid upstream IPv4: "+endpoint.ip);
    for(const auto& e:endpoints_) if(e.address.sin_addr.s_addr==endpoint.address.sin_addr.s_addr&&e.port==endpoint.port) throw std::invalid_argument("duplicate endpoint in cluster: "+name_);
    endpoints_.push_back(std::move(endpoint));loadBalancer_.reset();
}
std::optional<Endpoint> UpstreamCluster::selectEndpoint() {
    auto index=loadBalancer_.select(endpoints_);
    if(!index) return std::nullopt;
    return endpoints_[*index]; // 返回副本，不暴露内部 vector 的指针。
}

void UpstreamCluster::reportHealth(size_t index,bool success,unsigned failThreshold,unsigned successThreshold) {
    auto& e=endpoints_.at(index); if(!e.enabled)return;
    bool old=e.healthy;
    if(success){e.consecutiveFailures=0;if(e.consecutiveSuccesses<successThreshold)++e.consecutiveSuccesses;if(e.consecutiveSuccesses>=successThreshold)e.healthy=true;}
    else{e.consecutiveSuccesses=0;if(e.consecutiveFailures<failThreshold)++e.consecutiveFailures;if(e.consecutiveFailures>=failThreshold)e.healthy=false;}
    if(old!=e.healthy)loadBalancer_.reset();
}
