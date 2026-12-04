/* FR : Lecture des archives .zip des packs de textures et des mods, en mémoire ou directement sur le disque (DEC-104). */
/* See ps2_zip.h. */
#include "formats/ps2_zip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "formats/ps2_inflate.h"

static uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }
static uint64_t le64(const uint8_t* p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

#define MAX_ENTRIES (1u << 24)
#define MAX_DIRECTORY ((uint64_t)1 << 30)

/* FR : ouverture d'un fichier en UTF-8, aussi sous Windows (noms accentués). */
static FILE* open_utf8(const char* path) {
#ifdef _WIN32
    wchar_t w[4096];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, (int)(sizeof w / sizeof w[0]))) return NULL;
    return _wfopen(w, L"rb");
#else
    return fopen(path, "rb");
#endif
}

/* 64-bit offsets: long is 32 bits on Windows */
static int seek64(FILE* f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (__int64)off, SEEK_SET);
#else
    return fseek(f, (long)off, SEEK_SET);
#endif
}
static int64_t file_size(FILE* f) {
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) return -1;
    return _ftelli64(f);
#else
    if (fseek(f, 0, SEEK_END) != 0) return -1;
    return ftell(f);
#endif
}

/* the archive's bytes, in memory or in a file */
typedef struct Rd {
    const uint8_t* data;
    FILE* f;
    uint64_t size;
} Rd;
static int rd_at(const Rd* r, uint64_t off, void* dst, size_t n) {
    if (off > r->size || r->size - off < n) return 0;
    if (r->data) {
        memcpy(dst, r->data + off, n);
        return 1;
    }
    return seek64(r->f, off) == 0 && fread(dst, 1, n, r->f) == n;
}

/* the directory's place and count, from the end-of-central-directory record
 * (and its ZIP64 record when a value does not fit); 0 if none or refused */
static int find_directory(const Rd* r, uint64_t* n, uint64_t* cd_size, uint64_t* cd_off) {
    if (r->size < 22) return 0;
    size_t tn = r->size > 22 + 65535 ? 22 + 65535 : (size_t)r->size; /* last 22 bytes + a comment of up to 65535 */
    uint8_t* tail = malloc(tn);
    int ok = 0;
    uint64_t base = r->size - tn, eocd = 0;
    if (!tail || !rd_at(r, base, tail, tn)) goto out;
    size_t p = tn - 22 + 1;
    while (p-- > 0)
        if (le32(tail + p) == 0x06054b50u && base + p + 22 + le16(tail + p + 20) == r->size) break;
    if (p == (size_t)-1) goto out;
    const uint8_t* e = tail + p;
    eocd = base + p;
    if (le16(e + 4) != 0 || le16(e + 6) != 0) goto out; /* multi-disk */
    *n = le16(e + 10);
    *cd_size = le32(e + 12);
    *cd_off = le32(e + 16);
    if (*n == 0xffffu || *cd_size == 0xffffffffu || *cd_off == 0xffffffffu) {
        /* ZIP64: locator just before, then the record it points to */
        uint8_t loc[20], z[56];
        if (eocd < 20 || !rd_at(r, eocd - 20, loc, 20) || le32(loc) != 0x07064b50u || le32(loc + 4) != 0) goto out;
        uint64_t zo = le64(loc + 8);
        if (zo > eocd - 20 || !rd_at(r, zo, z, 56) || le32(z) != 0x06064b50u || le32(z + 16) != 0 || le32(z + 20) != 0) goto out;
        *n = le64(z + 32);
        *cd_size = le64(z + 40);
        *cd_off = le64(z + 48);
        eocd = zo; /* the directory ends before the ZIP64 record */
    }
    ok = *n <= MAX_ENTRIES && *cd_size <= MAX_DIRECTORY && *cd_off <= eocd && *cd_size <= eocd - *cd_off;
out:
    free(tail);
    return ok;
}

/* the n records of the central directory cd (cd_size bytes) */
static int read_directory(Ps2Zip* z, const uint8_t* cd, size_t cd_size, uint32_t n) {
    z->entries = calloc(n ? n : 1, sizeof *z->entries);
    if (!z->entries) return 0;
    size_t p = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (cd_size - p < 46) return 0;
        const uint8_t* c = cd + p;
        if (le32(c) != 0x02014b50u) return 0;
        uint32_t nl = le16(c + 28), xl = le16(c + 30), cl = le16(c + 32);
        if (cd_size - p - 46 < (size_t)nl + xl + cl) return 0;
        if (nl > 0 && nl < sizeof z->entries[0].name) {
            Ps2ZipEntry* en = &z->entries[z->count];
            memcpy(en->name, c + 46, nl);
            en->name[nl] = 0;
            if (strlen(en->name) == nl) { /* no NUL inside the name */
                en->method = le16(c + 10) | (le16(c + 8) & 1u) << 16; /* bit 0 of the flags: encrypted -> refused */
                en->crc = le32(c + 16);
                uint64_t comp = le32(c + 20), size = le32(c + 24), off = le32(c + 42);
                /* ZIP64 extra field (id 1): the values that did not fit, in
                 * this order: size, compressed size, offset */
                const uint8_t* x = c + 46 + nl;
                for (uint32_t k = 0; k + 4 <= xl && (size == 0xffffffffu || comp == 0xffffffffu || off == 0xffffffffu);) {
                    uint32_t id = le16(x + k), len = le16(x + k + 2);
                    if (k + 4 + len > xl) break;
                    if (id == 1) {
                        const uint8_t* v = x + k + 4;
                        uint32_t q = 0;
                        if (size == 0xffffffffu && q + 8 <= len) { size = le64(v + q); q += 8; }
                        if (comp == 0xffffffffu && q + 8 <= len) { comp = le64(v + q); q += 8; }
                        if (off == 0xffffffffu && q + 8 <= len) { off = le64(v + q); q += 8; }
                        break;
                    }
                    k += 4 + len;
                }
                /* an entry of 4 GiB or more stays listed but cannot be extracted */
                en->comp_size = comp >= 0xffffffffu ? 0xffffffffu : (uint32_t)comp;
                en->size = size >= 0xffffffffu ? 0xffffffffu : (uint32_t)size;
                en->local_offset = off;
                en->is_dir = en->name[nl - 1] == '/';
                ++z->count;
            }
        }
        p += 46 + (size_t)nl + xl + cl;
    }
    return 1;
}

static int open_rd(Ps2Zip* z, const Rd* r) {
    uint64_t n, cd_size, cd_off;
    if (!find_directory(r, &n, &cd_size, &cd_off)) return 0;
    uint8_t* cd = malloc(cd_size ? (size_t)cd_size : 1);
    int ok = cd && rd_at(r, cd_off, cd, (size_t)cd_size) && read_directory(z, cd, (size_t)cd_size, (uint32_t)n);
    free(cd);
    return ok;
}

int ps2_zip_open(Ps2Zip* z, const uint8_t* d, size_t size) {
    memset(z, 0, sizeof *z);
    Rd r = {d, NULL, size};
    z->data = d;
    z->size = size;
    if (!open_rd(z, &r)) { ps2_zip_close(z); return 0; }
    return 1;
}

int ps2_zip_open_file(Ps2Zip* z, const char* path) {
    memset(z, 0, sizeof *z);
    FILE* f = open_utf8(path);
    if (!f) return 0;
    int64_t size = file_size(f);
    Rd r = {NULL, f, size < 0 ? 0 : (uint64_t)size};
    size_t pl = strlen(path) + 1;
    int ok = size >= 22 && (z->path = malloc(pl)) != NULL;
    if (ok) {
        memcpy(z->path, path, pl);
        z->size = (uint64_t)size;
        ok = open_rd(z, &r);
    }
    if (!ok) ps2_zip_close(z);
    fclose(f);
    return ok;
}

void ps2_zip_close(Ps2Zip* z) {
    free(z->entries);
    free(z->path);
    memset(z, 0, sizeof *z);
}

uint8_t* ps2_zip_extract(const Ps2Zip* z, uint32_t i, size_t max_size) {
    if (i >= z->count) return NULL;
    const Ps2ZipEntry* e = &z->entries[i];
    if (e->is_dir || e->size > max_size || (e->method != 0 && e->method != 8)) return NULL;
    if (e->comp_size == 0xffffffffu || e->size == 0xffffffffu) return NULL;
    Rd r = {z->data, NULL, z->size};
    if (!z->data && (!z->path || !(r.f = open_utf8(z->path)))) return NULL;
    uint8_t lh[30];
    uint8_t* out = NULL;
    uint8_t* buf = NULL;
    const uint8_t* src = NULL;
    uint64_t lp = e->local_offset, start;
    if (!rd_at(&r, lp, lh, 30) || le32(lh) != 0x04034b50u) goto fail;
    start = lp + 30 + le16(lh + 26) + le16(lh + 28);
    if (start > z->size || z->size - start < e->comp_size) goto fail;
    if (z->data) {
        src = z->data + start;
    } else {
        if (!(buf = malloc(e->comp_size ? e->comp_size : 1)) || !rd_at(&r, start, buf, e->comp_size)) goto fail;
        src = buf;
    }
    if (!(out = malloc(e->size ? e->size : 1))) goto fail;
    if (e->method == 0) {
        if (e->comp_size != e->size) goto fail;
        memcpy(out, src, e->size);
    } else {
        size_t got = 0;
        if (ps2_inflate(src, e->comp_size, out, e->size, &got, NULL) != PS2_INFLATE_OK || got != e->size) goto fail;
    }
    if (ps2_crc32(0, out, e->size) != e->crc) goto fail;
    free(buf);
    if (r.f) fclose(r.f);
    return out;
fail:
    free(out);
    free(buf);
    if (r.f) fclose(r.f);
    return NULL;
}

int ps2_zip_safe_name(const char* n) {
    if (!n[0] || n[0] == '/' || strchr(n, '\\') || strchr(n, ':')) return 0;
    for (const unsigned char* c = (const unsigned char*)n; *c; ++c)
        if (*c < 0x20 || *c == 0x7f) return 0;
    /* no ".." component, no empty component except a trailing '/' */
    const char* s = n;
    for (;;) {
        const char* sl = strchr(s, '/');
        size_t len = sl ? (size_t)(sl - s) : strlen(s);
        if (len == 2 && s[0] == '.' && s[1] == '.') return 0;
        if (len == 1 && s[0] == '.') return 0;
        if (len == 0 && sl) return 0;
        if (!sl) break;
        s = sl + 1;
        if (!*s) break; /* folder entry "a/" */
    }
    return 1;
}
