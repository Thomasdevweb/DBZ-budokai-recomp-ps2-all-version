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
    printf("hwprofile: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
