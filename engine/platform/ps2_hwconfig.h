// HARDWARE RESOURCE CONFIGURATION
#define HARDWARE_SCANNER_ENABLED true
#define MAX_RAM_USAGE_PERCENT 20
#define MAX_VRAM_USAGE_PERCENT 10

// Standard budgets, used when HARDWARE_SCANNER_ENABLED is false or when a
// figure cannot be measured (MiB)
#define STANDARD_TEXTURE_RAM_BUDGET_MB 2048
#define STANDARD_TEXTURE_VRAM_BUDGET_MB 256

// Technical minimums: below them a single HD texture would not fit (MiB)
#define MIN_TEXTURE_RAM_BUDGET_MB 256
#define MIN_TEXTURE_VRAM_BUDGET_MB 64

// Most the renderer ever takes of the GPU budget (ps2_gpu.cpp checks it), MiB
#define PS2_TEXTURE_GPU_MAX_MIB 256

/* Hardware resource configuration (DEC-135). Edit the values above, then
 * rebuild the game. They are CEILINGS for the memory the HD texture
 * replacements may hold, never targets: nothing is allocated to reach them.
 *  - HARDWARE_SCANNER_ENABLED: true: the machine is scanned at start
 *    (ps2_hwprofile.h) and the budgets below are computed from it; false: no
 *    scan, the STANDARD_* budgets.
 *  - MAX_RAM_USAGE_PERCENT: decoded textures kept in system RAM, in percent
 *    of the RAM available at start (also never more than the cache's own
 *    limit, a quarter of the RAM).
 *  - MAX_VRAM_USAGE_PERCENT: the GPU buffer of replacements, in percent of
 *    the GPU's memory (also never more than 256 MiB nor the device's
 *    largest storage buffer). Integrated GPUs share the system RAM: their
 *    part (what the buffer can really take, DEC-180) is also taken out of
 *    the RAM budget.
 * When a budget is full, the textures drawn least recently make room and
 * are loaded again when drawn again (the original is drawn meanwhile, a few
 * pictures); quality is never lowered.
 * PS2_RUNNER_TEXTURE_CACHE_MB=N (environment) still sets the RAM cache
 * exactly, over this file.
 *
 * FR : configuration des ressources materielles : plafonds (jamais des
 * objectifs) de memoire pour les textures HD, en pourcentage de la RAM
 * disponible et de la memoire du GPU ; false = pas d'analyse, budgets
 * standard. Recompiler apres modification. */
#ifndef PS2_HWCONFIG_H
#define PS2_HWCONFIG_H

#ifndef __cplusplus
#include <stdbool.h> /* `true` / `false` above */
#endif

#endif
