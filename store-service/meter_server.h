#pragma once
#include "hbp_meter.h"
#include <switch.h>

namespace meter_server {
using namespace hbp_meter;
// Single lease. Only protect a small fixed-size snapshot: no formatting,
// filesystem work or callbacks while locked. Stage changes clear the old scale.
inline Mutex mutex{};
struct Lock {
    Lock(){ mutexLock(&mutex); }
    ~Lock(){ mutexUnlock(&mutex); }
};
inline Reading value;
inline void reset() {
    Lock guard;
    value={};
}
inline void enter(uint32_t stage) {
    Lock guard;
    value={stage==hbipc::Readback?Register:None,stage,0,0,value.written};
}
inline void poll(hbipc::Reply& reply) {
    Reading sample;
    { Lock guard; sample=value; }
    attach(reply,sample);
}
inline void beginPackages(uint64_t bytes) {
    Lock guard;
    value={Packages,value.stage,0,bytes,0};
}
inline void hashed(uint64_t bytes) {
    Lock guard;
    if (value.kind==Packages && bytes<=value.total-value.done) value.done+=bytes;
}
inline void wrote(uint64_t bytes) {
    Lock guard;
    // Successful calls only, excluding the synthetic capability check. This is
    // cumulative traffic, NOT final size, durable bytes or a completion signal.
    if (value.stage==hbipc::Install && bytes<=INT64_MAX-value.written)
        value.written+=bytes;
}
inline void progress(const char* label,int64_t done,int64_t total) {
    // Same byte-unit labels as App::noteWorkLocked. Unrecognized units (file
    // counts, mount checks etc.) must never be interpreted as byte counts.
    Kind kind=None;
    if (!std::strcmp(label,"Compressing the game data")) kind=CompressData;
    else if (!std::strcmp(label,"Checking every byte of the new copy") ||
             !std::strcmp(label,"Getting it ready for the console")) kind=Check;
    // "Taking a sample" includes elapsed-time estimates, not byte counts.
    else if (!std::strcmp(label,"Measuring the game data")) kind=Sample;
    else if (!std::strncmp(label,"Writing ",8) || !std::strcmp(label,"Checking the game data")) kind=Build;
    else if (!std::strcmp(label,"Swapping in the new copy")) kind=Register;
    Lock guard;
    if (value.stage!=hbipc::Install && !(value.stage==hbipc::Compress && kind==Sample)) return;
    if (value.stage==hbipc::Install && kind==Sample) kind=None;
    if (done<0 || total<=0 || done>total) kind=None;
    const bool counted=kind!=None && kind!=Register;
    value={kind,value.stage,counted?uint64_t(done):0,counted?uint64_t(total):0,value.written};
}
}
