// Optional note in the unused part of a Running reply. No new IPC method, handle,
// permission or wire size. No path, identifier, title, error text or user input.
#pragma once
#include "hbipc.h"
#include <cstdint>
#include <cstring>

namespace hbp_meter {
enum Kind : uint32_t { None, Packages, Sample, CompressData, Build, Check, Register };
struct Reading {
    uint32_t kind = None, stage = hbipc::Verify;
    uint64_t done = 0, total = 0, written = 0;
};
static_assert(sizeof(Reading)==32);
constexpr char tag[]="HBP-m01";
static_assert(sizeof(tag)+sizeof(Reading)<sizeof(hbipc::Reply::error));
inline bool valid(const Reading& v, uint32_t stage) noexcept {
    if (stage!=v.stage || stage>hbipc::Readback || v.done>v.total ||
        v.total>INT64_MAX || v.written>INT64_MAX || (stage<hbipc::Install && v.written))
        return false;
    switch (v.kind) {
        case None: return v.total==0;
        case Packages: return stage<=hbipc::Compress && v.total;
        case Sample: return stage==hbipc::Compress && v.total;
        case CompressData: case Build: case Check: return stage==hbipc::Install && v.total;
        case Register: return stage>=hbipc::Install && !v.total;
        default: return false;
    }
}
inline void attach(hbipc::Reply& r,const Reading& v) noexcept {
    if (r.status!=hbipc::Running || r.error[0] || !valid(v,r.step)) return;
    std::memcpy(r.error,tag,sizeof tag);
    std::memcpy(r.error+sizeof tag,&v,sizeof v);
}
inline bool decode(const hbipc::Reply& r, Reading& out) noexcept {
    out={};
    if (r.status!=hbipc::Running || std::memcmp(r.error,tag,sizeof tag)) return false;
    Reading v;
    std::memcpy(&v,r.error+sizeof tag,sizeof v);
    if (!valid(v,r.step)) return false;
    out=v;
    return true;
}
}
