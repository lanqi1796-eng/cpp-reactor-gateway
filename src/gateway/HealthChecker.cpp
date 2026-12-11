#include "HealthChecker.h"
#include <unistd.h>
void HealthChecker::start(){
    loop_->assertInLoopThread();if(running_||!options_.enabled)return;running_=true;
    auto weak=weak_from_this();timer_=loop_->runEvery(options_.interval,[weak]{if(auto s=weak.lock())s->checkAll();});checkAll();
}
void HealthChecker::checkAll(){
    if(!running_)return;
    for(auto& [name,cluster]:clusters_)for(size_t i=0;i<cluster.size();++i){
        const auto& e=cluster.endpoints()[i];Key key{name,i};if(!e.enabled||probes_.count(key))continue;
        auto probe=std::make_shared<Connector>(loop_,e.address,options_.timeout);auto weak=weak_from_this();
        probe->setNewConnectionCallback([weak,key](int fd){::close(fd);if(auto s=weak.lock())s->result(key,true);});
        probe->setErrorCallback([weak,key](int){if(auto s=weak.lock())s->result(key,false);});
        probes_.emplace(key,probe);try{probe->start();}catch(...){result(key,false);}
    }
}
void HealthChecker::result(const Key& key,bool ok){
    auto it=probes_.find(key);if(it==probes_.end())return;auto hold=std::move(it->second);probes_.erase(it);hold->stop();
    if(running_)clusters_.at(key.first).reportHealth(key.second,ok,options_.failures,options_.successes);
}
void HealthChecker::stop(){
    loop_->assertInLoopThread();running_=false;if(timer_){loop_->cancelTimer(timer_);timer_=0;}
    for(auto& item:probes_)item.second->stop();
    probes_.clear();
}
