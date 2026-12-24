#include "safe_mem.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace vrp {
namespace {

// Pages already checked as readable, per thread. A pointer that leads to an
// unmapped page is rejected by VirtualQuery instead of raising an access
// violation (the runner logs every first-chance exception).
constexpr uint64_t kPage = 0x1000u;
constexpr int kCacheSize = 64;
constexpr ULONGLONG kCacheMs = 500u; // re-check pages after this long

struct PageEntry {
    uint64_t page;
    ULONGLONG checked;
};
thread_local PageEntry t_pages[kCacheSize];
thread_local int t_next = 0;

bool readable_protect(DWORD protect) noexcept
{
    if ((protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0u)
        return false;
    switch (protect & 0xFFu) {
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

// Checks the page; on success also returns where its region ends, since
// every page of a region has the same state and protection.
bool page_readable(uint64_t page, ULONGLONG now, uint64_t& region_end) noexcept
{
    for (const auto& e : t_pages) {
        if (e.page == page && now - e.checked < kCacheMs) {
            region_end = page + kPage;
            return true;
        }
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(page), &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT || !readable_protect(mbi.Protect))
        return false;
    region_end = reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize;
    t_pages[t_next] = {page, now};
    t_next = (t_next + 1) % kCacheSize;
    return true;
}

bool range_readable(const void* src, std::size_t size) noexcept
{
    const uint64_t begin = reinterpret_cast<uint64_t>(src);
    if (begin < 0x10000u || (begin >> 47) != 0u || size == 0u || size > 0x4000000u)
        return false;
    const uint64_t last = begin + size - 1u;
    const ULONGLONG now = GetTickCount64();
    uint64_t page = begin & ~(kPage - 1u);
    while (page <= last) {
        uint64_t region_end = 0u;
        if (!page_readable(page, now, region_end) || region_end <= page)
            return false;
        page = region_end;
    }
    return true;
}

} // namespace

// The copies below keep a fault guard for pages that go away between the
// check and the read. They hold no C++ objects that need unwinding.

bool safe_copy(void* dst, const void* src, std::size_t size) noexcept
{
    if (!dst || !src || size == 0u || !range_readable(src, size))
        return false;
    __try {
        std::memcpy(dst, src, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool safe_cstr(const char* src, char* out, std::size_t cap) noexcept
{
    if (!out || cap == 0u)
        return false;
    out[0] = '\0';
    if (!src)
        return false;
    // Check page by page as the string goes on.
    const uint64_t start = reinterpret_cast<uint64_t>(src);
    uint64_t checked_end = 0u;
    __try {
        for (std::size_t i = 0; i + 1u < cap; ++i) {
            const uint64_t at = start + i;
            if (at >= checked_end) {
                if (!range_readable(src + i, 1u)) {
                    out[i] = '\0';
                    return false;
                }
                checked_end = (at & ~(kPage - 1u)) + kPage;
            }
            out[i] = src[i];
            if (src[i] == '\0')
                return true;
        }
        out[cap - 1u] = '\0';
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = '\0';
        return false;
    }
}

bool safe_call(void (*fn)(void*), void* user) noexcept
{
    if (!fn)
        return false;
    __try {
        fn(user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace vrp
