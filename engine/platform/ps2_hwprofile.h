/* Hardware detection and profile (DEC-122).
 *
 * At start the game measures the machine it runs on: logical CPUs it may
 * use (affinity, cgroups aside), single-thread speed (a short fixed
 * workload, about 20 ms on the reference machine), RAM, and from the
 * renderer the kind of GPU (discrete, integrated, software), its memory and
 * the pixel interlock. A profile is picked from these figures; it only
 * fills in the settings left on "auto" (display.ini), never one chosen by
 * the player, and never touches the game's pace or pictures' content.
 *
 * FR : detection du materiel et profil. Mesure du processeur (fils
 * utilisables, vitesse d'un coeur), de la RAM et du GPU (type, memoire,
 * interlock) ; le profil ne remplit que les reglages laisses sur auto. */
#ifndef PS2_HWPROFILE_H
#define PS2_HWPROFILE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_GPU_KIND_UNKNOWN = 0, PS2_GPU_KIND_SOFTWARE, PS2_GPU_KIND_INTEGRATED, PS2_GPU_KIND_DISCRETE };
/* "unknown", "software", "integrated", "discrete" */
const char* ps2_gpu_kind_name(int kind);

typedef struct Ps2HwInfo {
    int cpu_threads;     /* logical CPUs this process may run on */
    int cpu_speed;       /* single-thread speed, 100 = Ryzen 5 5600 (0: not measured) */
    uint64_t ram_mib;    /* system RAM (0: unknown) */
    int gpu_kind;        /* PS2_GPU_KIND_* */
    uint64_t vram_mib;   /* GPU's own memory (integrated: 0 or shared) */
    int interlock;       /* ordered pixel interlock (DEC-042): 1 yes, 0 no */
} Ps2HwInfo;

enum { PS2_TIER_LOW = 0, PS2_TIER_MEDIUM, PS2_TIER_HIGH };

typedef struct Ps2HwProfile {
    int tier;            /* PS2_TIER_* */
    int max_scale;       /* highest internal resolution the "auto" setting
                          * may use, in times the console's lines (1: the
                          * console's; 0: no limit) */
    int worker_threads;  /* 1: VIF / GS on worker threads (ps2_pipe.h), 0: not */
    char why[256];       /* the figures that decided, for the log */
} Ps2HwProfile;

/* Logical CPUs the process may use (Linux / Android: its affinity mask;
 * Windows: process affinity; else SDL's count). At least 1. */
int ps2_hw_cpu_threads(void);
/* System RAM in MiB (0: unknown) */
uint64_t ps2_hw_ram_mib(void);
/* Single-thread speed: a fixed integer / memory / branch workload timed
 * (a warm-up, then the best of 5), 100 on the reference machine. About
 * 140 ms in all there. */
int ps2_hw_cpu_speed(void);
/* DEC-122: the same workload on `threads` threads at once; the sum of their
 * speeds (100 = one core of the reference machine): what all the cores
 * give together (SMT and shared caches included). */
int ps2_hw_cpu_speed_all(int threads);
/* The profile for a machine (pure: exposed for tests). */
void ps2_hw_pick(const Ps2HwInfo* hw, Ps2HwProfile* out);

#ifdef __cplusplus
}
#endif
#endif
