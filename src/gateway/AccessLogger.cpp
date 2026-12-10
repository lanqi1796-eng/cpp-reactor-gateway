#include "AccessLogger.h"
#include <filesystem>
#include <stdexcept>
#include <json-c/json.h>
#include <memory>
#include <chrono>
void AccessLogger::open(const std::string& path){auto parent=std::filesystem::path(path).parent_path();if(!parent.empty())std::filesystem::create_directories(parent);file_.open(path,std::ios::app);if(!file_)throw std::runtime_error("cannot open access log");}
void AccessLogger::record(const AccessEntry& e){
    if(!file_.is_open())return;
    std::unique_ptr<json_object,decltype(&json_object_put)> j(json_object_new_object(),json_object_put);
    auto put=[&](const char* key,const std::string& v){json_object_object_add(j.get(),key,json_object_new_string_len(v.data(),static_cast<int>(v.size())));};
    auto num=[&](const char* key,int64_t v){json_object_object_add(j.get(),key,json_object_new_int64(v));};
    num("timestamp_unix_ms",std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());num("request_id",e.id);put("method",e.method);put("path",e.path);put("cluster",e.cluster);put("upstream",e.upstream);num("status",e.status);num("response_bytes_planned",e.responseBytes);json_object_object_add(j.get(),"duration_ms",json_object_new_double(e.seconds*1000));put("outcome",e.drained?"write_drained":"aborted");put("error_reason",e.error);
    file_<<json_object_to_json_string_ext(j.get(),JSON_C_TO_STRING_PLAIN)<<'\n';
}
