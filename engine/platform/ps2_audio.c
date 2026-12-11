/* FR : Sortie son de l'hôte (SDL3). */
/* Host sound output through SDL3 (DEC-041): see ps2_audio.h. */
#include "platform/ps2_audio.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

struct Ps2Audio {
    SDL_AudioStream* stream;
    Ps2AudioStats st;
    int playing; /* device resumed: PS2_AUDIO_LEAD_MS were queued */
    uint64_t last_push_ns;
};

Ps2Audio* ps2_audio_open(const char** why) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        if (why) *why = SDL_GetError();
        return NULL;
    }
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, PS2_AUDIO_RATE}; /* host byte order */
    SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!s) {
        if (why) *why = SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return NULL;
    }
    Ps2Audio* a = calloc(1, sizeof *a);
    if (!a) {
        if (why) *why = "out of host memory";
        SDL_DestroyAudioStream(s);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return NULL;
    }
    a->stream = s; /* the device stays paused until the lead is queued */
    return a;
}

uint32_t ps2_audio_queued(const Ps2Audio* a) {
    int n = SDL_GetAudioStreamQueued(a->stream);
    return n > 0 ? (uint32_t)n / 4u : 0;
}

void ps2_audio_push(void* user, const int16_t* lr, uint32_t frames) {
    Ps2Audio* a = user;
    uint32_t max = PS2_AUDIO_RATE / 1000 * PS2_AUDIO_MAX_QUEUE_MS;
    uint32_t q = ps2_audio_queued(a);
    uint64_t now = SDL_GetTicksNS(), since = now - a->last_push_ns;
    a->last_push_ns = now;
    if (q == 0 && a->playing) { /* the device ran dry: a gap; wait for the lead again */
        ++a->st.underruns;
        if (since < 40000000u) ++a->st.gaps;
        SDL_PauseAudioStreamDevice(a->stream);
        a->playing = 0;
    }
    a->st.frames_in += frames;
    if (q >= max) { a->st.frames_dropped += frames; return; }
    if (q + frames > max) {
        a->st.frames_dropped += q + frames - max;
        frames = max - q;
    }
    SDL_PutAudioStreamData(a->stream, lr, (int)(frames * 4u));
    if (!a->playing && q + frames >= PS2_AUDIO_RATE / 1000 * PS2_AUDIO_LEAD_MS) {
        SDL_ResumeAudioStreamDevice(a->stream);
        a->playing = 1;
    }
}

Ps2AudioStats ps2_audio_stats(const Ps2Audio* a) { return a->st; }

void ps2_audio_describe(const Ps2Audio* a, char* out, size_t out_size) {
    const char* drv = SDL_GetCurrentAudioDriver();
    const SDL_AudioDeviceID id = SDL_GetAudioStreamDevice(a->stream);
    SDL_AudioSpec spec;
    int frames = 0;
    const int have = id && SDL_GetAudioDeviceFormat(id, &spec, &frames);
    /* the stream opened the system default: the name is that of the device it plays on */
    const char* name = id ? SDL_GetAudioDeviceName(id) : NULL;
    snprintf(out, out_size, "driver=%s device=\"%s\" device_rate=%d channels=%d buffer_frames=%d", drv ? drv : "?",
             name ? name : "?", have ? spec.freq : 0, have ? spec.channels : 0, frames);
}

void ps2_audio_close(Ps2Audio* a) {
    if (!a) return;
    SDL_DestroyAudioStream(a->stream);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    free(a);
}
