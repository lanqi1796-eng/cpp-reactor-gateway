#pragma once
#include "LoadBalancer.h"
#include <string>
#include <vector>
#include <optional>

class UpstreamCluster {
public:
    explicit UpstreamCluster(std::string name, LoadBalancer::Strategy strategy=LoadBalancer::Strategy::RoundRobin);
    void addEndpoint(Endpoint endpoint);
    std::optional<Endpoint> selectEndpoint();
    const std::string& name() const {return name_;}
    size_t size() const {return endpoints_.size();}
    const std::vector<Endpoint>& endpoints() const {return endpoints_;}
    void reportHealth(size_t index,bool success,unsigned failThreshold,unsigned successThreshold);
private:
    std::string name_;
    std::vector<Endpoint> endpoints_;
    LoadBalancer loadBalancer_;
};
