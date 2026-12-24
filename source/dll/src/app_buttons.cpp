// Ported from the ReShade add-on (real_phone.cpp): load_app_buttons,
// press_app_buttons and the input hooks it needs. Logic unchanged.
#include "app_buttons.h"

#include "log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <deque>
#include <mutex>

#include "buttons.h"
#include "game_input.h"
#include "game_menu.h"
#include "menu_input.h"

namespace vrp {
namespace {

std::string g_ini;

// What each app button presses, from Vice-Versa.ini.
struct AppButtons {
    int keys[kMenuButtons][4] = {};
};
AppButtons g_app_buttons;

// A value of the ini, without a comment at the end (";") or spaces around it.
std::string ini_text(const char* section, const char* key, const char* fallback)
{
    char text[200];
    GetPrivateProfileStringA(section, key, fallback, text, sizeof text, g_ini.c_str());
    std::string v(text);
    v = v.substr(0, v.find(';'));
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
        v.pop_back();
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
        v.erase(0, 1);
    return v;
}

void load_app_buttons()
{
    AppButtons b;
    static const char* const keys[kMenuButtons] = {"", "Up", "Down", "Left", "Right", "Enter",
                                                   "Backspace"};
    for (int i = 1; i < kMenuButtons; ++i) {
        Combo combo;
        if (!parse_combo(ini_text("App", kMenuButtonNames[i], keys[i]), keyboard_names(), combo)) {
            log_line("Vice-Versa.ini: unknown key in App, %s", kMenuButtonNames[i]);
            parse_combo(keys[i], keyboard_names(), combo);
        }
        for (size_t k = 0; k < combo.codes.size() && k < 4; ++k)
            b.keys[i][k] = combo.codes[k];
    }
    g_app_buttons = b;
}

// Reads the ini at the start, and again when it was saved.
void update_ini(uint64_t now)
{
    static uint64_t next = 0;
    static FILETIME saved{};
    if (now < next)
        return;
    next = now + 1000;
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (GetFileAttributesExA(g_ini.c_str(), GetFileExInfoStandard, &file) &&
        CompareFileTime(&file.ftLastWriteTime, &saved) == 0)
        return;
    load_app_buttons();
    if (!GetFileAttributesExA(g_ini.c_str(), GetFileExInfoStandard, &file))
        next = UINT64_MAX; // no file: keep the defaults
    saved = file.ftLastWriteTime;
}

// Presses the app's buttons one at a time: 120 ms down, 60 ms up. Only with
// the game's menu on screen.
void press_app_buttons(GameMenu* menu, uint64_t now, bool allowed)
{
    static std::deque<uint8_t> waiting;
    static int pressed = 0; // the button that is down now
    static uint64_t until = 0, next = 0;

    uint8_t b;
    static int dropped = 0;
    while (menu && menu->buttons.take(b)) {
        if (allowed && waiting.size() < 8)
            waiting.push_back(b);
        else if (!allowed && dropped++ < 10)
            log_line("app: %s dropped: the game's phone menu is not on the screen",
                     kMenuButtonNames[b < kMenuButtons ? b : 0]);
    }
    if (!allowed)
        waiting.clear();

    const AppButtons& config = g_app_buttons;
    if (pressed && now >= until) {
        for (auto& k : game_input::g_app_keys)
            k = 0;
        for (const int k : config.keys[pressed])
            if (k)
                menu_input::key(k, false);
        pressed = 0;
        next = now + 60;
    }
    if (pressed || waiting.empty() || now < next)
        return;
    pressed = waiting.front();
    waiting.pop_front();
    static int logged = 0;
    if (logged < 20) {
        ++logged;
        HWND front = GetForegroundWindow();
        DWORD owner = 0;
        GetWindowThreadProcessId(front, &owner);
        log_line("app: presses %s%s", kMenuButtonNames[pressed],
                 owner == GetCurrentProcessId() ? "" : " (the game has no focus: it may not get the key)");
    }
    for (int i = 0; i < 4; ++i)
        game_input::g_app_keys[i] = config.keys[pressed][i];
    for (const int k : config.keys[pressed])
        if (k)
            menu_input::key(k, true);
    until = now + 120;
}

} // namespace

void app_buttons_init(const std::string& ini) noexcept
{
    g_ini = ini;
}

void app_buttons_frame(GameMenu* menu, uint64_t now, bool allowed) noexcept
{
    static bool installed = false;
    if (!installed) {
        installed = true;
        game_input::install(); // GetAsyncKeyState / GetRawInputData in the runner's imports
        log_line("app: input hooks: GetAsyncKeyState %s, GetRawInputData %s",
                 game_input::g_key.load() ? "hooked" : "not imported",
                 game_input::g_raw.load() ? "hooked" : "not imported");
    }
    update_ini(now);
    press_app_buttons(menu, now, allowed);
}

} // namespace vrp
