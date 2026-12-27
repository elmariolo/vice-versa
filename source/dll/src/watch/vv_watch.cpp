// Vice-Versa-watch.exe: started by Vice-Versa.dll with the game's process id. It waits for the
// game to end, however it ends (closed, crashed, killed), then ends every adb.exe that is still
// running (the adb server keeps running on its own otherwise), and ends itself.
//   Vice-Versa-watch.exe <game pid> "<path of Vice-Versa.log>"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cwchar>

namespace {

void log(const wchar_t* path, const char* text)
{
    if (!path || !*path)
        return;
    const HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[512];
    const int n = std::snprintf(line, sizeof line, "%02u:%02u:%02u.%03u [%lu] watch: %s\r\n", now.wHour, now.wMinute,
                                now.wSecond, now.wMilliseconds, GetCurrentProcessId(), text);
    DWORD wrote = 0;
    if (n > 0)
        WriteFile(f, line, DWORD(n < int(sizeof line) ? n : int(sizeof line) - 1), &wrote, nullptr);
    CloseHandle(f);
}

// Ends every adb.exe; returns how many.
int end_adb()
{
    int ended = 0;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W e{sizeof e};
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"adb.exe") != 0)
            continue;
        if (const HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, e.th32ProcessID)) {
            if (TerminateProcess(p, 0)) {
                WaitForSingleObject(p, 3000);
                ++ended;
            }
            CloseHandle(p);
        }
    }
    CloseHandle(snap);
    return ended;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2)
        return 1;
    const DWORD pid = DWORD(wcstoul(argv[1], nullptr, 10));
    const wchar_t* log_path = argc >= 3 ? argv[2] : nullptr;

    // One watcher per game: a second one for the same game ends at once.
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\Vice-Versa-watch-%lu", pid);
    const HANDLE one = CreateMutexW(nullptr, TRUE, name);
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;

    const HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!game) {
        log(log_path, "the game is not running; nothing to watch");
        return 0;
    }
    WaitForSingleObject(game, INFINITE);
    CloseHandle(game);
    // The mod ends its own adb programs when the game closes normally: give it that moment.
    Sleep(3000);
    char text[128];
    const int ended = end_adb();
    std::snprintf(text, sizeof text, "the game ended; %d adb process(es) ended", ended);
    log(log_path, text);
    LocalFree(argv);
    return 0;
}
