/* Test fixture: a formatted 8 MB card with directories, written entry by entry
 * as MCMAN lays them out (512-byte entries, two per 1 KiB cluster, chains in
 * the FAT). Shared by test_mcard.c and test_iop.c. */
#ifndef MCARD_FIXTURE_H
#define MCARD_FIXTURE_H

#include "runtime/ps2_mcard.h"

#include <string.h>

#define FX_ALLOC 49u  /* alloc_offset of the formatted card */

static void fx_w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* entry `sub` (0 or 1) of relative cluster rel */
static void fx_entry(Ps2McCard* c, uint32_t rel, uint32_t sub, uint16_t mode, uint32_t length, uint32_t cluster,
                     uint32_t dir_entry, const char* name, uint32_t attr, uint8_t stamp) {
    uint8_t e[512];
    memset(e, 0, sizeof e);
    e[0] = (uint8_t)mode; e[1] = (uint8_t)(mode >> 8);
    e[2] = 0x5a; e[3] = 0xa5;                          /* second half-word: copied as it is */
    fx_w32(e + 4, length);
    for (int k = 0; k < 8; ++k) { e[8 + k] = (uint8_t)(stamp + k); e[0x18 + k] = (uint8_t)(stamp + 0x40 + k); }
    fx_w32(e + 0x10, cluster);
    fx_w32(e + 0x14, dir_entry);
    fx_w32(e + 0x20, attr);
    memcpy(e + 0x40, name, strlen(name));
    ps2_mcard_write_page(c, (FX_ALLOC + rel) * 2 + sub, e);
}

/* FAT entry of relative cluster n (FAT clusters 17-48, 256 entries each) */
static void fx_fat(Ps2McCard* c, uint32_t n, uint32_t v) {
    uint32_t page = (17 + n / 256) * 2 + (n % 256) / 128;
    uint8_t d[512];
    memcpy(d, ps2_mcard_page(c, page), 512);
    fx_w32(d + 4 * (n % 128), v);
    ps2_mcard_write_page(c, page, d);
}

/* Root (clusters 0-2): ".", "..", dir BISLPS-25174DBZ, hidden file HID,
 * deleted entry OLD, file BEDATA-SYS (1234 bytes).
 * BISLPS-25174DBZ (clusters 3-4): ".", "..", file BISLPS-25174DBZ (5000
 * bytes), file icon.sys (964 bytes). */
static void fx_build(Ps2McCard* c) {
    static const Ps2McTime t = {0, 0, 12, 1, 1, 2026};
    ps2_mcard_format(c, &t);
    fx_entry(c, 0, 0, 0x8427, 6, 0, 0, ".", 0, 0x10);
    fx_entry(c, 0, 1, 0xa426, 0, 0, 0, "..", 0, 0x20);
    fx_entry(c, 1, 0, 0x8427, 4, 3, 0, "BISLPS-25174DBZ", 0x11, 0x30);
    fx_entry(c, 1, 1, 0xa417, 10, 5, 0, "HID", 0, 0x50);
    fx_entry(c, 2, 0, 0x0417, 10, 6, 0, "OLD", 0, 0x60);
    fx_entry(c, 2, 1, 0x8417, 1234, 7, 0, "BEDATA-SYS", 0x22, 0x70);
    fx_fat(c, 0, 0x80000001u);
    fx_fat(c, 1, 0x80000002u);
    fx_fat(c, 2, 0xffffffffu);
    fx_entry(c, 3, 0, 0x8427, 4, 0, 2, ".", 0, 0x80);   /* parent: root (cluster 0), its entry 2 */
    fx_entry(c, 3, 1, 0xa426, 0, 0, 0, "..", 0, 0x90);
    fx_entry(c, 4, 0, 0x8417, 5000, 8, 0, "BISLPS-25174DBZ", 0x12345678u, 0xa0);
    fx_entry(c, 4, 1, 0x8417, 964, 13, 0, "icon.sys", 0, 0xb0);
    fx_fat(c, 3, 0x80000004u);
    fx_fat(c, 4, 0xffffffffu);
}

#endif
