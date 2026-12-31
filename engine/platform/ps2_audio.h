/* Host sound output (DEC-041): the frames the native sound drivers produce
 * (16-bit, left / right interleaved, 48 kHz) are queued to the default
 * playback device through an SDL3 audio stream. The game's time is the
 * guest clock, paced to real time by the live window (DEC-028): the queue
 * then stays short. When the host falls behind, frames beyond
 * PS2_AUDIO_MAX_QUEUE_MS of queue are dropped (a gap in the sound) rather
 * than letting the delay grow; when it runs ahead of the queue, SDL plays
 * silence: each push that finds the queue empty while playing is counted
 * as an underrun (an audible gap when the game falls behind real time); the
 * device is then paused until PS2_AUDIO_LEAD_MS are queued again, so that
 * small timing jitter is absorbed instead of heard (also at the start). Nothing of the SPU2 is reproduced here. */
#ifndef PS2_AUDIO_H
#define PS2_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_AUDIO_RATE 48000
#define PS2_AUDIO_MAX_QUEUE_MS 200
/* queued before playing starts, and again after an underrun: the delay the
 * game may fall behind real time without a gap (DEC-059: 80 ms covers the
 * heaviest passage of SLPS-25174's introduction on the reference PC) */
#define PS2_AUDIO_LEAD_MS 80
/* DEC-175: below LOW ms queued the sound is made a little longer (up to
 * PS2_STRETCH_ADD_PCT, same pitch) until BACK ms; above HIGH ms (the game
 * caught up) a little shorter until the lead. In between: untouched. */
#define PS2_AUDIO_STRETCH_LOW_MS 45
#define PS2_AUDIO_STRETCH_BACK_MS 60
#define PS2_AUDIO_STRETCH_HIGH_MS 130

typedef struct Ps2Audio Ps2Audio;

typedef struct Ps2AudioStats {
    uint64_t frames_in, frames_dropped;
    uint64_t underruns; /* pushes that found the queue empty while playing */
    uint64_t gaps;      /* of which audible: the game kept sending sound (last push
                         * under 40 ms before) but the host fell behind (DEC-070);
                         * the others follow a pause of the game's own output */
    uint64_t stretched, shortened; /* DEC-175: frames added / left out */
    uint64_t errors;    /* DEC-173: sound the host refused (SDL) */
} Ps2AudioStats;

/* Opens the default playback device; NULL (and *why set) if there is none. */
Ps2Audio* ps2_audio_open(const char** why);
/* Ps2Iop.audio_out hook: user is the Ps2Audio. */
void ps2_audio_push(void* user, const int16_t* lr, uint32_t frames);
/* DEC-175: 1 longer, -1 shorter, 0 as it is, from what it was and the frames
 * queued (pure: tests) */
int ps2_audio_stretch_for(int now, uint32_t queued);
/* DEC-173: smallest queue a push found while playing since the last call, in
 * ms; -1 if none. Same thread as ps2_audio_push. */
int ps2_audio_take_low_ms(Ps2Audio* a);
/* Frames currently queued (not yet played). */
uint32_t ps2_audio_queued(const Ps2Audio* a);
Ps2AudioStats ps2_audio_stats(const Ps2Audio* a);

/* Writes the SDL driver and the playback device actually opened (system
 * default), e.g. "pipewire, Headset", for the game log.
 * FR : pilote et sortie son reellement utilises (journal du jeu). */
void ps2_audio_describe(const Ps2Audio* a, char* out, size_t out_size);
void ps2_audio_close(Ps2Audio* a);

#ifdef __cplusplus
}
#endif
#endif
