/* See ps2_mcard.h. Offsets in comments are those of the game's MCMAN.IRX. */
#include "runtime/ps2_mcard.h"

#include <stdlib.h>
#include <string.h>

static const char kMagic[] = "Sony PS2 Memory Card Format "; /* 28 characters, no NUL */
static const char kVersion[] = "1.2.0.0";

/* Superblock values written by the format on an 8 MB card without bad blocks
 * (derived from the format routine for 512-byte pages, 16-page blocks). */
enum {
    kIfcCluster = 16,           /* first cluster of block 2 */
    kFatClusters = 32,          /* ceil(8192 * 4 / 1024) */
    kAllocOffset = kIfcCluster + 1 + kFatClusters, /* 49 */
    kBackup1 = 1023, kBackup2 = 1022,
    kAllocEnd = kBackup2 * 8 - kAllocOffset,       /* 8127 */
    kFatPerCluster = 256,
};
#define CARD_FLAGS 0x52u /* superblock +0x151 ⚠ not read back by MCMAN; value not verified on a real card */

static void w16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t* p, uint32_t v) { w16(p, v); w16(p + 2, v >> 16); }
static uint32_t r32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int ps2_mcard_init_blank(Ps2McCard* c) {
    c->raw = malloc(PS2_MCARD_IMAGE_SIZE);
    c->dirty = 0;
    if (!c->raw) return 0;
    memset(c->raw, PS2_MCARD_ERASED, PS2_MCARD_IMAGE_SIZE);
    return 1;
}

int ps2_mcard_init_image(Ps2McCard* c, const uint8_t* data, size_t n) {
    c->raw = NULL;
    c->dirty = 0;
    if (n != PS2_MCARD_IMAGE_SIZE || !data) return 0;
    c->raw = malloc(PS2_MCARD_IMAGE_SIZE);
    if (!c->raw) return 0;
    memcpy(c->raw, data, n);
    return 1;
}

void ps2_mcard_free(Ps2McCard* c) {
    free(c->raw);
    c->raw = NULL;
}

/* Each bit of the lookup value is the parity of the byte under a mask: bits
 * 0-2 and 4-6 are column parities, bit 7 the parity of the whole byte, bit 3
 * unused. This rule gives the 256 entries of MCMAN's table (.text 0x10e38)
 * exactly (checked against the game's module, test mcard). */
static uint8_t parity8(uint32_t x) { x ^= x >> 4; x ^= x >> 2; x ^= x >> 1; return (uint8_t)(x & 1u); }
uint8_t ps2_mcard_ecc_entry(uint8_t b) {
    static const uint8_t mask[8] = {0x55, 0x33, 0x0f, 0x00, 0xaa, 0xcc, 0xf0, 0xff};
    uint8_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint8_t)(parity8(b & mask[i]) << i);
    return v;
}

void ps2_mcard_ecc(const uint8_t* sector, uint8_t ecc[3]) {
    uint8_t col = 0, lp0 = 0, lp1 = 0; /* 0x3b74: column parity, line parities of the odd bytes */
    for (uint32_t i = 0; i < 128; ++i) {
        uint8_t v = ps2_mcard_ecc_entry(sector[i]);
        col ^= v;
        if (v & 0x80) { lp0 ^= (uint8_t)~i; lp1 ^= (uint8_t)i; }
    }
    ecc[0] = (uint8_t)(~col & 0x77);
    ecc[1] = (uint8_t)(~lp0 & 0x7f);
    ecc[2] = (uint8_t)(~lp1 & 0x7f);
}

const uint8_t* ps2_mcard_page(const Ps2McCard* c, uint32_t page) {
    if (page >= PS2_MCARD_PAGES) return NULL;
    return c->raw + (size_t)page * PS2_MCARD_RAW_PAGE;
}

int ps2_mcard_write_page(Ps2McCard* c, uint32_t page, const uint8_t* data) {
    if (page >= PS2_MCARD_PAGES) return 0;
    uint8_t* p = c->raw + (size_t)page * PS2_MCARD_RAW_PAGE;
    memcpy(p, data, PS2_MCARD_PAGE);
    uint8_t* spare = p + PS2_MCARD_PAGE;
    memset(spare, 0, PS2_MCARD_SPARE);
    for (uint32_t s = 0; s < 4; ++s) ps2_mcard_ecc(p + 128 * s, spare + 3 * s);
    c->dirty = 1;
    return 1;
}

int ps2_mcard_erase_block(Ps2McCard* c, uint32_t block) {
    if (block >= PS2_MCARD_PAGES / PS2_MCARD_BLOCK_PAGES) return 0;
    memset(c->raw + (size_t)block * PS2_MCARD_BLOCK_PAGES * PS2_MCARD_RAW_PAGE, PS2_MCARD_ERASED,
           (size_t)PS2_MCARD_BLOCK_PAGES * PS2_MCARD_RAW_PAGE);
    c->dirty = 1;
    return 1;
}

static void write_cluster(Ps2McCard* c, uint32_t cluster, const uint8_t* data) {
    for (uint32_t i = 0; i < PS2_MCARD_CLUSTER_PAGES; ++i)
        ps2_mcard_write_page(c, cluster * PS2_MCARD_CLUSTER_PAGES + i, data + i * PS2_MCARD_PAGE);
}

static void dir_entry(uint8_t* e, uint32_t mode, uint32_t length, const Ps2McTime* t, const char* name) {
    memset(e, 0, 512);
    w16(e + 0x00, mode);
    w32(e + 0x04, length);
    for (int k = 0; k < 2; ++k) { /* created (+0x08), modified (+0x18): resv, sec, min, hour, day, month, year */
        uint8_t* d = e + (k ? 0x18 : 0x08);
        d[1] = t->sec; d[2] = t->min; d[3] = t->hour; d[4] = t->day; d[5] = t->month;
        w16(d + 6, t->year);
    }
    /* cluster (+0x10) and dir_entry (+0x14): 0 for the root's "." and ".." */
    memcpy(e + 0x40, name, strlen(name));
}

void ps2_mcard_format(Ps2McCard* c, const Ps2McTime* t) {
    uint8_t cl[PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE];
    for (uint32_t b = 0; b < PS2_MCARD_PAGES / PS2_MCARD_BLOCK_PAGES; ++b) ps2_mcard_erase_block(c, b);
    /* superblock (cluster 0): the 384-byte device structure; the rest of the
     * cluster keeps the erased value ⚠ */
    memset(cl, PS2_MCARD_ERASED, sizeof cl);
    memset(cl, 0, 0x180);
    memcpy(cl, kMagic, 28);
    memcpy(cl + 0x1c, kVersion, sizeof kVersion);
    w16(cl + 0x28, PS2_MCARD_PAGE);
    w16(cl + 0x2a, PS2_MCARD_CLUSTER_PAGES);
    w16(cl + 0x2c, PS2_MCARD_BLOCK_PAGES);
    w16(cl + 0x2e, 0xff00);
    w32(cl + 0x30, PS2_MCARD_CLUSTERS);
    w32(cl + 0x34, kAllocOffset);
    w32(cl + 0x38, kAllocEnd);
    w32(cl + 0x3c, 0);                          /* root directory: first allocatable cluster */
    w32(cl + 0x40, kBackup1);
    w32(cl + 0x44, kBackup2);
    w32(cl + 0x50, kIfcCluster);                /* ifc_list[0]; entries 1-31 stay 0 */
    for (int i = 0; i < 32; ++i) w32(cl + 0xd0 + 4 * i, 0xffffffffu); /* no bad block */
    cl[0x150] = 2;                              /* card type: PS2 */
    cl[0x151] = CARD_FLAGS;
    /* MCMAN writes its whole structure; the fields past 0x150 are runtime state
     * that is never read back (values at the time of the write ⚠) */
    w32(cl + 0x154, PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE);
    w32(cl + 0x158, kFatPerCluster);
    w32(cl + 0x15c, PS2_MCARD_BLOCK_PAGES / PS2_MCARD_CLUSTER_PAGES);
    w32(cl + 0x160, 0xffffffffu);               /* cardform -1 during the format */
    w32(cl + 0x170, (PS2_MCARD_CLUSTERS / 1000) * 1000 + 1);
    write_cluster(c, 0, cl);
    /* indirect FAT: the clusters holding the FAT */
    memset(cl, PS2_MCARD_ERASED, sizeof cl);
    for (uint32_t i = 0; i < kFatClusters; ++i) w32(cl + 4 * i, kIfcCluster + 1 + i);
    write_cluster(c, kIfcCluster, cl);
    /* FAT: entry 0 (root directory) ends its chain, the clusters up to alloc_end
     * are free (0x7fffffff), the rest of the FAT stays erased */
    for (uint32_t k = 0; k < kFatClusters; ++k) {
        memset(cl, PS2_MCARD_ERASED, sizeof cl);
        for (uint32_t i = 0; i < kFatPerCluster; ++i) {
            uint32_t n = k * kFatPerCluster + i;
            if (n < kAllocEnd) w32(cl + 4 * i, n == 0 ? 0xffffffffu : 0x7fffffffu);
        }
        write_cluster(c, kIfcCluster + 1 + k, cl);
    }
    /* root directory: "." (0x8427: exists, subdir, rwx) of 2 entries, ".." hidden (0xa426) */
    memset(cl, 0, sizeof cl);
    dir_entry(cl, 0x8427, 2, t, ".");
    dir_entry(cl + 512, 0xa426, 0, t, "..");
    write_cluster(c, kAllocOffset, cl);
    c->dirty = 1;
}

/* data of cluster n (relative to the card), NULL past the card */
static const uint8_t* cluster_data(const Ps2McCard* c, uint32_t n, uint32_t off) {
    if (n >= PS2_MCARD_CLUSTERS || off >= PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE) return NULL;
    const uint8_t* pg = ps2_mcard_page(c, n * PS2_MCARD_CLUSTER_PAGES + off / PS2_MCARD_PAGE);
    return pg ? pg + off % PS2_MCARD_PAGE : NULL;
}

int ps2_mcard_probe(const Ps2McCard* c, Ps2McInfo* info) {
    const uint8_t* sb = ps2_mcard_page(c, 0);
    memset(info, 0, sizeof *info);
    if (memcmp(sb, kMagic, 28) != 0) return PS2_MC_RES_NOFORMAT;
    if (sb[0x1c] == '1' && sb[0x1e] == '0') return PS2_MC_RES_NOFORMAT; /* version 1.0 refused */
    info->clusters_per_card = r32(sb + 0x30);
    info->alloc_offset = r32(sb + 0x34);
    info->alloc_end = r32(sb + 0x38);
    info->rootdir_cluster = r32(sb + 0x3c);
    info->backup_block1 = r32(sb + 0x40);
    info->backup_block2 = r32(sb + 0x44);
    for (int i = 0; i < 32; ++i) {
        info->ifc_list[i] = r32(sb + 0x50 + 4 * i);
        info->bad_block_list[i] = (int32_t)r32(sb + 0xd0 + 4 * i);
    }
    /* root directory: entry 0 must be ".", entry 1 ".." (both in its first cluster) */
    const uint8_t* e0 = cluster_data(c, info->alloc_offset + info->rootdir_cluster, 0);
    const uint8_t* e1 = cluster_data(c, info->alloc_offset + info->rootdir_cluster, 512);
    if (!e0 || !e1 || strcmp((const char*)e0 + 0x40, ".") != 0 || strcmp((const char*)e1 + 0x40, "..") != 0)
        return PS2_MC_RES_NOFORMAT;
    /* 0x4374: the first (clusters / 1000) * 1000 + 1 good clusters from
     * alloc_offset, skipping the blocks of bad_block_list[0..15] */
    int32_t cpc = (int32_t)info->clusters_per_card;
    int32_t target = (cpc / 1000) * 1000 + 1, found = 0;
    uint32_t n = info->alloc_offset, cpb = PS2_MCARD_BLOCK_PAGES / PS2_MCARD_CLUSTER_PAGES;
    int good = 1; /* the block's state is checked at a block boundary (or at alloc_offset) and kept for its clusters */
    if (target > 0)
        for (; n < info->alloc_offset + info->alloc_end && found < target; ++n) {
            if (n % cpb == 0 || n == info->alloc_offset) {
                good = 1;
                for (int i = 0; i < 16; ++i) if (info->bad_block_list[i] == (int32_t)(n / cpb)) good = 0;
            }
            if (good) ++found;
        }
    info->max_allocatable = n - info->alloc_offset;
    return PS2_MC_RES_SUCCEED;
}

/* FAT entry of cluster n (relative to alloc_offset): indirect FAT -> FAT
 * cluster -> entry. 0 if the image points outside the card. */
static int fat_entry(const Ps2McCard* c, const Ps2McInfo* info, uint32_t n, uint32_t* v) {
    uint32_t fat_cl = n / kFatPerCluster;                   /* FAT cluster index */
    uint32_t ifc_i = fat_cl / kFatPerCluster;               /* entry of ifc_list */
    if (ifc_i >= 32) return 0;
    const uint8_t* ifc = cluster_data(c, info->ifc_list[ifc_i], 4 * (fat_cl % kFatPerCluster));
    if (!ifc) return 0;
    const uint8_t* fat = cluster_data(c, r32(ifc), 4 * (n % kFatPerCluster));
    if (!fat) return 0;
    *v = r32(fat);
    return 1;
}

int32_t ps2_mcard_free_clusters(const Ps2McCard* c, const Ps2McInfo* info) {
    int32_t free_n = 0;
    for (uint32_t i = 0; i < info->max_allocatable; ++i) {
        uint32_t v;
        if (!fat_entry(c, info, i, &v)) return PS2_MC_RES_BROKEN;
        if (!(v & 0x80000000u)) ++free_n;
    }
    return free_n;
}

/* ---- directories ----------------------------------------------------------- */
enum { kModeRead = 0x1, kModeExec = 0x4, kModeDir = 0x20, kModeHidden = 0x2000, kModeExists = 0x8000 };
/* MCMAN .data 0x10e00: read by the directory code and never written, 0 in the
 * game's module: hidden entries are neither found nor listed. */
static const int kShowHidden = 0;

const uint8_t* ps2_mcard_dir_entry(const Ps2McCard* c, const Ps2McInfo* info, uint32_t dir_cluster, uint32_t index) {
    uint32_t cl = dir_cluster, per = PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE / PS2_MCARD_DIRENT_SIZE;
    for (uint32_t k = index / per; k; --k) { /* follow the chain: bit 31 = in use, 0x7fffffff = end */
        uint32_t v;
        if (!fat_entry(c, info, cl, &v) || !(v & 0x80000000u) || (v & 0x7fffffffu) == 0x7fffffffu) return NULL;
        cl = v & 0x7fffffffu;
    }
    if (cl >= PS2_MCARD_CLUSTERS - info->alloc_offset) return NULL;
    return cluster_data(c, info->alloc_offset + cl, (index % per) * PS2_MCARD_DIRENT_SIZE);
}

static uint16_t r16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t de_cluster(const uint8_t* e) { return r32(e + 0x10); }
static uint32_t de_index(const uint8_t* e) { return r32(e + 0x14); }
/* name of an entry as a C string: the bytes from +0x40 to the end of the entry */
static void de_name(const uint8_t* e, char out[PS2_MCARD_DIRENT_SIZE - 0x40 + 1]) {
    memcpy(out, e + 0x40, PS2_MCARD_DIRENT_SIZE - 0x40);
    out[PS2_MCARD_DIRENT_SIZE - 0x40] = 0;
}

static int index_of(const char* s, char ch) { /* 0x110 */
    const char* p = strchr(s, ch);
    return p && ch ? (int)(p - s) : -1;
}

int ps2_mcard_match(const char* name, const char* pat) { /* 0x520 */
    for (;;) {
        int q = index_of(pat, '?'), a = index_of(pat, '*');
        if (q < 0 && a < 0) return strcmp(pat, name) == 0;
        int n = q < 0 ? a : a < 0 ? q : (q < a ? q : a);
        if (strncmp(pat, name, (size_t)n) != 0) return 0;
        pat += n;
        name += n;
        if (*pat == '?') {           /* each '?' takes one character; the end of the name matches */
            do {
                if (!*name) return 1;
                ++pat;
                ++name;
            } while (*pat == '?');
        }
        if (*pat != '*') continue;
        while (*pat == '*' || *pat == '?') ++pat; /* '?' after '*' takes nothing */
        if (!*pat) return 1;
        for (;;) {                   /* the rest of the pattern from each occurrence of its first character */
            int i = index_of(name, *pat);
            if (i < 0) return 0;
            name += i;
            if (ps2_mcard_match(name, pat)) return 1;
            ++name;
        }
    }
}

/* 0x66b0 with an unset free-slot field: looks the component name[0..len) up in
 * the directory described by dir (its entry: cluster +0x10, length +4).
 * 0 found (*where = cluster, index), 1 not found, 2 hidden; <0 error. */
static int32_t dir_lookup(const Ps2McCard* c, const Ps2McInfo* info, const uint8_t* dir, const char* name, size_t len,
                          uint32_t where[2]) {
    char en[PS2_MCARD_DIRENT_SIZE - 0x40 + 1];
    if (len == 1 && name[0] == '.') {
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, de_cluster(dir), 0);
        if (!dot) return PS2_MC_RES_BROKEN;
        where[0] = de_cluster(dot);
        where[1] = de_index(dot);
        return (r16(dot) & kModeHidden) && !kShowHidden ? 3 : 0;
    }
    if (len == 2 && name[0] == '.' && name[1] == '.') return PS2_MC_RES_UNSUPPORTED; /* not reproduced yet */
    uint32_t n = r32(dir + 4);
    for (uint32_t i = 0; (int32_t)i < (int32_t)n; ++i) {
        const uint8_t* e = ps2_mcard_dir_entry(c, info, de_cluster(dir), i);
        if (!e) return PS2_MC_RES_BROKEN;
        if (!(r16(e) & kModeExists)) continue;
        de_name(e, en);
        size_t el = strlen(en);
        if (strncmp(name, en, el > len ? el : len) != 0) continue;
        where[0] = de_cluster(dir);
        where[1] = i;
        return (r16(e) & kModeHidden) && !kShowHidden ? 2 : 0;
    }
    return 1;
}

/* 0x630c: resolves path from the root ('/') or the current directory (the
 * root here: sceMcChdir is not reproduced). *found = the entry of the last
 * component (for "" or "/": the root's "."), where = its place. 0 found,
 * >0 not found (2: a directory on the way, 1 or 3: the last component), <0 error. */
static int32_t resolve(const Ps2McCard* c, const Ps2McInfo* info, const char* path, const uint8_t** found, uint32_t where[2]) {
    uint32_t at[2] = {0, 0};
    if (*path == '/') ++path;
    const uint8_t* de = ps2_mcard_dir_entry(c, info, at[0], at[1]);
    if (!de) return PS2_MC_RES_BROKEN;
    if (!*path) {
        if (!(r16(de) & kModeExists)) return 2;
        if ((r16(de) & kModeHidden) && !kShowHidden) return 3;
        int32_t r = dir_lookup(c, info, de, ".", 1, where);
        if (r < 0) return r;
        if (!(*found = ps2_mcard_dir_entry(c, info, where[0], where[1]))) return PS2_MC_RES_BROKEN;
        return r > 0 ? 2 : 0;
    }
    for (;;) {
        if ((r16(de) & (kModeRead | kModeExec)) != (kModeRead | kModeExec) && !kShowHidden) return PS2_MC_RES_DENIED;
        int slash = index_of(path, '/');
        size_t len = slash < 0 ? strlen(path) : (size_t)slash;
        int32_t r = dir_lookup(c, info, de, path, len, where);
        if (r < 0) return r;
        if (r > 0) {
            if (slash >= 0) return 2;
            where[0] = at[0];
            where[1] = at[1];
            return r == 1 ? 1 : 3;
        }
        if (slash < 0 || !path[slash + 1]) {
            if (!(*found = ps2_mcard_dir_entry(c, info, where[0], where[1]))) return PS2_MC_RES_BROKEN;
            return 0;
        }
        path += slash + 1;
        at[0] = where[0];
        at[1] = where[1];
        if (!(de = ps2_mcard_dir_entry(c, info, at[0], at[1]))) return PS2_MC_RES_BROKEN;
        if (!(r16(de) & kModeDir)) return 2;
    }
}

/* the 0x40-byte sceMcTblGetDir of entry e named name (0x8350-0x84e4) */
static void getdir_entry(uint8_t* out, const uint8_t* e, const char* name, size_t name_n) {
    memset(out, 0, PS2_MCARD_GETDIR_ENTRY);
    strncpy((char*)out + 0x20, name, name_n);
    memcpy(out + 0x14, e, 2);             /* mode */
    memcpy(out + 0x16, e + 2, 2);
    memcpy(out + 0x18, e + 0x20, 4);      /* attr */
    memcpy(out + 0x00, e + 0x08, 8);      /* created */
    memcpy(out + 0x08, e + 0x18, 8);      /* modified */
    if (!(r16(e) & kModeDir)) memcpy(out + 0x10, e + 4, 4); /* size of a file */
}

int32_t ps2_mcard_getdir(const Ps2McCard* c, const Ps2McInfo* info, Ps2McDirSearch* s, const char* dirname,
                         uint32_t flags, int32_t maxent, uint8_t* out) {
    int32_t count = 0;
    if (!(flags & 0xffffu)) {             /* a new search (0x80a0) */
        char dir[0x400];
        strncpy(dir, dirname, 0x3ff);
        dir[0x3ff] = 0;
        int last = -1;
        for (int i; (i = index_of(dir + last + 1, '/')) >= 0;) last += i + 1;
        if (last > 0) dir[last] = 0;       /* "/A/B/pat" -> "/A/B" */
        else if (last == 0) dir[1] = 0;    /* "/pat" -> "/" */
        else dir[0] = 0;                   /* "pat" -> current directory */
        s->pattern_off = (uint32_t)(last + 1); /* set before the lookup (0x8138) */
        const uint8_t* de;
        uint32_t where[2];
        int32_t r = resolve(c, info, dir, &de, where);
        if (r > 0) return PS2_MC_RES_NOENTRY;
        if (r < 0) return r;
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, de_cluster(de), de_index(de));
        if (!dot) return PS2_MC_RES_BROKEN;
        if (de_cluster(dot) != where[0] || de_index(dot) != where[1]) return PS2_MC_RES_NOTEMPTY; /* "." not linked back (-6) */
        if (!(r16(de) & kModeDir)) { s->cluster = -1; return PS2_MC_RES_NOENTRY; } /* only here: other failures keep the previous listing (0xf50) */
        s->cluster = (int32_t)de_cluster(de);
        s->length = r32(de + 4);
        s->index = (de_cluster(de) == info->rootdir_cluster && de_index(de) == 0) ? 2 : 0; /* the root lists neither "." nor ".." */
    } else if (s->cluster < 0) {
        return PS2_MC_RES_NOENTRY;
    }
    const char* pat = dirname + s->pattern_off;
    char en[PS2_MCARD_DIRENT_SIZE - 0x40 + 1];
    while (maxent != 0) {
        if ((int32_t)s->index >= (int32_t)s->length) break;
        const uint8_t* e = ps2_mcard_dir_entry(c, info, (uint32_t)s->cluster, s->index);
        if (!e) return PS2_MC_RES_BROKEN;
        ++s->index;
        if (!(r16(e) & kModeExists)) continue;
        if ((r16(e) & kModeHidden) && !kShowHidden) continue;
        de_name(e, en);
        if (!ps2_mcard_match(en, pat)) continue;
        if (maxent < 0) { ++count; continue; } /* count only */
        if (s->index == 1 || s->index == 2) {   /* "." and "..": the entries of the directory and of its parent */
            const uint8_t* dot = ps2_mcard_dir_entry(c, info, (uint32_t)s->cluster, 0);
            if (dot && s->index == 2) dot = ps2_mcard_dir_entry(c, info, de_cluster(dot), 0);
            const uint8_t* self = dot ? ps2_mcard_dir_entry(c, info, de_cluster(dot), de_index(dot)) : NULL;
            if (!self) return PS2_MC_RES_BROKEN;
            getdir_entry(out, self, s->index == 1 ? "." : "..", s->index == 1 ? 2 : 3);
        } else {
            getdir_entry(out, e, en, 0x20);
        }
        out += PS2_MCARD_GETDIR_ENTRY;
        ++count;
        --maxent;
    }
    return count;
}
