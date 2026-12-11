#pragma once
#include "RouteTable.h"
#include "GovernanceConfig.h"
#include "UpstreamCluster.h"
#include <unordered_map>

struct GatewayConfig {
    sockaddr_in listenAddr{};
    double timeoutSeconds=30.0;
    GovernanceOptions governance;
    RouteTable routeTable;
    std::unordered_map<std::string,UpstreamCluster> clusters;
    static GatewayConfig load(const std::string& filename);
    static GatewayConfig singleUpstream(const sockaddr_in& listen,const sockaddr_in& backend,double timeout);
};
