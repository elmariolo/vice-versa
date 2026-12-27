#include "log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace vrp {
namespace {
SRWLOCK g_lock = SRWLOCK_INIT;
HANDLE g_file = INVALID_HANDLE_VALUE;
} // namespace

void log_open(const wchar_t* path) noexcept
{
    AcquireSRWLockExclusive(&g_lock);
    if (g_file == INVALID_HANDLE_VALUE) {
        // Start a fresh file, then append: several processes may share it.
        HANDLE fresh = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (fresh != INVALID_HANDLE_VALUE)
            CloseHandle(fresh);
        g_file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    ReleaseSRWLockExclusive(&g_lock);
}

// The last lines, for the on-screen debug view.
char g_recent[kRecentLines][256]{};
int g_recent_next = 0, g_recent_count = 0;

void log_line(const char* format, ...) noexcept
{
    char text[1024];
    SYSTEMTIME now{};
    GetLocalTime(&now);
    int used = std::snprintf(text, sizeof(text), "%02u:%02u:%02u.%03u [%lu] ", now.wHour,
                             now.wMinute, now.wSecond, now.wMilliseconds, GetCurrentProcessId());
    if (used < 0)
        used = 0;
    va_list args;
    va_start(args, format);
    const int more = std::vsnprintf(text + used, sizeof(text) - static_cast<size_t>(used) - 2u,
                                    format, args);
    va_end(args);
    if (more > 0)
        used += more;
    if (used > static_cast<int>(sizeof(text)) - 3)
        used = static_cast<int>(sizeof(text)) - 3;
    text[used++] = '\r';
    text[used++] = '\n';
    text[used] = '\0';

    AcquireSRWLockExclusive(&g_lock);
    if (g_file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_file, text, static_cast<DWORD>(used), &written, nullptr);
    }
    {
        // The time and the text, without the process number.
        char* const line = g_recent[g_recent_next];
        const char* const body = std::strstr(text, "] ");
        std::snprintf(line, sizeof g_recent[0], "%.12s %s", text, body ? body + 2 : text);
        for (char* c = line; *c; ++c)
            if (*c == '\r' || *c == '\n')
                *c = '\0';
        g_recent_next = (g_recent_next + 1) % kRecentLines;
        if (g_recent_count < kRecentLines)
            ++g_recent_count;
    }
    ReleaseSRWLockExclusive(&g_lock);
    OutputDebugStringA(text);
}

int log_recent(char (*lines)[256], int max) noexcept
{
    AcquireSRWLockShared(&g_lock);
    const int n = g_recent_count < max ? g_recent_count : max;
    for (int i = 0; i < n; ++i) {
        const int at = (g_recent_next - n + i + kRecentLines) % kRecentLines;
        std::memcpy(lines[i], g_recent[at], sizeof g_recent[0]);
    }
    ReleaseSRWLockShared(&g_lock);
    return n;
}

void log_close() noexcept
{
    AcquireSRWLockExclusive(&g_lock);
    if (g_file != INVALID_HANDLE_VALUE) {
        CloseHandle(g_file);
        g_file = INVALID_HANDLE_VALUE;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

} // namespace vrp
