#include "LoadBalancer.h"
#include <stdexcept>

LoadBalancer::Strategy LoadBalancer::parseStrategy(std::string_view name) {
    if(name=="round_robin") return Strategy::RoundRobin;
    if(name=="weighted_round_robin"||name=="smooth_weighted_round_robin") return Strategy::SmoothWeightedRoundRobin;
    throw std::invalid_argument("unknown load balancing strategy");
}
void LoadBalancer::reset() { next_=0;currentWeights_.clear(); }
std::optional<size_t> LoadBalancer::select(const std::vector<Endpoint>& endpoints) {
    if(endpoints.empty()) return std::nullopt;
    if(strategy_==Strategy::RoundRobin) {
        for(size_t i=0;i<endpoints.size();++i) {
            size_t index=next_%endpoints.size();
            next_=(index+1)%endpoints.size();
            if(endpoints[index].available()) return index;
        }
        return std::nullopt;
    }
    if(currentWeights_.size()!=endpoints.size()) currentWeights_.assign(endpoints.size(),0);
    int64_t total=0;
    std::optional<size_t> best;
    for(size_t i=0;i<endpoints.size();++i) {
        const auto& endpoint=endpoints[i];
        if(!endpoint.available()) { currentWeights_[i]=0;continue; }
        if(endpoint.weight<1||endpoint.weight>10000) throw std::invalid_argument("invalid endpoint weight");
        currentWeights_[i]+=endpoint.weight;
        total+=endpoint.weight;
        if(!best||currentWeights_[i]>currentWeights_[*best]) best=i;
    }
    if(best) currentWeights_[*best]-=total;
    return best;
}
