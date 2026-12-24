// Presses in the game the buttons that the phone menu app sends: SendInput, as if a key were
// pressed. The game's window needs the focus.
#pragma once
#include <windows.h>

namespace menu_input {

// The arrows and the other keys of the navigation block are "extended".
inline bool extended(int vk) {
    switch (vk) {
        case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_INSERT: case VK_DELETE:
        case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: return true;
        default: return false;
    }
}

inline void key(int vk, bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = WORD(vk);
    in.ki.wScan = WORD(MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof in);
}

}  // namespace menu_input
