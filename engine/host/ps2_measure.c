/* FR : mesure de la machine pour le lanceur (ps2_measure.h, DEC-208). */
#include "host/ps2_measure.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "graphics/ps2_gpu.h"
#include "graphics/ps2_gs.h"
#include "platform/ps2_hwprofile.h"
#include "platform/ps2_live.h"

enum { BUF_W = 512, BUF_H = 448, TEX = 8192, DRAWS = 24 };

static void vertex(Ps2Gs* gs, uint32_t x, uint32_t y, uint32_t z, float s, float t) {
    const float q = 1.0f;
    uint32_t sb, tb, qb;
    memcpy(&sb, &s, 4);
    memcpy(&tb, &t, 4);
    memcpy(&qb, &q, 4);
    ps2_gs_write(gs, PS2_GS_RGBAQ, 0x60808080u | (uint64_t)qb << 32);
    ps2_gs_write(gs, PS2_GS_ST, sb | (uint64_t)tb << 32);
    ps2_gs_write(gs, PS2_GS_XYZ2, x << 4 | (uint64_t)(y << 4) << 16 | (uint64_t)z << 32);
}

static void pictures(Ps2Gpu* g, Ps2Gs* gs) {
    static const uint8_t cx[6] = {0, 1, 0, 1, 1, 0}, cy[6] = {0, 0, 1, 0, 1, 1};
    for (uint32_t i = 0; i < DRAWS; ++i) {
        ps2_gs_write(gs, PS2_GS_PRIM, 3 | 1u << 3 | 1u << 4 | 1u << 6);
        for (int v = 0; v < 6; ++v) vertex(gs, cx[v] * BUF_W, cy[v] * BUF_H, 100 + i, cx[v], cy[v]);
    }
    ps2_gpu_flush(g);
}

/* draws for warm_ms (the clocks go up, the programs are compiled), then for
 * at least run_ms: microseconds of one whole picture */
static double measure(Ps2Gpu* g, Ps2Gs* gs, uint32_t w, uint32_t h, unsigned warm_ms, unsigned run_ms) {
    ps2_gpu_set_native(g, w, h);
    uint32_t dw = 0, dh = 0;
    ps2_gs_display_field(gs, NULL, 0, &dw, &dh, 0);
    uint64_t t0 = ps2_live_now_ns();
    do {
        pictures(g, gs);
        ps2_gpu_forget(g); /* waits for the GPU */
    } while (ps2_live_now_ns() - t0 < warm_ms * 1000000ull);
    /* the quickest group: the others also hold what other programs did */
    uint64_t best = UINT64_MAX, now = ps2_live_now_ns();
    t0 = now;
    do {
        const uint64_t from = now;
        for (int i = 0; i < 4; ++i) pictures(g, gs);
        ps2_gpu_forget(g);
        now = ps2_live_now_ns();
        if (now - from < best) best = now - from;
    } while (now - t0 < run_ms * 1000000ull);
    return (double)best / 1000.0 / (4.0 * DRAWS);
}

int ps2_measure_run(const char* path) {
    static const Ps2GpuApi order[] = {PS2_GPU_VULKAN, PS2_GPU_D3D11, PS2_GPU_OPENGL};
    const uint32_t lw = 640, lh = 480, hw = 1920, hh = 1440;
    char err[200] = "";
    Ps2Gpu* g = NULL;
    for (size_t i = 0; i < sizeof order / sizeof order[0] && !g; ++i) {
        if (!ps2_gpu_api_built(order[i])) continue;
        const char* noil = getenv("PS2_VK_NO_INTERLOCK"); /* as the game (tests) */
        Ps2GpuOptions o = {0, 0, noil && noil[0] == '1', order[i], 0, 1};
        g = ps2_gpu_create(&o, err, sizeof err);
    }
    if (!g) {
        fprintf(stderr, "measure: %s\n", err);
        return 77;
    }
    uint32_t* vram = (uint32_t*)calloc(PS2_GS_VRAM_WORDS, 4);
    Ps2Gs* gs = (Ps2Gs*)calloc(1, sizeof *gs);
    double low = 0, high = 0;
    if (vram && gs) {
        ps2_gs_init(gs, vram);
        ps2_gpu_attach(g, gs);
        uint32_t r = 1;
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 64; ++x) {
                r = r * 1103515245u + 12345u;
                ps2_gs_write_pixel(vram, PS2_PSMCT32, TEX, 1, x, y, (r >> 8 & 0x00ffffffu) | 0x60000000u);
            }
        ps2_gs_write(gs, PS2_GS_FRAME_1, (uint64_t)(BUF_W / 64) << 16);
        ps2_gs_write(gs, PS2_GS_ZBUF_1, 128u | 1u << 24 | 1ull << 32);
        ps2_gs_write(gs, PS2_GS_SCISSOR_1, (uint64_t)(BUF_W - 1) << 16 | (uint64_t)(BUF_H - 1) << 48);
        ps2_gs_write(gs, PS2_GS_XYOFFSET_1, 0);
        ps2_gs_write(gs, PS2_GS_TEST_1, 1u << 16 | 2u << 17);
        ps2_gs_write(gs, PS2_GS_ALPHA_1, 0 | 1u << 2 | 0u << 4 | 1u << 6);
        ps2_gs_write(gs, PS2_GS_COLCLAMP, 1);
        ps2_gs_write(gs, PS2_GS_TEX0_1, TEX | 1u << 14 | (uint64_t)PS2_PSMCT32 << 20 | 6ull << 26 | 6ull << 30 | 1ull << 34);
        ps2_gs_write(gs, PS2_GS_TEX1_1, 1u << 5 | 1u << 6);
        ps2_gs_write(gs, PS2_GS_CLAMP_1, 0);
        ps2_gs_priv_write(gs, PS2_GSP_PMODE, 1);
        ps2_gs_priv_write(gs, PS2_GSP_DISPFB1, (BUF_W / 64) << 9);
        ps2_gs_priv_write(gs, PS2_GSP_DISPLAY1, (uint64_t)(BUF_W * 4 - 1) << 32 | (uint64_t)(BUF_H - 1) << 44 | 3ull << 23);
        #ifdef __ANDROID__
        const unsigned warm = 1500; /* the programs per kind of primitive are compiled meanwhile (DEC-207) */
#else
        const unsigned warm = 500;
#endif
        high = measure(g, gs, hw, hh, warm, 250);
        low = measure(g, gs, lw, lh, 50, 200);
    }
    FILE* f = high > 0 ? fopen(path, "w") : NULL;
    int ok = f != NULL;
    if (f) {
        fprintf(f, "gpu = %s\nkind = %s\nvram_mib = %llu\ninterlock = %d\ncpu_threads = %d\ncpu_speed = %d\nram_mib = %llu\n", ps2_gpu_device_name(g),
                ps2_gpu_kind_name(ps2_gpu_kind(g)), (unsigned long long)ps2_gpu_vram_mib(g), ps2_gpu_interlock(g), ps2_hw_cpu_threads(),
                ps2_hw_cpu_speed(), (unsigned long long)ps2_hw_ram_mib());
        fprintf(f, "low_w = %u\nlow_h = %u\ndraw_us_low = %.2f\nhigh_w = %u\nhigh_h = %u\ndraw_us_high = %.2f\n", lw, lh, low, hw, hh, high);
        ok = !ferror(f);
        ok = fclose(f) == 0 && ok;
    }
    ps2_gpu_destroy(g);
    free(gs);
    free(vram);
    return ok ? 0 : 1;
}
