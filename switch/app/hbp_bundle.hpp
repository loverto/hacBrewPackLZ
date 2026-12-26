// Shared HBP-BUNDLE-2 request contract. Keep identical in both projects.
#pragma once
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace hbp_bundle {
inline constexpr std::string_view protocol = "HBP-BUNDLE-2";
inline constexpr size_t maxFiles = 512, maxBytes = 65536;
inline bool hex(std::string_view s,size_t n) {
    return s.size()==n && s.find_first_not_of("0123456789abcdef")==s.npos;
}
template<class T> inline bool number(std::string_view s,T& n,int radix=10) {
    const auto result=std::from_chars(s.data(),s.data()+s.size(),n,radix);
    return result.ec==std::errc{} && result.ptr==s.data()+s.size() && n>0;
}
struct Entry { std::string basename; int64_t size=0; std::string sha; };
struct Request { uint64_t app=0; std::vector<Entry> entries; };
inline std::optional<Request> parse(std::string_view bytes) {
    if (bytes.empty() || bytes.size()>maxBytes || bytes.back()!='\n') return {};
    auto field=[&] {
        auto p=bytes.find('\n');
        if(p==bytes.npos) return std::string_view{};
        auto f=bytes.substr(0,p); bytes.remove_prefix(p+1); return f;
    };
    if(field()!=protocol) return {};
    Request result;
    auto app=field();
    if(!hex(app,16) || !number(app,result.app,16) || (result.app>>56)!=1 || (result.app&0x1fff)) return {};
    while(!bytes.empty()) {
        if(result.entries.size()==maxFiles) return {};
        auto row=field();
        auto a=row.find(' '), b=a==row.npos ? row.npos : row.find(' ',a+1);
        if(b==row.npos) return {};
        auto name=row.substr(0,a), size=row.substr(a+1,b-a-1), sha=row.substr(b+1);
        auto stem="package-"+std::to_string(result.entries.size());
        Entry entry;
        if ((name!=stem+".nsp" && name!=stem+".nsz" && name!=stem+".xci" && name!=stem+".xcz") ||
            !number(size,entry.size) || !hex(sha,64)) return {};
        entry.basename=name; entry.sha=sha;
        result.entries.push_back(std::move(entry));
    }
    return result.entries.empty() ? std::optional<Request>{} : std::optional<Request>{std::move(result)};
}
} // namespace hbp_bundle
