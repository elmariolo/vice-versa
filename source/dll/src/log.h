// Small thread-safe log file next to the DLL (Vice-Versa.log).
#pragma once

namespace vrp {

void log_open(const wchar_t* path) noexcept;
void log_line(const char* format, ...) noexcept;
void log_close() noexcept;

// The last lines of the log (oldest first), for the on-screen debug view. Returns how many.
constexpr int kRecentLines = 10;
int log_recent(char (*lines)[256], int max) noexcept;

} // namespace vrp
