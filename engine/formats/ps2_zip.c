/* FR : Lecture des archives .zip des packs de textures. */
/* See ps2_zip.h. */
#include "formats/ps2_zip.h"

#include <stdlib.h>
#include <string.h>

#include "formats/ps2_inflate.h"

static uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

int ps2_zip_open(Ps2Zip* z, const uint8_t* d, size_t size) {
    memset(z, 0, sizeof *z);
    if (size < 22) return 0;
    /* end of central directory: last 22 bytes + a comment of up to 65535 */
    size_t eocd = SIZE_MAX;
    size_t lo = size > 22 + 65535 ? size - 22 - 65535 : 0;
    for (size_t p = size - 22 + 1; p-- > lo;)
        if (le32(d + p) == 0x06054b50u && p + 22 + le16(d + p + 20) == size) { eocd = p; break; }
    if (eocd == SIZE_MAX) return 0;
    const uint8_t* e = d + eocd;
    if (le16(e + 4) != 0 || le16(e + 6) != 0) return 0; /* multi-disk */
    uint32_t n = le16(e + 10), cd_size = le32(e + 12), cd_off = le32(e + 16);
    if (n == 0xffffu || cd_off == 0xffffffffu) return 0; /* ZIP64 */
    if (cd_off > eocd || cd_size > eocd - cd_off) return 0;
    z->entries = calloc(n ? n : 1, sizeof *z->entries);
    if (!z->entries) return 0;
    z->data = d;
    z->size = size;
    size_t p = cd_off;
    for (uint32_t i = 0; i < n; ++i) {
        if (cd_off + cd_size - p < 46) { ps2_zip_close(z); return 0; }
        const uint8_t* c = d + p;
        if (le32(c) != 0x02014b50u) { ps2_zip_close(z); return 0; }
        uint32_t nl = le16(c + 28), xl = le16(c + 30), cl = le16(c + 32);
        if (cd_off + cd_size - p - 46 < (size_t)nl + xl + cl) { ps2_zip_close(z); return 0; }
        if (nl > 0 && nl < sizeof z->entries[0].name) {
            Ps2ZipEntry* en = &z->entries[z->count];
            memcpy(en->name, c + 46, nl);
            en->name[nl] = 0;
            if (strlen(en->name) == nl) { /* no NUL inside the name */
                en->method = le16(c + 10) | (le16(c + 8) & 1u) << 16; /* bit 0 of the flags: encrypted -> refused */
                en->crc = le32(c + 16);
                en->comp_size = le32(c + 20);
                en->size = le32(c + 24);
                en->local_offset = le32(c + 42);
                en->is_dir = en->name[nl - 1] == '/';
                ++z->count;
            }
        }
        p += 46 + (size_t)nl + xl + cl;
    }
    return 1;
}

void ps2_zip_close(Ps2Zip* z) {
    free(z->entries);
    memset(z, 0, sizeof *z);
}

uint8_t* ps2_zip_extract(const Ps2Zip* z, uint32_t i, size_t max_size) {
    if (i >= z->count) return NULL;
    const Ps2ZipEntry* e = &z->entries[i];
    if (e->is_dir || e->size > max_size || (e->method != 0 && e->method != 8)) return NULL;
    if (e->comp_size == 0xffffffffu || e->size == 0xffffffffu) return NULL;
    size_t lp = e->local_offset;
    if (lp > z->size || z->size - lp < 30 || le32(z->data + lp) != 0x04034b50u) return NULL;
    size_t start = lp + 30 + le16(z->data + lp + 26) + le16(z->data + lp + 28);
    if (start > z->size || z->size - start < e->comp_size) return NULL;
    uint8_t* out = malloc(e->size ? e->size : 1);
    if (!out) return NULL;
    const uint8_t* src = z->data + start;
    if (e->method == 0) {
        if (e->comp_size != e->size) { free(out); return NULL; }
        memcpy(out, src, e->size);
    } else {
        size_t got = 0;
        if (ps2_inflate(src, e->comp_size, out, e->size, &got, NULL) != PS2_INFLATE_OK || got != e->size) { free(out); return NULL; }
    }
    if (ps2_crc32(0, out, e->size) != e->crc) { free(out); return NULL; }
    return out;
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
