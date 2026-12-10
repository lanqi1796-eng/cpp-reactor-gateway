#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <optional>

struct Route {
    std::string prefix;
    std::string clusterName;
};

class RouteTable {
public:
    // 插入时排序，始终保持最长前缀优先。
    void addRoute(Route route);
    std::optional<Route> match(std::string_view path) const;
    static bool validPath(std::string_view path);
    size_t size() const { return routes_.size(); }
private:
    std::vector<Route> routes_;
};
