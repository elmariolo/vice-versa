// Vice-Versa.dll entry point.
// Loaded by the launcher as a mod DLL. DllMain only starts a worker thread;
// the worker waits for the game image, installs the phone hooks and locates
// the label tables.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "app_buttons.h"
#include "buttons.h"
#include "d3d12_hooks.h"
#include "game_image.h"
#include "log.h"
#include "ringtone_sound.h"
#include "game_icons.h"
#include "phone_state.h"
#include "real_phone_control.h"
#include "link_service.h"
#include "link_menu.h"
#include "input_block.h"
#include "text_labels.h"

#include <string>

namespace {

HMODULE g_module = nullptr;

std::wstring module_dir()
{
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
    std::wstring dir(path, n);
    const auto slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : dir.substr(0, slash + 1);
}

void pin_module()
{
    // Hooks point into this DLL, so it must never be unloaded while the game runs.
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&pin_module), &pinned);
}

// When the game's window is gone, the game is closing: the mod ends its programs (adb and
// its server), and if the game is still there 10 s later, the mod ends it, so that nothing
// of it stays running.
DWORD WINAPI close_watch(void*)
{
    constexpr int force_seconds = 10;
    HWND seen = nullptr;
    ULONGLONG gone_since = 0;
    for (;; Sleep(250)) {
        const HWND window = vrp::d3d12_game_window();
        if (window && IsWindow(window)) {
            seen = window;
            gone_since = 0;
            continue;
        }
        if (!seen)
            continue;
        const ULONGLONG now = GetTickCount64();
        if (!gone_since)
            gone_since = now;
        else if (now - gone_since >= 2000) // not a window made again (another display mode)
            break;
    }
    vrp::log_line("game: its window closed; ending the mod's programs");
    vrp::link_service_stop();
    Sleep(static_cast<DWORD>(force_seconds) * 1000u);
    vrp::log_line("game: still running %d s after its window closed; ending it", force_seconds);
    vrp::link_service_kill_now();
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

// Vice-Versa-watch.exe waits for the game to end, however it ends (a crash too), and then ends
// every adb.exe still running. It leaves the game's job if the job allows it, so that it
// outlives the game.
void start_watch(const std::wstring& dir, const std::wstring& log_name)
{
    const std::wstring exe = dir + L"Vice-Versa-watch.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        vrp::log_line("watch: Vice-Versa-watch.exe is not in the mod's folder: adb may stay running after the game");
        return;
    }
    wchar_t pid[16];
    wsprintfW(pid, L"%lu", GetCurrentProcessId());
    std::wstring command = L"\"" + exe + L"\" " + pid + L" \"" + log_name + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    bool apart = true;
    BOOL ok = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                             CREATE_BREAKAWAY_FROM_JOB | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
    if (!ok) {
        apart = false;
        ok = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            dir.c_str(), &si, &pi);
    }
    if (!ok) {
        vrp::log_line("watch: Vice-Versa-watch.exe does not start (error %lu)", GetLastError());
        return;
    }
    vrp::log_line("watch: Vice-Versa-watch.exe watches the game (pid %lu)%s", pi.dwProcessId,
                  apart ? "" : "; it could not leave the game's job, so a crash may end it too");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

DWORD WINAPI worker(void*)
{
    // Everything the mod uses lives in a folder named like the DLL, next to it:
    // mods\Vice-Versa.dll and mods\Vice-Versa\ (ini, log, and later
    // adb, scrcpy and the app).
    const std::wstring dll_dir = module_dir();
    const std::wstring dir = dll_dir + L"Vice-Versa\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring ini = dir + L"Vice-Versa.ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // The keys, with their normal values.
        FILE* f = nullptr;
        if (_wfopen_s(&f, ini.c_str(), L"wb") == 0 && f) {
            std::fputs(kDefaultIni, f);
            std::fclose(f);
        }
    }
    const DWORD pid = GetCurrentProcessId();

    // One copy per process: a second copy (same DLL loaded twice, or under
    // another name) would hook the same functions again.
    wchar_t name[96];
    wsprintfW(name, L"Local\\ViceVersa.Process.%lu", pid);
    HANDLE process_guard = CreateMutexW(nullptr, FALSE, name);
    const bool duplicate = process_guard && GetLastError() == ERROR_ALREADY_EXISTS;

    // One process per session runs the phone link: the first one that finds the game.
    // Here we only peek, to pick the log name.
    constexpr wchar_t kGameName[] = L"Local\\ViceVersa.Game";
    HANDLE existing_game = OpenMutexW(SYNCHRONIZE, FALSE, kGameName);
    const bool first = !duplicate && !existing_game;
    if (existing_game)
        CloseHandle(existing_game);

    std::wstring log_name = dir + L"Vice-Versa.log";
    if (duplicate || !first) {
        wchar_t suffix[64];
        wsprintfW(suffix, L"Vice-Versa-%lu%s.log", pid, duplicate ? L"-duplicate" : L"");
        log_name = dir + suffix;
    }
    vrp::log_open(log_name.c_str());

    wchar_t exe[MAX_PATH]{}, self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    GetModuleFileNameW(g_module, self, MAX_PATH);
    vrp::log_line("Vice-Versa: started (pid %lu) 1.2", pid);
    vrp::log_line("process: %ls", exe);
    vrp::log_line("dll: %ls (module 0x%p)", self, static_cast<void*>(g_module));
    vrp::log_line("files: %ls", dir.c_str());
    if (duplicate) {
        vrp::log_line("another copy of Vice-Versa is already running in this process; "
                      "this copy stays off. Remove the extra DLL from the mods folder.");
        return 0;
    }
    if (!first)
        vrp::log_line("another process of this session already runs Vice-Versa's phone link");

    constexpr int wait_seconds = 600; // for the runner to map the game image

    // 0. Direct3D 12 hooks first: the game must not create its device before them.
    {
        char narrow[MAX_PATH]{};
        WideCharToMultiByte(CP_ACP, 0, ini.c_str(), -1, narrow, MAX_PATH, nullptr, nullptr);
        vrp::app_buttons_init(narrow);
        vrp::real_phone_init(narrow);
    }
    {
        // [Menu] Key: F1 to F24 (default F11).
        wchar_t key[16]{};
        GetPrivateProfileStringW(L"Menu", L"Key", L"F11", key, 16, ini.c_str());
        const int n = (key[0] == L'F' || key[0] == L'f') ? _wtoi(key + 1) : 0;
        if (n >= 1 && n <= 24)
            vrp::link_menu_set_key(VK_F1 + n - 1);
        else
            vrp::log_line("Vice-Versa.ini: [Menu] Key must be F1 to F24; F11 is used");
        // [Menu] Debug=true: the menu's Debug part. Not in the ini as it comes: it is added on purpose.
        wchar_t debug[16]{};
        GetPrivateProfileStringW(L"Menu", L"Debug", L"", debug, 16, ini.c_str());
        const bool on = _wcsicmp(debug, L"true") == 0 || _wcsicmp(debug, L"1") == 0 || _wcsicmp(debug, L"yes") == 0;
        vrp::link_menu_set_debug_menu(on);
        if (on)
            vrp::log_line("Vice-Versa.ini: [Menu] Debug=true, the menu shows its Debug part");
    }
    vrp::d3d12_hooks_install();
    vrp::input_block_install();
    {
        HANDLE watch = CreateThread(nullptr, 0, close_watch, nullptr, 0, nullptr);
        if (watch)
            CloseHandle(watch);
    }

    // 1. Wait for the runner to map the game image.
    vrp::GameImage image;
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(wait_seconds) * 1000u;
    bool announced = false;
    while (!vrp::find_game_image(image)) {
        if (!announced) {
            vrp::log_line("game: waiting for game_scarlett_master.exe 1.0.2.1 to be mapped");
            announced = true;
        }
        if (GetTickCount64() > deadline) {
            vrp::log_line("game: no 1.0.2.1 image after %d s; giving up", wait_seconds);
            return 0;
        }
        Sleep(250);
    }
    vrp::log_line("game: image at 0x%llX size=%u code ranges=%zu",
                  static_cast<unsigned long long>(image.base), image.size, image.code.size());

    // The phone link, only in the first process that runs the game.
    HANDLE game_guard = CreateMutexW(nullptr, FALSE, kGameName);
    const bool runs_link = game_guard && GetLastError() != ERROR_ALREADY_EXISTS;
    vrp::log_line(runs_link ? "link: this process runs the phone link"
                            : "link: another process already runs the phone link");
    if (runs_link) {
        char narrow[MAX_PATH]{};
        WideCharToMultiByte(CP_ACP, 0, dir.c_str(), -1, narrow, MAX_PATH, nullptr, nullptr);
        start_watch(dir, log_name);
        vrp::link_service_start(narrow);
        vrp::ringtone_prepare();  // every ringtone of the game, ready for the app
        vrp::game_icons_start();
    }

    // 2. Install the hooks. The runner can still be writing code right after
    //    mapping, so retry for a while before giving up.
    pin_module();
    bool hooked = false;
    for (int attempt = 0; attempt < 240 && !hooked; ++attempt) {
        hooked = vrp::phone_state_start(image);
        if (!hooked)
            Sleep(500);
        if (!hooked && attempt == 0)
            vrp::log_line("hooks: retrying for up to 2 minutes");
    }
    if (!hooked) {
        vrp::log_line("hooks: not installed; phone state is off");
        return 0;
    }
    // 3. Label words (caller names) after the hooks, so state flows meanwhile.
    {
        const ULONGLONG started = GetTickCount64();
        const bool ok = vrp::text_labels_init(image);
        vrp::phone_state_set_labels_ready(ok);
        vrp::log_line("labels: scan took %llu ms", GetTickCount64() - started);
    }
    for (;;) { // light housekeeping for the rest of the game
        Sleep(5000);
        vrp::d3d12_hooks_check();
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_DETACH) {
        // The game ends (the DLL is pinned, so this is the end of the process):
        // adb and its server end with it. Kernel calls only.
        vrp::link_service_kill_now();
        return TRUE;
    }
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
    }
    return TRUE;
}
