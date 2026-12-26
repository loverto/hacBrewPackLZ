#pragma once
#include <cstddef>

// The caller owns this mapped region and must keep it valid until arena_end()
// returns true. No nested scopes. All worker threads must be joined before end.
extern "C" bool arena_begin(void* memory, std::size_t bytes) noexcept;
extern "C" bool arena_end() noexcept;
