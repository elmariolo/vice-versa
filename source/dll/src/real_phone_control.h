// Whose picture is on the in-game phone (the game's menu or the real phone),
// the hold-T switch, the hide key, and the mouse on the real phone. Ported
// from the ReShade add-on's on_present, use_phone and window hook.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

struct GameMenu;
struct Link;

namespace vrp {

// The pointer on the phone's screen: x, y, pressed, visible (0: none).
extern std::atomic<uint32_t> g_pointer;

void real_phone_init(const std::string& ini) noexcept;

// The link program's shared memory (Local\ViceVersa.4), or null.
Link* real_phone_link() noexcept;

struct PhoneFrame {
    bool android; // paint the real phone's picture on the in-game phone
    bool fresh;   // the real phone was just turned on: forget the old picture
};

// Present thread, once per frame. open: the in-game phone is on screen.
PhoneFrame real_phone_frame(uint32_t frame, bool open, HWND game_window, GameMenu* menu) noexcept;

} // namespace vrp
