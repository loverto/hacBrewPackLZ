#include "arena.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <new>
#include <thread>

alignas(4096) static unsigned char region[1 << 20];

int main() {
    auto inside = [](void* p) {
        auto n = reinterpret_cast<std::uintptr_t>(p);
        auto start = reinterpret_cast<std::uintptr_t>(region);
        return n >= start && n - start < sizeof region;
    };
    auto* retained = ::operator new(23);
    assert(!inside(retained));
    assert(!arena_end());
    assert(!arena_begin(region + 1, sizeof region - 1));
    assert(arena_begin(region, sizeof region));
    assert(!arena_begin(region, sizeof region));
    ::operator delete(retained);

    auto* p = ::operator new(237, std::align_val_t{4096});
    assert(inside(p) && reinterpret_cast<std::uintptr_t>(p) % 4096 == 0);
    std::memset(p, 0xA5, 237);
    assert(!arena_end());
    ::operator delete(p, std::align_val_t{4096});
    auto* array = ::operator new[](0);
    assert(inside(array));
    ::operator delete[](array);
    assert(!::operator new(2 * sizeof region, std::nothrow));
    assert(!::operator new(static_cast<std::size_t>(-1), std::align_val_t{128}, std::nothrow));

    void* blocks[16] = {};
    for (auto& b : blocks) b = ::operator new(32 << 10);
    for (unsigned i = 0; i < 16; i += 2) ::operator delete(blocks[i]);
    for (unsigned i = 1; i < 16; i += 2) ::operator delete(blocks[i]);
    auto* whole = ::operator new(sizeof region - 512);
    assert(inside(whole));
    ::operator delete(whole);

    auto churn = [inside] {
        for (int i = 0; i < 1000; i++) {
            auto n = static_cast<std::size_t>(i % 201 + 1);
            auto* a = ::operator new(n);
            auto* b = ::operator new[](3 * n, std::align_val_t{128});
            assert(inside(a) && inside(b));
            assert(reinterpret_cast<std::uintptr_t>(b) % 128 == 0);
            std::memset(a, 11, n);
            std::memset(b, 23, 3 * n);
            ::operator delete(a);
            ::operator delete[](b, std::align_val_t{128});
        }
    };
    { std::thread first(churn), second(churn); churn(); first.join(); second.join(); }
    assert(arena_end());
    assert(std::all_of(std::begin(region), std::end(region), [](auto n) { return n == 0; }));
    assert(arena_begin(region, sizeof region));
    assert(arena_end());
}
