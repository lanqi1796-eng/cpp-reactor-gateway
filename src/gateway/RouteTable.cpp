#include "RouteTable.h"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {
int hex(char c) {
    if(c>='0'&&c<='9') return c-'0';
    if(c>='a'&&c<='f') return c-'a'+10;
    if(c>='A'&&c<='F') return c-'A'+10;
    return -1;
}
}
// 保守策略：拒绝可能在后端被再次解释成路径分隔符或点段的编码。
// 允许普通百分号编码（例如 UTF-8），不对路径做解码或重写。
bool RouteTable::validPath(std::string_view path) {
    if(path.empty()||path.front()!='/'||path.find("//")!=path.npos) return false;
    size_t start=1;
    for(size_t i=1;i<=path.size();++i) {
        if(i==path.size()||path[i]=='/') {
            auto segment=path.substr(start,i-start);
            if(segment=="."||segment=="..") return false;
            start=i+1;
            continue;
        }
        unsigned char c=path[i];
        if(c<=32||c>=127||c=='\\'||c=='?'||c=='#'||c==';') return false;
        if(c=='%') {
            if(i+2>=path.size()) return false;
            int a=hex(path[i+1]),b=hex(path[i+2]);
            if(a<0||b<0) return false;
            int decoded=a*16+b;
            // 拒绝 ASCII 百分号编码，避免不同路径规范化策略产生歧义。
            if(decoded<128) return false;
            i+=2;
        }
    }
    return true;
}
void RouteTable::addRoute(Route route) {
    while(route.prefix.size()>1&&route.prefix.back()=='/') route.prefix.pop_back();
    if(!validPath(route.prefix)||route.clusterName.empty()) throw std::invalid_argument("invalid route");
    for(const auto& old:routes_) if(old.prefix==route.prefix) throw std::invalid_argument("duplicate route: "+route.prefix);
    routes_.push_back(std::move(route));
    std::sort(routes_.begin(),routes_.end(),[](const Route& a,const Route& b){return a.prefix.size()>b.prefix.size();});
}
std::optional<Route> RouteTable::match(std::string_view path) const {
    if(!validPath(path)) return std::nullopt;
    for(const auto& route:routes_) {
        const auto& p=route.prefix;
        if(p=="/"||path==p||(path.size()>p.size()&&path.substr(0,p.size())==p&&path[p.size()]=='/')) return route;
    }
    return std::nullopt;
}
