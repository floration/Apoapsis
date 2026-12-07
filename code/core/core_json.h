#pragma once
// Small JSON parser (M4, for glTF). Parses into a tree allocated from an arena; strings are
// decoded copies. Numbers are f64. Not streaming, not fast: it runs in the offline baker.

#include "core/core_arena.h"

enum JsonType : u32 {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT,
};

struct JsonValue {
    u32 type;
    u32 count;          // array / object: number of children
    f64 number;         // number, or 0/1 for bool
    const char* str;    // string value (null-terminated)
    const char* key;    // member name when inside an object
    JsonValue* first;   // first child
    JsonValue* next;    // next sibling
};

// Returns null on a syntax error and writes a message with the byte offset into `err`.
JsonValue* json_parse(Arena* arena, const char* text, u64 len, char* err, u32 err_cap);

const JsonValue* json_get(const JsonValue* obj, const char* key);  // member, or null
const JsonValue* json_at(const JsonValue* arr, u32 index);         // element, or null
f64 json_number(const JsonValue* v, f64 fallback);
const char* json_string(const JsonValue* v, const char* fallback);
