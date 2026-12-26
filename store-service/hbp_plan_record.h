// SPDX-License-Identifier: CC0-1.0
// Optional local planning hint only. Never an identity check, receipt or authorization.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string_view>
namespace hbplan {
struct Key {
    uint64_t value=14695981039346656037ULL;
    void add(uint64_t n) {
        for(unsigned i=0;i<8;++i) { value^=n&255; value*=1099511628211ULL; n>>=8; }
    }
    void file(std::string_view name,uint64_t bytes) {
        add(bytes);
        if(name.size()>=4) for(unsigned char c:name.substr(name.size()-4)) add(c|32u);
    }
};
struct Sample {
    uint64_t magic=0x314e414c504248ULL, app=0, key=0, output=0, scratch=0, check=0;
    uint64_t checksum() const {
        Key h;h.add(magic);h.add(app);h.add(key);h.add(output);h.add(scratch);return h.value;
    }
    bool matches(uint64_t id,uint64_t signature) const {
        return magic==Sample{}.magic && app && id==app && key==signature &&
            output && output<=(1ULL<<44) && scratch<=(1ULL<<44) && check==checksum();
    }
};
static_assert(sizeof(Sample)==48);
inline void path(char (&out)[96],uint64_t app) {
    std::snprintf(out,96,"sdmc:/switch/tsnx-install-work/plan-%016llx.bin",(unsigned long long)app);
}
}
