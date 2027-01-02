/* FR : Programme ps2-game : charge le jeu recompilé, fenêtre, fils EE / VU / GS, réglages du menu du jeu. */
/* Runs a recompiled EE program natively.
 *
 * Usage: runner <image.bin> <entry-hex> [display.ppm]
 * The module (ps2_module_functions) is linked in. The image file holds the
 * executable's loadable segments (ps2-recomp --image-out). Kernel services
 * are the native HLE of ps2_kernel.c (threads on native stacks, interrupts,
 * VSync on the guest clock: DEC-018); debug-port text goes to stdout. DMA,
 * GIF and GS registers are the native data path of ps2_hw.c / ps2_gs.c; at
 * exit the displayed picture is written to display.ppm if given, and the GS
 * statistics go to stderr. Primitives are drawn by the renderer named by
 * PS2_RUNNER_RENDERER (DEC-056): "cpu" (CPU renderer, always built in),
 * "vulkan" (only when built with -DPS2_RUNNER_VK: lavapipe, or the GPU if
 * PS2_VK_HARDWARE=1; exit 77 if no Vulkan device) or "none" (primitives
 * only counted). Unset: "vulkan" when built with it, falling back to "cpu"
 * if no Vulkan device exists, else "none". Built
 * with -DPS2_RUNNER_WINDOW, the picture is shown live in a window at every
 * guest VBLANK, paced to the console's display rate (DEC-028; PS2_RUNNER_PACE=0
 * turns pacing off); closing the window (Escape or the close button) stops
 * the run (exit status 5). At the end the final picture stays until the
 * window is closed (PS2_RUNNER_HOLD=0: not kept). The IOP side of SIF is native
 * (ps2_iop.c, DEC-019); built with -DPS2_RUNNER_DISC, its services read
 * the disc image named by the PS2_RUNNER_ISO environment variable. Built
 * with -DPS2_RUNNER_INPUT (SDL3), the host keyboard and first gamepad feed
 * the DualShock 2 of port 0 and its motors drive the gamepad's rumble
 * (DEC-027, default mapping of ps2_input.c; PS2_RUNNER_INPUT=0: none). The sound the native drivers
 * produce (DEC-041) is written to the WAV file named by PS2_RUNNER_WAV, and
 * built with -DPS2_RUNNER_AUDIO (SDL3) played on the default device
 * (PS2_RUNNER_AUDIO=0: not played).
 * PS2_RUNNER_THREADS=1: VIF1/VU1 and the GS run on host worker threads
 * (ps2_pipe.h; the window then shows each picture one VBLANK later).
 * PS2_RUNNER_FRAME_SUMS=file: one line per VBLANK with a checksum of the
 * displayed picture (comparison of the two modes, frame by frame).
 * PS2_RUNNER_SNAP_DIR=dir: the displayed picture is also written as
 * dir/fNNNNNN.ppm every PS2_RUNNER_SNAP_EVERY VBLANKs (default 60), from
 * VBLANK PS2_RUNNER_SNAP_FROM (default 0), to look
 * at a long scripted run (menus, fights) afterwards.
 * PS2_VK_NO_INTERLOCK=1: the Vulkan renderer orders overlapping primitives
 * with barriers, as on GPUs without the pixel interlock (AMD), for tests.
 * PS2_RUNNER_RAM_DUMP=file: EE main memory written at exit (diagnostics).
 * PS2_RUNNER_SAMPLE=file: sampling profile of the process (DEC-124,
 * tools/profile/sample_report.py); PS2_RUNNER_SAMPLE_FROM=n: from VBLANK n.
 * PS2_RUNNER_POKE=addr=value,...: words written into EE memory at every
 * VBLANK (diagnostics: trying a value the game keeps in memory).
 * PS2_RUNNER_TEXTURE_PACK=file.zip: textures replaced by a community pack,
 * PS2_RUNNER_TEXTURE_EXPORT=dir: textures written to dir as <name>.png to
 * make packs (DEC-073, Vulkan renderer only; set by the launcher).
 * PS2_RUNNER_TEXTURE_CACHE_MB=N: memory for the pack's decoded textures
 * (ISSUE-120; default a quarter of the RAM, within the ceiling of
 * engine/platform/ps2_hwconfig.h, DEC-135; N is used as is). PS2_RUNNER_TEXTURE_WAIT=1:
 * start the game once the pack is decoded (tests that must not depend on
 * how fast the background decoding goes).
 * PS2_RUNNER_TEXTURE_USAGE=file: usage list of the pack's textures (DEC-132,
 * set by the launchers, one per game in the player's data dir): read at
 * start (textures drawn before are decoded first, memory sized from them),
 * written every minute and at exit. Never written when absent.
 * PS2_RUNNER_TEXTURE_NAMING_LOG=file: one line per texture named by hashing
 * (DEC-133, development: what the game makes the renderer name again).
 * PS2_RUNNER_MAX_SCALE=N: replaces the hardware profile's limit of the
 * native resolution (0: none; tests and measures, DEC-122).
 * PS2_RUNNER_SCALE_AT=V:N,...: internal scale N from VBLANK V (tests of
 * the adaptive scale changes, DEC-070; worker threads only).
 * PS2_RUNNER_TEXTURE_UPSCALE=N[,standard|digital]: HD textures, the game's
 * textures upscaled N times (2..8) on the host (DEC-096, GPU renderers;
 * tests only since DEC-101: HD textures are made as mods by dbz-studio).
 * PS2_RUNNER_MODS_DIR=dir, PS2_RUNNER_MODS_STATE=mods.ini: mods (DEC-101,
 * runtime/ps2_mods.h): memory patches at each VBLANK, AFS files replaced on
 * the disc, texture packs; PS2_RUNNER_GAME_ID=SLPS-25174: mods made for
 * another game ("game" in mod.json) are skipped. Set by the launcher.
 * Built with -DPS2_RUNNER_GAMELIB (Linux), the module and the VU1 images are
 * not linked in: they are loaded at start from the shared library named by
 * PS2_RUNNER_GAMELIB (the game recompiled on the user's machine, DEC-063);
 * the executable exports the runtime the library calls (-rdynamic).
 * Exit status: the program's Exit() status, or 100 + fault kind. */
#if defined(__linux__) && !defined(__ANDROID__)
#define _POSIX_C_SOURCE 200809L /* strict C (Linux): fileno, refused by recent compilers otherwise */
#endif
#include "host/ps2_measure.h"
#include "runtime/ps2_hw.h"
#include "runtime/ps2_pipe.h"
#include "platform/ps2_fiber.h"
#include "platform/ps2_thread.h"

#include <stdatomic.h>
#include <math.h>
#include "runtime/ps2_iop.h"
#include "runtime/ps2_iop_cri.h"
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop_sdr.h"
#include "runtime/ps2_iop_mc.h"
#include "runtime/ps2_iop_pad.h"
#ifdef PS2_RUNNER_DISC
#include "iso/ps2_disc.h"
#endif
#ifdef PS2_RUNNER_MODS
#include "platform/ps2_mods_scan.h" /* mods (DEC-101) */
#endif
#ifdef PS2_RUNNER_DISC
#include "platform/ps2_mcard_store.h" /* memory card images (DEC-035) */
#endif
#include "runtime/ps2_kernel.h"
#include "graphics/ps2_gs_sw.h" /* CPU renderer (DEC-056) */
#ifdef PS2_RUNNER_VK
#include "graphics/ps2_gpu.h" /* primitives drawn by the GPU renderer (phase 5.2, DEC-079) */
#include "graphics/ps2_upscale.h" /* HD textures (DEC-096) */
#endif
#ifdef PS2_RUNNER_WINDOW
#ifdef PS2_RUNNER_GRAFTS
#include "dbz_budokai/dbz_trophies.h" /* DEC-194 */
#include "dbz_budokai/dbz_graft_page.h"
#include "dbz_budokai/dbz_exit.h" /* DEC-201 */
#include "dbz_budokai/dbz_language.h" /* DEC-202 */
#include "host/ps2_toast.h" /* DEC-199 */
#include "dbz_budokai/dbz_graft.h" /* native grafts of SLPS-25174 (DEC-076) */
#ifdef PS2_RUNNER_DISC
#include "dbz_budokai/dbz_texplaces.h"
#include "dbz_budokai/dbz_pctext.h" /* DEC-210 */
#include "dbz_budokai/dbz_opening.h" /* DEC-212 */
#include "dbz_budokai/dbz_padpage.h" /* DEC-214 */
#include "dbz_budokai/dbz_draw3d.h" /* native 3D drawing (DEC-145) */ /* pack PNGs named by their place on the disc (ISSUE-119) */
#endif
#endif
#include "platform/ps2_live.h" /* live presentation in an SDL3 window (DEC-028) */
#include "platform/ps2_hwprofile.h" /* DEC-122: hardware detection and profile */
#include "platform/ps2_debug.h"     /* DEC-147: diagnostic log (PS2_DEBUG) */
#include "platform/ps2_hwconfig.h" /* DEC-135: hardware resource configuration (budgets) */
#include "platform/ps2_window.h" /* display settings (DEC-062) */
#endif
#include "input/ps2_input.h" /* ps2_input_swap_confirm (DEC-110) */
#ifdef PS2_RUNNER_WINDOW
#include "platform/ps2_sampler.h" /* DEC-124: sampling profiler (development tool) */
#endif
#ifdef PS2_RUNNER_INPUT
#include "platform/ps2_host_input.h" /* host keyboard and gamepad -> DualShock 2 (DEC-027) */
#include "input/ps2_touch.h" /* on-screen touch controls (DEC-110) */
#endif
#ifdef PS2_RUNNER_AUDIO
#include "platform/ps2_audio.h" /* host sound output (DEC-041) */
#include "platform/ps2_pad_speaker.h" /* DEC-215 */
#endif
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h> /* timespec_get (runner_step, DEC-168) */
#if !defined(_WIN32)
#include <sys/resource.h> /* getrusage (DEC-117) */
#include <unistd.h>       /* dup2 (runner_open_log, DEC-143) */
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> /* MultiByteToWideChar (runner_open_log, DEC-143) */
#include <io.h>      /* _dup2, _fileno */
#endif
#if defined(__ANDROID__)
/* DEC-109: libps2game.so; main becomes SDL_main, run by GameActivity
 * (and by the launcher for --check-lib) */
#include <SDL3/SDL_main.h>
#include <unistd.h>
#include "platform/ps2_android_args.h"
#endif

#ifdef PS2_RUNNER_GAMELIB
/* game module and VU1 images from a shared library (DEC-063): game.so
 * (dlopen) on Linux, game.dll (LoadLibrary) on Windows, where the library
 * imports the runtime from this executable through its import library */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static void* lib_open(const char* path, char* err, size_t err_size) {
    wchar_t w[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, (int)(sizeof w / sizeof w[0]))) {
        snprintf(err, err_size, "invalid path");
        return NULL;
    }
    HMODULE h = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) snprintf(err, err_size, "LoadLibrary error %lu", (unsigned long)GetLastError());
    return (void*)h;
}
static void* lib_sym(void* h, const char* name) {
    /* the tables are data: the FARPROC is the address of the object */
    FARPROC f = GetProcAddress((HMODULE)h, name);
    void* p;
    memcpy(&p, &f, sizeof p);
    return p;
}
#else
#include <dlfcn.h>
static void* lib_open(const char* path, char* err, size_t err_size) {
    void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) snprintf(err, err_size, "%s", dlerror());
    return h;
}
static void* lib_sym(void* h, const char* name) { return dlsym(h, name); }
#endif
static const Ps2FuncEntry* gl_funcs;
static size_t gl_func_count;
static uint32_t gl_code_variants;
#ifdef PS2_RUNNER_VU1
static const Ps2VuImage* gl_vu1;
static size_t gl_vu1_count;
#endif
static int load_gamelib(void) {
    const char* path = getenv("PS2_RUNNER_GAMELIB");
    if (!path || !*path) { fprintf(stderr, "runner: PS2_RUNNER_GAMELIB is not set\n"); return 0; }
    char err[512];
    void* h = lib_open(path, err, sizeof err);
    if (!h) { fprintf(stderr, "runner: cannot load %s: %s\n", path, err); return 0; }
    const Ps2FuncEntry* f = (const Ps2FuncEntry*)lib_sym(h, "ps2_module_functions");
    const size_t* n = (const size_t*)lib_sym(h, "ps2_module_function_count");
    if (!f || !n) { fprintf(stderr, "runner: %s holds no game module\n", path); return 0; }
    gl_funcs = f;
    gl_func_count = *n;
    const uint32_t* cv = (const uint32_t*)lib_sym(h, "ps2_module_code_variants"); /* DEC-130, absent before */
    gl_code_variants = cv ? *cv : 0;
#ifdef PS2_RUNNER_VU1
    const Ps2VuImage* v = (const Ps2VuImage*)lib_sym(h, "ps2_vu1_images");
    const size_t* vn = (const size_t*)lib_sym(h, "ps2_vu1_image_count");
    if (!v || !vn) { fprintf(stderr, "runner: %s holds no VU1 images\n", path); return 0; }
    gl_vu1 = v;
    gl_vu1_count = *vn;
#endif
    fprintf(stderr, "runner: game library %s (%zu functions)\n", path, gl_func_count);
    return 1; /* never closed: the code runs until exit */
}
#define RUNNER_FUNCS gl_funcs
#define RUNNER_FUNC_COUNT gl_func_count
#define RUNNER_CODE_VARIANTS gl_code_variants
#define RUNNER_VU1 gl_vu1
#define RUNNER_VU1_COUNT gl_vu1_count
#else
#ifdef PS2_RUNNER_VU1
/* VU1 microprograms recompiled by ps2-vurecomp from the same executable */
extern const Ps2VuImage ps2_vu1_images[];
extern const size_t ps2_vu1_image_count;
#endif
extern const Ps2FuncEntry ps2_module_functions[];
extern const size_t ps2_module_function_count;
#define RUNNER_FUNCS ps2_module_functions
#define RUNNER_FUNC_COUNT ps2_module_function_count
#if defined(__GNUC__) || defined(__clang__)
extern const uint32_t ps2_module_code_variants __attribute__((weak)); /* DEC-130, absent in older modules */
#define RUNNER_CODE_VARIANTS (&ps2_module_code_variants ? ps2_module_code_variants : 0u)
#else
#define RUNNER_CODE_VARIANTS 0u
#endif
#define RUNNER_VU1 ps2_vu1_images
#define RUNNER_VU1_COUNT ps2_vu1_image_count
#endif

#ifdef PS2_RUNNER_VU1
/* DEC-145: the native computation of the game's model program, compared
 * with the recompiled microprogram after each of its runs */
static int32_t draw3d_image = -1; /* PS2_DRAW3D_CHECK: the program with lights only */
enum { DRAW3D_IMAGES = 256 };
static uint8_t draw3d_program[DRAW3D_IMAGES]; /* by image: 1 + index in dbz_draw3d_programs, 0: not done natively */
static const Dbz3dProgram* draw3d_of(int32_t image) {
    return image >= 0 && image < DRAW3D_IMAGES && draw3d_program[image] ? &dbz_draw3d_programs[draw3d_program[image] - 1] : NULL;
}
static void draw3d_after_run(void* user, Ps2Vu* v, int32_t image, uint32_t pc) {
    (void)user;
    if (image == draw3d_image) dbz_draw3d_check(v->mem, v->top, pc);
}

/* DEC-153: the model program done natively (default; PS2_NATIVE_VU=0 runs
 * the recompiled program), or both ways and compared (=check) */
enum { NATIVE_QW = 1 + 3 * DBZ3D_BATCH_MAX + 4 };
static uint8_t native_out[16 * NATIVE_QW];
static void native_emit(void* user, const uint8_t* q, size_t n) { ps2_vu_send((Ps2Vu*)user, q, n); }
static int native_vu_run(void* user, Ps2Vu* v, int32_t image, uint32_t pc) {
    (void)user;
    const Dbz3dProgram* const prog = draw3d_of(image);
    if (!prog) return 0;
    Dbz3dRunState st = {v->tpc, v->vi[13]};
    if (!dbz_draw3d_run(prog, v->mem, v->top, pc, (const uint32_t(*)[4])v->vf, &st, native_emit, v, native_out, NATIVE_QW)) return 0;
    v->tpc = st.tpc;
    v->vi[13] = st.vi13;
    if (pc == 0x40u) memset(v->vf[31], 0, 16); /* the entry clears vf31 */
    return 1;
}
static struct {
    uint8_t mem[PS2_VU1_MEM];
    uint32_t vf[32][4];
    Dbz3dRunState st;
    uint32_t top, pc;
    int on;
    uint8_t* prog;
    uint8_t* nat;
    size_t np, nn, cap;
} vucheck;
static void vucheck_add(uint8_t* buf, size_t* n, const uint8_t* q, size_t k) {
    if (*n + k > vucheck.cap) k = *n < vucheck.cap ? vucheck.cap - *n : 0;
    memcpy(buf + 16u * *n, q, 16u * k);
    *n += k;
}
static void vucheck_tap(void* user, const uint8_t* q, size_t n) {
    (void)user;
    if (vucheck.on) vucheck_add(vucheck.prog, &vucheck.np, q, n);
}
static void vucheck_emit(void* user, const uint8_t* q, size_t n) {
    (void)user;
    vucheck_add(vucheck.nat, &vucheck.nn, q, n);
}
static int vucheck_before(void* user, Ps2Vu* v, int32_t image, uint32_t pc) {
    (void)user;
    if (!draw3d_of(image)) return 0;
    memcpy(vucheck.mem, v->mem, sizeof vucheck.mem);
    memcpy(vucheck.vf, v->vf, sizeof vucheck.vf);
    vucheck.st.tpc = v->tpc;
    vucheck.st.vi13 = v->vi[13];
    vucheck.top = v->top;
    vucheck.pc = pc;
    vucheck.np = vucheck.nn = 0;
    vucheck.on = 1;
    return 0; /* the program runs */
}
static void vucheck_after(void* user, Ps2Vu* v, int32_t image, uint32_t pc) {
    (void)user;
    (void)pc;
    const Dbz3dProgram* const prog = draw3d_of(image);
    if (!prog || !vucheck.on) return;
    vucheck.on = 0;
    if (!dbz_draw3d_run(prog, vucheck.mem, vucheck.top, vucheck.pc, (const uint32_t(*)[4])vucheck.vf, &vucheck.st, vucheck_emit,
                        NULL, native_out, NATIVE_QW))
        return; /* not a batch the native run takes (setup, ...) */
    dbz_draw3d_compare((int)(prog - dbz_draw3d_programs), vucheck.prog, vucheck.np, vucheck.nat, vucheck.nn);
    if (vucheck.st.tpc != v->tpc)
        fprintf(stderr, "native vu check: tpc %x, program %x\n", vucheck.st.tpc, v->tpc);
    if (memcmp(vucheck.mem + 16u * 72u, v->mem + 16u * 72u, 48) || memcmp(vucheck.mem + 16u * 155u, v->mem + 16u * 155u, 16) ||
        memcmp(vucheck.mem + 16u * 66u, v->mem + 16u * 66u, 16) || memcmp(vucheck.mem + 16u * 70u, v->mem + 16u * 70u, 16))
    {
        static int shown;
        for (uint32_t q = 66u; q <= 155u && shown < 6; ++q)
            if ((q == 66u || q == 70u || (q >= 72u && q <= 74u) || q == 155u) && memcmp(vucheck.mem + 16u * q, v->mem + 16u * q, 16)) {
                const uint32_t* x = (const uint32_t*)(vucheck.mem + 16u * q);
                const uint32_t* y = (const uint32_t*)(v->mem + 16u * q);
                fprintf(stderr, "native vu check: qw %u pc %x native %08x %08x %08x %08x program %08x %08x %08x %08x\n", q, vucheck.pc,
                        x[0], x[1], x[2], x[3], y[0], y[1], y[2], y[3]);
                ++shown;
            }
    }
}
#endif

static jmp_buf jb;
/* ISSUE-141: MinGW-w64's setjmp records the frame, and its longjmp then has
 * Windows unwind the stack (RtlUnwindEx). With GCC that unwind faulted inside
 * ntdll at every stop (crash.log, DEC-147). Everything between setjmp and
 * longjmp here is C with nothing to clean up: a NULL frame restores the
 * registers without unwinding. llvm-mingw builds already stopped cleanly. */
#if defined(__MINGW64__) && defined(__x86_64__) && !defined(__clang__)
#define RUNNER_SETJMP(b) _setjmp((b), NULL)
#else
#define RUNNER_SETJMP(b) setjmp(b)
#endif
static int fault_kind;
static uint32_t fault_pc, fault_addr;
static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) {
    (void)c;
    fault_kind = kind;
    fault_pc = pc;
    fault_addr = addr;
    longjmp(jb, 1);
}
/* sound output (DEC-041): WAV file (16-bit stereo 48 kHz) and / or SDL3 */
typedef struct RunnerAudio {
    FILE* wav;
    uint64_t frames;
#ifdef PS2_RUNNER_AUDIO
    Ps2Audio* host;
#endif
} RunnerAudio;
static void wav_header(FILE* f, uint64_t frames) {
    uint32_t data = (uint32_t)(frames * 4u);
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
                     0x80, 0xbb, 0, 0, 0x00, 0xee, 0x02, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0}; /* PCM, 2 ch, 48000 Hz, 192000 B/s */
    uint32_t riff = data + 36u;
    for (int i = 0; i < 4; ++i) { h[4 + i] = (uint8_t)(riff >> (8 * i)); h[40 + i] = (uint8_t)(data >> (8 * i)); }
    fwrite(h, 1, sizeof h, f);
}
static void runner_audio_out(void* user, const int16_t* lr, uint32_t n) {
    RunnerAudio* r = (RunnerAudio*)user;
    r->frames += n;
#ifdef PS2_RUNNER_GRAFTS
    /* DEC-199: the chime of a trophy, added to a copy of the sound */
    static int16_t mixed[2 * 4096];
    if (n <= 4096 && dbz_language_busy()) { /* DEC-202: the unseen screen is not heard */
        memset(mixed, 0, (size_t)n * 4u);
        lr = mixed;
    } else if (n <= 4096 && ps2_toast_sounding()) {
        memcpy(mixed, lr, (size_t)n * 4u);
        if (ps2_toast_mix(mixed, n)) lr = mixed;
    }
#endif
    if (r->wav)
        for (uint32_t i = 0; i < 2u * n; ++i) { uint8_t b[2] = {(uint8_t)lr[i], (uint8_t)((uint16_t)lr[i] >> 8)}; fwrite(b, 1, 2, r->wav); }
#ifdef PS2_RUNNER_AUDIO
    if (r->host) ps2_audio_push(r->host, lr, n);
#endif
}
/* DEC-162: the game's code runs on fibers; on Android the SDL calls that go
 * through Java (gamepad detection of the event pump, rumble, full screen)
 * must run on the thread's own stack, or the Java VM refuses them
 * (StackOverflowError left pending: no gamepad plugged in while playing,
 * abort in a debuggable build). Elsewhere: plain calls.
 * FR : sous Android, les appels SDL qui passent par Java quittent la fibre. */
#if defined(__ANDROID__)
#define RUNNER_ON_MAIN(fn, arg) ps2_fiber_on_main(fn, arg)
#else
#define RUNNER_ON_MAIN(fn, arg) fn(arg)
#endif
#ifdef PS2_RUNNER_WINDOW
typedef struct PresentCall { Ps2Live* l; uint8_t** swap; size_t* cap; const uint8_t* rgba; uint32_t w, h; int pal, ok; } PresentCall;
static void present_swap_fn(void* p) { PresentCall* a = (PresentCall*)p; a->ok = ps2_live_present_swap(a->l, a->swap, a->cap, a->w, a->h, a->pal); }
static void present_fn(void* p) { PresentCall* a = (PresentCall*)p; a->ok = ps2_live_present(a->l, a->rgba, a->w, a->h, a->pal); }
#endif
#ifdef PS2_RUNNER_INPUT
typedef struct RunnerInput {
    Ps2HostInput* host; /* NULL: no SDL gamepad subsystem (keyboard state still read) */
    Ps2InputMap map;
    uint64_t samples;
#ifdef PS2_RUNNER_DISC
    DbzPad pad;     /* DEC-211: whose buttons the game shows */
    uint8_t keyboard; /* the keyboard was used last */
    uint8_t icons;  /* 0: the game's own pictures */
    char start;     /* letter of the key for START, 0: Enter */
    uint8_t touch;  /* DEC-222: bit 0 the pad has a touchpad, bit 1 it is pressed */
    uint8_t found;  /* DEC-214: DBZ_PAD_* recognised */
    int speaker_of; /* DEC-215: 4 DualShock 4, 5 DualSense, 0 none */
    uint8_t* ram;
#endif
} RunnerInput;
#ifdef PS2_RUNNER_DISC
static RunnerInput* pad_page_input; /* DEC-214 */
#endif
/* pad driver VBLANK: motors of the previous poll to the rumble, then a new sample */
#ifdef PS2_RUNNER_DISC
static int pad_swapped(void);
/* DEC-211: gamepad or keyboard, the last one used */
static void pad_icons(RunnerInput* r, const Ps2HostState* h) {
    static const uint8_t kind[] = {DBZ_PAD_ORIGINAL, DBZ_PAD_XBOX360, DBZ_PAD_XBOX, DBZ_PAD_PS4, DBZ_PAD_PS5, DBZ_PAD_SWITCH, DBZ_PAD_ABXY, DBZ_PAD_GENERIC, DBZ_PAD_ORIGINAL};
    static const uint8_t bit_of[DBZ_BTN_COUNT] = {14, 13, 15, 12, 10, 11, 8, 9, 3, 0}; /* bits of the DualShock 2's buttons */
    if (h->buttons) r->keyboard = 0;
    for (int i = 0; i < 16; ++i) if (r->map.key[i] && h->key[r->map.key[i]]) r->keyboard = 1;
#ifndef __ANDROID__
    if (!h->gamepad) r->keyboard = 1;
#endif
    DbzPad p = {0};
    p.swapped = (uint8_t)pad_swapped();
    const int family = ps2_host_input_family(r->host);
    r->found = r->keyboard ? DBZ_PAD_KEYBOARD : kind[family];
    r->speaker_of = h->gamepad && family == PS2_PAD_PS4 ? 4 : h->gamepad && family == PS2_PAD_PS5 ? 5 : 0;
    r->start = (char)ps2_host_input_key_letter(r->map.key[3]);
    r->touch = r->keyboard || !h->touchpad ? 0 : (uint8_t)(1u | (h->buttons >> PS2_HOST_TOUCHPAD & 1u) << 1);
    p.kind = dbz_padpage_type() < 0 ? r->found : (uint8_t)dbz_padpage_type(); /* DEC-214 */
    for (int b = 0; p.kind == DBZ_PAD_KEYBOARD && b < DBZ_BTN_COUNT; ++b) {
        const int k = r->map.key[bit_of[b]];
        p.key[b] = (uint8_t)(b == DBZ_BTN_START ? DBZ_KEY_ENTER : b == DBZ_BTN_SELECT ? DBZ_KEY_BACK : ps2_host_input_key_letter(k));
    }
    r->pad = p;
}
#endif
typedef struct PadCall { RunnerInput* r; struct Ps2Ds2* d; } PadCall;
static void pad_input_fn(void* p) {
    RunnerInput* r = ((PadCall*)p)->r;
    struct Ps2Ds2* d = ((PadCall*)p)->d;
    uint16_t low, high;
    ps2_input_rumble(d, &low, &high);
    ps2_host_input_rumble(r->host, low, high);
    Ps2HostState h;
    ps2_host_input_sample(r->host, &h);
#ifdef PS2_RUNNER_WINDOW
    /* DEC-110: touch controls while no gamepad is connected */
    ps2_window_touch_gamepad(ps2_host_input_count(r->host) > 0);
    ps2_touch_merge(ps2_window_touch_state(), &h);
#endif
#ifdef PS2_RUNNER_DISC
    if (r->icons) pad_icons(r, &h);
#endif
    ps2_input_apply(&r->map, &h, &d->in);
    ++r->samples;
}
static void runner_pad_input(void* user, int port, struct Ps2Ds2* d) {
    PadCall a = {(RunnerInput*)user, d};
    if (port != 0 || !a.r->host) return;
    RUNNER_ON_MAIN(pad_input_fn, &a);
#ifdef PS2_RUNNER_DISC
    if (a.r->icons) dbz_pctext_pad(&a.r->pad, a.r->ram, PS2_RAM_SIZE);
#endif
}
#endif
/* Picture of each VBLANK: read out where the GS is (EE thread, or the GS
 * worker at the pipe's mark), checksummed and/or handed to the window. */
typedef struct RunnerFrames {
    Ps2Gs* gs;
    Ps2Hw* hw;
    Ps2Kernel* k;
    FILE* sums;
    int want;                 /* pictures needed (window or sums) */
    uint8_t* buf;             /* GS side */
    size_t cap;
    uint32_t w, h;
    /* threaded: last captured picture and its VBLANK */
    Ps2Mutex m;
    Ps2Cond done;
    uint8_t* shown;
    size_t shown_cap;
    uint32_t sw, sh;
    uint64_t captured;        /* marks done */
    uint64_t taken;           /* last mark whose picture the window took (DEC-070) */
    uint8_t* pres;            /* EE side: buffer handed to / received from the window */
    size_t pres_cap;
    const char* snap_dir;     /* PS2_RUNNER_SNAP_DIR */
    uint64_t snap_every;
    uint64_t snap_from;       /* PS2_RUNNER_SNAP_FROM: first VBLANK written */
    void* scale_gpu;          /* PS2_RUNNER_SCALE_AT (tests): renderer whose scale changes */
    uint64_t scale_at[8];
    int scale_to[8], scale_n;
#ifdef PS2_RUNNER_WINDOW
    Ps2Live* live;
    int closed;
#endif
} RunnerFrames;
static RunnerFrames frames;
static int runner_display_scale = 1; /* internal_scale of PS2_RUNNER_DISPLAY */
static const char* runner_api = NULL; /* DEC-079: graphics API of the renderer, for the presentation */

/* renderer of the display settings (PS2_RUNNER_DISPLAY), read before the
 * renderer and the window are made; "auto" without them */
static const char* runner_renderer_setting(void) {
#ifdef PS2_RUNNER_WINDOW
    const char* dcfg = getenv("PS2_RUNNER_DISPLAY");
    if (!(dcfg && *dcfg)) return "auto";
    FILE* f = fopen(dcfg, "rb");
    if (!f) return "auto";
    char text[8192];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    Ps2DisplayOptions o;
    ps2_display_defaults(&o);
    ps2_display_parse(&o, text, NULL, 0); /* the lines before a bad one apply (reported later) */
    return ps2_renderer_name(o.renderer);
#else
    return "auto";
#endif
}
#ifdef PS2_RUNNER_VK
static int runner_set_scale(void* user, int scale) { return ps2_gpu_set_scale((Ps2Gpu*)user, scale); }
/* native resolution: the picture drawn at its size on the screen */
static void runner_set_native(void* user, int w, int h) { ps2_gpu_set_native((Ps2Gpu*)user, (uint32_t)w, (uint32_t)h); }
#ifdef PS2_RUNNER_WINDOW
/* DEC-151: the renderer presents the window's pictures itself */
static int direct_kind(void* u) { return ps2_gpu_present_kind((Ps2Gpu*)u); }
static void* direct_instance(void* u) { return ps2_gpu_present_instance((Ps2Gpu*)u); }
static int direct_start(void* u, uint64_t s) { return ps2_gpu_present_start((Ps2Gpu*)u, s); }
static void direct_stop(void* u) { ps2_gpu_present_stop((Ps2Gpu*)u); }
static int direct_vsync(void* u) { return ps2_gpu_present_vsync((Ps2Gpu*)u); }
static int direct_present(void* u, const Ps2WindowView* v) {
    Ps2GpuPresent p = {v->slot, v->pixels, v->pw, v->ph, v->ow, v->oh, v->dx, v->dy, v->dw, v->dh, v->mw, v->mh, v->linear, v->vsync, v->shot};
    return ps2_gpu_present((Ps2Gpu*)u, &p);
}
#endif
#endif

/* field: CSR FIELD of the VBLANK shown (it toggles at each VBLANK start from 0) */
static int capture(Ps2Gs* gs, uint8_t** rgba, size_t* cap, uint32_t* w, uint32_t* h, uint32_t field) {
#ifdef PS2_RUNNER_WINDOW
    return ps2_live_capture(gs, rgba, cap, w, h, field);
#else
    uint32_t pw = 0, ph = 0;
    *w = *h = 0;
    if (!ps2_gs_display_field(gs, NULL, 0, &pw, &ph, field) || !pw || !ph) return 0;
    size_t px = (size_t)pw * ph;
    if (px > *cap) {
        uint8_t* p = realloc(*rgba, px * 4);
        if (p) { *rgba = p; *cap = px; }
    }
    if (px <= *cap && ps2_gs_display_field(gs, *rgba, *cap, &pw, &ph, field)) { *w = pw; *h = ph; return 1; }
    return 0;
#endif
}

#ifdef PS2_RUNNER_DISC
/* The card in port 0 and its file (DEC-061, DEC-070). card0.ps2 is the
 * card: the game's saves are written to it at once, and a file changed by
 * someone else while the game runs (the player removing, replacing or
 * putting back the save, another program) is never overwritten:
 * - removed: the card is pulled out (the game sees no card);
 * - replaced or put back (8 MB, unchanged for one check): it is inserted as
 *   a new card, which the game probes again as on the console;
 * - a save of the previous card that would overwrite it goes to
 *   card0-<date>.ps2 instead (nothing is lost).
 * Checked once a second on the EE thread, never while the game has a file
 * of the card open. */
typedef struct RunnerCard {
    Ps2Iop* iop;
    Ps2McCard slot[2];
    int cur;                 /* slot[cur] is the card (attached or not) */
    int attached;
    char dir[1024], path[1100];
    Ps2McStamp known;        /* card0.ps2 as last read or written here */
    Ps2McStamp pending;      /* a changed file waiting one more check */
    uint64_t saves, kept, swaps, removals;
} RunnerCard;
static RunnerCard rcard;

/* the card as it was before the file changed: kept in card0-<date>.ps2 */
static void card_keep(RunnerCard* r, Ps2McCard* c) {
    Ps2McTime t;
    ps2_mcard_now(&t);
    char p[1200];
    snprintf(p, sizeof p, "%s/card0-%04u%02u%02u-%02u%02u%02u.ps2", r->dir, t.year, t.month, t.day, t.hour, t.min, t.sec);
    int ok = ps2_mcard_save(c, p) == PS2_MCS_OK;
    ++r->kept;
    fprintf(stderr, "runner: memory card 0: card0.ps2 changed outside the game; the game's card %s %s\n",
            ok ? "kept as" : "could not be kept as", p);
}

static int card_busy(const RunnerCard* r) {
    if (!r->iop->mc) return 0;
    for (int i = 0; i < PS2_MC_FILES; ++i)
        if (r->iop->mc->fh[i].status && r->iop->mc->fh[i].port == 0) return 1;
    return 0;
}

/* the game saved: written to card0.ps2 at once (iop.mcard_changed) */
static void runner_mcard_changed(void* user, int port) {
    RunnerCard* r = (RunnerCard*)user;
    Ps2McCard* card = &r->slot[r->cur];
    (void)port;
    Ps2McStamp now;
    ps2_mcard_stamp(r->path, &now);
    if (!ps2_mcard_stamp_equal(&now, &r->known)) { /* not ours any more: never overwritten */
        card_keep(r, card);
        card->dirty = 0;
        return;
    }
    if (ps2_mcard_save(card, r->path) != PS2_MCS_OK) { fprintf(stderr, "runner: memory card 0 not saved\n"); return; }
    ps2_mcard_stamp(r->path, &r->known);
    if (++r->saves <= 3 || r->saves % 100 == 0) fprintf(stderr, "runner: memory card 0 saved (%llu)\n", (unsigned long long)r->saves);
}

static void card_poll(RunnerCard* r, uint64_t vblank) {
    if (!r->path[0] || vblank % 60u || card_busy(r)) return;
    Ps2McStamp now;
    ps2_mcard_stamp(r->path, &now);
    if (ps2_mcard_stamp_equal(&now, &r->known)) { memset(&r->pending, 0, sizeof r->pending); return; }
    Ps2McCard* card = &r->slot[r->cur];
    if (!now.exists) { /* removed: pulled out */
        if (r->attached) {
            if (card->dirty) card_keep(r, card);
            r->iop->mcard[0] = NULL;
            r->attached = 0;
            ++r->removals;
            fprintf(stderr, "runner: memory card 0: card0.ps2 removed, no card in port 0\n");
        }
        r->known = now;
        return;
    }
    if (now.size != PS2_MCARD_IMAGE_SIZE) return; /* being copied, or not a card: wait */
    if (!ps2_mcard_stamp_equal(&now, &r->pending)) { r->pending = now; return; } /* settled for one more check */
    Ps2McCard* next = &r->slot[r->cur ^ 1];
    ps2_mcard_free(next);
    if (ps2_mcard_load_file(next, r->path) != PS2_MCS_OK) return;
    if (r->attached && card->dirty) card_keep(r, card);
    ps2_mcard_free(card);
    r->cur ^= 1;
    r->iop->mcard[0] = next; /* another card pointer: probed as a new card */
    r->attached = 1;
    r->known = now;
    memset(&r->pending, 0, sizeof r->pending);
    ++r->swaps;
    fprintf(stderr, "runner: memory card 0: card0.ps2 changed on the disk, inserted as a new card\n");
}
#endif

static void frame_snap(const RunnerFrames* f, uint64_t n) {
    if (!f->snap_dir || !f->w || !f->h || n % f->snap_every || n < f->snap_from) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/f%06llu.ppm", f->snap_dir, (unsigned long long)n);
    FILE* o = fopen(path, "wb");
    if (!o) return;
    fprintf(o, "P6\n%u %u\n255\n", f->w, f->h);
    for (size_t i = 0; i < (size_t)f->w * f->h; ++i) fwrite(f->buf + i * 4, 1, 3, o);
    fclose(o);
}

static void frame_sum(RunnerFrames* f, uint64_t n) {
    frame_snap(f, n);
    if (!f->sums) return;
    /* DEC-126: FNV-1a over 64-bit words (8 times fewer steps than over
     * bytes: the byte-wise sum took most of the GS thread in measurements);
     * pictures of 4 bytes per pixel, an even number of pixels; the bytes
     * read in memory order on any host. FR : empreinte par mots de 64 bits. */
    uint64_t x = UINT64_C(14695981039346656037);
    const size_t bytes = (size_t)f->w * f->h * 4, words = bytes / 8;
    for (size_t i = 0; i < words; ++i) {
        uint64_t w = 0;
        for (int k = 0; k < 8; ++k) w |= (uint64_t)f->buf[i * 8 + (size_t)k] << (8 * k);
        x = (x ^ w) * UINT64_C(1099511628211);
    }
    for (size_t i = words * 8; i < bytes; ++i) x = (x ^ f->buf[i]) * UINT64_C(1099511628211);
    fprintf(f->sums, "%llu %ux%u %016llx\n", (unsigned long long)n, f->w, f->h, (unsigned long long)(f->w ? x : 0));
}

/* GS worker, at the mark of VBLANK n */
/* DEC-168: the steps of a start with their time, in the journal: which one is
 * slow, or the last one reached when the game does not come up.
 * FR : chaque etape du demarrage avec sa duree. */
static void runner_step(const char* name) {
    static double t0, last;
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    const double t = (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
    if (t0 == 0) t0 = last = t;
    fprintf(stderr, "runner: step %-18s total_ms=%.0f step_ms=%.0f\n", name, t - t0, t - last);
    last = t;
}

static void frame_mark(void* user, Ps2Gs* gs, uint64_t n) {
    if (n == 1) runner_step("first picture");
    RunnerFrames* f = (RunnerFrames*)user;
    {   /* PS2_RUNNER_CRASH_TEST=n: a fault on this thread (GS) at VBLANK n,
         * to check the crash report (crash.log, crash.dmp; ISSUE-148) */
        static long long crash_at = -2;
        if (crash_at == -2) {
            const char* v = getenv("PS2_RUNNER_CRASH_TEST");
            crash_at = v && *v ? atoll(v) : -1;
        }
        static volatile int* volatile nowhere = NULL;
        if (crash_at >= 0 && n == (uint64_t)crash_at) *nowhere = 1;
    }
#ifdef PS2_RUNNER_VK
    for (int i = 0; i < f->scale_n; ++i)
        if (f->scale_at[i] == n) ps2_gpu_set_scale((Ps2Gpu*)f->scale_gpu, f->scale_to[i]);
#endif
#ifdef PS2_RUNNER_GRAFTS
    const int hidden = dbz_language_busy(); /* DEC-202: the last picture stays (none yet) */
#else
    const int hidden = 0;
#endif
    if (!hidden) {
        capture(gs, &f->buf, &f->cap, &f->w, &f->h, (uint32_t)(n & 1u));
        frame_sum(f, n);
    }
    ps2_mutex_lock(&f->m);
#ifdef PS2_RUNNER_WINDOW
    if (f->live && !hidden) {
        /* the picture changes hands without a copy (DEC-070): 10 MB at 3x */
        uint8_t* p = f->shown;
        size_t c = f->shown_cap;
        f->shown = f->buf;
        f->shown_cap = f->cap;
        f->buf = p;
        f->cap = c;
        f->sw = f->w;
        f->sh = f->h;
    }
#endif
    f->captured = n;
    ps2_cond_broadcast(&f->done);
    ps2_mutex_unlock(&f->m);
}

/* PS2_RUNNER_POKE=addr=value,...: 32-bit words written into EE memory at
 * every VBLANK (diagnostics: trying a value the game keeps in memory). */
static void poke_vblank(Ps2Ctx* c) {
    static int init;
    static uint32_t n, addr[16], val[16];
    if (!init) {
        init = 1;
        const char* v = getenv("PS2_RUNNER_POKE");
        for (char* e; v && *v && n < 16; v = *e ? e + 1 : e) {
            uint32_t a = (uint32_t)strtoul(v, &e, 16) & 0x1ffffffcu;
            if (*e != '=' || a >= PS2_RAM_SIZE) break;
            addr[n] = a;
            val[n++] = (uint32_t)strtoul(e + 1, &e, 16);
        }
    }
    for (uint32_t i = 0; i < n; ++i) memcpy(c->ram + addr[i], &val[i], 4);
}

static int runner_pal60; /* DEC-130: PAL game on its 60 Hz code variant (also without grafts) */

#ifdef PS2_RUNNER_MODS
/* DEC-101: the mods found at the start; patches of the enabled ones at each VBLANK */
static Ps2Mod runner_mods[PS2_MODS_MAX];
static uint32_t runner_nmods;
static uint64_t mods_written;
static Ps2ModDisc* mod_disc;

static void mods_load(void) {
    const char* dir = getenv("PS2_RUNNER_MODS_DIR");
    if (!dir || !*dir) return;
    const char* st = getenv("PS2_RUNNER_MODS_STATE");
    char* state = st && *st ? ps2_mods_read_text(st, (size_t)1 << 20) : NULL;
    runner_nmods = ps2_mods_scan(dir, runner_mods, PS2_MODS_MAX, state, stderr);
    free(state);
    const char* game = getenv("PS2_RUNNER_GAME_ID");
    for (uint32_t i = 0; i < runner_nmods; ++i) {
        Ps2Mod* m = &runner_mods[i];
        if (m->enabled && m->game[0] && game && *game && strcmp(m->game, game) != 0) {
            fprintf(stderr, "runner: mod %s is made for %s, not %s: not used\n", m->id, m->game, game);
            m->enabled = 0;
        }
        fprintf(stderr, "runner: mod %s \"%s\" %s%s (patches=%u files=%u textures=%s)\n", m->id, m->name, m->enabled ? "on" : "off",
                m->scope == PS2_MOD_SCOPE_GAME ? ", game" : "", m->patches, m->files, m->legacy_pack ? "zip" : m->textures[0] ? m->textures : "-");
    }
}
#endif

#ifdef PS2_RUNNER_GRAFTS
/* DEC-076: the game's グラフィクス screen reads and changes the window's
 * settings (written to display.ini by ps2_live like F11). Called from the
 * guest's code, on the thread that presents the pictures. */
static int grafts;

/* the game's own rate is 50 Hz: PAL version without its 60 Hz variant */
static int pal50_rate(void) {
    /* DEC-193: Budokai 2 and 3 choose 50 or 60 Hz themselves (SetGsCrt) */
    if (dbz_graft_game() > 1) return frames.k && frames.k->pal && !frames.k->pal60;
    return dbz_graft_region() == DBZ_REGION_PAL && !runner_pal60;
}
static void graft_get(void* user, DbzSettings* s) {
    (void)user;
    Ps2DisplayOptions o;
    ps2_display_defaults(&o);
#ifdef PS2_RUNNER_WINDOW
    if (frames.live) ps2_live_options(frames.live, &o);
#endif
    s->aspect = o.widescreen >= 0 && o.widescreen < DBZ_ASPECT_COUNT ? o.widescreen : 0;
    s->renderer = o.renderer >= 0 && o.renderer < DBZ_RENDERER_COUNT ? o.renderer : 0;
    /* DEC-120: other limits show as 60 (no limit); DEC-129: PAL, 25 / 50 */
    s->fps30 = o.fps == 30 || (pal50_rate() && o.fps == 25);
    s->fullscreen = o.fullscreen;
    /* DEC-108: NATIVE (the picture drawn at its size on the screen) or OFF;
     * x2..x4 of an older display.ini show as NATIVE */
    s->scale = o.internal_scale == PS2_SCALE_OFF ? DBZ_SCALE_OFF : 0;
    s->dynamic = o.dynamic_scale != 0;
    s->res_pct = o.render_scale; /* DEC-158 */
    s->filter = o.filter >= 0 && o.filter < DBZ_FILTER_COUNT ? o.filter : 0;
    s->vsync = o.vsync != 0;
    s->hdr = o.hdr != 0;
    s->pal50 = pal50_rate();
    s->max_w = s->max_h = 0;
#ifdef PS2_RUNNER_WINDOW
    if (frames.live) ps2_live_desktop_size(frames.live, &s->max_w, &s->max_h);
#endif
    /* the closest offered size (by area) when the window was resized */
    long best = -1;
    for (int i = 0; i < DBZ_SIZE_COUNT; ++i) {
        long d = labs((long)dbz_window_sizes[i][0] * dbz_window_sizes[i][1] - (long)o.width * o.height);
        if (best < 0 || d < best) { best = d; s->size = i; }
    }
}

#ifdef PS2_RUNNER_WINDOW
typedef struct DisplayCall { Ps2Live* l; const void* o; } DisplayCall;
static void display_fn(void* p) { ps2_live_display(((DisplayCall*)p)->l, ((DisplayCall*)p)->o); }
#endif
static void graft_set(void* user, const DbzSettings* s) {
    (void)user;
#ifdef PS2_RUNNER_WINDOW
    if (!frames.live) return;
    Ps2DisplayOptions o;
    ps2_live_options(frames.live, &o);
    o.widescreen = s->aspect; /* PS2_ASPECT_* */
    o.renderer = s->renderer; /* DEC-084: read by the next start of the game */
    /* DEC-120: 30 or, from 30, auto; another limit of display.ini (45,
     * max...) is kept while the row is not changed */
    const int half = pal50_rate() ? 25 : 30; /* DEC-129: half the game's rate (PAL 60 Hz: 30, DEC-130) */
    if (s->fps30) o.fps = half;
    else if (o.fps == 30 || o.fps == 25) o.fps = PS2_FPS_AUTO;
    o.fullscreen = s->fullscreen;
    /* DEC-108: NATIVE (internal_scale = auto: the picture drawn at its size
     * on the screen) or OFF (DEC-105: the console's resolution); an x2..x4
     * of display.ini is kept while the row is not changed */
    if (s->scale == DBZ_SCALE_OFF) o.internal_scale = PS2_SCALE_OFF;
    else if (o.internal_scale == PS2_SCALE_OFF) o.internal_scale = PS2_SCALE_AUTO;
    o.dynamic_scale = s->dynamic;                                     /* DEC-105 */
    o.render_scale = s->res_pct;                                      /* DEC-158 */
    o.filter = s->filter;        /* PS2_FILTER_* */
    if (!s->vsync) o.vsync = 0;
    else if (!o.vsync) o.vsync = 1; /* DEC-120: adaptive kept when on */
    o.hdr = s->hdr;
    if (s->size >= 0 && s->size < DBZ_SIZE_COUNT) {
        o.width = dbz_window_sizes[s->size][0];
        o.height = dbz_window_sizes[s->size][1];
    }
    DisplayCall dc = {frames.live, &o};
    RUNNER_ON_MAIN(display_fn, &dc);
#else
    (void)s;
#endif
}

/* DEC-158: the size shown next to the percentage of SCALE */
static void graft_render_size(void* user, int res_pct, int* w, int* h) {
    (void)user;
    *w = *h = 0;
#ifdef PS2_RUNNER_WINDOW
    if (frames.live) ps2_live_render_size(frames.live, res_pct, pal50_rate(), w, h);
#else
    (void)res_pct;
#endif
}

/* DEC-178: this percentage draws more than the hardware profile's limit */
static int graft_over_profile(void* user, int res_pct) {
    (void)user;
#ifdef PS2_RUNNER_WINDOW
    return frames.live ? ps2_live_over_profile(frames.live, res_pct, pal50_rate()) : 0;
#else
    (void)res_pct;
    return 0;
#endif
}

/* DEC-174: the renderer in use, as the G_API row of the game's screen counts
 * them (PS2_RENDERER_*: auto, vulkan, opengl, direct3d11, cpu) */
static const char* runner_used = "none";
static const char* runner_asked = "auto"; /* display.ini or PS2_RUNNER_RENDERER */
static int graft_renderer_used(void* user) {
    (void)user;
#ifdef PS2_RUNNER_WINDOW
    for (int i = PS2_RENDERER_AUTO + 1; i <= PS2_RENDERER_CPU; ++i)
        if (strcmp(runner_used, ps2_renderer_name(i)) == 0) return i;
#endif
    return 0;
}

/* DEC-097: EXIT on the game's title menu: the game stops as when the window
 * is closed, with exit status 0 */
static int menu_quit;
static void graft_quit(void* user) {
    menu_quit = 1;
    ps2_fault((Ps2Ctx*)user, PS2_FAULT_STOP, 0, 0);
}
#endif

static int quit_by_menu(void) {
#ifdef PS2_RUNNER_GRAFTS
    return menu_quit;
#else
    return 0;
#endif
}

/* DEC-121: time spent reading the disc image (all reads, worst one), for
 * the periodic report / FR : temps passe a lire l'image du disque */
static _Atomic uint64_t disc_ns, disc_max_ns, disc_sectors;
static uint64_t ee_wait_ns; /* DEC-115: game thread waiting for the GS thread */
#ifdef PS2_RUNNER_WINDOW
/* DEC-114: a report every stats_every VBLANKs (PS2_RUNNER_STATS_EVERY; 600 =
 * about 10 s by default, DEC-134: on every system, not only on Android where
 * the game is killed without reaching the final "runner: live" line). vblanks_per_s = game speed (59.94 NTSC is
 * full speed), fps = pictures shown per second (DEC-120: after the fps
 * limit), refresh = the screen's refresh in Hz (0: unknown).
 * FR : bilan toutes les stats_every VBLANK (600, environ 10 s, par defaut
 * partout ; Android tue le jeu sans la ligne finale "runner: live").
 * vblanks_per_s = vitesse du jeu (59,94 en NTSC = pleine vitesse), fps =
 * images montrees par seconde, refresh = frequence de l'ecran. */
static uint64_t stats_every;
#ifdef PS2_RUNNER_WINDOW
static uint64_t sample_from; /* PS2_RUNNER_SAMPLE_FROM */
#endif
/* DEC-116: Android: copy of the journal in shared storage (PS2_ANDROID_LOG
 * -> PS2_ANDROID_LOG_EXPORT), refreshed with each report: the launcher,
 * paused while the game runs, cannot do it / FR : copie du journal dans
 * Download a chaque bilan (le lanceur est en pause pendant la partie) */
static void export_log(void) {
    const char* src = getenv("PS2_ANDROID_LOG");
    const char* dst = getenv("PS2_ANDROID_LOG_EXPORT");
    if (!src || !*src || !dst || !*dst) return;
    fflush(stderr);
    FILE* in = fopen(src, "rb");
    if (!in) return;
    FILE* out = fopen(dst, "wb");
    if (out) {
        char buf[16384];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0)
            if (fwrite(buf, 1, n, out) != n) break;
        fclose(out);
    }
    fclose(in);
}
/* DEC-115: where the time goes, in ms per second of the period:
 * ee_wait = game thread waiting for the GS thread (one picture ahead at most),
 * vif_idle / gs_idle = worker threads with nothing to do, gpu = GS thread
 * running work on the GPU and waiting for it (part of its busy time).
 * FR : ou passe le temps, en ms par seconde : ee_wait = fil du jeu qui attend
 * le fil GS, vif_idle / gs_idle = fils de travail sans rien a faire, gpu =
 * fil GS qui attend le GPU (compris dans son temps occupe). */
#ifdef PS2_RUNNER_VK
static Ps2Gpu* report_gpu;
#endif
#ifdef PS2_RUNNER_WINDOW
/* DEC-135: the hardware scan (once, before the texture pack is set) and the
 * budgets of the HD textures from ps2_hwconfig.h, logged on one line.
 * FR : analyse du materiel (une fois) et plafonds des textures HD. */
static Ps2HwScan runner_scan;
static Ps2HwBudget runner_budget;
static int runner_scanned;
#ifdef PS2_RUNNER_VK
static void runner_hw_scan(Ps2Gpu* g)
#else
static void runner_hw_scan(void* g)
#endif
{
    if (runner_scanned) return;
    runner_scanned = 1;
    const int on = HARDWARE_SCANNER_ENABLED ? 1 : 0;
    memset(&runner_scan, 0, sizeof runner_scan);
    if (on) {
        ps2_hw_scan_system(&runner_scan, 1);
#ifdef PS2_RUNNER_VK
        if (g) {
            Ps2GpuInfo gi;
            ps2_gpu_info(g, &gi);
            snprintf(runner_scan.gpu_name, sizeof runner_scan.gpu_name, "%s", ps2_gpu_device_name(g));
            snprintf(runner_scan.gpu_driver, sizeof runner_scan.gpu_driver, "%s", gi.driver);
            runner_scan.gpu_vendor_id = gi.vendor_id;
            runner_scan.gpu_device_id = gi.device_id;
            runner_scan.gpu_kind = ps2_gpu_kind(g);
            runner_scan.vram_mib = ps2_gpu_vram_mib(g);
            runner_scan.vram_avail_mib = gi.vram_avail_mib;
            runner_scan.vram_budget_ext = gi.has_budget;
        }
#else
        (void)g;
#endif
        runner_scan.device_class = ps2_hw_device_class(&runner_scan);
    }
    ps2_hw_budget(&runner_scan, on, MAX_RAM_USAGE_PERCENT, MAX_VRAM_USAGE_PERCENT, &runner_budget);
    if (on) {
        char line[1024];
        ps2_hw_scan_format(&runner_scan, &runner_budget, line, sizeof line);
        fprintf(stderr, "runner: hardware scan %s\n", line);
    } else {
        fprintf(stderr, "runner: hardware scan off (ps2_hwconfig.h): budgets: textures ram %llu MiB, gpu %llu MiB (%s)\n",
                (unsigned long long)runner_budget.tex_ram_mib, (unsigned long long)runner_budget.tex_vram_mib, runner_budget.why);
    }
}
#endif
/* GS thread work by origin of the data, largest first (diagnostics: which
 * drawing code of the game to make native first). Also printed with the
 * live statistics when PS2_RUNNER_GS_SOURCES=1 (the counters are then read
 * while the GS thread runs: approximate). */
static int gs_sources_live;
static void report_gs_sources(const Ps2Pipe* p) {
    const Ps2PipeSource* src = ps2_pipe_sources(p);
    uint64_t total = 0;
    int order[PS2_PIPE_SOURCES], n = 0;
    for (int i = 0; i < PS2_PIPE_SOURCES; ++i) {
        total += src[i].ns;
        if (src[i].records) order[n++] = i;
    }
    for (int i = 1; i < n; ++i) /* (a few dozen entries) */
        for (int j = i; j > 0 && src[order[j]].ns > src[order[j - 1]].ns; --j) { int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t; }
    fprintf(stderr, "runner: gs sources total_ms=%.0f\n", (double)total / 1e6);
    for (int i = 0; i < n; ++i) {
        const int s = order[i];
        char name[64];
        if (s == 0) snprintf(name, sizeof name, "registers/marks");
        else if (s == 1) snprintf(name, sizeof name, "path3 (EE)");
        else if (s == 2) snprintf(name, sizeof name, "path2 (VIF DIRECT)");
#ifdef PS2_RUNNER_VU1
        else if ((size_t)(s - 3) < RUNNER_VU1_COUNT && s < PS2_PIPE_SOURCES - 1)
            snprintf(name, sizeof name, "vu1 %s base=%x size=%u", RUNNER_VU1[s - 3].name ? RUNNER_VU1[s - 3].name : "?",
                     RUNNER_VU1[s - 3].base, RUNNER_VU1[s - 3].size);
#endif
        else snprintf(name, sizeof name, "vu1 image %d+", s - 3);
        fprintf(stderr, "runner: gs source %-44s ms=%8.0f share=%5.1f%% prims=%llu qwords=%llu records=%llu\n", name,
                (double)src[s].ns / 1e6, total ? 100.0 * (double)src[s].ns / (double)total : 0.0,
                (unsigned long long)src[s].prims, (unsigned long long)src[s].qwords, (unsigned long long)src[s].records);
    }
    }

#ifdef PS2_RUNNER_AUDIO
static Ps2Audio* report_audio; /* DEC-117: sound gaps per period */
#endif
/* DEC-168: which part of the chain holds the game back, from the time each
 * thread worked (ms per second): "none" while the game waits for its next
 * picture's time. The GS thread's time spent waiting for the GPU counts as
 * the GPU's. An indication: a thread held up by the next one looks busy. */
static const char* live_limit(double paced, double ee, double vif, double gs, double gpu) {
    if (paced > 30) return "none";
    if (vif < 0 || gs < 0) return "unknown";
    if (gs >= ee && gs >= vif) return gpu * 2 > gs ? "gpu" : "gs-thread";
    return vif > ee ? "vu1-thread" : "game-code";
}
static void live_report(RunnerFrames* f, uint64_t n) {
    static Ps2LiveStats prev;
    static Ps2PipeStats prev_ps;
    Ps2PipeStats ps = {0};
    if (f->hw->pipe) ps = ps2_pipe_stats(f->hw->pipe);
    static uint64_t prev_ns, prev_n, prev_ee, prev_vif, prev_gs, prev_gpu, prev_under, prev_disc, prev_sect, prev_drop, prev_aerr;
    uint64_t under = 0, drop = 0, aerr = 0;
    int alow = -1;
#ifdef PS2_RUNNER_AUDIO
    if (report_audio) {
        const Ps2AudioStats as = ps2_audio_stats(report_audio);
        under = as.underruns;
        drop = as.frames_dropped;
        aerr = as.errors;
        alow = ps2_audio_take_low_ms(report_audio);
    }
#endif
    const Ps2LiveStats s = ps2_live_stats(f->live);
    const uint64_t now = ps2_live_now_ns();
    uint64_t vif = 0, gs = 0, gpu = 0;
    if (f->hw->pipe) ps2_pipe_idle_ns(f->hw->pipe, &vif, &gs);
#ifdef PS2_RUNNER_VK
    if (report_gpu) gpu = ps2_gpu_submit_ns(report_gpu);
#endif
    if (prev_ns && now > prev_ns) {
    const double sec = (double)(now - prev_ns) / 1e9, ms = 1e6 * sec; /* ns -> ms per second */
    const double paced = (double)(s.waited_ns - prev.waited_ns) / ms;
    const char* limit = live_limit(paced,
                                   1000 - paced - (double)(ee_wait_ns - prev_ee + (s.show_ns - prev.show_ns) + (ps.sync_ns - prev_ps.sync_ns) +
                                                          (ps.sync_vif_ns - prev_ps.sync_vif_ns) + (ps.full_ns - prev_ps.full_ns)) / ms,
                                   f->hw->pipe ? 1000 - (double)(vif - prev_vif) / ms : -1, f->hw->pipe ? 1000 - (double)(gs - prev_gs) / ms : -1,
                                   (double)(gpu - prev_gpu) / ms);
    fprintf(stderr, "runner: live period vblank=%llu seconds=%.1f vblanks_per_s=%.1f fps=%.1f refresh=%.2f late=%llu stalls=%llu black=%llu scale=%d"
                    " | ms_per_s ee_wait=%.0f vif_idle=%.0f gs_idle=%.0f gpu=%.0f disc=%.1f | disc_worst_ms=%.1f disc_mib=%.1f | sound_gaps=%llu | show=%.0f paced=%.0f gs_read_wait=%.0f gs_reads=%llu"
                    " vif_wait=%.0f room_wait=%.0f | audio_low_ms=%d audio_dropped=%llu audio_errors=%llu | limit=%s\n",
            (unsigned long long)n, sec, (double)(n - prev_n) / sec, (double)(s.shown - prev.shown) / sec, s.refresh_mhz / 1000.0,
            (unsigned long long)(s.late - prev.late), (unsigned long long)(s.late_big - prev.late_big),
            (unsigned long long)(s.black - prev.black), s.scale, (double)(ee_wait_ns - prev_ee) / ms,
            f->hw->pipe ? (double)(vif - prev_vif) / ms : -1.0, f->hw->pipe ? (double)(gs - prev_gs) / ms : -1.0,
            (double)(gpu - prev_gpu) / ms, (double)(disc_ns - prev_disc) / ms, (double)atomic_exchange(&disc_max_ns, 0) / 1e6,
            (double)(disc_sectors - prev_sect) * 2048.0 / 1048576.0, (unsigned long long)(under - prev_under),
            (double)(s.show_ns - prev.show_ns) / ms, (double)(s.waited_ns - prev.waited_ns) / ms,
            (double)(ps.sync_ns - prev_ps.sync_ns) / ms, (unsigned long long)(ps.syncs - prev_ps.syncs),
            (double)(ps.sync_vif_ns - prev_ps.sync_vif_ns) / ms, (double)(ps.full_ns - prev_ps.full_ns) / ms, alow,
            (unsigned long long)(drop - prev_drop), (unsigned long long)(aerr - prev_aerr), limit);
    fflush(stderr);
    if (ps2_debug_mode_) { /* DEC-147 */
        const double fps = (double)(s.shown - prev.shown) / sec;
        const uint64_t late = s.late - prev.late, stalls = s.late_big - prev.late_big, black = s.black - prev.black,
                       gaps = under - prev_under;
        ps2_debug_period(fps, late, stalls, black, gaps);
        PS2_LOG(PS2_LOG_PERF, PS2_LOG_INFO,
                "vblank=%llu fps=%.1f late=%llu stalls=%llu | ms_per_s ee_wait=%.0f vif_idle=%.0f gs_idle=%.0f gpu=%.0f disc=%.1f limit=%s",
                (unsigned long long)n, fps, (unsigned long long)late, (unsigned long long)stalls,
                (double)(ee_wait_ns - prev_ee) / ms, f->hw->pipe ? (double)(vif - prev_vif) / ms : -1.0,
                f->hw->pipe ? (double)(gs - prev_gs) / ms : -1.0, (double)(gpu - prev_gpu) / ms,
                (double)(disc_ns - prev_disc) / ms, limit);
        /* a period is 10 s: more than 1 % of the frames late, or any black
         * picture / sound gap, is worth a warning */
        if (stalls || late * 100 > (uint64_t)(n - prev_n))
            PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_WARNING, "vblank=%llu: %llu frames late (%llu by more than one frame), fps=%.1f",
                    (unsigned long long)n, (unsigned long long)late, (unsigned long long)stalls, fps);
        if (black) PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_WARNING, "vblank=%llu: %llu black pictures shown", (unsigned long long)n, (unsigned long long)black);
        if (gaps) PS2_LOG(PS2_LOG_AUDIO, PS2_LOG_WARNING, "vblank=%llu: %llu sound gaps (output buffer ran dry)", (unsigned long long)n, (unsigned long long)gaps);
        double rss = 0, priv = 0;
        ps2_debug_memory(&rss, &priv);
        PS2_LOG(PS2_LOG_MEMORY, PS2_LOG_INFO, "vblank=%llu resident_mib=%.1f private_mib=%.1f disc_mib=%.1f", (unsigned long long)n,
                rss, priv, (double)(disc_sectors - prev_sect) * 2048.0 / 1048576.0);
    }
    }
    if (f->hw->pipe && gs_sources_live) report_gs_sources(f->hw->pipe);
#ifdef PS2_RUNNER_VK
    if (report_gpu) { /* GPU work of the period (read while the GS thread runs: approximate) */
        static Ps2RenderStats pr;
        const Ps2RenderStats r = ps2_gpu_stats(report_gpu);
        if (gs_sources_live) fprintf(stderr, "runner: gpu period prims=%llu groups=%llu flushes=%llu resolves=%llu readback_kib=%llu direct_pictures=%llu"
                " native_prims=%llu native_draws=%llu\n",
                (unsigned long long)(r.prims_drawn - pr.prims_drawn), (unsigned long long)(r.groups - pr.groups),
                (unsigned long long)(r.flushes - pr.flushes), (unsigned long long)(r.resolves - pr.resolves),
                (unsigned long long)(r.readback_kib - pr.readback_kib), (unsigned long long)(r.direct_pictures - pr.direct_pictures),
                (unsigned long long)(r.native_prims - pr.native_prims), (unsigned long long)(r.native_draws - pr.native_draws));
        PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_DEBUG, "gpu period prims=%llu draw_groups=%llu flushes=%llu native_prims=%llu native_draws=%llu",
                (unsigned long long)(r.prims_drawn - pr.prims_drawn), (unsigned long long)(r.groups - pr.groups),
                (unsigned long long)(r.flushes - pr.flushes), (unsigned long long)(r.native_prims - pr.native_prims),
                (unsigned long long)(r.native_draws - pr.native_draws));
        uint64_t dd = 0;
        for (int i = 0; i < PS2_DD_COUNT; ++i) dd += r.dd_prims[i] - pr.dd_prims[i];
        if (dd) { /* DEC-172: how much the GPU draws by itself, and what stops the rest */
            char line[320];
            int at = snprintf(line, sizeof line, "device drawing: %.1f%% of the primitives", 100.0 * (double)(r.dd_prims[0] - pr.dd_prims[0]) / (double)dd);
            static const char* const names[PS2_DD_COUNT] = {"", "state", "larger_texture", "pack_texture", "texture_not_decoded", "program_compiling", "drawn_apart"};
            for (int i = 1; i < PS2_DD_COUNT && at > 0 && at < (int)sizeof line; ++i)
                at += snprintf(line + at, sizeof line - (size_t)at, "%s %s=%llu/%llu", i == 1 ? " | not (draws/primitives):" : "", names[i],
                               (unsigned long long)(r.dd_flushes[i] - pr.dd_flushes[i]), (unsigned long long)(r.dd_prims[i] - pr.dd_prims[i]));
            fprintf(stderr, "runner: %s\n", line);
            PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_INFO, "%s", line);
        }
        pr = r;
    }
#endif
    export_log();
    prev = s;
    prev_ns = now;
    prev_n = n;
    prev_ps = ps;
    prev_drop = drop;
    prev_aerr = aerr;
    prev_ee = ee_wait_ns;
    prev_vif = vif;
    prev_gs = gs;
    prev_gpu = gpu;
    prev_under = under;
    prev_disc = disc_ns;
    prev_sect = disc_sectors;
}
#endif

#ifdef PS2_RUNNER_WINDOW
/* DEC-148: one line of live.csv per second while the diagnostic log runs
 * (the Android panel draws its curves from it) */
static void live_sample(RunnerFrames* f, uint64_t n) {
    static Ps2LiveStats prev;
    static uint64_t prev_ns, prev_under, t0;
    uint64_t under = 0;
#ifdef PS2_RUNNER_AUDIO
    if (report_audio) under = ps2_audio_stats(report_audio).underruns;
#endif
    const Ps2LiveStats s = ps2_live_stats(f->live);
    const uint64_t now = ps2_live_now_ns();
    if (!t0) t0 = now;
    if (prev_ns && now > prev_ns) {
        const double sec = (double)(now - prev_ns) / 1e9;
        double rss = 0, priv = 0, cpu = -1;
        int threads = -1;
        ps2_debug_memory(&rss, &priv);
        ps2_debug_process(&cpu, &threads);
        char line[192];
        snprintf(line, sizeof line, "%.1f,%.1f,%llu,%llu,%llu,%.1f,%.1f,%.0f,%d", (double)(now - t0) / 1e9,
                 (double)(s.shown - prev.shown) / sec, (unsigned long long)(s.late - prev.late),
                 (unsigned long long)(s.late_big - prev.late_big), (unsigned long long)(under - prev_under), rss, priv, cpu, threads);
        ps2_debug_live(line);
    } else {
        ps2_debug_process(NULL, NULL); /* first CPU reading */
    }
    (void)n;
    prev = s;
    prev_ns = now;
    prev_under = under;
}
#endif

#ifdef PS2_RUNNER_VK
static Ps2Gpu* usage_gpu; /* DEC-132: renderer whose usage list is saved (PS2_RUNNER_TEXTURE_USAGE) */
#endif

static void runner_vblank(Ps2Ctx* c, void* user) {
    RunnerFrames* f = (RunnerFrames*)user;
    uint64_t n = f->k->vblank_count;
    poke_vblank(c);
#ifdef PS2_RUNNER_VK
    if (usage_gpu && n % 3600 == 0) ps2_gpu_texpack_usage_save(usage_gpu); /* every minute (a few KiB) */
#endif
#ifdef PS2_RUNNER_MODS
    if (runner_nmods) mods_written += ps2_mods_patch(runner_mods, runner_nmods, c->ram, PS2_RAM_SIZE);
#endif
#ifdef PS2_RUNNER_GRAFTS
    if (grafts) dbz_graft_vblank(c);
    dbz_trophies_vblank(c);
    dbz_exit_vblank();
    dbz_language_vblank(c);
#if defined(PS2_RUNNER_INPUT) && defined(PS2_RUNNER_DISC)
    {
        int on = 0;
#ifdef PS2_RUNNER_PAD_SPEAKER
        on = ps2_pad_speaker_poll(pad_page_input && dbz_padpage_speaker_wanted() ? pad_page_input->speaker_of : 0, n);
#endif
        dbz_padpage_vblank(c, pad_page_input ? pad_page_input->found : DBZ_PAD_ORIGINAL, on, pad_page_input ? pad_page_input->touch & 1 : 0, pad_page_input ? pad_page_input->start : 0);
    }
#endif
    ps2_toast_aspect(dbz_page_aspect());
#endif
#ifdef PS2_RUNNER_DISC
    card_poll(&rcard, n);
#endif
#ifdef PS2_RUNNER_WINDOW
    if (f->live && stats_every && n % stats_every == 0) live_report(f, n);
#ifdef PS2_RUNNER_WINDOW
    if (sample_from && n == sample_from) {
        const char* sp = getenv("PS2_RUNNER_SAMPLE");
        fprintf(stderr, "runner: sampler from VBLANK %llu: %s\n", (unsigned long long)n, sp && ps2_sampler_start(sp) ? sp : "unavailable");
    }
#endif
    if (f->live && ps2_debug_mode_ && n % 60 == 0) live_sample(f, n); /* DEC-148 */
#endif
    if (!f->want) return;
    if (f->hw->pipe) {
        ps2_pipe_mark(f->hw->pipe, n);
        /* at most one VBLANK of work ahead of the GS: wait for the previous
         * picture (also what the window shows now) */
        ps2_mutex_lock(&f->m);
        if (f->captured + 1 < n) {
            const uint64_t t0 = ps2_now_ns();
            while (f->captured + 1 < n) ps2_cond_wait(&f->done, &f->m);
            ee_wait_ns += ps2_now_ns() - t0;
        }
#ifdef PS2_RUNNER_WINDOW
        /* wait for the display time first, outside the lock (the GS worker
         * keeps going and may finish this VBLANK's picture meanwhile), then
         * take the newest picture once and show it (DEC-070) */
        if (f->live) {
            ps2_mutex_unlock(&f->m);
            ps2_live_wait_due(f->live, f->k->pal);
            ps2_mutex_lock(&f->m);
        }
        uint32_t pw = 0, ph = 0;
        int fresh = f->live && f->captured > f->taken;
        if (fresh) {
            uint8_t* p = f->pres;
            size_t cc = f->pres_cap;
            f->pres = f->shown;
            f->pres_cap = f->shown_cap;
            f->shown = p;
            f->shown_cap = cc;
            pw = f->sw;
            ph = f->sh;
            f->taken = f->captured;
        }
        ps2_mutex_unlock(&f->m);
        if (f->live) {
            PresentCall a = {.l = f->live, .swap = fresh ? &f->pres : NULL, .cap = &f->pres_cap, .w = pw, .h = ph, .pal = f->k->pal};
            RUNNER_ON_MAIN(present_swap_fn, &a);
            if (!a.ok) { f->closed = 1; ps2_fault(c, PS2_FAULT_STOP, 0, 0); }
        }
#else
        ps2_mutex_unlock(&f->m);
#endif
        return;
    }
    capture(f->gs, &f->buf, &f->cap, &f->w, &f->h, f->gs->csr_field);
    frame_sum(f, n);
#ifdef PS2_RUNNER_WINDOW
    if (f->live) {
        PresentCall a = {.l = f->live, .rgba = f->buf, .w = f->w, .h = f->h, .pal = f->k->pal};
        RUNNER_ON_MAIN(present_fn, &a);
        if (!a.ok) { f->closed = 1; ps2_fault(c, PS2_FAULT_STOP, 0, 0); }
    }
#else
    (void)c;
#endif
}
#ifdef PS2_RUNNER_WINDOW
static int env_off(const char* name) { const char* v = getenv(name); return v && v[0] == '0'; }
#endif
#ifdef PS2_RUNNER_DISC
static int disc_find(void* u, const char* path, uint32_t* lsn, uint32_t* size) { return dbz_opening_find((Ps2Disc*)u, path, lsn, size); }
static int disc_read(void* u, uint32_t lsn, uint32_t n, uint8_t* out) {
    const uint64_t t0 = ps2_now_ns();
    const int r = dbz_opening_read((Ps2Disc*)u, lsn, n, out); /* with the texts of DEC-210 */
    const uint64_t d = ps2_now_ns() - t0;
    disc_ns += d;
    disc_sectors += n;
    if (d > disc_max_ns) disc_max_ns = d;
    return r;
}
#endif
/* PS2_RUNNER_VBLANKS=N: clean stop (PS2_FAULT_STOP) at the start of VBLANK N,
 * for programs that do not end (a game): a fixed, reproducible point.
 * Chains to the live window's hook when there is one. */
/* PS2_RUNNER_PRESS=button@vblank[+n],...: scripted presses on pad port 0, held
 * n VBLANKs (default 6, about 0.1 s) from that kernel VBLANK on, ORed with the
 * host input if any. Buttons: select start up right down left l1 r1 l2 r2
 * triangle circle cross square. Only the digital bits are set (pressures
 * stay as they are ⚠). Lets a run that needs the player be repeated exactly.
 * button@vblank[+n]%period[~end]: the same press again every period VBLANKs
 * (until VBLANK end if given), for long scripted runs. lup lright ldown
 * lleft push the left stick to that edge (a rotation is the four in turn),
 * rup rright rdown rleft the right stick. */
typedef struct RunnerPress { uint16_t button; uint8_t stick; uint64_t from, until, period, end; } RunnerPress;
static RunnerPress presses[1024];
static int npresses;
static uint64_t presses_applied;
static const Ps2Kernel* press_k;
static void (*press_inner)(void* user, int port, struct Ps2Ds2* d);
static void* press_inner_user;
static void runner_pad_script(void* user, int port, struct Ps2Ds2* d) {
    (void)user;
    /* the host input rewrites the whole state each VBLANK; without it the
     * script owns the buttons, so a press must be released after n VBLANKs */
    if (press_inner) press_inner(press_inner_user, port, d);
    else if (port == 0) { d->in.buttons = 0; d->in.lx = d->in.ly = d->in.rx = d->in.ry = 0x80; }
    if (port != 0) return;
    uint64_t v = press_k->vblank_count;
    for (int i = 0; i < npresses; ++i)
        if (presses[i].period ? v >= presses[i].from && (!presses[i].end || v < presses[i].end) &&
                                    (v - presses[i].from) % presses[i].period < presses[i].until - presses[i].from
                              : v >= presses[i].from && v < presses[i].until) {
            d->in.buttons |= presses[i].button;
            if (presses[i].stick == 1) d->in.ly = 0x00;
            if (presses[i].stick == 2) d->in.lx = 0xff;
            if (presses[i].stick == 3) d->in.ly = 0xff;
            if (presses[i].stick == 4) d->in.lx = 0x00;
            if (presses[i].stick == 5) d->in.ry = 0x00;
            if (presses[i].stick == 6) d->in.rx = 0xff;
            if (presses[i].stick == 7) d->in.ry = 0xff;
            if (presses[i].stick == 8) d->in.rx = 0x00;
            ++presses_applied;
        }
}
#ifdef PS2_RUNNER_GRAFTS
/* DEC-110: circle and cross exchanged outside the fights */
static void (*confirm_inner)(void* user, int port, struct Ps2Ds2* d);
static void* confirm_inner_user;
static uint64_t confirm_swapped;
static uint8_t confirm_was[2]; /* the state left swapped at the last call, per port */
#if defined(PS2_RUNNER_INPUT) && defined(PS2_RUNNER_DISC)
static int pad_swapped(void) { return confirm_inner != NULL; }
#endif
static void runner_pad_confirm(void* user, int port, struct Ps2Ds2* d) {
    (void)user;
    int p = port & 1;
    /* back to the inner state first: an inner callback that leaves the
     * state as it is (no host input) must not see it swapped */
    if (confirm_was[p]) ps2_input_swap_confirm(&d->in);
    confirm_inner(confirm_inner_user, port, d);
    confirm_was[p] = !dbz_graft_in_fight();
    if (confirm_was[p]) {
        ps2_input_swap_confirm(&d->in);
        ++confirm_swapped;
    }
}
#endif
#ifdef PS2_RUNNER_GRAFTS
/* DEC-202: the language screen answered by dbz_language.c; nothing else of
 * the pads reaches the game meanwhile */
static void (*language_inner)(void* user, int port, struct Ps2Ds2* d);
static void* language_inner_user;
static void runner_pad_language(void* user, int port, struct Ps2Ds2* d) {
    (void)user;
    static int ours;
    if (language_inner) language_inner(language_inner_user, port, d);
    if (dbz_language_busy()) {
        ours = 1;
        d->in.buttons = port == 0 ? dbz_language_buttons() : 0;
        d->in.lx = d->in.ly = d->in.rx = d->in.ry = 0x80;
    } else if (ours && port == 0) {
        ours = 0;
        if (!language_inner) d->in.buttons = 0;
    }
}
#endif
#ifdef PS2_RUNNER_GRAFTS
/* DEC-214: the panel of the controller settings page */
static void (*pad_page_inner)(void* user, int port, struct Ps2Ds2* d);
static void* pad_page_inner_user;
static void runner_pad_page(void* user, int port, struct Ps2Ds2* d) {
    (void)user;
    static int ours;
    static uint16_t given, real;
    if (port == 0 && d->in.buttons == given) d->in.buttons = real; /* an inner callback that leaves the state as it is */
    if (pad_page_inner) pad_page_inner(pad_page_inner_user, port, d);
    if (port != 0) return;
    real = d->in.buttons;
    d->in.buttons = given = dbz_padpage_pad(real, pad_page_input ? pad_page_input->touch & 2 : 0, d->in.lx, d->in.ly, &ours);
    if (ours) d->in.lx = d->in.ly = d->in.rx = d->in.ry = 0x80;
}
#ifdef PS2_RUNNER_PAD_SPEAKER
/* DEC-215: the chosen sound effects, to the controller's speaker */
static int speaker_effect(uint32_t d1) { return !dbz_padpage_common(d1); }
static int speaker_pick(void* user, Ps2Hsyn* h, uint32_t port, uint32_t d1) {
    (void)user;
    int mark, cut;
    const int tag = dbz_padpage_note(port, d1, &mark, &cut);
    static int say = -1; /* PS2_PAD_SPEAKER_WAV: the notes taken, told too */
    if (say < 0) say = getenv("PS2_PAD_SPEAKER_WAV") != NULL;
    if (say && tag) fprintf(stderr, "runner: speaker: frame %llu port %u note %u: %s\n", (unsigned long long)h->rendered, port, d1, tag == 1 ? "technique" : "radar");
    if (cut) ps2_hsyn_aux_tag(h, -1, cut, 0, NULL);
    if (mark) ps2_hsyn_aux_tag(h, 11, 0, 1, speaker_effect);
    return tag;
}
static void speaker_out(void* user, const int16_t* mono, uint32_t n) {
    (void)user;
    const int v = dbz_padpage_techniques();
    ps2_pad_speaker_push(mono, n, v ? v : 60); /* the radar alone: its own usual level */
}
#endif
#endif
static int parse_presses(const char* spec) {
    static const struct { const char* name; uint16_t bit; } names[] = {
        {"select", PS2_DS2_SELECT}, {"start", PS2_DS2_START}, {"up", PS2_DS2_UP}, {"right", PS2_DS2_RIGHT},
        {"down", PS2_DS2_DOWN}, {"left", PS2_DS2_LEFT}, {"l2", PS2_DS2_L2}, {"r2", PS2_DS2_R2}, {"l1", PS2_DS2_L1},
        {"r1", PS2_DS2_R1}, {"triangle", PS2_DS2_TRIANGLE}, {"circle", PS2_DS2_CIRCLE}, {"cross", PS2_DS2_CROSS},
        {"square", PS2_DS2_SQUARE}};
    static const char* sticks[] = {"lup", "lright", "ldown", "lleft", "rup", "rright", "rdown", "rleft"};
    static char buf[32768];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char* tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        char* at = strchr(tok, '@');
        if (!at || npresses == (int)(sizeof presses / sizeof presses[0])) return 0;
        *at = 0;
        uint16_t bit = 0;
        uint8_t stick = 0;
        for (size_t j = 0; j < sizeof names / sizeof names[0]; ++j)
            if (!strcmp(tok, names[j].name)) bit = names[j].bit;
        for (size_t j = 0; j < sizeof sticks / sizeof sticks[0]; ++j)
            if (!strcmp(tok, sticks[j])) stick = (uint8_t)(j + 1);
        if (!bit && !stick) return 0;
        char* end;
        uint64_t from = strtoull(at + 1, &end, 10), n = 6;
        if (*end == '+') n = strtoull(end + 1, &end, 10);
        uint64_t period = 0, last = 0;
        if (*end == '%') period = strtoull(end + 1, &end, 10);
        if (*end == '~') last = strtoull(end + 1, &end, 10);
        if (*end || !n || (period && period < n)) return 0;
        presses[npresses++] = (RunnerPress){bit, stick, from, from + n, period, last};
    }
    return npresses > 0;
}
static uint64_t vblank_limit;
static int vblank_limit_hit;
static void (*inner_vblank)(Ps2Ctx* c, void* user);
static void* inner_vblank_user;
static void limit_vblank(Ps2Ctx* c, void* user) {
    const Ps2Kernel* kk = (const Ps2Kernel*)user;
    if (inner_vblank) inner_vblank(c, inner_vblank_user);
    if (kk->vblank_count >= vblank_limit) { vblank_limit_hit = 1; ps2_fault(c, PS2_FAULT_STOP, 0, 0); }
}
static void tty(void* user, const char* s, size_t n) { (void)user; fwrite(s, 1, n, stdout); }

/* where each thread is: status, wait, priority, entry, saved ra (diagnostic only) */
static void dump_threads(Ps2Ctx* c, const Ps2Kernel* k) {
    for (int i = 0; i < PS2_K_THREADS; ++i) {
        const Ps2KThread* t = &k->threads[i];
        if (!t->used) continue;
        uint64_t ra;
        if (t == k->cur) ra = c->gpr[31][0];
        else memcpy(&ra, t->regs + offsetof(Ps2Ctx, gpr) + 31 * sizeof c->gpr[0], sizeof ra);
        fprintf(stderr, "runner: thread %d status=%x wait=%x/%x prio=%u func=%08x ra=%08x%s\n", i, t->status, t->wait_type,
                t->wait_id, t->prio, t->func, (unsigned)ra, t == k->cur ? " (running)" : "");
    }
}

static int write_display(Ps2Gs* gs, const char* path) {
    uint32_t w, h;
    if (!ps2_gs_display(gs, NULL, 0, &w, &h) || w == 0 || h == 0) return 0;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    FILE* f = rgba ? fopen(path, "wb") : NULL;
    int ok = f && ps2_gs_display(gs, rgba, (size_t)w * h, &w, &h);
    if (ok) {
        fprintf(f, "P6\n%u %u\n255\n", w, h);
        for (size_t i = 0; i < (size_t)w * h; ++i) ok &= fwrite(rgba + 4 * i, 1, 3, f) == 3;
    }
    if (f && fclose(f)) ok = 0;
    free(rgba);
    return ok;
}

static int load_image(uint8_t* ram, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[12];
    int ok = fread(h, 1, 12, f) == 12 && memcmp(h, "PS2IMG01", 8) == 0;
    uint32_t count = ok ? (uint32_t)h[8] | (uint32_t)h[9] << 8 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 24 : 0;
    for (uint32_t s = 0; ok && s < count; ++s) {
        uint8_t r[12];
        uint32_t v[3];
        if (fread(r, 1, 12, f) != 12) { ok = 0; break; }
        for (int k = 0; k < 3; ++k) v[k] = (uint32_t)r[4 * k] | (uint32_t)r[4 * k + 1] << 8 | (uint32_t)r[4 * k + 2] << 16 | (uint32_t)r[4 * k + 3] << 24;
        uint32_t vaddr = v[0] & 0x1fffffffu, mem = v[1], file = v[2];
        if (file > mem || vaddr >= PS2_RAM_SIZE || mem > PS2_RAM_SIZE - vaddr || fread(ram + vaddr, 1, file, f) != file) ok = 0;
    }
    fclose(f);
    return ok && count > 0;
}

/* DEC-143: stderr (and stdout) into the file PS2_RUNNER_LOG names, or
 * PS2_ANDROID_LOG (DEC-109); line buffered so a crash keeps the last lines.
 * Nothing changes without the variable (terminal, tests). */
static void runner_open_log(void) {
    const char* log = getenv("PS2_RUNNER_LOG");
    if (!log || !*log) log = getenv("PS2_ANDROID_LOG");
    if (!log || !*log) return;
#ifdef _WIN32
    wchar_t w[4096]; /* UTF-8 path: freopen would take it in the ANSI code page */
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, log, -1, w, (int)(sizeof w / sizeof w[0]))) return;
    if (!_wfreopen(w, L"w", stderr)) return;
    setvbuf(stderr, NULL, _IONBF, 0); /* the CRT has no line buffering: unbuffered */
    _dup2(_fileno(stderr), _fileno(stdout));
#else
    if (!freopen(log, "w", stderr)) return;
    setvbuf(stderr, NULL, _IOLBF, 0);
    dup2(fileno(stderr), fileno(stdout));
#endif
}

static int runner_main(int argc, char** argv) {
#if defined(__ANDROID__)
    argv = ps2_android_take_env(&argc, argv); /* DEC-118: variables as arguments */
#endif
    /* The game writes its own journal (PS2_RUNNER_LOG, the launcher's
     * game.log): the Qt launcher starts it detached and quits (DEC-143), so
     * nobody reads its stdout / stderr. DEC-109: same need on Android, where
     * an app's output goes nowhere (PS2_ANDROID_LOG, kept). */
    runner_open_log();
    runner_step("start");
    ps2_thread_name("ps2 ee-main"); /* EE code, presentation, events */
    {   /* DEC-147: diagnostic log, off unless PS2_DEBUG=light|full (the
         * launcher's setting); files in PS2_DEBUG_DIR (default ./logs) */
        const int mode = ps2_debug_parse_mode(getenv("PS2_DEBUG"));
        const char* dir = getenv("PS2_DEBUG_DIR");
        if (mode > 0) {
            if (ps2_debug_init(mode, dir && *dir ? dir : "logs") == 0) {
                atexit(ps2_debug_shutdown);
                PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_INFO, "diagnostic log on (%s)", mode == PS2_DBG_FULL ? "full" : "light");
                char v[32];
                snprintf(v, sizeof v, "%d", ps2_hw_cpu_threads());
                ps2_debug_set_info("cpu_threads", v);
                snprintf(v, sizeof v, "%llu", (unsigned long long)ps2_hw_ram_mib());
                ps2_debug_set_info("ram_mib", v);
#if defined(__ANDROID__)
                ps2_debug_set_info("system", "Android");
#elif defined(_WIN32)
                ps2_debug_set_info("system", "Windows");
#elif defined(__linux__)
                ps2_debug_set_info("system", "Linux");
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
                ps2_debug_set_info("cpu_arch", "arm64");
#elif defined(__x86_64__) || defined(_M_X64)
                ps2_debug_set_info("cpu_arch", "x86-64");
#endif
            } else {
                fprintf(stderr, "runner: diagnostic log folder %s cannot be written, log off\n", dir && *dir ? dir : "logs");
            }
        }
    }
#ifdef PS2_RUNNER_GAMELIB
    /* --check-lib: loads PS2_RUNNER_GAMELIB (every symbol resolved now) and
     * stops: the launcher's check of a freshly built library and toolchain */
    if (argc == 2 && strcmp(argv[1], "--check-lib") == 0) return load_gamelib() ? 0 : 1;
#ifdef PS2_RUNNER_VK
    if (argc == 3 && strcmp(argv[1], "--measure") == 0) return ps2_measure_run(argv[2]); /* DEC-208 */
#endif
#endif
    if (argc != 3 && argc != 4) { fprintf(stderr, "usage: runner <image.bin> <entry-hex> [display.ppm]\n"); return 2; }
#ifdef PS2_RUNNER_WINDOW
    /* DEC-124: sampling profiler, development tool (tools/profile/sample_report.py) */
    const char* sample_path = getenv("PS2_RUNNER_SAMPLE");
    if (getenv("PS2_RUNNER_SAMPLE_FROM")) sample_from = strtoull(getenv("PS2_RUNNER_SAMPLE_FROM"), NULL, 10);
    if (sample_path && *sample_path && !getenv("PS2_RUNNER_SAMPLE_FROM"))
        fprintf(stderr, "runner: sampler %s\n", ps2_sampler_start(sample_path) ? sample_path : "unavailable");
#endif
    static Ps2Ctx c;
    static Ps2Kernel k;
    static uint8_t spr[PS2_SPR_SIZE];
    c.ram = calloc(PS2_RAM_SIZE, 1);
    if (!c.ram || !load_image(c.ram, argv[1])) { fprintf(stderr, "runner: bad image\n"); return 2; }
    c.spr = spr;
#ifdef PS2_RUNNER_GAMELIB
    if (!load_gamelib()) return 2;
#endif
    c.funcs = RUNNER_FUNCS;
    c.func_count = RUNNER_FUNC_COUNT;
#ifdef PS2_RUNNER_GRAFTS
    /* DEC-076: native grafts of a known game (checked against its code) */
    if (!getenv("PS2_RUNNER_NO_GRAFTS")) {
        static const DbzHost host = {&c, graft_get, graft_set, graft_quit, graft_render_size, graft_renderer_used, graft_over_profile};
        grafts = dbz_graft_install(&c, &host);
        static const DbzExitHost out = {&c, graft_quit, ps2_toast_panel};
        if (grafts) (void)dbz_exit_install(&c, &out);
    }
#endif
    c.fault = on_fault;
    c.budget = INT64_C(1) << 40;
    k.tty = tty;
    ps2_kernel_install(&c, &k);
    /* DEC-130: code variants compiled into the game by ps2-recomp (known
     * tables): bit 0 = 60 Hz timing of the PAL Budokai (SLES-51233), whose
     * picture stays PAL but whose VBLANK comes at 59.94 Hz like the US and
     * Japanese versions. PS2_RUNNER_PAL50=1 keeps the original 50 Hz.
     * FR : variante PAL 60 Hz quand le code compile la contient. */
    {
        const uint32_t cv = RUNNER_CODE_VARIANTS;
        const char* p50 = getenv("PS2_RUNNER_PAL50");
        if ((cv & 1u) && !(p50 && p50[0] == '1')) {
            c.variant |= 1u;
            k.pal60 = 1;
            runner_pal60 = 1;
#ifdef PS2_RUNNER_GRAFTS
            dbz_graft_set_pal60(1);
#endif
        }
        if (cv) fprintf(stderr, "runner: code variants 0x%x compiled, 0x%x active (PAL %s Hz)\n", cv, c.variant, k.pal60 ? "60" : "50");
    }
    static Ps2Gs gs;
    static Ps2Hw hw;
    uint32_t* vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!vram) return 2;
    ps2_gs_init(&gs, vram);
    ps2_hw_install(&c, &hw, &gs);
    static Ps2Iop iop;
#ifdef PS2_RUNNER_DISC
    Ps2Disc* disc = NULL;
    {
        const char* iso = getenv("PS2_RUNNER_ISO");
        char derr[256];
        if (!iso || !(disc = ps2_disc_open(iso, derr, sizeof derr))) {
            fprintf(stderr, "runner: disc: %s\n", iso ? derr : "PS2_RUNNER_ISO not set");
            PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_ERROR, "disc: %s", iso ? derr : "PS2_RUNNER_ISO not set");
            return 2;
        }
        iop.disc = (Ps2IopDisc){disc, disc_find, disc_read};
        /* DEC-210: the texts about the PS2 memory card say PC (DBZ_PC_TEXT=0: as on the disc) */
        const char* pt = getenv("DBZ_PC_TEXT");
        if (!(pt && *pt == '0')) fprintf(stderr, "runner: PC texts: %s\n", dbz_pctext_open(disc) ? "on" : "edition not known, texts of the disc");
        const char* ic = getenv("DBZ_PAD_ICONS");
        if (ic && atoi(ic) > 0 && atoi(ic) < DBZ_PAD_KINDS) {
            const DbzPad p = {(uint8_t)atoi(ic), 0, {'X', 'C', 'Z', 'S', 'Q', 'E', '1', '3', DBZ_KEY_ENTER, DBZ_KEY_BACK}};
            dbz_pctext_pad(&p, NULL, 0);
        }
        /* DEC-212: the Japanese opening in a European edition: PS2_RUNNER_OPENING = the player's Japanese image */
        const char* op = getenv("PS2_RUNNER_OPENING");
        if (op && *op) {
            const int on = dbz_opening_open(disc, op, derr, sizeof derr);
            fprintf(stderr, "runner: Japanese opening: %s%s\n", on ? "on" : "off, ", on ? "" : derr);
            if (on && !dbz_opening_program(c.ram, PS2_RAM_SIZE)) fprintf(stderr, "runner: Japanese opening: list of demos not known\n");
        }
    }
#ifdef PS2_RUNNER_MODS
    /* DEC-101: files of the enabled mods replace AFS entries of the disc
     * (read through an overlay; the image is never written) */
    mods_load();
    /* lowest priority first (mods are in priority order, highest first): an
     * entry replaced twice keeps the newer data, the higher-priority mod's */
    for (uint32_t i = runner_nmods; i-- > 0;) {
        Ps2Mod* m = &runner_mods[i];
        for (uint32_t fk = 0; m->enabled && fk < m->files; ++fk) {
            if (!mod_disc && !(mod_disc = ps2_mod_disc_new(disc, disc_find, disc_read, dbz_opening_sectors(disc)))) break;
            size_t sz = 0;
            uint8_t* data = ps2_mod_read(m, m->file[fk].file, (size_t)512 << 20, &sz);
            char merr[300];
            if (!data) fprintf(stderr, "runner: mod %s: %s unreadable (file not replaced)\n", m->id, m->file[fk].file);
            else if (!ps2_mod_disc_replace(mod_disc, m->file[fk].archive, m->file[fk].entry, data, (uint32_t)sz, merr, sizeof merr))
                fprintf(stderr, "runner: mod %s: %s\n", m->id, merr);
            else fprintf(stderr, "runner: mod %s: %s entry %u replaced (%zu bytes)\n", m->id, m->file[fk].archive, m->file[fk].entry, sz);
            free(data);
        }
    }
    if (mod_disc) iop.disc = (Ps2IopDisc){mod_disc, ps2_mod_disc_find, ps2_mod_disc_read};
#endif
    /* memory card in port 0 (port 1 empty): PS2_RUNNER_MC_DIR, else the user's
     * data directory; a missing card0.ps2 is created formatted */
    Ps2McLock* mc_lock = NULL;
    char mc_dir[1024];
    {
        const char* d = getenv("PS2_RUNNER_MC_DIR");
        if (d && d[0]) snprintf(mc_dir, sizeof mc_dir, "%s", d);
        else if (!ps2_mcard_default_dir(mc_dir, sizeof mc_dir)) mc_dir[0] = 0;
        Ps2McTime now;
        ps2_mcard_now(&now);
        /* one game per card folder (DEC-070): a second one would write the
         * same card at the same time */
        if (mc_dir[0] && !(mc_lock = ps2_mcard_lock(mc_dir))) {
            fprintf(stderr, "runner: memory card folder %s is used by a game already running: not started\n", mc_dir);
            return 7;
        }
        int r = mc_dir[0] ? ps2_mcard_load_or_create(&rcard.slot[0], mc_dir, 0, &now) : PS2_MCS_ERR_PATH;
        rcard.iop = &iop;
        if (r >= 0) {
            iop.mcard[0] = &rcard.slot[0];
            rcard.attached = 1;
            snprintf(rcard.dir, sizeof rcard.dir, "%s", mc_dir);
            ps2_mcard_path(mc_dir, 0, rcard.path, sizeof rcard.path);
            ps2_mcard_stamp(rcard.path, &rcard.known);
            iop.mcard_changed = runner_mcard_changed; /* the game saved: card0.ps2 written at once */
            iop.mcard_changed_user = &rcard;
        }
        fprintf(stderr, "runner: memory card 0: %s (%s)\n",
                r == PS2_MCS_CREATED ? "created formatted" : r == PS2_MCS_RECOVERED ? "recovered from card0.ps2.bak (damaged file kept as .bad)"
                : r == PS2_MCS_OK ? "loaded" : "none", r < 0 ? "error" : "card0.ps2");
#ifdef PS2_RUNNER_GRAFTS
        /* the trophies, next to the card (DEC-194). FR : trophées à côté de la carte. */
        if (!getenv("PS2_RUNNER_NO_GRAFTS")) (void)dbz_trophies_install(&c, rcard.attached ? mc_dir : NULL);
        dbz_trophies_tell(ps2_toast_trophy);
        gs.overlay = ps2_toast_overlay;
#endif
    }
#endif
    if (!ps2_iop_install(&c, &k, &hw, &iop)) { fprintf(stderr, "runner: IOP install failed\n"); return 2; }
    static RunnerAudio raud;
    {
        const char* wav = getenv("PS2_RUNNER_WAV");
        if (wav && *wav) {
            raud.wav = fopen(wav, "wb");
            if (raud.wav) wav_header(raud.wav, 0);
            else fprintf(stderr, "runner: audio: cannot write %s\n", wav);
        }
#ifdef PS2_RUNNER_AUDIO
        const char* off = getenv("PS2_RUNNER_AUDIO");
        if (!(off && off[0] == '0')) {
            const char* why = NULL;
            raud.host = ps2_audio_open(&why);
#ifdef PS2_RUNNER_WINDOW
            report_audio = raud.host;
#endif
            if (!raud.host) fprintf(stderr, "runner: audio: %s\n", why ? why : "no device");
            else {
                char d[256];
                ps2_audio_describe(raud.host, d, sizeof d);
                fprintf(stderr, "runner: audio output %s\n", d); /* which real output plays the game */
                runner_step("audio");
            }
        }
        if (raud.host || raud.wav) {
#else
        if (raud.wav) {
#endif
            iop.audio_out = runner_audio_out;
            iop.audio_out_user = &raud;
        }
    }
#ifdef PS2_RUNNER_INPUT
    static RunnerInput rin;
#ifdef PS2_RUNNER_DISC
    pad_page_input = &rin;
#endif
    {
        /* PS2_RUNNER_INPUT=0: no host input (reproducible comparisons with a
         * gamepad plugged in); scripted presses still apply */
        const char* in = getenv("PS2_RUNNER_INPUT");
        if (!(in && in[0] == '0')) {
            char ierr[256];
            rin.host = ps2_host_input_create(ierr, sizeof ierr);
            if (!rin.host) fprintf(stderr, "runner: input: %s\n", ierr);
            else if (ps2_host_input_db_mappings(rin.host) > 0)
                fprintf(stderr, "runner: input: %d controller mappings loaded\n", ps2_host_input_db_mappings(rin.host));
            ps2_input_map_default(&rin.map);
            iop.pad_input = runner_pad_input;
            iop.pad_input_user = &rin;
#ifdef PS2_RUNNER_DISC
            /* DEC-211: DBZ_PAD_ICONS=0: the game's own buttons; 1..8: always this kind (dbz_padicons.h) */
            const char* ic = getenv("DBZ_PAD_ICONS");
            rin.ram = c.ram;
            rin.icons = !(ic && *ic);
#endif
        }
    }
#endif
#ifdef PS2_RUNNER_VU1
    static Ps2Vu vu;
    static Ps2Vif1 vif;
    ps2_vu1_init(&vu, &gs, RUNNER_VU1, RUNNER_VU1_COUNT);
    if (getenv("PS2_DRAW3D_CHECK") && atoi(getenv("PS2_DRAW3D_CHECK")) > 0) /* DEC-145 diagnostics */
        for (size_t i = 0; i < RUNNER_VU1_COUNT; ++i)
            if (dbz_draw3d_find(RUNNER_VU1[i].code, RUNNER_VU1[i].size) == DBZ3D_LIT) {
                draw3d_image = (int32_t)i;
                vu.after_run = draw3d_after_run;
                fprintf(stderr, "runner: draw3d check on (image %zu)\n", i);
            }
    {   /* DEC-153: the model program natively */
        const char* nv = getenv("PS2_NATIVE_VU");
        const int mode = !nv || !*nv ? 1 : !strcmp(nv, "check") ? 2 : nv[0] == '0' ? 0 : 1; /* on by default; 0: the program */
        int found = 0;
        for (size_t i = 0; mode && i < RUNNER_VU1_COUNT && i < DRAW3D_IMAGES; ++i) { /* known by their code, never by their address (DEC-181) */
            const int p = dbz_draw3d_find(RUNNER_VU1[i].code, RUNNER_VU1[i].size);
            if (p < 0) continue;
            draw3d_program[i] = (uint8_t)(p + 1);
            ++found;
            fprintf(stderr, "runner: model program native (DEC-153, DEC-182), %s: %s\n", RUNNER_VU1[i].name ? RUNNER_VU1[i].name : "?",
                    dbz_draw3d_programs[p].what);
        }
        if (mode && !found) fprintf(stderr, "runner: model programs not found in this game: its own programs run\n");
        if (mode == 1 && found) {
            vu.native_run = native_vu_run;
        } else if (mode == 2 && found) {
            vucheck.cap = 1u << 16;
            vucheck.prog = (uint8_t*)malloc(16u * vucheck.cap);
            vucheck.nat = (uint8_t*)malloc(16u * vucheck.cap);
            if (vucheck.prog && vucheck.nat) {
                vu.native_run = vucheck_before;
                vu.after_run = vucheck_after;
                vu.path1_tap = vucheck_tap;
                atexit(dbz_draw3d_compare_report);
                fprintf(stderr, "runner: model program native check (DEC-153)\n");
            }
        }
    }
    ps2_vif1_init(&vif, &vu, &gs);
    ps2_hw_attach_vif1(&c, &hw, &vif);
    if (grafts) { /* DEC-165; PS2_LATE_READ=0: the read waited for at once, for comparison */
        const char* lr = getenv("PS2_LATE_READ");
        if (!lr || strcmp(lr, "0") != 0) hw.read_late = dbz_graft_late_read(&c);
        fprintf(stderr, "runner: lens flare depth read %s\n", hw.read_late ? "late (DEC-165)" : "at once");
    }
#endif
#ifdef PS2_RUNNER_VK
    Ps2Gpu* vk = NULL;
    Ps2TexPack* texpack = NULL;
#endif
    Ps2Sw* sw = NULL;
    {
        /* DEC-079: PS2_RUNNER_RENDERER (strict: exit 77 if it cannot
         * start), else renderer of display.ini (falls back to the others),
         * else auto: Vulkan, then OpenGL, then Direct3D 11, then the CPU */
        const char* rn = getenv("PS2_RUNNER_RENDERER");
        int chosen = rn && *rn; /* by the environment */
        if (!chosen) rn = runner_renderer_setting();
        runner_asked = rn;
#ifdef PS2_RUNNER_VK
        Ps2GpuApi order[3] = {PS2_GPU_VULKAN, PS2_GPU_OPENGL, PS2_GPU_D3D11};
        int want_gpu = strcmp(rn, "auto") == 0, first = -1;
        for (int a = 0; a < 3; ++a)
            if (strcmp(rn, ps2_gpu_api_name(order[a])) == 0) first = a;
        if (first > 0) { /* the API asked for first, then the others in order */
            Ps2GpuApi f = order[first];
            for (int a = first; a > 0; --a) order[a] = order[a - 1];
            order[0] = f;
        }
        want_gpu |= first >= 0;
        if (want_gpu) {
            char vkerr[256] = "";
            const char* vkhw = getenv("PS2_VK_HARDWARE");
            const char* noil = getenv("PS2_VK_NO_INTERLOCK"); /* 1: the path of GPUs without the pixel interlock */
            /* DEC-124: API validation only when asked (it slowed the GS thread
             * by about 6 % where the Vulkan SDK is installed) */
            const char* valid = getenv("PS2_RUNNER_VALIDATE");
            /* DEC-174: a GPU through any of the APIs before a software device
             * (lavapipe, llvmpipe, WARP) of the first one; the software ones
             * in a second round. Not when the environment names the renderer.
             * FR : une vraie carte graphique avant un rendu logiciel. */
            const int strict = chosen && first >= 0;
            for (int t = 0; t < (strict ? 1 : 6) && !vk; ++t) {
                const int a = t % 3, hw_only = !strict && t < 3 && vkhw && vkhw[0] == '1';
                if (t >= 3 && !(vkhw && vkhw[0] == '1')) break; /* tests ask for a software device: one round */
                if (!ps2_gpu_api_built(order[a])) {
                    snprintf(vkerr, sizeof vkerr, "%s: not built in this version", ps2_gpu_api_name(order[a]));
                    continue;
                }
                Ps2GpuOptions vkopt = {!(vkhw && vkhw[0] == '1'), valid && valid[0] == '1', noil && noil[0] == '1', order[a], 0, hw_only};
                char e[200];
                vk = ps2_gpu_create(&vkopt, e, sizeof e);
#ifdef PS2_RUNNER_WINDOW
                report_gpu = vk; /* DEC-115 */
#endif
                if (!vk) {
                    snprintf(vkerr, sizeof vkerr, "%s: %s", ps2_gpu_api_name(order[a]), e);
                    fprintf(stderr, "runner: renderer %s unavailable (%s)\n", ps2_gpu_api_name(order[a]), e);
                    PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_ERROR, "renderer %s unavailable: %s", ps2_gpu_api_name(order[a]), e);
                }
            }
            if (!vk && chosen && first >= 0) {
                fprintf(stderr, "runner: %s\n", vkerr);
                return 77;
            }
            if (vk) {
                ps2_gpu_attach(vk, &gs);
                rn = ps2_gpu_api_name(ps2_gpu_api(vk));
                runner_api = rn;
                fprintf(stderr, "runner: renderer %s %s%s\n", rn, ps2_gpu_device_name(vk), ps2_gpu_interlock(vk) ? "" : " (no pixel interlock)");
                runner_step("renderer");
                ps2_debug_set_info("renderer", rn); /* DEC-147 */
                ps2_debug_set_info("gpu", ps2_gpu_device_name(vk));
                ps2_debug_set_info("pixel_interlock", ps2_gpu_interlock(vk) ? "yes" : "no");
                ps2_debug_set_info("native_draw", ps2_gpu_native_draw(vk) ? "on" : "off");
                PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_INFO, "renderer %s on %s, pixel interlock %s, native draw %s", rn,
                        ps2_gpu_device_name(vk), ps2_gpu_interlock(vk) ? "yes" : "no", ps2_gpu_native_draw(vk) ? "on" : "off");
#ifdef PS2_RUNNER_WINDOW
                /* DEC-135: budgets of the HD textures before the pack is set */
                runner_hw_scan(vk);
                ps2_gpu_set_texture_budgets(vk, (size_t)runner_budget.tex_ram_mib << 20, (size_t)runner_budget.tex_vram_mib << 20);
#endif
                /* texture packs (DEC-073): a pack that cannot be read leaves the originals */
                const char* pk = getenv("PS2_RUNNER_TEXTURE_PACK");
                const char* ex = getenv("PS2_RUNNER_TEXTURE_EXPORT");
                if (pk && *pk) {
                    char perr[512];
                    texpack = ps2_texpack_open(pk, perr, sizeof perr);
                    if (texpack) fprintf(stderr, "runner: texture pack %s (%u textures)\n", pk, ps2_texpack_count(texpack));
                    else fprintf(stderr, "runner: texture pack ignored: %s\n", perr);
                }
#ifdef PS2_RUNNER_MODS
                /* DEC-101: textures of the enabled mods, after the pack above */
                if (runner_nmods) {
                    Ps2TexPack* mp = texpack ? texpack : ps2_texpack_new();
                    uint32_t named = mp ? ps2_mods_add_textures(runner_mods, runner_nmods, mp, stderr) : 0;
                    if (mp && !texpack && !ps2_texpack_count(mp)) { ps2_texpack_close(mp); mp = NULL; }
                    texpack = mp;
                    if (named) fprintf(stderr, "runner: mods textures %u (pack total %u)\n", named, ps2_texpack_count(texpack));
                }
#endif
#if defined(PS2_RUNNER_GRAFTS) && defined(PS2_RUNNER_DISC)
                /* ISSUE-119: PNGs named by their place in the disc's archives
                 * (menus, portraits): named from the originals on the disc */
                if (texpack && ps2_texpack_places(texpack)) dbz_texplaces_name(disc, texpack, stderr);
#endif
                if (ex && *ex) fprintf(stderr, "runner: textures exported to %s\n", ex);
                const char* tcm = getenv("PS2_RUNNER_TEXTURE_CACHE_MB");
                if (tcm && *tcm) {
                    ps2_gpu_set_texpack_cache(vk, (size_t)strtoull(tcm, NULL, 10) << 20, 0);
                    fprintf(stderr, "runner: texture cache %s MiB (PS2_RUNNER_TEXTURE_CACHE_MB, over the hardware budget)\n", tcm);
                }
                const char* nl = getenv("PS2_RUNNER_TEXTURE_NAMING_LOG"); /* DEC-133, development */
                if (nl && *nl && !ps2_gpu_set_naming_log(vk, nl)) fprintf(stderr, "runner: cannot write %s\n", nl);
                const char* tu = getenv("PS2_RUNNER_TEXTURE_USAGE"); /* DEC-132 */
                if (texpack && tu && *tu) {
                    ps2_gpu_set_texpack_usage(vk, tu);
                    usage_gpu = vk;
                }
                if (texpack || (ex && *ex)) ps2_gpu_set_texpack(vk, texpack, ex);
                const char* tw = getenv("PS2_RUNNER_TEXTURE_WAIT");
                if (texpack && tw && *tw == '1') {
                    ps2_gpu_texpack_wait(vk);
                    Ps2GpuPackStats ts = ps2_gpu_pack_stats(vk);
                    fprintf(stderr, "runner: texture pack decoded before start: %llu textures, %llu MiB%s\n", (unsigned long long)ts.preloaded,
                            (unsigned long long)(ts.cache_bytes >> 20), ts.preload_full ? " (memory budget reached)" : "");
                }
                /* HD textures (DEC-096): PS2_RUNNER_TEXTURE_UPSCALE=N[,standard|digital] */
                const char* up = getenv("PS2_RUNNER_TEXTURE_UPSCALE");
                if (up && *up) {
                    char* rest = NULL;
                    long n = strtol(up, &rest, 10);
                    int style = rest && *rest == ',' ? ps2_upscale_style(rest + 1) : PS2_UPSCALE_STANDARD;
                    if (n >= PS2_UPSCALE_MIN && n <= PS2_UPSCALE_MAX && style >= 0 && rest && (!*rest || *rest == ',')) {
                        ps2_gpu_set_upscale(vk, (int)n, style);
                        fprintf(stderr, "runner: HD textures x%ld (%s)\n", n, style == PS2_UPSCALE_DIGITAL ? "digital art" : "standard");
                    } else {
                        fprintf(stderr, "runner: PS2_RUNNER_TEXTURE_UPSCALE=%s ignored (N 2..8[,standard|digital])\n", up);
                    }
                }
            } else {
                fprintf(stderr, "runner: GPU renderer unavailable (%s): CPU renderer\n", vkerr);
                rn = "cpu";
            }
        }
#else
        if (!chosen || strcmp(rn, "auto") == 0) rn = "none";
        if (strcmp(rn, "vulkan") == 0 || strcmp(rn, "opengl") == 0 || strcmp(rn, "direct3d11") == 0) {
            fprintf(stderr, "runner: built without the GPU renderer\n");
            return 77;
        }
#endif
        if (strcmp(rn, "cpu") == 0) {
            sw = ps2_sw_create();
            if (!sw) { fprintf(stderr, "runner: out of memory\n"); return 2; }
            ps2_sw_attach(sw, &gs);
            fprintf(stderr, "runner: renderer CPU\n");
        } else if (strcmp(rn, "none") != 0 && !runner_api) {
            fprintf(stderr, "runner: unknown PS2_RUNNER_RENDERER '%s' (auto, vulkan, opengl, direct3d11, cpu, none)\n", rn);
            return 2;
        }
        runner_used = sw ? "cpu" : runner_api ? runner_api : "none";
    }
#ifdef PS2_RUNNER_WINDOW
    int slow_renderer = 0; /* DEC-174: drawn by the processor (window title) */
    /* DEC-122: the machine measured, a profile for the settings left on
     * auto. PS2_RUNNER_PROFILE=off: none (tests, comparisons).
     * FR : mesure de la machine, profil pour les reglages laisses sur auto. */
    runner_hw_scan(NULL); /* DEC-135: without the GPU renderer, scanned here */
    Ps2HwProfile prof;
    memset(&prof, 0, sizeof prof);
    prof.worker_threads = 1;
    int auto_lines = 0;
    {
        const char* pv = getenv("PS2_RUNNER_PROFILE");
        if (!(pv && !strcmp(pv, "off"))) {
            Ps2HwInfo hi;
            memset(&hi, 0, sizeof hi);
            hi.cpu_threads = ps2_hw_cpu_threads();
            hi.cpu_speed = ps2_hw_cpu_speed();
            hi.ram_mib = ps2_hw_ram_mib();
            hi.interlock = 1;
#ifdef PS2_RUNNER_VK
            if (vk) {
                hi.gpu_kind = ps2_gpu_kind(vk);
                hi.vram_mib = ps2_gpu_vram_mib(vk);
                hi.interlock = ps2_gpu_interlock(vk);
            }
#endif
            if (sw) hi.gpu_kind = PS2_GPU_KIND_SOFTWARE;
            ps2_hw_pick(&hi, &prof);
            { /* tests: PS2_RUNNER_MAX_SCALE=N replaces the profile's limit (0: none) */
                const char* ms = getenv("PS2_RUNNER_MAX_SCALE");
                if (ms && *ms) prof.max_scale = atoi(ms);
            }
            { /* DEC-208: the quality the launcher measured and chose (lines of the picture) */
                const char* al = getenv("PS2_RUNNER_AUTO_LINES");
                if (al && *al && !(sw || hi.gpu_kind == PS2_GPU_KIND_SOFTWARE)) auto_lines = atoi(al);
            }
            fprintf(stderr, "runner: hardware profile %s: %s; ram %llu MiB\n",
                    prof.tier == PS2_TIER_LOW ? "low" : prof.tier == PS2_TIER_MEDIUM ? "medium" : "high", prof.why,
                    (unsigned long long)hi.ram_mib);
            /* DEC-174: read by the launchers (launcher_core.c, lc_run_status):
             * keep the keys; the device goes last, to the end of the line
             * FR : rendu et profil, lus par les lanceurs pour le joueur */
            const char* dev = "";
#ifdef PS2_RUNNER_VK
            if (vk) dev = ps2_gpu_device_name(vk);
#endif
            slow_renderer = sw || hi.gpu_kind == PS2_GPU_KIND_SOFTWARE;
            fprintf(stderr, "runner: status renderer=%s asked=%s software=%d profile=%s device=%s\n", runner_used, runner_asked, slow_renderer,
                    prof.tier == PS2_TIER_LOW ? "low" : prof.tier == PS2_TIER_MEDIUM ? "medium" : "high", dev);
        }
    }
#endif
    frames.gs = &gs;
    frames.hw = &hw;
    frames.k = &k;
    ps2_mutex_init(&frames.m);
    ps2_cond_init(&frames.done);
#ifdef PS2_RUNNER_WINDOW
    {
        char werr[256];
        const char* title = getenv("PS2_RUNNER_TITLE");  // window title, e.g. the game's name
        char slow_title[256];
        if (slow_renderer) { /* no graphics card in use: the player sees why it is slow */
            snprintf(slow_title, sizeof slow_title, "%s - RENDU LOGICIEL (LENT)", title && *title ? title : "PS2 native");
            title = slow_title;
        }
        ps2_window_set_driver(runner_api);
#ifdef PS2_RUNNER_VK
        /* DEC-151: not while diagnostics read the captured pixels */
        if (report_gpu && !getenv("PS2_RUNNER_FRAME_SUMS") && !getenv("PS2_RUNNER_SNAP_DIR")) {
            const Ps2WindowDirect d = {report_gpu, direct_kind, direct_instance, direct_start, direct_stop, direct_present, direct_vsync, ps2_gpu_slot_of};
            ps2_window_set_direct(&d);
        } else if (report_gpu) {
            ps2_gpu_set_slots(report_gpu, 0);
        }
#endif
        frames.live = ps2_live_create(title && *title ? title : "PS2 native", !env_off("PS2_RUNNER_PACE"), werr, sizeof werr);
        if (!frames.live) fprintf(stderr, "runner: window: %s\n", werr);
        else {
            frames.want = 1;
            ps2_live_set_pal60(frames.live, k.pal60); /* DEC-130 */
            fprintf(stderr, "runner: presentation %s\n", ps2_live_driver(frames.live));
            runner_step("window");
            /* DEC-114; DEC-134: on every system by default (the player's
             * game.log then tells a GPU-bound from a CPU-bound machine; one
             * line per 10 s); PS2_RUNNER_STATS_EVERY=n changes it, 0 = off
             * FR : bilan par defaut partout (une ligne par 10 s) ; 0 = aucun */
            gs_sources_live = getenv("PS2_RUNNER_GS_SOURCES") && atoi(getenv("PS2_RUNNER_GS_SOURCES")) > 0;
            if (ps2_debug_mode_ == PS2_DBG_FULL) gs_sources_live = 1; /* DEC-147: GPU work per period */
            const char* se = getenv("PS2_RUNNER_STATS_EVERY");
            stats_every = 600;
            if (se && *se) stats_every = strtoull(se, NULL, 10);
            if (ps2_debug_mode_ && !stats_every) stats_every = 600; /* the log needs the periods */
        }
        /* PS2_RUNNER_DISPLAY=file: display settings (window size, fullscreen,
         * filter, integer scaling; ps2_display_parse) */
        const char* dcfg = getenv("PS2_RUNNER_DISPLAY");
        if (frames.live && dcfg && *dcfg) {
            Ps2DisplayOptions o;
            ps2_display_defaults(&o);
            FILE* f = fopen(dcfg, "rb");
            char text[8192], perr[300];
            size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
            if (f) fclose(f);
            text[n] = 0;
            if (!f) fprintf(stderr, "runner: display settings %s: cannot read\n", dcfg);
            else if (!ps2_display_parse(&o, text, perr, sizeof perr)) fprintf(stderr, "runner: display settings %s: ignored from %s\n", dcfg, perr);
            if (f) {
                ps2_live_display(frames.live, &o);
                runner_display_scale = o.internal_scale;
                fprintf(stderr, "runner: display: %s, window %dx%d, filter %s%s, vsync %d, hdr %s\n", o.fullscreen ? "fullscreen" : "windowed", o.width, o.height,
                        o.filter == PS2_FILTER_SHARP ? "sharp" : o.filter == PS2_FILTER_LINEAR ? "linear" : "nearest", o.integer_scale ? ", integer scaling" : "",
                        o.vsync, !o.hdr ? "off" : ps2_live_hdr_active(frames.live) ? "on" : "asked, not available (SDR screen or renderer)");
            }
        }
    }
#endif
    {
        /* internal resolution (DEC-064): no longer offered to players
         * (DEC-074): the game is drawn at the console's resolution with its
         * own textures, the picture is scaled to the screen. PS2_RUNNER_SCALE=N
         * keeps the larger drawing for tests; internal_scale of the display
         * settings is ignored. */
        const char* sc = getenv("PS2_RUNNER_SCALE");
        int want = sc && *sc ? atoi(sc) : 1;
#ifdef PS2_RUNNER_GRAFTS
        /* DEC-077: レンダリング of the game's グラフィクス screen (display.ini
         * internal_scale 1..4, or auto: DEC-095, follows the resolution) */
        /* DEC-099: NATIVE is no longer offered there; an internal_scale = 1
         * written before is AUTO (the console's resolution up to 895 lines) */
        /* DEC-108: x2..x4 are no longer offered: an older display.ini
         * with one of them gets NATIVE (auto) */
        if (!(sc && *sc)) want = 0 /* PS2_SCALE_AUTO: native resolution */;
        /* DEC-105: internal_scale = off: the console's resolution, kept */
        if (!(sc && *sc) && runner_display_scale == PS2_SCALE_OFF) want = PS2_SCALE_OFF;
#endif
#ifdef PS2_RUNNER_VK
        if (vk && want > 1) fprintf(stderr, "runner: internal scale %d\n", ps2_gpu_set_scale(vk, want));
        /* tests: PS2_RUNNER_SCALE_AT=V:N,... sets scale N at VBLANK V (as the
         * adaptive scale of DEC-070 does while playing) */
        const char* sat = getenv("PS2_RUNNER_SCALE_AT");
        for (const char* q = sat; vk && q && *q && frames.scale_n < 8;) {
            char* e;
            unsigned long long v = strtoull(q, &e, 10);
            if (*e != ':') break;
            long to = strtol(e + 1, &e, 10);
            frames.scale_gpu = vk;
            frames.scale_at[frames.scale_n] = v;
            frames.scale_to[frames.scale_n++] = (int)to;
            q = *e == ',' ? e + 1 : e;
        }
#endif
#ifdef PS2_RUNNER_WINDOW
        if (frames.live) {
            Ps2LiveMenu m = {NULL, NULL, want, getenv("PS2_RUNNER_DISPLAY"), NULL};
#ifdef PS2_RUNNER_VK
#ifdef PS2_RUNNER_GRAFTS
            const int scalable = grafts; /* レンダリング may change it while running */
#else
            const int scalable = 0;
#endif
            if (vk && (want != 1 || scalable)) { m.user = vk; m.set_scale = runner_set_scale; m.set_native = runner_set_native; }
#endif
            ps2_live_menu(frames.live, &m);
            ps2_live_set_max_scale(frames.live, prof.max_scale); /* DEC-122 */
            ps2_live_set_auto_lines(frames.live, auto_lines);    /* DEC-208 */
        }
#endif
    }
    {
        const char* sums = getenv("PS2_RUNNER_FRAME_SUMS");
        if (sums && !(frames.sums = fopen(sums, "w"))) { fprintf(stderr, "runner: cannot write %s\n", sums); return 2; }
        if (frames.sums) frames.want = 1;
        const char* snap = getenv("PS2_RUNNER_SNAP_DIR");
        if (snap && *snap) {
            const char* ev = getenv("PS2_RUNNER_SNAP_EVERY");
            unsigned long long e = ev ? strtoull(ev, NULL, 10) : 60;
            frames.snap_dir = snap;
            frames.snap_every = e ? e : 60;
            const char* from = getenv("PS2_RUNNER_SNAP_FROM");
            frames.snap_from = from ? strtoull(from, NULL, 10) : 0;
            frames.want = 1;
        }
        const char* th = getenv("PS2_RUNNER_THREADS");
#ifdef PS2_RUNNER_WINDOW
        if (th && th[0] == '1' && !prof.worker_threads)
            fprintf(stderr, "runner: one CPU thread only: VIF / GS stay on the game's thread (DEC-122)\n");
        if (th && th[0] == '1' && prof.worker_threads) {
#else
        if (th && th[0] == '1') {
#endif
            if (!ps2_hw_pipe_start(&hw)) { fprintf(stderr, "runner: worker threads not started\n"); return 2; }
            ps2_pipe_on_mark(hw.pipe, frame_mark, &frames);
        }
        k.vblank_hook = runner_vblank; /* card checks (DEC-070), then pictures if wanted */
        k.vblank_user = &frames;
    }
    {
        const char* spec = getenv("PS2_RUNNER_PRESS");
        if (spec) {
            if (!parse_presses(spec)) { fprintf(stderr, "runner: PS2_RUNNER_PRESS: bad list (button@vblank[+n],...)\n"); return 2; }
            press_k = &k;
            press_inner = iop.pad_input;
            press_inner_user = iop.pad_input_user;
            iop.pad_input = runner_pad_script;
            iop.pad_input_user = NULL;
        }
    }
#ifdef PS2_RUNNER_GRAFTS
    if (grafts) { /* DEC-202 */
        char country[3] = "", languages[256] = "";
#ifdef PS2_RUNNER_WINDOW
        ps2_window_locale(country, languages, sizeof languages);
#endif
        if (dbz_language_install(dbz_exit_version(), rcard.attached ? rcard.dir : NULL, country, languages)) {
            language_inner = iop.pad_input;
            language_inner_user = iop.pad_input_user;
            iop.pad_input = runner_pad_language;
            iop.pad_input_user = NULL;
        }
        /* DEC-214: pad-options.ini beside the display settings, one for the three games */
        static const DbzPadPageHost menu = {ps2_toast_menu};
        char file[1024] = "";
        const char* dcfg = getenv("PS2_RUNNER_DISPLAY");
        if (dcfg && strlen(dcfg) < sizeof file - 20) {
            strcpy(file, dcfg);
            char *a = strrchr(file, '/'), *b = strrchr(file, '\\');
            if (b > a) a = b;
            strcpy(a ? a + 1 : file, "pad-options.ini");
        }
        const int page = dbz_padpage_install(&c, &menu, dbz_exit_version(), file[0] ? file : NULL, dbz_language_pick(country, languages));
        fprintf(stderr, "runner: controller page: %s (DEC-214)\n", page ? "on" : "not known in this version");
        if (page) {
            pad_page_inner = iop.pad_input;
            pad_page_inner_user = iop.pad_input_user;
            iop.pad_input = runner_pad_page;
            iop.pad_input_user = NULL;
        }
#ifdef PS2_RUNNER_PAD_SPEAKER
        static const Ps2HsynAux speaker = {NULL, speaker_pick, speaker_out};
        ps2_hsyn_aux(&speaker);
#endif
    }
    {
        /* DEC-110 (Android for now): cross confirms and circle cancels in
         * the menus, as G (cross) and E (circle) on the game's own button
         * letters; fights keep the game's buttons. DBZ_CONFIRM_CROSS=1 / 0
         * turns it on / off on any platform. */
        int on = 0;
#ifdef __ANDROID__
        on = 1;
#endif
        const char* e = getenv("DBZ_CONFIRM_CROSS");
        if (e && *e) on = atoi(e) != 0;
        /* DEC-129: JAP only (US and PAL already confirm with cross) */
        if (on && grafts && dbz_graft_region() == DBZ_REGION_JAP && iop.pad_input) {
            confirm_inner = iop.pad_input;
            confirm_inner_user = iop.pad_input_user;
            iop.pad_input = runner_pad_confirm;
            iop.pad_input_user = NULL;
            dbz_exit_swapped(1);
            fprintf(stderr, "runner: cross confirms, circle cancels in the menus (DEC-110)\n");
        }
    }
#endif
    {
        const char* lim = getenv("PS2_RUNNER_VBLANKS");
        vblank_limit = lim ? strtoull(lim, NULL, 10) : 0;
        if (vblank_limit) {
            inner_vblank = k.vblank_hook;
            inner_vblank_user = k.vblank_user;
            k.vblank_hook = limit_vblank;
            k.vblank_user = &k;
        }
    }
    uint32_t entry = (uint32_t)strtoul(argv[2], NULL, 16);
    int status;
    if (RUNNER_SETJMP(jb) == 0) {
        ps2_kernel_run(&c, &k, entry); /* threads, interrupts, VSync (DEC-018); ends with a fault (Exit included) */
    } else if (fault_kind == PS2_FAULT_EXIT) {
        status = (int)(fault_addr & 0xff);
    } else if (fault_kind == PS2_FAULT_STOP && vblank_limit_hit) {
        fprintf(stderr, "runner: stopped at VBLANK %llu (PS2_RUNNER_VBLANKS)\n", (unsigned long long)vblank_limit);
        /* PS2_RUNNER_PEEK=addr,addr,...: guest words printed at the stop (diagnostic only) */
        const char* peek = getenv("PS2_RUNNER_PEEK");
        for (char* e; peek && *peek; peek = *e ? e + 1 : e) {
            uint32_t a = (uint32_t)strtoul(peek, &e, 16), ph = a & 0x1ffffffcu;
            if (e == peek) break;
            if (ph < PS2_RAM_SIZE - 4) fprintf(stderr, "runner: peek %08x = %08x\n", a, (unsigned)(c.ram[ph] | c.ram[ph + 1] << 8 | c.ram[ph + 2] << 16 | (uint32_t)c.ram[ph + 3] << 24));
        }
        dump_threads(&c, &k);
        status = 6;
#ifdef PS2_RUNNER_GRAFTS
    } else if (fault_kind == PS2_FAULT_STOP && menu_quit) {
        fprintf(stderr, "runner: EXIT chosen on the game's title menu at VBLANK %llu (DEC-097)\n", (unsigned long long)k.vblank_count);
        status = 0;
#endif
    } else if (fault_kind == PS2_FAULT_STOP) {
        /* ISSUE-101: a game that hangs is closed by the player; game.log then
         * says where each thread waits */
        fprintf(stderr, "runner: stopped by the user at VBLANK %llu\n", (unsigned long long)k.vblank_count);
#ifdef PS2_RUNNER_WINDOW
        export_log(); /* DEC-116: before the teardown, which Android may cut short */
#endif
        dump_threads(&c, &k);
        status = 5;
    } else {
        fflush(stdout);
        fprintf(stderr, "runner: %s fault at pc=%08x addr=%08x\n", ps2_fault_name(fault_kind), fault_pc, fault_addr);
        if (fault_kind == PS2_FAULT_IOP)
            fprintf(stderr, "runner: iop fault: %s (server/command %08x, function %u)\n", iop.fault_what ? iop.fault_what : "?",
                    iop.fault_sid, iop.fault_fno);
        status = 100 + fault_kind;
    }
    if (hw.pipe) { /* everything queued is done before the statistics */
        Ps2PipeStats ps = ps2_pipe_stats(hw.pipe);
        ps2_pipe_sync(hw.pipe);
        report_gs_sources(hw.pipe);
        ps2_hw_pipe_stop(&hw);
        fprintf(stderr, "runner: pipe records=%llu mbytes=%llu syncs=%llu vif_syncs=%llu full=%llu\n",
                (unsigned long long)ps.records, (unsigned long long)(ps.bytes >> 20), (unsigned long long)ps.syncs,
                (unsigned long long)ps.sync_vif, (unsigned long long)ps.waits_full);
    }
    if (frames.sums) fclose(frames.sums);
    fflush(stdout);
    fprintf(stderr, "runner: kernel calls:");
    for (int i = 0; i < 256; ++i)
        if (k.calls[i]) fprintf(stderr, " #%d x%llu", (int)(int8_t)i, (unsigned long long)k.calls[i]);
    fprintf(stderr, "\n");
    {
        uint64_t ku = 0;
        for (int i = 0; i < PS2_KU_COUNT; ++i) ku += k.unsupported[i];
        fprintf(stderr, "runner: kernel clock=%llu vblanks=%llu interrupts=%llu switches=%llu idle=%llu sema_overflows=%llu "
                        "deci2_refused=%llu kernel_unsupported=%llu idle_skipped=%llu\n",
                (unsigned long long)c.clock, (unsigned long long)k.vblank_count, (unsigned long long)k.interrupts,
                (unsigned long long)k.switches, (unsigned long long)k.idle_cycles, (unsigned long long)k.sema_overflows,
                (unsigned long long)k.deci2_refused, (unsigned long long)ku, (unsigned long long)c.idle_skipped);
        const Ps2Timers* ts = &k.timers;
        if (ts->loads || ts->stores) {
            fprintf(stderr, "runner: timers loads=%llu stores=%llu irqs=%llu", (unsigned long long)ts->loads, (unsigned long long)ts->stores, (unsigned long long)ts->irqs);
            for (int n = 0; n < 4; ++n) fprintf(stderr, " | t%d mode=%x comp=%x", n, ts->t[n].mode, ts->t[n].comp);
            fprintf(stderr, "\n");
        }
        uint64_t tu = 0;
        for (int i = 0; i < PS2_TIMU_COUNT; ++i) tu += ts->unsupported[i];
        if (tu) {
            fprintf(stderr, "runner: timers unsupported by reason:");
            for (int i = 0; i < PS2_TIMU_COUNT; ++i)
                if (ts->unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)ts->unsupported[i]);
            fprintf(stderr, "\n");
        }
    }
    {
        uint64_t iu = 0;
        for (int i = 0; i < PS2_IOPU_COUNT; ++i) iu += iop.unsupported[i];
        fprintf(stderr, "runner: iop transfers=%llu bytes=%llu commands=%llu binds=%llu calls=%llu replies=%llu reboots=%llu modules=%d "
                        "iop_unsupported=%llu\n",
                (unsigned long long)iop.transfers, (unsigned long long)iop.transfer_bytes, (unsigned long long)iop.commands,
                (unsigned long long)iop.rpc_binds, (unsigned long long)iop.rpc_calls, (unsigned long long)iop.replies,
                (unsigned long long)iop.reboots, iop.nmodules, (unsigned long long)iu);
        if (iu) { /* reasons, by PS2_IOPU_* index */
            fprintf(stderr, "runner: iop unsupported by reason:");
            for (int i = 0; i < PS2_IOPU_COUNT; ++i) if (iop.unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)iop.unsupported[i]);
            fprintf(stderr, "\n");
        }
        fprintf(stderr, "runner: cdvd searches=%llu misses=%llu last_miss=%s scmd:", (unsigned long long)iop.cd_searches,
                (unsigned long long)iop.cd_search_misses, iop.cd_last_miss[0] ? iop.cd_last_miss : "-");
        for (int i = 0; i < 0x40; ++i) if (iop.cd_scmd[i]) fprintf(stderr, " %02x x%llu", i, (unsigned long long)iop.cd_scmd[i]);
        fprintf(stderr, " | reads=%llu sectors=%llu ncmd:", (unsigned long long)iop.cd_reads, (unsigned long long)iop.cd_read_sectors);
        for (int i = 0; i < 0x40; ++i) if (iop.cd_ncmd[i]) fprintf(stderr, " %02x x%llu", i, (unsigned long long)iop.cd_ncmd[i]);
        fprintf(stderr, "\n");
        for (int i = 0; i < iop.nmodules; ++i)
            fprintf(stderr, "runner: iop module %d %s (%s)%s\n", iop.modules[i].id, iop.modules[i].name, iop.modules[i].path,
                    iop.modules[i].native ? " [native]" : " [no native services]");
        if (iop.cri) {
            const Ps2IopCri* x = iop.cri;
            int sj = 0, sjx = 0, rna = 0, dtx = 0, started = 0;
            for (int i = 0; i < PS2_CRI_RBF; ++i) sj += x->rbf[i].kind != 0;
            for (int i = 0; i < PS2_CRI_MEM; ++i) sj += x->mem[i].kind != 0;
            for (int i = 0; i < PS2_CRI_UNI; ++i) sj += x->uni[i].kind != 0;
            for (int i = 0; i < PS2_CRI_SJX; ++i) sjx += x->sjx[i].used;
            for (int i = 0; i < PS2_CRI_RNA; ++i) { rna += x->rna[i].used; started += x->rna[i].used && x->rna[i].started; }
            for (int i = 0; i < PS2_CRI_DTX; ++i) dtx += x->dtx[i].used;
            fprintf(stderr, "runner: cri calls=%llu ticks=%llu to_ee=%llu from_ee=%llu records_in=%llu records_out=%llu sj=%d sjx=%d "
                            "rna=%d started=%d dtx=%d ignored=%llu sj_errors=%llu\n",
                    (unsigned long long)x->calls, (unsigned long long)x->ticks, (unsigned long long)x->to_ee, (unsigned long long)x->from_ee,
                    (unsigned long long)x->records_in, (unsigned long long)x->records_out, sj, sjx, rna, started, dtx,
                    (unsigned long long)x->ignored_calls, (unsigned long long)x->sj_errors);
            for (int i = 0; i < PS2_CRI_RNA; ++i)
                if (x->rna[i].used) {
                    const Ps2CriRna* r = &x->rna[i];
                    fprintf(stderr, "runner: cri rna%d core=%d nch=%d started=%d sfreq=%d numchan=%d vol=%d/%d discard=%d taps=%d/%d in_bytes=%llu\n",
                            i, r->core, r->nch, r->started, r->sfreq, r->numchan, r->vol[0], r->vol[1], r->discard, r->tap[0], r->tap[1],
                            (unsigned long long)r->in_bytes);
                }
            fprintf(stderr, "runner: cri psm halves=%llu mixed_blocks=%llu nonzero_frames=%llu peak=%d\n", (unsigned long long)x->psm.halves,
                    (unsigned long long)x->psm.mixed_blocks, (unsigned long long)x->psm.nonzero_frames, x->psm.peak);
        }
        if (iop.sdr) {
            const Ps2IopSdr* s = iop.sdr;
            fprintf(stderr, "runner: sdr calls=%llu unknown=%llu user=%llu prio=%llu cb_threads=%llu main_prio=%d cb_prio=%d\n",
                    (unsigned long long)s->calls, (unsigned long long)s->unknown, (unsigned long long)s->user_cmds,
                    (unsigned long long)s->prio_cmds, (unsigned long long)s->cb_threads, s->main_prio, s->cb_prio);
        }
        if (iop.mc) {
            fprintf(stderr, "runner: mc calls=%llu functions:", (unsigned long long)iop.mc->calls);
            for (int i = 0; i < 0x100; ++i)
                if (iop.mc->per_fno[i]) fprintf(stderr, " %02x x%llu", i, (unsigned long long)iop.mc->per_fno[i]);
            fprintf(stderr, "\n");
            fprintf(stderr, "runner: mc detects=%llu infos=%llu getdirs=%llu getdir_entries=%llu port0 type=%u form=%d max_alloc=%u\n",
                    (unsigned long long)iop.mc->detects, (unsigned long long)iop.mc->infos, (unsigned long long)iop.mc->getdirs,
                    (unsigned long long)iop.mc->getdir_entries, iop.mc->port[0].type, iop.mc->port[0].form, iop.mc->port[0].info.max_allocatable);
        }
        if (iop.pad) {
            fprintf(stderr, "runner: pad calls=%llu invalid=%llu ext=%llu commands:", (unsigned long long)iop.pad->calls,
                    (unsigned long long)iop.pad->invalid, (unsigned long long)iop.pad->ext_calls);
            for (int i = 0; i < PS2_PAD_CMDS; ++i)
                if (iop.pad->per_cmd[i]) fprintf(stderr, " %02x x%llu", i, (unsigned long long)iop.pad->per_cmd[i]);
            fprintf(stderr, "\n");
            const Ps2IopPad* d = iop.pad;
            fprintf(stderr, "runner: pad vblanks=%llu frames=%llu transfers=%llu failed=%llu searches=%llu",
                    (unsigned long long)d->vblanks, (unsigned long long)d->frames, (unsigned long long)d->transfers,
                    (unsigned long long)d->failed_transfers, (unsigned long long)d->finds);
            for (int q = 0; q < PS2_PAD_PORTS; ++q)
                for (int r = 0; r < PS2_PAD_SLOTS; ++r) {
                    if (!d->slot[q][r].open) continue;
                    const uint8_t* s = ps2_iop_mem(&iop, ps2_iop_pad_slot_addr(&iop, q, r), PS2_PAD_SLOT_SIZE);
                    fprintf(stderr, " | %d.%d state=%u id=%02x req=%u act=%u press=%u", q, r, s[0x17c], s[0xc1], s[0x17e],
                            s[0x1b0], s[0x106]);
                }
            fprintf(stderr, " | ds2 id=%02x locked=%u motors=%u/%u\n", ps2_ds2_id(&d->ds2[0]), d->ds2[0].locked,
                    d->ds2[0].small_motor, d->ds2[0].large_motor);
        }
        if (npresses) fprintf(stderr, "runner: presses scripted=%d applied=%llu\n", npresses, (unsigned long long)presses_applied);
#ifdef PS2_RUNNER_GRAFTS
        if (confirm_inner) fprintf(stderr, "runner: confirm cross: swapped=%llu fight_vblanks=%llu\n", (unsigned long long)confirm_swapped, (unsigned long long)dbz_graft_fight_vblanks());
#endif
        if (iop.audio_out) {
            fprintf(stderr, "runner: audio frames=%llu wav=%d", (unsigned long long)raud.frames, raud.wav != NULL);
#ifdef PS2_RUNNER_AUDIO
            if (raud.host) {
                Ps2AudioStats as = ps2_audio_stats(raud.host);
                fprintf(stderr, " stretched=%llu shortened=%llu", (unsigned long long)as.stretched, (unsigned long long)as.shortened);
                fprintf(stderr, " played=%llu dropped=%llu underruns=%llu gaps=%llu", (unsigned long long)(as.frames_in - as.frames_dropped),
                        (unsigned long long)as.frames_dropped, (unsigned long long)as.underruns, (unsigned long long)as.gaps);
                ps2_audio_close(raud.host);
                raud.host = NULL;
#ifdef PS2_RUNNER_WINDOW
                report_audio = NULL;
#endif
            }
#endif
            fprintf(stderr, "\n");
            if (raud.wav) { rewind(raud.wav); wav_header(raud.wav, raud.frames); fclose(raud.wav); raud.wav = NULL; }
            iop.audio_out = NULL;
        }
#ifdef PS2_RUNNER_INPUT
        {
            const char* gp = rin.host ? ps2_host_input_gamepad(rin.host) : NULL;
            fprintf(stderr, "runner: input samples=%llu rumbles=%llu gamepad=%s\n", (unsigned long long)rin.samples,
                    (unsigned long long)(rin.host ? ps2_host_input_rumbles(rin.host) : 0), gp ? gp : "none");
#ifdef PS2_RUNNER_PAD_SPEAKER
            ps2_pad_speaker_close();
#endif
            ps2_host_input_destroy(rin.host);
            rin.host = NULL;
            iop.pad_input = NULL;
        }
#endif
        if (iop.am) {
            const Ps2IopAm* a = iop.am;
            fprintf(stderr, "runner: am calls=%llu init=%d illegal=%llu functions:", (unsigned long long)a->calls, a->init,
                    (unsigned long long)a->illegal);
            for (int i = 0; i < PS2_AM_FUNCS; ++i)
                if (a->per_fno[i]) fprintf(stderr, " %02x x%llu", i, (unsigned long long)a->per_fno[i]);
            fprintf(stderr, "\n");
            if (a->init) {
                fprintf(stderr, "runner: am spu_map=%llu", (unsigned long long)a->spu_maps);
                for (int i = 0; i <= PS2_AM_BANKS; ++i) fprintf(stderr, " %x", a->spu_adrs[i]);
                fprintf(stderr, "\n");
            }
            if (a->master_vol_calls)
                fprintf(stderr, "runner: am master_volume calls=%llu core0=%x/%x core1=%x/%x\n", (unsigned long long)a->master_vol_calls,
                        a->master_vol[0][0], a->master_vol[0][1], a->master_vol[1][0], a->master_vol[1][1]);
            if (a->sound_off_calls) {
                fprintf(stderr, "runner: am sound_off calls=%llu ignored=%llu port15=%llu se:", (unsigned long long)a->sound_off_calls,
                        (unsigned long long)a->sound_off_ignored, (unsigned long long)a->all_note_offs);
                for (int i = 0; i < PS2_AM_HSYN_PORTS - 1; ++i) fprintf(stderr, " %llu", (unsigned long long)a->se_note_offs[i]);
                if (a->se_note_offs[PS2_AM_HSYN_PORTS - 1]) fprintf(stderr, " se15=%llu", (unsigned long long)a->se_note_offs[PS2_AM_HSYN_PORTS - 1]);
                fprintf(stderr, "\n");
            }
            if (a->sesq_play_calls) {
                fprintf(stderr, "runner: am sesq_play calls=%llu refused=%llu selects=%llu ends=%llu cuts=%llu unknown=%llu out:",
                        (unsigned long long)a->sesq_play_calls, (unsigned long long)a->sesq_play_refused, (unsigned long long)a->sesq_selects,
                        (unsigned long long)a->sesq_ends, (unsigned long long)a->sesq_cuts, (unsigned long long)a->sesq_unknown);
                for (int i = 0; i < PS2_AM_SESQ_OUTS; ++i)
                    if (a->sesq_out[i].msgs || a->sesq_out[i].overruns)
                        fprintf(stderr, " %d:%llu/%llu", i, (unsigned long long)a->sesq_out[i].msgs, (unsigned long long)a->sesq_out[i].overruns);
                fprintf(stderr, "\n");
            }
            if (a->sesq_get_volume_calls || a->sesq_set_volume_calls) {
                fprintf(stderr, "runner: am sesq_volume get=%llu set=%llu vol:", (unsigned long long)a->sesq_get_volume_calls,
                        (unsigned long long)a->sesq_set_volume_calls);
                for (int i = 0; i < PS2_AM_SESQ_GROUPS; ++i) fprintf(stderr, " %x", a->sesq[i].volume);
                fprintf(stderr, "\n");
            }
            if (a->sesq_stop_calls)
                fprintf(stderr, "runner: am sesq_stop calls=%llu seq_stops=%llu stop_alls=%llu\n", (unsigned long long)a->sesq_stop_calls,
                        (unsigned long long)a->sesq_seq_stops, (unsigned long long)a->sesq_stop_alls);
            if (a->set_volume_calls) {
                fprintf(stderr, "runner: am port_volume calls=%llu ignored=%llu set=%04x vol:", (unsigned long long)a->set_volume_calls,
                        (unsigned long long)a->set_volume_ignored, a->port_vol_set);
                for (int i = 0; i < PS2_AM_HSYN_PORTS; ++i) fprintf(stderr, " %x", a->port_vol[i]);
                fprintf(stderr, "\n");
            }
            if (a->sein_calls) {
                fprintf(stderr, "runner: am sein calls=%llu ignored=%llu msgs:", (unsigned long long)a->sein_calls,
                        (unsigned long long)a->sein_ignored);
                for (int i = 0; i < PS2_AM_SEIN_PORTS; ++i) fprintf(stderr, " %llu", (unsigned long long)a->sein_msgs[i]);
                for (int i = 0; i < PS2_AM_SEIN_PORTS; ++i)
                    if (a->sein_msgs[i]) {
                        fprintf(stderr, " | %d id=%x", i, a->sein_last_id[i]);
                        for (int j = 0; j < 7; ++j) fprintf(stderr, "%s%02x", j ? "" : " last=", a->sein_last[i][j]);
                    }
                fprintf(stderr, "\n");
            }
            {
                const Ps2Hsyn* h = &a->hsyn;
                fprintf(stderr, "runner: hsyn recs=%llu overruns=%llu sein_overruns=%llu note_on=%llu note_off=%llu cuts=%llu "
                        "all_off=%llu sound_off=%llu steals=%llu drops=%llu fail bank=%llu lookup=%llu sample=%llu "
                        "unsupported=%llu ends=%llu peak=%u mixed=%llu late=%llu other bx=%llu cx=%llu st=%llu bx:",
                        (unsigned long long)h->recs, (unsigned long long)h->overruns, (unsigned long long)a->sein_overruns,
                        (unsigned long long)h->note_ons, (unsigned long long)h->note_offs, (unsigned long long)h->cuts,
                        (unsigned long long)h->all_offs, (unsigned long long)h->sound_offs, (unsigned long long)h->steals,
                        (unsigned long long)h->drops, (unsigned long long)h->fail_bank, (unsigned long long)h->fail_lookup,
                        (unsigned long long)h->fail_sample, (unsigned long long)h->unsupported_curve, (unsigned long long)h->ends,
                        h->peak_voices, (unsigned long long)h->mixed_frames, (unsigned long long)h->late_frames,
                        (unsigned long long)h->ctrl_other, (unsigned long long)h->cx_other, (unsigned long long)h->other_status);
                for (int i = 0; i < 0x23; ++i)
                    if (h->ctrl[i]) fprintf(stderr, " %02x=%llu", i, (unsigned long long)h->ctrl[i]);
                fprintf(stderr, "\n");
                fprintf(stderr, "runner: hsyn reverb sets=%llu bad=%llu steps=%llu clips=%llu", (unsigned long long)h->rev_sets,
                        (unsigned long long)h->rev_bad_mode, (unsigned long long)h->rev_steps, (unsigned long long)h->rev_clips);
                for (int rc = 0; rc < 2; ++rc)
                    fprintf(stderr, " core%d mode=%u evol=%x/%x size=%u", rc, h->rev[rc].mode, (unsigned)(uint16_t)h->rev[rc].evol[0],
                            (unsigned)(uint16_t)h->rev[rc].evol[1], h->rev[rc].size);
                fprintf(stderr, "\n");
                if (h->output_mode_sets)
                    fprintf(stderr, "runner: hsyn output_mode sets=%llu mono=%u\n", (unsigned long long)h->output_mode_sets, h->mono);
                if (h->midi_bytes) {
                    fprintf(stderr, "runner: hsyn midi bytes=%llu overruns=%llu msgs=%llu note_on=%llu voices=%llu freed=%llu note_off=%llu "
                            "progs=%llu prog_fail=%llu no_prog=%llu no_split=%llu bends=%llu unsupported=%llu other=%llu cc:",
                            (unsigned long long)h->midi_bytes, (unsigned long long)h->midi_overruns, (unsigned long long)h->midi_msgs,
                            (unsigned long long)h->midi_note_ons, (unsigned long long)h->midi_voices, (unsigned long long)h->midi_freed,
                            (unsigned long long)h->midi_note_offs, (unsigned long long)h->midi_progs, (unsigned long long)h->midi_prog_fail,
                            (unsigned long long)h->midi_no_prog, (unsigned long long)h->midi_no_split, (unsigned long long)h->midi_bends,
                            (unsigned long long)h->midi_unsupported, (unsigned long long)h->midi_other);
                    for (int i = 0; i < 128; ++i)
                        if (h->midi_cc[i]) fprintf(stderr, " %d=%llu", i, (unsigned long long)h->midi_cc[i]);
                    fprintf(stderr, "\n");
                }
                if (getenv("PS2_RUNNER_HSYN_VOICES"))
                    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
                        const Ps2HsynVoice* v = &h->v[i];
                        if (v->on)
                            fprintf(stderr, "runner: hsyn voice %d port=%u d1=%u id=%x age=%llu rel=%u env=%d addr=%x lsa=%x pitch=%x\n", i,
                                    v->port, v->d1, v->id, (unsigned long long)v->age, v->released, v->env, v->addr, v->lsa, v->pitch);
                    }
            }
            if (a->midi_stop_calls)
                fprintf(stderr, "runner: am midi stops=%llu play_switch_offs=%llu playing=%d\n", (unsigned long long)a->midi_stop_calls,
                        (unsigned long long)a->midi_play_switch_offs, a->midi_playing);
            if (a->midi_readies || a->midi_ready_refused)
                fprintf(stderr, "runner: am midi_ready calls=%llu refused=%llu block=%s\n", (unsigned long long)a->midi_readies,
                        (unsigned long long)a->midi_ready_refused, a->midi_ready ? "yes" : "none");
            if (a->midi_set_calls || a->midi_play_calls)
                fprintf(stderr, "runner: am midi seq set=%llu play=%llu refused=%llu ends=%llu loops=%llu volume=%llu tempo=%llu | flags=%x block=%d now=%u tempo_us=%u | out msgs=%llu bytes=%llu sysex=%llu overruns=%llu\n",
                        (unsigned long long)a->midi_set_calls, (unsigned long long)a->midi_play_calls, (unsigned long long)a->midi_play_refused,
                        (unsigned long long)a->midi_ends, (unsigned long long)a->midi_loops, (unsigned long long)a->midi_volume_calls,
                        (unsigned long long)a->midi_tempo_calls, a->midi.flags, a->midi.block, a->midi.now, a->midi.tempo,
                        (unsigned long long)a->midi_out.msgs, (unsigned long long)a->midi_out.bytes, (unsigned long long)a->midi_out.sysex,
                        (unsigned long long)a->midi_out.overruns);
            for (int core = 0; core < 2; ++core)
                if (a->effect[core].set) {
                    const struct Ps2AmEffect* e = &a->effect[core];
                    fprintf(stderr, "runner: am effect core%d mode=%x depth=%x/%x delay=%x feedback=%x cleared=%d param800=%x\n", core,
                            e->mode, e->depth_l, e->depth_r, e->delay, e->feedback, e->cleared, a->sd_param_800[core]);
                }
            if (a->init) {
                fprintf(stderr, "runner: am bd ticks=%llu transfers=%llu spu_bytes=%llu loads=%llu sound_offs=%llu voice_trans=%d total=%x done=%x banks:",
                        (unsigned long long)a->ticks, (unsigned long long)a->transfers, (unsigned long long)a->spu_bytes,
                        (unsigned long long)a->loads, (unsigned long long)a->sound_offs, a->voice_trans, a->total, a->done);
                for (int i = 0; i < PS2_AM_BANKS; ++i)
                    if (a->bank[i].loaded || a->hd_adrs[i]) fprintf(stderr, " %d:%s spu=%x hd=%x", i, a->bank[i].loaded ? "loaded" : "ready", a->bank[i].spu, a->hd_adrs[i]);
                fprintf(stderr, "\n");
            }
            if (a->sesq_readies || a->sesq_loads) {
                fprintf(stderr, "runner: am sesq readies=%llu loads=%llu stop_alls=%llu groups:", (unsigned long long)a->sesq_readies,
                        (unsigned long long)a->sesq_loads, (unsigned long long)a->sesq_stop_alls);
                for (int g = 0; g < PS2_AM_SESQ_GROUPS; ++g) {
                    const struct Ps2AmSesq* q = &a->sesq[g];
                    if (q->ready || q->loaded) fprintf(stderr, " %d:%s ready=%x data=%x", g, q->loaded ? "loaded" : "ready", q->ready, q->data);
                }
                fprintf(stderr, "\n");
            }
        }
    }
    ps2_kernel_free(&k);
    ps2_iop_free(&iop);
#ifdef PS2_RUNNER_DISC
    dbz_opening_close();
    dbz_pctext_close();
    ps2_disc_close(disc);
    if (rcard.attached && rcard.slot[rcard.cur].raw && rcard.slot[rcard.cur].dirty) runner_mcard_changed(&rcard, 0);
    if (rcard.kept || rcard.swaps || rcard.removals)
        fprintf(stderr, "runner: memory card 0: changed outside the game %llu, removed %llu, kept copies %llu\n",
                (unsigned long long)rcard.swaps, (unsigned long long)rcard.removals, (unsigned long long)rcard.kept);
    ps2_mcard_free(&rcard.slot[0]);
    ps2_mcard_free(&rcard.slot[1]);
    ps2_mcard_unlock(mc_lock);
#endif
    uint64_t gsu = 0, hwu = 0;
    for (int i = 0; i < PS2_GSU_COUNT; ++i) gsu += gs.unsupported[i];
    for (int i = 0; i < PS2_HWU_COUNT; ++i) hwu += hw.unsupported[i];
    fprintf(stderr, "runner: gs packets=%llu prims=%llu image_qwords=%llu dma=%llu gs_unsupported=%llu hw_unsupported=%llu d1_sadr=%llu/%x d2_sadr=%llu/%x\n",
            (unsigned long long)gs.packets, (unsigned long long)gs.prims, (unsigned long long)gs.image_qwords,
            (unsigned long long)hw.dma_transfers, (unsigned long long)gsu, (unsigned long long)hwu,
            (unsigned long long)hw.d1_sadr_writes, hw.d1_sadr_last, (unsigned long long)hw.d2_sadr_writes, hw.d2_sadr_last);
    if (hw.vif1_stat_writes)
        fprintf(stderr, "runner: vif1 stat_writes=%llu fdr_sets=%llu fdr=%d gs_reads=%llu/%llu pixels=%llu\n", (unsigned long long)hw.vif1_stat_writes,
                (unsigned long long)hw.vif1_fdr_sets, hw.vif1_fdr, (unsigned long long)hw.read_transfers, (unsigned long long)hw.read_qwords,
                (unsigned long long)gs.trx_read_pixels);
    if (hw.spr_transfers[0] | hw.spr_transfers[1])
        fprintf(stderr, "runner: spr dma from_spr=%llu/%llu to_spr=%llu/%llu\n",
                (unsigned long long)hw.spr_transfers[0], (unsigned long long)hw.spr_qwords[0],
                (unsigned long long)hw.spr_transfers[1], (unsigned long long)hw.spr_qwords[1]);
    fprintf(stderr, "runner: pcrtc pmode=%llx smode2=%llx dispfb1=%llx display1=%llx dispfb2=%llx display2=%llx\n",
            (unsigned long long)gs.priv[PS2_GSP_PMODE >> 4], (unsigned long long)gs.priv[PS2_GSP_SMODE2 >> 4],
            (unsigned long long)gs.priv[PS2_GSP_DISPFB1 >> 4], (unsigned long long)gs.priv[PS2_GSP_DISPLAY1 >> 4],
            (unsigned long long)gs.priv[PS2_GSP_DISPFB2 >> 4], (unsigned long long)gs.priv[PS2_GSP_DISPLAY2 >> 4]);
    fprintf(stderr, "runner: draw frame1=%llx scissor1=%llx frame2=%llx scissor2=%llx\n", (unsigned long long)gs.reg[PS2_GS_FRAME_1],
            (unsigned long long)gs.reg[PS2_GS_SCISSOR_1], (unsigned long long)gs.reg[PS2_GS_FRAME_2], (unsigned long long)gs.reg[PS2_GS_SCISSOR_2]);
    if (hwu || gsu) {
        fprintf(stderr, "runner: hw/gs unsupported by reason: hw");
        for (int i = 0; i < PS2_HWU_COUNT; ++i)
            if (hw.unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)hw.unsupported[i]);
        fprintf(stderr, " | gs");
        for (int i = 0; i < PS2_GSU_COUNT; ++i)
            if (gs.unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)gs.unsupported[i]);
        fprintf(stderr, "\n");
    }
#ifdef PS2_RUNNER_VU1
    {
        uint64_t vuu = 0, vifu = 0;
        for (int i = 0; i < PS2_VUU_COUNT; ++i) vuu += vu.unsupported[i];
        for (int i = 0; i < PS2_VIFU_COUNT; ++i) vifu += vif.unsupported[i];
        fprintf(stderr, "runner: vu1 images=%zu runs=%llu native=%llu kicks=%llu kick_qwords=%llu q_early=%llu clip_early=%llu "
                        "vif_cmds=%llu unpacked=%llu mpg=%llu direct=%llu vu_unsupported=%llu vif_unsupported=%llu\n",
                RUNNER_VU1_COUNT, (unsigned long long)vu.runs, (unsigned long long)vu.native_runs, (unsigned long long)vu.kicks, (unsigned long long)vu.kick_qwords,
                (unsigned long long)vu.q_early, (unsigned long long)vu.clip_early, (unsigned long long)vif.commands,
                (unsigned long long)vif.unpacked, (unsigned long long)vif.mpg_insns, (unsigned long long)vif.direct_qwords,
                (unsigned long long)vuu, (unsigned long long)vifu);
        if (vifu) { /* reasons, by PS2_VIFU_* index */
            fprintf(stderr, "runner: vif unsupported by reason:");
            for (int i = 0; i < PS2_VIFU_COUNT; ++i) if (vif.unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)vif.unsupported[i]);
            fprintf(stderr, "\n");
        }
        const char* dump = getenv("PS2_VU1_DUMP"); /* diagnostics: VU1 data memory at exit */
        FILE* df = dump ? fopen(dump, "wb") : NULL;
        if (df) { fwrite(vu.mem, 1, sizeof vu.mem, df); fclose(df); }
    }
#endif
    {
        const char* dump = getenv("PS2_RUNNER_RAM_DUMP"); /* diagnostics: EE main memory at exit */
        FILE* df = dump ? fopen(dump, "wb") : NULL;
        if (df) { fwrite(c.ram, 1, PS2_RAM_SIZE, df); fclose(df); }
    }
#ifdef PS2_RUNNER_WINDOW
    if (frames.live) {
        k.vblank_hook = NULL;
        Ps2LiveStats ls = ps2_live_stats(frames.live);
        fprintf(stderr, "runner: live frames=%llu black=%llu resyncs=%llu waited_ms=%llu late=%llu late_max_ms=%.1f at=%llu stalls=%llu scale_downs=%llu closed=%d scale=%d scale_changes=%llu\n",
                (unsigned long long)ls.frames, (unsigned long long)ls.black, (unsigned long long)ls.resyncs,
                (unsigned long long)(ls.waited_ns / 1000000u), (unsigned long long)ls.late, (double)ls.late_max_ns / 1e6,
                (unsigned long long)ls.late_max_frame, (unsigned long long)ls.late_big, (unsigned long long)ls.scale_downs, frames.closed, ls.scale, (unsigned long long)ls.scale_changes);
        {
            /* DEC-117: PS2_RUNNER_BENCH = 1, or a file for every frame time */
            const char* bp = getenv("PS2_RUNNER_BENCH");
            FILE* bt = bp && strcmp(bp, "1") != 0 ? fopen(bp, "w") : NULL;
            char line[512];
            if (ps2_live_bench(frames.live, bt, line, sizeof line)) fprintf(stderr, "runner: bench %s\n", line);
            if (bt) fclose(bt);
        }
#if !defined(_WIN32)
        {
            /* DEC-117: processor time of all threads and peak memory */
            struct rusage ru;
            if (getrusage(RUSAGE_SELF, &ru) == 0)
                fprintf(stderr, "runner: process cpu_user_s=%.1f cpu_sys_s=%.1f max_rss_mib=%.0f\n",
                        (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6, (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1e6,
                        (double)ru.ru_maxrss / 1024.0);
        }
#endif
        if (!frames.closed && !quit_by_menu() && !env_off("PS2_RUNNER_HOLD") && ps2_live_frame(frames.live, &gs, k.pal)) ps2_live_hold(frames.live); /* final picture */
        ps2_live_destroy(frames.live);
        frames.live = NULL;
    }
#endif
    if (argc == 4 && !write_display(&gs, argv[3])) {
        fprintf(stderr, "runner: no displayable picture\n");
        if (status == 0) status = 4;
    }
    {
        Ps2RenderStats rs;
        const char* rlabel = NULL;
#ifdef PS2_RUNNER_VK
        if (vk) {
            ps2_gpu_flush(vk);
            rs = ps2_gpu_stats(vk);
            rlabel = ps2_gpu_api_name(ps2_gpu_api(vk));
            Ps2GpuHdStats hs = ps2_gpu_hd_stats(vk);
            if (hs.scale > 1 || hs.hd_flushes)
                fprintf(stderr, "runner: hd scale=%d targets=%u hd_flushes=%llu hd_skipped=%llu pages_refreshed=%llu pages_at_picture=%llu "
                        "pictures=%llu lo_flushes=%llu lo_prims=%llu hd_tex_shown=%llu hd_tex_flushes=%llu hd_only=%llu lo_catch_ups=%llu gpu_copies=%llu hd_copies=%llu host_pages=%llu regained=%llu partial=%llu vram_blocks=%llu pages_compared=%llu pages_unwritten=%llu pages_missed=%llu vram_uploads=%llu vram_kept=%llu\n", hs.scale, hs.targets,
                        (unsigned long long)hs.hd_flushes, (unsigned long long)hs.hd_skipped, (unsigned long long)hs.pages_refreshed,
                        (unsigned long long)hs.pages_at_picture, (unsigned long long)hs.pictures, (unsigned long long)hs.lo_flushes,
                        (unsigned long long)hs.lo_prims, (unsigned long long)hs.hd_tex_shown,
                        (unsigned long long)hs.hd_tex_flushes, (unsigned long long)hs.hd_only, (unsigned long long)hs.lo_catch_ups,
                        (unsigned long long)hs.gpu_copies, (unsigned long long)hs.hd_copies, (unsigned long long)hs.host_pages,
                        (unsigned long long)hs.gone_regained, (unsigned long long)hs.partial_blocks,
                        (unsigned long long)hs.vram_blocks, (unsigned long long)hs.pages_compared,
                        (unsigned long long)hs.pages_unwritten, (unsigned long long)hs.pages_missed,
                        (unsigned long long)hs.vram_uploads, (unsigned long long)hs.vram_kept);
            Ps2GpuPackStats ps = ps2_gpu_pack_stats(vk);
            if (ps.lookups)
                fprintf(stderr, "runner: textures lookups=%llu named=%llu loaded=%llu replaced_prims=%llu exported=%llu render_targets=%llu "
                        "upscale_asked=%llu upscaled=%llu upscale_dropped=%llu compactions=%llu compacted_out=%llu rep_pic_max_kib=%llu rep_deferred=%llu moved_hits=%llu zone_hits=%llu streamed_skips=%llu upscale_waits=%llu upscale_max_mib=%llu\n",
                        (unsigned long long)ps.lookups, (unsigned long long)ps.named, (unsigned long long)ps.loaded, (unsigned long long)ps.replaced_prims,
                        (unsigned long long)ps.exported, (unsigned long long)ps.render_targets, (unsigned long long)ps.upscale_asked,
                        (unsigned long long)ps.upscaled, (unsigned long long)ps.upscale_dropped, (unsigned long long)ps.compactions,
                        (unsigned long long)ps.compacted_out, (unsigned long long)(ps.rep_pic_max_bytes >> 10),
                        (unsigned long long)ps.rep_deferred, (unsigned long long)ps.moved_hits,
                        (unsigned long long)ps.zone_hits, (unsigned long long)ps.streamed_skips,
                        (unsigned long long)ps.upscale_waits, (unsigned long long)(ps.upscale_max_bytes >> 20));
            if (texpack)
                fprintf(stderr, "runner: texture cache preloaded=%llu on_demand=%llu not_ready=%llu evicted=%llu mib=%llu preload_left=%llu "
                        "listed=%llu extra_started=%llu extra_decoded=%llu demand_peak=%llu%s\n",
                        (unsigned long long)ps.preloaded, (unsigned long long)ps.on_demand, (unsigned long long)ps.not_ready,
                        (unsigned long long)ps.cache_evicted, (unsigned long long)(ps.cache_bytes >> 20), (unsigned long long)ps.preload_left,
                        (unsigned long long)ps.usage_listed, (unsigned long long)ps.extra_started, (unsigned long long)ps.extra_decoded, (unsigned long long)ps.demand_peak,
                        ps.preload_full ? " budget_full" : "");
        }
#endif
        if (sw) {
            rs = ps2_sw_stats(sw);
            rlabel = "cpu";
        }
        if (rlabel) {
            uint64_t ru = 0;
            for (int i = 0; i < PS2_RU_COUNT; ++i) ru += rs.unsupported[i];
            fprintf(stderr, "runner: render %s drawn=%llu lines=%llu groups=%llu flushes=%llu resolves=%llu peeks=%llu readback_mib=%llu direct_pictures=%llu native_prims=%llu hd_blend_prims=%llu hd_blend_draws=%llu light_prims=%llu light_decodes=%llu render_unsupported=%llu api_errors=%llu validation=%llu\n",
                    rlabel, (unsigned long long)rs.prims_drawn, (unsigned long long)rs.lines, (unsigned long long)rs.groups, (unsigned long long)rs.flushes,
                    (unsigned long long)rs.resolves, (unsigned long long)rs.peeks, (unsigned long long)(rs.readback_kib / 1024u), (unsigned long long)rs.direct_pictures,
                    (unsigned long long)rs.native_prims, (unsigned long long)rs.hd_blend_prims, (unsigned long long)rs.hd_blend_draws,
                    (unsigned long long)rs.light_prims, (unsigned long long)rs.light_decodes, (unsigned long long)ru, (unsigned long long)rs.api_errors, (unsigned long long)rs.validation_messages);
            fprintf(stderr, "runner: device depth and blending (DEC-172): yes=%llu frame=%llu date=%llu z=%llu alpha_test=%llu blend=%llu factor=%llu draws=%llu\n",
                    (unsigned long long)rs.hw_why[1], (unsigned long long)rs.hw_why[2], (unsigned long long)rs.hw_why[3], (unsigned long long)rs.hw_why[4],
                    (unsigned long long)rs.hw_why[5], (unsigned long long)rs.hw_why[6], (unsigned long long)rs.hw_why[7], (unsigned long long)rs.native_draws);
            if (ru) {
                fprintf(stderr, "runner: render unsupported by reason:");
                for (int i = 0; i < PS2_RU_COUNT; ++i)
                    if (rs.unsupported[i]) fprintf(stderr, " %d x%llu", i, (unsigned long long)rs.unsupported[i]);
                fprintf(stderr, "\n");
            }
        }
    }
#ifdef PS2_RUNNER_VK
    if (usage_gpu && ps2_gpu_texpack_usage_save(usage_gpu)) fprintf(stderr, "runner: texture usage list written\n"); /* DEC-132 */
    usage_gpu = NULL;
    ps2_gpu_destroy(vk);
    ps2_texpack_close(texpack);
#endif
#ifdef PS2_RUNNER_MODS
    if (runner_nmods || mod_disc)
        fprintf(stderr, "runner: mods found=%u values_written=%llu files_replaced=%u disc_reads_from_mods=%llu\n", runner_nmods,
                (unsigned long long)mods_written, ps2_mod_disc_replaced(mod_disc), (unsigned long long)ps2_mod_disc_hits(mod_disc));
    for (uint32_t i = 0; i < runner_nmods; ++i) ps2_mod_free(&runner_mods[i]);
    ps2_mod_disc_free(mod_disc);
#endif
    ps2_sw_destroy(sw);
    free(vram);
    free(c.ram);
#ifdef PS2_RUNNER_WINDOW
    ps2_sampler_stop(); /* DEC-124 */
    export_log(); /* DEC-116 */
#endif
    return status;
}

/* DEC-147: the report is written when the game returns, not only at exit:
 * on Android GameActivity ends the process with System.exit, whose atexit
 * handlers did not run for the arm64 code under the emulator's translation
 * (2026-12-17); a second call does nothing */
int main(int argc, char** argv) {
    const int r = runner_main(argc, argv);
    ps2_debug_shutdown();
    return r;
}
