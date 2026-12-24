#include "input_block.h"

#include "game_input.h"
#include "log.h"

#include <windows.h>

#include <cstdint>
#include <cstring>

#ifndef QWORD
typedef unsigned __int64 QWORD; // NEXTRAWINPUTBLOCK needs it (the Windows SDK has it in winuser.h)
#endif

#include "MinHook.h"

namespace vrp {
namespace {

using KeyFn = SHORT(WINAPI*)(int);
using KeyboardFn = BOOL(WINAPI*)(PBYTE);
using RawFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using RawBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);

KeyFn o_async = nullptr, o_key = nullptr;
KeyboardFn o_keyboard = nullptr;
RawFn o_raw = nullptr;
RawBufferFn o_raw_buffer = nullptr;
using CursorPosFn = BOOL(WINAPI*)(int, int);
using ClipFn = BOOL(WINAPI*)(const RECT*);
CursorPosFn o_cursor_pos = nullptr;
ClipFn o_clip = nullptr;

bool blocked() { return game_input::g_menu_open.load(std::memory_order_relaxed); }
// The mouse controls the real phone (Insert): its motion goes to the phone, not to the game.
bool phone_mouse() { return game_input::g_block.load(std::memory_order_relaxed); }

// For the log: where the game's mouse comes from while it moves the real phone.
std::atomic<uint32_t> g_from_raw{0}, g_from_buffer{0}, g_cursor_resets{0}, g_clips{0};

// The mouse's motion goes to the real phone, and the game gets none.
void take_mouse(RAWINPUT& raw, std::atomic<uint32_t>& from)
{
    RAWMOUSE& m = raw.data.mouse;
    if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {
        game_input::g_mouse_x += m.lLastX;
        game_input::g_mouse_y += m.lLastY;
        from.fetch_add(1u, std::memory_order_relaxed);
    }
    game_input::g_raw_seen = GetTickCount64();
    m = {};
}

// The menu: a press goes to the menu; a release still reaches the game (no key stays down in it).
// The real phone: the mouse's motion goes to the phone.
void quiet(RAWINPUT& raw, std::atomic<uint32_t>& from)
{
    if (raw.header.dwType == RIM_TYPEMOUSE && phone_mouse())
        take_mouse(raw, from);
    else if (!blocked())
        return;
    else if (raw.header.dwType == RIM_TYPEKEYBOARD && !(raw.data.keyboard.Flags & RI_KEY_BREAK))
        raw.data.keyboard = {};
    else if (raw.header.dwType == RIM_TYPEMOUSE)
        raw.data.mouse = {};
}

// While the mouse moves the real phone, the game may not put the cursor back in the
// middle of its window, or hold it in a small box: then the cursor is free to move.
BOOL WINAPI det_cursor_pos(int x, int y)
{
    if (phone_mouse()) {
        g_cursor_resets.fetch_add(1u, std::memory_order_relaxed);
        return TRUE;
    }
    return o_cursor_pos(x, y);
}

BOOL WINAPI det_clip(const RECT* rect)
{
    if (phone_mouse() && rect) {
        g_clips.fetch_add(1u, std::memory_order_relaxed);
        return o_clip(nullptr);
    }
    return o_clip(rect);
}

SHORT WINAPI det_async(int vk) { return blocked() ? 0 : o_async(vk); }
SHORT WINAPI det_key(int vk) { return blocked() ? 0 : o_key(vk); }

BOOL WINAPI det_keyboard(PBYTE state)
{
    const BOOL ok = o_keyboard(state);
    if (ok && state && blocked())
        std::memset(state, 0, 256);
    return ok;
}

UINT WINAPI det_raw(HRAWINPUT input, UINT command, LPVOID data, PUINT size, UINT header)
{
    const UINT result = o_raw(input, command, data, size, header);
    if ((blocked() || phone_mouse()) && data && command == RID_INPUT && result != UINT(-1) &&
        result >= sizeof(RAWINPUTHEADER))
        quiet(*static_cast<RAWINPUT*>(data), g_from_raw);
    return result;
}

UINT WINAPI det_raw_buffer(PRAWINPUT data, PUINT size, UINT header)
{
    const UINT count = o_raw_buffer(data, size, header);
    if ((blocked() || phone_mouse()) && data && count != UINT(-1)) {
        PRAWINPUT at = data;
        for (UINT i = 0; i < count; ++i, at = NEXTRAWINPUTBLOCK(at))
            quiet(*at, g_from_buffer);
    }
    return count;
}

template <class F> void hook(const char* name, F detour, F& original)
{
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), name));
    MH_STATUS st = target ? MH_CreateHook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original))
                          : MH_ERROR_FUNCTION_NOT_FOUND;
    if (st == MH_OK)
        st = MH_EnableHook(target);
    log_line("input: %s %s", name, st == MH_OK ? "hooked" : MH_StatusToString(st));
}

} // namespace

void input_block_install() noexcept
{
    static bool once = false;
    if (once)
        return;
    once = true;
    LoadLibraryW(L"user32.dll");
    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
        log_line("menu: MinHook init failed (%s): keys reach the game while the menu is open",
                 MH_StatusToString(init));
        return;
    }
    hook("GetAsyncKeyState", &det_async, o_async);
    hook("GetKeyState", &det_key, o_key);
    hook("GetKeyboardState", &det_keyboard, o_keyboard);
    hook("GetRawInputData", &det_raw, o_raw);
    hook("GetRawInputBuffer", &det_raw_buffer, o_raw_buffer);
    hook("SetCursorPos", &det_cursor_pos, o_cursor_pos);
    hook("ClipCursor", &det_clip, o_clip);
}

void real_set_cursor(int x, int y) noexcept
{
    (o_cursor_pos ? o_cursor_pos : &SetCursorPos)(x, y);
}

void real_clip_cursor(const RECT* rect) noexcept
{
    (o_clip ? o_clip : &ClipCursor)(rect);
}

void input_block_report() noexcept
{
    log_line("mouse to the real phone: %u moves from GetRawInputData, %u from GetRawInputBuffer, "
             "%u cursor resets and %u cursor boxes stopped (last 5 s)",
             g_from_raw.exchange(0u), g_from_buffer.exchange(0u), g_cursor_resets.exchange(0u),
             g_clips.exchange(0u));
}

bool real_key_down(int vk) noexcept
{
    const KeyFn get = o_async ? o_async : &GetAsyncKeyState;
    return (get(vk) & 0x8000) != 0;
}

} // namespace vrp
