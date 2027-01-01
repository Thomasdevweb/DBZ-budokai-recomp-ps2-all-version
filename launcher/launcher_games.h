/* The games the launchers know (DEC-176): the table is generated from
 * launcher-qt/resources/games.json, the list of the Qt launcher. */
#ifndef PS2_LAUNCHER_GAMES_H
#define PS2_LAUNCHER_GAMES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* DEC-191: a version started on a test bench only, offered where it was
 * tried (Windows) and named experimental; recognized only elsewhere. */
#ifdef _WIN32
#define LC_EXPERIMENTAL 2
#else
#define LC_EXPERIMENTAL 0
#endif

typedef struct LcGame {
    const char* serial;       /* "SLPS-25174" */
    const char* title;        /* UTF-8 */
    const char* region;       /* UTF-8 */
    const char* folder;       /* "DBZ1/EUR": save/<folder>, config/<folder>; "" if none */
    const char* window_title; /* UTF-8, "" for the default */
    const char* sha256;       /* the verified dumps, each followed by a space */
    int playable;             /* 1: rebuilt by this engine and tested; 2: experimental; 0: recognized only */
    int legacy;               /* keeps the shared folders used before DEC-128 */
} LcGame;

size_t lc_game_count(void);
const LcGame* lc_game_at(size_t i);
/* From the boot executable of the disc ("SLPS_251.74", any case); NULL if unknown. */
const LcGame* lc_game_by_boot(const char* boot_name);
/* 1 if hex (64 digits, lower case) is the SHA-256 of a verified dump of g. */
int lc_game_dump_known(const LcGame* g, const char* hex);

/* SHA-256 of a whole file, 64 digits + zero in hex. step (may be NULL) gets
 * the bytes read so far and stops the reading by returning 0. 1 if done. */
int lc_sha256_file(const char* path, char hex[65], int (*step)(void* user, unsigned long long done), void* user);

#ifdef __cplusplus
}
#endif
#endif
