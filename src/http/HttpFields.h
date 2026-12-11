#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#include <unordered_set>
namespace http {
using Headers=std::vector<std::pair<std::string,std::string>>;
std::string lower(std::string_view s);
std::string_view trim(std::string_view s);
bool token(std::string_view s);
bool valueValid(std::string_view s);
bool parseField(std::string_view line,std::pair<std::string,std::string>& out);
bool decimal(std::string_view text,size_t& value);
bool connectionTokens(const Headers& headers,std::unordered_set<std::string>& out);
std::unordered_set<std::string> hopFields(const Headers& headers);
}
