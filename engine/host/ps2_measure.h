/* ps2_measure.h - DEC-208: what this machine can draw, measured for the
 * launchers (ps2-game --measure FILE).
 * FR : mesure de la machine (GPU, processeur, memoire) pour que le lanceur
 * choisisse la qualite de l'image. */
#ifndef PS2_MEASURE_H
#define PS2_MEASURE_H
#ifdef __cplusplus
extern "C" {
#endif
/* Draws primitives like a fight's (textured, filtered, blended, depth
 * tested, over the whole picture) on the renderer the game would take, at
 * two sizes, for about a second in all, without a window. Writes "key =
 * value" lines: gpu, kind, vram_mib, interlock, cpu_threads, cpu_speed,
 * ram_mib, and draw_us_low / draw_us_high (microseconds of one whole
 * picture at low_w x low_h / high_w x high_h). 0 when written, 77 without
 * a GPU renderer, 1 on a failed write. */
int ps2_measure_run(const char* path);
#ifdef __cplusplus
}
#endif
#endif
