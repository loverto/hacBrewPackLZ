#pragma once
#include <cstddef>
#include <cstdint>
#ifdef __SWITCH__
#include <malloc.h>
#include <reent.h>
extern "C" {
extern char* fake_heap_start;
extern char* fake_heap_end;
}
#endif

namespace local_heap {
// One listener, one job and at most six helpers. Leave the last 64 KiB
// of contiguous growth for newlib, thread-local state and exception handling.
constexpr std::size_t reserve = 64 * 1024;
struct Sample { std::size_t used, tail, holes; };

inline Sample sample() noexcept {
#ifdef __SWITCH__
    const auto heap = mallinfo();
    const auto start = reinterpret_cast<std::uintptr_t>(fake_heap_start);
    const auto end = reinterpret_cast<std::uintptr_t>(fake_heap_end);
    // Only the top chunk and the part not yet requested by malloc are
    // contiguous. Do not include holes, or the caller's 768 MiB mapping.
    if (!start || end <= start || heap.arena > end - start ||
        heap.fordblks > heap.arena || heap.keepcost > heap.fordblks)
        return {heap.uordblks, 0, 0};
    return {heap.uordblks, (end - start) - heap.arena + heap.keepcost,
            heap.fordblks - heap.keepcost};
#else
    return {};
#endif
}

#ifdef __SWITCH__
inline void* small(std::size_t bytes) noexcept {
    // The pinned SDK's malloc lock is recursive. Serialize the admission
    // and malloc, without holding the transfer arena or filesystem lock.
    auto* r = _REENT;
    __malloc_lock(r);
    const auto before = sample();
    // Allow a further page for metadata and growth rounding. A retained
    // runtime object can pin the top even after most of a job was freed.
    // Reuse holes in that case, but never spend more of the reserved tail.
    const bool room = before.tail >= reserve + 8192;
    void* p = (room || before.holes >= bytes) ? malloc(bytes) : nullptr;
    if (p && !room && sample().tail < before.tail) {
        free(p);
        p = nullptr;
    }
    __malloc_unlock(r);
    return p;
}
#endif
}
