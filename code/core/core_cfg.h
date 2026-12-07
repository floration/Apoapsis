#pragma once
// Tuning file parser. Format, one setting per line:
//
//   # comment
//   key = value      # trailing comment
//
// Keys are [A-Za-z0-9_.]; values are numbers for now. Blank lines are ignored.

#include "core/core_types.h"

struct CfgEntry {
    const char* key;
    u32 key_len;
    const char* value;
    u32 value_len;
    u32 line;
};

struct CfgReader {
    const char* at;
    const char* end;
    u32 line;
};

enum CfgResult : u32 {
    CFG_END = 0,
    CFG_ENTRY = 1,
    CFG_ERROR = 2,  // malformed line; `out->line` says which, parsing continues on the next call
};

void cfg_reader_init(CfgReader* r, const char* text, u64 len);
CfgResult cfg_next(CfgReader* r, CfgEntry* out);

// Parses a complete float (no trailing junk). Returns false on failure.
bool cfg_parse_f32(const char* s, u32 len, f32* out);

struct CfgBinding {
    const char* key;
    f32* value;
};

struct CfgApplyResult {
    u32 applied;
    u32 unknown_keys;
    u32 bad_values;
    u32 bad_lines;
    u32 missing_keys;
    char first_problem[160];
};

// Applies every `key = number` line whose key matches a binding. Bindings whose key does not
// appear keep their current value and are counted in `missing_keys`. Never logs; the caller
// decides how to report problems.
CfgApplyResult cfg_apply(const char* text, u64 len, const CfgBinding* bindings, u32 binding_count);
