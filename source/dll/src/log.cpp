#include "log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>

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
    ReleaseSRWLockExclusive(&g_lock);
    OutputDebugStringA(text);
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
