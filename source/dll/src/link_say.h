// What the link program printed in its window now goes to the log, one entry per line.
#pragma once
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "log.h"

inline void link_say(const char* text)
{
    // One log entry per line, without empty ones.
    while (*text) {
        const char* end = std::strchr(text, '\n');
        const size_t n = end ? size_t(end - text) : std::strlen(text);
        if (n && !(n == 1 && text[0] == '\r'))
            vrp::log_line("link: %.*s", int(n), text);
        text += n + (end ? 1 : 0);
    }
}

inline int link_printf(const char* format, ...)
{
    char text[2048];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    link_say(text);
    return n;
}

inline int link_puts(const char* text)
{
    link_say(text);
    return 1;
}
