// The mod's menu in the game (F11): the state of the link to the Android phone,
// and pairing with it (Wireless debugging: pairing code, or address by hand).
// Keyboard only: arrows, digits, Backspace, Enter; the menu key opens and closes it.
#pragma once

namespace vrp {

// Once, when the overlay starts (ImGui context ready). `scale`: screen height / 1080.
void link_menu_style(float scale) noexcept;

// Inside the overlay's ImGui frame, every frame (present thread).
void link_menu_draw(float width, float height) noexcept;

// The key that opens and closes the menu (a virtual-key code; default F11).
void link_menu_set_key(int vk) noexcept;
// The menu's Debug part shows only with "Debug=true" in [Menu] of Vice-Versa.ini.
void link_menu_set_debug_menu(bool on) noexcept;

} // namespace vrp
