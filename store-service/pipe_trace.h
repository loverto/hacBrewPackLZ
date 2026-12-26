#pragma once
#include "job_steps.h"
#include <atomic>
namespace pipe_trace {
enum Point : unsigned {Begin, Started, Batch, Joined, Take, Reporting, Reported, Chunk, Flushed, Count};
inline std::atomic<unsigned> pending{0};
constexpr unsigned writeBit=1u<<Count;
inline void begin() noexcept {pending.store((writeBit-1)|writeBit);}
inline void end() noexcept {pending.store(0);}
inline bool firstWrite() noexcept {
    return (pending.load()&writeBit) && (pending.fetch_and(~writeBit)&writeBit);
}
inline void once(Point point, u64 position=0) noexcept {
    using S=job_steps::Step;
    static constexpr S steps[]={S::Pipeline,S::PipelineStarted,S::FirstBatch,S::PipelineJoined,
        S::WriterTake,S::ReportBegin,S::ReportReturn,S::ChunkReady,S::ChunkReturn};
    static_assert(sizeof(steps)/sizeof(*steps)==Count);
    const unsigned bit=1u<<unsigned(point);
    if ((pending.load()&bit) && (pending.fetch_and(~bit)&bit))
        job_steps::append(fsdevGetDeviceFileSystem("sdmc"),steps[unsigned(point)],0,position);
}
}
