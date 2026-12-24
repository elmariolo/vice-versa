// While the mod's menu is open, the game gets no keyboard and no mouse: the
// keyboard and mouse functions of Windows are hooked where they are (user32),
// so every way the game reads them gets "nothing pressed". The menu reads the
// keys through real_key_down(), which goes around the hooks.
#pragma once

#include <windows.h>

namespace vrp {

void input_block_install() noexcept;

// The real state of a key (bypasses the block). True: held now.
bool real_key_down(int vk) noexcept;

// The mod's own cursor moves (the game's are stopped while the mouse moves the real phone).
void real_set_cursor(int x, int y) noexcept;
void real_clip_cursor(const RECT* rect) noexcept; // nullptr: free

// For the log, while the mouse moves the real phone: where its motion came from.
void input_block_report() noexcept;

} // namespace vrp
