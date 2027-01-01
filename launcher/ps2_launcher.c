/* FR : Lanceur : choix de l'ISO, recompilation sur la machine, lancement, onglets Manette et Mods. */
/* Launcher (DEC-063): asks for the user's ISO, recompiles the game on this
 * machine, then starts it. Made for the Steam Deck (gamepad only, 1280x800,
 * no compiler installed) and usable on any Linux PC.
 *
 *   ps2-launcher                 window: choose the ISO, build, play
 *   ps2-launcher --iso FILE      same, with this ISO already chosen
 *   ps2-launcher --build FILE    no window: build only (progress on stdout)
 *   ps2-launcher --check-toolchain
 *                                no window: compiles a one-function library
 *                                with the chosen compiler and loads it in
 *                                ps2-game (package self-test)
 *
 * Steps of a build, in <data>/build-new (moved to <data>/game when it is
 * complete, so an interrupted build never leaves a half library in use):
 *   1. ps2-recomp and ps2-vurecomp read the executable from the ISO and write
 *      the game as C, split in parts (--split);
 *   2. the parts are compiled in parallel (one job per logical CPU) by the
 *      bundled Zig (toolchain/zig/zig cc) or else $CC / cc;
 *   3. the objects are linked into game.so, which ps2-game --check-lib loads
 *      once (every symbol resolved) before the build is accepted.
 * The build is reused while the ISO (path, size, date), the engine version,
 * the tools and the compiler stay the same (build.stamp).
 *
 * <data> is SDL's per-user folder (~/.local/share/dbz-budokai-recomp/, DEC-092):
 * launcher.ini, display.ini (DEC-062), save/card0.ps2 (DEC-061), the build,
 * build.log and game.log. Nothing of the ISO is copied there except what the
 * recompilers derive from it; the ISO itself is only read.
 *
 * Nothing here executes PS2 code: the game runs in ps2-game, natively
 * (DEC-001). */
/* DEC-111: kill() and the rest of POSIX for the posix_spawn processes */
#if (defined(__ANDROID__) || defined(PS2_LAUNCHER_SPAWN)) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "launcher_core.h"
#include "launcher_games.h"
#include "iso/ps2_disc.h"
#include "formats/ps2_zip.h"
#include "platform/ps2_mods_scan.h" /* mods (DEC-101) */
#include "platform/ps2_android_args.h" /* --env= arguments (DEC-118) */

#include <SDL3/SDL.h>
/* DEC-111: SDL3 has no process support on Android (SDL_CreateProcess
 * answers "That operation is not supported"): the launcher starts its
 * programs with posix_spawn there (bionic, API 28+). PS2_LAUNCHER_SPAWN
 * selects the same code on Linux, for tests. */
#if defined(__ANDROID__) && !defined(PS2_LAUNCHER_SPAWN)
#define PS2_LAUNCHER_SPAWN 1
#endif
#ifdef PS2_LAUNCHER_SPAWN
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__ANDROID__)
#include <SDL3/SDL_main.h> /* main is the library's SDL_main, run by LauncherActivity (DEC-109) */
#include <dlfcn.h>
#include <jni.h>
#include <android/log.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> /* GetACP: the UTF-8 manifest (DEC-068) */
#else
#include <unistd.h> /* link: a mod added without a second copy (DEC-104) */
#endif

#ifndef PS2_VERSION
#define PS2_VERSION "dev"
#endif
#ifndef PS2_SOURCE_DIR
#define PS2_SOURCE_DIR ""
#endif

#define TITLE "Dragon Ball Z Budokai"
#define MODULE_PARTS 8
#define VU_PARTS 6
#define MAX_UNITS (MODULE_PARTS + VU_PARTS)
#define MAX_JOBS 16

/* ---------------------------------------------------------------- paths -- */

typedef struct Paths {
    char base[LC_PATH];    /* folder of the launcher executable */
    char tools[LC_PATH];   /* ps2-recomp, ps2-vurecomp, ps2-game */
    char include[LC_PATH]; /* engine headers the generated C includes */
    char zig[LC_PATH];     /* bundled Zig, or empty */
    char zig_lib[LC_PATH]; /* Android: Zig's library folder (ZIG_LIB_DIR); empty elsewhere */
    char host_lib[LC_PATH]; /* Windows: import library of ps2-game.exe; empty elsewhere */
    char data[LC_PATH];    /* per-user data */
} Paths;

static int is_file(const char* p) {
    SDL_PathInfo i;
    return SDL_GetPathInfo(p, &i) && i.type == SDL_PATHTYPE_FILE;
}
static int is_dir(const char* p) {
    SDL_PathInfo i;
    return SDL_GetPathInfo(p, &i) && i.type == SDL_PATHTYPE_DIRECTORY;
}

/* one separator style ('/', Win32 accepts it), no trailing one except at a root */
static void strip_slash(char* p) {
#ifdef _WIN32
    lc_slashes(p);
#endif
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/' && !lc_is_root(p)) p[--n] = 0;
}

/* DEC-092: copies dir/name from the old data folder when the new one does
 * not have it (files, folders up to depth levels). Never overwrites, never
 * removes: the old folder stays as it was. */
static void copy_tree(const char* from, const char* to, int depth);
static SDL_EnumerationResult copy_cb(void* u, const char* dirname, const char* fname) {
    const char* const* ft = (const char* const*)u;
    char a[LC_PATH], b[LC_PATH];
    (void)dirname;
    lc_join(a, sizeof a, ft[0], fname);
    lc_join(b, sizeof b, ft[1], fname);
    copy_tree(a, b, (int)(intptr_t)ft[2]);
    return SDL_ENUM_CONTINUE;
}
static void copy_tree(const char* from, const char* to, int depth) {
    SDL_PathInfo i, o;
    if (!SDL_GetPathInfo(from, &i) || SDL_GetPathInfo(to, &o)) return; /* missing source, or already there */
    if (i.type == SDL_PATHTYPE_FILE) {
        if (!SDL_CopyFile(from, to)) fprintf(stderr, "copie impossible: %s -> %s (%s)\n", from, to, SDL_GetError());
    } else if (i.type == SDL_PATHTYPE_DIRECTORY && depth > 0 && SDL_CreateDirectory(to)) {
        const char* ft[3] = {from, to, (const char*)(intptr_t)(depth - 1)};
        SDL_EnumerateDirectory(from, copy_cb, (void*)ft);
    }
}
static void migrate_data(const char* data) {
    /* old folder: <same parent>/ps2-native/dbz-budokai (until v0.0.52) */
    char parent[LC_PATH], old[LC_PATH], t[LC_PATH];
    snprintf(parent, sizeof parent, "%s", data);
    char* s = strrchr(parent, '/');
    if (!s || s == parent) return;
    *s = 0;
    lc_join(t, sizeof t, parent, "ps2-native");
    lc_join(old, sizeof old, t, "dbz-budokai");
    if (!is_dir(old)) return;
    /* the player's own files; game/ is rebuilt, the logs are of no use */
    static const char* const keep[] = {"save", "launcher.ini", "display.ini", "mods", "gamecontrollerdb.txt"};
    for (size_t k = 0; k < sizeof keep / sizeof keep[0]; ++k) {
        char a[LC_PATH], b[LC_PATH];
        lc_join(a, sizeof a, old, keep[k]);
        lc_join(b, sizeof b, data, keep[k]);
        copy_tree(a, b, 4);
    }
}

/* first folder of the ISO / mod picker */
static const char* home_folder(void) {
#if defined(__ANDROID__)
    const char* s = getenv("PS2_ANDROID_STORAGE"); /* shared storage, set by LauncherActivity */
    return s && *s ? s : "/storage/emulated/0";
#else
    return SDL_GetUserFolder(SDL_FOLDER_HOME);
#endif
}

#if defined(__ANDROID__)
static char* load_text(const char* path);
static int save_text(const char* path, const char* text);

/* removes a folder this launcher made, with what it holds (depth levels) */
static void remove_tree(const char* dir, int depth);
static SDL_EnumerationResult rmt_cb(void* u, const char* dirname, const char* fname) {
    char p[LC_PATH];
    snprintf(p, sizeof p, "%s%s", dirname, fname);
    remove_tree(p, (int)(intptr_t)u);
    return SDL_ENUM_CONTINUE;
}
static void remove_tree(const char* path, int depth) {
    SDL_PathInfo i;
    if (!SDL_GetPathInfo(path, &i)) return;
    if (i.type == SDL_PATHTYPE_DIRECTORY && depth > 0) SDL_EnumerateDirectory(path, rmt_cb, (void*)(intptr_t)(depth - 1));
    SDL_RemovePath(path);
}

/* DEC-109: the engine headers and Zig's library travel in the APK
 * (assets/toolchain/...): copied to <data>/toolchain once per APK (its size
 * and date in toolchain/.stamp). Names are checked (ps2_zip_safe_name). */
static int extract_toolchain(const char* apk, const char* dir, char* err, size_t err_size) {
    static const char prefix[] = "assets/toolchain/";
    const char* unused = lc_android_old_zig_here() ? LC_ZIG_LIB "/" : LC_ZIG_LIB_OLD "/"; /* the other Zig's library */
    SDL_PathInfo ai;
    if (!SDL_GetPathInfo(apk, &ai)) { snprintf(err, err_size, "APK introuvable: %s", apk); return 0; }
    char want[160], sf[LC_PATH];
    snprintf(want, sizeof want, "%s %llu %lld %s\n", PS2_VERSION, (unsigned long long)ai.size, (long long)ai.modify_time, unused);
    lc_join(sf, sizeof sf, dir, ".stamp");
    char* have = load_text(sf);
    int same = have && strcmp(have, want) == 0;
    SDL_free(have);
    if (same) return 1;
    remove_tree(dir, 16);
    Ps2Zip z;
    if (!ps2_zip_open_file(&z, apk)) { snprintf(err, err_size, "APK illisible: %s", apk); return 0; }
    int ok = SDL_CreateDirectory(dir), files = 0;
    for (uint32_t i = 0; ok && i < z.count; ++i) {
        const Ps2ZipEntry* e = &z.entries[i];
        if (strncmp(e->name, prefix, sizeof prefix - 1) != 0 || e->is_dir) continue;
        const char* rel = e->name + sizeof prefix - 1;
        if (strncmp(rel, unused, strlen(unused)) == 0) continue;
        char out[LC_PATH], parent[LC_PATH];
        if (!ps2_zip_safe_name(rel) || !lc_join(out, sizeof out, dir, rel)) { ok = 0; break; }
        snprintf(parent, sizeof parent, "%s", out);
        lc_parent(parent);
        uint8_t* data = ps2_zip_extract(&z, i, (size_t)64 << 20);
        ok = data && SDL_CreateDirectory(parent) && SDL_SaveFile(out, data, e->size);
        free(data);
        if (!ok) snprintf(err, err_size, "extraction de %s impossible", rel);
        ++files;
    }
    ps2_zip_close(&z);
    if (ok && files == 0) { snprintf(err, err_size, "pas de chaine de compilation dans l'APK"); ok = 0; }
    if (ok && !save_text(sf, want)) { snprintf(err, err_size, "ecriture de %s impossible", sf); ok = 0; }
    return ok;
}
#endif

static int find_paths(Paths* p, char* err, size_t err_size) {
    memset(p, 0, sizeof *p);
#if defined(__ANDROID__)
    /* DEC-109: folders given by LauncherActivity before SDL starts */
    const char* libdir = getenv("PS2_ANDROID_LIBDIR");
    const char* apk = getenv("PS2_ANDROID_APK");
    if (!libdir || !*libdir || !apk || !*apk) { snprintf(err, err_size, "dossiers de l'application inconnus"); return 0; }
    snprintf(p->tools, sizeof p->tools, "%s", libdir);
    strip_slash(p->tools);
    snprintf(p->base, sizeof p->base, "%s", p->tools);
    static const char* const need[] = {LC_TOOL_RECOMP, LC_TOOL_VURECOMP, LC_TOOL_GAME, LC_TOOL_ZIG, LC_TOOL_ZIG_OLD};
    char t[LC_PATH];
    for (int i = 0; i < 5; ++i) {
        lc_join(t, sizeof t, p->tools, need[i]);
        if (!is_file(t)) { snprintf(err, err_size, "outil manquant: %s", t); return 0; }
    }
    lc_join(p->host_lib, sizeof p->host_lib, p->tools, LC_TOOL_GAME); /* game.so needs libps2game.so by name */
    lc_join(p->zig, sizeof p->zig, p->tools, lc_android_old_zig_here() ? LC_TOOL_ZIG_OLD : LC_TOOL_ZIG); /* DEC-206 */
    char* d = SDL_GetPrefPath("", "dbz-budokai-recomp"); /* the app's own storage: game.so may be loaded from it */
    if (!d) { snprintf(err, err_size, "dossier de donnees: %s", SDL_GetError()); return 0; }
    snprintf(p->data, sizeof p->data, "%s", d);
    SDL_free(d);
    strip_slash(p->data);
    char tc[LC_PATH];
    lc_join(tc, sizeof tc, p->data, "toolchain");
    if (!extract_toolchain(apk, tc, err, err_size)) return 0;
    lc_join(p->include, sizeof p->include, tc, "include");
    lc_join(p->zig_lib, sizeof p->zig_lib, tc, lc_android_old_zig_here() ? LC_ZIG_LIB_OLD : LC_ZIG_LIB);
    lc_join(t, sizeof t, p->include, "runtime/ps2_runtime.h");
    if (!is_file(t)) { snprintf(err, err_size, "en-tetes du moteur introuvables: %s", p->include); return 0; }
    return 1;
#else
    const char* b = SDL_GetBasePath();
    if (!b) { snprintf(err, err_size, "dossier du lanceur introuvable: %s", SDL_GetError()); return 0; }
    snprintf(p->base, sizeof p->base, "%s", b);
    strip_slash(p->base);
    char t[LC_PATH];
    /* package layout: bin/ next to the launcher; build tree: same folder */
    lc_join(p->tools, sizeof p->tools, p->base, "bin");
    lc_join(t, sizeof t, p->tools, LC_TOOL_GAME);
    if (!is_file(t)) snprintf(p->tools, sizeof p->tools, "%s", p->base);
    const char* et = getenv("PS2_LAUNCHER_TOOLS");
    if (et && *et) snprintf(p->tools, sizeof p->tools, "%s", et);
    static const char* const need[] = {LC_TOOL_RECOMP, LC_TOOL_VURECOMP, LC_TOOL_GAME};
    for (int i = 0; i < 3; ++i) {
        lc_join(t, sizeof t, p->tools, need[i]);
        if (!is_file(t)) { snprintf(err, err_size, "outil manquant: %s", t); return 0; }
    }
    lc_join(p->include, sizeof p->include, p->base, "include");
    if (!is_dir(p->include)) lc_join(p->include, sizeof p->include, PS2_SOURCE_DIR, "engine");
    lc_join(t, sizeof t, p->include, "runtime/ps2_runtime.h");
    if (!is_file(t)) { snprintf(err, err_size, "en-tetes du moteur introuvables: %s", p->include); return 0; }
#ifdef _WIN32
    lc_join(p->host_lib, sizeof p->host_lib, p->tools, LC_HOST_IMPLIB);
    if (!is_file(p->host_lib)) { snprintf(err, err_size, "bibliotheque d'import manquante: %s", p->host_lib); return 0; }
#endif
    lc_join(p->zig, sizeof p->zig, p->base, "toolchain/zig/zig" LC_EXE);
    if (!is_file(p->zig)) p->zig[0] = 0;
    /* DEC-092: ~/.local/share/dbz-budokai-recomp (Linux, Steam Deck),
     * %APPDATA%\dbz-budokai-recomp (Windows); empty organisation = no
     * intermediate folder */
    const char* td = getenv("PS2_LAUNCHER_DATA"); /* tests: another data folder, the player's is not touched */
    if (td && *td) {
        snprintf(p->data, sizeof p->data, "%s", td);
        strip_slash(p->data);
        if (!SDL_CreateDirectory(p->data)) { snprintf(err, err_size, "dossier de donnees: %s", SDL_GetError()); return 0; }
        return 1;
    }
    char* d = SDL_GetPrefPath("", "dbz-budokai-recomp");
    if (!d) { snprintf(err, err_size, "dossier de donnees: %s", SDL_GetError()); return 0; }
    snprintf(p->data, sizeof p->data, "%s", d);
    SDL_free(d);
    strip_slash(p->data);
    migrate_data(p->data);
    return 1;
#endif
}

static void data_path(const Paths* p, char* out, size_t n, const char* name) { lc_join(out, n, p->data, name); }

static char* load_text(const char* path) {
    size_t n = 0;
    char* t = (char*)SDL_LoadFile(path, &n); /* SDL adds a terminating zero */
    return t;
}

static int save_text(const char* path, const char* text) { return SDL_SaveFile(path, text, strlen(text)) ? 1 : 0; }

#if defined(__ANDROID__) || defined(PS2_LAUNCHER_LOG_EXPORT)
/* DEC-113: build.log and game.log are in the app's private folder, out of
 * reach on a phone without a computer. A copy goes to the shared storage,
 * Download/DBZ-Budokai/ (build-log.txt, game-log.txt: a file manager opens
 * them), whenever the original changed; at most every 2 s, while the
 * launcher runs (it is paused while the game plays: copied on return).
 * PS2_LAUNCHER_LOG_EXPORT: the same on a PC, for tests (under $HOME).
 * FR : copie des journaux dans Download/DBZ-Budokai, lisibles sur le téléphone. */
static void export_logs(const Paths* p) {
    static Uint64 last;
    static Sint64 seen[2];
    Uint64 now = SDL_GetTicks();
    if (last && now - last < 2000) return;
    last = now;
    static const char* const from[2] = {"build.log", "game.log"};
    static const char* const to[2] = {"build-log.txt", "game-log.txt"};
    char dir[LC_PATH], dl[LC_PATH];
    lc_join(dl, sizeof dl, home_folder(), "Download");
    lc_join(dir, sizeof dir, dl, "DBZ-Budokai");
    for (int i = 0; i < 2; ++i) {
        char src[LC_PATH], dst[LC_PATH];
        data_path(p, src, sizeof src, from[i]);
        SDL_PathInfo in;
        if (!SDL_GetPathInfo(src, &in) || in.type != SDL_PATHTYPE_FILE) continue;
        Sint64 key = in.modify_time ^ (Sint64)in.size;
        if (key == seen[i]) continue;
        size_t n = 0;
        void* data = SDL_LoadFile(src, &n);
        if (!data) continue;
        lc_join(dst, sizeof dst, dir, to[i]);
        if (SDL_CreateDirectory(dir) && SDL_SaveFile(dst, data, n)) seen[i] = key; /* else tried again later */
        SDL_free(data);
    }
}
#endif

/* removes a folder this launcher created (only files and one level of it) */
static SDL_EnumerationResult rm_cb(void* u, const char* dirname, const char* fname) {
    (void)u;
    char p[LC_PATH];
    snprintf(p, sizeof p, "%s%s", dirname, fname);
    SDL_RemovePath(p);
    return SDL_ENUM_CONTINUE;
}
static void remove_build_dir(const char* dir) {
    if (!is_dir(dir)) return;
    SDL_EnumerateDirectory(dir, rm_cb, NULL);
    SDL_RemovePath(dir);
}

/* ------------------------------------------------------------ processes -- */

typedef struct Proc {
#ifdef PS2_LAUNCHER_SPAWN
    void* p;   /* non-NULL while running (points at the Proc itself) */
    pid_t pid;
    int fd;    /* read end of the output pipe, -1 if none */
#else
    SDL_Process* p;
#endif
    char label[96];
    char last[160]; /* last output line */
    size_t last_len;
} Proc;

static SDL_IOStream* g_log; /* build.log or game.log */

static void proc_note(Proc* pr, const char* const argv[]) {
    if (g_log) {
        char line[2048];
        int n = snprintf(line, sizeof line, "+");
        for (int i = 0; argv[i] && n < (int)sizeof line - 2; ++i) n += snprintf(line + n, sizeof line - (size_t)n, " %s", argv[i]);
        SDL_WriteIO(g_log, line, strlen(line));
        SDL_WriteIO(g_log, "\n", 1);
    }
    (void)pr;
}

/* output bytes to the log; keeps the last line */
static void proc_output(Proc* pr, const char* buf, size_t n) {
    if (g_log) SDL_WriteIO(g_log, buf, n);
    for (size_t i = 0; i < n; ++i) {
        if (buf[i] == '\n') { pr->last_len = 0; continue; } /* the line stays shown until the next one starts */
        if (pr->last_len == 0) pr->last[0] = 0;
        if (pr->last_len + 1 < sizeof pr->last) { pr->last[pr->last_len++] = buf[i]; pr->last[pr->last_len] = 0; }
    }
}

#ifdef PS2_LAUNCHER_SPAWN
static int proc_start(Proc* pr, const char* const argv[], SDL_Environment* env, const char* label, int to_log) {
    memset(pr, 0, sizeof *pr);
    pr->fd = -1;
    snprintf(pr->label, sizeof pr->label, "%s", label);
    proc_note(pr, argv);
    int pipes[2] = {-1, -1};
    if (to_log && pipe(pipes) != 0) {
        snprintf(pr->last, sizeof pr->last, "%s: pipe: %s", argv[0], strerror(errno));
        return 0;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    if (to_log) {
        posix_spawn_file_actions_adddup2(&fa, pipes[1], 1);
        posix_spawn_file_actions_adddup2(&fa, pipes[1], 2);
        posix_spawn_file_actions_addclose(&fa, pipes[0]);
        posix_spawn_file_actions_addclose(&fa, pipes[1]);
    }
    char** envp = env ? SDL_GetEnvironmentVariables(env) : NULL;
    extern char** environ;
    /* a bare name ("cc") is looked up in PATH, as SDL_CreateProcess does */
    int rc = (strchr(argv[0], '/') ? posix_spawn : posix_spawnp)(&pr->pid, argv[0], &fa, NULL, (char* const*)argv,
                                                                  envp ? envp : environ);
    posix_spawn_file_actions_destroy(&fa);
    SDL_free(envp);
    if (to_log) close(pipes[1]);
    if (rc != 0) {
        if (to_log) close(pipes[0]);
        snprintf(pr->last, sizeof pr->last, "%s: %s", argv[0], strerror(rc));
        return 0;
    }
    if (to_log) {
        pr->fd = pipes[0];
        fcntl(pr->fd, F_SETFL, fcntl(pr->fd, F_GETFL) | O_NONBLOCK);
        fcntl(pr->fd, F_SETFD, FD_CLOEXEC); /* not inherited by the next program */
    }
    pr->p = pr;
    return 1;
}

static void proc_pump(Proc* pr) {
    if (!pr->p || pr->fd < 0) return;
    char buf[4096];
    for (;;) {
        ssize_t n = read(pr->fd, buf, sizeof buf);
        if (n > 0) { proc_output(pr, buf, (size_t)n); continue; }
        if (n < 0 && errno == EINTR) continue;
        break; /* EAGAIN (nothing yet) or end */
    }
}

static void proc_close(Proc* pr) {
    if (pr->fd >= 0) close(pr->fd);
    pr->fd = -1;
    pr->p = NULL;
}

static int proc_done(Proc* pr, int* code) {
    proc_pump(pr);
    int st = 0;
    pid_t r = waitpid(pr->pid, &st, WNOHANG);
    if (r == 0 || (r < 0 && errno == EINTR)) return 0;
    proc_pump(pr);
    *code = r < 0 ? -1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
    proc_close(pr);
    return 1;
}

static void proc_kill(Proc* pr) {
    if (!pr->p) return;
    kill(pr->pid, SIGKILL);
    int st;
    while (waitpid(pr->pid, &st, 0) < 0 && errno == EINTR) {}
    proc_close(pr);
}
#else
static int proc_start(Proc* pr, const char* const argv[], SDL_Environment* env, const char* label, int to_log) {
    memset(pr, 0, sizeof *pr);
    snprintf(pr->label, sizeof pr->label, "%s", label);
    proc_note(pr, argv);
    SDL_PropertiesID pp = SDL_CreateProperties();
    SDL_SetPointerProperty(pp, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)argv);
    if (env) SDL_SetPointerProperty(pp, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetNumberProperty(pp, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(pp, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, to_log ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_INHERITED);
    if (to_log) SDL_SetBooleanProperty(pp, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    pr->p = SDL_CreateProcessWithProperties(pp);
    SDL_DestroyProperties(pp);
    if (!pr->p) {
        snprintf(pr->last, sizeof pr->last, "%s: %s", argv[0], SDL_GetError());
        return 0;
    }
    return 1;
}

/* copies the available output to the log; keeps the last line */
static void proc_pump(Proc* pr) {
    SDL_IOStream* out = pr->p ? SDL_GetProcessOutput(pr->p) : NULL;
    if (!out) return;
    char buf[4096];
    for (;;) {
        size_t n = SDL_ReadIO(out, buf, sizeof buf);
        if (n == 0) break;
        proc_output(pr, buf, n);
    }
}

/* 1 when finished (exit code in *code) */
static int proc_done(Proc* pr, int* code) {
    proc_pump(pr);
    int c = 0;
    if (!SDL_WaitProcess(pr->p, false, &c)) return 0;
    proc_pump(pr);
    *code = c;
    SDL_DestroyProcess(pr->p);
    pr->p = NULL;
    return 1;
}

static void proc_kill(Proc* pr) {
    if (!pr->p) return;
    SDL_KillProcess(pr->p, true);
    int c;
    SDL_WaitProcess(pr->p, true, &c);
    SDL_DestroyProcess(pr->p);
    pr->p = NULL;
}
#endif

#if defined(__ANDROID__)
/* DEC-109: the check of a new game.so (ps2-game --check-lib elsewhere) in
 * this process: libps2game.so loaded, its SDL_main run with --check-lib,
 * which loads game.so (every symbol resolved) and returns at once. No game
 * code runs. Both libraries stay loaded (the game starts in another process). */
static int android_check_lib(const Paths* p, const char* so) {
    char host[LC_PATH];
    lc_join(host, sizeof host, p->tools, LC_TOOL_GAME);
    void* h = dlopen(host, RTLD_NOW);
    if (!h) { fprintf(stderr, "ps2-launcher: %s: %s\n", host, dlerror()); return 0; }
    int (*run)(int, char**) = (int (*)(int, char**))dlsym(h, "SDL_main");
    if (!run) { fprintf(stderr, "ps2-launcher: SDL_main absent de %s\n", host); return 0; }
    setenv("PS2_RUNNER_GAMELIB", so, 1);
    char a0[] = "ps2-game", a1[] = "--check-lib";
    char* av[] = {a0, a1, NULL};
    return run(2, av) == 0;
}

/* DEC-109: the game runs in GameActivity (process ":game"), started by
 * LauncherActivity.startGame(args, env): its arguments and the PS2_*
 * variables of env ("NAME=value"), set there before libps2game.so starts. */
static int android_start_game(const char* const* args, SDL_Environment* env, char* err, size_t err_size) {
    JNIEnv* j = (JNIEnv*)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    if (!j || !act) { snprintf(err, err_size, "activite Android introuvable: %s", SDL_GetError()); return 0; }
    jclass cls = (*j)->GetObjectClass(j, act);
    jmethodID m = (*j)->GetMethodID(j, cls, "startGame", "([Ljava/lang/String;[Ljava/lang/String;)V");
    jclass str = (*j)->FindClass(j, "java/lang/String");
    int ok = m && str;
    char** vars = SDL_GetEnvironmentVariables(env);
    jsize na = 0, nv = 0;
    while (args[na]) ++na;
    for (int i = 0; vars && vars[i]; ++i) nv += strncmp(vars[i], "PS2_", 4) == 0;
    jobjectArray ja = ok ? (*j)->NewObjectArray(j, na, str, NULL) : NULL;
    jobjectArray je = ok ? (*j)->NewObjectArray(j, nv, str, NULL) : NULL;
    ok = ja && je;
    for (jsize i = 0; ok && i < na; ++i) {
        jstring v = (*j)->NewStringUTF(j, args[i]);
        (*j)->SetObjectArrayElement(j, ja, i, v);
        (*j)->DeleteLocalRef(j, v);
    }
    for (int i = 0, k = 0; ok && vars && vars[i]; ++i) {
        if (strncmp(vars[i], "PS2_", 4) != 0) continue;
        jstring v = (*j)->NewStringUTF(j, vars[i]);
        (*j)->SetObjectArrayElement(j, je, k++, v);
        (*j)->DeleteLocalRef(j, v);
    }
    if (ok) (*j)->CallVoidMethod(j, act, m, ja, je);
    if ((*j)->ExceptionCheck(j)) { (*j)->ExceptionDescribe(j); (*j)->ExceptionClear(j); ok = 0; }
    if (!ok) snprintf(err, err_size, "LauncherActivity.startGame a echoue");
    SDL_free(vars);
    if (ja) (*j)->DeleteLocalRef(j, ja);
    if (je) (*j)->DeleteLocalRef(j, je);
    if (str) (*j)->DeleteLocalRef(j, str);
    (*j)->DeleteLocalRef(j, cls);
    (*j)->DeleteLocalRef(j, act);
    return ok;
}
#endif

/* ---------------------------------------------------------------- games -- */

/* DEC-176: which game of the list an ISO is; NULL + message in err if it is
 * not a PS2 disc or is not in the list */
static const LcGame* read_game(const char* iso, char* err, size_t err_size) {
    char e[256];
    Ps2Disc* d = ps2_disc_open(iso, e, sizeof e);
    if (!d) { snprintf(err, err_size, "ISO illisible: %s", e); return NULL; }
    uint32_t lsn = 0, size = 0;
    const LcGame* g = NULL;
    if (!ps2_disc_find(d, "/SYSTEM.CNF", &lsn, &size) || size == 0 || size > 16384) {
        snprintf(err, err_size, "pas de SYSTEM.CNF: ce n'est pas un disque PS2");
    } else {
        uint8_t buf[16384];
        uint32_t secs = (size + 2047u) / 2048u;
        char boot[64];
        if (!ps2_disc_read(d, lsn, secs, buf)) snprintf(err, err_size, "lecture de SYSTEM.CNF impossible");
        else if (!lc_boot_name((const char*)buf, size, boot, sizeof boot)) snprintf(err, err_size, "SYSTEM.CNF sans ligne BOOT2");
        else if (!(g = lc_game_by_boot(boot))) snprintf(err, err_size, "jeu %s inconnu : non pris en charge", boot);
    }
    ps2_disc_close(d);
    return g;
}

/* the same for the ISO of the settings, asked at each picture: read once */
static const LcGame* game_of(const char* iso) {
    static char last[LC_PATH];
    static const LcGame* g;
    char err[300];
    if (!iso[0]) return NULL;
    if (!g || strcmp(last, iso) != 0) {
        if (!is_file(iso)) return NULL;
        g = read_game(iso, err, sizeof err);
        snprintf(last, sizeof last, "%s", g ? iso : "");
    }
    return g;
}

/* the build of a game: <data>/game for the version that was the only one
 * before DEC-176 (nothing to rebuild), <data>/game-SLES-51233 for the others */
static void game_dir(const Paths* p, const LcGame* g, char* out, size_t n) {
    char d[64];
    snprintf(d, sizeof d, "%s%s", g && !g->legacy ? "game-" : "game", g && !g->legacy ? g->serial : "");
    data_path(p, out, n, d);
}

/* ---------------------------------------------------------------- build -- */

enum { B_IDLE, B_HASH, B_RECOMP, B_COMPILE, B_LINK, B_CHECK, B_DONE, B_FAILED };

typedef struct Build {
    int state;
    char iso[LC_PATH];
    char work[LC_PATH], final_dir[LC_PATH];
    const char* cc[2];
    int ncc;
    char cc_text[LC_PATH];
    SDL_Environment* env;
    Proc run[MAX_JOBS];
    int unit_of[MAX_JOBS]; /* compile unit of each running job, -1: other */
    int running;
    int jobs;
    char src[MAX_UNITS][LC_PATH], obj[MAX_UNITS][LC_PATH];
    int units, next_unit, units_done;
    Uint64 started;
    char error[512];
    char status[160];
    LcStamp stamp;
    /* DEC-177: the ISO's SHA-256, read by a thread */
    const LcGame* game;
    SDL_Thread* hasher;
    SDL_AtomicInt hash_stop, hash_end; /* hash_end: 1 read, 2 failed */
    SDL_AtomicInt hash_mib;
    char sha[65];
} Build;

static void tools_stamp(const Paths* p, LcStamp* s) {
    static const char* const t[] = {LC_TOOL_RECOMP, LC_TOOL_VURECOMP, LC_TOOL_GAME};
    for (int i = 0; i < 3; ++i) {
        char f[LC_PATH];
        SDL_PathInfo info;
        lc_join(f, sizeof f, p->tools, t[i]);
        if (SDL_GetPathInfo(f, &info)) {
            s->tools_size += info.size;
            if (info.modify_time > s->tools_mtime) s->tools_mtime = info.modify_time;
        }
    }
}

static void make_stamp(const Paths* p, const char* iso, const char* compiler, LcStamp* s) {
    memset(s, 0, sizeof *s);
    snprintf(s->version, sizeof s->version, "%s", PS2_VERSION);
    snprintf(s->iso, sizeof s->iso, "%s", iso);
    /* DEC-092: the bundled Zig is named relative to the package. An AppImage
     * is mounted at a new /tmp/.mount_XXXXXX path at each start: with the
     * full path the stamp never matched and the game was rebuilt every time */
    size_t bl = strlen(p->base);
    if (bl && strncmp(compiler, p->base, bl) == 0 && (compiler[bl] == '/' || compiler[bl] == '\\'))
        snprintf(s->compiler, sizeof s->compiler, "<paquet>%s", compiler + bl);
    else
        snprintf(s->compiler, sizeof s->compiler, "%s", compiler);
    lc_host_cpu(s->cpu, sizeof s->cpu);
    SDL_PathInfo info;
    if (SDL_GetPathInfo(iso, &info)) { s->iso_size = info.size; s->iso_mtime = info.modify_time; }
    tools_stamp(p, s);
}

static void compiler_of(const Paths* p, Build* b) {
    b->ncc = lc_compiler(p->zig, getenv("CC"), b->cc);
    snprintf(b->cc_text, sizeof b->cc_text, "%s%s%s", b->cc[0], b->ncc > 1 ? " " : "", b->ncc > 1 ? b->cc[1] : "");
}

/* 1 if <data>/game holds a build of this ISO with these tools */
static int build_is_current(const Paths* p, const char* iso) {
    Build tmp;
    compiler_of(p, &tmp);
    LcStamp want, have;
    make_stamp(p, iso, tmp.cc_text, &want);
    char f[LC_PATH];
    char dir[LC_PATH];
    game_dir(p, game_of(iso), dir, sizeof dir);
    lc_join(f, sizeof f, dir, "build.stamp");
    char* t = load_text(f);
    int ok = t && lc_stamp_read(&have, t) && lc_stamp_equal(&want, &have);
    SDL_free(t);
    lc_join(f, sizeof f, dir, LC_GAMELIB);
    return ok && is_file(f);
}

static void fail(Build* b, const char* fmt, const char* a, const char* c) {
    snprintf(b->error, sizeof b->error, fmt, a ? a : "", c ? c : "");
    b->state = B_FAILED;
    if (g_log) { SDL_WriteIO(g_log, b->error, strlen(b->error)); SDL_WriteIO(g_log, "\n", 1); }
}

static void stop_all(Build* b) {
    for (int i = 0; i < MAX_JOBS; ++i) proc_kill(&b->run[i]);
    if (b->hasher) {
        SDL_SetAtomicInt(&b->hash_stop, 1);
        SDL_WaitThread(b->hasher, NULL);
        b->hasher = NULL;
    }
    b->running = 0;
}

/* DEC-177: is this ISO one of the verified dumps? Its SHA-256 is read once
 * per file (path, size and date kept in iso-sha256.txt). */
static int hash_step(void* user, unsigned long long done) {
    Build* b = user;
    SDL_SetAtomicInt(&b->hash_mib, (int)(done >> 20));
    return !SDL_GetAtomicInt(&b->hash_stop);
}
static int SDLCALL hash_main(void* user) {
    Build* b = user;
    const int ok = lc_sha256_file(b->iso, b->sha, hash_step, b);
    SDL_SetAtomicInt(&b->hash_end, ok ? 1 : 2);
    return 0;
}
static void hash_line(const Build* b, char* out, size_t n) {
    snprintf(out, n, "%s|%llu|%lld|", b->iso, (unsigned long long)b->stamp.iso_size, (long long)b->stamp.iso_mtime);
}
static int hash_kept(const Paths* p, Build* b) {
    char f[LC_PATH], want[LC_PATH + 64];
    data_path(p, f, sizeof f, "iso-sha256.txt");
    hash_line(b, want, sizeof want);
    char* t = load_text(f);
    const size_t n = strlen(want);
    const int ok = t && strncmp(t, want, n) == 0 && strlen(t + n) >= 64;
    if (ok) snprintf(b->sha, sizeof b->sha, "%s", t + n);
    SDL_free(t);
    return ok;
}
/* 1 if the ISO may be translated; else the build stops with the reason */
static int hash_accepted(Build* b) {
    if (lc_game_dump_known(b->game, b->sha)) return 1;
    fail(b, "ISO refusee : son contenu n'est pas une copie verifiee de %s.%s", b->game ? b->game->serial : "?", "");
    snprintf(b->status, sizeof b->status, "SHA-256 %s", b->sha);
    return 0;
}

static void start_recomp(const Paths* p, Build* b);
static void build_start(const Paths* p, Build* b, const char* iso) {
    memset(b, 0, sizeof *b);
    b->game = game_of(iso);
    snprintf(b->iso, sizeof b->iso, "%s", iso);
    data_path(p, b->work, sizeof b->work, "build-new");
    game_dir(p, b->game, b->final_dir, sizeof b->final_dir);
    compiler_of(p, b);
    make_stamp(p, iso, b->cc_text, &b->stamp);
    b->started = SDL_GetTicks();
    int cores = SDL_GetNumLogicalCPUCores();
    b->jobs = cores < 1 ? 1 : cores > MAX_JOBS ? MAX_JOBS : cores;
    /* memory audit 2026-12-12: no more compilations than the free memory holds */
    b->jobs = lc_jobs_for_memory(b->jobs, lc_ram_avail_mib(), LC_COMPILE_JOB_MIB, LC_RAM_RESERVE_MIB);
    char lf[LC_PATH];
    data_path(p, lf, sizeof lf, "build.log");
    if (g_log) SDL_CloseIO(g_log);
    g_log = SDL_IOFromFile(lf, "w");
    remove_build_dir(b->work);
    if (!SDL_CreateDirectory(b->work)) { fail(b, "dossier %s: impossible a creer%s", b->work, ""); return; }
    b->env = SDL_CreateEnvironment(true);
    char zc[LC_PATH];
    data_path(p, zc, sizeof zc, "zig-cache");
    SDL_SetEnvironmentVariable(b->env, "ZIG_GLOBAL_CACHE_DIR", zc, true);
    SDL_SetEnvironmentVariable(b->env, "ZIG_LOCAL_CACHE_DIR", zc, true);
    if (p->zig_lib[0]) SDL_SetEnvironmentVariable(b->env, "ZIG_LIB_DIR", p->zig_lib, true); /* DEC-109 */
    if (hash_kept(p, b)) {
        if (hash_accepted(b)) start_recomp(p, b);
        return;
    }
    b->hasher = SDL_CreateThread(hash_main, "iso-sha256", b);
    if (!b->hasher) { fail(b, "verification de l'ISO impossible: %s%s", SDL_GetError(), ""); return; }
    b->state = B_HASH;
    snprintf(b->status, sizeof b->status, "Verification de l'ISO (empreinte SHA-256)...");
}

/* 1. both recompilers at once */
static void start_recomp(const Paths* p, Build* b) {
    static char recomp[LC_PATH], vurecomp[LC_PATH], out_m[LC_PATH], out_v[LC_PATH], img[LC_PATH], rep[LC_PATH], vrep[LC_PATH];
    static char sp_m[8], sp_v[8];
    lc_join(recomp, sizeof recomp, p->tools, LC_TOOL_RECOMP);
    lc_join(vurecomp, sizeof vurecomp, p->tools, LC_TOOL_VURECOMP);
    lc_join(out_m, sizeof out_m, b->work, "module.c");
    lc_join(out_v, sizeof out_v, b->work, "vu1.c");
    lc_join(img, sizeof img, b->work, "image.bin");
    lc_join(rep, sizeof rep, b->work, "recomp.json");
    lc_join(vrep, sizeof vrep, b->work, "vu1.json");
    snprintf(sp_m, sizeof sp_m, "%d", MODULE_PARTS);
    snprintf(sp_v, sizeof sp_v, "%d", VU_PARTS);
    const char* a1[] = {recomp, b->iso, "--select", "all", "--out", out_m, "--split", sp_m, "--image-out", img, "--report", rep, NULL};
    const char* a2[] = {vurecomp, b->iso, "--out", out_v, "--split", sp_v, "--report", vrep, NULL};
    for (int i = 0; i < MAX_JOBS; ++i) b->unit_of[i] = -1;
    if (!proc_start(&b->run[0], a1, b->env, "recompilation du code du jeu (EE)", 1) ||
        !proc_start(&b->run[1], a2, b->env, "recompilation des microprogrammes VU1", 1)) {
        fail(b, "%s%s", b->run[0].p ? b->run[1].last : b->run[0].last, "");
        stop_all(b);
        return;
    }
    b->running = 2;
    b->state = B_RECOMP;
    snprintf(b->status, sizeof b->status, "Recompilation statique du jeu...");
}

static int free_slot(Build* b) {
    for (int i = 0; i < MAX_JOBS; ++i)
        if (!b->run[i].p) return i;
    return -1;
}

static void start_units(const Paths* p, Build* b) {
    while (b->running < b->jobs && b->next_unit < b->units) {
        int s = free_slot(b);
        if (s < 0) return;
        if (!lc_memory_allows_job(b->running, lc_ram_avail_mib(), LC_COMPILE_JOB_MIB, LC_RAM_RESERVE_MIB)) return;
        int u = b->next_unit++;
        static char inc[MAX_JOBS][LC_PATH + 4];
        const char* argv[LC_MAX_ARGS];
        lc_compile_args(b->cc, b->ncc, p->include, b->src[u], b->obj[u], inc[s], sizeof inc[s], argv);
        if (!proc_start(&b->run[s], argv, b->env, "compilation", 1)) { fail(b, "%s%s", b->run[s].last, ""); stop_all(b); return; }
        b->unit_of[s] = u;
        ++b->running;
    }
}

static void build_tick(const Paths* p, Build* b) {
    if (b->state == B_IDLE || b->state == B_DONE || b->state == B_FAILED) return;
    for (int i = 0; i < MAX_JOBS; ++i) {
        Proc* pr = &b->run[i];
        int code;
        if (!pr->p || !proc_done(pr, &code)) continue;
        --b->running;
        if (code != 0 && b->state == B_COMPILE && !lc_generic_cpu()) {
            /* DEC-119: once, for every part again with a generic processor */
            fprintf(stderr, "ps2-launcher: compilation failed with -march=native (code %d), again for a generic processor\n", code);
            if (g_log) {
                static const char msg[] = "# -march=native a echoue : nouvel essai pour un processeur generique (DEC-119)\n";
                SDL_WriteIO(g_log, msg, sizeof msg - 1);
            }
            lc_use_generic_cpu();
            stop_all(b);
            b->running = 0;
            b->next_unit = 0;
            b->units_done = 0;
            for (int k = 0; k < MAX_JOBS; ++k) b->unit_of[k] = -1;
            b->state = B_COMPILE;
            start_units(p, b);
            return;
        }
        if (code != 0) {
            fail(b, "echec (%s): voir build.log%s", pr->label, "");
            snprintf(b->status, sizeof b->status, "%s", pr->last);
            stop_all(b);
            return;
        }
        if (b->state == B_COMPILE) ++b->units_done;
        b->unit_of[i] = -1;
    }
    if (b->state == B_HASH) {
        const int end = SDL_GetAtomicInt(&b->hash_end);
        if (!end) return;
        SDL_WaitThread(b->hasher, NULL);
        b->hasher = NULL;
        if (end != 1) { fail(b, "lecture complete de l'ISO impossible%s%s", "", ""); return; }
        char f[LC_PATH], l[LC_PATH + 160];
        data_path(p, f, sizeof f, "iso-sha256.txt");
        hash_line(b, l, sizeof l);
        snprintf(l + strlen(l), sizeof l - strlen(l), "%s\n", b->sha);
        save_text(f, l);
        if (hash_accepted(b)) start_recomp(p, b);
        return;
    }
    if (b->state == B_RECOMP && b->running == 0) {
        /* parts written by --split */
        b->units = 0;
        for (int k = 0; k < MODULE_PARTS + VU_PARTS; ++k) {
            char n[32];
            if (k < MODULE_PARTS) snprintf(n, sizeof n, "module.%d.c", k);
            else snprintf(n, sizeof n, "vu1.%d.c", k - MODULE_PARTS);
            lc_join(b->src[b->units], LC_PATH, b->work, n);
            snprintf(b->obj[b->units], LC_PATH, "%s.o", b->src[b->units]);
            if (!is_file(b->src[b->units])) { fail(b, "fichier attendu absent: %s%s", b->src[b->units], ""); return; }
            ++b->units;
        }
        b->state = B_COMPILE;
        snprintf(b->status, sizeof b->status, "Compilation native (%s, %d taches)...", b->cc_text, b->jobs);
    }
    if (b->state == B_COMPILE) {
        start_units(p, b);
        if (b->state == B_FAILED) return;
        if (b->units_done == b->units && b->running == 0) {
            static char so[LC_PATH];
            const char* objs[MAX_UNITS];
            for (int u = 0; u < b->units; ++u) objs[u] = b->obj[u];
            lc_join(so, sizeof so, b->work, LC_GAMELIB);
            const char* argv[LC_MAX_ARGS];
            lc_link_args(b->cc, b->ncc, objs, b->units, p->host_lib[0] ? p->host_lib : NULL, so, argv, LC_MAX_ARGS);
            if (!proc_start(&b->run[0], argv, b->env, "edition de liens", 1)) { fail(b, "%s%s", b->run[0].last, ""); return; }
            b->running = 1;
            b->state = B_LINK;
            snprintf(b->status, sizeof b->status, "Edition de liens de " LC_GAMELIB "...");
        }
    } else if (b->state == B_LINK && b->running == 0) {
        static char game[LC_PATH], so[LC_PATH];
        lc_join(game, sizeof game, p->tools, LC_TOOL_GAME);
        lc_join(so, sizeof so, b->work, LC_GAMELIB);
#if defined(__ANDROID__)
        (void)game;
        if (!android_check_lib(p, so)) { fail(b, "verification de %s: symboles manquants%s", so, ""); return; }
#else
        SDL_SetEnvironmentVariable(b->env, "PS2_RUNNER_GAMELIB", so, true);
        const char* argv[] = {game, "--check-lib", NULL};
        if (!proc_start(&b->run[0], argv, b->env, "verification de " LC_GAMELIB, 1)) { fail(b, "%s%s", b->run[0].last, ""); return; }
        b->running = 1;
#endif
        b->state = B_CHECK;
        snprintf(b->status, sizeof b->status, "Verification de la bibliotheque...");
    } else if (b->state == B_CHECK && b->running == 0) {
        /* keep what the game needs, drop the C sources and objects */
        for (int u = 0; u < b->units; ++u) { SDL_RemovePath(b->src[u]); SDL_RemovePath(b->obj[u]); }
        char st[4096], f[LC_PATH];
        lc_stamp_write(&b->stamp, st, sizeof st);
        lc_join(f, sizeof f, b->work, "build.stamp");
        if (!save_text(f, st)) { fail(b, "ecriture de %s impossible%s", f, ""); return; }
        remove_build_dir(b->final_dir);
        if (!SDL_RenamePath(b->work, b->final_dir)) { fail(b, "renommage de %s impossible%s", b->work, ""); return; }
        b->state = B_DONE;
        snprintf(b->status, sizeof b->status, "Pret (%.0f s).", (double)(SDL_GetTicks() - b->started) / 1000.0);
        if (g_log) { SDL_WriteIO(g_log, b->status, strlen(b->status)); SDL_WriteIO(g_log, "\n", 1); }
    }
}

static void build_end(Build* b) {
    stop_all(b);
    if (b->env) SDL_DestroyEnvironment(b->env);
    b->env = NULL;
    if (g_log) SDL_CloseIO(g_log);
    g_log = NULL;
}

/* 0..1 */
static float build_progress(const Build* b) {
    switch (b->state) {
    case B_HASH: return b->stamp.iso_size ? 0.05f * (float)SDL_GetAtomicInt((SDL_AtomicInt*)&b->hash_mib) / (float)(b->stamp.iso_size / 1048576u + 1u) : 0.0f;
    case B_RECOMP: return 0.05f;
    case B_COMPILE: return 0.10f + 0.85f * (float)b->units_done / (float)(b->units ? b->units : 1);
    case B_LINK: return 0.96f;
    case B_CHECK: return 0.98f;
    case B_DONE: return 1.0f;
    default: return 0.0f;
    }
}

/* ------------------------------------------------------------- ISO check -- */

/* 1 if the ISO is a version this engine rebuilds; else a message in err */
static int check_iso(const char* iso, char* err, size_t err_size) {
    const LcGame* g = read_game(iso, err, err_size);
    if (!g) return 0;
    if (g->playable) return 1;
    snprintf(err, err_size, "%s (%s) reconnu, mais non pris en charge.", g->title, g->serial);
    return 0;
}
/* "Versions jouables : SLPS-25174, SLES-51233, ..."; (exp.): experimental */
static const char* playable_list(void) {
    static char l[300];
    snprintf(l, sizeof l, "Versions jouables :");
    int k = 0;
    for (size_t i = 0; i < lc_game_count(); ++i) {
        const LcGame* g = lc_game_at(i);
        if (g->playable) snprintf(l + strlen(l), sizeof l - strlen(l), "%s %s%s", k++ ? "," : "", g->serial, g->playable == 2 ? " (exp.)" : "");
    }
    return l;
}

/* ----------------------------------------------------------------- game -- */

/* display.ini with the launcher's first settings, if the game has none yet */
static void display_defaults(const char* disp) {
    if (is_file(disp)) return;
    /* Steam sets SteamDeck=1 in Game Mode: fullscreen at the panel size */
#if defined(__ANDROID__)
    /* DEC-109: the whole screen; DYNAMIC on (phones: the native size may be
     * more than the GPU draws at 60 frames/s) */
    save_text(disp, "window = 1280x720\nfullscreen = 1\nfilter = sharp\ninteger_scale = 0\ndynamic_scale = 0\n");
    return;
#endif
    const char* deck = getenv("SteamDeck");
    save_text(disp, deck && deck[0] == '1' ? "window = 1280x800\nfullscreen = 1\nfilter = sharp\ninteger_scale = 0\n"
                                           : "window = 1440x1080\nfullscreen = 0\nfilter = sharp\ninteger_scale = 0\n");
}

static int game_launch(const Paths* p, const LcSettings* set, Proc* game, char* err, size_t err_size) {
    const char* iso = set->iso;
    const char* set_pad = set->pad;
    const LcGame* g = game_of(iso);
    if (!g || !g->playable) { snprintf(err, err_size, "ISO non prise en charge: %s", iso); return 0; }
    char f[LC_PATH], gdir[LC_PATH];
    game_dir(p, g, gdir, sizeof gdir);
    lc_join(f, sizeof f, gdir, "recomp.json");
    char* rep = load_text(f);
    char entry[9];
    int ok = rep && lc_report_entry(rep, entry);
    SDL_free(rep);
    if (!ok) { snprintf(err, err_size, "rapport de recompilation illisible: %s", f); return 0; }
    static char exe[LC_PATH], img[LC_PATH], ppm[LC_PATH], so[LC_PATH], save[LC_PATH], disp[LC_PATH], usage[LC_PATH];
    lc_join(exe, sizeof exe, p->tools, LC_TOOL_GAME);
    lc_join(img, sizeof img, gdir, "image.bin");
    data_path(p, ppm, sizeof ppm, "last.ppm");
    lc_join(so, sizeof so, gdir, LC_GAMELIB);
    if (g->legacy || !g->folder[0]) {
        data_path(p, save, sizeof save, "save");
        data_path(p, disp, sizeof disp, "display.ini");
        data_path(p, usage, sizeof usage, "texture-usage.txt"); /* DEC-132: next to the display settings */
    } else { /* DEC-176: the version's own save and settings, those of the Qt launcher (DEC-128) */
        char n[LC_PATH];
        snprintf(n, sizeof n, "save/%s", g->folder);
        data_path(p, save, sizeof save, n);
        snprintf(n, sizeof n, "config/%s", g->folder);
        data_path(p, f, sizeof f, n);
        SDL_CreateDirectory(f);
        lc_join(disp, sizeof disp, f, "display.ini");
        lc_join(usage, sizeof usage, f, "texture-usage.txt");
    }
    SDL_CreateDirectory(save);
    display_defaults(disp);
    SDL_Environment* env = SDL_CreateEnvironment(true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_ISO", iso, true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_GAMELIB", so, true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_MC_DIR", save, true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_DISPLAY", disp, true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_TEXTURE_USAGE", usage, true);
    static char vkc[LC_PATH];
    data_path(p, vkc, sizeof vkc, "vulkan-cache.bin"); /* DEC-169 */
    SDL_SetEnvironmentVariable(env, "PS2_VK_CACHE", vkc, true);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_TITLE", g->window_title[0] ? g->window_title : TITLE, false);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_THREADS", "1", false);
    SDL_SetEnvironmentVariable(env, "PS2_VK_HARDWARE", "1", false);
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_HOLD", "0", false);
    /* DEC-069: controller mappings, the package's copy then the player's own */
    static char padb[LC_PATH], padu[LC_PATH];
    lc_join(padb, sizeof padb, p->tools, "gamecontrollerdb.txt");
    if (is_file(padb)) SDL_SetEnvironmentVariable(env, "PS2_RUNNER_PAD_DB", padb, false);
    data_path(p, padu, sizeof padu, "gamecontrollerdb.txt");
    if (is_file(padu)) SDL_SetEnvironmentVariable(env, "PS2_RUNNER_PAD_DB_USER", padu, false);
    if (set_pad && *set_pad) SDL_SetEnvironmentVariable(env, "PS2_RUNNER_PAD", set_pad, true); /* DEC-072 */
    /* DEC-101: mods of <data>/mods, switched on / off in <data>/mods.ini;
     * DEC-073: the export of the game's textures */
    static char modsd[LC_PATH], modst[LC_PATH], texdir[LC_PATH];
    data_path(p, modsd, sizeof modsd, "mods");
    data_path(p, modst, sizeof modst, "mods.ini");
    if (is_dir(modsd)) {
        SDL_SetEnvironmentVariable(env, "PS2_RUNNER_MODS_DIR", modsd, true);
        SDL_SetEnvironmentVariable(env, "PS2_RUNNER_MODS_STATE", modst, true);
    }
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_GAME_ID", g->serial, true);
    if (set->export_textures) {
        data_path(p, texdir, sizeof texdir, "textures");
        SDL_CreateDirectory(texdir);
        SDL_SetEnvironmentVariable(env, "PS2_RUNNER_TEXTURE_EXPORT", texdir, true);
    }
    char lf[LC_PATH];
    data_path(p, lf, sizeof lf, "game.log");
    if (g_log) SDL_CloseIO(g_log);
    g_log = NULL;
#if defined(__ANDROID__)
    /* DEC-109: the game writes its own journal (no pipe between activities) */
    (void)exe;
    SDL_SetEnvironmentVariable(env, "PS2_ANDROID_LOG", lf, true);
    {
        /* DEC-116: the game copies its journal to shared storage itself (the
         * launcher is paused while it plays) / FR : le jeu copie lui-meme son
         * journal dans Download (le lanceur est en pause pendant la partie) */
        char dl[LC_PATH], dir[LC_PATH], dst[LC_PATH];
        lc_join(dl, sizeof dl, home_folder(), "Download");
        lc_join(dir, sizeof dir, dl, "DBZ-Budokai");
        SDL_CreateDirectory(dir);
        lc_join(dst, sizeof dst, dir, "game-log.txt");
        SDL_SetEnvironmentVariable(env, "PS2_ANDROID_LOG_EXPORT", dst, true);
    }
    {
        /* DEC-148: the in-game diagnostic panel reads the light log (no cost
         * measured on the PC, DEC-147); the panel switches it off or to full */
        static char diag[LC_PATH];
        data_path(p, diag, sizeof diag, "diagnostic");
        SDL_SetEnvironmentVariable(env, "PS2_DEBUG", "light", false);
        SDL_SetEnvironmentVariable(env, "PS2_DEBUG_DIR", diag, true);
    }
    const char* gargs[] = {img, entry, ppm, NULL};
    ok = android_start_game(gargs, env, err, err_size);
    SDL_DestroyEnvironment(env);
    return ok;
#endif
    g_log = SDL_IOFromFile(lf, "w");
    const char* argv[] = {exe, img, entry, ppm, NULL};
    ok = proc_start(game, argv, env, "jeu", 1);
    SDL_DestroyEnvironment(env);
    if (!ok) snprintf(err, err_size, "%s", game->last);
    return ok;
}

/* ------------------------------------------------------------- headless -- */

static int headless_build(const Paths* p, const char* iso) {
    char err[512];
    if (!check_iso(iso, err, sizeof err)) { fprintf(stderr, "ps2-launcher: %s\n", err); return 1; }
    Build b;
    build_start(p, &b, iso);
    int last = -1;
    while (b.state != B_DONE && b.state != B_FAILED) {
        build_tick(p, &b);
        int pc = (int)(build_progress(&b) * 100.0f);
        if (pc != last) { printf("[%3d%%] %s\n", pc, b.status); fflush(stdout); last = pc; }
        SDL_Delay(50);
    }
    int ok = b.state == B_DONE;
    if (!ok) fprintf(stderr, "ps2-launcher: %s\n%s\n", b.error, b.status);
    else printf("%s\nbibliotheque: %s/" LC_GAMELIB "\n", b.status, b.final_dir);
    build_end(&b);
    return ok ? 0 : 1;
}

/* compiles a one-function module that calls the runtime, loads it in ps2-game */
static int check_toolchain(const Paths* p) {
    char dir[LC_PATH], src[LC_PATH], obj[LC_PATH], so[LC_PATH], game[LC_PATH];
    data_path(p, dir, sizeof dir, "toolchain-check");
    remove_build_dir(dir);
    if (!SDL_CreateDirectory(dir)) { fprintf(stderr, "ps2-launcher: %s: %s\n", dir, SDL_GetError()); return 1; }
    lc_join(src, sizeof src, dir, "m.c");
    lc_join(obj, sizeof obj, dir, "m.c.o");
    lc_join(so, sizeof so, dir, LC_GAMELIB);
    lc_join(game, sizeof game, p->tools, LC_TOOL_GAME);
    static const char text[] =
        "#include \"runtime/ps2_runtime.h\"\n#include \"runtime/ps2_vu1.h\"\n"
        "#ifdef _WIN32\n#define PS2_EXPORT __declspec(dllexport)\n#else\n"
        "#define PS2_EXPORT __attribute__((visibility(\"default\")))\n#endif\n"
        "void f_00100000(Ps2Ctx* c) { ps2_fault(c, PS2_FAULT_UNSUPPORTED, 0x00100000u, 0u); }\n"
        "PS2_EXPORT const Ps2FuncEntry ps2_module_functions[] = {{0x00100000u, f_00100000}};\n"
        "PS2_EXPORT const size_t ps2_module_function_count = 1;\n"
        "PS2_EXPORT const Ps2VuImage ps2_vu1_images[1] = {{0, 0, 0, 0, 0}};\n"
        "PS2_EXPORT const size_t ps2_vu1_image_count = 0;\n";
    if (!save_text(src, text)) { fprintf(stderr, "ps2-launcher: cannot write %s\n", src); return 1; }
    Build b;
    memset(&b, 0, sizeof b);
    compiler_of(p, &b);
    printf("compilateur: %s\nen-tetes: %s\n", b.cc_text, p->include);
#ifdef _WIN32
    printf("page de code: %u\n", (unsigned)GetACP()); /* 65001 = UTF-8 */
#endif
    SDL_Environment* env = SDL_CreateEnvironment(true);
    char zc[LC_PATH];
    data_path(p, zc, sizeof zc, "zig-cache");
    SDL_SetEnvironmentVariable(env, "ZIG_GLOBAL_CACHE_DIR", zc, true);
    SDL_SetEnvironmentVariable(env, "ZIG_LOCAL_CACHE_DIR", zc, true);
    if (p->zig_lib[0]) SDL_SetEnvironmentVariable(env, "ZIG_LIB_DIR", p->zig_lib, true); /* DEC-109 */
    SDL_SetEnvironmentVariable(env, "PS2_RUNNER_GAMELIB", so, true);
    char inc[LC_PATH + 4];
    const char* a1[LC_MAX_ARGS];
    lc_compile_args(b.cc, b.ncc, p->include, src, obj, inc, sizeof inc, a1);
    const char* objs[] = {obj};
    const char* a2[LC_MAX_ARGS];
    lc_link_args(b.cc, b.ncc, objs, 1, p->host_lib[0] ? p->host_lib : NULL, so, a2, LC_MAX_ARGS);
    const char* a3[] = {game, "--check-lib", NULL};
    const char* const* steps[] = {a1, a2, a3};
    int rc = 0;
#if defined(__ANDROID__)
    const int nsteps = 2; /* DEC-109: the third one in this process */
#else
    const int nsteps = 3;
#endif
    for (int s = 0; s < nsteps && rc == 0; ++s) {
        Proc pr;
        if (!proc_start(&pr, steps[s], env, "check", 0)) { fprintf(stderr, "ps2-launcher: %s\n", pr.last); rc = 1; break; }
        int code = 0;
        while (!proc_done(&pr, &code)) SDL_Delay(10);
        if (code != 0) { fprintf(stderr, "ps2-launcher: step %d failed (exit %d)\n", s + 1, code); rc = 1; }
    }
    SDL_DestroyEnvironment(env);
#if defined(__ANDROID__)
    if (rc == 0 && !android_check_lib(p, so)) { fprintf(stderr, "ps2-launcher: step 3 failed\n"); rc = 1; }
#endif
    printf(rc == 0 ? "chaine de compilation: OK\n" : "chaine de compilation: ECHEC\n");
    return rc;
}

/* ------------------------------------------------------------------- UI -- */

enum { S_HOME, S_PICK, S_BUILD, S_GAME, S_MESSAGE, S_PADS, S_MODS };
enum { A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK, A_PLACES, A_DESKTOP, A_QUIT };

typedef struct Ui {
    SDL_Window* win;
    SDL_Renderer* ren;
    Paths paths;
    LcSettings set;
    int screen, sel;
    /* picker */
    char folder[LC_PATH];
    LcEntry* ents;
    int nents, cap, top, place;
    /* message */
    char msg[3][200];
    int msg_return;
    Build b;
    Proc game;
    int play_after_build;
    int ran;                 /* DEC-174: `run` holds the last game's renderer and profile */
    LcRunStatus run;
    Uint32 dialog_event;
    /* gamepad screen (DEC-072): controllers connected, last button seen on each */
    SDL_JoystickID pads[16];
    int npads;
    SDL_JoystickID pressed;
    Uint64 pressed_at;
    /* mods screen (DEC-101): the mods of <data>/mods (folders and .zip) */
    Ps2Mod mods[PS2_MODS_MAX];
    int nmods, mods_on_count;
    int pick_zip;            /* the picker looks for a mod (.zip), not the ISO */
    /* rows a click or a tap may choose (DEC-109): text row, height in rows, index */
    float hit_row[64], hit_tall[64];
    int hit_idx[64], nhits;
    float drag_y;            /* pointer held: last row step, in render units */
    int down, dragged;
    void (*snap_next)(void* user, SDL_Renderer* r); /* scripted test drive only */
    void* snap_user;
} Ui;

/* DEC-174: renderer and profile of the last game, from the start of its journal
 * FR : rendu et profil de la derniere partie, montres sur l'accueil */
static void read_run_status(Ui* u) {
    char f[LC_PATH];
    data_path(&u->paths, f, sizeof f, "game.log");
    static char t[65536];
    size_t n = 0;
    SDL_IOStream* s = SDL_IOFromFile(f, "rb");
    if (s) { n = SDL_ReadIO(s, t, sizeof t - 1); SDL_CloseIO(s); }
    t[n] = 0;
    u->ran = lc_run_status(t, &u->run);
}

static void save_settings(Ui* u) {
    char t[3 * LC_PATH], f[LC_PATH];
    lc_settings_write(&u->set, t, sizeof t);
    data_path(&u->paths, f, sizeof f, "launcher.ini");
    save_text(f, t);
}

static void message(Ui* u, int back_to, const char* a, const char* b, const char* c) {
    snprintf(u->msg[0], sizeof u->msg[0], "%s", a ? a : "");
    snprintf(u->msg[1], sizeof u->msg[1], "%s", b ? b : "");
    snprintf(u->msg[2], sizeof u->msg[2], "%s", c ? c : "");
    u->msg_return = back_to;
    u->screen = S_MESSAGE;
}

static SDL_EnumerationResult list_cb(void* user, const char* dirname, const char* fname) {
    Ui* u = (Ui*)user;
    char full[LC_PATH];
    snprintf(full, sizeof full, "%s%s", dirname, fname);
    int d = is_dir(full);
    if (!lc_entry_wanted_ext(fname, d, u->pick_zip ? "zip" : "iso")) return SDL_ENUM_CONTINUE;
    if (u->nents == u->cap) {
        int nc = u->cap ? u->cap * 2 : 64;
        LcEntry* ne = (LcEntry*)SDL_realloc(u->ents, (size_t)nc * sizeof *ne);
        if (!ne) return SDL_ENUM_FAILURE;
        u->ents = ne;
        u->cap = nc;
    }
    snprintf(u->ents[u->nents].name, sizeof u->ents[u->nents].name, "%s", fname);
    u->ents[u->nents].is_dir = d;
    ++u->nents;
    return SDL_ENUM_CONTINUE;
}

static void open_folder(Ui* u, const char* path) {
    if (!is_dir(path)) return;
    snprintf(u->folder, sizeof u->folder, "%s", path);
    strip_slash(u->folder);
    u->nents = 0;
    SDL_EnumerateDirectory(u->folder, list_cb, u);
    lc_entries_sort(u->ents, u->nents);
    u->sel = u->top = 0;
}

/* places the picker cycles through (Y / Tab): home, downloads, SD cards
 * (Linux) or the drives C: to Z: (Windows) */
static void next_place(Ui* u) {
    const char* home = home_folder();
    const char* dl = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
#if defined(__ANDROID__)
    static char dl_a[LC_PATH];
    lc_join(dl_a, sizeof dl_a, home, "Download");
    const char* places[] = {home, dl_a, "/storage"}; /* shared storage, downloads, SD cards */
    const int np = 3;
    (void)dl;
#elif defined(_WIN32)
    static char drives[24][4];
    const char* places[2 + 24] = {home, dl};
    for (int i = 0; i < 24; ++i) {
        snprintf(drives[i], sizeof drives[i], "%c:/", 'C' + i);
        places[2 + i] = drives[i];
    }
    const int np = 2 + 24;
#else
    const char* places[] = {home, dl, "/run/media", "/media", "/mnt", "/"};
    const int np = 6;
#endif
    for (int i = 0; i < np; ++i) {
        u->place = (u->place + 1) % np;
        if (places[u->place] && is_dir(places[u->place])) { open_folder(u, places[u->place]); return; }
    }
}

static void choose_iso(Ui* u, const char* path) {
    char err[512];
    if (!check_iso(path, err, sizeof err)) { message(u, S_PICK, "Cette ISO ne convient pas.", err, playable_list()); return; }
    snprintf(u->set.iso, sizeof u->set.iso, "%s", path);
    snprintf(u->set.folder, sizeof u->set.folder, "%s", u->folder);
    save_settings(u);
    u->screen = S_HOME;
    u->sel = 0;
}

static void SDLCALL dialog_cb(void* user, const char* const* files, int filter) {
    (void)filter;
    Ui* u = (Ui*)user;
    if (!files || !files[0]) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = u->dialog_event;
    e.user.data1 = SDL_strdup(files[0]);
    SDL_PushEvent(&e);
}

static void start_build(Ui* u, int play) {
    build_start(&u->paths, &u->b, u->set.iso);
    u->play_after_build = play;
    u->screen = S_BUILD;
}

static void play(Ui* u) {
    if (!u->set.iso[0] || !is_file(u->set.iso)) { u->screen = S_PICK; open_folder(u, u->set.folder[0] ? u->set.folder : home_folder()); return; }
    if (!build_is_current(&u->paths, u->set.iso)) { start_build(u, 1); return; }
    char err[512];
    fprintf(stderr, "ps2-launcher: step game start after %llu ms\n", (unsigned long long)SDL_GetTicks());
    if (!game_launch(&u->paths, &u->set, &u->game, err, sizeof err)) { message(u, S_HOME, "Le jeu n'a pas pu demarrer.", err, NULL); return; }
#if defined(__ANDROID__)
    u->screen = S_HOME; /* not S_BUILD: the finished build would start the game again at each return (DEC-162) */
    u->sel = 0;
    return; /* DEC-109: GameActivity is in front; this screen comes back when it ends */
#endif
    SDL_HideWindow(u->win);
    u->screen = S_GAME;
}

/* DEC-101: the mods of <data>/mods, switched on / off in <data>/mods.ini */
static void free_mods(Ui* u) {
    for (int i = 0; i < u->nmods; ++i) ps2_mod_free(&u->mods[i]);
    u->nmods = 0;
}
static void list_mods(Ui* u) {
    char dir[LC_PATH], st[LC_PATH];
    data_path(&u->paths, dir, sizeof dir, "mods");
    data_path(&u->paths, st, sizeof st, "mods.ini");
    free_mods(u);
    char* state = load_text(st);
    if (is_dir(dir)) u->nmods = (int)ps2_mods_scan(dir, u->mods, PS2_MODS_MAX, state, NULL);
    SDL_free(state);
}
static void save_mods(Ui* u) {
    char st[LC_PATH], t[PS2_MODS_MAX * (PS2_MOD_ID_MAX + 4) + 64];
    data_path(&u->paths, st, sizeof st, "mods.ini");
    if (ps2_mods_state_write(u->mods, (uint32_t)u->nmods, t, sizeof t)) save_text(st, t);
}
/* DEC-101: the pack chosen by an older launcher (launcher.ini pack=) is
 * switched on once in mods.ini, then forgotten */
static void migrate_pack(Ui* u) {
    if (!u->set.pack[0]) return;
    list_mods(u);
    char root[LC_PATH], dir[LC_PATH];
    data_path(&u->paths, dir, sizeof dir, "mods");
    snprintf(root, sizeof root, "%s/%s", dir, u->set.pack);
    for (int i = 0; i < u->nmods; ++i)
        if (u->mods[i].legacy_pack && strcmp(u->mods[i].root, root) == 0) u->mods[i].enabled = 1;
    save_mods(u);
    u->set.pack[0] = 0;
    save_settings(u);
}
static int mods_on(Ui* u) {
    list_mods(u);
    int n = 0;
    for (int i = 0; i < u->nmods; ++i) n += u->mods[i].enabled;
    return n;
}
static void open_mods(Ui* u, int sel) {
    list_mods(u);
    u->screen = S_MODS;
    u->sel = sel < 0 ? 0 : sel;
}
/* DEC-104: the mod put in <data>/mods without a second copy on the disk
 * when it can: a hard link (same file, same disk space: removing either
 * name leaves the other), else a copy. 1 if done. */
static int link_or_copy(const char* src, const char* dst) {
#ifdef _WIN32
    wchar_t ws[LC_PATH], wd[LC_PATH];
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, ws, LC_PATH) && MultiByteToWideChar(CP_UTF8, 0, dst, -1, wd, LC_PATH) &&
        CreateHardLinkW(wd, ws, NULL))
        return 1;
#else
    if (link(src, dst) == 0) return 1;
#endif
    return SDL_CopyFile(src, dst);
}
/* a .zip chosen in the picker, the desktop dialog or dropped on the window:
 * checked (a mod.json that reads, or textures named as the export names
 * them), linked or copied into <data>/mods (the player's file is left as
 * it is; DEC-104: a hard link when both are on the same disk, no space used),
 * then switched on */
static void import_pack(Ui* u, const char* path) {
    char name[256], dir[LC_PATH], dst[LC_PATH], m[200];
    u->pick_zip = 0;
    if (!lc_pack_file_name(path, name, sizeof name)) { open_mods(u, 0); message(u, S_MODS, "Ce fichier ne convient pas (un .zip est attendu).", path, NULL); return; }
    int is_mod = 0; /* DEC-104: only the archive's directory is read */
    int n = lc_pack_textures_file(path, &is_mod);
    if (n < 0) is_mod = -1;
    open_mods(u, 0);
    if (is_mod < 0) { message(u, S_MODS, "Ce .zip est illisible.", path, NULL); return; }
    if (!is_mod && n == 0) {
        message(u, S_MODS, "Ce .zip n'est pas un mod (pas de mod.json) et ne contient aucune texture du jeu.",
                "Noms attendus : ceux de l'export (16 chiffres) ou de DBZ Studio (eNNNN_0x..._tNNN.png), ou un textures.txt.", path);
        return;
    }
    data_path(&u->paths, dir, sizeof dir, "mods");
    SDL_CreateDirectory(dir);
    lc_join(dst, sizeof dst, dir, name);
    if (strcmp(dst, path) != 0 && !link_or_copy(path, dst)) { message(u, S_MODS, "Copie du mod impossible.", SDL_GetError(), dst); return; }
    list_mods(u);
    int found = -1;
    for (int i = 0; i < u->nmods; ++i)
        if (strcmp(u->mods[i].root + strlen(dir) + 1, name) == 0) found = i;
    if (found < 0) {
        SDL_RemovePath(dst);
        open_mods(u, 0);
        message(u, S_MODS, "Ce mod n'a pas ete accepte (mod.json invalide ou id deja utilise).",
                "Ouvre-le avec dbz-studio pour voir l'erreur.", name);
        return;
    }
    u->mods[found].enabled = 1;
    save_mods(u);
    open_mods(u, found);
    if (is_mod) snprintf(m, sizeof m, "Mod ajoute et active : %s.", u->mods[found].name);
    else snprintf(m, sizeof m, "Pack ajoute et active : %d textures.", n);
    message(u, S_MODS, m, name, "Il s'applique au prochain lancement du jeu.");
}

/* controllers connected (gamepads SDL knows, and joysticks it does not: the
 * game gives those a guessed PlayStation layout), each opened so that its
 * buttons can be seen on the gamepad screen */
static void list_pads(Ui* u) {
    int n = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&n);
    u->npads = 0;
    for (int i = 0; ids && i < n && u->npads < 16; ++i) {
        SDL_JoystickType ty = SDL_GetJoystickTypeForID(ids[i]);
        if (!SDL_IsGamepad(ids[i]) && ty != SDL_JOYSTICK_TYPE_UNKNOWN && ty != SDL_JOYSTICK_TYPE_GAMEPAD) continue;
        if (SDL_IsGamepad(ids[i])) { if (!SDL_GetGamepadFromID(ids[i])) SDL_OpenGamepad(ids[i]); }
        else if (!SDL_GetJoystickFromID(ids[i])) SDL_OpenJoystick(ids[i]);
        u->pads[u->npads++] = ids[i];
    }
    SDL_free(ids);
}
static int pad_guid_is(SDL_JoystickID id, const char* guid) {
    if (!guid[0]) return 0;
    char g[64];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), g, (int)sizeof g);
    return strcmp(g, guid) == 0;
}

static void act(Ui* u, int a) {
    switch (u->screen) {
    case S_HOME: {
        const int n = 6;
        if (a == A_UP) u->sel = (u->sel + n - 1) % n;
        else if (a == A_DOWN) u->sel = (u->sel + 1) % n;
        else if (a == A_OK) {
            if (u->sel == 0) play(u);
            else if (u->sel == 1) {
                u->screen = S_PICK;
                open_folder(u, u->set.folder[0] && is_dir(u->set.folder) ? u->set.folder : home_folder());
            } else if (u->sel == 2) {
                u->screen = S_PADS;
                u->sel = 0;
                list_pads(u);
                for (int i = 0; i < u->npads; ++i)
                    if (pad_guid_is(u->pads[i], u->set.pad)) u->sel = i + 1;
            } else if (u->sel == 3) {
                open_mods(u, -1);
            } else if (u->sel == 4) {
                if (u->set.iso[0]) start_build(u, 0);
                else message(u, S_HOME, "Choisis d'abord l'ISO du jeu.", NULL, NULL);
            } else SDL_PushEvent(&(SDL_Event){.type = SDL_EVENT_QUIT});
        } else if (a == A_QUIT) SDL_PushEvent(&(SDL_Event){.type = SDL_EVENT_QUIT});
        break;
    }
    case S_PICK: {
        int n = u->nents + 1; /* row 0: parent folder */
        if (a == A_UP) u->sel = (u->sel + n - 1) % n;
        else if (a == A_DOWN) u->sel = (u->sel + 1) % n;
        else if (a == A_LEFT) u->sel = u->sel > 10 ? u->sel - 10 : 0;
        else if (a == A_RIGHT) u->sel = u->sel + 10 < n ? u->sel + 10 : n - 1;
        else if (a == A_PLACES) next_place(u);
        else if (a == A_DESKTOP) {
#if defined(__ANDROID__)
            break; /* DEC-109: Android's picker gives content:// names, not files the tools can open */
#endif
            static const SDL_DialogFileFilter f[] = {{"Image de disque PS2", "iso;ISO"}}, fz[] = {{"Pack de textures", "zip;ZIP"}};
            SDL_ShowOpenFileDialog(dialog_cb, u, u->win, u->pick_zip ? fz : f, 1, u->folder, false);
        } else if (a == A_BACK) {
            if (lc_is_root(u->folder)) { if (u->pick_zip) { u->pick_zip = 0; open_mods(u, -1); } else { u->screen = S_HOME; u->sel = 1; } }
            else { char pth[LC_PATH]; snprintf(pth, sizeof pth, "%s", u->folder); lc_parent(pth); open_folder(u, pth); }
        } else if (a == A_OK) {
            char pth[LC_PATH];
            if (u->sel == 0) { snprintf(pth, sizeof pth, "%s", u->folder); lc_parent(pth); open_folder(u, pth); break; }
            const LcEntry* e = &u->ents[u->sel - 1];
            if (!lc_join(pth, sizeof pth, u->folder, e->name)) break;
            if (e->is_dir) open_folder(u, pth);
            else if (u->pick_zip) { snprintf(u->set.folder, sizeof u->set.folder, "%s", u->folder); import_pack(u, pth); }
            else choose_iso(u, pth);
        } else if (a == A_QUIT) {
            if (u->pick_zip) { u->pick_zip = 0; open_mods(u, -1); }
            else { u->screen = S_HOME; u->sel = 1; }
        }
        break;
    }
    case S_BUILD:
        if (a == A_BACK || a == A_QUIT) {
            if (u->b.state != B_DONE && u->b.state != B_FAILED) { build_end(&u->b); message(u, S_HOME, "Compilation annulee.", NULL, NULL); }
        }
        break;
    case S_PADS: {
        int n = u->npads + 1; /* row 0: automatic */
        if (a == A_UP) u->sel = (u->sel + n - 1) % n;
        else if (a == A_DOWN) u->sel = (u->sel + 1) % n;
        else if (a == A_OK) {
            if (u->sel == 0) u->set.pad[0] = u->set.pad_name[0] = 0;
            else {
                SDL_JoystickID id = u->pads[u->sel - 1];
                SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), u->set.pad, (int)sizeof u->set.pad);
                const char* nm = SDL_GetJoystickNameForID(id);
                snprintf(u->set.pad_name, sizeof u->set.pad_name, "%s", nm ? nm : "?");
            }
            save_settings(u);
        } else if (a == A_BACK || a == A_QUIT) { u->screen = S_HOME; u->sel = 2; }
        break;
    }
    case S_MODS: {
        int n = u->nmods + 2; /* the mods, add a .zip, export of the textures */
        if (a == A_UP) u->sel = (u->sel + n - 1) % n;
        else if (a == A_DOWN) u->sel = (u->sel + 1) % n;
        else if (a == A_OK || ((a == A_LEFT || a == A_RIGHT) && u->sel < u->nmods)) {
            if (u->sel < u->nmods) {
                Ps2Mod* md = &u->mods[u->sel];
                md->enabled = !md->enabled;
                save_mods(u);
            } else if (u->sel == u->nmods) {
                u->pick_zip = 1;
                u->screen = S_PICK;
                open_folder(u, u->set.folder[0] && is_dir(u->set.folder) ? u->set.folder : home_folder());
            } else { u->set.export_textures = !u->set.export_textures; save_settings(u); }
        } else if (a == A_DESKTOP && u->sel < u->nmods) {
            /* a .zip: the launcher's copy removed (the player's own file is
             * elsewhere); a folder is left to the player (never removed here) */
            Ps2Mod* md = &u->mods[u->sel];
            if (md->zipped) {
                SDL_RemovePath(md->root);
                open_mods(u, u->sel > 0 ? u->sel - 1 : 0);
            } else {
                message(u, S_MODS, "Ce mod est un dossier : le lanceur ne le supprime pas.", "Desactive-le, ou supprime le dossier toi-meme :",
                        md->root);
            }
        } else if (a == A_BACK || a == A_QUIT) { u->screen = S_HOME; u->sel = 3; u->mods_on_count = mods_on(u); }
        break;
    }
    case S_MESSAGE:
        if (a == A_OK || a == A_BACK || a == A_QUIT) {
            u->screen = u->msg_return;
            if (u->screen == S_PICK) open_folder(u, u->folder);
        }
        break;
    default: break;
    }
}

/* ---- drawing: SDL's built-in 8x8 font (ASCII only), scaled to the window */

typedef struct Pen { SDL_Renderer* r; float scale, w, h; } Pen;

static void color(Pen* p, Uint8 r, Uint8 g, Uint8 b) { SDL_SetRenderDrawColor(p->r, r, g, b, 255); }
/* the built-in font has ASCII only: accented Latin letters lose their accent
 * (folder names such as "Téléchargements"), other characters become '?' */
static void ascii_fold(const char* s, char* out, size_t n) {
    static const char latin1[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t o = 0;
    for (const unsigned char* c = (const unsigned char*)s; *c && o + 1 < n;) {
        if (*c < 0x80) { out[o++] = (char)*c++; continue; }
        unsigned cp = 0;
        int len = (*c & 0xe0) == 0xc0 ? 2 : (*c & 0xf0) == 0xe0 ? 3 : (*c & 0xf8) == 0xf0 ? 4 : 1;
        if (len == 2 && (c[1] & 0xc0) == 0x80) cp = ((unsigned)(*c & 0x1f) << 6) | (c[1] & 0x3fu);
        out[o++] = cp >= 0xc0 && cp <= 0xff ? latin1[cp - 0xc0] : '?';
        for (int i = 0; i < len && *c; ++i) ++c;
    }
    out[o] = 0;
}
static void text(Pen* p, float col, float row, const char* s) {
    char b[LC_PATH + 8];
    ascii_fold(s, b, sizeof b);
    SDL_RenderDebugText(p->r, col * 8.0f, row * 10.0f, b);
}
static void bar(Pen* p, float col, float row, float cols, float frac) {
    SDL_FRect o = {col * 8.0f, row * 10.0f, cols * 8.0f, 8.0f};
    SDL_RenderRect(p->r, &o);
    SDL_FRect i = {o.x + 1, o.y + 1, (o.w - 2) * (frac < 0 ? 0 : frac > 1 ? 1 : frac), o.h - 2};
    SDL_RenderFillRect(p->r, &i);
}
/* text cut to the columns available, keeping the end of long paths */
static void text_fit(Pen* p, float col, float row, const char* s, int cols) {
    size_t n = strlen(s);
    if (cols < 4) return;
    if ((int)n <= cols) { text(p, col, row, s); return; }
    char b[LC_PATH + 4];
    snprintf(b, sizeof b, "...%s", s + n - (size_t)(cols - 3));
    text(p, col, row, b);
}

static void hit(Ui* u, float row, float tall, int idx) {
    if (u->nhits >= (int)(sizeof u->hit_idx / sizeof u->hit_idx[0])) return;
    u->hit_row[u->nhits] = row;
    u->hit_tall[u->nhits] = tall;
    u->hit_idx[u->nhits++] = idx;
}

static void draw(Ui* u) {
    u->nhits = 0;
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(u->ren, &ow, &oh);
    /* about 80 columns and 40 rows at least: 2x on the Deck (1280x800) and at 1080p */
    float sc = (float)((ow / 640 < oh / 400) ? ow / 640 : oh / 400);
    Pen p = {u->ren, sc < 1.0f ? 1.0f : sc, 0, 0};
    SDL_SetRenderScale(u->ren, p.scale, p.scale);
    p.w = (float)ow / p.scale;
    p.h = (float)oh / p.scale;
    const int cols = (int)(p.w / 8.0f) - 4, rows = (int)(p.h / 10.0f);
    color(&p, 12, 14, 24);
    SDL_RenderClear(u->ren);
    color(&p, 255, 170, 40);
    text(&p, 2, 1, TITLE " - moteur natif PS2");
    color(&p, 120, 130, 150);
    text(&p, 2, 2, "recompilation statique, sans emulation (version " PS2_VERSION ")");
    switch (u->screen) {
    case S_HOME: {
        color(&p, 200, 205, 215);
        text(&p, 2, 4, "ISO :");
        text_fit(&p, 8, 4, u->set.iso[0] ? u->set.iso : "(aucune, choisis-la)", cols - 6);
        int cur = u->set.iso[0] && build_is_current(&u->paths, u->set.iso);
        text(&p, 2, 5, cur ? "Jeu compile : pret" : "Jeu compile : a faire (1 a 5 minutes, une seule fois)");
        const LcGame* g = game_of(u->set.iso);
        char gl[200];
        snprintf(gl, sizeof gl, "Jeu : %s (%s, %s)%s", g ? g->title : "", g ? g->region : "", g ? g->serial : "", g && g->playable == 2 ? " EXPERIMENTAL" : "");
        if (g) text_fit(&p, 2, 7, gl, cols);
        text(&p, 2, 6, u->paths.zig[0] ? "Compilateur : Zig embarque" : "Compilateur : celui du systeme (cc)");
        char padline[200];
        snprintf(padline, sizeof padline, "Manette : %s", u->set.pad[0] ? u->set.pad_name : "automatique");
        char modline[300];
        snprintf(modline, sizeof modline, "Mods : %d actif(s)%s", u->mods_on_count, u->set.export_textures ? " (export des textures)" : "");
        /* DEC-084: the renderer is chosen in the game (画面設定 > グラフィクス) */
        const char* const items[] = {"Jouer", "Choisir l'ISO", padline, modline, "Recompiler", "Quitter"};
        for (int i = 0; i < 6; ++i) {
            if (i == u->sel) { color(&p, 255, 170, 40); text(&p, 3, 9.0f + 1.5f * (float)i, ">"); }
            else color(&p, 200, 205, 215);
            text(&p, 5, 9.0f + 1.5f * (float)i, items[i]);
            hit(u, 9.0f + 1.5f * (float)i, 1.5f, i);
        }
        color(&p, 120, 130, 150);
        if (u->ran) {
            char l[300];
            snprintf(l, sizeof l, "Derniere partie : %s%s%s, profil %s", u->run.renderer, u->run.device[0] ? " - " : "", u->run.device, u->run.profile);
            text_fit(&p, 2, 18.5f, l, cols);
            if (u->run.warning) color(&p, 255, 120, 90);
            if (u->run.warning == LC_RUN_SOFTWARE)
                text_fit(&p, 2, 20, "Carte graphique non utilisee : jeu lent. Mets a jour son pilote.", cols);
            else if (u->run.warning == LC_RUN_FALLBACK) {
                snprintf(l, sizeof l, "%s ne marche pas sur ce PC : %s utilise a la place.", u->run.asked, u->run.renderer);
                text_fit(&p, 2, 20, l, cols);
            }
            color(&p, 120, 130, 150);
        }
        text_fit(&p, 2, (float)rows - 3, "Donnees et sauvegardes :", cols);
        text_fit(&p, 2, (float)rows - 2, u->paths.data, cols);
        break;
    }
    case S_PICK: {
        color(&p, 200, 205, 215);
        text_fit(&p, 2, 4, u->folder, cols);
        int vis = rows - 9;
        if (vis < 1) vis = 1;
        if (u->sel < u->top) u->top = u->sel;
        if (u->sel >= u->top + vis) u->top = u->sel - vis + 1;
        for (int r = 0; r < vis; ++r) {
            int i = u->top + r;
            if (i > u->nents) break;
            char line[300];
            if (i == 0) snprintf(line, sizeof line, "[..] dossier parent");
            else snprintf(line, sizeof line, "%s%s", u->ents[i - 1].is_dir ? "[D] " : "    ", u->ents[i - 1].name);
            if (i == u->sel) color(&p, 255, 170, 40);
            else if (i > 0 && !u->ents[i - 1].is_dir) color(&p, 140, 220, 140);
            else color(&p, 200, 205, 215);
            text_fit(&p, 4, 6.0f + (float)r, line, cols - 2);
            hit(u, 6.0f + (float)r, 1.0f, i);
            if (i == u->sel) text(&p, 2, 6.0f + (float)r, ">");
        }
        if (u->nents == 0) { color(&p, 120, 130, 150); text(&p, 4, 7, u->pick_zip ? "(aucun dossier ni fichier .zip ici)" : "(aucun dossier ni fichier .iso ici)"); }
        color(&p, 120, 130, 150);
        text(&p, 2, (float)rows - 2, "A: ouvrir/choisir  B: dossier parent  Y: emplacements  X: fenetre du bureau");
        break;
    }
    case S_BUILD: {
        Build* b = &u->b;
        color(&p, 200, 205, 215);
        text(&p, 2, 4, "Preparation du jeu pour cette machine");
        text_fit(&p, 2, 6, b->status, cols);
        color(&p, 255, 170, 40);
        bar(&p, 2, 8, (float)cols, build_progress(b));
        color(&p, 200, 205, 215);
        char t[128];
        if (b->state == B_COMPILE) snprintf(t, sizeof t, "parties compilees: %d / %d", b->units_done, b->units);
        else t[0] = 0;
        text(&p, 2, 10, t);
        snprintf(t, sizeof t, "temps: %.0f s", (double)(SDL_GetTicks() - b->started) / 1000.0);
        text(&p, 2, 11, t);
        color(&p, 120, 130, 150);
        for (int i = 0, r = 0; i < MAX_JOBS && r < 4; ++i)
            if (b->run[i].p && b->run[i].last[0]) text_fit(&p, 2, 13.0f + (float)r++, b->run[i].last, cols);
        text(&p, 2, (float)rows - 2, "B: annuler");
        break;
    }
    case S_MODS: {
        color(&p, 200, 205, 215);
        text(&p, 2, 4, "Mods (textures, fichiers du jeu, valeurs en memoire)");
        color(&p, 120, 130, 150);
        text_fit(&p, 2, 5, "Crees avec dbz-studio ou telecharges ; [x] = actif au prochain lancement.", cols);
        int vis = rows - 14, total = u->nmods + 2;
        if (vis < 3) vis = 3;
        int top = u->sel >= vis ? u->sel - vis + 1 : 0;
        for (int r = 0; r < vis && top + r < total; ++r) {
            int i = top + r;
            char line[400];
            int chosen = 0;
            if (i < u->nmods) {
                const Ps2Mod* md = &u->mods[i];
                snprintf(line, sizeof line, "%s%s%s  [%s]", md->name, md->version[0] ? " v" : "", md->version,
                         md->scope == PS2_MOD_SCOPE_GAME ? "jeu + lanceur" : "lanceur");
                chosen = md->enabled;
            } else if (i == u->nmods) snprintf(line, sizeof line, "Ajouter un mod ou un pack (.zip)...");
            else snprintf(line, sizeof line, "Exporter les textures du jeu pour creer un pack : %s", u->set.export_textures ? "oui" : "non");
            if (i == u->sel) color(&p, 255, 170, 40);
            else if (chosen) color(&p, 140, 220, 140);
            else color(&p, 200, 205, 215);
            if (i < u->nmods) text(&p, 4, 7.0f + 1.5f * (float)r, chosen ? "[x]" : "[ ]");
            text_fit(&p, 8, 7.0f + 1.5f * (float)r, line, cols - 6);
            hit(u, 7.0f + 1.5f * (float)r, 1.5f, i);
            if (i == u->sel) text(&p, 2, 7.0f + 1.5f * (float)r, ">");
        }
        color(&p, 120, 130, 150);
        if (u->sel < u->nmods) {
            const Ps2Mod* md = &u->mods[u->sel];
            char l[700];
            snprintf(l, sizeof l, "%s%s%s", md->description[0] ? md->description : "(sans description)", md->author[0] ? "  -  par " : "",
                     md->author);
            text_fit(&p, 2, (float)rows - 5, l, cols);
            snprintf(l, sizeof l, "%u valeur(s) en memoire, %u fichier(s) remplace(s), textures : %s", md->patches, md->files,
                     md->legacy_pack || md->textures[0] ? "oui" : "non");
            text_fit(&p, 2, (float)rows - 4, l, cols);
        } else if (u->set.export_textures) {
            char dir[LC_PATH], l[LC_PATH + 32];
            data_path(&u->paths, dir, sizeof dir, "textures");
            snprintf(l, sizeof l, "Textures exportees dans : %s", dir);
            text_fit(&p, 2, (float)rows - 4, l, cols);
        }
        text_fit(&p, 2, (float)rows - 3, "Un .zip peut aussi etre glisse sur cette fenetre.", cols);
        text(&p, 2, (float)rows - 2, "A: activer / desactiver  X: retirer un .zip  B: retour");
        break;
    }
    case S_PADS: {
        color(&p, 200, 205, 215);
        text(&p, 2, 4, "Manette du joueur 1");
        color(&p, 120, 130, 150);
        text_fit(&p, 2, 5, "Le jeu l'utilise des le demarrage, et elle seule tant qu'elle est branchee.", cols);
        int saved_here = 0;
        for (int r = 0; r <= u->npads && r < rows - 12; ++r) {
            char line[300];
            int chosen;
            if (r == 0) {
                chosen = !u->set.pad[0];
                snprintf(line, sizeof line, "Automatique (la derniere manette utilisee)");
            } else {
                SDL_JoystickID id = u->pads[r - 1];
                chosen = pad_guid_is(id, u->set.pad) && !saved_here;
                saved_here |= chosen;
                const char* nm = SDL_GetJoystickNameForID(id);
                snprintf(line, sizeof line, "%s%s", nm ? nm : "?", SDL_IsGamepad(id) ? "" : "  (inconnue : disposition PlayStation devinee)");
                if (u->pressed == id && SDL_GetTicks() - u->pressed_at < 1000) snprintf(line + strlen(line), sizeof line - strlen(line), "  <- bouton");
            }
            if (r == u->sel) color(&p, 255, 170, 40);
            else if (chosen) color(&p, 140, 220, 140);
            else color(&p, 200, 205, 215);
            text(&p, 4, 7.0f + 1.5f * (float)r, chosen ? "[x]" : "[ ]");
            text_fit(&p, 8, 7.0f + 1.5f * (float)r, line, cols - 6);
            hit(u, 7.0f + 1.5f * (float)r, 1.5f, r);
            if (r == u->sel) text(&p, 2, 7.0f + 1.5f * (float)r, ">");
        }
        if (u->set.pad[0] && !saved_here) {
            char line[300];
            snprintf(line, sizeof line, "Choisie mais pas branchee : %s (le jeu prendra la derniere utilisee)", u->set.pad_name);
            color(&p, 255, 120, 100);
            text_fit(&p, 2, 9.0f + 1.5f * (float)u->npads, line, cols);
        }
        if (u->npads == 0) { color(&p, 120, 130, 150); text(&p, 8, 9.0f, "(aucune manette branchee)"); }
        color(&p, 120, 130, 150);
        text_fit(&p, 2, (float)rows - 3, "Appuie sur un bouton d'une manette pour la reperer dans la liste.", cols);
        text(&p, 2, (float)rows - 2, "A: choisir  B: retour");
        break;
    }
    case S_MESSAGE:
        color(&p, 255, 120, 100);
        text_fit(&p, 2, 5, u->msg[0], cols);
        color(&p, 200, 205, 215);
        text_fit(&p, 2, 7, u->msg[1], cols);
        text_fit(&p, 2, 8, u->msg[2], cols);
        color(&p, 120, 130, 150);
        text(&p, 2, (float)rows - 2, "A: continuer");
        break;
    default: break;
    }
    if (u->snap_next) { u->snap_next(u->snap_user, u->ren); u->snap_next = NULL; } /* before Present: the frame is still there */
    SDL_RenderPresent(u->ren);
}

/* a click or a tap (DEC-109: a phone has no keys): the first one on a row
 * selects it, a second one on the selected row opens it (A); anywhere on a
 * message, A. y in render units (rows of 10). */
static void tap(Ui* u, float y) {
    float row = y / 10.0f;
    if (u->screen == S_MESSAGE) { act(u, A_OK); return; }
    for (int i = 0; i < u->nhits; ++i)
        if (row >= u->hit_row[i] - 0.25f && row < u->hit_row[i] + u->hit_tall[i] - 0.25f) {
            if (u->sel == u->hit_idx[i]) act(u, A_OK);
            else u->sel = u->hit_idx[i];
            return;
        }
}

static int action_of(const SDL_Event* e) {
    if (e->type == SDL_EVENT_KEY_DOWN) {
        switch (e->key.key) {
        case SDLK_UP: return A_UP;
        case SDLK_DOWN: return A_DOWN;
        case SDLK_LEFT: case SDLK_PAGEUP: return A_LEFT;
        case SDLK_RIGHT: case SDLK_PAGEDOWN: return A_RIGHT;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: return A_OK;
        case SDLK_BACKSPACE: case SDLK_AC_BACK: return A_BACK; /* AC_BACK: Android's back (DEC-109) */
        case SDLK_ESCAPE: return A_QUIT;
        case SDLK_TAB: return A_PLACES;
        case SDLK_O: return A_DESKTOP;
        default: return A_NONE;
        }
    }
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return A_UP;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return A_DOWN;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return A_LEFT;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return A_RIGHT;
        case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: return A_OK;
        case SDL_GAMEPAD_BUTTON_EAST: return A_BACK;
        case SDL_GAMEPAD_BUTTON_NORTH: return A_PLACES;
        case SDL_GAMEPAD_BUTTON_WEST: return A_DESKTOP;
        default: return A_NONE;
        }
    }
    return A_NONE;
}

/* PS2_LAUNCHER_SCRIPT=a,b,...: test drive of the window, one step per
 * frame: up down left right ok back places quit, wait (10 frames), snap,
 * tap@X:Y (a click at window pixel X, Y), snap
 * (picture written as PS2_LAUNCHER_SNAP_DIR/NN.bmp). The script ends the
 * launcher after its last step. Not meant for players. */
typedef struct Script { char steps[64][16]; int n, at, wait, snaps; const char* dir; SDL_WindowID win; } Script;
static void script_load(Script* s) {
    memset(s, 0, sizeof *s);
    const char* v = getenv("PS2_LAUNCHER_SCRIPT");
    s->dir = getenv("PS2_LAUNCHER_SNAP_DIR");
    if (!v) { s->n = -1; return; }
    char b[1024];
    snprintf(b, sizeof b, "%s", v);
    for (char* tk = strtok(b, ","); tk && s->n < 64; tk = strtok(NULL, ",")) snprintf(s->steps[s->n++], 16, "%s", tk);
}
static void script_snap(void* user, SDL_Renderer* r) {
    Script* s = (Script*)user;
    if (!s->dir) return;
    SDL_Surface* sf = SDL_RenderReadPixels(r, NULL);
    if (!sf) return;
    char f[LC_PATH];
    snprintf(f, sizeof f, "%s/%02d.bmp", s->dir, s->snaps++);
    SDL_SaveBMP(sf, f);
    SDL_DestroySurface(sf);
}
/* the next step's action (A_NONE while waiting); 1 when the script is over */
static int script_step(Script* s, int* action, int* snap) {
    *action = A_NONE;
    *snap = 0;
    if (s->n < 0) return 0;
    if (s->wait > 0) { --s->wait; return 0; }
    if (s->at >= s->n) return 1;
    const char* st = s->steps[s->at++];
    static const char* const names[] = {"", "up", "down", "left", "right", "ok", "back", "places", "desktop", "quit"};
    for (int i = 1; i < 10; ++i)
        if (strcmp(st, names[i]) == 0) *action = i;
    if (strcmp(st, "wait") == 0) s->wait = 10;
    if (strcmp(st, "snap") == 0) *snap = 1;
    /* tap@X:Y: a press and a release of the left button at window pixel X, Y,
     * through SDL's event queue (the path of a real click or tap, DEC-109) */
    int tx, ty;
    if (sscanf(st, "tap@%d:%d", &tx, &ty) == 2) {
        for (int k = 0; k < 2; ++k) {
            SDL_Event e;
            SDL_zero(e);
            e.type = k == 0 ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            e.button.windowID = s->win;
            e.button.button = SDL_BUTTON_LEFT;
            e.button.down = k == 0;
            e.button.clicks = 1;
            e.button.x = (float)tx;
            e.button.y = (float)ty;
            SDL_PushEvent(&e);
        }
    }
    return 0;
}

static int run_ui(const Paths* paths, const char* iso_arg) {
    static Ui u;
    u.paths = *paths;
    char f[LC_PATH];
    data_path(paths, f, sizeof f, "launcher.ini");
    char* t = load_text(f);
    if (t) lc_settings_read(&u.set, t);
    read_run_status(&u);
    SDL_free(t);
    migrate_pack(&u); /* DEC-101 */
    u.mods_on_count = mods_on(&u);
    if (iso_arg) snprintf(u.set.iso, sizeof u.set.iso, "%s", iso_arg);
    const char* deck = getenv("SteamDeck");
    SDL_WindowFlags fl = SDL_WINDOW_RESIZABLE | (deck && deck[0] == '1' ? SDL_WINDOW_FULLSCREEN : 0);
    if (!SDL_CreateWindowAndRenderer(TITLE, 1280, 800, fl, &u.win, &u.ren)) {
        fprintf(stderr, "ps2-launcher: window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(u.ren, 1);
    { /* the same controller mappings as the game (DEC-069), for the gamepad screen */
        char db[LC_PATH];
        lc_join(db, sizeof db, paths->tools, "gamecontrollerdb.txt");
        if (is_file(db)) SDL_AddGamepadMappingsFromFile(db);
        data_path(paths, db, sizeof db, "gamecontrollerdb.txt");
        if (is_file(db)) SDL_AddGamepadMappingsFromFile(db);
    }
    u.dialog_event = SDL_RegisterEvents(1);
    if (iso_arg) {
        char err[512];
        if (!check_iso(iso_arg, err, sizeof err)) message(&u, S_HOME, "Cette ISO ne convient pas.", err, playable_list());
        else save_settings(&u);
    }
    int quit = 0;
    Script sc;
    script_load(&sc);
    sc.win = SDL_GetWindowID(u.win);
    while (!quit) {
        int sa = A_NONE, ssnap = 0;
#if defined(__ANDROID__) || defined(PS2_LAUNCHER_LOG_EXPORT)
        export_logs(paths);
#endif
        if (u.screen != S_GAME && script_step(&sc, &sa, &ssnap)) break; /* paused while the game runs */
        if (sa != A_NONE && u.screen != S_GAME) act(&u, sa);
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                /* gamepad screen (DEC-072): which controller a button came from */
                u.pressed = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? e.gbutton.which : e.jbutton.which;
                u.pressed_at = SDL_GetTicks();
            }
            if ((e.type == SDL_EVENT_JOYSTICK_ADDED || e.type == SDL_EVENT_JOYSTICK_REMOVED) && u.screen == S_PADS) {
                list_pads(&u);
                if (u.sel > u.npads) u.sel = u.npads;
            }
            if (e.type == SDL_EVENT_QUIT) quit = 1;
            else if (e.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(e.gdevice.which);
            else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data && (u.screen == S_MODS || (u.screen == S_PICK && u.pick_zip))) {
                import_pack(&u, e.drop.data); /* DEC-073 */
            } else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data && u.screen != S_BUILD && u.screen != S_GAME) {
                snprintf(u.folder, sizeof u.folder, "%s", e.drop.data);
                lc_parent(u.folder);
                choose_iso(&u, e.drop.data);
            } else if (e.type == u.dialog_event) {
                char* path = (char*)e.user.data1;
                if (path && u.screen == S_PICK) {
                    lc_slashes(path);
                    if (u.pick_zip) import_pack(&u, path);
                    else choose_iso(&u, path);
                }
                SDL_free(path);
            } else if (u.screen != S_GAME && u.screen != S_BUILD &&
                       (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_MOTION ||
                        e.type == SDL_EVENT_MOUSE_WHEEL)) {
                /* DEC-109: mouse and touch (Android turns a finger into the
                 * mouse): tap = choose, drag or wheel = move in the list */
                SDL_ConvertEventToRenderCoordinates(u.ren, &e);
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
                    u.down = 1;
                    u.dragged = 0;
                    u.drag_y = e.button.y;
                } else if (e.type == SDL_EVENT_MOUSE_MOTION && u.down) {
                    while (e.motion.y - u.drag_y >= 10.0f) { act(&u, A_UP); u.drag_y += 10.0f; u.dragged = 1; }
                    while (e.motion.y - u.drag_y <= -10.0f) { act(&u, A_DOWN); u.drag_y -= 10.0f; u.dragged = 1; }
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && u.down) {
                    u.down = 0;
                    if (!u.dragged) tap(&u, e.button.y);
                } else if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0.0f) {
                    act(&u, e.wheel.y > 0 ? A_UP : A_DOWN);
                }
            } else if (u.screen != S_GAME) {
                int a = action_of(&e);
                if (a != A_NONE) act(&u, a);
            }
        }
        if (u.screen == S_BUILD) {
            const int was = u.b.state;
            build_tick(&u.paths, &u.b);
            if (u.b.state != was) /* DEC-168: each step with its time */
                fprintf(stderr, "ps2-launcher: step build %d -> %d after %llu ms: %s\n", was, u.b.state, (unsigned long long)(SDL_GetTicks() - u.b.started),
                        u.b.state == B_FAILED ? u.b.error : u.b.status);
            if (u.b.state == B_DONE) {
                build_end(&u.b);
                if (u.play_after_build) play(&u);
                else message(&u, S_HOME, "Le jeu est compile.", u.b.status, NULL);
            } else if (u.b.state == B_FAILED) {
                build_end(&u.b);
                char lf[LC_PATH];
#if defined(__ANDROID__)
                snprintf(lf, sizeof lf, "Journal : Download/DBZ-Budokai/build-log.txt"); /* DEC-113 */
#else
                data_path(&u.paths, lf, sizeof lf, "build.log");
#endif
                if (u.b.sha[0] && !lc_game_dump_known(u.b.game, u.b.sha)) message(&u, S_HOME, "Cette ISO est refusee.", u.b.error, u.b.status); /* DEC-177 */
                else message(&u, S_HOME, "La compilation a echoue.", u.b.error, lf);
            }
        }
        if (u.screen == S_GAME) {
            int code = 0;
            if (proc_done(&u.game, &code)) {
                if (g_log) SDL_CloseIO(g_log);
                g_log = NULL;
                SDL_ShowWindow(u.win);
                SDL_RaiseWindow(u.win);
                read_run_status(&u);
                u.screen = S_HOME;
                u.sel = 0;
                if (code == 7) /* DEC-070: the card folder is in use */
                    message(&u, S_HOME, "Le jeu est deja lance.", "Une seule partie a la fois, pour proteger ta sauvegarde.", NULL);
                else if (code != 0 && code != 5) {
                    char m[96], lf[LC_PATH];
                    snprintf(m, sizeof m, "Le jeu s'est arrete (code %d).", code);
                    data_path(&u.paths, lf, sizeof lf, "game.log");
                    message(&u, S_HOME, m, "Details dans le journal :", lf);
                }
            } else {
                SDL_Delay(20);
                continue;
            }
        }
        if (ssnap) { u.snap_next = script_snap; u.snap_user = &sc; }
        draw(&u);
    }
    if (u.screen == S_BUILD) build_end(&u.b);
    if (u.game.p) proc_kill(&u.game);
    SDL_free(u.ents);
    SDL_DestroyRenderer(u.ren);
    SDL_DestroyWindow(u.win);
    return 0;
}

#if defined(__ANDROID__)
/* DEC-118: an app's stderr goes nowhere on Android; the launcher's messages
 * go to logcat and to Download/DBZ-Budokai/launcher-log.txt (readable on the
 * phone) / FR : les messages du lanceur vont dans logcat et dans un fichier
 * lisible sur le telephone */
static int log_read_fd = -1;
static int SDLCALL log_pump(void* user) {
    FILE* f = (FILE*)user;
    char buf[1024];
    ssize_t n;
    while ((n = read(log_read_fd, buf, sizeof buf - 1)) > 0) {
        buf[n] = 0;
        __android_log_write(ANDROID_LOG_INFO, "ps2-launcher", buf); /* not SDL_Log: it may write to stderr too */
        if (f) { fputs(buf, f); fflush(f); }
    }
    return 0;
}
static void android_log_setup(void) {
    int fd[2];
    if (pipe(fd) != 0) return;
    char dl[LC_PATH], dir[LC_PATH], path[LC_PATH];
    lc_join(dl, sizeof dl, home_folder(), "Download");
    lc_join(dir, sizeof dir, dl, "DBZ-Budokai");
    SDL_CreateDirectory(dir);
    lc_join(path, sizeof path, dir, "launcher-log.txt");
    FILE* f = fopen(path, "w"); /* NULL without the storage permission yet: logcat only */
    log_read_fd = fd[0];
    dup2(fd[1], STDERR_FILENO);
    close(fd[1]);
    setvbuf(stderr, NULL, _IOLBF, 0);
    SDL_Thread* t = SDL_CreateThread(log_pump, "log", f);
    if (t) SDL_DetachThread(t);
}
#endif

int main(int argc, char** argv) {
#if defined(__ANDROID__)
    argv = ps2_android_take_env(&argc, argv); /* before anything reads the variables */
    android_log_setup();
    fprintf(stderr, "ps2-launcher: %s started\n", PS2_VERSION);
#endif
    const char* iso = NULL;
    int mode = 0; /* 0 window, 1 build, 2 toolchain check */
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--iso") == 0 && i + 1 < argc) iso = argv[++i];
        else if (strcmp(argv[i], "--build") == 0 && i + 1 < argc) { iso = argv[++i]; mode = 1; }
        else if (strcmp(argv[i], "--check-toolchain") == 0) mode = 2;
        else {
            fprintf(stderr, "usage: ps2-launcher [--iso FILE | --build FILE | --check-toolchain]\n");
            return 2;
        }
    }
    SDL_SetAppMetadata(TITLE, PS2_VERSION, "ps2-native.dbz-budokai");
    if (!SDL_Init(mode == 0 ? SDL_INIT_VIDEO | SDL_INIT_GAMEPAD : 0)) {
        fprintf(stderr, "ps2-launcher: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    Paths paths;
    char err[512];
    int rc;
    if (!find_paths(&paths, err, sizeof err)) { fprintf(stderr, "ps2-launcher: %s\n", err); rc = 1; }
    else if (mode == 1) rc = headless_build(&paths, iso);
    else if (mode == 2) rc = check_toolchain(&paths);
    else rc = run_ui(&paths, iso);
    SDL_Quit();
    return rc;
}
