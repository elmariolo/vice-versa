// Small thread-safe log file next to the DLL (Vice-Versa.log).
#pragma once

namespace vrp {

void log_open(const wchar_t* path) noexcept;
void log_line(const char* format, ...) noexcept;
void log_close() noexcept;

} // namespace vrp
