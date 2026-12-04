/* FR : Lecture de la structure des modèles #AMO et des paquets #AMB, bornes vérifiées (DEC-102). */
/* See dbz_amo.h. */
#include "dbz_budokai/assets/dbz_amo.h"

#include <string.h>

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int in(size_t size, uint64_t off, uint64_t n) { return off <= size && n <= size - off; }

int dbz_amo_read(const uint8_t* data, size_t size, DbzAmo* m) {
    if (size < 0x28 || memcmp(data, "#AMO", 4) != 0) return 0;
    memset(m, 0, sizeof *m);
    m->bones = rd32(data + 0x10);
    m->bone_table = rd32(data + 0x14);
    m->parts = rd32(data + 0x18);
    uint32_t pt = rd32(data + 0x1c);
    m->names = rd32(data + 0x20);
    m->name_table = rd32(data + 0x24);
    if (m->bones > DBZ_AMO_MAX_BONES || m->parts > DBZ_AMO_MAX_PARTS || m->names > DBZ_AMO_MAX_NAMES) return 0;
    if (!in(size, pt, 4ull * m->parts) || (m->names && !in(size, m->name_table, 32ull * m->names))) return 0;
    for (uint32_t i = 0; i < m->parts; ++i) {
        uint32_t o = rd32(data + pt + 4 * (size_t)i);
        if (o && (!in(size, o, 0x20) || memcmp(data + o, "#AMG", 4) != 0)) return 0;
        m->part[i] = o;
    }
    return 1;
}

int dbz_amo_name(const uint8_t* data, size_t size, const DbzAmo* m, uint32_t i, char out[33]) {
    if (i >= m->names || !in(size, m->name_table + 32ull * i, 32)) return 0;
    const uint8_t* s = data + m->name_table + 32 * (size_t)i;
    size_t k = 0;
    for (; k < 32 && s[k]; ++k) out[k] = s[k] >= 32 && s[k] < 127 ? (char)s[k] : '?';
    out[k] = 0;
    return 1;
}

uint32_t dbz_amo_part_size(size_t size, const DbzAmo* m, uint32_t i) {
    if (i >= m->parts || !m->part[i]) return 0;
    uint64_t end = size;
    for (uint32_t k = 0; k < m->parts; ++k)
        if (m->part[k] > m->part[i] && m->part[k] < end) end = m->part[k];
    if (m->names && m->name_table > m->part[i] && m->name_table < end) end = m->name_table;
    return (uint32_t)(end - m->part[i]);
}

uint32_t dbz_amb_read(const uint8_t* data, size_t size, DbzAmbFile* files, uint32_t max) {
    if (size < 0x20 || memcmp(data, "#AMB", 4) != 0) return 0;
    uint32_t n = rd32(data + 0x10), t = rd32(data + 0x14);
    if (n == 0 || n > DBZ_AMB_MAX_FILES || !in(size, t, 16ull * n)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* e = data + t + 16 * (size_t)i;
        DbzAmbFile f = {rd32(e), rd32(e + 4), rd32(e + 8), rd32(e + 12)};
        if (!in(size, f.offset, f.size)) return 0;
        if (i < max) files[i] = f;
    }
    return n;
}
