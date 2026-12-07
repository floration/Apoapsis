#pragma once
// Logging. Formatting happens here; where the text goes (file, debugger, on-screen ring)
// is decided by a sink the owning module installs. game.dll forwards to the engine's sink.

#include "core/core_types.h"

enum LogLevel : u32 {
    LOG_INFO = 0,
    LOG_WARN = 1,
    LOG_ERROR = 2,
};

typedef void LogSinkFn(LogLevel level, const char* message);

void log_set_sink(LogSinkFn* sink);
void log_write(LogLevel level, const char* fmt, ...);

#define LOGI(...) log_write(LOG_INFO, __VA_ARGS__)
#define LOGW(...) log_write(LOG_WARN, __VA_ARGS__)
#define LOGE(...) log_write(LOG_ERROR, __VA_ARGS__)

// Bounded string formatting helper that always null-terminates.
// Returns the number of characters written (excluding the terminator).
u32 str_format(char* buffer, u32 capacity, const char* fmt, ...);
