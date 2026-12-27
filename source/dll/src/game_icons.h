// The game's UI pictures (app icons, contact pictures), read from its texture store
// data\ttdb\ui\ttdb_ui.ttpf and made into PNG files for the phone app.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace vrp {

// Reads `size` bytes at `at` of the store into `out`; false if it cannot.
using StoreRead = std::function<bool(uint64_t at, uint32_t size, uint8_t* out)>;

class IconStore {
public:
    // Reads the store's header and index (about 330 KB).
    bool open(const StoreRead& read);
    bool ready() const { return !hashes_.empty(); }
    size_t count() const { return hashes_.size(); }
    // The picture with this id as a PNG file. False if the store has no such picture, or it is
    // in a format this does not read (it then says why in `why`).
    bool png(uint64_t id, std::vector<uint8_t>& out, const char** why = nullptr);

private:
    struct Chunk {
        uint64_t file, virt;
        uint8_t codec;
        uint32_t pad;
    };
    bool read_virtual(uint64_t at, uint32_t size, std::vector<uint8_t>& out, const char** why);

    StoreRead read_;
    std::vector<Chunk> chunks_;  // the last one ends the store
    std::vector<uint64_t> hashes_;
    std::vector<uint8_t> descs_; // 16 bytes per picture
    // The chunk read last, uncompressed.
    size_t cached_ = SIZE_MAX;
    std::vector<uint8_t> cache_;
};

// The DLL's store: found among the files the game has open, or next to its audio.rpf.
// Opened on a thread of its own when the DLL starts.
void game_icons_start();
// True once the store is read.
bool game_icons_ready();
// The PNG of the game's picture `id` (cached). False if there is none.
bool game_icon_png(uint64_t id, std::vector<uint8_t>& out);

} // namespace vrp
