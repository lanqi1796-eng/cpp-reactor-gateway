#include "TokenBucket.h"
#include "UpstreamCluster.h"
#include "Metrics.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
void check(bool ok,const char* label){if(!ok)throw std::runtime_error(label);std::cout<<"PASS "<<label<<'\n';}
int main(){
    using namespace std::chrono;
    TokenBucket::Clock::time_point now{};TokenBucket bucket(2,3,now);
    check(bucket.tryAcquire(now)&&bucket.tryAcquire(now)&&bucket.tryAcquire(now)&&!bucket.tryAcquire(now),"burst limit");
    check(!bucket.tryAcquire(now+milliseconds(250))&&bucket.tryAcquire(now+milliseconds(500)),"fractional refill");
    check(bucket.tryAcquire(now+seconds(100))&&bucket.tryAcquire(now+seconds(100))&&bucket.tryAcquire(now+seconds(100))&&!bucket.tryAcquire(now+seconds(100)),"refill capped");
    UpstreamCluster c("a");Endpoint a;a.ip="127.0.0.1";a.port=9001;c.addEndpoint(a);a.port=9002;c.addEndpoint(a);
    c.reportHealth(0,false,2,2);check(c.endpoints()[0].available(),"failure threshold not reached");c.reportHealth(0,false,2,2);check(!c.endpoints()[0].available(),"eject after threshold");
    for(int i=0;i<10;++i)check(c.selectEndpoint()->port==9002,"skip unhealthy");
    c.reportHealth(0,true,2,2);check(!c.endpoints()[0].available(),"recovery threshold not reached");c.reportHealth(0,true,2,2);check(c.endpoints()[0].available(),"recover after threshold");
    c.reportHealth(0,false,1,2);c.reportHealth(1,false,1,2);check(!c.selectEndpoint(),"no available node");
    Metrics m;m.requests=3;m.record(200,true,0.002);m.record(429,true,0.005);m.record(504,false,1.2);
    check(m.finished==3&&m.aborted==1&&m.limited==1&&m.timeouts==1,"counter semantics");
    check(m.buckets[0]==0&&m.buckets[1]==2&&m.buckets.back()==3,"cumulative histogram");
}
