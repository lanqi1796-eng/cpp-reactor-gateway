#pragma once
#include "TokenBucket.h"
#include "GovernanceConfig.h"
class RateLimiter {
public:
    explicit RateLimiter(RateOptions options):enabled_(options.enabled),bucket_(options.rate,options.burst){}
    bool allow(){return !enabled_||bucket_.tryAcquire();}
private: bool enabled_;TokenBucket bucket_;
};
