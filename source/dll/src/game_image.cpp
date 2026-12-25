#include "game_image.h"

#include "log.h"
#include "safe_mem.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>

namespace vrp {
namespace {

bool readable(DWORD protect) noexcept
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

bool check_headers(uint64_t base, GameImage& out) noexcept
{
    IMAGE_DOS_HEADER dos{};
    if (!rd(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        dos.e_lfanew > 0x1000)
        return false;
    const uint64_t nt_at = base + static_cast<uint64_t>(dos.e_lfanew);
    IMAGE_NT_HEADERS64 nt{};
    if (!rd(nt_at, nt) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.FileHeader.TimeDateStamp != kCoffTimestamp ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.OptionalHeader.SizeOfImage != kImageSize)
        return false;

    out.base = base;
    out.size = nt.OptionalHeader.SizeOfImage;
    out.code.clear();
    const uint64_t sections = nt_at + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                              nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections && i < 96u; ++i) {
        IMAGE_SECTION_HEADER section{};
        if (!rd(sections + i * sizeof(IMAGE_SECTION_HEADER), section))
            return false;
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0u)
            continue;
        const uint64_t size = std::max<uint64_t>(section.Misc.VirtualSize, section.SizeOfRawData);
        if (size == 0u || section.VirtualAddress >= out.size)
            continue;
        const uint64_t end = std::min<uint64_t>(section.VirtualAddress + size, out.size);
        out.code.push_back({base + section.VirtualAddress, base + end});
    }
    return !out.code.empty();
}

// The runner can keep more than one copy of the exe in memory (for example
// the file as read from disk). Only the copy that runs has the script tick
// function, unchanged, in executable memory (the same test VISE uses).
constexpr uint32_t kScriptTickRva = 0x03DE2550u;
constexpr uint8_t kScriptTickBytes[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                        0x55, 0x53, 0x48, 0x81, 0xEC, 0xD8, 0x04, 0x00, 0x00};

bool executable(DWORD protect) noexcept
{
    if ((protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0u)
        return false;
    switch (protect & 0xFFu) {
    case PAGE_EXECUTE:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}

bool running_copy(uint64_t base) noexcept
{
    const uint64_t at = base + kScriptTickRva;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT || !executable(mbi.Protect))
        return false;
    uint8_t seen[sizeof(kScriptTickBytes)]{};
    if (!safe_copy(seen, reinterpret_cast<const void*>(at), sizeof(seen)))
        return false;
    if (std::memcmp(seen, kScriptTickBytes, sizeof(seen)) == 0)
        return true;
    // A script extender (VISE) hooks the script tick of the running copy: its first bytes
    // are then a jump. Only the running copy is hooked.
    const bool jump = seen[0] == 0xE9 || (seen[0] == 0xFF && seen[1] == 0x25) ||
                      ((seen[0] == 0x48 || seen[0] == 0x49) && (seen[1] == 0xB8 || seen[1] == 0xBB));
    if (jump) {
        static bool told = false;
        if (!told) {
            told = true;
            log_line("game: the script tick is hooked by another mod (VISE?): this is the running copy");
        }
    }
    return jump;
}

int hex_value(char c) noexcept
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

} // namespace

bool find_game_image(GameImage& out) noexcept
{
    uint64_t address = 0u;
    MEMORY_BASIC_INFORMATION mbi{};
    while (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uint64_t region = reinterpret_cast<uint64_t>(mbi.BaseAddress);
        const uint64_t size = mbi.RegionSize;
        if (size == 0u)
            break;
        if (mbi.State == MEM_COMMIT && size >= 0x1000u && readable(mbi.Protect) &&
            check_headers(region, out)) {
            if (running_copy(region))
                return true;
            static uint64_t reported[8]{};
            bool seen = false;
            for (uint64_t r : reported)
                seen = seen || r == region;
            if (!seen) {
                for (uint64_t& r : reported) {
                    if (r == 0u) {
                        r = region;
                        break;
                    }
                }
                log_line("game: skipping a copy of the exe at 0x%llX (not the running code yet)",
                         static_cast<unsigned long long>(region));
            }
        }
        const uint64_t next = region + size;
        if (next <= address)
            break;
        address = next;
    }
    return false;
}

bool parse_pattern(const char* text, Pattern& out) noexcept
{
    out.bytes.clear();
    out.mask.clear();
    if (!text)
        return false;
    for (const char* p = text; *p;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (p[0] == '?' ) {
            out.bytes.push_back(0u);
            out.mask.push_back(0u);
            p += (p[1] == '?') ? 2 : 1;
            continue;
        }
        const int hi = hex_value(p[0]);
        const int lo = hex_value(p[1]);
        if (hi < 0 || lo < 0)
            return false;
        out.bytes.push_back(static_cast<uint8_t>(hi * 16 + lo));
        out.mask.push_back(1u);
        p += 2;
    }
    return !out.bytes.empty();
}

bool bytes_match(uint64_t address, const Pattern& pattern) noexcept
{
    if (pattern.bytes.empty() || pattern.bytes.size() > 256u)
        return false;
    uint8_t buffer[256];
    if (!safe_copy(buffer, reinterpret_cast<const void*>(address), pattern.bytes.size()))
        return false;
    for (std::size_t i = 0; i < pattern.bytes.size(); ++i) {
        if (pattern.mask[i] && buffer[i] != pattern.bytes[i])
            return false;
    }
    return true;
}

bool bytes_match(uint64_t address, const char* pattern_text) noexcept
{
    Pattern pattern;
    return parse_pattern(pattern_text, pattern) && bytes_match(address, pattern);
}

std::vector<uint64_t> scan_code(const GameImage& image, const Pattern& pattern,
                                std::size_t max_matches) noexcept
{
    std::vector<uint64_t> matches;
    const std::size_t n = pattern.bytes.size();
    if (n == 0u || pattern.mask[0] == 0u)
        return matches; // the first byte must be fixed (it drives the search)
    constexpr std::size_t chunk = 1u << 20;
    std::vector<uint8_t> buffer(chunk + 256u);

    for (const auto& range : image.code) {
        for (uint64_t at = range.begin; at < range.end; at += chunk) {
            const std::size_t want =
                static_cast<std::size_t>(std::min<uint64_t>(chunk + n - 1u, range.end - at));
            if (want < n || !safe_copy(buffer.data(), reinterpret_cast<const void*>(at), want))
                continue;
            const uint8_t first = pattern.bytes[0];
            const std::size_t last = want - n;
            for (std::size_t i = 0; i <= last && i < chunk; ++i) {
                if (buffer[i] != first)
                    continue;
                std::size_t k = 1u;
                while (k < n && (!pattern.mask[k] || buffer[i + k] == pattern.bytes[k]))
                    ++k;
                if (k == n) {
                    matches.push_back(at + i);
                    if (matches.size() >= max_matches)
                        return matches;
                }
            }
        }
    }
    return matches;
}

bool rel32_target(uint64_t at, uint64_t& target) noexcept
{
    int32_t displacement = 0;
    if (!rd(at, displacement))
        return false;
    target = at + 4u + static_cast<int64_t>(displacement);
    return true;
}

} // namespace vrp
