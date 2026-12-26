#pragma once
#include "hbipc.h"
#include <cstring>
namespace hbipc {
inline bool validStart(const Message& m) {
    if(m.tag!=magic || m.ver!=version || m.cmd!=Start || m.arena!=bytes ||
        m.app>>56!=1 || (m.app&0x1fff)) return false;
    for(auto c:m.token)
        if(!((c>='a'&&c<='f')||(c>='0'&&c<='9'))) return false;
    uint8_t any=0;
    for(auto x:m.digest) any|=x;
    return any;
}
struct Lease {
    uint64_t owner{};
    Message expected{};
    bool allow(const Message& m,uint64_t pid,uint64_t application,unsigned handles) {
        if(!pid || pid!=application || m.tag!=magic || m.ver!=version || m.arena!=bytes) return false;
        if(!owner) {
            if(m.cmd==Probe && !handles){owner=pid;return true;}
            return false;
        }
        if(pid!=owner) return false;
        if(expected.cmd==Probe) {
            if(handles==1 && m.cmd==Diagnose && !m.app){expected=m;return true;}
            if(handles==1 && validStart(m)){expected=m;return true;}
            return false;
        }
        return !handles && (m.cmd==Poll||m.cmd==Cancel) && m.app==expected.app &&
                !memcmp(m.token,expected.token,sizeof m.token) &&
                !memcmp(m.digest,expected.digest,sizeof m.digest);
    }
};
}
