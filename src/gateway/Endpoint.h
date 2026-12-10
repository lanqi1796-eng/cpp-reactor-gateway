#pragma once
#include <netinet/in.h>
#include <string>
#include <cstdint>

struct Endpoint {
    std::string ip;
    uint16_t port = 0;
    int weight = 1;
    bool enabled = true;
    sockaddr_in address{};
    bool healthy = true;
    unsigned consecutiveFailures=0, consecutiveSuccesses=0;
    bool available() const { return enabled && healthy; }
};
