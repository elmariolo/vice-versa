// Turns a text label hash (for example a caller name label) into the words
// the game shows, using the game's own label tables. Located by byte
// patterns (the same ones VISE's 1.0.2.1 profile uses).
#pragma once
#include <cstddef>
#include <cstdint>

#include "game_image.h"

namespace vrp {

bool text_labels_init(const GameImage& image) noexcept;
bool text_labels_ready() noexcept;

// Call only on the game's script thread (from a native hook).
// False when the label is unknown or not a plain text entry.
bool text_label_words(uint32_t label_hash, char* out, std::size_t cap) noexcept;

} // namespace vrp
