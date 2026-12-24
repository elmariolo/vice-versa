// Fault-tolerant memory access helpers. Every read of game memory goes
// through these, so a wrong pointer returns false instead of crashing.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vrp {

bool safe_copy(void* dst, const void* src, std::size_t size) noexcept;

template <class T>
inline bool rd(uint64_t address, T& out) noexcept
{
    return address != 0u && safe_copy(&out, reinterpret_cast<const void*>(address), sizeof(T));
}

// Copies a NUL-terminated string of at most cap-1 bytes. False on a fault or
// when no NUL is found within cap-1 bytes (out is still terminated).
bool safe_cstr(const char* src, char* out, std::size_t cap) noexcept;

// Calls fn(user) and returns false if it raised a hardware exception.
bool safe_call(void (*fn)(void*), void* user) noexcept;

} // namespace vrp
