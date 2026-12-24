// Game phone state: hooks the UI binding natives the phone script uses and
// keeps a PhoneState for the rest of this DLL.
#pragma once
#include "game_image.h"
#include "shared_state.h"

namespace vrp {

// Checks the handler bytes and installs the hooks. False when the bytes do
// not match 1.0.2.1 (another mod may already hook them) or a hook failed.
bool phone_state_start(const GameImage& image) noexcept;

// Marks label words as available after text_labels_init succeeded.
void phone_state_set_labels_ready(bool ready) noexcept;

// Consistent copy of the current state (any thread).
void phone_state_snapshot(PhoneState& out) noexcept;

} // namespace vrp
