#include "GatewayConfig.h"
#include <iostream>
#include <stdexcept>
#include <array>
#include <fstream>
#include <unistd.h>
#include <cstdio>
#include <functional>

namespace {
int checks=0;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);++checks;}
void throws(const std::function<void()>& f,const char* message){try{f();}catch(const std::exception&){++checks;return;}throw std::runtime_error(message);}
Endpoint endpoint(int port,int weight=1,bool enabled=true){Endpoint e;e.ip="127.0.0.1";e.port=port;e.weight=weight;e.enabled=enabled;return e;}
}
int main(){try {
    RouteTable routes;routes.addRoute({"/api","api"});routes.addRoute({"/api/user/","user"});routes.addRoute({"/api/user/admin","admin"});
    check(routes.match("/api/user/admin/list")->clusterName=="admin","longest prefix");
    check(routes.match("/api/user")->clusterName=="user","exact");
    check(routes.match("/api/user/")->clusterName=="user","trailing slash");
    check(routes.match("/api/user123")->clusterName=="api","segment boundary");
    check(!routes.match("/unknown"),"not found");
    throws([&]{routes.addRoute({"/api/user","duplicate"});},"duplicate route");
    throws([&]{routes.addRoute({"bad","bad"});},"invalid prefix");
    for(auto path:{"/api/../user","/api/%2fuser","/api/%252e","/api//user","/api/%xx","/api\\user","/api/a;b","/api/%75ser"})check(!RouteTable::validPath(path),"unsafe path");
    check(RouteTable::validPath("/api/%E4%B8%AD"),"non-ASCII encoded path");
    routes.addRoute({"/","default"});check(routes.match("/unknown")->clusterName=="default","root fallback");
    UpstreamCluster rr("rr");check(!rr.selectEndpoint(),"empty cluster");rr.addEndpoint(endpoint(9001));rr.addEndpoint(endpoint(9002));rr.addEndpoint(endpoint(9003,1,false));
    int a=0,b=0;for(int i=0;i<1000;++i){auto e=rr.selectEndpoint();if(e->port==9001)++a;else if(e->port==9002)++b;else throw std::runtime_error("disabled selected");}check(a==500&&b==500,"round robin 500:500");
    UpstreamCluster rr2("rr2");rr2.addEndpoint(endpoint(9001));rr2.addEndpoint(endpoint(9002));check(rr.selectEndpoint()->port==9001&&rr.selectEndpoint()->port==9002&&rr2.selectEndpoint()->port==9001,"independent state");
    throws([&]{rr.addEndpoint(endpoint(9001));},"duplicate endpoint");
    throws([&]{rr.addEndpoint(endpoint(9004,0));},"invalid weight");
    UpstreamCluster w("weighted",LoadBalancer::Strategy::SmoothWeightedRoundRobin);
    w.addEndpoint(endpoint(9001,5));w.addEndpoint(endpoint(9002,3));w.addEndpoint(endpoint(9003,2));w.addEndpoint(endpoint(9004,100,false));
    std::array<int,3> counts{};std::vector<int> sequence;for(int i=0;i<1000;++i){int p=w.selectEndpoint()->port-9001;if(p<0||p>2)throw std::runtime_error("disabled weighted selected");++counts[p];if(i<10)sequence.push_back(p);}
    check(counts==std::array<int,3>{500,300,200},"weighted ratio 5:3:2");check(sequence==std::vector<int>{0,1,2,0,0,1,0,2,1,0},"smooth sequence");
    UpstreamCluster off("off");off.addEndpoint(endpoint(9001,1,false));check(!off.selectEndpoint(),"disabled all");
    UpstreamCluster offw("offw",LoadBalancer::Strategy::SmoothWeightedRoundRobin);offw.addEndpoint(endpoint(9001,1,false));check(!offw.selectEndpoint(),"weighted disabled all");
    throws([]{LoadBalancer::parseStrategy("invalid");},"unknown strategy");
    std::cout<<checks<<" routing / balancing checks passed; RR="<<a<<':'<<b<<" SWRR="<<counts[0]<<':'<<counts[1]<<':'<<counts[2]<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
