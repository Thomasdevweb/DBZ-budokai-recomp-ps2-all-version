/* FR : Detection du materiel (fils, vitesse d'un coeur, RAM, GPU) et choix du profil (DEC-122). */
/* See ps2_hwprofile.h. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* sched_getaffinity, CPU_COUNT */
#endif
#include "platform/ps2_hwprofile.h"

#include "platform/ps2_hwconfig.h" /* DEC-135: STANDARD_* and MIN_* budgets */
#include "platform/ps2_thread.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__)
#include <sched.h>
#elif defined(_WIN32)
#include <windows.h>
#endif
#if defined(__ANDROID__)
#include <sys/system_properties.h> /* DEC-135: __system_property_get */
#endif

const char* ps2_gpu_kind_name(int kind) {
    static const char* const n[] = {"unknown", "software", "integrated", "discrete"};
    return kind >= 0 && kind <= PS2_GPU_KIND_DISCRETE ? n[kind] : n[0];
}

int ps2_hw_cpu_threads(void) {
    int n = 0;
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) n = CPU_COUNT(&set);
#elif defined(_WIN32)
    DWORD_PTR proc = 0, sys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys))
        for (; proc; proc &= proc - 1) ++n;
#endif
    if (n < 1) n = SDL_GetNumLogicalCPUCores();
    return n < 1 ? 1 : n;
}

uint64_t ps2_hw_ram_mib(void) {
    const int r = SDL_GetSystemRAM();
    return r > 0 ? (uint64_t)r : 0;
}

/* The workload: like recompiled game code, integer arithmetic, loads and
 * stores over 256 KiB and branches that depend on the data. Same work on
 * every machine; the result is used so that it is not optimised away. */
static volatile uint32_t cpu_sink;

static uint64_t cpu_work(uint32_t* t, uint32_t rounds) {
    const uint64_t t0 = ps2_now_ns();
    uint32_t x = 0x9e3779b9u, acc = 0;
    for (uint32_t r = 0; r < rounds; ++r) {
        for (uint32_t i = 0; i < 65536u; ++i) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            /* each load's address depends on the previous result: one long
             * chain, the same work whatever the compiler (no vectorising,
             * no reordering across iterations) */
            uint32_t* p = &t[(x ^ acc) & 65535u];
            const uint32_t v = *p;
            /* both sides computed and chosen by a mask: no branch, which
             * one compiler predicts and another turns into a select */
            const uint32_t m = 0u - (v & 1u);
            acc = (m & (acc + (v >> 3))) | (~m & (acc ^ (v * 2654435761u)));
            *p = acc + i;
        }
    }
    cpu_sink = acc;
    return ps2_now_ns() - t0;
}

/* Rounds and time of the reference machine (Ryzen 5 5600, GCC -O2; set
 * from the measure of DEC-122: 19.6 ms, GCC -O2 to Clang -O3 within 10 %) */
#define CPU_ROUNDS 64u
#define CPU_REF_NS 19600000u

int ps2_hw_cpu_speed(void) {
    uint32_t* t = calloc(65536u, sizeof *t);
    if (!t) return 0;
    for (uint32_t i = 0; i < 65536u; ++i) t[i] = i * 2246822519u;
    /* a laptop's core starts slow and speeds up under load (measured: 49
     * at the game's start, 93 at rest on a Ryzen 3 5300U): a warm-up run
     * first, then the best of 5 */
    (void)cpu_work(t, CPU_ROUNDS * 2u);
    uint64_t best = 0;
    for (int k = 0; k < 5; ++k) {
        const uint64_t ns = cpu_work(t, CPU_ROUNDS);
        if (!best || ns < best) best = ns;
    }
    free(t);
    if (!best) return 0;
    const uint64_t s = (uint64_t)CPU_REF_NS * 100u / best;
    return s < 1 ? 1 : s > 10000 ? 10000 : (int)s;
}

typedef struct {
    Ps2Thread th;
    uint64_t ns;
} CpuJob;

static void cpu_job(void* arg) {
    CpuJob* j = (CpuJob*)arg;
    uint32_t* t = calloc(65536u, sizeof *t);
    if (!t) return;
    for (uint32_t i = 0; i < 65536u; ++i) t[i] = i * 2246822519u;
    j->ns = cpu_work(t, CPU_ROUNDS * 4u);
    free(t);
}

int ps2_hw_cpu_speed_all(int threads) {
    if (threads < 1) threads = 1;
    if (threads > 256) threads = 256;
    CpuJob* j = calloc((size_t)threads, sizeof *j);
    if (!j) return 0;
    int started = 0;
    for (int i = 0; i < threads; ++i)
        if (ps2_thread_start(&j[i].th, cpu_job, &j[i])) ++started;
        else break;
    for (int i = 0; i < started; ++i) ps2_thread_join(j[i].th);
    double sum = 0;
    for (int i = 0; i < started; ++i)
        if (j[i].ns) sum += (double)CPU_REF_NS * 4.0 * 100.0 / (double)j[i].ns;
    free(j);
    return (int)(sum + 0.5);
}

/* Thresholds from the measures of DEC-122 (PERFORMANCE_AUDIT.md):
 * - without the pixel interlock (AMD, Adreno, Mali) the barrier path's cost
 *   grows with the pixels drawn: RTX 5060 at 1440 x 1080: 33.5 pictures/s,
 *   1 % low 12.4; at the console's resolution: 58.0 / 37.5;
 * - a GPU run by the CPU (lavapipe): 7.6 pictures/s at the console's;
 * - with one core left (2 threads), 1440 x 1080 lowered the 1 % low from
 *   53.6 to 48.7 (each picture is read back and sent again: CPU work that
 *   grows with the resolution). */
void ps2_hw_pick(const Ps2HwInfo* hw, Ps2HwProfile* out) {
    memset(out, 0, sizeof *out);
    out->tier = PS2_TIER_HIGH;
    out->max_scale = 0;
    const char* reason = "fast enough for the native resolution";
    if (hw->gpu_kind == PS2_GPU_KIND_SOFTWARE) {
        out->tier = PS2_TIER_LOW;
        out->max_scale = 1;
        reason = "GPU run by the CPU: console resolution";
    } else if (!hw->interlock) {
        out->tier = PS2_TIER_LOW;
        out->max_scale = 1;
        reason = "no pixel interlock (cost grows with the pixels): console resolution";
    } else if (hw->cpu_speed > 0 && hw->cpu_speed < 50) {
        out->tier = PS2_TIER_LOW;
        out->max_scale = 1;
        reason = "slow CPU core: console resolution";
    } else if (hw->gpu_kind == PS2_GPU_KIND_INTEGRATED || hw->cpu_threads <= 2 || (hw->cpu_speed > 0 && hw->cpu_speed < 75)) {
        out->tier = PS2_TIER_MEDIUM;
        out->max_scale = 2;
        reason = "integrated GPU, few threads or modest CPU: at most twice the console's lines";
    }
    out->worker_threads = hw->cpu_threads >= 2;
    snprintf(out->why, sizeof out->why, "%s (cpu %d threads speed %d, gpu %s %llu MiB, interlock %d)", reason, hw->cpu_threads, hw->cpu_speed,
             ps2_gpu_kind_name(hw->gpu_kind), (unsigned long long)hw->vram_mib, hw->interlock);
}

/* ---- DEC-135: hardware scanner ------------------------------------------
 * FR : analyse du materiel (processeur, RAM, systeme, ecran) et plafonds de
 * memoire des textures HD (ps2_hwconfig.h). */

const char* ps2_os_name(int os) {
    static const char* const n[] = {"unknown", "Windows", "Linux", "SteamOS", "Android"};
    return os >= 0 && os <= PS2_OS_ANDROID ? n[os] : n[0];
}

const char* ps2_arch_name(int arch) {
    static const char* const n[] = {"unknown", "x86-64", "ARM64", "x86", "ARM"};
    return arch >= 0 && arch <= PS2_ARCH_ARM ? n[arch] : n[0];
}

const char* ps2_device_class_name(int cls) {
    static const char* const n[] = {"limited", "low-end PC", "mid-range PC", "high-end PC", "Steam Deck", "Android"};
    return cls >= 0 && cls <= PS2_CLASS_ANDROID ? n[cls] : n[0];
}

const char* ps2_gpu_vendor_name(uint32_t id) {
    switch (id) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: case 0x1022: return "AMD";
    case 0x8086: return "Intel";
    case 0x13B5: return "ARM";
    case 0x5143: return "Qualcomm";
    case 0x106B: return "Apple";
    case 0x1010: return "Imagination";
    case 0x10005: return "Mesa (software)";
    case 0x1414: return "Microsoft (software)";
    default: return "unknown";
    }
}

/* the line of `text` starting with `key` (then spaces / tabs and ':'): its
 * value, trimmed, into out; 0 if none */
static int field_value(const char* text, const char* key, char* out, size_t out_size) {
    const size_t kl = strlen(key);
    for (const char* l = text; l && *l;) {
        const char* nl = strchr(l, '\n');
        if (!strncmp(l, key, kl)) {
            const char* p = l + kl;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p == ':') {
                ++p;
                while (*p == ' ' || *p == '\t') ++p;
                const char* e = nl ? nl : p + strlen(p);
                while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) --e;
                size_t n = (size_t)(e - p);
                if (out_size) {
                    if (n >= out_size) n = out_size - 1;
                    memcpy(out, p, n);
                    out[n] = 0;
                }
                return 1;
            }
        }
        l = nl ? nl + 1 : NULL;
    }
    return 0;
}

uint64_t ps2_hw_meminfo_kb(const char* text, const char* key) {
    char v[64];
    if (!text || !field_value(text, key, v, sizeof v)) return 0;
    return strtoull(v, NULL, 10);
}

int ps2_hw_cpuinfo_model(const char* text, char* out, size_t out_size) {
    if (!text || !out_size) return 0;
    out[0] = 0;
    if (!field_value(text, "model name", out, out_size) && !field_value(text, "Hardware", out, out_size)) return 0;
    return out[0] != 0;
}

int ps2_hw_cpuinfo_cores(const char* text) {
    /* distinct (physical id, core id) pairs; ARM kernels give neither */
    enum { MAXP = 1024 };
    static const int none = -1;
    int pairs[MAXP][2], np = 0, phys = 0, core = none, have_core = 0;
    if (!text) return 0;
    for (const char* l = text; l && *l;) {
        const char* nl = strchr(l, '\n');
        char v[32];
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[128];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, l, len);
        line[len] = 0;
        if (field_value(line, "physical id", v, sizeof v)) phys = atoi(v);
        else if (field_value(line, "core id", v, sizeof v)) { core = atoi(v); have_core = 1; }
        else if (len == 0 || (len == 1 && line[0] == '\r')) { /* end of a processor's block */
            if (core != none) {
                int seen = 0;
                for (int i = 0; i < np && !seen; ++i) seen = pairs[i][0] == phys && pairs[i][1] == core;
                if (!seen && np < MAXP) { pairs[np][0] = phys; pairs[np][1] = core; ++np; }
            }
            phys = 0;
            core = none;
        }
        l = nl ? nl + 1 : NULL;
    }
    if (core != none) { /* last block without a blank line after it */
        int seen = 0;
        for (int i = 0; i < np && !seen; ++i) seen = pairs[i][0] == phys && pairs[i][1] == core;
        if (!seen && np < MAXP) ++np;
    }
    return have_core ? np : 0;
}

static void unquote(const char* in, char* out, size_t out_size) {
    size_t n = strlen(in);
    if (n >= 2 && (in[0] == '"' || in[0] == '\'') && in[n - 1] == in[0]) { ++in; n -= 2; }
    if (!out_size) return;
    if (n >= out_size) n = out_size - 1;
    memcpy(out, in, n);
    out[n] = 0;
}

void ps2_hw_os_release(const char* text, char* id, size_t id_size, char* pretty, size_t pretty_size) {
    if (id_size) id[0] = 0;
    if (pretty_size) pretty[0] = 0;
    for (const char* l = text; l && *l;) {
        const char* nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[256];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, l, len);
        line[len] = 0;
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        if (!strncmp(line, "ID=", 3)) unquote(line + 3, id, id_size);
        else if (!strncmp(line, "PRETTY_NAME=", 12)) unquote(line + 12, pretty, pretty_size);
        l = nl ? nl + 1 : NULL;
    }
}

int ps2_hw_is_deck_board(const char* board) {
    if (!board) return 0;
    char b[32];
    size_t n = strlen(board);
    while (n && (board[n - 1] == '\n' || board[n - 1] == '\r' || board[n - 1] == ' ')) --n;
    if (n >= sizeof b) return 0;
    memcpy(b, board, n);
    b[n] = 0;
    return !strcmp(b, "Jupiter") || !strcmp(b, "Galileo");
}

int ps2_hw_device_class(const Ps2HwScan* s) {
    if (s->os == PS2_OS_ANDROID) return PS2_CLASS_ANDROID;
    if (s->steam_deck) return PS2_CLASS_STEAM_DECK;
    const int threads = s->cpu_threads_all ? s->cpu_threads_all : s->cpu_threads;
    if ((s->ram_total_mib && s->ram_total_mib < 4000) || (threads && threads <= 2) || s->gpu_kind == PS2_GPU_KIND_SOFTWARE) return PS2_CLASS_LIMITED;
    if (s->gpu_kind == PS2_GPU_KIND_DISCRETE && s->vram_mib >= 6000 && threads >= 8 && s->ram_total_mib >= 15000) return PS2_CLASS_HIGH_PC;
    if (s->gpu_kind == PS2_GPU_KIND_DISCRETE || (threads >= 6 && s->ram_total_mib >= 12000)) return PS2_CLASS_MID_PC;
    return PS2_CLASS_LOW_PC;
}

void ps2_hw_budget(const Ps2HwScan* s, int scanner_enabled, int ram_pct, int vram_pct, Ps2HwBudget* out) {
    memset(out, 0, sizeof *out);
    out->tex_ram_mib = STANDARD_TEXTURE_RAM_BUDGET_MB;
    out->tex_vram_mib = STANDARD_TEXTURE_VRAM_BUDGET_MB;
    if (!scanner_enabled || !s) {
        snprintf(out->why, sizeof out->why, "scanner off: standard budgets");
        return;
    }
    if (ram_pct < 1) ram_pct = 1;
    if (ram_pct > 100) ram_pct = 100;
    if (vram_pct < 1) vram_pct = 1;
    if (vram_pct > 100) vram_pct = 100;
    out->shared = s->gpu_kind == PS2_GPU_KIND_INTEGRATED || s->gpu_kind == PS2_GPU_KIND_SOFTWARE || s->os == PS2_OS_ANDROID || s->steam_deck;
    const uint64_t ram_base = s->ram_avail_mib ? s->ram_avail_mib : s->ram_total_mib;
    const char* ram_from = s->ram_avail_mib ? "available RAM" : s->ram_total_mib ? "total RAM" : "RAM unknown: standard";
    const char* vram_from = "GPU memory unknown: standard";
    if (s->vram_mib && s->gpu_kind != PS2_GPU_KIND_UNKNOWN) {
        out->tex_vram_mib = s->vram_mib * (uint64_t)vram_pct / 100u;
        vram_from = out->shared ? "shared GPU memory" : "GPU memory";
    }
    if (ram_base) {
        out->tex_ram_mib = ram_base * (uint64_t)ram_pct / 100u;
        /* the GPU's part of a shared memory is RAM too: taken from the RAM
         * budget (both together stay within ram_pct). DEC-180: what the
         * renderer can really take of it (its buffer of replacements never
         * passes PS2_TEXTURE_GPU_MAX_MIB), not the whole ceiling */
        if (out->shared) {
            const uint64_t part = out->tex_vram_mib < PS2_TEXTURE_GPU_MAX_MIB ? out->tex_vram_mib : PS2_TEXTURE_GPU_MAX_MIB;
            out->tex_ram_mib = out->tex_ram_mib > part ? out->tex_ram_mib - part : 0;
        }
    }
    out->scanned = ram_base != 0 || s->vram_mib != 0;
    if (out->tex_ram_mib < MIN_TEXTURE_RAM_BUDGET_MB) { out->tex_ram_mib = MIN_TEXTURE_RAM_BUDGET_MB; out->raised = 1; }
    if (out->tex_vram_mib < MIN_TEXTURE_VRAM_BUDGET_MB) { out->tex_vram_mib = MIN_TEXTURE_VRAM_BUDGET_MB; out->raised = 1; }
    snprintf(out->why, sizeof out->why, "%d %% of %s, %d %% of %s%s%s", ram_pct, ram_from, vram_pct, vram_from,
             out->shared ? ", GPU part taken from the RAM budget (shared memory)" : "", out->raised ? ", raised to the technical minimum" : "");
}

void ps2_hw_scan_format(const Ps2HwScan* s, const Ps2HwBudget* b, char* out, size_t out_size) {
    snprintf(out, out_size,
             "class %s; os %s%s%s; cpu \"%s\" %s, %d cores, %d threads (%d usable); ram %llu MiB, available %llu MiB; "
             "gpu \"%s\" %s %s, driver %s, vram %llu MiB, available %s%llu MiB; screen %dx%d %d Hz; "
             "budgets: textures ram %llu MiB, gpu %llu MiB (%s)",
             ps2_device_class_name(s->device_class), ps2_os_name(s->os), s->os_name[0] ? " " : "", s->os_name, s->cpu_model[0] ? s->cpu_model : "unknown",
             ps2_arch_name(s->cpu_arch), s->cpu_cores, s->cpu_threads_all, s->cpu_threads, (unsigned long long)s->ram_total_mib,
             (unsigned long long)s->ram_avail_mib, s->gpu_name[0] ? s->gpu_name : "none", ps2_gpu_vendor_name(s->gpu_vendor_id),
             ps2_gpu_kind_name(s->gpu_kind), s->gpu_driver[0] ? s->gpu_driver : "unknown", (unsigned long long)s->vram_mib,
             s->vram_budget_ext ? "" : "(unknown) ", (unsigned long long)s->vram_avail_mib, s->screen_w, s->screen_h, s->screen_hz,
             (unsigned long long)b->tex_ram_mib, (unsigned long long)b->tex_vram_mib, b->why);
}

#if defined(__linux__) || defined(__ANDROID__)
/* a small system file, at most max - 1 bytes, 0-terminated; NULL if unreadable */
static char* read_text(const char* path, size_t max) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    char* t = malloc(max);
    if (!t) { fclose(f); return NULL; }
    size_t n = fread(t, 1, max - 1, f);
    fclose(f);
    t[n] = 0;
    return t;
}
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
/* the processor's brand string (CPUID 0x80000002..4) */
static int cpuid_brand(char* out, size_t out_size) {
    unsigned int r[12];
#if defined(_MSC_VER)
    int x[4];
    __cpuid(x, (int)0x80000000);
    if ((unsigned int)x[0] < 0x80000004u) return 0;
    for (int i = 0; i < 3; ++i) {
        __cpuid(x, (int)(0x80000002u + (unsigned)i));
        memcpy(&r[i * 4], x, sizeof x);
    }
#else
    unsigned int a, b, c, d;
    if (!__get_cpuid(0x80000000u, &a, &b, &c, &d) || a < 0x80000004u) return 0;
    for (unsigned i = 0; i < 3; ++i) {
        __get_cpuid(0x80000002u + i, &a, &b, &c, &d);
        r[i * 4] = a; r[i * 4 + 1] = b; r[i * 4 + 2] = c; r[i * 4 + 3] = d;
    }
#endif
    char s[49];
    memcpy(s, r, 48);
    s[48] = 0;
    const char* p = s;
    while (*p == ' ') ++p;
    size_t n = strlen(p);
    while (n && p[n - 1] == ' ') --n;
    if (!n || !out_size) return 0;
    if (n >= out_size) n = out_size - 1;
    memcpy(out, p, n);
    out[n] = 0;
    return 1;
}
#endif

void ps2_hw_scan_system(Ps2HwScan* s, int screen) {
    memset(s, 0, sizeof *s);
#if defined(__x86_64__) || defined(_M_X64)
    s->cpu_arch = PS2_ARCH_X86_64;
#elif defined(__aarch64__) || defined(_M_ARM64)
    s->cpu_arch = PS2_ARCH_ARM64;
#elif defined(__i386__) || defined(_M_IX86)
    s->cpu_arch = PS2_ARCH_X86;
#elif defined(__arm__) || defined(_M_ARM)
    s->cpu_arch = PS2_ARCH_ARM;
#endif
    s->cpu_threads = ps2_hw_cpu_threads();
    s->cpu_threads_all = SDL_GetNumLogicalCPUCores();
    if (s->cpu_threads_all < s->cpu_threads) s->cpu_threads_all = s->cpu_threads;
    s->ram_total_mib = ps2_hw_ram_mib();
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    cpuid_brand(s->cpu_model, sizeof s->cpu_model);
#endif
#if defined(__ANDROID__)
    s->os = PS2_OS_ANDROID;
#elif defined(_WIN32)
    s->os = PS2_OS_WINDOWS;
#elif defined(__linux__)
    s->os = PS2_OS_LINUX;
#endif

#if defined(__linux__) || defined(__ANDROID__)
    {
        char* mi = read_text("/proc/meminfo", 16384);
        if (mi) {
            uint64_t t = ps2_hw_meminfo_kb(mi, "MemTotal"), a = ps2_hw_meminfo_kb(mi, "MemAvailable");
            if (t) s->ram_total_mib = t / 1024u;
            s->ram_avail_mib = a / 1024u;
            free(mi);
        }
        char* ci = read_text("/proc/cpuinfo", 1u << 20);
        if (ci) {
            if (!s->cpu_model[0]) ps2_hw_cpuinfo_model(ci, s->cpu_model, sizeof s->cpu_model);
            s->cpu_cores = ps2_hw_cpuinfo_cores(ci);
            free(ci);
        }
    }
#endif
#if defined(__ANDROID__)
    {
        /* ⚠ written, not run yet: Android's system properties */
        char v[PROP_VALUE_MAX];
        if (!s->cpu_model[0] && __system_property_get("ro.soc.model", v) > 0) snprintf(s->cpu_model, sizeof s->cpu_model, "%s", v);
        if (__system_property_get("ro.build.version.release", v) > 0) snprintf(s->os_name, sizeof s->os_name, "%s", v);
    }
#elif defined(__linux__)
    {
        char* osr = read_text("/etc/os-release", 8192);
        if (!osr) osr = read_text("/usr/lib/os-release", 8192);
        if (osr) {
            char id[64];
            ps2_hw_os_release(osr, id, sizeof id, s->os_name, sizeof s->os_name);
            if (!strcmp(id, "steamos")) s->os = PS2_OS_STEAMOS;
            free(osr);
        }
        char* vendor = read_text("/sys/class/dmi/id/sys_vendor", 64);
        char* board = read_text("/sys/class/dmi/id/board_name", 64);
        if (vendor && !strncmp(vendor, "Valve", 5) && ps2_hw_is_deck_board(board)) s->steam_deck = 1;
        free(vendor);
        free(board);
    }
#elif defined(_WIN32)
    {
        /* ⚠ written, compile-checked only: not run on Windows yet */
        MEMORYSTATUSEX ms;
        ms.dwLength = sizeof ms;
        if (GlobalMemoryStatusEx(&ms)) {
            s->ram_total_mib = ms.ullTotalPhys >> 20;
            s->ram_avail_mib = ms.ullAvailPhys >> 20;
        }
        DWORD len = 0;
        GetLogicalProcessorInformation(NULL, &len);
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION* li = len ? malloc(len) : NULL;
        if (li && GetLogicalProcessorInformation(li, &len)) {
            for (DWORD i = 0; i < len / sizeof *li; ++i)
                if (li[i].Relationship == RelationProcessorCore) ++s->cpu_cores;
        }
        free(li);
        if (!s->cpu_model[0]) {
            HKEY k;
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &k) == ERROR_SUCCESS) {
                DWORD type = 0, n = (DWORD)sizeof s->cpu_model - 1;
                if (RegQueryValueExA(k, "ProcessorNameString", NULL, &type, (BYTE*)s->cpu_model, &n) == ERROR_SUCCESS && type == REG_SZ)
                    s->cpu_model[n < sizeof s->cpu_model ? n : sizeof s->cpu_model - 1] = 0;
                else
                    s->cpu_model[0] = 0;
                RegCloseKey(k);
            }
        }
        typedef LONG(WINAPI * RtlGetVersionFn)(RTL_OSVERSIONINFOW*);
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        RtlGetVersionFn gv = nt ? (RtlGetVersionFn)(void*)GetProcAddress(nt, "RtlGetVersion") : NULL;
        RTL_OSVERSIONINFOW v;
        memset(&v, 0, sizeof v);
        v.dwOSVersionInfoSize = sizeof v;
        if (gv && gv(&v) == 0)
            snprintf(s->os_name, sizeof s->os_name, "%s (build %lu)", v.dwMajorVersion == 10 && v.dwBuildNumber >= 22000 ? "11" : v.dwMajorVersion == 10 ? "10" : "older",
                     (unsigned long)v.dwBuildNumber);
    }
#endif
    if (screen && (SDL_WasInit(SDL_INIT_VIDEO) || SDL_InitSubSystem(SDL_INIT_VIDEO))) {
        const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
        if (m) {
            const float d = m->pixel_density > 0.0f ? m->pixel_density : 1.0f;
            s->screen_w = (int)((float)m->w * d + 0.5f);
            s->screen_h = (int)((float)m->h * d + 0.5f);
            s->screen_hz = (int)(m->refresh_rate + 0.5f);
        }
    }
    s->device_class = ps2_hw_device_class(s);
}
