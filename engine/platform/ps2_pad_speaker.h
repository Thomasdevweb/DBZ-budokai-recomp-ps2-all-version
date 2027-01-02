/* FR : Haut-parleur de la DualShock 4 et de la DualSense branchees en USB (DEC-215). */
/* DEC-215: over USB these two pads are also a sound card. This opens it (the
 * playback device whose name is the pad's), asks the pad to use its own
 * speaker, and plays the mono sound given. Over Bluetooth there is no sound
 * card: nothing is opened. All from one thread. */
#ifndef PS2_PAD_SPEAKER_H
#define PS2_PAD_SPEAKER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* pad: 4 DualShock 4, 5 DualSense, 0 none (closes). Cheap: looks at the
 * devices every 2 s at most. 1 while the speaker is open. */
int ps2_pad_speaker_poll(int pad, uint64_t vblank);
/* 48 kHz mono, 0..100 %: dropped when nothing is open */
void ps2_pad_speaker_push(const int16_t* mono, uint32_t n, int volume);
void ps2_pad_speaker_close(void);

/* the two reports, for the tests. Return their size. */
uint32_t ps2_pad_speaker_ds4_report(uint8_t out[32]);
uint32_t ps2_pad_speaker_ds5_effect(uint8_t out[47]);

#ifdef __cplusplus
}
#endif
#endif
