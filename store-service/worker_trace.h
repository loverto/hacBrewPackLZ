#pragma once
#include <atomic>
#include <cstdint>
#include "job_steps.h"
namespace worker_trace {
// A helper can fail while another thread uses the only FS session. Do not
// allocate, touch the log or issue a second FS operation from that helper.
inline std::atomic<uint64_t> first{0};
inline void remember(bool start,Result rc) noexcept {
    uint64_t empty=0;
    first.compare_exchange_strong(empty,(uint64_t(start)<<32)|uint32_t(rc));
}
// Single job at a time. service_run has unwound and joined any helper threads.
inline void flush() noexcept {
    const auto value=first.exchange(0);
    if(value)job_steps::record(value>>32?job_steps::Step::WorkerStart:job_steps::Step::WorkerCreate,Result(value));
}
}
