// Finds the GTA VI 1.0.2.1 image that the runner maps into its own process
// (it is not a normal loaded module, so GetModuleHandle does not see it),
// checks code bytes and scans its code for byte patterns.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vrp {

// game_scarlett_master.exe 1.0.2.1 (same identity VISE uses).
inline constexpr uint32_t kImageSize = 184995840u;
inline constexpr uint32_t kCoffTimestamp = 0x6AF783D4u;

struct CodeRange {
    uint64_t begin;
    uint64_t end;
};

struct GameImage {
    uint64_t base = 0u;
    uint32_t size = 0u;
    std::vector<CodeRange> code; // executable sections
};

// Scans the address space once. True when the image was found.
bool find_game_image(GameImage& out) noexcept;

// Pattern text such as "56 48 83 EC ?? 83". False when the text is invalid.
struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask; // 1 = must match
};
bool parse_pattern(const char* text, Pattern& out) noexcept;

// Compares the bytes at address with the pattern (fault-safe).
bool bytes_match(uint64_t address, const Pattern& pattern) noexcept;
bool bytes_match(uint64_t address, const char* pattern_text) noexcept;

// Every match in the image's code, stopping after max_matches.
std::vector<uint64_t> scan_code(const GameImage& image, const Pattern& pattern,
                                std::size_t max_matches) noexcept;

// Target of the rel32 displacement at `at` (the instruction ends right after it).
bool rel32_target(uint64_t at, uint64_t& target) noexcept;

} // namespace vrp
