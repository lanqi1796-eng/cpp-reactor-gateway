#pragma once
#include <string>
#include <cstddef>
struct HealthOptions { bool enabled=false; double interval=5, timeout=1; unsigned failures=3, successes=2; };
struct TimeoutOptions { double connect=3, firstByte=10, readIdle=15, total=30, downstreamWrite=15, requestWrite=5; };
struct RateOptions { bool enabled=false; double rate=100, burst=200; };
struct BackpressureOptions { bool streamFixedLength=false; size_t maxBody=64u*1024*1024; };
struct GovernanceOptions {
    // Keep the Stage 4 default; opt into a larger capacity explicitly.
    size_t maxClients=64;
    BackpressureOptions backpressure;
    HealthOptions health;
    TimeoutOptions timeouts;
    RateOptions rate;
    bool accessLog=false, metrics=false;
    std::string logPath="logs/access.log";
    int metricsPort=9090;
};
