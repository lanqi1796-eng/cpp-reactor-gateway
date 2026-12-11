#pragma once
#include "Endpoint.h"
#include <optional>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <string_view>

class LoadBalancer {
public:
    enum class Strategy { RoundRobin, SmoothWeightedRoundRobin };
    explicit LoadBalancer(Strategy strategy=Strategy::RoundRobin):strategy_(strategy){}
    static Strategy parseStrategy(std::string_view name);
    // 调用者保证 endpoints 的顺序与成员关系固定；变化时调用 reset。
    std::optional<size_t> select(const std::vector<Endpoint>& endpoints);
    void reset();
private:
    Strategy strategy_;
    size_t next_=0;
    std::vector<int64_t> currentWeights_;
};
