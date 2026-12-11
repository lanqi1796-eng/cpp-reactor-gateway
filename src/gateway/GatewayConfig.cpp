#include "GatewayConfig.h"
#include <json-c/json.h>
#include <arpa/inet.h>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <cmath>
#include <initializer_list>
#include <algorithm>
#include <cctype>

namespace {
using J=json_object;
[[noreturn]] void invalid(const std::string& msg){throw std::invalid_argument("config: "+msg);}
void type(J* j,json_type expected,const char* name){if(!j||!json_object_is_type(j,expected))invalid(std::string(name)+": unexpected type");}
J* field(J* obj,const char* key,bool required=true){type(obj,json_type_object,"object");J* v=nullptr;if(!json_object_object_get_ex(obj,key,&v)){if(required)invalid(std::string("missing ")+key);return nullptr;}if(!v)invalid(std::string("null ")+key);return v;}
void keys(J* obj,std::initializer_list<std::string_view> allowed){type(obj,json_type_object,"object");json_object_object_foreach(obj,key,val){(void)val;if(std::find(allowed.begin(),allowed.end(),std::string_view(key))==allowed.end())invalid(std::string("unknown field ")+key);}}
std::string str(J* j,const char* name){type(j,json_type_string,name);std::string s(json_object_get_string(j),json_object_get_string_len(j));if(s.empty()||s.size()>4096||s.find('\0')!=s.npos)invalid(std::string("invalid ")+name);return s;}
int number(J* j,const char* name,int lo,int hi){type(j,json_type_int,name);auto n=json_object_get_int64(j);if(n<lo||n>hi)invalid(std::string("out of range ")+name);return static_cast<int>(n);}
size_t arraySize(J* j,const char* name,size_t max){type(j,json_type_array,name);auto n=json_object_array_length(j);if(n==0||n>max)invalid(std::string("invalid array size: ")+name);return n;}
sockaddr_in addr(const std::string& ip,int port){sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);if(::inet_pton(AF_INET,ip.c_str(),&a.sin_addr)!=1)invalid("invalid IPv4: "+ip);return a;}
std::string ipString(const sockaddr_in& a){char ip[INET_ADDRSTRLEN]{};if(!::inet_ntop(AF_INET,&a.sin_addr,ip,sizeof(ip)))invalid("invalid address");return ip;}
void checkSelf(const sockaddr_in& listen,const sockaddr_in& backend){
    // 保守地拒绝通配监听下的所有同端口后端，以及 loopback 别名。
    auto isLoop=[](const sockaddr_in& a){return (ntohl(a.sin_addr.s_addr)>>24)==127;};
    if(listen.sin_port==backend.sin_port&&(listen.sin_addr.s_addr==INADDR_ANY||listen.sin_addr.s_addr==backend.sin_addr.s_addr||(isLoop(listen)&&isLoop(backend))))invalid("upstream cannot be the gateway itself");
}
void checkTimeout(double v){if(!std::isfinite(v)||v<=0||v>3600)invalid("timeout_seconds out of range (0,3600]");}
double real(J* j,const char* name,double lo,double hi){if(!json_object_is_type(j,json_type_double)&&!json_object_is_type(j,json_type_int))invalid(std::string("invalid number ")+name);double v=json_object_get_double(j);if(!std::isfinite(v)||v<lo||v>hi)invalid(std::string("out of range ")+name);return v;}
bool boolean(J* j,const char* name){type(j,json_type_boolean,name);return json_object_get_boolean(j);}
void nameCheck(const std::string& n){if(n.size()>128||!std::all_of(n.begin(),n.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='-'||c=='.';}))invalid("invalid cluster name: "+n);}
}
GatewayConfig GatewayConfig::load(const std::string& filename){
    std::ifstream file(filename,std::ios::binary);if(!file)invalid("cannot open "+filename);
    constexpr size_t max=1024*1024;
    std::string bytes(max+1,'\0');file.read(bytes.data(),bytes.size());auto n=file.gcount();if(file.bad()||n<=0||static_cast<size_t>(n)>max)invalid("empty, unreadable or oversized file");bytes.resize(n);
    std::unique_ptr<json_tokener,decltype(&json_tokener_free)> tok(json_tokener_new_ex(32),json_tokener_free);if(!tok)throw std::bad_alloc();
    json_tokener_set_flags(tok.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    std::unique_ptr<J,decltype(&json_object_put)> root(json_tokener_parse_ex(tok.get(),bytes.data(),static_cast<int>(bytes.size())),json_object_put);
    if(json_tokener_get_error(tok.get())!=json_tokener_success||!root)invalid(std::string("JSON parse failed: ")+json_tokener_error_desc(json_tokener_get_error(tok.get())));
    auto end=json_tokener_get_parse_end(tok.get());if(bytes.find_first_not_of(" \t\r\n",end)!=std::string::npos)invalid("trailing data");
    keys(root.get(),{"listen","timeout_seconds","routes","clusters","health_check","timeouts","rate_limit","access_log","metrics","backpressure","limits"});GatewayConfig cfg;
    auto l=field(root.get(),"listen");keys(l,{"ip","port"});cfg.listenAddr=addr(str(field(l,"ip"),"listen.ip"),number(field(l,"port"),"listen.port",1,65535));
    if(auto t=field(root.get(),"timeout_seconds",false)){if(!json_object_is_type(t,json_type_double)&&!json_object_is_type(t,json_type_int))invalid("invalid timeout type");cfg.timeoutSeconds=json_object_get_double(t);checkTimeout(cfg.timeoutSeconds);}
    auto& g=cfg.governance;g.timeouts.total=cfg.timeoutSeconds;
    if(auto j=field(root.get(),"limits",false)){
        keys(j,{"max_clients"});
        if(auto v=field(j,"max_clients",false))g.maxClients=number(v,"limits.max_clients",1,4096);
    }
    if(auto j=field(root.get(),"health_check",false)){
        keys(j,{"enabled","interval_seconds","timeout_seconds","unhealthy_threshold","healthy_threshold"});
        if(auto v=field(j,"enabled",false))g.health.enabled=boolean(v,"health.enabled");
        if(auto v=field(j,"interval_seconds",false))g.health.interval=real(v,"health.interval",0.05,3600);
        if(auto v=field(j,"timeout_seconds",false))g.health.timeout=real(v,"health.timeout",0.01,3600);
        if(auto v=field(j,"unhealthy_threshold",false))g.health.failures=number(v,"health.failures",1,100);
        if(auto v=field(j,"healthy_threshold",false))g.health.successes=number(v,"health.successes",1,100);
    }
    if(auto j=field(root.get(),"timeouts",false)){
        keys(j,{"connect_seconds","request_write_seconds","first_byte_seconds","read_idle_seconds","total_seconds","downstream_write_seconds"});
        if(auto v=field(j,"connect_seconds",false))g.timeouts.connect=real(v,"connect",0.01,3600);
        if(auto v=field(j,"request_write_seconds",false))g.timeouts.requestWrite=real(v,"request_write",0.01,3600);
        if(auto v=field(j,"first_byte_seconds",false))g.timeouts.firstByte=real(v,"first_byte",0.01,3600);
        if(auto v=field(j,"read_idle_seconds",false))g.timeouts.readIdle=real(v,"read_idle",0.01,3600);
        if(auto v=field(j,"total_seconds",false)){g.timeouts.total=real(v,"total",0.01,3600);cfg.timeoutSeconds=g.timeouts.total;}
        if(auto v=field(j,"downstream_write_seconds",false))g.timeouts.downstreamWrite=real(v,"downstream_write",0.01,3600);
    }
    if(auto j=field(root.get(),"rate_limit",false)){
        keys(j,{"enabled","rate","burst"});if(auto v=field(j,"enabled",false))g.rate.enabled=boolean(v,"rate.enabled");
        if(auto v=field(j,"rate",false))g.rate.rate=real(v,"rate",0.01,1000000);
        if(auto v=field(j,"burst",false))g.rate.burst=real(v,"burst",1,1000000);
    }
    if(auto j=field(root.get(),"access_log",false)){keys(j,{"enabled","path"});if(auto v=field(j,"enabled",false))g.accessLog=boolean(v,"access_log.enabled");if(auto v=field(j,"path",false))g.logPath=str(v,"access_log.path");}
    if(auto j=field(root.get(),"metrics",false)){keys(j,{"enabled","port"});if(auto v=field(j,"enabled",false))g.metrics=boolean(v,"metrics.enabled");if(auto v=field(j,"port",false))g.metricsPort=number(v,"metrics.port",1,65535);}
    if(auto j=field(root.get(),"backpressure",false)){
        keys(j,{"stream_fixed_length","max_stream_body_bytes"});
        if(auto v=field(j,"stream_fixed_length",false))g.backpressure.streamFixedLength=boolean(v,"stream_fixed_length");
        if(auto v=field(j,"max_stream_body_bytes",false))g.backpressure.maxBody=number(v,"max_stream_body_bytes",1048576,268435456);
    }
    auto cs=field(root.get(),"clusters");auto nc=arraySize(cs,"clusters",256);
    for(size_t i=0;i<nc;++i){
        auto c=json_object_array_get_idx(cs,i);keys(c,{"name","strategy","servers"});auto name=str(field(c,"name"),"cluster.name");nameCheck(name);
        auto strategy=LoadBalancer::Strategy::RoundRobin;if(auto s=field(c,"strategy",false))strategy=LoadBalancer::parseStrategy(str(s,"strategy"));
        UpstreamCluster cluster(name,strategy);auto ss=field(c,"servers");auto ns=arraySize(ss,"servers",256);
        for(size_t j=0;j<ns;++j){
            auto s=json_object_array_get_idx(ss,j);keys(s,{"ip","port","weight","enabled"});Endpoint e;
            e.ip=str(field(s,"ip"),"server.ip");e.port=number(field(s,"port"),"server.port",1,65535);
            if(auto w=field(s,"weight",false))e.weight=number(w,"weight",1,10000);
            if(auto en=field(s,"enabled",false)){type(en,json_type_boolean,"enabled");e.enabled=json_object_get_boolean(en);}
            checkSelf(cfg.listenAddr,addr(e.ip,e.port));cluster.addEndpoint(std::move(e));
        }
        if(!cfg.clusters.emplace(name,std::move(cluster)).second)invalid("duplicate cluster: "+name);
    }
    auto rs=field(root.get(),"routes");auto nr=arraySize(rs,"routes",4096);
    for(size_t i=0;i<nr;++i){auto r=json_object_array_get_idx(rs,i);keys(r,{"prefix","cluster"});Route route{str(field(r,"prefix"),"prefix"),str(field(r,"cluster"),"cluster")};if(!cfg.clusters.count(route.clusterName))invalid("unknown cluster: "+route.clusterName);cfg.routeTable.addRoute(std::move(route));}
    if(cfg.governance.health.enabled){size_t count=0;for(const auto& item:cfg.clusters)count+=item.second.size();if(count>256)invalid("health check supports at most 256 endpoints");}
    return cfg;
}
GatewayConfig GatewayConfig::singleUpstream(const sockaddr_in& listen,const sockaddr_in& backend,double timeout){
    checkSelf(listen,backend);checkTimeout(timeout);GatewayConfig cfg;cfg.listenAddr=listen;cfg.timeoutSeconds=timeout;cfg.governance.timeouts.total=timeout;
    UpstreamCluster cluster("default");Endpoint e;e.ip=ipString(backend);e.port=ntohs(backend.sin_port);cluster.addEndpoint(std::move(e));cfg.clusters.emplace("default",std::move(cluster));cfg.routeTable.addRoute({"/","default"});return cfg;
}
