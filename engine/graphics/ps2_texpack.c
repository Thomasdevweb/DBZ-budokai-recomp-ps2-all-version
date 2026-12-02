/* FR : Packs de textures : .zip de .png nommés par empreinte (+ mots libres) ou par textures.txt (DEC-085). */
/* See ps2_texpack.h. */
#include "graphics/ps2_texpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_png.h"
#include "formats/ps2_zip.h"

#define MAX_FILE ((size_t)1 << 31)       /* pack size read into memory */
#define MAX_PNG ((size_t)256 << 20)      /* one PNG entry */
#define MAX_LIST ((size_t)4 << 20)       /* textures.txt */

/* prio 0: named by textures.txt, 1: by the file's own name */
typedef struct Entry { uint64_t hash; uint32_t index, prio; } Entry;

struct Ps2TexPack {
    uint8_t* data;
    size_t size;
    Ps2Zip zip;
    Entry* e;  /* sorted by hash */
    uint32_t n;
    uint32_t bad;
};

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex16(const char* s, uint64_t* h) {
    uint64_t v = 0;
    for (int i = 0; i < 16; ++i) {
        int d = hexval(s[i]);
        if (d < 0) return 0;
        v = v << 4 | (uint64_t)d;
    }
    *h = v;
    return 1;
}

static int is_png(const char* s, size_t n) {
    return n >= 4 && s[n - 4] == '.' && (s[n - 3] | 0x20) == 'p' && (s[n - 2] | 0x20) == 'n' && (s[n - 1] | 0x20) == 'g';
}

/* "<any folder>/<16 hex>.png" or "<16 hex><_ - space .><any words>.png"
 * (extension in any case) -> hash. DEC-085: the words after the name are
 * free, so a pack can say what each picture is. */
static int name_hash(const char* name, uint64_t* h) {
    const char* b = strrchr(name, '/');
    b = b ? b + 1 : name;
    size_t n = strlen(b);
    if (n < 20 || !is_png(b, n)) return 0;
    if (n > 20 && b[16] != '_' && b[16] != '-' && b[16] != ' ' && b[16] != '.') return 0;
    return hex16(b, h);
}

/* DEC-085: textures.txt (at the root of the pack) names the file of a
 * texture freely: one "<16 hex> = <path in the pack>.png" per line, '#'
 * starts a comment. A file may serve several textures. Bad lines are
 * reported (8 at most) and skipped. Returns the entries added. */
static uint32_t read_list(Ps2TexPack* p, const char* path) {
    uint32_t li = p->zip.count;
    for (uint32_t i = 0; i < p->zip.count; ++i)
        if (!p->zip.entries[i].is_dir && strcmp(p->zip.entries[i].name, "textures.txt") == 0) li = i;
    if (li == p->zip.count) return 0;
    uint8_t* text = ps2_zip_extract(&p->zip, li, MAX_LIST);
    if (!text) { fprintf(stderr, "texture pack %s: textures.txt unreadable\n", path); return 0; }
    size_t size = p->zip.entries[li].size;
    uint32_t added = 0, bad = 0, line = 0;
    for (size_t s = 0; s < size;) {
        size_t e = s;
        while (e < size && text[e] != '\n') ++e;
        ++line;
        char buf[600];
        size_t n = e - s < sizeof buf - 1 ? e - s : sizeof buf - 1;
        memcpy(buf, text + s, n);
        buf[n] = 0;
        s = e + 1;
        char* c = strchr(buf, '#');
        if (c) *c = 0;
        char* a = buf;
        while (*a == ' ' || *a == '\t') ++a;
        size_t l = strlen(a);
        while (l && (a[l - 1] == ' ' || a[l - 1] == '\t' || a[l - 1] == '\r')) a[--l] = 0;
        if (!l) continue;
        uint64_t h;
        char* f = a + 16;
        while (*f == ' ' || *f == '\t') ++f;
        int ok = l > 16 && hex16(a, &h) && (a[16] == ' ' || a[16] == '\t' || a[16] == '=') && *f == '=';
        uint32_t idx = p->zip.count;
        if (ok) {
            ++f;
            while (*f == ' ' || *f == '\t') ++f;
            ok = is_png(f, strlen(f));
            for (uint32_t i = 0; ok && i < p->zip.count; ++i)
                if (!p->zip.entries[i].is_dir && strcmp(p->zip.entries[i].name, f) == 0) { idx = i; break; }
            ok = ok && idx < p->zip.count;
        }
        if (!ok) {
            if (bad++ < 8) fprintf(stderr, "texture pack %s: textures.txt line %u ignored\n", path, line);
            continue;
        }
        p->e[p->n].hash = h;
        p->e[p->n].index = idx;
        p->e[p->n].prio = 0;
        ++p->n;
        ++added;
    }
    free(text);
    return added;
}

static int cmp_entry(const void* a, const void* b) {
    const Entry *x = a, *y = b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    if (x->prio != y->prio) return x->prio < y->prio ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

Ps2TexPack* ps2_texpack_open(const char* path, char* err, size_t err_size) {
    FILE* f = fopen(path, "rb");
    if (!f) { snprintf(err, err_size, "cannot open %s", path); return NULL; }
    Ps2TexPack* p = calloc(1, sizeof *p);
    if (!p) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_END) != 0) goto io;
    long sz = ftell(f);
    if (sz <= 0 || (size_t)sz > MAX_FILE || fseek(f, 0, SEEK_SET) != 0) goto io;
    p->size = (size_t)sz;
    p->data = malloc(p->size);
    if (!p->data || fread(p->data, 1, p->size, f) != p->size) goto io;
    fclose(f);
    f = NULL;
    if (!ps2_zip_open(&p->zip, p->data, p->size)) { snprintf(err, err_size, "%s: not a readable .zip", path); goto fail; }
    /* room for every entry, and for every line textures.txt may hold (a
     * valid line has more than 16 characters) */
    size_t cap = (size_t)p->zip.count + MAX_LIST / 17 + 2;
    p->e = calloc(cap, sizeof *p->e);
    if (!p->e) goto fail;
    (void)read_list(p, path);
    for (uint32_t i = 0; i < p->zip.count; ++i) {
        uint64_t h;
        if (!p->zip.entries[i].is_dir && name_hash(p->zip.entries[i].name, &h)) { p->e[p->n].hash = h; p->e[p->n].index = i; p->e[p->n].prio = 1; ++p->n; }
    }
    if (!p->n) { snprintf(err, err_size, "%s: no texture (<16 hex digits>.png, or textures.txt)", path); goto fail; }
    qsort(p->e, p->n, sizeof *p->e, cmp_entry);
    /* a name twice: textures.txt first, then the first entry of the archive */
    uint32_t k = 0;
    for (uint32_t i = 0; i < p->n; ++i)
        if (!k || p->e[k - 1].hash != p->e[i].hash) p->e[k++] = p->e[i];
    p->n = k;
    return p;
io:
    snprintf(err, err_size, "cannot read %s", path);
fail:
    if (f) fclose(f);
    ps2_texpack_close(p);
    return NULL;
}

void ps2_texpack_close(Ps2TexPack* p) {
    if (!p) return;
    ps2_zip_close(&p->zip);
    free(p->e);
    free(p->data);
    free(p);
}

uint32_t ps2_texpack_count(const Ps2TexPack* p) { return p ? p->n : 0; }

static const Entry* find(const Ps2TexPack* p, uint64_t h) {
    uint32_t lo = 0, hi = p->n;
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (p->e[m].hash < h) lo = m + 1;
        else hi = m;
    }
    return lo < p->n && p->e[lo].hash == h ? &p->e[lo] : NULL;
}

int ps2_texpack_has(const Ps2TexPack* p, uint64_t hash) { return p && find(p, hash) != NULL; }

uint8_t* ps2_texpack_load(Ps2TexPack* p, uint64_t hash, uint32_t* w, uint32_t* h) {
    const Entry* e = p ? find(p, hash) : NULL;
    if (!e) return NULL;
    uint8_t* file = ps2_zip_extract(&p->zip, e->index, MAX_PNG);
    uint8_t* rgba = NULL;
    if (!file || !ps2_png_read(file, p->zip.entries[e->index].size, &rgba, w, h)) {
        if (p->bad++ < 8) fprintf(stderr, "texture pack: %s unreadable (kept the original)\n", p->zip.entries[e->index].name);
        free(file);
        return NULL;
    }
    free(file);
    size_t n = (size_t)*w * *h;
    for (size_t i = 0; i < n; ++i) rgba[i * 4 + 3] = (uint8_t)((rgba[i * 4 + 3] + 1u) / 2u); /* 255 -> 0x80 */
    return rgba;
}

static uint32_t bitsof(uint64_t v, unsigned lo, unsigned n) { return (uint32_t)((v >> lo) & ((1ull << n) - 1ull)); }

static void rgba16(uint32_t v, uint64_t texa, uint8_t* o) {
    uint32_t ta0 = bitsof(texa, 0, 8), aem = bitsof(texa, 15, 1), ta1 = bitsof(texa, 32, 8);
    o[0] = (uint8_t)((v & 31u) << 3);
    o[1] = (uint8_t)(((v >> 5) & 31u) << 3);
    o[2] = (uint8_t)(((v >> 10) & 31u) << 3);
    o[3] = (uint8_t)((v & 0x8000u) ? ta1 : (aem && (v & 0x7fffu) == 0) ? 0 : ta0);
}

int ps2_texpack_decode(const Ps2Gs* gs, uint64_t tex0, uint64_t texa, const uint16_t* clut, uint8_t* rgba) {
    const uint32_t tbp = bitsof(tex0, 0, 14), tbw = bitsof(tex0, 14, 6), psm = bitsof(tex0, 20, 6);
    const uint32_t tw = bitsof(tex0, 26, 4), th = bitsof(tex0, 30, 4);
    const uint32_t cpsm = bitsof(tex0, 51, 4), csa = bitsof(tex0, 56, 5);
    if (!ps2_gs_psm_valid(psm) || tw > 10 || th > 10) return 0;
    const uint16_t* c = clut ? clut : gs->clut;
    const int pal = psm == PS2_PSMT8 || psm == PS2_PSMT4 || psm == PS2_PSMT8H || psm == PS2_PSMT4HL || psm == PS2_PSMT4HH;
    const uint32_t ta0 = bitsof(texa, 0, 8), aem = bitsof(texa, 15, 1);
    uint8_t* o = rgba;
    for (uint32_t y = 0; y < (1u << th); ++y)
        for (uint32_t x = 0; x < (1u << tw); ++x, o += 4) {
            uint32_t raw = ps2_gs_read_pixel(gs->vram, psm, tbp, tbw, x, y);
            uint32_t fmt = psm;
            if (pal) {
                if (cpsm == 0) {
                    uint32_t e = (csa * 16u + raw) & 255u;
                    raw = (uint32_t)c[e] | (uint32_t)c[256u + e] << 16;
                    fmt = PS2_PSMCT32;
                } else {
                    raw = c[(csa * 16u + raw) & 511u];
                    fmt = PS2_PSMCT16;
                }
            }
            if (fmt == PS2_PSMCT32 || fmt == PS2_PSMZ32) {
                o[0] = (uint8_t)raw; o[1] = (uint8_t)(raw >> 8); o[2] = (uint8_t)(raw >> 16); o[3] = (uint8_t)(raw >> 24);
            } else if (fmt == PS2_PSMCT24 || fmt == PS2_PSMZ24) {
                raw &= 0xffffffu;
                o[0] = (uint8_t)raw; o[1] = (uint8_t)(raw >> 8); o[2] = (uint8_t)(raw >> 16);
                o[3] = (uint8_t)(aem && raw == 0 ? 0 : ta0);
            } else {
                rgba16(raw & 0xffffu, texa, o);
            }
        }
    return 1;
}

uint64_t ps2_texpack_hash(const uint8_t* rgba, uint32_t w, uint32_t h) {
    uint64_t x = 14695981039346656037ull;
    const uint8_t head[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8)};
    for (int i = 0; i < 4; ++i) x = (x ^ head[i]) * 1099511628211ull;
    for (size_t i = 0; i < (size_t)w * h * 4; ++i) x = (x ^ rgba[i]) * 1099511628211ull;
    return x;
}

int ps2_texpack_export(const char* dir, uint64_t hash, const uint8_t* rgba, uint32_t w, uint32_t h) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%016llx.png", dir, (unsigned long long)hash);
    FILE* f = fopen(path, "rb");
    if (f) { fclose(f); return 0; }
    size_t n = (size_t)w * h;
    uint8_t* c = malloc(n * 4);
    if (!c) return 0;
    for (size_t i = 0; i < n; ++i) {
        memcpy(c + i * 4, rgba + i * 4, 3);
        unsigned a = rgba[i * 4 + 3];
        c[i * 4 + 3] = (uint8_t)(a >= 0x80u ? 255u : a * 2u);
    }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(c, w, h, &sz);
    free(c);
    if (!png) return 0;
    int ok = 0;
    f = fopen(path, "wb");
    if (f) { ok = fwrite(png, 1, sz, f) == sz; ok = (fclose(f) == 0) && ok; }
    free(png);
    return ok;
}
