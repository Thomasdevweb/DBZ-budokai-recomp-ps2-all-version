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
                          * may use, in times the console's lines and
                          * 640 pixels wide (DEC-149) (1: the console's;
                          * 0: no limit) */
    int worker_threads;  /* 1: VIF / GS on worker threads (ps2_pipe.h), 0: not */
    char why[256];       /* the figures that decided, for the log */
} Ps2HwProfile;

/* DEC-135: the hardware scanner. Everything the game can learn about the
 * machine at start, without a benchmark: processor, RAM, GPU, screen,
 * system. Read only (files of /proc and /sys on Linux / Android, system
 * calls on Windows); nothing is changed on the machine.
 * FR : analyse du materiel (processeur, RAM, GPU, ecran, systeme) au
 * demarrage, en lecture seule. */
enum { PS2_OS_UNKNOWN = 0, PS2_OS_WINDOWS, PS2_OS_LINUX, PS2_OS_STEAMOS, PS2_OS_ANDROID };
enum { PS2_ARCH_UNKNOWN = 0, PS2_ARCH_X86_64, PS2_ARCH_ARM64, PS2_ARCH_X86, PS2_ARCH_ARM };
/* device class: what the machine is, for the log and the budgets */
enum { PS2_CLASS_LIMITED = 0, PS2_CLASS_LOW_PC, PS2_CLASS_MID_PC, PS2_CLASS_HIGH_PC, PS2_CLASS_STEAM_DECK, PS2_CLASS_ANDROID };

typedef struct Ps2HwScan {
    char cpu_model[96];      /* "" if unknown */
    int cpu_arch;            /* PS2_ARCH_* (of this build) */
    int cpu_cores;           /* physical cores (0: unknown) */
    int cpu_threads_all;     /* logical CPUs of the machine */
    int cpu_threads;         /* logical CPUs this process may use (ps2_hw_cpu_threads) */
    uint64_t ram_total_mib;  /* 0: unknown */
    uint64_t ram_avail_mib;  /* free for programs now (Linux MemAvailable, Windows AvailPhys); 0: unknown */
    int os;                  /* PS2_OS_* */
    char os_name[96];        /* distribution / version, "" if unknown */
    int steam_deck;          /* 1: Valve board Jupiter (LCD) or Galileo (OLED) */
    int screen_w, screen_h;  /* primary display mode, pixels (0: unknown) */
    int screen_hz;           /* refresh rate, rounded (0: unknown) */
    /* GPU, filled by the renderer (ps2_gpu_info; zero without one) */
    char gpu_name[128];
    char gpu_driver[64];
    uint32_t gpu_vendor_id, gpu_device_id;
    int gpu_kind;            /* PS2_GPU_KIND_* */
    uint64_t vram_mib;       /* GPU memory (device-local heaps); integrated: the part the driver shows */
    uint64_t vram_avail_mib; /* free now for this process (VK_EXT_memory_budget), 0: unknown */
    int vram_budget_ext;     /* 1: vram_avail_mib from VK_EXT_memory_budget */
    int device_class;        /* PS2_CLASS_*, ps2_hw_device_class() */
} Ps2HwScan;

const char* ps2_os_name(int os);
const char* ps2_arch_name(int arch);
const char* ps2_device_class_name(int cls);
/* "NVIDIA", "AMD", "Intel", "ARM", "Qualcomm", "Apple", "Mesa (software)",
 * "Microsoft (software)", "unknown" (PCI vendor ids) */
const char* ps2_gpu_vendor_name(uint32_t vendor_id);

/* Processor, RAM, system; screen if `screen` (initialises SDL's video
 * subsystem when it is not: call only where a window will be opened). GPU
 * fields left at 0 (filled by the caller from the renderer), device_class
 * computed from what is known. */
void ps2_hw_scan_system(Ps2HwScan* s, int screen);
/* The class from the figures (pure: tests). */
int ps2_hw_device_class(const Ps2HwScan* s);

/* Parsers of the system's files (pure: tests). Bounded, text untrusted. */
/* value in kB of `key` ("MemAvailable") in /proc/meminfo text; 0 if absent */
uint64_t ps2_hw_meminfo_kb(const char* text, const char* key);
/* processor name of /proc/cpuinfo text ("model name", else "Hardware"); 0 if none */
int ps2_hw_cpuinfo_model(const char* text, char* out, size_t out_size);
/* physical cores of /proc/cpuinfo text (distinct physical id / core id); 0 if unknown */
int ps2_hw_cpuinfo_cores(const char* text);
/* ID= and PRETTY_NAME= of /etc/os-release text (quotes removed) */
void ps2_hw_os_release(const char* text, char* id, size_t id_size, char* pretty, size_t pretty_size);
/* 1 if a DMI board name is a Steam Deck's ("Jupiter", "Galileo") */
int ps2_hw_is_deck_board(const char* board);

/* DEC-135: memory budgets of the HD texture replacements (ceilings).
 * FR : plafonds de memoire des textures HD. */
typedef struct Ps2HwBudget {
    uint64_t tex_ram_mib;  /* decoded textures kept in RAM (texture cache) */
    uint64_t tex_vram_mib; /* GPU buffer of the replacements */
    int scanned;           /* 0: standard budgets (scanner off or figures unknown) */
    int shared;            /* 1: GPU memory is system RAM (integrated, software, Android, Deck) */
    int raised;            /* 1: a percentage gave less than the technical minimum */
    char why[200];
} Ps2HwBudget;
/* The budgets from a scan (pure: tests). scanner off: STANDARD_*. RAM:
 * ram_pct of the available RAM (total if unknown); VRAM: vram_pct of the
 * GPU's memory; shared memory: the VRAM part is also taken from the RAM
 * one. Each at least its MIN_* (ps2_hwconfig.h). */
void ps2_hw_budget(const Ps2HwScan* s, int scanner_enabled, int ram_pct, int vram_pct, Ps2HwBudget* out);
/* One line with every figure and the budgets, for the log (no newline). */
void ps2_hw_scan_format(const Ps2HwScan* s, const Ps2HwBudget* b, char* out, size_t out_size);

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
