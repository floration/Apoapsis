#include <cstdarg>
#include <cstdio>

#include "core/core_log.h"

static LogSinkFn* g_log_sink;
static AssertHandlerFn* g_assert_handler;

void log_set_sink(LogSinkFn* sink) { g_log_sink = sink; }

void log_write(LogLevel level, const char* fmt, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (n < 0) buffer[0] = 0;
    if (g_log_sink) g_log_sink(level, buffer);
}

u32 str_format(char* buffer, u32 capacity, const char* fmt, ...) {
    if (capacity == 0) return 0;
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buffer, capacity, fmt, args);
    va_end(args);
    if (n < 0) {
        buffer[0] = 0;
        return 0;
    }
    return (u32)n < capacity ? (u32)n : capacity - 1;
}

void core_set_assert_handler(AssertHandlerFn* fn) { g_assert_handler = fn; }

void core_assert_fail(const char* expr, const char* file, int line) {
    log_write(LOG_ERROR, "ASSERT FAILED: %s (%s:%d)", expr, file, line);
    if (g_assert_handler) g_assert_handler(expr, file, line);
}
