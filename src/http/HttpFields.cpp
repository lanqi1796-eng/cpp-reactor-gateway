#include "HttpFields.h"
#include <charconv>
namespace http {
std::string lower(std::string_view s) { std::string r(s); for(char& c:r) if(c>='A'&&c<='Z') c=static_cast<char>(c-'A'+'a'); return r; }
std::string_view trim(std::string_view s) { while(!s.empty()&&(s.front()==' '||s.front()=='\t')) s.remove_prefix(1); while(!s.empty()&&(s.back()==' '||s.back()=='\t')) s.remove_suffix(1); return s; }
bool token(std::string_view s) { if(s.empty()) return false; for(unsigned char c:s) if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||std::string_view("!#$%&'*+-.^_`|~").find(c)!=std::string_view::npos)) return false; return true; }
bool valueValid(std::string_view s) { for(unsigned char c:s) if((c<32&&c!='\t')||c==127) return false; return true; }
bool parseField(std::string_view line,std::pair<std::string,std::string>& out) { auto p=line.find(':'); if(p==line.npos||!token(line.substr(0,p))) return false; auto v=trim(line.substr(p+1)); if(!valueValid(v)) return false; out={lower(line.substr(0,p)),std::string(v)}; return true; }
bool decimal(std::string_view text,size_t& value) { if(text.empty()) return false; auto r=std::from_chars(text.data(),text.data()+text.size(),value); return r.ec==std::errc{}&&r.ptr==text.data()+text.size(); }
bool connectionTokens(const Headers& headers,std::unordered_set<std::string>& out) { for(const auto& h:headers) if(h.first=="connection") { std::string_view s=h.second; while(true) { auto p=s.find(','); auto part=trim(s.substr(0,p)); if(!token(part)) return false; out.insert(lower(part)); if(p==s.npos) break; s.remove_prefix(p+1); } } return true; }
std::unordered_set<std::string> hopFields(const Headers& headers) { std::unordered_set<std::string> result={"connection","keep-alive","proxy-connection","proxy-authenticate","proxy-authorization","te","trailer","transfer-encoding","upgrade"}; connectionTokens(headers,result); return result; }
}
