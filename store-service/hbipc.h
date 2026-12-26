// SPDX-License-Identifier: CC0-1.0
// HBP local protocol v1. Wire types only; no executable/library dependency.
#pragma once
#include <cstdint>
namespace hbipc {
constexpr char port[]="hbp:job1";
constexpr uint32_t magic=0x314a4248, version=1, bytes=768u<<20;
enum Cmd : uint32_t { Probe=1, Start, Poll, Cancel, Diagnose };
enum Status : uint32_t { Ready, Running, Success, Failed, Busy, Invalid };
enum Stage : uint32_t { Verify, Compress, Install, Readback };
struct Message {
    uint32_t tag=magic,ver=version,cmd=Probe,arena=bytes;
    uint64_t app{};
    char token[32]{};
    uint8_t digest[32]{};
};
struct Reply {
    uint32_t tag=magic,ver=version,status=Invalid,step=Verify;
    char error[192]{};
};
static_assert(sizeof(Message)==88 && sizeof(Reply)==208);
}
