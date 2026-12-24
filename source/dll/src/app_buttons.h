// The phone menu app's buttons: presses them in the game's phone menu
// (from the add-on's press_app_buttons and load_app_buttons).
#pragma once
#include <cstdint>
#include <string>

struct GameMenu;

namespace vrp {

// ini: Vice-Versa.ini next to the DLL. Present thread only.
void app_buttons_init(const std::string& ini) noexcept;

// Once per frame. allowed: the game's own phone menu is on screen.
void app_buttons_frame(GameMenu* menu, uint64_t now, bool allowed) noexcept;

} // namespace vrp
