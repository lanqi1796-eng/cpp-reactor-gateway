#pragma once
#include "UpstreamCluster.h"
#include <array>
#include <map>
#include <unordered_map>
struct Metrics {
    uint64_t requests=0,finished=0,aborted=0,limited=0,timeouts=0;
    uint64_t connectionRejected=0;
    uint64_t backpressurePauses=0;size_t peakPending=0;
    std::map<int,uint64_t> statuses;
    static constexpr std::array<double,9> bounds{0.001,0.005,0.01,0.025,0.05,0.1,0.5,1,5};
    std::array<uint64_t,bounds.size()> buckets{};
    double durationSum=0;
    void record(int status,bool drained,double seconds);
    std::string render(size_t connections,size_t sessions,const std::unordered_map<std::string,UpstreamCluster>& clusters)const;
};
