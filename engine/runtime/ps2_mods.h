/* FR : Mods du jeu (DEC-101) : manifeste mod.json, patchs mémoire, textures, fichiers AFS remplacés, sans exécuter de code. */
/* Game mods (DEC-101).
 *
 * A mod is a folder (or a .zip) of the mods folder with a manifest
 * "mod.json" at its root:
 *
 *   {
 *     "format": 1,                       required, 1
 *     "id": "goku-hd",                   required: a-z 0-9 . _ - (64 at most)
 *     "name": "Goku HD",                 required (shown by the launcher / game)
 *     "version": "1.0", "author": "...", "description": "...",
 *     "game": "SLPS-25174",              optional: the game it is made for
 *     "scope": "launcher" | "game",      "launcher": switched on / off in the
 *                                        launcher only (before the game starts);
 *                                        "game": also from the game's options
 *     "enabled_by_default": false,
 *     "textures": "textures",            optional folder of the mod: texture pack
 *                                        (DEC-073 / DEC-085 names, textures.txt)
 *     "files": [                         optional: files of the disc's AFS
 *       {"archive": "/USR/DATA_JP.AFS",  archives replaced (from the next read
 *        "entry": 1697,                  of the game: loaded at the start)
 *        "file": "files/1697.bin"}
 *     ],
 *     "patches": [                       optional: values written into the
 *       {"address": "0x005e7c30",        game's memory (EE RAM) at each VBLANK
 *        "type": "u32",                  u8 / u16 / u32 / f32
 *        "value": "0x1",                 (f32: a JSON number)
 *        "when": "always" | "once",      once: the first VBLANK where "if" holds
 *        "if": {"address": "...", "type": "u32", "equals": "..."},  optional
 *        "comment": "..."}
 *     ]
 *   }
 *
 * The game is recompiled into native code: a mod never adds code, and
 * writing MIPS instructions into memory changes nothing. A mod changes
 * data only (memory values, textures, files): nothing in a mod is ever
 * executed. Paths of a mod stay inside it (no "..", no absolute path). */
#ifndef PS2_MODS_H
#define PS2_MODS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_MOD_ID_MAX 64
#define PS2_MOD_PATH_MAX 1024
#define PS2_MOD_MAX_PATCHES 256
#define PS2_MOD_MAX_FILES 64
#define PS2_MODS_MAX 64

enum { PS2_MOD_SCOPE_LAUNCHER = 0, PS2_MOD_SCOPE_GAME = 1 };

typedef struct Ps2ModPatch {
    uint32_t addr, value, size; /* size 1, 2 or 4 bytes; f32 stored as its bits */
    uint8_t once, done, has_if;
    uint32_t if_addr, if_value, if_size;
} Ps2ModPatch;

typedef struct Ps2ModFile {
    char archive[256];          /* "/USR/DATA_JP.AFS" */
    uint32_t entry;
    char file[256];             /* path in the mod */
} Ps2ModFile;

typedef struct Ps2Mod {
    char id[PS2_MOD_ID_MAX + 1];
    char name[128], version[32], author[128], game[32];
    char description[512];
    int scope;                  /* PS2_MOD_SCOPE_* */
    int enabled_by_default, enabled;
    char root[PS2_MOD_PATH_MAX];/* folder or .zip of the mod */
    int zipped;
    int legacy_pack;            /* a .zip without mod.json: a texture pack (DEC-073) */
    char textures[256];         /* folder in the mod, "" if none */
    Ps2ModPatch* patch;
    uint32_t patches;
    Ps2ModFile* file;
    uint32_t files;
} Ps2Mod;

/* Reads a manifest (text[0..n)) into m (m->root set by the caller first).
 * 1 if valid; otherwise 0 and the reason in err (m freed). */
int ps2_mod_parse(Ps2Mod* m, const char* text, size_t n, char* err, size_t err_size);
void ps2_mod_free(Ps2Mod* m);

/* 1 if s is a path that stays inside a mod: relative, '/' separators, no
 * "." / ".." component, no drive or backslash, 1..255 bytes. */
int ps2_mod_path_ok(const char* s);

/* Reads a file of the mod (folder or .zip) into a malloc'd buffer of at
 * most max bytes; NULL if missing, too large or unreadable. */
uint8_t* ps2_mod_read(const Ps2Mod* m, const char* rel, size_t max, size_t* size);

/* Patches of the enabled mods, written into ram (ram_size bytes, the EE
 * main memory): called at each VBLANK. mods in priority order (highest
 * first, ps2_mods_sort): they are written from the last to the first, so the
 * mod with the higher priority wins when two write the same memory. Returns
 * the values written. */
uint32_t ps2_mods_patch(Ps2Mod* mods, uint32_t n, uint8_t* ram, uint32_t ram_size);
/* Clears the "once" state of a mod's patches (when it is switched on again). */
void ps2_mod_rearm(Ps2Mod* m);

/* Opens one entry of the mods folder: root = its path, file_name = its name
 * in the folder, zipped = 1 for a .zip. Reads and checks its mod.json; a
 * .zip without one is an older texture pack (DEC-073), named
 * "pack-<file name>" (lowercase, other characters as '-'). Returns 1 if it
 * is a mod (m filled, m->enabled = its default); 0 otherwise, with the reason
 * in err ("" when it is simply not a mod: a folder without mod.json). The
 * launchers and the game use it, so they see the same mods. */
int ps2_mod_open(Ps2Mod* m, const char* root, const char* file_name, int zipped, char* err, size_t err_size);

/* State file (<data>/mods.ini): lines "id=1" / "id=0"; '#' comments.
 * The value for id, or def when absent.
 *
 * Priority (load order, DEC-136): the order of the "id=" lines, the first line the
 * highest priority. Older files listed the mods by id, which was also the
 * order the game used: their meaning is unchanged, and an older reader that
 * only looks at the values reads a newer file the same way. When two
 * enabled mods change the same thing, the one with the higher priority
 * wins: the same texture (ps2_texpack: the first source added wins), the
 * same AFS entry (applied last), the same memory (ps2_mods_patch writes it
 * last). */
int ps2_mods_state(const char* text, const char* id, int def);
/* Place of id among the state lines of text (0 = first, highest priority),
 * or -1 if it has no line. */
int ps2_mods_rank(const char* text, const char* id);
/* Sorts mods by priority, highest first: the mods with a line in the state
 * text in its order, then the others by id (state_text may be NULL: by id). */
void ps2_mods_sort(Ps2Mod* mods, uint32_t n, const char* state_text);
/* Writes the state of every mod into out (out_size bytes), in the order of
 * mods (their priority); the length, or 0 if it does not fit. */
size_t ps2_mods_state_write(const Ps2Mod* mods, uint32_t n, char* out, size_t out_size);

/* ---- AFS files replaced on the disc
 *
 * Reads of the disc go through this overlay: the sectors of a replaced
 * entry, and of the archive's table (offset, size of each entry), come
 * from memory. A new file must fit in the entry's place (up to the next
 * entry, 2048-byte sectors): a larger one is refused, because the game's
 * archive loader needs the archive's layout unchanged (an entry moved
 * after the disc's end crashed it, DEC-101). The original image is never
 * written. */
typedef struct Ps2ModDisc Ps2ModDisc;
typedef int (*Ps2ModDiscFind)(void* user, const char* path, uint32_t* lsn, uint32_t* size);
typedef int (*Ps2ModDiscRead)(void* user, uint32_t lsn, uint32_t count, uint8_t* out);

Ps2ModDisc* ps2_mod_disc_new(void* user, Ps2ModDiscFind find, Ps2ModDiscRead read, uint32_t disc_sectors);
void ps2_mod_disc_free(Ps2ModDisc* d);
/* Entry `entry` of the AFS archive at `archive` replaced by data[0..size).
 * 1 if done; 0 and the reason in err otherwise (nothing changes). */
int ps2_mod_disc_replace(Ps2ModDisc* d, const char* archive, uint32_t entry, const uint8_t* data, uint32_t size, char* err,
                         size_t err_size);
/* The same calls as Ps2IopDisc (user = the Ps2ModDisc). */
int ps2_mod_disc_find(void* d, const char* path, uint32_t* lsn, uint32_t* size);
int ps2_mod_disc_read(void* d, uint32_t lsn, uint32_t count, uint8_t* out);
/* Sectors read that came (in part) from a replaced file or table. */
uint64_t ps2_mod_disc_hits(const Ps2ModDisc* d);
uint32_t ps2_mod_disc_replaced(const Ps2ModDisc* d);

#ifdef __cplusplus
}
#endif
#endif
