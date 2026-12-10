#pragma once
#include <chrono>
#include <algorithm>
#include <cmath>
#include <stdexcept>
class TokenBucket {
public:
    using Clock=std::chrono::steady_clock;
    TokenBucket(double rate,double burst,Clock::time_point now=Clock::now()):rate_(rate),capacity_(burst),tokens_(burst),last_(now){if(!std::isfinite(rate)||!std::isfinite(burst)||rate<=0||burst<1)throw std::invalid_argument("invalid token bucket");}
    bool tryAcquire(Clock::time_point now=Clock::now()){
        if(now>last_){tokens_=std::min(capacity_,tokens_+std::chrono::duration<double>(now-last_).count()*rate_);last_=now;}
        if(tokens_<1)return false;
        tokens_-=1;return true;
    }
private: double rate_,capacity_,tokens_;Clock::time_point last_;
};
