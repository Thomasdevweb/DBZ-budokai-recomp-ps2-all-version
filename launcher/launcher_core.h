/* Launcher logic without any window (DEC-063), tested on its own.
 *
 * The launcher (ps2_launcher.c) asks for the user's ISO, recompiles the game
 * on this machine (ps2-recomp, ps2-vurecomp, then a C compiler: the bundled
 * Zig on the Steam Deck, the system's cc otherwise) into a shared library,
 * and starts the game host ps2-game with it. Nothing here runs PS2 code. */
#ifndef PS2_LAUNCHER_CORE_H
#define PS2_LAUNCHER_CORE_H

#include <stddef.h>
#include <stdint.h>

/* Names of the executables and of the game library on this platform. */
#ifdef _WIN32
#define LC_EXE ".exe"
#define LC_GAMELIB "game.dll"
#define LC_HOST_IMPLIB "ps2-game.dll.a"
#else
#define LC_EXE ""
#define LC_GAMELIB "game.so"
#endif
/* The tools next to the launcher. DEC-109: on Android they are executables
 * packaged as lib*.so in the app's native library folder (the only place an
 * app may run programs from), and the game host is the library libps2game.so
 * started by the game's activity. */
#if defined(__ANDROID__)
#define LC_TOOL_RECOMP "libps2recomp.so"
#define LC_TOOL_VURECOMP "libps2vurecomp.so"
#define LC_TOOL_GAME "libps2game.so"
#define LC_TOOL_ZIG "libzig.so"
#define LC_TOOL_ZIG_OLD "libzigold.so" /* for the older phones (lc_android_old_zig) */
#define LC_ZIG_LIB "zig-lib"           /* their libraries, in assets/toolchain */
#define LC_ZIG_LIB_OLD "zig-lib-old"
#else
#define LC_TOOL_RECOMP "ps2-recomp" LC_EXE
#define LC_TOOL_VURECOMP "ps2-vurecomp" LC_EXE
#define LC_TOOL_GAME "ps2-game" LC_EXE
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LC_PATH 1024
#define LC_MAX_ARGS 40

/* Boot executable named by SYSTEM.CNF ("BOOT2 = cdrom0:\SLPS_251.74;1"):
 * writes "SLPS_251.74" to out. 1 if found. */
int lc_boot_name(const char* cnf, size_t cnf_size, char* out, size_t out_size);

/* What a build depends on; the build is reused only if all are equal. */
typedef struct LcStamp {
    char version[64];        /* engine version the launcher was built from */
    char iso[LC_PATH];
    uint64_t iso_size;
    int64_t iso_mtime;
    uint64_t tools_size;     /* sum of the sizes of ps2-recomp, ps2-vurecomp, ps2-game */
    int64_t tools_mtime;     /* latest of their modification times */
    char compiler[LC_PATH];  /* compiler command used */
    char cpu[64];            /* host processor (DEC-090: the module is built for it, -march=native) */
} LcStamp;
/* "key=value" lines. */
void lc_stamp_write(const LcStamp* s, char* out, size_t out_size);
/* 1 if every key was read. */
int lc_stamp_read(LcStamp* s, const char* text);
int lc_stamp_equal(const LcStamp* a, const LcStamp* b);
/* Name of the host processor (x86: CPUID brand string, vendor and
 * feature bits; elsewhere the architecture name), for the build stamp. */
void lc_host_cpu(char* out, size_t out_size);

/* Compilations at once from the memory (memory audit of 2026-12-12, Ryzen 3
 * 5300U / 8 GB): one `zig cc -O2` of a generated unit peaks at ~440 MiB of
 * physical memory (~660 MiB committed); 3 at once took 800 MiB together (the
 * peaks do not coincide). Before, the job count only followed the processor
 * (7 on 4 cores / 8 threads): about 2 to 3 GiB, the drop from 2.4 GB to
 * 500 MB of available memory the user saw. LC_RAM_RESERVE_MIB stays free for
 * the system and the other programs. */
#define LC_COMPILE_JOB_MIB 450u
#define LC_RAM_RESERVE_MIB 768u
/* Physical memory available to programs now, MiB (Windows AvailPhys,
 * Linux / Android MemAvailable); 0 if unknown. */
uint64_t lc_ram_avail_mib(void);
/* Jobs that fit: floor((avail - reserve) / per_job), between 1 and cpu_jobs;
 * avail_mib 0 (unknown) or per_job_mib 0: cpu_jobs. Pure (tests). */
int lc_jobs_for_memory(int cpu_jobs, uint64_t avail_mib, uint64_t per_job_mib, uint64_t reserve_mib);
/* DEC-206: the APK holds two Zig. The current one (0.14) reads every file's
 * state with statx(): it needs a recent Linux kernel, and Android 11, which
 * lets the apps use it. 1: this phone needs the older one (0.13), which runs
 * everywhere. kernel: uname's release ("4.4.177-22723052"), unreadable: 1.
 * lc_android_old_zig_here: this machine, sdk = ro.build.version.sdk. */
int lc_android_old_zig(const char* kernel, int sdk);
int lc_android_old_zig_here(void);
/* 1 if one more job may start now: nothing runs yet, or the memory is
 * unknown, or avail >= reserve + per_job. Pure (tests). */
int lc_memory_allows_job(int running, uint64_t avail_mib, uint64_t per_job_mib, uint64_t reserve_mib);

/* Launcher settings (launcher.ini): last ISO and last folder of the picker;
 * gamepad of player 1 (DEC-072: SDL GUID and name, empty = the last one used). */
typedef struct LcSettings {
    char iso[LC_PATH];
    char folder[LC_PATH];
    char pad[64];
    char pad_name[128];
    char pack[256];          /* DEC-073: texture pack (file name in <data>/mods); since DEC-101 read once
                              * to switch that pack on in mods.ini, then emptied */
    int export_textures;     /* DEC-073: write the game's textures to <data>/textures (to make packs) */
} LcSettings;
/* DEC-101: the HD textures of DEC-096 (upscale=, upscale_style=) are no
 * longer a launcher setting (made as mods by dbz-studio): old lines ignored */
void lc_settings_write(const LcSettings* s, char* out, size_t out_size);
void lc_settings_read(LcSettings* s, const char* text);

/* display.ini (DEC-062) lines "key = value": value of key (first line, no
 * comment) into out; 0 if absent. lc_ini_set writes text with that line
 * replaced, or added at the end; 0 if out is too small. */
int lc_ini_get(const char* text, const char* key, char* out, size_t out_size);
int lc_ini_set(const char* text, const char* key, const char* value, char* out, size_t out_size);

/* "entry": "00100008" from ps2-recomp's report. 1 if found (8 hex digits). */
int lc_report_entry(const char* json, char* out9);

/* DEC-174: what the last game drew with, from the line "runner: status" of
 * its journal (the last one of the text). */
enum {
    LC_RUN_OK = 0,
    LC_RUN_SOFTWARE, /* no graphics card used: drawn by the processor, slow */
    LC_RUN_FALLBACK, /* another renderer than the one the player chose */
};
typedef struct LcRunStatus {
    char renderer[16]; /* shown name: "Vulkan", "OpenGL", "Direct3D 11", "processeur" */
    char asked[16];    /* the same for the renderer chosen, "" for auto */
    char profile[16];  /* "modeste", "moyen", "performant" */
    char device[128];  /* "" if none */
    int warning;       /* LC_RUN_* */
} LcRunStatus;
/* 1 if the journal has the line (else *s is empty). */
int lc_run_status(const char* log, LcRunStatus* s);

/* Compiler command: the bundled Zig ("zig cc") if zig_path is non-empty,
 * else cc_env (the CC variable) if set, else "cc". Fills prefix[] (pointers
 * into the given strings or literals) and returns its length (1 or 2). */
int lc_compiler(const char* zig_path, const char* cc_env, const char* prefix[2]);

/* Arguments (NULL-terminated) to compile one generated C file to a
 * position-independent object, or to link the objects into the library.
 * The pointers refer to the given strings; storage holds the -I option. */
/* DEC-119: compile for a generic processor from now on (-march=native
 * failed); lc_generic_cpu: 1 once chosen */
void lc_use_generic_cpu(void);
int lc_generic_cpu(void);
int lc_compile_args(const char* const prefix[], int nprefix, const char* include_dir, const char* src, const char* obj,
                    char* storage, size_t storage_size, const char* argv[LC_MAX_ARGS]);
/* host_lib: import library of ps2-game.exe the game library links against
 * on Windows (a DLL cannot leave the runtime symbols unresolved); NULL on
 * Linux, where they are resolved by ps2-game when it loads the library. */
int lc_link_args(const char* const prefix[], int nprefix, const char* const objs[], int nobjs, const char* host_lib,
                 const char* out, const char* argv[], int max_args);

/* Picker entries: folders first, then .iso files (any case), each group
 * sorted by name without case; hidden names (starting with '.') left out. */
typedef struct LcEntry {
    char name[256];
    int is_dir;
} LcEntry;
int lc_entry_wanted(const char* name, int is_dir);
/* the same for files ending in "." + ext (lower case, any case in name) */
int lc_entry_wanted_ext(const char* name, int is_dir, const char* ext);
/* DEC-073 / DEC-085: textures in a pack .zip held in memory ("<16 hex
 * digits>.png" or "<16 hex digits>_<words>.png" in any folder, and lines of
 * a textures.txt at the root); -1 if it is not a readable .zip. */
int lc_pack_textures(const uint8_t* data, size_t size);
/* DEC-104: the same for a .zip on disk (only its directory is read);
 * has_manifest (may be NULL) set to 1 if it has a mod.json at its root. */
int lc_pack_textures_file(const char* path, int* has_manifest);
/* File name a chosen pack is copied under in <data>/mods: the last part of
 * path, ending in .zip, without characters Windows refuses. 0 if unusable. */
int lc_pack_file_name(const char* path, char* out, size_t out_size);
void lc_entries_sort(LcEntry* e, int n);
/* Parent folder of path ("/a/b" -> "/a", "/a" -> "/", "C:/a" -> "C:/"); in
 * place. Paths use '/' (on Windows, lc_slashes first). */
void lc_parent(char* path);
/* 1 for "/" or a drive root ("C:/", "C:") */
int lc_is_root(const char* path);
/* '\\' -> '/' in place (Windows paths; Win32 accepts both separators) */
void lc_slashes(char* path);
/* dir + "/" + name, without doubling the separator. 0 if it does not fit. */
int lc_join(char* out, size_t out_size, const char* dir, const char* name);

#ifdef __cplusplus
}
#endif
#endif
