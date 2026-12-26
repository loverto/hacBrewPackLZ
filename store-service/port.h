#pragma once
#include "hbipc.h"
// Horizon's kernel named ports are not SM service names. This limit includes NUL.
static_assert(sizeof(hbipc::port)<=12);
namespace hbipc {
struct PortLog {
    uint32_t bind=~0u, check=~0u, remove=~0u, retry=~0u;
};
// No unconditional name deletion: a live server, a busy server and an unknown
// failure must all be left alone. A kernel name can outlive its server process.
// The program is a singleton. There is no compare-and-delete SVC; assume no
// competing registrant races us for this exact private protocol name.
template<typename Manage,typename Connect,typename Close>
uint32_t openListener(uint32_t& listener, PortLog& log, Manage manage, Connect connect, Close close) {
    constexpr uint32_t invalidState=(125u<<9)|1u, portClosed=(131u<<9)|1u;
    log.bind=manage(&listener,port,1);
    if(log.bind!=invalidState) return log.bind;
    uint32_t test=0;
    log.check=connect(&test,port);
    if(!log.check) close(test);
    if(log.check!=portClosed) return log.bind;
    uint32_t unused=0;
    log.remove=manage(&unused,port,0);
    if(log.remove) return log.remove;
    return log.retry=manage(&listener,port,1);
}
}
