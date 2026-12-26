#include "arena.h"
#include "heap_reserve.h"

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#ifdef __SWITCH__
#include <switch.h>
#include <malloc.h>
#else
#include <mutex>
#endif

namespace {
#ifdef __SWITCH__
Mutex lock{};
struct Lock {
    Lock() { mutexLock(&lock); }
    ~Lock() { mutexUnlock(&lock); }
};
#else
std::mutex lock;
using Guard = std::lock_guard<std::mutex>;
struct Lock : Guard { Lock() : Guard(lock) {} };
#endif
constexpr std::size_t quantum = alignof(std::max_align_t);
struct alignas(quantum) Block {
    std::size_t bytes;
    Block* prev;
    Block* next;
    bool used;
};
static_assert(sizeof(Block) % quantum == 0, "header alignment");

enum class State { idle, active, wiping };
State state = State::idle;
unsigned char* region = nullptr;
std::size_t regionBytes = 0;
Block* first = nullptr;
std::size_t live = 0;
// The last successful first-fit search proved that the preceding blocks
// cannot fit another allocation of at least this size and equal alignment.
// All fields are protected by the arena lock. A free invalidates the proof.
Block* resumeAt = nullptr;
std::size_t previousSize = 0;
std::size_t previousAlignment = 0;

bool roundUp(std::size_t n, std::size_t unit, std::size_t& out) {
    if (!unit || (unit & (unit - 1)) || n > std::numeric_limits<std::size_t>::max() - (unit - 1))
        return false;
    out = (n + unit - 1) & ~(unit - 1);
    return true;
}

void* fromArena(std::size_t size, std::size_t alignment) {
    auto* start = resumeAt && alignment == previousAlignment && size >= previousSize ? resumeAt : first;
    for (Block* b = start; b; b = b->next) {
        if (b->used) continue;
        auto data = reinterpret_cast<std::uintptr_t>(b + 1);
        std::size_t ptr;
        if (data > std::numeric_limits<std::size_t>::max() - sizeof(Block*) ||
            !roundUp(data + sizeof(Block*), alignment, ptr))
            return nullptr;
        const auto pad = ptr - data;
        if (pad > b->bytes || size > b->bytes - pad) continue;
        std::size_t used;
        if (roundUp(pad + size, quantum, used) && used <= b->bytes &&
            b->bytes - used >= sizeof(Block) + quantum + sizeof(Block*)) {
            auto* tail = ::new (reinterpret_cast<unsigned char*>(b + 1) + used)
                Block{b->bytes - used - sizeof(Block), b, b->next, false};
            if (tail->next) tail->next->prev = tail;
            b->next = tail;
            b->bytes = used;
        }
        b->used = true;
        resumeAt = b->next;
        previousSize = size;
        previousAlignment = alignment;
        ++live;
        ::new (reinterpret_cast<Block**>(ptr) - 1) Block*(b);
        return reinterpret_cast<void*>(ptr);
    }
    return nullptr;
}

void joinNext(Block* b) {
    auto* n = b->next;
    if (!n || n->used) return;
    b->bytes += sizeof(Block) + n->bytes;
    b->next = n->next;
    if (b->next) b->next->prev = b;
}

void* fromHeap(std::size_t size, std::size_t alignment) {
    if (alignment <= quantum) return std::malloc(size);
#ifdef __SWITCH__
    return memalign(alignment,size);
#else
    void* out = nullptr;
    return posix_memalign(&out, alignment, size) ? nullptr : out;
#endif
}

void* allocate(std::size_t size, std::size_t alignment) {
    if (!size) size = 1;
    if (!alignment || (alignment & (alignment - 1))) return nullptr;
    if (alignment < quantum) alignment = quantum;
#ifdef __SWITCH__
    // Keep small objects local when there is room. Spill earlier, not
    // only when malloc has already spent the runtime's last free bytes.
    // Over-aligned requests may need much more than their payload size.
    if (size < 4096 && alignment <= quantum)
        if (void* ptr = local_heap::small(size)) return ptr;
#endif
    {
        Lock guard;
        if (state == State::active)
            return fromArena(size, alignment);
    }
    return fromHeap(size, alignment);
}

void deallocate(void* p) noexcept {
    if (!p) return;
    {
        Lock guard;
        auto addr = reinterpret_cast<std::uintptr_t>(p);
        auto start = reinterpret_cast<std::uintptr_t>(region);
        if (region && addr >= start && addr - start < regionBytes) {
            if (state != State::active || addr - start < sizeof(Block) + sizeof(Block*) ||
                addr % alignof(Block*) != 0) std::abort();
            auto* b = *(reinterpret_cast<Block**>(p) - 1);
            auto header = reinterpret_cast<std::uintptr_t>(b);
            if (header < start || header - start > regionBytes - sizeof(Block) ||
                header % quantum != 0 || !b->used ||
                addr - start < header - start + sizeof(Block) + sizeof(Block*) ||
                addr - header - sizeof(Block) >= b->bytes) std::abort();
            resumeAt = nullptr;
            b->used = false;
            --live;
            joinNext(b);
            if (b->prev && !b->prev->used) joinNext(b->prev);
            return;
        }
    }
    std::free(p);
}

void* required(std::size_t bytes, std::size_t alignment = quantum) {
    for (;;) {
        if (void* p = allocate(bytes, alignment)) return p;
        auto handler = std::get_new_handler();
        if (!handler) throw std::bad_alloc();
        handler();
    }
}
}

extern "C" bool arena_begin(void* memory, std::size_t bytes) noexcept {
    Lock guard;
    if (state != State::idle || !memory ||
        reinterpret_cast<std::uintptr_t>(memory) % quantum ||
        bytes > std::numeric_limits<std::size_t>::max() - reinterpret_cast<std::uintptr_t>(memory) ||
        bytes < sizeof(Block) + quantum + sizeof(Block*)) return false;
    region = static_cast<unsigned char*>(memory);
    regionBytes = bytes;
    first = ::new (region) Block{bytes - sizeof(Block), nullptr, nullptr, false};
    resumeAt = nullptr;
    state = State::active;
    return true;
}

extern "C" bool arena_end() noexcept {
    unsigned char* data;
    std::size_t length;
    {
        Lock guard;
        if (state != State::active || live) return false;
        state = State::wiping;
        data = region;
        length = regionBytes;
    }
    // Use volatile stores so clearing a discarded region can't be optimized out.
    // Don't hold the allocator mutex across a large mapping wipe.
    auto* wipe = static_cast<volatile unsigned char*>(data);
    while (length--) *wipe++ = 0;
    {
        Lock guard;
        first = nullptr;
        resumeAt = nullptr;
        region = nullptr;
        regionBytes = 0;
        state = State::idle;
    }
    return true;
}

void* operator new(std::size_t n) { return required(n); }
void* operator new[](std::size_t n) { return required(n); }
void* operator new(std::size_t n, std::align_val_t a) { return required(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return required(n, static_cast<std::size_t>(a)); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { try { return required(n); } catch (...) { return nullptr; } }
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept { return ::operator new(n, t); }
void* operator new(std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept {
    try { return required(n, static_cast<std::size_t>(a)); } catch (...) { return nullptr; }
}
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t& t) noexcept { return ::operator new(n, a, t); }
void operator delete(void* p) noexcept { deallocate(p); }
void operator delete[](void* p) noexcept { deallocate(p); }
void operator delete(void* p, std::size_t) noexcept { deallocate(p); }
void operator delete[](void* p, std::size_t) noexcept { deallocate(p); }
void operator delete(void* p, std::align_val_t) noexcept { deallocate(p); }
void operator delete[](void* p, std::align_val_t) noexcept { deallocate(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { deallocate(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { deallocate(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { deallocate(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { deallocate(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { deallocate(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { deallocate(p); }
