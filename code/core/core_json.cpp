// JSON parser. See core_json.h.

#include "core/core_json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

struct JsonParser {
    Arena* arena;
    const char* at;
    const char* begin;
    const char* end;
    char* err;
    u32 err_cap;
    bool failed;
    u32 depth;
};

static void json_fail(JsonParser* p, const char* what) {
    if (p->failed) return;
    p->failed = true;
    snprintf(p->err, p->err_cap, "%s at byte %llu", what, (unsigned long long)(p->at - p->begin));
}

static void json_skip_ws(JsonParser* p) {
    while (p->at < p->end && (*p->at == ' ' || *p->at == '\t' || *p->at == '\n' || *p->at == '\r')) p->at++;
}

static JsonValue* json_new(JsonParser* p, u32 type) {
    JsonValue* v = (JsonValue*)arena_try_push(p->arena, sizeof(JsonValue), 8);
    if (!v) {
        json_fail(p, "out of memory");
        return nullptr;
    }
    memset(v, 0, sizeof(*v));
    v->type = type;
    return v;
}

static const char* json_parse_string_raw(JsonParser* p) {
    // p->at is on the opening quote.
    p->at++;
    const char* start = p->at;
    u64 extra = 0;
    while (p->at < p->end && *p->at != '"') {
        if (*p->at == '\\') {
            p->at++;
            extra++;
        }
        p->at++;
    }
    if (p->at >= p->end) {
        json_fail(p, "unterminated string");
        return nullptr;
    }
    u64 raw_len = (u64)(p->at - start);
    char* out = (char*)arena_try_push(p->arena, raw_len + 1, 1);
    if (!out) {
        json_fail(p, "out of memory");
        return nullptr;
    }
    u64 n = 0;
    for (const char* s = start; s < p->at; ++s) {
        if (*s != '\\') {
            out[n++] = *s;
            continue;
        }
        ++s;
        switch (*s) {
            case 'n': out[n++] = '\n'; break;
            case 't': out[n++] = '\t'; break;
            case 'r': out[n++] = '\r'; break;
            case 'b': out[n++] = '\b'; break;
            case 'f': out[n++] = '\f'; break;
            case 'u': {
                // Basic Multilingual Plane only, written as UTF-8.
                u32 cp = 0;
                for (u32 k = 0; k < 4 && s + 1 < p->at; ++k) {
                    char c = *++s;
                    cp = cp * 16 + (u32)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
                }
                if (cp < 0x80) {
                    out[n++] = (char)cp;
                } else if (cp < 0x800) {
                    out[n++] = (char)(0xC0 | (cp >> 6));
                    out[n++] = (char)(0x80 | (cp & 0x3F));
                } else {
                    out[n++] = (char)(0xE0 | (cp >> 12));
                    out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    out[n++] = (char)(0x80 | (cp & 0x3F));
                }
                break;
            }
            default: out[n++] = *s; break;  // \" \\ \/
        }
        if (n > raw_len) n = raw_len;  // (only \u can grow, and it is 6 chars for at most 3 bytes)
    }
    out[n] = 0;
    (void)extra;
    p->at++;  // closing quote
    return out;
}

static JsonValue* json_parse_value(JsonParser* p) {
    json_skip_ws(p);
    if (p->at >= p->end) {
        json_fail(p, "unexpected end");
        return nullptr;
    }
    if (++p->depth > 256) {
        json_fail(p, "nested too deeply");
        return nullptr;
    }
    JsonValue* v = nullptr;
    char c = *p->at;
    if (c == '{' || c == '[') {
        bool obj = c == '{';
        v = json_new(p, obj ? JSON_OBJECT : JSON_ARRAY);
        if (!v) return nullptr;
        p->at++;
        JsonValue* last = nullptr;
        json_skip_ws(p);
        if (p->at < p->end && *p->at == (obj ? '}' : ']')) {
            p->at++;
        } else {
            for (;;) {
                const char* key = nullptr;
                if (obj) {
                    json_skip_ws(p);
                    if (p->at >= p->end || *p->at != '"') {
                        json_fail(p, "expected a member name");
                        return nullptr;
                    }
                    key = json_parse_string_raw(p);
                    if (!key) return nullptr;
                    json_skip_ws(p);
                    if (p->at >= p->end || *p->at != ':') {
                        json_fail(p, "expected ':'");
                        return nullptr;
                    }
                    p->at++;
                }
                JsonValue* child = json_parse_value(p);
                if (!child) return nullptr;
                child->key = key;
                if (last) last->next = child;
                else v->first = child;
                last = child;
                v->count++;
                json_skip_ws(p);
                if (p->at < p->end && *p->at == ',') {
                    p->at++;
                    continue;
                }
                if (p->at < p->end && *p->at == (obj ? '}' : ']')) {
                    p->at++;
                    break;
                }
                json_fail(p, obj ? "expected ',' or '}'" : "expected ',' or ']'");
                return nullptr;
            }
        }
    } else if (c == '"') {
        v = json_new(p, JSON_STRING);
        if (!v) return nullptr;
        v->str = json_parse_string_raw(p);
        if (!v->str) return nullptr;
    } else if (c == 't' || c == 'f' || c == 'n') {
        const char* word = c == 't' ? "true" : c == 'f' ? "false" : "null";
        u64 wl = strlen(word);
        if ((u64)(p->end - p->at) < wl || memcmp(p->at, word, wl) != 0) {
            json_fail(p, "bad literal");
            return nullptr;
        }
        p->at += wl;
        v = json_new(p, c == 'n' ? JSON_NULL : JSON_BOOL);
        if (v && c == 't') v->number = 1;
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        u32 n = 0;
        while (p->at < p->end && n < sizeof(buf) - 1 &&
               ((*p->at >= '0' && *p->at <= '9') || *p->at == '-' || *p->at == '+' || *p->at == '.' || *p->at == 'e' ||
                *p->at == 'E'))
            buf[n++] = *p->at++;
        buf[n] = 0;
        char* stop = nullptr;
        f64 d = strtod(buf, &stop);
        if (stop == buf) {
            json_fail(p, "bad number");
            return nullptr;
        }
        v = json_new(p, JSON_NUMBER);
        if (v) v->number = d;
    } else {
        json_fail(p, "unexpected character");
        return nullptr;
    }
    p->depth--;
    return v;
}

JsonValue* json_parse(Arena* arena, const char* text, u64 len, char* err, u32 err_cap) {
    JsonParser p = {arena, text, text, text + len, err, err_cap, false, 0};
    if (err_cap) err[0] = 0;
    JsonValue* v = json_parse_value(&p);
    if (!v || p.failed) return nullptr;
    json_skip_ws(&p);
    if (p.at < p.end && *p.at != 0) {
        json_fail(&p, "trailing characters");
        return nullptr;
    }
    return v;
}

const JsonValue* json_get(const JsonValue* obj, const char* key) {
    if (!obj || obj->type != JSON_OBJECT) return nullptr;
    for (const JsonValue* c = obj->first; c; c = c->next)
        if (c->key && strcmp(c->key, key) == 0) return c;
    return nullptr;
}

const JsonValue* json_at(const JsonValue* arr, u32 index) {
    if (!arr || (arr->type != JSON_ARRAY && arr->type != JSON_OBJECT)) return nullptr;
    const JsonValue* c = arr->first;
    for (u32 i = 0; c && i < index; ++i) c = c->next;
    return c;
}

f64 json_number(const JsonValue* v, f64 fallback) {
    return v && (v->type == JSON_NUMBER || v->type == JSON_BOOL) ? v->number : fallback;
}

const char* json_string(const JsonValue* v, const char* fallback) {
    return v && v->type == JSON_STRING ? v->str : fallback;
}
