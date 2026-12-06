/* FR : Tests de la detection du materiel et du choix du profil (DEC-122). */
#include "platform/ps2_hwprofile.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK_EQ(a, b) do { ++checks; if ((a) != (b)) { ++failures; fprintf(stderr, "%s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); } } while (0)

int main(int argc, char** argv) {
    /* measures of this machine (also: ps2-hwprofile-tests --probe) */
    const int threads = ps2_hw_cpu_threads();
    const int speed = ps2_hw_cpu_speed();
    CHECK_EQ(threads >= 1, 1);
    CHECK_EQ(speed >= 1, 1);
    if (argc > 1 && !strcmp(argv[1], "--probe")) {
        const int all = ps2_hw_cpu_speed_all(threads);
        printf("probe: cpu_threads=%d cpu_speed_1=%d cpu_speed_all=%d ram_mib=%d\n", threads, speed, all, SDL_GetSystemRAM());
        return 0;
    }
    CHECK_EQ(strcmp(ps2_gpu_kind_name(PS2_GPU_KIND_DISCRETE), "discrete"), 0);
    CHECK_EQ(strcmp(ps2_gpu_kind_name(99), "unknown"), 0);
    {   /* DEC-122: profiles of measured machines */
        Ps2HwProfile p;
        const Ps2HwInfo desk = {12, 100, 62173, PS2_GPU_KIND_DISCRETE, 8151, 1}; /* Ryzen 5 5600, RTX 5060 */
        ps2_hw_pick(&desk, &p);
        CHECK_EQ(p.tier, PS2_TIER_HIGH); CHECK_EQ(p.max_scale, 0); CHECK_EQ(p.worker_threads, 1);
        const Ps2HwInfo lap = {8, 93, 7502, PS2_GPU_KIND_INTEGRATED, 512, 0};    /* Ryzen 3 5300U, Vega iGPU */
        ps2_hw_pick(&lap, &p);
        CHECK_EQ(p.tier, PS2_TIER_LOW); CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo lvp = {12, 100, 62173, PS2_GPU_KIND_SOFTWARE, 0, 1};     /* lavapipe */
        ps2_hw_pick(&lvp, &p);
        CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo igpu = {8, 90, 16000, PS2_GPU_KIND_INTEGRATED, 0, 1};    /* integrated with interlock (Intel) */
        ps2_hw_pick(&igpu, &p);
        CHECK_EQ(p.tier, PS2_TIER_MEDIUM); CHECK_EQ(p.max_scale, 2);
        const Ps2HwInfo slow = {4, 40, 4000, PS2_GPU_KIND_DISCRETE, 2048, 1};
        ps2_hw_pick(&slow, &p);
        CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo one = {1, 100, 4000, PS2_GPU_KIND_DISCRETE, 2048, 1};
        ps2_hw_pick(&one, &p);
        CHECK_EQ(p.worker_threads, 0); CHECK_EQ(p.max_scale, 2);
        CHECK_EQ(p.why[0] != 0, 1);
    }
    printf("hwprofile: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
