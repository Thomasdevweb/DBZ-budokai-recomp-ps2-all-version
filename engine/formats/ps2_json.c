/* FR : Lecteur JSON borné (profondeur, taille, UTF-8 vérifié) pour les manifestes des mods (DEC-101). */
/* See ps2_json.h. */
#include "formats/ps2_json.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct P {
    const char* s;
    size_t n, i;
    char* err;
    size_t err_size;
    int failed;
} P;

static void fail(P* p, const char* fmt, ...) {
    if (p->failed) return;
    p->failed = 1;
    unsigned line = 1;
    for (size_t k = 0; k < p->i && k < p->n; ++k) line += p->s[k] == '\n';
    char what[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    if (p->err && p->err_size) snprintf(p->err, p->err_size, "line %u: %s", line, what);
}

static void ws(P* p) {
    while (p->i < p->n && (p->s[p->i] == ' ' || p->s[p->i] == '\t' || p->s[p->i] == '\n' || p->s[p->i] == '\r')) ++p->i;
}

static void free_value(Ps2Json* j) {
    if (!j) return;
    free(j->str);
    if (j->item)
        for (size_t k = 0; k < j->len; ++k) free_value(&j->item[k]);
    free(j->item);
    if (j->key)
        for (size_t k = 0; k < j->len; ++k) free(j->key[k]);
    free(j->key);
    memset(j, 0, sizeof *j);
}

/* length of the UTF-8 sequence at s (n bytes left), 0 if invalid */
static size_t utf8_len(const unsigned char* s, size_t n) {
    unsigned c = s[0];
    if (c < 0x80) return 1;
    size_t len;
    uint32_t cp;
    if (c >= 0xc2 && c <= 0xdf) { len = 2; cp = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { len = 3; cp = c & 0x0f; }
    else if (c >= 0xf0 && c <= 0xf4) { len = 4; cp = c & 0x07; }
    else return 0;
    if (len > n) return 0;
    for (size_t k = 1; k < len; ++k) {
        if ((s[k] & 0xc0) != 0x80) return 0;
        cp = cp << 6 | (s[k] & 0x3fu);
    }
    if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
    return len;
}

static int hex4(P* p, uint32_t* v) {
    if (p->n - p->i < 4) return 0;
    *v = 0;
    for (int k = 0; k < 4; ++k) {
        char c = p->s[p->i++];
        unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                   : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
        if (d > 15) return 0;
        *v = *v << 4 | d;
    }
    return 1;
}

static size_t put_utf8(char* o, uint32_t cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xc0 | cp >> 6); o[1] = (char)(0x80 | (cp & 0x3f)); return 2; }
    if (cp < 0x10000) { o[0] = (char)(0xe0 | cp >> 12); o[1] = (char)(0x80 | (cp >> 6 & 0x3f)); o[2] = (char)(0x80 | (cp & 0x3f)); return 3; }
    o[0] = (char)(0xf0 | cp >> 18); o[1] = (char)(0x80 | (cp >> 12 & 0x3f)); o[2] = (char)(0x80 | (cp >> 6 & 0x3f)); o[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

/* at the opening quote; the decoded string is never longer than the text */
static char* string(P* p, size_t* out_len) {
    ++p->i;
    size_t start = p->i, end = start;
    while (end < p->n && p->s[end] != '"') end += p->s[end] == '\\' ? 2 : 1;
    if (end >= p->n) { fail(p, "unterminated string"); return NULL; }
    char* o = malloc(end - start + 1);
    if (!o) { fail(p, "out of memory"); return NULL; }
    size_t k = 0;
    while (p->i < end) {
        unsigned char c = (unsigned char)p->s[p->i];
        if (c < 0x20) { fail(p, "control character in a string"); free(o); return NULL; }
        if (c != '\\') {
            size_t l = utf8_len((const unsigned char*)p->s + p->i, end - p->i);
            if (!l) { fail(p, "invalid UTF-8 in a string"); free(o); return NULL; }
            memcpy(o + k, p->s + p->i, l);
            k += l;
            p->i += l;
            continue;
        }
        ++p->i;
        char e = p->s[p->i++];
        switch (e) {
        case '"': o[k++] = '"'; break;
        case '\\': o[k++] = '\\'; break;
        case '/': o[k++] = '/'; break;
        case 'b': o[k++] = '\b'; break;
        case 'f': o[k++] = '\f'; break;
        case 'n': o[k++] = '\n'; break;
        case 'r': o[k++] = '\r'; break;
        case 't': o[k++] = '\t'; break;
        case 'u': {
            uint32_t cp, lo;
            if (!hex4(p, &cp)) { fail(p, "bad \\u escape"); free(o); return NULL; }
            if (cp >= 0xdc00 && cp <= 0xdfff) { fail(p, "lone low surrogate"); free(o); return NULL; }
            if (cp >= 0xd800 && cp <= 0xdbff) {
                if (p->i + 2 > end || p->s[p->i] != '\\' || p->s[p->i + 1] != 'u') { fail(p, "lone high surrogate"); free(o); return NULL; }
                p->i += 2;
                if (!hex4(p, &lo) || lo < 0xdc00 || lo > 0xdfff) { fail(p, "bad surrogate pair"); free(o); return NULL; }
                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
            }
            k += put_utf8(o + k, cp); /* 6 or 12 escaped bytes give at most 3 or 4 */
            break;
        }
        default: fail(p, "bad escape \\%c", e); free(o); return NULL;
        }
    }
    p->i = end + 1;
    o[k] = 0;
    *out_len = k;
    return o;
}

static int digits(P* p) {
    size_t s = p->i;
    while (p->i < p->n && p->s[p->i] >= '0' && p->s[p->i] <= '9') ++p->i;
    return p->i > s;
}

/* strict JSON number; computed without strtod (no locale) */
static int number(P* p, double* out) {
    size_t s = p->i;
    int neg = 0;
    if (p->s[p->i] == '-') { neg = 1; ++p->i; }
    if (p->i >= p->n) return 0;
    if (p->s[p->i] == '0') ++p->i;
    else if (!digits(p)) return 0;
    size_t int_end = p->i, frac_s = 0, frac_e = 0;
    if (p->i < p->n && p->s[p->i] == '.') {
        ++p->i;
        frac_s = p->i;
        if (!digits(p)) return 0;
        frac_e = p->i;
    }
    long ex = 0;
    if (p->i < p->n && (p->s[p->i] == 'e' || p->s[p->i] == 'E')) {
        ++p->i;
        int eneg = 0;
        if (p->i < p->n && (p->s[p->i] == '+' || p->s[p->i] == '-')) eneg = p->s[p->i++] == '-';
        size_t es = p->i;
        if (!digits(p)) return 0;
        for (size_t k = es; k < p->i; ++k)
            if (ex < 100000) ex = ex * 10 + (p->s[k] - '0');
        if (eneg) ex = -ex;
    }
    double v = 0.0;
    for (size_t k = s + (size_t)neg; k < int_end; ++k) v = v * 10.0 + (p->s[k] - '0');
    for (size_t k = frac_s; k < frac_e; ++k) { v = v * 10.0 + (p->s[k] - '0'); --ex; }
    if (v != 0.0) v *= pow(10.0, (double)ex);
    *out = neg ? -v : v;
    return 1;
}

static int value(P* p, Ps2Json* j, int depth);

static int container(P* p, Ps2Json* j, int depth, int obj) {
    if (depth >= PS2_JSON_MAX_DEPTH) { fail(p, "nested too deep"); return 0; }
    ++p->i;
    j->type = obj ? PS2_JSON_OBJECT : PS2_JSON_ARRAY;
    size_t cap = 0;
    ws(p);
    if (p->i < p->n && p->s[p->i] == (obj ? '}' : ']')) { ++p->i; return 1; }
    for (;;) {
        if (j->len == cap) {
            size_t nc = cap ? cap * 2 : 8;
            Ps2Json* ni = realloc(j->item, nc * sizeof *ni);
            if (!ni) { fail(p, "out of memory"); return 0; }
            j->item = ni;
            if (obj) {
                char** nk = realloc(j->key, nc * sizeof *nk);
                if (!nk) { fail(p, "out of memory"); return 0; }
                j->key = nk;
            }
            cap = nc;
        }
        memset(&j->item[j->len], 0, sizeof *j->item);
        if (obj) {
            ws(p);
            if (p->i >= p->n || p->s[p->i] != '"') { fail(p, "object key expected"); return 0; }
            size_t kl;
            char* k = string(p, &kl);
            if (!k) return 0;
            if (strlen(k) != kl) { free(k); fail(p, "NUL in an object key"); return 0; }
            for (size_t q = 0; q < j->len; ++q)
                if (strcmp(j->key[q], k) == 0) { fail(p, "duplicate key \"%.40s\"", k); free(k); return 0; }
            j->key[j->len] = k;
            ws(p);
            if (p->i >= p->n || p->s[p->i] != ':') { j->key[j->len] = NULL; free(k); fail(p, "':' expected"); return 0; }
            ++p->i;
        }
        ++j->len; /* counted now: freed with j if the value fails */
        if (!value(p, &j->item[j->len - 1], depth + 1)) return 0;
        ws(p);
        if (p->i < p->n && p->s[p->i] == ',') { ++p->i; continue; }
        if (p->i < p->n && p->s[p->i] == (obj ? '}' : ']')) { ++p->i; return 1; }
        fail(p, obj ? "',' or '}' expected" : "',' or ']' expected");
        return 0;
    }
}

static int word(P* p, const char* w) {
    size_t l = strlen(w);
    if (p->n - p->i < l || memcmp(p->s + p->i, w, l) != 0) return 0;
    p->i += l;
    return 1;
}

static int value(P* p, Ps2Json* j, int depth) {
    ws(p);
    if (p->i >= p->n) { fail(p, "value expected"); return 0; }
    char c = p->s[p->i];
    if (c == '{') return container(p, j, depth, 1);
    if (c == '[') return container(p, j, depth, 0);
    if (c == '"') {
        j->type = PS2_JSON_STRING;
        j->str = string(p, &j->len);
        return j->str != NULL;
    }
    if (word(p, "true")) { j->type = PS2_JSON_TRUE; return 1; }
    if (word(p, "false")) { j->type = PS2_JSON_FALSE; return 1; }
    if (word(p, "null")) { j->type = PS2_JSON_NULL; return 1; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        j->type = PS2_JSON_NUMBER;
        if (number(p, &j->num) && isfinite(j->num)) return 1;
        fail(p, "bad number");
        return 0;
    }
    fail(p, "unexpected character '%c'", c);
    return 0;
}

Ps2Json* ps2_json_parse(const char* text, size_t n, char* err, size_t err_size) {
    if (err && err_size) err[0] = 0;
    P p = {text, n, 0, err, err_size, 0};
    if (!text || n > PS2_JSON_MAX_TEXT) { fail(&p, "text missing or too large"); return NULL; }
    if (n >= 3 && memcmp(text, "\xef\xbb\xbf", 3) == 0) p.i = 3; /* UTF-8 byte order mark */
    Ps2Json* j = calloc(1, sizeof *j);
    if (!j) return NULL;
    if (value(&p, j, 0)) {
        ws(&p);
        if (p.i == p.n) return j;
        fail(&p, "text after the value");
    }
    ps2_json_free(j);
    return NULL;
}

void ps2_json_free(Ps2Json* j) {
    if (!j) return;
    free_value(j);
    free(j);
}

const Ps2Json* ps2_json_get(const Ps2Json* j, const char* key) {
    if (!j || j->type != PS2_JSON_OBJECT || !key) return NULL;
    for (size_t k = 0; k < j->len; ++k)
        if (j->key[k] && strcmp(j->key[k], key) == 0) return &j->item[k];
    return NULL;
}

const Ps2Json* ps2_json_at(const Ps2Json* j, size_t i) {
    return j && j->type == PS2_JSON_ARRAY && i < j->len ? &j->item[i] : NULL;
}

size_t ps2_json_count(const Ps2Json* j) { return j && (j->type == PS2_JSON_ARRAY || j->type == PS2_JSON_OBJECT) ? j->len : 0; }

const char* ps2_json_string(const Ps2Json* j, const char* def) { return j && j->type == PS2_JSON_STRING ? j->str : def; }

int ps2_json_bool(const Ps2Json* j, int* out) {
    if (!j || (j->type != PS2_JSON_TRUE && j->type != PS2_JSON_FALSE)) return 0;
    *out = j->type == PS2_JSON_TRUE;
    return 1;
}

int ps2_json_u32(const Ps2Json* j, uint32_t* out) {
    if (!j) return 0;
    if (j->type == PS2_JSON_NUMBER) {
        if (j->num < 0.0 || j->num > 4294967295.0 || floor(j->num) != j->num) return 0;
        *out = (uint32_t)j->num;
        return 1;
    }
    if (j->type != PS2_JSON_STRING || !j->len || j->len > 10 + 2) return 0;
    const char* s = j->str;
    uint64_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s || strlen(s) > 8) return 0;
        for (; *s; ++s) {
            char c = *s;
            unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                       : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
            if (d > 15) return 0;
            v = v << 4 | d;
        }
    } else {
        for (; *s; ++s) {
            if (*s < '0' || *s > '9') return 0;
            v = v * 10 + (uint64_t)(*s - '0');
            if (v > 0xffffffffull) return 0;
        }
    }
    *out = (uint32_t)v;
    return 1;
}
