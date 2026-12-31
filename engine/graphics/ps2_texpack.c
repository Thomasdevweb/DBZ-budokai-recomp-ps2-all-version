/* FR : Packs de textures : .zip de .png nommés par empreinte (+ mots libres) ou par textures.txt (DEC-085). */
/* See ps2_texpack.h. */
#include "graphics/ps2_texpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_png.h"
#include "formats/ps2_zip.h"

#define MAX_PNG ((size_t)256 << 20)      /* one PNG entry */
#define MAX_TEXELS (4096u * 4096u) /* of one picture */
#define MAX_LIST ((size_t)4 << 20)       /* textures.txt */
#define MAX_SOURCES 128

/* prio 0: named by textures.txt, 1: by the file's own name */
typedef struct Entry { uint64_t hash; uint32_t source, index, prio; } Entry;

/* DEC-101: a pack is made of sources, earlier ones first: a .zip (a whole
 * pack, or the textures folder of a zipped mod) or a folder of a mod */
typedef struct Source {
    Ps2Zip zip;
    size_t prefix_len;      /* entries under "<prefix>/" only (0: all) */
    char* prefix;
    char* dir;              /* folder source: dir and its files */
    char** files;
    uint32_t nfiles;
} Source;

/* ISSUE-119: a PNG named by its place on the disc, not by a hash */
typedef struct Place { uint32_t source, index; Ps2TexPlace where; } Place;

struct Ps2TexPack {
    Source src[MAX_SOURCES];
    uint32_t nsrc;
    Entry* e;  /* sorted by hash, one per hash */
    uint32_t n, cap;
    Place* pl; /* named by their place, until ps2_texpack_name_places */
    uint32_t npl, plcap;
    Ps2TexRect* rect; /* distinct areas of the named places */
    uint32_t nrect;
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

/* ISSUE-119: "<folder>/e<entry>_0x<offset>_t<texture>.png" (DBZ Studio's
 * name for a texture it cannot name by hash; words may follow as above):
 * folder = archive on the disc without ".AFS"; a file at the root of the
 * source takes the source's own folder (a mod's "textures": "DATA_JP").
 * 1 if parsed. */
static int name_place(const char* name, const char* root, Ps2TexPlace* w) {
    const char* b = strrchr(name, '/');
    const char* f;
    size_t fl;
    if (b) {
        f = b;
        while (f > name && f[-1] != '/') --f;
        fl = (size_t)(b - f);
    } else {
        if (!root) return 0;
        b = name - 1;
        size_t rl = strlen(root);
        while (rl && (root[rl - 1] == '/' || root[rl - 1] == '\\')) --rl;
        f = root + rl;
        while (f > root && f[-1] != '/' && f[-1] != '\\') --f;
        fl = (size_t)(root + rl - f);
    }
    size_t n = strlen(b + 1);
    if (fl == 0 || fl >= sizeof w->archive || !is_png(b + 1, n)) return 0;
    const char* c = b + 1;
    unsigned long long v[3];
    const char* pre[3] = {"e", "_0x", "_t"};
    for (int k = 0; k < 3; ++k) {
        size_t pl = strlen(pre[k]);
        if (strncmp(c, pre[k], pl) != 0) return 0;
        c += pl;
        int base = k == 1 ? 16 : 10, digits = 0;
        v[k] = 0;
        for (;; ++c, ++digits) {
            int d = base == 16 ? hexval(*c) : (*c >= '0' && *c <= '9' ? *c - '0' : -1);
            if (d < 0) break;
            if (digits >= 9) return 0;
            v[k] = v[k] * (unsigned)base + (unsigned)d;
        }
        if (!digits) return 0;
    }
    if (*c != '.' && *c != '_' && *c != '-' && *c != ' ') return 0;
    memcpy(w->archive, f, fl);
    w->archive[fl] = 0;
    w->entry = (uint32_t)v[0];
    w->offset = (uint32_t)v[1];
    w->texture = (uint32_t)v[2];
    return 1;
}

/* number of files of a source and the name of file i, relative to the
 * source's root (the prefix of a zip removed); NULL if not in the source */
static uint32_t src_count(const Source* s) { return s->dir ? s->nfiles : s->zip.count; }
static const char* src_name(const Source* s, uint32_t i) {
    if (s->dir) return s->files[i];
    const Ps2ZipEntry* e = &s->zip.entries[i];
    if (e->is_dir) return NULL;
    if (!s->prefix_len) return e->name;
    if (strncmp(e->name, s->prefix, s->prefix_len) != 0 || e->name[s->prefix_len] != '/') return NULL;
    return e->name + s->prefix_len + 1;
}

static uint8_t* read_file(const char* path, size_t max, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* d = NULL;
    long sz;
    if (fseek(f, 0, SEEK_END) == 0 && (sz = ftell(f)) >= 0 && (size_t)sz <= max && fseek(f, 0, SEEK_SET) == 0) {
        d = malloc((size_t)sz ? (size_t)sz : 1);
        if (d && fread(d, 1, (size_t)sz, f) != (size_t)sz) { free(d); d = NULL; }
        if (d) *size = (size_t)sz;
    }
    fclose(f);
    return d;
}

static uint8_t* src_read(const Source* s, uint32_t i, size_t max, size_t* size) {
    if (s->dir) {
        char p[2400];
        snprintf(p, sizeof p, "%s/%s", s->dir, s->files[i]);
        return read_file(p, max, size);
    }
    uint8_t* d = ps2_zip_extract(&s->zip, i, max);
    if (d) *size = s->zip.entries[i].size;
    return d;
}

static int add_entry(Ps2TexPack* p, uint64_t h, uint32_t src, uint32_t idx, uint32_t prio) {
    if (p->n == p->cap) {
        uint32_t nc = p->cap ? p->cap * 2 : 256;
        Entry* ne = realloc(p->e, (size_t)nc * sizeof *ne);
        if (!ne) return 0;
        p->e = ne;
        p->cap = nc;
    }
    p->e[p->n++] = (Entry){h, src, idx, prio};
    return 1;
}

/* DEC-085: textures.txt (at the root of the pack) names the file of a
 * texture freely: one "<16 hex> = <path in the pack>.png" per line, '#'
 * starts a comment. A file may serve several textures. Bad lines are
 * reported (8 at most) and skipped. Returns the entries added. */
static uint32_t read_list(Ps2TexPack* p, uint32_t si, const char* label) {
    const Source* sr = &p->src[si];
    uint32_t cnt = src_count(sr), li = cnt;
    for (uint32_t i = 0; i < cnt; ++i) {
        const char* nm = src_name(sr, i);
        if (nm && strcmp(nm, "textures.txt") == 0) li = i;
    }
    if (li == cnt) return 0;
    size_t size = 0;
    uint8_t* text = src_read(sr, li, MAX_LIST, &size);
    if (!text) { fprintf(stderr, "texture pack %s: textures.txt unreadable\n", label); return 0; }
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
        char* f = l > 16 ? a + 16 : a + l; /* never past the line */
        while (*f == ' ' || *f == '\t') ++f;
        int ok = l > 16 && hex16(a, &h) && (a[16] == ' ' || a[16] == '\t' || a[16] == '=') && *f == '=';
        uint32_t idx = cnt;
        if (ok) {
            ++f;
            while (*f == ' ' || *f == '\t') ++f;
            ok = is_png(f, strlen(f));
            for (uint32_t i = 0; ok && i < cnt; ++i) {
                const char* nm = src_name(sr, i);
                if (nm && strcmp(nm, f) == 0) { idx = i; break; }
            }
            ok = ok && idx < cnt;
        }
        if (!ok) {
            if (bad++ < 8) fprintf(stderr, "texture pack %s: textures.txt line %u ignored\n", label, line);
            continue;
        }
        if (!add_entry(p, h, si, idx, 0)) break;
        ++added;
    }
    free(text);
    return added;
}

static int cmp_entry(const void* a, const void* b) {
    const Entry *x = a, *y = b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    if (x->source != y->source) return x->source < y->source ? -1 : 1;
    if (x->prio != y->prio) return x->prio < y->prio ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

/* names of source si added, then the whole list sorted again: one entry per
 * name, earlier sources first, then textures.txt, then the first file */
static uint32_t index_source(Ps2TexPack* p, uint32_t si, const char* label) {
    uint32_t before = p->n;
    (void)read_list(p, si, label);
    const Source* sr = &p->src[si];
    uint32_t places = p->npl;
    for (uint32_t i = 0; i < src_count(sr); ++i) {
        uint64_t h;
        Ps2TexPlace w;
        const char* nm = src_name(sr, i);
        if (!nm) continue;
        if (name_hash(nm, &h)) {
            if (!add_entry(p, h, si, i, 1)) break;
        } else if (name_place(nm, sr->dir ? sr->dir : sr->prefix, &w)) {
            if (p->npl == p->plcap) {
                uint32_t nc = p->plcap ? p->plcap * 2 : 256;
                Place* np = realloc(p->pl, (size_t)nc * sizeof *np);
                if (!np) break;
                p->pl = np;
                p->plcap = nc;
            }
            p->pl[p->npl++] = (Place){si, i, w};
        }
    }
    uint32_t added = p->n - before + (p->npl - places);
    qsort(p->e, p->n, sizeof *p->e, cmp_entry);
    uint32_t k = 0;
    for (uint32_t i = 0; i < p->n; ++i)
        if (!k || p->e[k - 1].hash != p->e[i].hash) p->e[k++] = p->e[i];
    p->n = k;
    return added;
}

static char* dup(const char* s) {
    size_t n = strlen(s) + 1;
    char* d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

Ps2TexPack* ps2_texpack_new(void) { return calloc(1, sizeof(Ps2TexPack)); }

uint32_t ps2_texpack_add_zip(Ps2TexPack* p, const char* path, const char* prefix, char* err, size_t err_size) {
    if (p->nsrc == MAX_SOURCES) { snprintf(err, err_size, "%s: too many packs", path); return 0; }
    Source* s = &p->src[p->nsrc];
    memset(s, 0, sizeof *s);
    /* DEC-104: the archive stays on disk, its PNGs are read when needed */
    if (!ps2_zip_open_file(&s->zip, path)) {
        snprintf(err, err_size, "%s: not a readable .zip (or larger than 4 GiB)", path);
        memset(s, 0, sizeof *s);
        return 0;
    }
    if (prefix && prefix[0]) {
        s->prefix = dup(prefix);
        s->prefix_len = strlen(prefix);
        while (s->prefix && s->prefix_len && s->prefix[s->prefix_len - 1] == '/') s->prefix[--s->prefix_len] = 0;
    }
    ++p->nsrc;
    uint32_t added = index_source(p, p->nsrc - 1, path);
    if (!added) snprintf(err, err_size, "%s: no texture (<16 hex digits>.png, or textures.txt)", path);
    return added;
}

uint32_t ps2_texpack_add_dir(Ps2TexPack* p, const char* dir, const char* const* files, uint32_t n, char* err, size_t err_size) {
    if (p->nsrc == MAX_SOURCES) { snprintf(err, err_size, "%s: too many packs", dir); return 0; }
    Source* s = &p->src[p->nsrc];
    memset(s, 0, sizeof *s);
    s->dir = dup(dir);
    s->files = calloc(n ? n : 1, sizeof *s->files);
    if (!s->dir || !s->files) goto oom;
    for (uint32_t i = 0; i < n; ++i) {
        if (!(s->files[i] = dup(files[i]))) goto oom;
        ++s->nfiles;
    }
    ++p->nsrc;
    uint32_t added = index_source(p, p->nsrc - 1, dir);
    if (!added) snprintf(err, err_size, "%s: no texture (<16 hex digits>.png, or textures.txt)", dir);
    return added;
oom:
    for (uint32_t i = 0; i < s->nfiles; ++i) free(s->files[i]);
    free(s->files);
    free(s->dir);
    memset(s, 0, sizeof *s);
    snprintf(err, err_size, "out of memory");
    return 0;
}

Ps2TexPack* ps2_texpack_open(const char* path, char* err, size_t err_size) {
    Ps2TexPack* p = ps2_texpack_new();
    if (!p) { snprintf(err, err_size, "out of memory"); return NULL; }
    if (!ps2_texpack_add_zip(p, path, NULL, err, err_size)) { ps2_texpack_close(p); return NULL; }
    return p;
}

void ps2_texpack_close(Ps2TexPack* p) {
    if (!p) return;
    for (uint32_t k = 0; k < p->nsrc; ++k) {
        Source* s = &p->src[k];
        ps2_zip_close(&s->zip);
        free(s->prefix);
        for (uint32_t i = 0; i < s->nfiles; ++i) free(s->files[i]);
        free(s->files);
        free(s->dir);
    }
    free(p->e);
    free(p->pl);
    free(p->rect);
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

uint64_t ps2_texpack_name(const Ps2TexPack* p, uint32_t i) { return p && i < p->n ? p->e[i].hash : 0; }

uint32_t ps2_texpack_places(const Ps2TexPack* p) { return p ? p->npl : 0; }

int ps2_texpack_place(const Ps2TexPack* p, uint32_t i, Ps2TexPlace* out) {
    if (!p || i >= p->npl) return 0;
    *out = p->pl[i].where;
    return 1;
}

static int cmp_rect(const void* a, const void* b) {
    const Ps2TexRect *x = a, *y = b;
    if (x->tw != y->tw) return x->tw < y->tw ? -1 : 1;
    if (x->th != y->th) return x->th < y->th ? -1 : 1;
    if (x->w != y->w) return x->w < y->w ? -1 : 1;
    return x->h < y->h ? -1 : x->h > y->h;
}

uint32_t ps2_texpack_name_places(Ps2TexPack* p, const uint64_t* names, const Ps2TexRect* rects) {
    if (!p || !p->npl) return 0;
    uint32_t added = 0, nr = p->nrect;
    Ps2TexRect* r = realloc(p->rect, ((size_t)p->nrect + p->npl) * sizeof *r);
    if (!r) return 0;
    p->rect = r;
    for (uint32_t i = 0; i < p->npl; ++i) {
        if (!names[i]) continue;
        /* prio 2: after the names written in the pack */
        if (!add_entry(p, names[i], p->pl[i].source, p->pl[i].index, 2)) break;
        r[nr++] = rects[i];
        ++added;
    }
    qsort(p->e, p->n, sizeof *p->e, cmp_entry);
    uint32_t k = 0;
    for (uint32_t i = 0; i < p->n; ++i)
        if (!k || p->e[k - 1].hash != p->e[i].hash) p->e[k++] = p->e[i];
    p->n = k;
    qsort(r, nr, sizeof *r, cmp_rect);
    k = 0;
    for (uint32_t i = 0; i < nr; ++i)
        if (!k || cmp_rect(&r[k - 1], &r[i]) != 0) r[k++] = r[i];
    p->nrect = k;
    free(p->pl);
    p->pl = NULL;
    p->npl = p->plcap = 0;
    return added;
}

const Ps2TexRect* ps2_texpack_rects(const Ps2TexPack* p, uint32_t* n) {
    *n = p ? p->nrect : 0;
    return p ? p->rect : NULL;
}

uint8_t* ps2_texpack_load(Ps2TexPack* p, uint64_t hash, uint32_t* w, uint32_t* h) {
    const Entry* e = p ? find(p, hash) : NULL;
    if (!e) return NULL;
    const Source* s = &p->src[e->source];
    size_t size = 0;
    uint8_t* file = src_read(s, e->index, MAX_PNG, &size);
    uint8_t* rgba = NULL;
    /* the size written in the file, before anything is allocated for it: a
     * few KB of PNG may announce 8192 x 8192 (512 MiB while it is decoded,
     * by several threads), more than the renderer has room to draw. A GS
     * texture is at most 1024 x 1024: 4096 x 4096 is four times that. */
    if (file && size >= 24) {
        const uint64_t iw = (uint32_t)file[16] << 24 | (uint32_t)file[17] << 16 | (uint32_t)file[18] << 8 | file[19];
        const uint64_t ih = (uint32_t)file[20] << 24 | (uint32_t)file[21] << 16 | (uint32_t)file[22] << 8 | file[23];
        if (iw * ih > MAX_TEXELS) { free(file); file = NULL; }
    }
    if (!file || !ps2_png_read(file, size, &rgba, w, h)) {
        const char* nm = src_name(s, e->index);
        if (__atomic_fetch_add(&p->bad, 1u, __ATOMIC_RELAXED) < 8) fprintf(stderr, "texture pack: %s unreadable or too large (kept the original)\n", nm ? nm : "?");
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
    uint32_t row[1024];
    for (uint32_t y = 0; y < (1u << th); ++y) {
        ps2_gs_read_row(gs->vram, psm, tbp, tbw, 0, y, 1u << tw, row); /* ISSUE-120: a row at once */
        for (uint32_t x = 0; x < (1u << tw); ++x, o += 4) {
            uint32_t raw = row[x];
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
    }
    return 1;
}

uint64_t ps2_texpack_hash(const uint8_t* rgba, uint32_t w, uint32_t h) { return ps2_texpack_hash_rect(rgba, w, w, h); }

uint64_t ps2_texpack_hash_rect(const uint8_t* rgba, uint32_t stride, uint32_t w, uint32_t h) {
    uint64_t x = 14695981039346656037ull;
    const uint8_t head[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8)};
    for (int i = 0; i < 4; ++i) x = (x ^ head[i]) * 1099511628211ull;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = rgba + (size_t)y * stride * 4;
        for (size_t i = 0; i < (size_t)w * 4; ++i) x = (x ^ row[i]) * 1099511628211ull;
    }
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
