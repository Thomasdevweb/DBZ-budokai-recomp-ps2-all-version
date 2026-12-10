/* FR : Contenu d'une carte mémoire de 8 Mo (système de fichiers de la carte). */
/* See ps2_mcard.h. Offsets in comments are those of the game's MCMAN.IRX. */
#include "runtime/ps2_mcard.h"

#include <stdlib.h>
#include <string.h>

/* length of s, at most n (strnlen is not in strict C11) */
static size_t bounded_len(const char* s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) ++i;
    return i;
}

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
    if (len == 2 && name[0] == '.' && name[1] == '.') { /* the "." of the parent: its entry */
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, de_cluster(dir), 0);
        const uint8_t* pdot = dot ? ps2_mcard_dir_entry(c, info, de_cluster(dot), 0) : NULL;
        const uint8_t* e = pdot ? ps2_mcard_dir_entry(c, info, de_cluster(pdot), de_index(pdot)) : NULL;
        if (!e) return PS2_MC_RES_BROKEN;
        where[0] = de_cluster(pdot);
        where[1] = de_index(pdot);
        return (r16(e) & kModeHidden) && !kShowHidden ? 3 : 0;
    }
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

/* 0x630c: resolves path from the root ('/') or the current directory
 * (info->cwd). *found = the entry of the last component (for "" or "/": the
 * directory's "."), where = its place; when the last component is missing,
 * where = the entry of the directory that would hold it. 0 found, >0 not found
 * (2: a directory on the way, 1 or 3 (hidden): the last component), <0 error. */
static int32_t resolve(const Ps2McCard* c, const Ps2McInfo* info, const char* path, const uint8_t** found, uint32_t where[2]) {
    uint32_t at[2] = {info->cwd[0], info->cwd[1]};
    if (*path == '/') { ++path; at[0] = 0; at[1] = 0; }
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
    memcpy(out + 0x20, name, bounded_len(name, name_n)); /* out zeroed above */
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

/* ---- file functions (writes go straight to the image) -----------------------
 * MCMAN keeps a cluster cache and writes it back at each flush (through the
 * backup blocks, so that a write cut by a removed card can be redone). Here
 * every change is written to the image at once, with its ECC: the card holds
 * what MCMAN's flush would leave on it, the backup blocks stay erased (no
 * interrupted write) ⚠. Offsets are those of the game's MCMAN; the ps2sdk
 * sources (DEC-006) gave the names. */
enum { kModeWrite = 0x2, kModeFile = 0x10, kModeClosed = 0x80, kMode0400 = 0x400, kModeCreate = 0x200,
       kModeMkdir = 0x40, kDirPerCluster = PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE / PS2_MCARD_DIRENT_SIZE };
#define CLUSTER_BYTES (PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_PAGE)

/* recomputes the ECC of the page holding p (a pointer into the image) */
static void seal(Ps2McCard* c, const uint8_t* p) {
    size_t page = (size_t)(p - c->raw) / PS2_MCARD_RAW_PAGE;
    uint8_t* d = c->raw + page * PS2_MCARD_RAW_PAGE;
    memset(d + PS2_MCARD_PAGE, 0, PS2_MCARD_SPARE);
    for (uint32_t s = 0; s < 4; ++s) ps2_mcard_ecc(d + 128 * s, d + PS2_MCARD_PAGE + 3 * s);
    c->dirty = 1;
}
static uint8_t* entry_mut(Ps2McCard* c, const Ps2McInfo* info, uint32_t cluster, uint32_t index) {
    return (uint8_t*)ps2_mcard_dir_entry(c, info, cluster, index);
}
static void set_time(uint8_t* d, const Ps2McTime* t) {
    d[0] = 0; d[1] = t->sec; d[2] = t->min; d[3] = t->hour; d[4] = t->day; d[5] = t->month;
    w16(d + 6, t->year);
}
static int fat_set(Ps2McCard* c, const Ps2McInfo* info, uint32_t n, uint32_t v) { /* McSetFATentry */
    uint32_t fat_cl = n / kFatPerCluster, ifc_i = fat_cl / kFatPerCluster;
    if (ifc_i >= 32) return 0;
    const uint8_t* ifc = cluster_data(c, info->ifc_list[ifc_i], 4 * (fat_cl % kFatPerCluster));
    uint8_t* fat = ifc ? (uint8_t*)cluster_data(c, r32(ifc), 4 * (n % kFatPerCluster)) : NULL;
    if (!fat) return 0;
    w32(fat, v);
    seal(c, fat);
    return 1;
}
/* 0x51a4 with reserve set: the first free cluster (bit 31 clear), marked as
 * the end of a chain. MCMAN starts at a hint (the last cluster taken, lowered
 * when a chain is freed); the scan here starts at 0, so the lowest free
 * cluster is taken ⚠ (the same one unless MCMAN's hint skipped a free cluster). */
static int32_t find_free(Ps2McCard* c, const Ps2McInfo* info) {
    for (uint32_t i = 0; i < info->max_allocatable; ++i) {
        uint32_t v;
        if (!fat_entry(c, info, i, &v)) return PS2_MC_RES_BROKEN;
        if (v & 0x80000000u) continue;
        if (!fat_set(c, info, i, 0xffffffffu)) return PS2_MC_RES_BROKEN;
        return (int32_t)i;
    }
    return PS2_MC_RES_FULL;
}
/* first entry of directory desc (its entry) that does not exist, else its length */
static uint32_t first_free_slot(const Ps2McCard* c, const Ps2McInfo* info, const uint8_t* desc) {
    uint32_t n = r32(desc + 4);
    for (uint32_t i = 0; (int32_t)i < (int32_t)n; ++i) {
        const uint8_t* e = ps2_mcard_dir_entry(c, info, de_cluster(desc), i);
        if (!e || !(r16(e) & kModeExists)) return i;
    }
    return n;
}

static const Ps2McFile* handle_on(const Ps2McFile fh[PS2_MC_FILES], int port, uint32_t cluster, uint32_t index) {
    for (int i = 0; i < PS2_MC_FILES; ++i)
        if (fh[i].status && fh[i].port == port && fh[i].cluster == cluster && fh[i].index == index) return &fh[i];
    return NULL;
}

/* 0x7dac McSetDirEntryState(.., 0): the entry stops existing, its clusters are
 * freed (bit 31 cleared along the chain). */
static int32_t remove_entry(Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile fh[PS2_MC_FILES], int port,
                            uint32_t cluster, uint32_t index) {
    uint8_t* e = entry_mut(c, info, cluster, index);
    if (!e) return PS2_MC_RES_BROKEN;
    if (e[0x40] == '.' && (e[0x41] == 0 || e[0x41] == '.')) return PS2_MC_RES_NOENTRY;
    if (handle_on(fh, port, cluster, index)) return PS2_MC_RES_DENIED;
    w16(e, r16(e) & (kModeExists - 1u));
    seal(c, e);
    int32_t n = (int32_t)de_cluster(e);
    if (n < 0) return PS2_MC_RES_SUCCEED;
    for (uint32_t guard = 0;; ++guard) {
        uint32_t v;
        if (guard > PS2_MCARD_CLUSTERS || !fat_entry(c, info, (uint32_t)n, &v)) return PS2_MC_RES_BROKEN;
        v &= 0x7fffffffu;
        if (!fat_set(c, info, (uint32_t)n, v)) return PS2_MC_RES_BROKEN;
        if (v == 0x7fffffffu) return PS2_MC_RES_SUCCEED;
        n = (int32_t)v;
    }
}

/* 0x4bb8 McCreateDirentry: the first cluster of a new directory, "." and ".."
 * (the root's form is written by the format) */
static int32_t create_dir_cluster(Ps2McCard* c, const Ps2McInfo* info, uint32_t parent_cluster, uint32_t index,
                                  uint32_t cluster, const uint8_t created[8]) {
    const uint8_t* pdot = ps2_mcard_dir_entry(c, info, parent_cluster, 0);
    if (!pdot || info->alloc_offset + cluster >= PS2_MCARD_CLUSTERS) return PS2_MC_RES_BROKEN;
    uint8_t cl[CLUSTER_BYTES];
    memset(cl, 0, sizeof cl);
    uint8_t *dot = cl, *dd = cl + PS2_MCARD_DIRENT_SIZE;
    w16(dot, 0x8427);
    memcpy(dot + 0x08, created, 8);
    memcpy(dot + 0x18, created, 8);
    w32(dot + 0x10, parent_cluster);
    w32(dot + 0x14, index);
    dot[0x40] = '.';
    w16(dd, 0x8427);
    memcpy(dd + 0x08, pdot + 0x08, 8);
    memcpy(dd + 0x18, pdot + 0x08, 8);
    w32(dd + 0x10, de_cluster(pdot));
    w32(dd + 0x14, de_index(pdot));
    dd[0x40] = '.'; dd[0x41] = '.';
    write_cluster(c, info->alloc_offset + cluster, cl);
    return PS2_MC_RES_SUCCEED;
}

int32_t ps2_mcard_open(Ps2McCard* c, Ps2McInfo* info, Ps2McFile fh[PS2_MC_FILES], int port, const char* name,
                       uint32_t flags, const Ps2McTime* now) { /* 0x6b50 */
    if (flags & kModeCreate) flags |= kModeWrite;
    if (!name[0]) return PS2_MC_RES_NOENTRY;
    if (!ps2_mcard_checkpath(name)) return PS2_MC_RES_NOENTRY;
    int fd = 0;
    while (fd < PS2_MC_FILES && fh[fd].status) ++fd;
    if (fd == PS2_MC_FILES) return PS2_MC_RES_UPLIMIT;
    Ps2McFile* f = &fh[fd];
    memset(f, 0, sizeof *f);
    int creating = (flags & (kModeCreate | kModeMkdir)) != 0;
    const uint8_t* found = NULL;
    uint32_t where[2];
    int32_t r = resolve(c, info, name, &found, where);
    if (r < 0) return r;
    if (r == 0 && flags == 0 && !(r16(found) & kModeExists)) r = 1;
    if (r == 2) return PS2_MC_RES_NOENTRY;
    if (r == 3) return PS2_MC_RES_DENIED;
    if (r == 0 && (flags & kModeMkdir)) return PS2_MC_RES_NOENTRY;
    if (r != 0 && (flags & kModeMkdir) && (where[0] != info->rootdir_cluster || where[1] != 0))
        return PS2_MC_RES_DENIED;                        /* directories only in the root (0x6d44) */
    uint32_t maxent = 0;
    if (creating && r != 0) {
        const uint8_t* d = ps2_mcard_dir_entry(c, info, where[0], where[1]);
        if (!d) return PS2_MC_RES_BROKEN;
        maxent = first_free_slot(c, info, d);
        if (maxent >= 20 && where[0] != info->rootdir_cluster) return PS2_MC_RES_DENIED; /* 0x6d84 */
    }
    if (r == 1 && !creating) return PS2_MC_RES_NOENTRY;
    f->first = -1;
    f->port = (uint8_t)port;
    f->rd = (flags & kModeRead) != 0;
    f->wr = (flags & kModeWrite) != 0;
    f->cluster = where[0];
    f->index = where[1];
    if (r == 0) {
        uint16_t mode = r16(found);
        if (!kShowHidden) {
            if (f->wr && !(mode & kModeWrite)) return PS2_MC_RES_DENIED;
            if ((flags & kModeRead) && !(mode & kModeRead)) return PS2_MC_RES_DENIED;
        }
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, where[0], 0);
        if (!dot) return PS2_MC_RES_BROKEN;
        f->pcluster = de_cluster(dot);
        f->pindex = de_index(dot);
        if (mode & kModeDir) {                            /* a directory: a handle for listing it */
            if (!kShowHidden && (mode & (kModeRead | kModeExec)) != (kModeRead | kModeExec)) return PS2_MC_RES_DENIED;
            f->first = (int32_t)de_cluster(found);
            f->size = r32(found + 4);
            f->rd = f->wr = 0;
            f->dir = 1;
            f->status = 1;
            return fd;
        }
        if (flags & kModeWrite)
            for (int i = 0; i < PS2_MC_FILES; ++i)
                if (i != fd && fh[i].status && fh[i].port == port && fh[i].cluster == where[0] &&
                    fh[i].index == where[1] && fh[i].wr) return PS2_MC_RES_DENIED;
        if (!(flags & kModeCreate)) {                     /* an existing file */
            f->first = (int32_t)de_cluster(found);
            f->size = r32(found + 4);
            if (f->rd) f->rd = (mode & kModeRead) != 0;
            if (f->wr) f->wr = (mode & kModeWrite) != 0;
            f->status = 1;
            return fd;
        }
        r = remove_entry(c, info, fh, port, where[0], where[1]); /* created again: the old one is deleted */
        if (r == PS2_MC_RES_BROKEN) return r;
        if (r != PS2_MC_RES_SUCCEED) return -43;
        const uint8_t* d = ps2_mcard_dir_entry(c, info, f->pcluster, f->pindex);
        if (!d) return PS2_MC_RES_BROKEN;
        maxent = first_free_slot(c, info, d);
    } else {
        f->pcluster = where[0];
        f->pindex = where[1];
    }
    /* the directory that receives the entry: one more entry when none is free,
     * and one more cluster when its last one is full */
    uint8_t* desc = entry_mut(c, info, f->pcluster, f->pindex);
    if (!desc) return PS2_MC_RES_BROKEN;
    uint32_t length = r32(desc + 4);
    if (length == maxent) {
        if (length % kDirPerCluster == 0) {
            uint32_t n = de_cluster(desc);
            for (int32_t i = (int32_t)(length / kDirPerCluster) - 1; i != -1; --i) {
                uint32_t v;
                if (!fat_entry(c, info, n, &v)) return PS2_MC_RES_BROKEN;
                if ((int32_t)v >= -1) {
                    int32_t k = find_free(c, info);
                    if (k < 0) return k;
                    v = (uint32_t)k | 0x80000000u;
                    if (!fat_set(c, info, n, v)) return PS2_MC_RES_BROKEN;
                }
                n = v & 0x7fffffffu;
            }
        }
        ++length;
    }
    const char* base = name;
    for (const char* q; (q = strchr(base, '/')) != NULL;) base = q + 1;
    int32_t newdir = 0;
    if (flags & kModeMkdir) {
        newdir = find_free(c, info);
        if (newdir < 0) return newdir;
    }
    uint8_t* e = entry_mut(c, info, de_cluster(desc), maxent);
    if (!e) return PS2_MC_RES_BROKEN;
    memset(e, 0, PS2_MCARD_DIRENT_SIZE);
    strncpy((char*)e + 0x40, base, 0x20);
    set_time(e + 0x08, now);
    set_time(e + 0x18, now);
    if (!kShowHidden) flags &= ~(uint32_t)kModeHidden;
    uint32_t extra = (flags & kModeHidden) | (flags & 0x1800u);
    if (flags & kModeMkdir) {
        w16(e, 0x8427u | extra);
        w32(e + 4, 2);
        w32(e + 0x10, (uint32_t)newdir);
    } else {
        w16(e, 0x8417u | extra);
        w32(e + 0x10, 0xffffffffu);
    }
    seal(c, e);
    if (flags & kModeMkdir) {
        r = create_dir_cluster(c, info, de_cluster(desc), maxent, (uint32_t)newdir, e + 0x08);
        if (r != PS2_MC_RES_SUCCEED) return r == PS2_MC_RES_BROKEN ? r : -46;
    }
    desc = entry_mut(c, info, f->pcluster, f->pindex); /* the directory's entry: length, modified */
    if (!desc) return PS2_MC_RES_BROKEN;
    w32(desc + 4, length);
    set_time(desc + 0x18, now);
    seal(c, desc);
    if (flags & kModeMkdir) return PS2_MC_RES_SUCCEED;
    f->cluster = de_cluster(desc);
    f->index = maxent;
    f->unknown2 = 1;
    f->status = 1;
    return fd;
}

int32_t ps2_mcard_update_entry(Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile* f, const Ps2McTime* now) { /* 0x60b0 */
    uint8_t* e = entry_mut(c, info, f->cluster, f->index);
    if (!e) return -31;
    w16(e, f->unknown2 ? (r16(e) & 0xff7fu) : (r16(e) | kModeClosed));
    set_time(e + 0x18, now);
    w32(e + 0x10, (uint32_t)f->first);
    w32(e + 4, f->size);
    seal(c, e);
    uint8_t* d = entry_mut(c, info, f->pcluster, f->pindex);
    if (!d) return PS2_MC_RES_BROKEN;
    memcpy(d + 0x18, e + 0x18, 8);
    seal(c, d);
    return PS2_MC_RES_SUCCEED;
}

/* 0x4dd8 (fatRseek): the cluster (relative to the card) holding f->pos, or
 * PS2_MC_RES_FULL when the chain is shorter */
static int32_t cluster_at(const Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile* f) {
    uint32_t k = f->pos / CLUSTER_BYTES;
    int32_t n = f->first;
    if (n < 0) return PS2_MC_RES_FULL;
    for (; k; --k) {
        uint32_t v;
        if (!fat_entry(c, info, (uint32_t)n, &v)) return PS2_MC_RES_BROKEN;
        if ((int32_t)v >= -1) return PS2_MC_RES_FULL;
        n = (int32_t)(v & 0x7fffffffu);
    }
    if (info->alloc_offset + (uint32_t)n >= PS2_MCARD_CLUSTERS) return PS2_MC_RES_BROKEN;
    return (int32_t)(info->alloc_offset + (uint32_t)n);
}

/* 0x4f6c (fatWseek): extends the chain up to the cluster of f->pos */
static int32_t extend(Ps2McCard* c, const Ps2McInfo* info, Ps2McFile* f, const Ps2McTime* now) {
    uint32_t k = f->pos / CLUSTER_BYTES;
    if (f->first < 0) {
        int32_t n = find_free(c, info);
        if (n < 0) return n == PS2_MC_RES_BROKEN ? n : PS2_MC_RES_FULL;
        f->first = n;
        int32_t r = ps2_mcard_update_entry(c, info, f, now);
        if (r != PS2_MC_RES_SUCCEED) return r;
    }
    uint32_t n = (uint32_t)f->first;
    for (; k; --k) {
        uint32_t v;
        if (!fat_entry(c, info, n, &v)) return PS2_MC_RES_BROKEN;
        if (v == 0xffffffffu) {
            int32_t m = find_free(c, info);
            if (m < 0) return m;
            v = (uint32_t)m | 0x80000000u;
            if (!fat_set(c, info, n, v)) return PS2_MC_RES_BROKEN;
        }
        n = v & 0x7fffffffu;
    }
    return PS2_MC_RES_SUCCEED;
}

int32_t ps2_mcard_read(const Ps2McCard* c, const Ps2McInfo* info, Ps2McFile* f, uint8_t* buf, int32_t n) { /* 0x5c88 */
    if ((int32_t)f->pos >= (int32_t)f->size) return 0;
    int32_t left = (int32_t)(f->size - f->pos), done = 0;
    if (n > left) n = left;
    while (n > 0) {
        uint32_t off = f->pos % CLUSTER_BYTES;
        int32_t size = (int32_t)(CLUSTER_BYTES - off) < n ? (int32_t)(CLUSTER_BYTES - off) : n;
        int32_t cl = cluster_at(c, info, f);
        if (cl <= 0) return cl;
        for (int32_t i = 0; i < size;) {             /* a cluster spans two pages */
            uint32_t o = off + (uint32_t)i, in = PS2_MCARD_PAGE - o % PS2_MCARD_PAGE;
            uint32_t m = (uint32_t)(size - i) < in ? (uint32_t)(size - i) : in;
            memcpy(buf + done + i, cluster_data(c, (uint32_t)cl, o), m);
            i += (int32_t)m;
        }
        done += size;
        n -= size;
        f->pos += (uint32_t)size;
    }
    return done;
}

int32_t ps2_mcard_write(Ps2McCard* c, const Ps2McInfo* info, Ps2McFile* f, const uint8_t* buf, int32_t n,
                        const Ps2McTime* now) { /* 0x5e40 */
    int32_t r;
    if (n && !f->unknown2) {                         /* first write since opened or flushed: not closed */
        f->unknown2 = 1;
        if ((r = ps2_mcard_update_entry(c, info, f, now)) != PS2_MC_RES_SUCCEED) return r;
    }
    int32_t done = 0;
    while (n > 0) {
        int32_t cl = cluster_at(c, info, f);
        if (cl == PS2_MC_RES_FULL) {
            r = extend(c, info, f, now);
            if (r == PS2_MC_RES_FULL) return PS2_MC_RES_FULL;
            if (r != PS2_MC_RES_SUCCEED) return r;
            cl = cluster_at(c, info, f);
        }
        if (cl < 0) return cl;
        uint32_t off = f->pos % CLUSTER_BYTES;
        int32_t size = (int32_t)(CLUSTER_BYTES - off) < n ? (int32_t)(CLUSTER_BYTES - off) : n;
        for (int32_t i = 0; i < size;) {
            uint32_t o = off + (uint32_t)i, in = PS2_MCARD_PAGE - o % PS2_MCARD_PAGE;
            uint32_t m = (uint32_t)(size - i) < in ? (uint32_t)(size - i) : in;
            uint8_t* d = (uint8_t*)cluster_data(c, (uint32_t)cl, o);
            memcpy(d, buf + done + i, m);
            seal(c, d);
            i += (int32_t)m;
        }
        f->pos += (uint32_t)size;
        if (f->pos > f->size) f->size = f->pos;
        n -= size;
        done += size;
    }
    if ((r = ps2_mcard_update_entry(c, info, f, now)) != PS2_MC_RES_SUCCEED) return r;
    return done;
}

int ps2_mcard_checkpath(const char* s) { /* 0x440: no control character, '?' or '*' */
    for (; *s; ++s)
        if (*s == '?' || *s == '*' || (uint8_t)*s < 0x20) return 0;
    return 1;
}

int32_t ps2_mcard_delete(Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile fh[PS2_MC_FILES], int port,
                         const char* name, uint32_t flags) { /* mcman_delete2 */
    if (flags) return PS2_MC_RES_UNSUPPORTED;        /* undelete: not reproduced */
    const uint8_t* e;
    uint32_t where[2];
    int32_t r = resolve(c, info, name, &e, where);
    if (r > 0) return PS2_MC_RES_NOENTRY;
    if (r < 0) return r;
    if (!(r16(e) & kModeExists)) return PS2_MC_RES_NOENTRY;
    if (!kShowHidden && !(r16(e) & kModeWrite)) return PS2_MC_RES_DENIED;
    if (de_cluster(e) == 0 && de_index(e) == 0) return PS2_MC_RES_NOENTRY;
    if (r16(e) & kModeDir)
        for (uint32_t i = 2; (int32_t)i < (int32_t)r32(e + 4); ++i) {
            const uint8_t* s = ps2_mcard_dir_entry(c, info, de_cluster(e), i);
            if (!s) return PS2_MC_RES_BROKEN;
            if (r16(s) & kModeExists) return PS2_MC_RES_NOTEMPTY;
        }
    return remove_entry(c, info, fh, port, where[0], where[1]);
}

int32_t ps2_mcard_setinfo(Ps2McCard* c, const Ps2McInfo* info, const char* name, const uint8_t tbl[0x40],
                          uint32_t flags) { /* 0x590c */
    const uint8_t* found;
    uint32_t where[2];
    int32_t r = resolve(c, info, name, &found, where);
    if (r == 3) return PS2_MC_RES_DENIED;
    if (r > 0) return PS2_MC_RES_NOENTRY;
    if (r < 0) return r;
    if (where[0] == 0 && where[1] < 2) return PS2_MC_RES_DENIED;   /* the root's "." and ".." */
    if (flags & kModeFile) {                                        /* renamed */
        char nn[0x21];
        memcpy(nn, tbl + 0x20, 0x20);
        nn[0x20] = 0;
        if (!strcmp(nn, ".") || !strcmp(nn, "..") || !nn[0] || strchr(nn, '/') || where[1] < 2) return PS2_MC_RES_NOENTRY;
        if (!ps2_mcard_checkpath(nn)) return PS2_MC_RES_NOENTRY;
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, where[0], 0);
        const uint8_t* d = dot ? ps2_mcard_dir_entry(c, info, de_cluster(dot), de_index(dot)) : NULL;
        if (!d) return PS2_MC_RES_BROKEN;
        uint32_t w2[2];
        int32_t k = dir_lookup(c, info, d, nn, strlen(nn), w2);
        if (k < 0) return k;
        if (k == 0) return PS2_MC_RES_NOENTRY;
        if (k == 2) return PS2_MC_RES_DENIED;
    }
    uint8_t* e = entry_mut(c, info, where[0], where[1]);
    if (!e) return PS2_MC_RES_BROKEN;
    uint32_t mask = kShowHidden ? 0xffff7fcfu : 0x180fu;
    if (flags & 0x8) memcpy(e + 0x20, tbl + 0x18, 4);              /* attr */
    if ((flags & 0x4) && (r16(e) & kModeDir)) w16(e, (r16(e) & ~mask) | (r16(tbl + 0x14) & mask));
    if ((flags & kModeCreate) && (r16(e) & kModeDir)) w16(e, (r16(e) & ~mask) | (r16(tbl + 0x14) & mask));
    if (flags & 0x1) memcpy(e + 0x08, tbl + 0x00, 8);              /* created */
    if (flags & 0x2) memcpy(e + 0x18, tbl + 0x08, 8);              /* modified */
    if (flags & kModeFile) { strncpy((char*)e + 0x40, (const char*)tbl + 0x20, 0x20); e[0x5f] = 0; }
    seal(c, e);
    return PS2_MC_RES_SUCCEED;
}

int32_t ps2_mcard_chdir(const Ps2McCard* c, Ps2McInfo* info, const char* name, char cur[0x400]) { /* mcman_chdir */
    const uint8_t* e;
    uint32_t where[2];
    int32_t r = resolve(c, info, name, &e, where);
    if (r < 0) return r;
    if (r == 1 || r == 2) return PS2_MC_RES_NOENTRY;
    info->cwd[0] = where[0];
    info->cwd[1] = where[1];
    uint32_t cl = where[0];
    if (!strcmp((const char*)e + 0x40, "..") && !(e = ps2_mcard_dir_entry(c, info, cl, 0))) return PS2_MC_RES_BROKEN;
    if (!strcmp((const char*)e + 0x40, ".")) {
        info->cwd[0] = de_cluster(e);
        info->cwd[1] = de_index(e);
        cl = de_cluster(e);
        if (!(e = ps2_mcard_dir_entry(c, info, cl, de_index(e)))) return PS2_MC_RES_BROKEN;
    }
    /* the path, from the directory up to the root (whose entry is ".") */
    cur[0] = 0;
    for (int guard = 0; strcmp((const char*)e + 0x40, "."); ++guard) {
        if (guard > 64) return PS2_MC_RES_BROKEN;
        char nm[33];
        memcpy(nm, e + 0x40, 32);
        nm[32] = 0;
        size_t len = strlen(nm), have = strlen(cur);
        if (have + len + 2 >= 0x400) return PS2_MC_RES_BROKEN;
        if (have) { memmove(cur + len + 1, cur, have + 1); cur[len] = '/'; memcpy(cur, nm, len); }
        else memcpy(cur, nm, len + 1);
        const uint8_t* dot = ps2_mcard_dir_entry(c, info, cl, 0);
        if (!dot) return PS2_MC_RES_BROKEN;
        cl = de_cluster(dot);
        if (!(e = ps2_mcard_dir_entry(c, info, cl, de_index(dot)))) return PS2_MC_RES_BROKEN;
    }
    memmove(cur + 1, cur, strlen(cur) + 1);
    cur[0] = '/';
    return PS2_MC_RES_SUCCEED;
}

int32_t ps2_mcard_entspace(const Ps2McCard* c, const Ps2McInfo* info, const char* name) { /* mcman_getentspace */
    const uint8_t* e;
    uint32_t where[2];
    int32_t r = resolve(c, info, name, &e, where);
    if (r > 0) return PS2_MC_RES_NOENTRY;
    if (r < 0) return r;
    uint32_t n = r32(e + 4);
    int32_t space = (int32_t)(n & 1u);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* s = ps2_mcard_dir_entry(c, info, de_cluster(e), i);
        if (!s) return PS2_MC_RES_BROKEN;
        if (!(r16(s) & kModeExists)) ++space;
    }
    return space;
}
