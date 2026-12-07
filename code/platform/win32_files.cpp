#include "platform/win32_files.h"
#include "platform/win32_include.h"

bool win32_read_file(Arena* arena, const wchar_t* path, FileData* out) {
    out->data = nullptr;
    out->size = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < (LONGLONG)GIGABYTES(1);
    if (ok) {
        u8* data = (u8*)arena_try_push(arena, (u64)size.QuadPart + 1, 16);
        ok = data != nullptr;
        u64 total = 0;
        while (ok && total < (u64)size.QuadPart) {
            DWORD chunk = 0;
            DWORD want = (DWORD)(((u64)size.QuadPart - total) > 0x40000000ull ? 0x40000000ull
                                                                                 : (u64)size.QuadPart - total);
            ok = ReadFile(h, data + total, want, &chunk, nullptr) && chunk > 0;
            total += chunk;
        }
        if (ok) {
            data[total] = 0;
            out->data = data;
            out->size = total;
        }
    }
    CloseHandle(h);
    return ok;
}

bool win32_file_time(const wchar_t* path, u64* out_time) {
    WIN32_FILE_ATTRIBUTE_DATA attr;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attr)) return false;
    *out_time = ((u64)attr.ftLastWriteTime.dwHighDateTime << 32) | attr.ftLastWriteTime.dwLowDateTime;
    return true;
}

bool win32_file_exists(const wchar_t* path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }
