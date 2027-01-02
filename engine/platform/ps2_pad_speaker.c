/* FR : Haut-parleur de la DualShock 4 et de la DualSense branchees en USB (DEC-215). */
/* See ps2_pad_speaker.h. Written without one of these pads at hand: the
 * reports follow SDL's own structures (DS4EffectsState_t, DS5EffectsState_t)
 * and, for the speaker of the DualSense, the Linux driver (path 3: internal
 * speaker, volume 0x3d..0x64). The enable bits of the DualShock 4 (0xf0) are
 * the ones of public notes, not checked on a pad (warning sign in DEC-215).
 *
 * PS2_PAD_SPEAKER_NAME=text (tests): the playback device whose name holds
 * this text, with or without a pad. PS2_PAD_SPEAKER_WAV=file: the sound sent
 * to the speaker, also written there. */
#include "platform/ps2_pad_speaker.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RATE = 48000, CHUNK = 1024 };
static SDL_AudioStream* stream;
static SDL_AudioDeviceID device;
static int channels, asked_pad, started;
static uint64_t looked;
static FILE* wav;
static uint32_t wav_frames;

uint32_t ps2_pad_speaker_ds4_report(uint8_t o[32]) {
    memset(o, 0, 32);
    o[0] = 0x05;  /* USB effects */
    o[1] = 0xf0;  /* volumes only: left, right, microphone, speaker; motors and light untouched */
    o[19] = o[20] = 0x50;
    o[22] = 0x50;
    return 32;
}
uint32_t ps2_pad_speaker_ds5_effect(uint8_t o[47]) {
    memset(o, 0, 47);
    o[0] = 0x20 | 0x80; /* speaker volume, audio control */
    o[5] = 0x64;
    o[7] = 0x30;        /* output path 3: the internal speaker */
    return 47;
}

static void ask_speaker(int pad) {
    if (pad == 5) {
        uint8_t e[47];
        const uint32_t n = ps2_pad_speaker_ds5_effect(e);
        int count = 0;
        SDL_JoystickID* id = SDL_GetGamepads(&count);
        for (int i = 0; id && i < count; ++i) {
            SDL_Gamepad* g = SDL_GetGamepadFromID(id[i]); /* opened by ps2_host_input */
            if (g && SDL_GetGamepadType(g) == SDL_GAMEPAD_TYPE_PS5) (void)SDL_SendGamepadEffect(g, e, (int)n);
        }
        SDL_free(id);
    } else if (pad == 4) {
        static const uint16_t product[3] = {0x05c4, 0x09cc, 0x0ba0};
        uint8_t r[32];
        const uint32_t n = ps2_pad_speaker_ds4_report(r);
        for (int k = 0; k < 3; ++k) {
            SDL_hid_device_info* l = SDL_hid_enumerate(0x054c, product[k]);
            for (SDL_hid_device_info* d = l; d; d = d->next) {
                if (d->bus_type != SDL_HID_API_BUS_USB) continue;
                SDL_hid_device* h = SDL_hid_open_path(d->path);
                if (!h) continue;
                (void)SDL_hid_write(h, r, n);
                SDL_hid_close(h);
            }
            SDL_hid_free_enumeration(l);
        }
    }
}

static SDL_AudioDeviceID find(int pad) {
    const char* want = getenv("PS2_PAD_SPEAKER_NAME");
    if (want && !*want) want = NULL;
    if (!want && !pad) return 0;
    int n = 0;
    SDL_AudioDeviceID got = 0;
    SDL_AudioDeviceID* l = SDL_GetAudioPlaybackDevices(&n);
    for (int i = 0; l && i < n && !got; ++i) {
        const char* name = SDL_GetAudioDeviceName(l[i]);
        if (!name) continue;
        if (want ? strstr(name, want) != NULL : strstr(name, "Wireless Controller") || strstr(name, "DualSense") || strstr(name, "DUALSHOCK")) got = l[i];
    }
    SDL_free(l);
    return got;
}

static void wav_head(void) {
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
                     0x80, 0xbb, 0, 0, 0x00, 0x77, 0x01, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
    const uint32_t data = wav_frames * 2u, riff = data + 36u;
    for (int i = 0; i < 4; ++i) { h[4 + i] = (uint8_t)(riff >> (8 * i)); h[40 + i] = (uint8_t)(data >> (8 * i)); }
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav);
    fseek(wav, 0, SEEK_END);
}

static void drop(void) {
    if (stream) SDL_DestroyAudioStream(stream); /* closes the device opened with it */
    stream = NULL;
    device = 0;
}

int ps2_pad_speaker_poll(int pad, uint64_t vblank) {
    if (stream && pad == asked_pad && vblank - looked < 120) return 1;
    if (!stream && pad == asked_pad && looked && vblank - looked < 120) return 0;
    looked = vblank ? vblank : 1;
    asked_pad = pad;
    if (!started) {
        const char* f = getenv("PS2_PAD_SPEAKER_WAV");
        const char* name = getenv("PS2_PAD_SPEAKER_NAME");
        if (!pad && !(name && *name) && !(f && *f)) return 0;
        started = SDL_InitSubSystem(SDL_INIT_AUDIO) ? 1 : -1;
        if (f && *f && (wav = fopen(f, "wb")) != NULL) wav_head();
    }
    if (started < 0) return 0;
    const SDL_AudioDeviceID d = find(pad);
    if (stream && d != device) drop(); /* unplugged, or another one */
    if (stream || !d) return stream != NULL;
    SDL_AudioSpec s;
    if (!SDL_GetAudioDeviceFormat(d, &s, NULL)) return 0;
    /* DualSense: 4 channels, 3 and 4 are its motors: given, and silent */
    channels = s.channels == 4 ? 4 : 2;
    const SDL_AudioSpec in = {SDL_AUDIO_S16, channels, RATE};
    stream = SDL_OpenAudioDeviceStream(d, &in, NULL, NULL);
    if (!stream) return 0;
    device = d;
    ask_speaker(pad);
    SDL_ResumeAudioStreamDevice(stream);
    fprintf(stderr, "runner: speaker of the controller: %s, %d channels (DEC-215)\n", SDL_GetAudioDeviceName(d), s.channels);
    return 1;
}

void ps2_pad_speaker_push(const int16_t* mono, uint32_t n, int volume) {
    int16_t o[CHUNK * 4];
    if (!stream && !wav) return;
    for (uint32_t at = 0; at < n;) {
        const uint32_t k = n - at < CHUNK ? n - at : CHUNK;
        memset(o, 0, (size_t)k * (size_t)(stream ? channels : 1) * 2u);
        for (uint32_t i = 0; i < k; ++i) {
            const int32_t v = (int32_t)mono[at + i] * volume / 100;
            if (wav) { const uint8_t b[2] = {(uint8_t)v, (uint8_t)((uint32_t)v >> 8)}; fwrite(b, 1, 2, wav); }
            if (stream) o[i * (uint32_t)channels] = o[i * (uint32_t)channels + 1] = (int16_t)v;
        }
        if (wav) wav_frames += k;
        if (stream) {
            /* the pad's clock is not ours: never more than 0.15 s waiting */
            if (SDL_GetAudioStreamQueued(stream) > RATE * 15 / 100 * channels * 2) SDL_ClearAudioStream(stream);
            SDL_PutAudioStreamData(stream, o, (int)(k * (uint32_t)channels * 2u));
        }
        at += k;
    }
}

void ps2_pad_speaker_close(void) {
    drop();
    if (wav) { wav_head(); fclose(wav); wav = NULL; }
    if (started > 0) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    started = 0;
}
