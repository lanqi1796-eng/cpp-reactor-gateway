#pragma once
#include <fstream>
#include <string>
#include <cstdint>
struct AccessEntry {uint64_t id=0;std::string method,path,cluster,upstream,error;int status=0;double seconds=0;bool drained=false;size_t responseBytes=0;};
class AccessLogger {
public:
    void open(const std::string& path);
    void record(const AccessEntry& e);
    void flush(){if(file_)file_.flush();}
private:std::ofstream file_;
};
