// Which keys do what. The player can change them in Vice-Versa.ini.
// A choice is one key, or keys that are held together, such as "Ctrl+H".
#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

enum Action { kPhone, kMouse, kHide, kAnswerCall, kDeclineCall, kDismissCall, kActions };
constexpr const char *kActionNames[kActions] = {"Phone", "Mouse", "Hide", "Answer", "Decline", "Dismiss"};

// Vice-Versa.ini when there is none.
constexpr char kDefaultIni[] =
    "[Menu]\r\n"
    "Key=F11\r\n"
    "\r\n"
    "[Keyboard]\r\n"
    "Phone=T\r\n"
    "Mouse=Insert\r\n"
    "Hide=End\r\n"
    "Answer=PgUp\r\n"
    "Decline=PgDn\r\n"
    "Dismiss=Delete\r\n"
    "\r\n"
    "[App]\r\n"
    "Up=Up\r\n"
    "Down=Down\r\n"
    "Left=Left\r\n"
    "Right=Right\r\n"
    "Accept=Enter\r\n"
    "Back=Backspace\r\n";
constexpr const char *kDefaultKeys[kActions] = {"T", "Insert", "End", "PgUp", "PgDn", "Delete"};

struct Button {
    std::string name;
    int code;
};

inline const std::vector<Button> &keyboard_names() {
    static const std::vector<Button> all = [] {
        std::vector<Button> b = {
            {"Ctrl", VK_CONTROL}, {"Shift", VK_SHIFT}, {"Alt", VK_MENU},   {"Insert", VK_INSERT},   {"Delete", VK_DELETE},
            {"Home", VK_HOME},    {"End", VK_END},     {"PgUp", VK_PRIOR}, {"PgDn", VK_NEXT}, {"Up", VK_UP},
            {"Down", VK_DOWN},    {"Left", VK_LEFT},   {"Right", VK_RIGHT}, {"Space", VK_SPACE},    {"Tab", VK_TAB},
            {"Enter", VK_RETURN}, {"Backspace", VK_BACK}, {"Caps Lock", VK_CAPITAL}, {"Pause", VK_PAUSE},
            {"Page Up", VK_PRIOR}, {"Page Down", VK_NEXT}};  // also understood, the first name shows
        for (char c = 'A'; c <= 'Z'; ++c) b.push_back({std::string(1, c), c});
        for (char c = '0'; c <= '9'; ++c) b.push_back({std::string(1, c), c}), b.push_back({std::string("Num ") + c, VK_NUMPAD0 + c - '0'});
        for (int f = 1; f <= 24; ++f) b.push_back({"F" + std::to_string(f), VK_F1 + f - 1});
        return b;
    }();
    return all;
}

struct Combo {
    std::vector<int> codes;  // empty: no button
    std::string text;        // for the player, such as "Ctrl + H"
};

// False if a name is not known.
inline bool parse_combo(const std::string &text, const std::vector<Button> &names, Combo &combo) {
    const auto plain = [](const std::string &s) {  // "page up" is "PageUp"
        std::string p;
        for (const char c : s)
            if (c != ' ' && c != '\t' && c != '-' && c != '_') p += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        return p;
    };
    combo = {};
    if (plain(text).empty()) return true;
    for (size_t a = 0; a <= text.size();) {
        const size_t b = std::min(text.find('+', a), text.size());
        const std::string name = plain(text.substr(a, b - a));
        const auto found = std::find_if(names.begin(), names.end(), [&](const Button &n) { return plain(n.name) == name; });
        if (found == names.end()) return false;
        const auto shown = std::find_if(names.begin(), names.end(), [&](const Button &n) { return n.code == found->code; });
        if (std::find(combo.codes.begin(), combo.codes.end(), found->code) == combo.codes.end())
            combo.codes.push_back(found->code), combo.text += (combo.text.empty() ? "" : " + ") + shown->name;
        a = b + 1;
    }
    return true;
}

struct Buttons {
    Combo combo[kActions];

    // A larger choice wins: with "H" and "Ctrl+H", the two keys together are not "H".
    bool held(int action, const std::function<bool(int)> &down) const {
        const auto all_down = [&](const Combo &c) { return !c.codes.empty() && std::all_of(c.codes.begin(), c.codes.end(), down); };
        const std::vector<int> &mine = combo[action].codes;
        if (!all_down(combo[action])) return false;
        for (const Combo &other : combo)
            if (other.codes.size() > mine.size() && all_down(other) && std::all_of(mine.begin(), mine.end(), [&](int code) {
                    return std::find(other.codes.begin(), other.codes.end(), code) != other.codes.end();
                }))
                return false;
        return true;
    }
};



// Makes the file if there is none. Returns the lines with a name that is not known.
inline std::vector<std::string> load_buttons(const std::string &path, Buttons &keys) {
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        if (FILE *f = nullptr; fopen_s(&f, path.c_str(), "wb") == 0) std::fputs(kDefaultIni, f), std::fclose(f);
    std::vector<std::string> wrong;
    for (int i = 0; i < kActions; ++i) {
        char text[200];
        GetPrivateProfileStringA("Keyboard", kActionNames[i], kDefaultKeys[i], text, sizeof text, path.c_str());
        if (parse_combo(text, keyboard_names(), keys.combo[i])) continue;
        wrong.push_back(std::string("Keyboard, ") + kActionNames[i]);
        parse_combo(kDefaultKeys[i], keyboard_names(), keys.combo[i]);
    }
    return wrong;
}
