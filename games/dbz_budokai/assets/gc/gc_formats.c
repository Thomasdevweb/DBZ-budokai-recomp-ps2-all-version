/* FR : Lecteurs bornés des fichiers GameCube du jeu (#ACT, .tpl, .bnr, #ACO, #ACG, #ACB) et identification des types. */
/* See gc_formats.h. Inputs are files of the disc: every offset, count and
 * size is checked before use. */
#include "dbz_budokai/assets/gc/gc_formats.h"

#include "dbz_budokai/assets/gc/gc_gx.h"

#include <string.h>

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
static int in(size_t size, uint64_t off, uint64_t n) { return off <= size && n <= size - off; }

/* ---- textures ---------------------------------------------------------- */

static int act_header(const uint8_t* data, size_t size, uint32_t* count) {
    if (!data || size < 0x24 || memcmp(data, "#ACT", 4) != 0) return 0;
    const uint32_t n = be32(data + 0x10);
    if (n == 0 || n > GC_ACT_MAX_TEXTURES || !in(size, 0x20, 4ull * n)) return 0;
    *count = n;
    return 1;
}

/* Common checks once the fields are read: format, sides, data in the file. */
static int tex_valid(size_t size, GcTexInfo* t, uint32_t pal_bytes) {
    if (!gc_tex_format_valid(t->fmt)) return 0;
    const uint32_t need = gc_tex_size(t->fmt, t->w, t->h);
    if (!need) return 0;
    if (t->pix_size == 0) t->pix_size = need;
    if (t->pix_size < need || !in(size, t->pix, t->pix_size)) return 0;
    if (gc_tex_is_indexed(t->fmt)) {
        if (!t->has_pal || t->tlut_fmt > GC_TL_RGB5A3) return 0;
        const uint32_t max = gc_tex_palette_entries(t->fmt);
        if (pal_bytes == 0) pal_bytes = max * 2;
        if (pal_bytes < 2) return 0;
        t->pal_entries = pal_bytes / 2 < max ? pal_bytes / 2 : max;
        if (!in(size, t->pal, 2ull * t->pal_entries)) return 0;
    } else {
        t->has_pal = 0;
        t->pal = t->pal_entries = 0;
    }
    return 1;
}

int gc_act_texture(const uint8_t* data, size_t size, uint32_t i, GcTexInfo* t) {
    uint32_t n;
    if (!t || !act_header(data, size, &n) || i >= n) return 0;
    const uint32_t e = be32(data + 0x20 + 4 * (size_t)i);
    if (e == 0 || !in(size, e, 0x30)) return 0;
    const uint8_t* h = data + e;
    memset(t, 0, sizeof *t);
    t->flags = be32(h + 0x04);
    t->fmt = be32(h + 0x08);
    t->w = be16(h + 0x10);
    t->h = be16(h + 0x12);
    t->pix = be32(h + 0x14);
    t->pix_size = be32(h + 0x18);
    t->has_pal = be32(h + 0x1c) == 1;
    t->tlut_fmt = be32(h + 0x20);
    t->pal = be32(h + 0x24);
    const uint32_t mips = be32(h + 0x2c);
    t->mips = mips <= 10 ? mips : 0;
    return tex_valid(size, t, be32(h + 0x28));
}

int gc_act_check(const uint8_t* data, size_t size, uint32_t* count) {
    uint32_t n, valid = 0;
    if (!count || !act_header(data, size, &n)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        GcTexInfo t;
        if (be32(data + 0x20 + 4 * (size_t)i) == 0) continue;
        if (!gc_act_texture(data, size, i, &t)) return 0;
        ++valid;
    }
    if (!valid) return 0;
    *count = n;
    return 1;
}

static int tpl_header(const uint8_t* data, size_t size, uint32_t* count, uint32_t* table) {
    if (!data || size < 12 || be32(data) != 0x0020AF30u) return 0;
    const uint32_t n = be32(data + 4), tab = be32(data + 8);
    if (n == 0 || n > GC_TPL_MAX_TEXTURES || !in(size, tab, 8ull * n)) return 0;
    *count = n;
    *table = tab;
    return 1;
}

int gc_tpl_texture(const uint8_t* data, size_t size, uint32_t i, GcTexInfo* t) {
    uint32_t n, tab;
    if (!t || !tpl_header(data, size, &n, &tab) || i >= n) return 0;
    const uint32_t ih = be32(data + tab + 8 * (size_t)i), ph = be32(data + tab + 8 * (size_t)i + 4);
    if (!in(size, ih, 0x24)) return 0;
    memset(t, 0, sizeof *t);
    t->h = be16(data + ih);
    t->w = be16(data + ih + 2);
    t->fmt = be32(data + ih + 4);
    t->pix = be32(data + ih + 8);
    const uint32_t max_lod = data[ih + 0x22];
    t->mips = max_lod <= 10 ? max_lod : 0;
    uint32_t pal_bytes = 0;
    if (ph) {
        if (!in(size, ph, 12)) return 0;
        t->has_pal = 1;
        pal_bytes = 2 * be16(data + ph);
        t->tlut_fmt = be32(data + ph + 4);
        t->pal = be32(data + ph + 8);
        if (!pal_bytes) return 0;
    }
    return tex_valid(size, t, pal_bytes);
}

int gc_tpl_check(const uint8_t* data, size_t size, uint32_t* count) {
    uint32_t n, tab;
    if (!count || !tpl_header(data, size, &n, &tab)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        GcTexInfo t;
        if (!gc_tpl_texture(data, size, i, &t)) return 0;
    }
    *count = n;
    return 1;
}

int gc_tex_info_decode(const uint8_t* data, size_t size, const GcTexInfo* t, uint8_t* rgba) {
    if (!data || !t || !rgba) return 0;
    const uint32_t need = gc_tex_size(t->fmt, t->w, t->h);
    if (!need || !in(size, t->pix, need)) return 0;
    const uint8_t* pal = NULL;
    if (gc_tex_is_indexed(t->fmt)) {
        if (!t->pal_entries || !in(size, t->pal, 2ull * t->pal_entries)) return 0;
        pal = data + t->pal;
    }
    return gc_tex_decode(data + t->pix, need, t->fmt, t->w, t->h, pal, t->pal_entries, t->tlut_fmt, rgba);
}

/* ---- banner ------------------------------------------------------------ */

static void copy_text(char* out, size_t cap, const uint8_t* src, size_t n) {
    size_t l = 0;
    while (l < n && l + 1 < cap && src[l]) ++l;
    memcpy(out, src, l);
    out[l] = 0;
}

int gc_bnr_read(const uint8_t* data, size_t size, GcBanner* b) {
    if (!data || !b || size < 4) return 0;
    uint32_t langs;
    if (memcmp(data, "BNR1", 4) == 0) langs = 1;
    else if (memcmp(data, "BNR2", 4) == 0) langs = 6;
    else return 0;
    const size_t text0 = 0x20 + GC_BNR_W * GC_BNR_H * 2;
    if (!in(size, text0, 0x140ull * langs)) return 0;
    memset(b, 0, sizeof *b);
    b->version = langs == 1 ? 1 : 2;
    b->languages = langs;
    for (uint32_t l = 0; l < langs; ++l) {
        const uint8_t* s = data + text0 + 0x140 * (size_t)l;
        GcBannerText* t = &b->text[l];
        copy_text(t->short_name, sizeof t->short_name, s, 0x20);
        copy_text(t->short_maker, sizeof t->short_maker, s + 0x20, 0x20);
        copy_text(t->name, sizeof t->name, s + 0x40, 0x40);
        copy_text(t->maker, sizeof t->maker, s + 0x80, 0x40);
        copy_text(t->description, sizeof t->description, s + 0xC0, 0x80);
    }
    return 1;
}

int gc_bnr_picture(const uint8_t* data, size_t size, uint8_t* rgba) {
    GcBanner b;
    if (!gc_bnr_read(data, size, &b)) return 0;
    return gc_tex_decode(data + 0x20, size - 0x20, GC_TF_RGB5A3, GC_BNR_W, GC_BNR_H, NULL, 0, 0, rgba);
}

/* ---- models ------------------------------------------------------------ */

int gc_aco_read(const uint8_t* data, size_t size, GcAco* m) {
    if (!data || !m || size < 0x28 || memcmp(data, "#ACO", 4) != 0) return 0;
    memset(m, 0, sizeof *m);
    m->bones = be32(data + 0x10);
    m->bone_table = be32(data + 0x14);
    m->parts = be32(data + 0x18);
    const uint32_t pt = be32(data + 0x1c);
    m->names = be32(data + 0x20);
    m->name_table = be32(data + 0x24);
    if (m->bones > GC_ACO_MAX_BONES || m->parts > GC_ACO_MAX_PARTS || m->names > GC_ACO_MAX_NAMES) return 0;
    if (!in(size, m->bone_table, 0x20ull * m->bones) || !in(size, pt, 4ull * m->parts) ||
        !in(size, m->name_table, 32ull * m->names))
        return 0;
    for (uint32_t i = 0; i < m->parts; ++i) {
        const uint32_t o = be32(data + pt + 4 * (size_t)i);
        if (o && (!in(size, o, 0x20) || memcmp(data + o, "#ACG", 4) != 0)) return 0;
        m->part[i] = o;
    }
    return 1;
}

int gc_aco_name(const uint8_t* data, size_t size, const GcAco* m, uint32_t i, char out[33]) {
    if (!data || !m || !out || i >= m->names || !in(size, m->name_table + 32ull * i, 32)) return 0;
    copy_text(out, 33, data + m->name_table + 32 * (size_t)i, 32);
    return 1;
}

int gc_aco_bone(const uint8_t* data, size_t size, const GcAco* m, uint32_t i, uint32_t out[8]) {
    if (!data || !m || !out || i >= m->bones || !in(size, m->bone_table + 0x20ull * i, 0x20)) return 0;
    for (int k = 0; k < 8; ++k) out[k] = be32(data + m->bone_table + 0x20 * (size_t)i + 4 * (size_t)k);
    return 1;
}

uint32_t gc_aco_part_size(size_t size, const GcAco* m, uint32_t i) {
    if (!m || i >= m->parts || !m->part[i] || m->part[i] >= size) return 0;
    uint64_t end = size;
    for (uint32_t k = 0; k < m->parts; ++k)
        if (m->part[k] > m->part[i] && m->part[k] < end) end = m->part[k];
    if (m->name_table > m->part[i] && m->name_table < end) end = m->name_table;
    if (m->bone_table > m->part[i] && m->bone_table < end) end = m->bone_table;
    return (uint32_t)(end - m->part[i]);
}

int gc_acg_read(const uint8_t* data, size_t size, GcAcg* g) {
    if (!data || !g || size < 0x20 || memcmp(data, "#ACG", 4) != 0) return 0;
    g->count = be32(data + 0x10);
    g->records = be32(data + 0x14);
    g->kind = be32(data + 0x18);
    g->name_table = be32(data + 0x1c);
    if (g->count > GC_ACO_MAX_BONES || !in(size, g->records, 0x50ull * g->count) || !in(size, g->name_table, 32ull * g->count))
        return 0;
    return 1;
}

int gc_acg_name(const uint8_t* data, size_t size, const GcAcg* g, uint32_t i, char out[33]) {
    if (!data || !g || !out || i >= g->count || !in(size, g->name_table + 32ull * i, 32)) return 0;
    copy_text(out, 33, data + g->name_table + 32 * (size_t)i, 32);
    return 1;
}

uint32_t gc_acb_read(const uint8_t* data, size_t size, GcAcbFile* files, uint32_t max) {
    if (!data || size < 0x18 || memcmp(data, "#AMB", 4) != 0) return 0;
    const uint32_t n = be32(data + 0x10), tab = be32(data + 0x14);
    if (n == 0 || n > GC_ACB_MAX_FILES || !in(size, tab, 16ull * n)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* e = data + tab + 16 * (size_t)i;
        GcAcbFile f = {be32(e), be32(e + 4), be32(e + 8), be32(e + 12)};
        if (!in(size, f.offset, f.size)) return 0;
        if (files && i < max) files[i] = f;
    }
    return n;
}

/* ---- identification ---------------------------------------------------- */

static const char* ext_of(const char* name) {
    const char* dot = NULL;
    for (const char* p = name; p && *p; ++p) {
        if (*p == '/') dot = NULL;
        else if (*p == '.') dot = p + 1;
    }
    return dot ? dot : "";
}

static int ieq(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return *a == *b;
}

static int upper3(const uint8_t* p) {
    for (int i = 0; i < 3; ++i)
        if (p[i] < 'A' || p[i] > 'Z') return 0;
    return 1;
}

GcKind gc_identify(const char* name, const uint8_t* head, size_t n, uint64_t size, int* by_magic) {
    int dummy;
    if (!by_magic) by_magic = &dummy;
    *by_magic = 1;
    if (head && n >= 4) {
        if (!memcmp(head, "#ACT", 4)) return GC_KIND_ACT;
        if (!memcmp(head, "#ACO", 4)) return GC_KIND_ACO;
        if (!memcmp(head, "#AMB", 4)) return GC_KIND_ACB;
        if (!memcmp(head, "BNR1", 4) || !memcmp(head, "BNR2", 4)) return GC_KIND_BNR;
        if (be32(head) == 0x0020AF30u) return GC_KIND_TPL;
        if (!memcmp(head, "IECS", 4)) return GC_KIND_SCEI_SOUND;
        if (head[0] == '#' && upper3(head + 1)) return GC_KIND_GAME_OTHER;
        if (head[0] == 0x80 && head[1] == 0) {
            /* CRI ADX: u16 offset of the "(c)CRI" mark (it sits 2 bytes before) */
            const uint32_t co = be16(head + 2);
            if (co >= 4 && co + 4 <= n && co + 4 <= size && !memcmp(head + co - 2, "(c)CRI", 6)) return GC_KIND_ADX;
            if (ieq(ext_of(name), "adx")) { *by_magic = 0; return GC_KIND_ADX; }
        }
    }
    *by_magic = 0;
    const char* e = ext_of(name);
    if (ieq(e, "pool") || ieq(e, "proj") || ieq(e, "samp") || ieq(e, "sdir") || ieq(e, "song")) return GC_KIND_MUSYX;
    if (ieq(e, "bd")) return GC_KIND_SCEI_SOUND;
    return GC_KIND_UNKNOWN;
}

const char* gc_kind_name(GcKind k) {
    switch (k) {
    case GC_KIND_ACT: return "Textures #ACT";
    case GC_KIND_ACO: return "Modèle #ACO";
    case GC_KIND_ACB: return "Paquet #ACB";
    case GC_KIND_GAME_OTHER: return "Autre conteneur du jeu";
    case GC_KIND_TPL: return "Textures Nintendo .tpl";
    case GC_KIND_BNR: return "Bannière .bnr";
    case GC_KIND_ADX: return "Son ADX";
    case GC_KIND_MUSYX: return "Son MusyX";
    case GC_KIND_SCEI_SOUND: return "Son PS2 (HD/SQ/BD)";
    default: return "Inconnu";
    }
}
