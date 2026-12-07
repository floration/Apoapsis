#pragma once
#include "core/core_arena.h"

struct FileData {
    u8* data;  // null-terminated (one extra byte) so text files can be used as C strings
    u64 size;
};

// Reads a whole file into `arena`. Opens with full sharing so editors and build tools can
// keep the file open. Returns false if the file is missing or unreadable.
bool win32_read_file(Arena* arena, const wchar_t* path, FileData* out);

// Last-write time of a file as a 64-bit FILETIME value; false if the file does not exist.
bool win32_file_time(const wchar_t* path, u64* out_time);

bool win32_file_exists(const wchar_t* path);
