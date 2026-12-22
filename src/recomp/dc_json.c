#include "dc_json.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char* dc_strdup_n(const char* s, size_t n) {
    char* p = (char*)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static DcJson* alloc_node(DcJsonType t) {
    DcJson* v = (DcJson*)calloc(1, sizeof(DcJson));
    if (v) v->type = t;
    return v;
}

DcJson* dc_json_null(void)   { return alloc_node(DC_JSON_NULL); }
DcJson* dc_json_bool(bool b) { DcJson* v = alloc_node(DC_JSON_BOOL); if (v) v->u.b = b; return v; }
DcJson* dc_json_int(int64_t i) { DcJson* v = alloc_node(DC_JSON_INT); if (v) v->u.i = i; return v; }
DcJson* dc_json_double(double d) { DcJson* v = alloc_node(DC_JSON_DOUBLE); if (v) v->u.d = d; return v; }
DcJson* dc_json_string_n(const char* s, size_t n) {
    DcJson* v = alloc_node(DC_JSON_STRING);
    if (v) v->u.s = dc_strdup_n(s ? s : "", n);
    return v;
}
DcJson* dc_json_string(const char* s) { return dc_json_string_n(s, s ? strlen(s) : 0); }
DcJson* dc_json_array(void)  { return alloc_node(DC_JSON_ARRAY); }
DcJson* dc_json_object(void) { return alloc_node(DC_JSON_OBJECT); }

void dc_json_free(DcJson* v) {
    if (!v) return;
    switch (v->type) {
        case DC_JSON_STRING:
            free(v->u.s);
            break;
        case DC_JSON_ARRAY:
            for (size_t i = 0; i < v->u.arr.len; i++) dc_json_free(v->u.arr.items[i]);
            free(v->u.arr.items);
            break;
        case DC_JSON_OBJECT:
            for (size_t i = 0; i < v->u.obj.len; i++) {
                free(v->u.obj.entries[i].key);
                dc_json_free(v->u.obj.entries[i].val);
            }
            free(v->u.obj.entries);
            break;
        default:
            break;
    }
    free(v);
}

DcJson* dc_json_clone(const DcJson* v) {
    if (!v) return dc_json_null();
    switch (v->type) {
        case DC_JSON_NULL:   return dc_json_null();
        case DC_JSON_BOOL:   return dc_json_bool(v->u.b);
        case DC_JSON_INT:    return dc_json_int(v->u.i);
        case DC_JSON_DOUBLE: return dc_json_double(v->u.d);
        case DC_JSON_STRING: return dc_json_string(v->u.s);
        case DC_JSON_ARRAY: {
            DcJson* a = dc_json_array();
            for (size_t i = 0; i < v->u.arr.len; i++) dc_json_push(a, dc_json_clone(v->u.arr.items[i]));
            return a;
        }
        case DC_JSON_OBJECT: {
            DcJson* o = dc_json_object();
            for (size_t i = 0; i < v->u.obj.len; i++) {
                dc_json_set(o, v->u.obj.entries[i].key, dc_json_clone(v->u.obj.entries[i].val));
            }
            return o;
        }
    }
    return dc_json_null();
}

/* --- Parser --- */
typedef struct {
    const char* s;
    size_t len;
    size_t pos;
    int depth;
} Parser;

static void skip_ws(Parser* p) {
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') p->pos++;
        else break;
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void sb_append_utf8(char** buf, size_t* len, size_t* cap, uint32_t cp) {
    if (*len + 5 > *cap) {
        size_t ncap = (*cap == 0 ? 64 : *cap * 2);
        while (ncap < *len + 5) ncap *= 2;
        char* nb = (char*)realloc(*buf, ncap);
        if (!nb) return;
        *buf = nb;
        *cap = ncap;
    }
    if (cp < 0x80) {
        (*buf)[(*len)++] = (char)cp;
    } else if (cp < 0x800) {
        (*buf)[(*len)++] = (char)(0xC0 | (cp >> 6));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        (*buf)[(*len)++] = (char)(0xE0 | (cp >> 12));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        (*buf)[(*len)++] = (char)(0xF0 | (cp >> 18));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3F));
    }
}

static char* parse_raw_string(Parser* p) {
    if (p->pos >= p->len || p->s[p->pos] != '"') return NULL;
    p->pos++;
    size_t cap = 32, len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) return NULL;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') {
            buf[len] = '\0';
            return buf;
        }
        if (c == '\\') {
            if (p->pos >= p->len) break;
            char e = p->s[p->pos++];
            switch (e) {
                case '"':  case '\\': case '/': sb_append_utf8(&buf, &len, &cap, (uint32_t)e); break;
                case 'b':  sb_append_utf8(&buf, &len, &cap, '\b'); break;
                case 'f':  sb_append_utf8(&buf, &len, &cap, '\f'); break;
                case 'n':  sb_append_utf8(&buf, &len, &cap, '\n'); break;
                case 'r':  sb_append_utf8(&buf, &len, &cap, '\r'); break;
                case 't':  sb_append_utf8(&buf, &len, &cap, '\t'); break;
                case 'u': {
                    if (p->pos + 4 > p->len) { free(buf); return NULL; }
                    int h0 = hex_val(p->s[p->pos]), h1 = hex_val(p->s[p->pos+1]);
                    int h2 = hex_val(p->s[p->pos+2]), h3 = hex_val(p->s[p->pos+3]);
                    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) { free(buf); return NULL; }
                    uint32_t cp = (uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    p->pos += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p->pos + 6 <= p->len && p->s[p->pos] == '\\' && p->s[p->pos+1] == 'u') {
                        int g0 = hex_val(p->s[p->pos+2]), g1 = hex_val(p->s[p->pos+3]);
                        int g2 = hex_val(p->s[p->pos+4]), g3 = hex_val(p->s[p->pos+5]);
                        if (g0 >= 0 && g1 >= 0 && g2 >= 0 && g3 >= 0) {
                            uint32_t lo = (uint32_t)((g0 << 12) | (g1 << 8) | (g2 << 4) | g3);
                            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                                p->pos += 6;
                            }
                        }
                    }
                    sb_append_utf8(&buf, &len, &cap, cp);
                    break;
                }
                default:
                    sb_append_utf8(&buf, &len, &cap, (uint32_t)(unsigned char)e);
                    break;
            }
        } else {
            if (len + 2 > cap) {
                cap *= 2;
                char* nb = (char*)realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            buf[len++] = (char)c;
        }
    }
    free(buf);
    return NULL;
}

static DcJson* parse_value(Parser* p);

static DcJson* parse_number(Parser* p) {
    size_t start = p->pos;
    bool is_float = false;
    if (p->pos < p->len && p->s[p->pos] == '-') p->pos++;
    while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
    if (p->pos < p->len && p->s[p->pos] == '.') {
        is_float = true;
        p->pos++;
        while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        is_float = true;
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-')) p->pos++;
        while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) p->pos++;
    }
    size_t n = p->pos - start;
    if (n == 0 || n >= 120) return NULL;
    char tmp[128];
    memcpy(tmp, p->s + start, n);
    tmp[n] = '\0';
    if (!is_float) {
        char* end = NULL;
        long long iv = strtoll(tmp, &end, 10);
        if (end && *end == '\0') return dc_json_int((int64_t)iv);
    }
    double dv = strtod(tmp, NULL);
    return dc_json_double(isfinite(dv) ? dv : 0.0);
}

static DcJson* parse_array(Parser* p) {
    p->pos++; /* '[' */
    DcJson* arr = dc_json_array();
    if (!arr) return NULL;
    skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return arr; }
    while (p->pos < p->len) {
        DcJson* elem = parse_value(p);
        if (!elem) { dc_json_free(arr); return NULL; }
        dc_json_push(arr, elem);
        skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
        if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return arr; }
        break;
    }
    dc_json_free(arr);
    return NULL;
}

static DcJson* parse_object(Parser* p) {
    p->pos++; /* '{' */
    DcJson* obj = dc_json_object();
    if (!obj) return NULL;
    skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return obj; }
    while (p->pos < p->len) {
        skip_ws(p);
        char* key = parse_raw_string(p);
        if (!key) { dc_json_free(obj); return NULL; }
        skip_ws(p);
        if (p->pos >= p->len || p->s[p->pos] != ':') { free(key); dc_json_free(obj); return NULL; }
        p->pos++;
        DcJson* val = parse_value(p);
        if (!val) { free(key); dc_json_free(obj); return NULL; }
        dc_json_set(obj, key, val);
        free(key);
        skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
        if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return obj; }
        break;
    }
    dc_json_free(obj);
    return NULL;
}

static DcJson* parse_value(Parser* p) {
    if (++p->depth > 64) { p->depth--; return NULL; }
    skip_ws(p);
    DcJson* res = NULL;
    if (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == '{') res = parse_object(p);
        else if (c == '[') res = parse_array(p);
        else if (c == '"') {
            char* s = parse_raw_string(p);
            if (s) {
                res = alloc_node(DC_JSON_STRING);
                if (res) res->u.s = s; else free(s);
            }
        } else if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
            p->pos += 4; res = dc_json_bool(true);
        } else if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
            p->pos += 5; res = dc_json_bool(false);
        } else if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
            p->pos += 4; res = dc_json_null();
        } else if (c == '-' || isdigit((unsigned char)c)) {
            res = parse_number(p);
        }
    }
    p->depth--;
    return res;
}

DcJson* dc_json_parse(const char* text, size_t len) {
    if (!text) return NULL;
    Parser p = { text, len, 0, 0 };
    return parse_value(&p);
}

/* --- Serializer --- */
typedef struct {
    char* buf;
    size_t len;
    size_t cap;
} SBuf;

static void sb_reserve(SBuf* sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t ncap = sb->cap ? sb->cap * 2 : 1024;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    char* nb = (char*)realloc(sb->buf, ncap);
    if (!nb) return;
    sb->buf = nb;
    sb->cap = ncap;
}

static void sb_put(SBuf* sb, const char* s, size_t n) {
    sb_reserve(sb, n);
    if (sb->len + n + 1 <= sb->cap) {
        memcpy(sb->buf + sb->len, s, n);
        sb->len += n;
        sb->buf[sb->len] = '\0';
    }
}

static void sb_str(SBuf* sb, const char* s) {
    sb_put(sb, "\"", 1);
    if (s) {
        for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
            unsigned char c = *p;
            if (c == '"') sb_put(sb, "\\\"", 2);
            else if (c == '\\') sb_put(sb, "\\\\", 2);
            else if (c == '\b') sb_put(sb, "\\b", 2);
            else if (c == '\f') sb_put(sb, "\\f", 2);
            else if (c == '\n') sb_put(sb, "\\n", 2);
            else if (c == '\r') sb_put(sb, "\\r", 2);
            else if (c == '\t') sb_put(sb, "\\t", 2);
            else if (c < 0x20) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", c);
                sb_put(sb, esc, 6);
            } else {
                sb_put(sb, (const char*)p, 1);
            }
        }
    }
    sb_put(sb, "\"", 1);
}

static void sb_write(SBuf* sb, const DcJson* v) {
    if (!v) { sb_put(sb, "null", 4); return; }
    switch (v->type) {
        case DC_JSON_NULL: sb_put(sb, "null", 4); break;
        case DC_JSON_BOOL: sb_put(sb, v->u.b ? "true" : "false", v->u.b ? 4 : 5); break;
        case DC_JSON_INT: {
            char num[32];
            int n = snprintf(num, sizeof(num), "%lld", (long long)v->u.i);
            sb_put(sb, num, (size_t)n);
            break;
        }
        case DC_JSON_DOUBLE: {
            char num[64];
            double d = isfinite(v->u.d) ? v->u.d : 0.0;
            int n = snprintf(num, sizeof(num), "%.12g", d);
            sb_put(sb, num, (size_t)n);
            break;
        }
        case DC_JSON_STRING: sb_str(sb, v->u.s); break;
        case DC_JSON_ARRAY:
            sb_put(sb, "[", 1);
            for (size_t i = 0; i < v->u.arr.len; i++) {
                if (i) sb_put(sb, ",", 1);
                sb_write(sb, v->u.arr.items[i]);
            }
            sb_put(sb, "]", 1);
            break;
        case DC_JSON_OBJECT:
            sb_put(sb, "{", 1);
            for (size_t i = 0; i < v->u.obj.len; i++) {
                if (i) sb_put(sb, ",", 1);
                sb_str(sb, v->u.obj.entries[i].key);
                sb_put(sb, ":", 1);
                sb_write(sb, v->u.obj.entries[i].val);
            }
            sb_put(sb, "}", 1);
            break;
    }
}

char* dc_json_stringify(const DcJson* v, size_t* out_len) {
    SBuf sb = { NULL, 0, 0 };
    sb_reserve(&sb, 64);
    sb_write(&sb, v);
    if (out_len) *out_len = sb.len;
    return sb.buf;
}

/* --- Accessors & Mutators --- */
DcJson* dc_json_get(const DcJson* obj, const char* key) {
    if (!obj || obj->type != DC_JSON_OBJECT || !key) return NULL;
    for (size_t i = 0; i < obj->u.obj.len; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) return obj->u.obj.entries[i].val;
    }
    return NULL;
}

DcJson* dc_json_at(const DcJson* arr, size_t idx) {
    if (!arr || arr->type != DC_JSON_ARRAY || idx >= arr->u.arr.len) return NULL;
    return arr->u.arr.items[idx];
}

size_t dc_json_len(const DcJson* v) {
    if (!v) return 0;
    if (v->type == DC_JSON_ARRAY) return v->u.arr.len;
    if (v->type == DC_JSON_OBJECT) return v->u.obj.len;
    return 0;
}

int64_t dc_json_as_int(const DcJson* v, int64_t def) {
    if (!v) return def;
    if (v->type == DC_JSON_INT) return v->u.i;
    if (v->type == DC_JSON_DOUBLE) return (int64_t)v->u.d;
    if (v->type == DC_JSON_BOOL) return v->u.b ? 1 : 0;
    if (v->type == DC_JSON_STRING && v->u.s && v->u.s[0]) {
        char* end = NULL;
        long long x = strtoll(v->u.s, &end, 10);
        if (end != v->u.s) return (int64_t)x;
    }
    return def;
}

double dc_json_as_double(const DcJson* v, double def) {
    if (!v) return def;
    if (v->type == DC_JSON_DOUBLE) return v->u.d;
    if (v->type == DC_JSON_INT) return (double)v->u.i;
    if (v->type == DC_JSON_STRING && v->u.s && v->u.s[0]) {
        char* end = NULL;
        double d = strtod(v->u.s, &end);
        if (end != v->u.s) return d;
    }
    return def;
}

const char* dc_json_as_str(const DcJson* v, const char* def) {
    if (!v || v->type != DC_JSON_STRING || !v->u.s) return def;
    return v->u.s;
}

bool dc_json_as_bool(const DcJson* v, bool def) {
    if (!v) return def;
    if (v->type == DC_JSON_BOOL) return v->u.b;
    if (v->type == DC_JSON_INT) return v->u.i != 0;
    return def;
}

void dc_json_set(DcJson* obj, const char* key, DcJson* val) {
    if (!obj || obj->type != DC_JSON_OBJECT || !key) { dc_json_free(val); return; }
    if (!val) val = dc_json_null();
    for (size_t i = 0; i < obj->u.obj.len; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) {
            dc_json_free(obj->u.obj.entries[i].val);
            obj->u.obj.entries[i].val = val;
            return;
        }
    }
    if (obj->u.obj.len == obj->u.obj.cap) {
        size_t ncap = obj->u.obj.cap ? obj->u.obj.cap * 2 : 8;
        DcJsonKV* ne = (DcJsonKV*)realloc(obj->u.obj.entries, ncap * sizeof(DcJsonKV));
        if (!ne) { dc_json_free(val); return; }
        obj->u.obj.entries = ne;
        obj->u.obj.cap = ncap;
    }
    obj->u.obj.entries[obj->u.obj.len].key = dc_strdup_n(key, strlen(key));
    obj->u.obj.entries[obj->u.obj.len].val = val;
    obj->u.obj.len++;
}

void dc_json_set_int(DcJson* obj, const char* key, int64_t val) { dc_json_set(obj, key, dc_json_int(val)); }
void dc_json_set_double(DcJson* obj, const char* key, double val) { dc_json_set(obj, key, dc_json_double(val)); }
void dc_json_set_str(DcJson* obj, const char* key, const char* val) { dc_json_set(obj, key, dc_json_string(val)); }
void dc_json_set_bool(DcJson* obj, const char* key, bool val) { dc_json_set(obj, key, dc_json_bool(val)); }

bool dc_json_del(DcJson* obj, const char* key) {
    if (!obj || obj->type != DC_JSON_OBJECT || !key) return false;
    for (size_t i = 0; i < obj->u.obj.len; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) {
            free(obj->u.obj.entries[i].key);
            dc_json_free(obj->u.obj.entries[i].val);
            if (i + 1 < obj->u.obj.len) {
                memmove(&obj->u.obj.entries[i], &obj->u.obj.entries[i + 1],
                        (obj->u.obj.len - i - 1) * sizeof(DcJsonKV));
            }
            obj->u.obj.len--;
            return true;
        }
    }
    return false;
}

void dc_json_push(DcJson* arr, DcJson* val) {
    if (!arr || arr->type != DC_JSON_ARRAY) { dc_json_free(val); return; }
    if (!val) val = dc_json_null();
    if (arr->u.arr.len == arr->u.arr.cap) {
        size_t ncap = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
        DcJson** ni = (DcJson**)realloc(arr->u.arr.items, ncap * sizeof(DcJson*));
        if (!ni) { dc_json_free(val); return; }
        arr->u.arr.items = ni;
        arr->u.arr.cap = ncap;
    }
    arr->u.arr.items[arr->u.arr.len++] = val;
}

void dc_json_set_at(DcJson* arr, size_t idx, DcJson* val) {
    if (!arr || arr->type != DC_JSON_ARRAY || idx >= arr->u.arr.len) {
        dc_json_free(val);
        return;
    }
    if (!val) val = dc_json_null();
    dc_json_free(arr->u.arr.items[idx]);
    arr->u.arr.items[idx] = val;
}

DcJson* dc_json_remove_at(DcJson* arr, size_t idx) {
    if (!arr || arr->type != DC_JSON_ARRAY || idx >= arr->u.arr.len) return NULL;
    DcJson* out = arr->u.arr.items[idx];
    if (idx + 1 < arr->u.arr.len) {
        memmove(&arr->u.arr.items[idx], &arr->u.arr.items[idx + 1],
                (arr->u.arr.len - idx - 1) * sizeof(DcJson*));
    }
    arr->u.arr.len--;
    return out;
}

DcJson* dc_json_get_or_create_obj(DcJson* obj, const char* key) {
    DcJson* v = dc_json_get(obj, key);
    if (!v || v->type != DC_JSON_OBJECT) {
        v = dc_json_object();
        dc_json_set(obj, key, v);
    }
    return v;
}

DcJson* dc_json_get_or_create_arr(DcJson* obj, const char* key) {
    DcJson* v = dc_json_get(obj, key);
    if (!v || v->type != DC_JSON_ARRAY) {
        v = dc_json_array();
        dc_json_set(obj, key, v);
    }
    return v;
}
