/* PS2 memory card as a raw 8 MB image (DEC-035): 16384 pages of 512 data
 * bytes + 16 spare bytes (3 ECC bytes per 128-byte sector), the layout of the
 * card's flash. This module is pure logic on an in-memory image: formatting
 * (the layout written by Sony's MCMAN format), validation (the checks MCMAN
 * makes when a card is inserted) and the free-cluster count. Files on the host
 * are handled by the caller (engine/platform/ps2_mcard_store.c).
 * Sources: the game's own MCMAN.IRX (static analysis, docs/technical/
 * MC_PHASE5.md) and the ps2sdk MCMAN sources read as documentation (DEC-006).
 * Nothing of the card hardware (SIO2 protocol, authentication) is reproduced. */
#ifndef PS2_MCARD_H
#define PS2_MCARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_MCARD_PAGE 512u          /* data bytes per page */
#define PS2_MCARD_SPARE 16u          /* spare bytes per page: (512 + 0x1f) >> 5 */
#define PS2_MCARD_RAW_PAGE (PS2_MCARD_PAGE + PS2_MCARD_SPARE)
#define PS2_MCARD_PAGES 16384u       /* 8 MiB of data */
#define PS2_MCARD_IMAGE_SIZE ((size_t)PS2_MCARD_PAGES * PS2_MCARD_RAW_PAGE) /* 8 650 752 bytes */
#define PS2_MCARD_BLOCK_PAGES 16u    /* pages per erase block */
#define PS2_MCARD_CLUSTER_PAGES 2u   /* pages per cluster (1 KiB clusters) */
#define PS2_MCARD_CLUSTERS (PS2_MCARD_PAGES / PS2_MCARD_CLUSTER_PAGES)
#define PS2_MCARD_ERASED 0xffu       /* value of an erased byte ⚠ (see MC_PHASE5.md) */

/* Result codes of libmc / MCMAN (libmc-common.h values) */
#define PS2_MC_RES_SUCCEED 0
#define PS2_MC_RES_CHANGED -1
#define PS2_MC_RES_NOFORMAT -2
#define PS2_MC_RES_FULL -3
#define PS2_MC_RES_NOENTRY -4
#define PS2_MC_RES_DENIED -5
#define PS2_MC_RES_NOTEMPTY -6
#define PS2_MC_RES_UPLIMIT -7    /* no free file handle */
#define PS2_MC_RES_BROKEN -100  /* image whose FAT points outside the card (native only) */
#define PS2_MC_RES_UNSUPPORTED -101 /* a case of MCMAN not reproduced yet (native only) */

#define PS2_MCARD_DIRENT_SIZE 512u   /* directory entry on the card */
#define PS2_MCARD_GETDIR_ENTRY 0x40u /* sceMcTblGetDir */

typedef struct Ps2McCard {
    uint8_t* raw;             /* PS2_MCARD_IMAGE_SIZE bytes */
    int dirty;                /* changed since loaded or saved */
} Ps2McCard;

/* Date as stored in directory entries (sceMcStDateTime). */
typedef struct Ps2McTime {
    uint8_t sec, min, hour, day, month;
    uint16_t year;
} Ps2McTime;

/* What MCMAN keeps of a valid card (from the superblock). */
typedef struct Ps2McInfo {
    uint32_t clusters_per_card, alloc_offset, alloc_end, rootdir_cluster;
    uint32_t backup_block1, backup_block2;
    uint32_t ifc_list[32];
    int32_t bad_block_list[32];
    uint32_t max_allocatable;     /* computed as MCMAN does (0x4374) */
    uint32_t cwd[2];              /* current directory: place of its entry (cluster, index); the root's "." = 0, 0 */
} Ps2McInfo;

/* A blank card: every byte erased. Returns 0 if out of host memory. */
int ps2_mcard_init_blank(Ps2McCard* c);
/* A card from an image; 0 unless n == PS2_MCARD_IMAGE_SIZE (the data is not
 * checked here: ps2_mcard_probe does). */
int ps2_mcard_init_image(Ps2McCard* c, const uint8_t* data, size_t n);
void ps2_mcard_free(Ps2McCard* c);

/* Entry of the ECC lookup table for byte b (MCMAN .text 0x10e38). */
uint8_t ps2_mcard_ecc_entry(uint8_t b);
/* 3 ECC bytes of a 128-byte sector (MCMAN export 20, 0x3b74). */
void ps2_mcard_ecc(const uint8_t* sector, uint8_t ecc[3]);
/* Data of a page (512 bytes), NULL outside the card. */
const uint8_t* ps2_mcard_page(const Ps2McCard* c, uint32_t page);
/* Writes 512 bytes and their ECC in the spare area (bytes 12-15 zero). */
int ps2_mcard_write_page(Ps2McCard* c, uint32_t page, const uint8_t* data);
/* Erases a block (16 pages, data and spare). */
int ps2_mcard_erase_block(Ps2McCard* c, uint32_t block);

/* Formats the card as MCMAN's format does on a card without bad blocks:
 * superblock, indirect FAT, FAT, root directory ("." and ".." dated t),
 * backup blocks erased. */
void ps2_mcard_format(Ps2McCard* c, const Ps2McTime* t);
/* The checks MCMAN makes when a card is inserted (0x41xx): superblock magic
 * and version, root directory "." and ".."; fills *info. Returns
 * PS2_MC_RES_SUCCEED or PS2_MC_RES_NOFORMAT. */
int ps2_mcard_probe(const Ps2McCard* c, Ps2McInfo* info);
/* Free clusters (FAT entries with bit 31 clear below max_allocatable), as
 * MCMAN export 38 counts them; PS2_MC_RES_BROKEN if the FAT is unreadable. */
int32_t ps2_mcard_free_clusters(const Ps2McCard* c, const Ps2McInfo* info);

/* Entry `index` of the directory starting at cluster dir_cluster (relative to
 * alloc_offset), following the FAT chain; NULL if the chain leaves the card. */
const uint8_t* ps2_mcard_dir_entry(const Ps2McCard* c, const Ps2McInfo* info, uint32_t dir_cluster, uint32_t index);
/* MCMAN's wildcard match (0x520): '?' and '*', as the module does it. */
int ps2_mcard_match(const char* name, const char* pattern);

/* State of a directory listing, kept between calls (MCMAN globals 0xf50,
 * 0x2450, 0x2454, 0x2858; one for the module, not per card). */
typedef struct Ps2McDirSearch {
    int32_t cluster;          /* directory being listed, -1 none */
    uint32_t index, length;   /* next entry, entries of the directory */
    uint32_t pattern_off;     /* pattern = dirname + pattern_off, read again at each call */
} Ps2McDirSearch;
/* MCMAN's directory listing of a PS2 card (0x8060, sceMcGetDir): flags 0
 * starts a search for dirname ("/DIR/pattern"), other flags continue it.
 * Writes up to maxent 0x40-byte entries to out (maxent < 0: counts only).
 * Returns the number of entries or a result code (-4 no such directory). */
int32_t ps2_mcard_getdir(const Ps2McCard* c, const Ps2McInfo* info, Ps2McDirSearch* s, const char* dirname,
                         uint32_t flags, int32_t maxent, uint8_t* out);

/* ---- file functions of MCMAN (PS2 card) ----------------------------------
 * Each change is written to the image at once (pages and their ECC); see
 * ps2_mcard.c. Flags are libmc's: read 1, write 2, mkdir 0x40, create 0x200. */
#define PS2_MC_FILES 3          /* MCMAN's file handles (MAX_FDHANDLES) */
typedef struct Ps2McFile {
    uint8_t status;             /* open */
    uint8_t rd, wr, dir;        /* may read, may write, a directory */
    uint8_t unknown2;           /* written since opened or flushed (the entry is not marked closed) */
    uint8_t port;
    uint32_t pos, size;
    int32_t first;              /* first cluster, -1 none yet */
    uint32_t cluster, index;    /* place of its entry */
    uint32_t pcluster, pindex;  /* place of the entry of its directory */
} Ps2McFile;

/* 0x440: 0 if the name holds a control character, '?' or '*' */
int ps2_mcard_checkpath(const char* name);
/* McOpen of a PS2 card (0x6b50): the handle (0-2) or a result code; mkdir
 * returns 0. Directories can be created in the root only, as the game's
 * MCMAN does. */
int32_t ps2_mcard_open(Ps2McCard* c, Ps2McInfo* info, Ps2McFile fh[PS2_MC_FILES], int port, const char* name,
                       uint32_t flags, const Ps2McTime* now);
/* 0x60b0: writes the handle's state to its entry (first cluster, size,
 * modified date, "closed" bit 0x80 set unless f->unknown2) and the date to
 * its directory's entry */
int32_t ps2_mcard_update_entry(Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile* f, const Ps2McTime* now);
int32_t ps2_mcard_read(const Ps2McCard* c, const Ps2McInfo* info, Ps2McFile* f, uint8_t* buf, int32_t n);
int32_t ps2_mcard_write(Ps2McCard* c, const Ps2McInfo* info, Ps2McFile* f, const uint8_t* buf, int32_t n,
                        const Ps2McTime* now);
/* McDelete with flags 0 (flags != 0, undelete: PS2_MC_RES_UNSUPPORTED) */
int32_t ps2_mcard_delete(Ps2McCard* c, const Ps2McInfo* info, const Ps2McFile fh[PS2_MC_FILES], int port,
                         const char* name, uint32_t flags);
/* McSetFileInfo (0x590c): tbl is a 0x40-byte sceMcTblGetDir */
int32_t ps2_mcard_setinfo(Ps2McCard* c, const Ps2McInfo* info, const char* name, const uint8_t tbl[0x40],
                          uint32_t flags);
/* McChDir: info->cwd changes; cur receives the new path ("/" or "/DIR") */
int32_t ps2_mcard_chdir(const Ps2McCard* c, Ps2McInfo* info, const char* name, char cur[0x400]);
/* McGetEntSpace: free entries of a directory */
int32_t ps2_mcard_entspace(const Ps2McCard* c, const Ps2McInfo* info, const char* name);

#ifdef __cplusplus
}
#endif
#endif
