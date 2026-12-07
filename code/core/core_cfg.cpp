#include <cstdlib>
#include <cstring>

#include "core/core_cfg.h"
#include "core/core_log.h"

static bool cfg_is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static bool cfg_is_key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '.';
}

void cfg_reader_init(CfgReader* r, const char* text, u64 len) {
    r->at = text;
    r->end = text + len;
    r->line = 0;
}

CfgResult cfg_next(CfgReader* r, CfgEntry* out) {
    while (r->at < r->end) {
        // Isolate one line.
        const char* line_start = r->at;
        const char* line_end = line_start;
        while (line_end < r->end && *line_end != '\n') ++line_end;
        r->at = line_end < r->end ? line_end + 1 : line_end;
        r->line += 1;

        // Strip comment and surrounding whitespace.
        const char* p = line_start;
        const char* e = line_end;
        for (const char* c = p; c < e; ++c) {
            if (*c == '#') {
                e = c;
                break;
            }
        }
        while (p < e && cfg_is_space(*p)) ++p;
        while (e > p && cfg_is_space(e[-1])) --e;
        if (p == e) continue;  // blank or comment-only line

        out->line = r->line;
        out->key = p;
        while (p < e && cfg_is_key_char(*p)) ++p;
        out->key_len = (u32)(p - out->key);
        while (p < e && cfg_is_space(*p)) ++p;
        if (out->key_len == 0 || p == e || *p != '=') return CFG_ERROR;
        ++p;
        while (p < e && cfg_is_space(*p)) ++p;
        if (p == e) return CFG_ERROR;
        out->value = p;
        out->value_len = (u32)(e - p);
        return CFG_ENTRY;
    }
    return CFG_END;
}

bool cfg_parse_f32(const char* s, u32 len, f32* out) {
    char buffer[64];
    if (len == 0 || len >= sizeof(buffer)) return false;
    memcpy(buffer, s, len);
    buffer[len] = 0;
    char* end = nullptr;
    f32 v = strtof(buffer, &end);
    if (end != buffer + len) return false;
    if (!(v == v)) return false;  // NaN
    *out = v;
    return true;
}

static void cfg_note_problem(CfgApplyResult* r, const char* fmt, u32 line, const char* s, u32 len) {
    if (r->first_problem[0]) return;
    char token[64];
    u32 n = len < sizeof(token) - 1 ? len : (u32)sizeof(token) - 1;
    memcpy(token, s, n);
    token[n] = 0;
    str_format(r->first_problem, sizeof(r->first_problem), fmt, line, token);
}

CfgApplyResult cfg_apply(const char* text, u64 len, const CfgBinding* bindings, u32 binding_count) {
    CfgApplyResult result = {};
    bool seen[256] = {};
    APO_ASSERT(binding_count <= ARRAY_COUNT(seen));

    CfgReader reader;
    cfg_reader_init(&reader, text, len);
    CfgEntry entry;
    for (;;) {
        CfgResult res = cfg_next(&reader, &entry);
        if (res == CFG_END) break;
        if (res == CFG_ERROR) {
            result.bad_lines += 1;
            cfg_note_problem(&result, "line %u: expected 'key = value' near '%s'", entry.line, entry.key,
                             entry.key_len ? entry.key_len : 1);
            continue;
        }
        u32 match = binding_count;
        for (u32 i = 0; i < binding_count; ++i) {
            if (strlen(bindings[i].key) == entry.key_len &&
                memcmp(bindings[i].key, entry.key, entry.key_len) == 0) {
                match = i;
                break;
            }
        }
        if (match == binding_count) {
            result.unknown_keys += 1;
            cfg_note_problem(&result, "line %u: unknown key '%s'", entry.line, entry.key, entry.key_len);
            continue;
        }
        f32 v;
        if (!cfg_parse_f32(entry.value, entry.value_len, &v)) {
            result.bad_values += 1;
            cfg_note_problem(&result, "line %u: not a number: '%s'", entry.line, entry.value, entry.value_len);
            continue;
        }
        *bindings[match].value = v;
        if (match < ARRAY_COUNT(seen)) seen[match] = true;
        result.applied += 1;
    }
    for (u32 i = 0; i < binding_count && i < ARRAY_COUNT(seen); ++i) {
        if (!seen[i]) {
            result.missing_keys += 1;
            cfg_note_problem(&result, "line %u: missing key '%s'", 0, bindings[i].key, (u32)strlen(bindings[i].key));
        }
    }
    return result;
}
