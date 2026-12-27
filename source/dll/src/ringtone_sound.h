// The game's ringtones for the phone app (see ringtone_sound.cpp).
#pragma once
#include <cstdint>
#include <vector>

namespace vrp {

struct RingtoneFile {
    uint32_t cue = 0;           // joaat of the script sound's name
    uint32_t sum = 0;           // FNV-1a of the file
    std::vector<uint8_t> ogg;   // Ogg Opus
};

// The cue is one of the game's ringtones.
bool ringtone_known(uint32_t cue) noexcept;
// Makes every ringtone, on a thread, once the game has audio.rpf open.
void ringtone_prepare() noexcept;
// Every ringtone, once they are ready (false before).
bool ringtone_files(std::vector<RingtoneFile>& out) noexcept;

} // namespace vrp
