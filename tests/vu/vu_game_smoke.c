/* Smoke run of the game's recompiled VU1 images (tests/vu/run_vu_game.py).
 * Each image is loaded into micro memory and started at address 0 on
 * zeroed data memory, with a pair budget. This only shows that the
 * generated code links, is selected by the byte comparison, and runs
 * without leaving its sandbox; it does not check results (no oracle for
 * the game's microcode, DEC-006). */
#include "runtime/ps2_vu1.h"

#include <stdio.h>

extern const Ps2VuImage ps2_vu1_images[];
extern const size_t ps2_vu1_image_count;

int main(void) {
    static Ps2Vu vu;
    size_t found = 0, ended = 0, runaway = 0, other = 0;
    for (size_t k = 0; k < ps2_vu1_image_count; ++k) {
        const Ps2VuImage* im = &ps2_vu1_images[k];
        ps2_vu1_init(&vu, NULL, ps2_vu1_images, ps2_vu1_image_count);
        ps2_vu1_mpg(&vu, im->base / 8u, im->code, im->size / 8u);
        if (ps2_vu1_find(&vu) == im) ++found;
        vu.max_pairs = 1u << 20;
        ps2_vu1_start(&vu, im->base);
        if (vu.unsupported[PS2_VUU_RUNAWAY]) ++runaway;
        else if (vu.unsupported[PS2_VUU_PC] || vu.unsupported[PS2_VUU_INSN] || vu.unsupported[PS2_VUU_DEBUG]) ++other;
        else ++ended;
    }
    printf("images=%zu selected=%zu ended=%zu runaway=%zu stopped=%zu\n", ps2_vu1_image_count, found, ended, runaway, other);
    return found == ps2_vu1_image_count ? 0 : 1;
}
