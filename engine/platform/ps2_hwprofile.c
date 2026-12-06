/* FR : Detection du materiel (fils, vitesse d'un coeur, RAM, GPU) et choix du profil (DEC-122). */
/* See ps2_hwprofile.h. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* sched_getaffinity, CPU_COUNT */
#endif
#include "platform/ps2_hwprofile.h"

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
