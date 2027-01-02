/* Native sound-effect synthesizer (ps2_hsyn.c, DEC-065): ADPCM decoding,
 * pitch, envelope, Setb lookup, note-on / note-off / cuts, pan and phase,
 * port volume, voice stealing, stream limits and output mixing, on a
 * synthetic bank laid out like the game's SE banks (HD in IOP memory, BD in
 * SPU2 memory). Expected values come from the rules written in ps2_hsyn.h /
 * AMSOUND_PHASE5.md, jalon 5.40 (MODHSYN static analysis, psx-spx for the SPU2).
 * The MIDI port (15) and its Prog banks, with LIBSD's sceSdNote2Pitch, follow
 * jalon 5.42 (DEC-071), on a synthetic Prog bank laid out like the game's. */
#include "runtime/ps2_hsyn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

#define IOP_SIZE 0x10000u
#define SPU_SIZE 0x10000u
#define HD 0x1000u
#define BD 0x2000u
#define SETB (HD + 0x300u)
#define TIMBRE (SETB + 0x40u)
#define ENTRY(d1) (TIMBRE + 8u + ((d1) - 4u) * 0x32u)
enum { vIIR_ = 2, vWALL_ = 7, vLIN_ = 30, vRIN_ = 31 }; /* psx-spx register order */

static uint8_t iop[IOP_SIZE], spu[SPU_SIZE];
static Ps2Hsyn h;
static const int32_t unity[4] = {0x8000, 0x8000, 0x8000, 0x8000};

static void w8(uint32_t a, uint32_t v) { iop[a] = (uint8_t)v; }
static void w16(uint32_t a, uint32_t v) { w8(a, v); w8(a + 1, v >> 8); }
static void w32(uint32_t a, uint32_t v) { w16(a, v); w16(a + 2, v >> 16); }

static void entry(uint32_t d1, uint32_t vag, uint32_t vol, uint32_t pan, uint32_t prio) {
    uint32_t e = ENTRY(d1);
    memset(iop + e, 0, 0x32);
    w16(e, vag);
    w8(e + 2, 0);       /* velocity curve 0 */
    w8(e + 3, vol);
    w8(e + 4, pan);
    w8(e + 9, prio);
    w8(e + 0xc, 1);
    w8(e + 0xd, 0x0f);
    w16(e + 0xe, 0x80ff);
    w16(e + 0x10, 0x5fc0);
}

/* one block of 28 identical nibbles */
static void block(uint32_t a, uint8_t hdr, uint8_t flags, uint8_t nib) {
    spu[a] = hdr;
    spu[a + 1] = flags;
    memset(spu + a + 2, nib | nib << 4, 14);
}

static void bank(void) {
    memset(iop, 0xee, sizeof iop);
    memset(iop + HD, 0, 0x400);
    w8(HD + 0xe, 2);                                       /* version 2: Setb present */
    for (uint32_t o = 0x14; o < 0x38; o += 4) w32(HD + 0x10 + o, 0xffffffffu);
    w32(HD + 0x10 + 0x20, 0x100);                          /* Vagi */
    w32(HD + 0x10 + 0x24, 0x300);                          /* Setb */
    w32(HD + 0x100 + 0xc, 4);                              /* Vagi: indexes 0-4 */
    w32(HD + 0x110, 0x100);                              /* offsets from the Vagi chunk */
    w32(HD + 0x114, 0xffffffffu);                          /* index 1: no sample */
    w32(HD + 0x118, 0x110);                              /* index 2 (the last one): loop */
    w32(HD + 0x200, 0x00); w16(HD + 0x204, 48000);        /* one-shot, 48 kHz */
    w32(HD + 0x210, 0x40); w16(HD + 0x214, 11000);        /* loop, 11 kHz */
    w32(SETB + 0xc, 0);                                    /* one set (channel 0) */
    w32(SETB + 0x10, 0x20);
    w8(SETB + 0x20, 0);                                    /* one timbre */
    w32(SETB + 0x24, 0x40);
    w32(TIMBRE, 8); w8(TIMBRE + 4, 0x32); w8(TIMBRE + 5, 4); w8(TIMBRE + 6, 9);
    entry(4, 0, 100, 0x40, 10);
    entry(5, 2, 100, 0x40, 10);
    entry(6, 2, 100, 0xc0, 10);                            /* pan -64: phase inverted */
    entry(7, 1, 100, 0x40, 10);                            /* no sample */
    entry(8, 2, 100, 0x40, 20);                            /* higher priority */
    entry(9, 9, 100, 0x40, 10);                            /* sample index past the table */
    memset(spu, 0, sizeof spu);
    block(BD, 0x00, 0x00, 1);                              /* 4096 */
    block(BD + 16, 0x00, 0x01, 1);                         /* end, no repeat */
    block(BD + 0x40, 0x00, 0x04, 1);                       /* loop start */
    block(BD + 0x50, 0x00, 0x03, 1);                       /* end + repeat */
    block(BD + 0x80, 0x00, 0x00, 1);                       /* 4096: played once */
    block(BD + 0x90, 0x00, 0x04, 2);                       /* 8192, loop start here */
    block(BD + 0xa0, 0x00, 0x03, 3);                       /* 12288, back to the block above */
    block(BD + 0xc0, 0x00, 0x01, 0);
    memset(spu + BD + 0xc2, 0x21, 14);                     /* 4096, 8192, 4096 ... */
    w32(HD + 0x11c, 0x120);                                /* index 3: the loop at +0x80 */
    w32(HD + 0x220, 0x80); w16(HD + 0x224, 48000);
    w32(HD + 0x120, 0x130);                                /* index 4: the alternating block */
    w32(HD + 0x230, 0xc0); w16(HD + 0x234, 48000);
}

static void reset(void) {
    bank();
    ps2_hsyn_init(&h, iop, IOP_SIZE, spu, SPU_SIZE);
    ps2_hsyn_load(&h, 3, BD, HD);
    ps2_hsyn_tick(&h, 1000);
}

static void note(uint32_t port, uint32_t st, uint32_t d1, uint32_t vel, uint32_t pan, uint32_t mod, uint32_t id) {
    uint8_t m[7] = {(uint8_t)st, 0, (uint8_t)d1, (uint8_t)vel, (uint8_t)pan, (uint8_t)(mod & 0x7f), (uint8_t)(mod >> 7)};
    CHECK_EQ(ps2_hsyn_put(&h, port, id, m, 7), 0);
}

/* the voice of the latest note-on */
static Ps2HsynVoice* last(void) {
    Ps2HsynVoice* b = NULL;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h.v[i].on && (!b || h.v[i].age > b->age)) b = &h.v[i];
    return b ? b : &h.v[0];
}
static Ps2HsynVoice* by_id(uint32_t id) {
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h.v[i].on && h.v[i].id == id) return &h.v[i];
    return NULL;
}

static int16_t out[2 * 4096];
static void mix(uint64_t end, uint32_t n, const int32_t* g) {
    memset(out, 0, sizeof out);
    ps2_hsyn_mix(&h, end, out, n, g);
}

static void adpcm(void) {
    uint8_t b[16];
    int16_t s[28];
    int32_t o = 0, oo = 0;
    memset(b, 0, sizeof b);
    b[0] = 0x0c;                       /* shift 12, filter 0 */
    b[2] = 0xf1;                       /* nibbles 1, -1 */
    b[3] = 0x07;                       /* 7, 0 */
    b[4] = 0x08;                       /* -8 */
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 1); CHECK_EQ(s[1], -1); CHECK_EQ(s[2], 7); CHECK_EQ(s[3], 0); CHECK_EQ(s[4], -8);
    CHECK_EQ(o, 0); CHECK_EQ(oo, 0);
    b[0] = 0x0f;                       /* shift 15 acts like 9 */
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 8); CHECK_EQ(s[1], -8); CHECK_EQ(s[2], 56); CHECK_EQ(s[4], -64);
    b[0] = 0x0d;                       /* 13 too */
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 8);
    b[0] = 0x0c;
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 1);
    /* filter 1: s + old * 60 / 64 (rounded) */
    memset(b, 0, sizeof b);
    b[0] = 0x10;                       /* shift 0, filter 1 */
    b[2] = 0x01;                       /* 4096, then 0 */
    o = 0; oo = 0;
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 4096);
    CHECK_EQ(s[1], (4096 * 60 + 32) >> 6);
    CHECK_EQ(s[2], (s[1] * 60 + 32) >> 6);
    CHECK_EQ(o, s[27]); CHECK_EQ(oo, s[26]);
    /* filter 2 uses both history samples; saturation */
    memset(b, 0, sizeof b);
    b[0] = 0x20;
    o = 1000; oo = 500;
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], (1000 * 115 - 500 * 52 + 32) >> 6);
    memset(b, 0x77, sizeof b);
    b[0] = 0x10;                       /* +28672 each, filter 1: saturates */
    o = 30000; oo = 0;
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 0x7fff); CHECK_EQ(s[27], 0x7fff);
    b[0] = 0x50;                       /* filter 5: treated as 0 */
    o = 30000; oo = 0;
    ps2_hsyn_adpcm(b, s, &o, &oo);
    CHECK_EQ(s[0], 28672);
}

static void pitch(void) {
    CHECK_EQ(ps2_hsyn_pitch(11000, 0), 938);
    CHECK_EQ(ps2_hsyn_pitch(22050, 0), 1881);
    CHECK_EQ(ps2_hsyn_pitch(48000, 0), 4096);
    CHECK_EQ(ps2_hsyn_pitch(0xffff, 0), 5592);
    CHECK_EQ(ps2_hsyn_pitch(11000, 0x2345), 0x2345);
    CHECK_EQ(ps2_hsyn_pitch(11000, 0x3fff), 0x3fff);
    CHECK_EQ(ps2_hsyn_pitch(11000, 0x3fff + 1), 0x3fff);
}

static void one_shot(void) {
    reset();
    note(3, 0x90, 4, 100, 0x40, 0, 0x11);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);   /* read at the next tick */
    CHECK_EQ(ps2_hsyn_tick(&h, 1000), 1);
    CHECK_EQ(h.note_ons, 1);
    CHECK_EQ(h.v[0].on, 1);             /* both cores free: core 0 */
    CHECK_EQ(h.v[0].pitch, 4096);
    CHECK_EQ(h.v[0].vol_reg[0], 10000); /* 100 x 100 x 0x100 >> 8, pan 0x80 >> 7 */
    CHECK_EQ(h.v[0].vol_reg[1], 10000);
    mix(1100, 100, unity);
    CHECK_EQ(out[0], 0);                /* first frame: interpolation starts from 0 */
    CHECK(out[2] > 0 && out[2] < out[6]); /* attack */
    for (int i = 10; i < 50; ++i) { CHECK(out[2 * i] > 2400 && out[2 * i] <= 2500); CHECK_EQ(out[2 * i + 1], out[2 * i]); }
    for (int i = 60; i < 100; ++i) CHECK_EQ(out[2 * i] | out[2 * i + 1], 0); /* 56 samples, then the end flag stops it */
    CHECK_EQ(h.v[0].on, 0);
    CHECK_EQ(h.ends, 1);
    CHECK_EQ(h.mixed_frames, 100);
    /* the end of the first frame of a half: a voice started later starts later */
    note(3, 0x90, 4, 100, 0x40, 0, 0x11);
    ps2_hsyn_tick(&h, 1150);
    mix(1200, 100, unity);
    for (int i = 0; i < 50; ++i) CHECK_EQ(out[2 * i], 0);
    CHECK(out[2 * 60] > 2400);
}

/* DEC-215: the second output has the chosen voices only, the first is unchanged */
static int16_t aux_out[1024];
static uint32_t aux_n, aux_port;
static int aux_tag;
static int aux_pick(void* u, Ps2Hsyn* s, uint32_t port, uint32_t d1) { (void)u; (void)s; (void)d1; aux_port = port; return aux_tag; }
static void aux_give(void* u, const int16_t* m, uint32_t n) { (void)u; for (uint32_t i = 0; i < n && aux_n < 1024; ++i) aux_out[aux_n++] = m[i]; }
static void second_output(void) {
    const Ps2HsynAux a = {NULL, aux_pick, aux_give};
    int16_t first[200];
    for (aux_tag = 0; aux_tag < 2; ++aux_tag) {
        reset();
        aux_n = 0;
        ps2_hsyn_aux(&a);
        note(3, 0x90, 4, 100, 0x40, 0, 0x11);
        ps2_hsyn_tick(&h, 1000);
        mix(1100, 100, unity);
        CHECK_EQ(aux_n, 100);
        CHECK_EQ(aux_port, 3);
        if (!aux_tag) { memcpy(first, out, sizeof first); for (int i = 0; i < 100; ++i) CHECK_EQ(aux_out[i], 0); }
        else {
            CHECK(!memcmp(first, out, sizeof first));
            for (int i = 10; i < 50; ++i) CHECK(aux_out[i] > 1000 && aux_out[i] <= 1250);
            for (int i = 60; i < 100; ++i) CHECK_EQ(aux_out[i], 0);
        }
    }
    /* a sounding voice taken out */
    reset();
    aux_n = 0;
    aux_tag = 2;
    note(3, 0x90, 5, 100, 0x40, 0, 0x21);
    ps2_hsyn_tick(&h, 1000);
    mix(1100, 100, unity);
    CHECK(aux_out[90] != 0);
    ps2_hsyn_aux_tag(&h, -1, 2, 0, NULL);
    mix(1200, 100, unity);
    CHECK_EQ(aux_out[190], 0);
    CHECK(out[2 * 90] != 0);
    ps2_hsyn_aux(NULL);
}

static void loop_and_offs(void) {
    reset();
    note(3, 0x90, 5, 100, 0x40, 0, 0x21);
    note(3, 0x90, 5, 100, 0x40, 0, 0x22);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(ps2_hsyn_voices(&h), 2);
    CHECK_EQ(h.v[0].pitch, 938);
    CHECK_EQ(h.v[0].core, 0);
    CHECK_EQ(by_id(0x22)->core, 1);     /* core 0 now has fewer free voices */
    mix(3000, 2000, unity);
    CHECK(out[2 * 1999] > 4900 && out[2 * 1999] <= 5000); /* two voices, still looping */
    CHECK_EQ(h.ends, 0);
    /* Ax velocity 0 = note-off, only the note with that id */
    note(3, 0xa0, 5, 0, 0x40, 0, 0x22);
    ps2_hsyn_tick(&h, 3000);
    CHECK_EQ(h.note_offs, 1);
    ps2_hsyn_render_to(&h, 3000 + 2);   /* linear release, shift 0: -0x4000 per sample */
    CHECK_EQ(ps2_hsyn_voices(&h), 1);
    mix(3100, 100, unity);
    CHECK(out[2 * 99] > 2400 && out[2 * 99] <= 2500);
    CHECK_EQ(ps2_hsyn_voices(&h), 1);   /* release shift 0: gone at once */
    CHECK_EQ(h.v[0].on, 1);
    /* note-off with another note number: nothing */
    note(3, 0xa0, 4, 0, 0x40, 0, 0x21);
    ps2_hsyn_tick(&h, 3100);
    ps2_hsyn_render_to(&h, 3100 + 3);
    CHECK_EQ(ps2_hsyn_voices(&h), 1);
    CHECK_EQ(h.v[0].released, 0);
    /* 9x with velocity 0 is a note-on (velocity counted as 1), not a note-off */
    note(3, 0x90, 5, 0, 0x40, 0, 0x21);
    ps2_hsyn_tick(&h, 3100 + 3);
    CHECK_EQ(ps2_hsyn_voices(&h), 2);
    CHECK_EQ(last()->vol_reg[0], 100 * 1);
    ps2_hsyn_sound_off(&h, 4, 3100 + 3);
    last()->on = 0;
    /* id 0xff: any id */
    note(3, 0xa0, 5, 0, 0x40, 0, 0xff);
    ps2_hsyn_tick(&h, 3100);
    mix(3200, 100, unity);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);
    CHECK_EQ(out[2 * 99], 0);
    /* c0 1f: cut of the voices with the record's id */
    note(3, 0x90, 5, 100, 0x40, 0, 0x31);
    note(3, 0x90, 5, 100, 0x40, 0, 0x32);
    ps2_hsyn_tick(&h, 3200);
    uint8_t cut[2] = {0xc0, 0x1f};
    ps2_hsyn_load(&h, 5, BD, HD);
    CHECK_EQ(ps2_hsyn_put(&h, 5, 0x31, cut, 2), 0); /* another port: nothing */
    ps2_hsyn_tick(&h, 3200);
    ps2_hsyn_render_to(&h, 3203);
    CHECK_EQ(ps2_hsyn_voices(&h), 2);
    CHECK_EQ(ps2_hsyn_put(&h, 3, 0x31, cut, 2), 0);
    ps2_hsyn_tick(&h, 3300);
    CHECK_EQ(h.cuts, 2);
    mix(3400, 100, unity);
    CHECK_EQ(ps2_hsyn_voices(&h), 1);
    CHECK(by_id(0x32) != NULL);
    /* c0 1e: ids under a mask */
    uint8_t mcut[10] = {0xc0, 0x1e, 0x02, 0, 0, 0, 0x0f, 0, 0, 0};
    CHECK_EQ(ps2_hsyn_put(&h, 3, 0, mcut, 10), 0);
    ps2_hsyn_tick(&h, 3400);
    mix(3500, 100, unity);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);
    /* SEAllNoteOff: key-off of the port only; AllSoundOff: at once */
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_load(&h, 4, BD, HD);
    note(4, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 3500);
    ps2_hsyn_note_off_all(&h, 3, 3550);
    mix(3600, 100, unity);
    CHECK_EQ(ps2_hsyn_voices(&h), 1);
    CHECK_EQ(last()->port, 4);
    CHECK(out[2 * 40] > 4900);          /* both until 3550 */
    CHECK(out[2 * 60] < 2600);
    ps2_hsyn_sound_off(&h, 4, 3600);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);
    CHECK_EQ(h.sound_offs, 2);
    CHECK_EQ(h.all_offs, 1);
}

static void pan_phase_volume(void) {
    reset();
    note(3, 0x90, 5, 100, 0x7f, 0, 1);  /* pan +0x3f: right only */
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.v[0].vol_reg[0], 0);
    CHECK_EQ(h.v[0].vol_reg[1], 10000);
    mix(1100, 100, unity);
    CHECK_EQ(out[2 * 50], 0);
    CHECK(out[2 * 50 + 1] > 2400);
    ps2_hsyn_sound_off(&h, 3, 1100);
    note(3, 0x90, 5, 100, 0x20, 0, 1);  /* pan -0x20 */
    ps2_hsyn_tick(&h, 1100);
    CHECK_EQ(h.v[0].pan_l, 0x80);
    CHECK_EQ(h.v[0].pan_r, ((0x3f - 0x20) << 7) / 0x3f);
    ps2_hsyn_sound_off(&h, 3, 1100);
    note(3, 0x90, 5, 100, 0x80, 0, 1);  /* 0x80: no pan of the note */
    ps2_hsyn_tick(&h, 1100);
    CHECK_EQ(h.v[0].pan_l, 0x80);
    CHECK_EQ(h.v[0].pan_r, 0x80);
    /* port volume: sounding voices follow */
    ps2_hsyn_set_volume(&h, 3, 0x80);
    CHECK_EQ(h.v[0].vol_reg[0], 5000);
    mix(1200, 100, unity);
    CHECK(out[2 * 50] > 1200 && out[2 * 50] <= 1250);
    /* the core's gain */
    const int32_t half[4] = {0x4000, 0x8000, 0x8000, 0x8000};
    mix(1300, 100, half);
    CHECK(out[2 * 50] > 600 && out[2 * 50] <= 625);
    CHECK(out[2 * 50 + 1] > 1200);
    ps2_hsyn_set_volume(&h, 3, 0x100);
    ps2_hsyn_sound_off(&h, 3, 1300);
    /* entry pan -64 folds the phase: negative output */
    note(3, 0x90, 6, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1300);
    CHECK_EQ(h.v[0].phase, 0);
    CHECK_EQ(h.v[0].vol_reg[0], (0u - 10000u) & 0x7fffu);
    mix(1400, 100, unity);
    CHECK(out[2 * 50] < -2400 && out[2 * 50] >= -2500);
    ps2_hsyn_sound_off(&h, 3, 1400);
    /* entry pan + note pan past 0x7f: folded back, phase flips */
    entry(6, 2, 100, 0x60, 10);
    note(3, 0x90, 6, 100, 0x7f, 0, 1);
    ps2_hsyn_tick(&h, 1400);
    CHECK_EQ(h.v[0].phase, 0);
    CHECK_EQ(h.v[0].pan_l, (30 << 7) / 0x3f);
    CHECK_EQ(h.v[0].pan_r, 0x80);
    ps2_hsyn_sound_off(&h, 3, 1400);
    /* one voice per core: each core has its own gain */
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    note(3, 0x90, 5, 50, 0x40, 0, 2);
    ps2_hsyn_tick(&h, 1400);
    CHECK_EQ(by_id(2)->core, 1);
    const int32_t g1[4] = {0x8000, 0x8000, 0, 0x8000};
    mix(1500, 100, g1);
    CHECK(out[2 * 50] > 2400 && out[2 * 50] <= 2500);          /* core 1 left muted */
    CHECK(out[2 * 50 + 1] > 3600 && out[2 * 50 + 1] <= 3750);  /* both on the right */
    ps2_hsyn_sound_off(&h, 3, 1500);
    /* velocity scales the volume; the note's 14-bit value is the pitch */
    note(3, 0x90, 5, 50, 0x40, 0x1234, 1);
    ps2_hsyn_tick(&h, 1500);
    CHECK_EQ(h.v[0].vol_reg[0], 5000);
    CHECK_EQ(h.v[0].pitch, 0x1234);
    /* volume clamp */
    entry(5, 2, 255, 0x40, 10);
    note(3, 0x90, 5, 127, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1500);
    CHECK_EQ(last()->vol_reg[0], 0x3fff);
}

/* DEC-100: sceHSyn_SetOutputMode, 0 = mono (centred voices), 1 = stereo */
static void output_mode(void) {
    reset();
    CHECK_EQ(h.mono, 0);                                 /* stereo at init */
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 2), -1);       /* refused: nothing changes */
    CHECK_EQ(h.mono, 0);
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 0), 0);
    CHECK_EQ(h.mono, 1);
    note(3, 0x90, 5, 100, 0x7f, 0, 1);                   /* pan +0x3f: right only in stereo */
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.v[0].pan_l, 0x80);
    CHECK_EQ(h.v[0].pan_r, 0x80);
    CHECK_EQ(h.v[0].phase, 1);
    CHECK_EQ(h.v[0].vol_reg[0], h.v[0].vol_reg[1]);
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 5), -1);
    CHECK_EQ(h.mono, 1);
    ps2_hsyn_sound_off(&h, 3, 1000);
    note(3, 0x90, 6, 100, 0x40, 0, 1);                   /* entry pan -64: phase folded in stereo, not in mono */
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.v[0].phase, 1);
    ps2_hsyn_sound_off(&h, 3, 1000);
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 1), 0);
    CHECK_EQ(h.mono, 0);
    note(3, 0x90, 5, 100, 0x7f, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.v[0].pan_l, 0);
    CHECK_EQ(h.v[0].pan_r, 0x80);
    ps2_hsyn_sound_off(&h, 3, 1000);
}

static void failures_and_limits(void) {
    reset();
    note(2, 0x90, 4, 100, 0x40, 0, 1);  /* port 2: no bank */
    note(3, 0x90, 3, 100, 0x40, 0, 1);  /* below the timbre's range */
    note(3, 0x90, 10, 100, 0x40, 0, 1); /* above */
    note(3, 0x91, 4, 100, 0x40, 0, 1);  /* channel 1: no set */
    note(3, 0x90, 7, 100, 0x40, 0, 1);  /* sample offset -1 */
    note(3, 0x90, 9, 100, 0x40, 0, 1);  /* sample index past the table */
    uint8_t d0[7] = {0x90, 1, 4, 100, 0x40, 0, 0}; /* timbre 1: none */
    CHECK_EQ(ps2_hsyn_put(&h, 3, 1, d0, 7), 0);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.fail_bank, 1);
    CHECK_EQ(h.fail_lookup, 4);
    CHECK_EQ(h.fail_sample, 2);
    CHECK_EQ(h.note_ons, 0);
    /* malformed bank: offsets outside IOP memory, old version */
    w32(HD + 0x10 + 0x24, 0x7fff0000u);
    note(3, 0x90, 4, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.fail_lookup, 5);
    w32(HD + 0x10 + 0x24, 0x300);
    w32(TIMBRE, 0x0fff0000u);
    note(3, 0x90, 4, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.fail_lookup, 6);
    w32(TIMBRE, 8);
    w8(HD + 0xe, 1);
    note(3, 0x90, 4, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.fail_bank, 2);
    ps2_hsyn_load(&h, 3, BD, 0);        /* HD 0: record cleared */
    w8(HD + 0xe, 2);
    note(3, 0x90, 4, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.fail_bank, 3);
    /* other statuses and commands are counted, not played */
    ps2_hsyn_load(&h, 3, BD, HD);
    uint8_t bx[6] = {0xb0, 0, 0, 0x07, 0x40, 0};
    uint8_t cx[4] = {0xc0, 0x20, 0, 0};
    uint8_t ex[3] = {0xe0, 0, 0x40};
    CHECK_EQ(ps2_hsyn_put(&h, 3, 1, bx, 6), 0);
    CHECK_EQ(ps2_hsyn_put(&h, 3, 1, cx, 4), 0);
    CHECK_EQ(ps2_hsyn_put(&h, 3, 1, ex, 3), 0);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(h.ctrl[7], 1);
    CHECK_EQ(h.cx_other, 1);
    CHECK_EQ(h.other_status, 1);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);
    /* stream limit: records of n bytes take n + 6, refused past 0x408 - 0xe */
    int ok = 0;
    for (int i = 0; i < 200; ++i) {
        uint8_t m[7] = {0xa0, 0, 4, 0, 0x40, 0, 0};
        if (ps2_hsyn_put(&h, 0, 1, m, 7) == 0) ++ok;
    }
    CHECK_EQ(ok, (0x408 - 0xe - 7) / 13 + 1);
    CHECK_EQ(h.overruns, 200 - ok);
    ps2_hsyn_tick(&h, 1000);            /* emptied */
    uint8_t m7[7] = {0xa0, 0, 4, 0, 0x40, 0, 0};
    CHECK_EQ(ps2_hsyn_put(&h, 0, 1, m7, 7), 0);
    CHECK_EQ(ps2_hsyn_put(&h, 15, 1, m7, 7), -1); /* MIDI port: not an SE stream */
    CHECK_EQ(ps2_hsyn_put(&h, 0, 1, m7, 0), -1);
    ps2_hsyn_tick(&h, 1000);
    uint8_t m19[19] = {0xc0, 0x00};
    ok = 0;
    for (int i = 0; i < 60; ++i) ok += ps2_hsyn_put(&h, 1, 1, m19, 19) == 0;
    CHECK_EQ(ok, 40);                   /* 40 x 25 bytes; a 41st would need 19 + 0xe more than 0x408 - 1000 */
}

static void stealing(void) {
    reset();
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) note(3, 0x90, 5, 100, 0x40, 0, (uint32_t)i);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(ps2_hsyn_voices(&h), PS2_HSYN_VOICES);
    CHECK_EQ(h.steals, 0);
    note(3, 0x90, 5, 100, 0x40, 0, 100); /* same priority: the oldest goes */
    ps2_hsyn_tick(&h, 1100);
    CHECK_EQ(h.steals, 1);
    CHECK_EQ(h.v[0].id, 100);
    note(3, 0x90, 8, 100, 0x40, 0, 101); /* priority 20 */
    ps2_hsyn_tick(&h, 1200);
    CHECK_EQ(h.steals, 2);
    int found = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) found += h.v[i].id == 101;
    CHECK_EQ(found, 1);
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) h.v[i].prio = 20;
    note(3, 0x90, 5, 100, 0x40, 0, 102); /* priority 10 < every voice: dropped */
    ps2_hsyn_tick(&h, 1300);
    CHECK_EQ(h.drops, 1);
    /* a released voice goes first */
    h.v[30].released = 1;
    note(3, 0x90, 8, 100, 0x40, 0, 103);
    ps2_hsyn_tick(&h, 1300);
    CHECK_EQ(h.v[30].id, 103);
    CHECK_EQ(h.v[30].released, 0);
}

static void envelope(void) {
    reset();
    entry(5, 2, 100, 0x40, 10);
    w16(ENTRY(5) + 0xe, 0x2c00 | 0xf);  /* linear attack, shift 11, step +7; sustain level 0xf */
    w16(ENTRY(5) + 0x10, 0x0000 | 0x1f00 | 0x20 | 12); /* sustain up slow; release exponential, shift 12 */
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    ps2_hsyn_render_to(&h, 1100);
    CHECK_EQ(last()->env, 700);          /* +7 per sample */
    w16(ENTRY(5) + 0xe, 0x3000 | 0xf);  /* shift 12: +7 every 2 samples */
    note(3, 0x90, 5, 100, 0x40, 0, 2);
    ps2_hsyn_tick(&h, 1100);
    ps2_hsyn_render_to(&h, 1200);
    CHECK_EQ(last()->env, 350);
    w16(ENTRY(5) + 0xe, 0x2800 | 0xf);  /* shift 10: +14 per sample */
    note(3, 0x90, 5, 100, 0x40, 0, 3);
    ps2_hsyn_tick(&h, 1200);
    ps2_hsyn_render_to(&h, 1300);
    CHECK_EQ(last()->env, 1400);
    /* decay down to the sustain level: exponential, shift 0 */
    w16(ENTRY(5) + 0xe, 0x8000 | 0x0000 | 0x7); /* fast attack, decay 0, level (7+1) x 0x800 */
    note(3, 0x90, 5, 100, 0x40, 0, 4);
    ps2_hsyn_tick(&h, 1300);
    ps2_hsyn_render_to(&h, 1400);
    Ps2HsynVoice* d = last();
    CHECK_EQ(d->env_phase, 2);
    CHECK_EQ(d->env, 0x4000 - 1);       /* one decay step 0x7fff - 0x4000 (rounded down); sustain shift 31: no step before 0x8000 samples */
    /* release: exponential, shift 12 (slow), gets to 0 and frees the voice */
    ps2_hsyn_note_off_all(&h, 3, 1400);
    CHECK_EQ(d->env_phase, 3);
    ps2_hsyn_render_to(&h, 1500);
    CHECK(d->on == 1 && d->env < 0x4006 && d->env > 0x3c00);
    ps2_hsyn_render_to(&h, 200000);
    CHECK_EQ(ps2_hsyn_voices(&h), 0);
}

/* loop start in the middle of the sample; linear interpolation */
static void loops_interp(void) {
    reset();
    entry(4, 3, 100, 0x40, 10);
    note(3, 0x90, 4, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    mix(1200, 200, unity);
    CHECK(out[2 * 10] > 2400 && out[2 * 10] <= 2500);     /* block 1: 4096 */
    CHECK(out[2 * 40] > 4900 && out[2 * 40] <= 5000);     /* block 2: 8192 */
    CHECK(out[2 * 70] > 7400 && out[2 * 70] <= 7500);     /* block 3: 12288, end + repeat */
    CHECK(out[2 * 100] > 4900 && out[2 * 100] <= 5000);   /* back to block 2, not block 1 */
    CHECK(out[2 * 130] > 7400 && out[2 * 130] <= 7500);
    CHECK_EQ(last()->lsa, BD + 0x90);
    ps2_hsyn_sound_off(&h, 3, 1200);
    /* half speed over 4096, 8192, 4096 ...: the frames between two samples are their mean */
    entry(4, 4, 100, 0x40, 10);
    note(3, 0x90, 4, 100, 0x40, 0x800, 1);
    ps2_hsyn_tick(&h, 1200);
    CHECK_EQ(last()->pitch, 0x800);
    mix(1300, 100, unity);
    int lo = 0, mid = 0, hi = 0;
    for (int i = 10; i < 50; ++i) {
        int v = out[2 * i];
        lo += v > 2400 && v <= 2500;
        mid += v > 3650 && v <= 3750;
        hi += v > 4900 && v <= 5000;
    }
    CHECK_EQ(lo + mid + hi, 40);
    CHECK_EQ(mid, 20);
    CHECK(lo >= 9 && hi >= 9);
    for (int i = 60; i < 100; ++i) CHECK_EQ(out[2 * i], 0); /* 28 samples at half speed, then the end */
}

/* envelope steps against the rules (psx-spx), voice by voice */
static Ps2HsynVoice* env_note(uint32_t adsr1, uint32_t adsr2, uint64_t at) {
    entry(5, 2, 100, 0x40, 10);
    w16(ENTRY(5) + 0xe, adsr1);
    w16(ENTRY(5) + 0x10, adsr2);
    ps2_hsyn_sound_off(&h, 3, at);
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, at);
    return last();
}
static void envelope2(void) {
    reset();
    uint64_t t = 1000;
    Ps2HsynVoice* v = env_note(0x2d0f, 0x1f00, t);      /* linear attack, shift 11, step field 1: +6 */
    ps2_hsyn_render_to(&h, t += 100);
    CHECK_EQ(v->env, 600);
    /* exponential attack, shift 11: +7 per sample, every 4 samples above 0x6000 */
    v = env_note(0xac0f, 0x1f00, t);
    int32_t e = 0, w = 0;
    for (int i = 0; i < 4000; ++i) { /* counter of psx-spx: increment 0x8000, / 4 above 0x6000 */
        w += e > 0x6000 ? 0x2000 : 0x8000;
        if (!(w & 0x8000)) continue;
        w = 0;
        e += 7;
    }
    ps2_hsyn_render_to(&h, t += 4000);
    CHECK_EQ(v->env, e);
    CHECK_EQ(v->env_phase, 0);
    /* exponential decay, shift field 4 (used as it is, DEC-088): -8 << 7 scaled by the level, each sample */
    v = env_note(0x801f, 0x1f00, t);                    /* fast attack, decay 1, sustain level 0x8000 >> ... (0xf) */
    w16(ENTRY(5) + 0xe, 0x8040);                        /* sustain level (0 + 1) x 0x800 */
    v = env_note(0x8040, 0x1f00, t);
    ps2_hsyn_render_to(&h, t += 4);                     /* attack: 14336 x 2, then / 4 above 0x6000: 4 steps to 0x7fff */
    CHECK_EQ(v->env, 0x7fff);
    CHECK_EQ(v->env_phase, 1);
    e = 0x7fff;
    for (int i = 0; i < 40; ++i) e += (int32_t)(((int64_t)-1024 * e) >> 15);
    ps2_hsyn_render_to(&h, t += 40);
    CHECK_EQ(v->env, e);
    /* down to the sustain level, then linear sustain up, step field 1: +6 per sample */
    v = env_note(0x8000, 0x0b40 & ~0x4000u, t);         /* decay 0 (-0x4000 x level), level 0x800 */
    for (int i = 0; i < 20 && v->env_phase != 2; ++i) ps2_hsyn_render_to(&h, ++t);
    CHECK_EQ(v->env_phase, 2);
    e = v->env;
    ps2_hsyn_render_to(&h, t += 10);
    CHECK_EQ(v->env, e + 60);
    /* sustain down, linear, step field 1: -7 per sample */
    v = env_note(0x80ff, 0x4b40, t);
    ps2_hsyn_render_to(&h, t += 24);                    /* attack 4 samples, decay shift 15: first step after 16 */
    CHECK_EQ(v->env_phase, 2);
    e = v->env;
    ps2_hsyn_render_to(&h, t += 10);
    CHECK_EQ(v->env, e - 70);
    /* release, exponential shift field 12: -8 scaled by the level every 2 samples */
    v = env_note(0x80ff, 0x1f00 | 0x20 | 12, t);
    ps2_hsyn_render_to(&h, t += 10);
    ps2_hsyn_note_off_all(&h, 3, t);
    e = v->env;
    for (int i = 0; i < 50; ++i) e += (int32_t)(((int64_t)-8 * e) >> 15);
    ps2_hsyn_render_to(&h, t += 100);
    CHECK_EQ(v->env, e);
    /* the same from a low level (0x800): the exponential step is 1, not 8 */
    v = env_note(0x8000, 0x1f00 | 0x20 | 12, t);
    for (int i = 0; i < 20 && v->env_phase != 2; ++i) ps2_hsyn_render_to(&h, ++t);
    ps2_hsyn_note_off_all(&h, 3, t);
    e = v->env;
    CHECK(e > 0x700 && e < 0x900);
    for (int i = 0; i < 50; ++i) e += (int32_t)(((int64_t)-8 * e) >> 15);
    ps2_hsyn_render_to(&h, t += 100);
    CHECK_EQ(v->env, e);
    /* release, linear shift 12: -8 every 2 samples */
    v = env_note(0x80ff, 0x1f00 | 12, t);
    ps2_hsyn_render_to(&h, t += 10);
    ps2_hsyn_note_off_all(&h, 3, t);
    e = v->env;
    ps2_hsyn_render_to(&h, t += 100);
    CHECK_EQ(v->env, e - 400);
    /* ISSUE-108: release field 3 is shift 3 (not 12): -8 << 8 scaled by the level, each sample */
    v = env_note(0x80ff, 0x1f00 | 0x20 | 3, t);
    ps2_hsyn_render_to(&h, t += 10);
    ps2_hsyn_note_off_all(&h, 3, t);
    e = v->env;
    for (int i = 0; i < 30; ++i) e += (int32_t)(((int64_t)-2048 * e) >> 15);
    ps2_hsyn_render_to(&h, t += 30);
    CHECK_EQ(v->env, e);
    /* slowest decay (field 15 = shift 15): one step every 16 samples */
    v = env_note(0x80f0, 0x1f00, t);
    ps2_hsyn_render_to(&h, t += 4);
    CHECK_EQ(v->env_phase, 1);
    e = v->env;
    for (int i = 0; i < 4; ++i) e += (int32_t)(((int64_t)-8 * e) >> 15);
    ps2_hsyn_render_to(&h, t += 64);
    CHECK_EQ(v->env, e);
    /* slowest linear release (field 31 = shift 31): the increment 0x8000 >> 20 is 0, raised to 1,
     * so one step after 0x8000 samples */
    v = env_note(0x80ff, 0x1f00 | 31, t);
    ps2_hsyn_render_to(&h, t += 10);
    ps2_hsyn_note_off_all(&h, 3, t);
    e = v->env;
    ps2_hsyn_render_to(&h, t += 0x7fff);
    CHECK_EQ(v->env, e);
    ps2_hsyn_render_to(&h, t += 1);
    CHECK_EQ(v->env, e - 8);
    /* attack shift 31 with step field 3 (all ones): never steps */
    v = env_note(0x7f00, 0x1f00, t);
    ps2_hsyn_render_to(&h, t += 40000);
    CHECK_EQ(v->env, 0);
    CHECK_EQ(v->env_phase, 0);
    /* exponential attack, shift 10: +7 << 1 each sample, then above 0x6000 step and increment halved */
    v = env_note(0xa80f, 0x1f00, t);
    e = 0; w = 0;
    for (int i = 0; i < 3000; ++i) {
        int32_t st = 7 << 1, inc = 0x8000;
        if (e > 0x6000) { st /= 2; inc /= 2; }
        w += inc;
        if (!(w & 0x8000)) continue;
        w = 0;
        e += st;
    }
    CHECK(e > 0x6000 && e < 0x7fff);
    ps2_hsyn_render_to(&h, t += 3000);
    CHECK_EQ(v->env, e);
}

static void ring(void) {
    reset();
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    /* frames older than the ring: silent, counted */
    ps2_hsyn_render_to(&h, 1000 + PS2_HSYN_RING + 600);
    mix(1000 + 600, 100, unity);
    CHECK_EQ(h.late_frames, 100);
    CHECK_EQ(out[2 * 50], 0);
    mix(1000 + PS2_HSYN_RING + 600, 100, unity);
    CHECK(out[2 * 50] > 2400);
    /* a long render keeps the voice's state moving (loop still sounds) */
    ps2_hsyn_render_to(&h, 1000 + 5 * PS2_HSYN_RING);
    mix(1000 + 5 * PS2_HSYN_RING, 100, unity);
    CHECK(out[2 * 50] > 2400);
    /* rendering does not go back */
    uint64_t r = h.rendered;
    ps2_hsyn_render_to(&h, 10);
    CHECK_EQ(h.rendered, r);
}

/* ---- reverb (jalon 5.41, DEC-066) ---------------------------------------- */
#define CAP 6000u
static int16_t cap[2 * CAP];
/* output frames [from, from + n) into cap */
static void capture(uint64_t from, uint32_t n, const int32_t* g) {
    for (uint32_t i = 0; i < n; i += 1000) {
        uint32_t k = n - i < 1000 ? n - i : 1000;
        mix(from + i + k, k, g);
        memcpy(cap + 2 * i, out, 4u * k);
    }
}
static int first_loud(uint32_t side, uint32_t n, int level) {
    for (uint32_t i = 0; i < n; ++i)
        if (cap[2 * i + side] > level || cap[2 * i + side] < -level) return (int)i;
    return -1;
}
static int loud_count(uint32_t side, uint32_t from, uint32_t n, int level) {
    int c = 0;
    for (uint32_t i = from; i < n; ++i) c += cap[2 * i + side] > level || cap[2 * i + side] < -level;
    return c;
}
static int near_dry(int x, int pct);
static const int32_t core0[4] = {0x8000, 0x8000, 0, 0}, core1[4] = {0, 0, 0x8000, 0x8000};

/* a note of entry 5 (loop, steady level) with the given mix bits, reverb of core 0 in mode `mode` */
static void wet_note(uint8_t mixbits, uint32_t mode, uint16_t dl, uint16_t dr) {
    reset();
    w8(ENTRY(5) + 0xd, mixbits);
    if (mode != 0xffffffffu) CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, mode, dl, dr, 1000), 0);
    note(3, 0x90, 5, 100, 0x40, 0, 1);
    ps2_hsyn_tick(&h, 1000);
    CHECK_EQ(last()->core, 0);
}

static void reverb_tables(void) {
    /* work sizes x 8 bytes: psx-spx's preset sizes (room, studio small /
     * medium / large, hall, space echo, chaos echo, delay, half echo; off 10h) */
    static const uint32_t bytes[PS2_HSYN_REV_MODES] = {0x10, 0x26c0, 0x1f40, 0x4840, 0x6fe0, 0xade0, 0xf6c0, 0x18040, 0x18040, 0x3c00};
    for (uint32_t m = 0; m < PS2_HSYN_REV_MODES; ++m) {
        CHECK_EQ(ps2_hsyn_rev_size(m) * 8u, bytes[m]);
        const uint16_t* r = ps2_hsyn_rev_preset(m);
        CHECK(r != NULL);
        for (int i = 10; i < 30; ++i) CHECK(r[i] < ps2_hsyn_rev_size(m)); /* every address inside the area */
        CHECK(4u * ps2_hsyn_rev_size(m) <= PS2_HSYN_REV_MAX);
    }
    CHECK_EQ(ps2_hsyn_rev_size(10), 0);
    CHECK(ps2_hsyn_rev_preset(10) == NULL);
    /* mode 3 (the game's): LIBSD data 0x4180 + 3 * 0x44 */
    const uint16_t* r3 = ps2_hsyn_rev_preset(3);
    CHECK_EQ(r3[0], 0x00b1); CHECK_EQ(r3[2], 0x70f0); CHECK_EQ(r3[10], 0x0904); CHECK_EQ(r3[25], 0x0265);
    CHECK_EQ(r3[29], 0x0080); CHECK_EQ(r3[30], 0x8000); CHECK_EQ(r3[31], 0x8000);
    /* refusals: LIBSD's -100, nothing changes */
    reset();
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 3, 0x50a, 0x50a, 1000), 0);
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 10, 1, 1, 1000), -100);
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 0x10a, 1, 1, 1000), -100);
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 2, 3, 1, 1, 1000), -100);
    CHECK_EQ(h.rev_bad_mode, 3);
    CHECK_EQ(h.rev_sets, 1);
    CHECK_EQ(h.rev[0].mode, 3);
    CHECK_EQ(h.rev[0].evol[0], 0x50a);
    CHECK_EQ(h.rev[0].size, 0x908 * 4);
    CHECK_EQ(h.rev[0].reg[10], 0x0904);
    CHECK_EQ(h.rev[1].mode, 0);
    CHECK_EQ(h.rev[1].size, 8);
}

/* custom registers: a pure delay line, to check the units (8 bytes = 4
 * samples), the 24 kHz step and the crossing of the different-side reflection */
static void delay_regs(Ps2HsynReverb* r, uint16_t wall) {
    memset(r->reg, 0, sizeof r->reg);
    r->reg[vIIR_] = 0x4000; r->reg[vWALL_] = wall; /* IIR 0.5: a step reaches its level through [m - 1] */ r->reg[vLIN_] = 0x7fff; r->reg[vRIN_] = 0;
    r->reg[16] = r->reg[17] = r->reg[25] = 1900;  /* dLSAME, dRSAME, dRDIFF: never written nearby */
    r->reg[10] = 200;                             /* mLSAME */
    r->reg[11] = 1100;                            /* mRSAME */
    r->reg[18] = 1800;                            /* mLDIFF */
    r->reg[19] = 1000;                            /* mRDIFF */
    r->reg[24] = 150;                             /* dLDIFF: the left SAME data of 50 units ago */
    r->reg[0] = 250;                              /* dAPF1 */
    r->reg[26] = 400;                             /* mLAPF1: reads 150, the left SAME of 50 units ago */
    r->reg[27] = 1250;                            /* mRAPF1: reads 1000, the right DIFF just written */
    r->reg[1] = 30;                               /* dAPF2: 30 units more */
    r->reg[28] = 600; r->reg[29] = 1400;          /* mLAPF2, mRAPF2 */
}

static void reverb_delay(void) {
    /* the dry note's onset */
    wet_note(0x01, 0xffffffffu, 0, 0);
    capture(1000, 2000, core0);
    int dry = first_loud(0, 2000, 300);
    CHECK(dry >= 0 && dry < 100);
    /* the same note on the reverb only, through 80 units = 320 steps = 640 frames
     * at 24 kHz, plus the two resampling filters (19 frames each) */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    capture(1000, 2000, core0);
    int wet = first_loud(0, 2000, 300);
    CHECK(wet - dry >= 640 + 38 - 6 && wet - dry <= 640 + 38 + 6);
    CHECK_EQ(loud_count(0, 0, (uint32_t)(dry + 600), 2), 0);   /* nothing before the delay */
    CHECK(loud_count(0, (uint32_t)wet, 2000, 300) > 1000);      /* then the delayed note */
    CHECK_EQ(loud_count(1, 0, 2000, 0), 0);                    /* no wall: nothing on the right */
    CHECK(near_dry(cap[2 * 1500], 10));                        /* the left SAME's IIR keeps the level */
    CHECK_EQ(h.rev_steps, 1000);                               /* one step every two frames */
    CHECK(h.rev[0].pos < h.rev[0].size);
    /* same level as the dry note (gains of 0x7fff) */
    capture(3000, 100, core0);
    int16_t wl = cap[100];
    wet_note(0x01, 0xffffffffu, 0, 0);
    capture(1000, 2000, core0);
    capture(3000 - 678, 100, core0);
    CHECK(wl > 0 && cap[100] > 0 && wl * 10 > cap[100] * 9 && wl * 10 < cap[100] * 11);
    /* the wall: the right DIFF takes the LEFT delayed data (dLDIFF), 50 + 0 + 30 units */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0x7fff);
    capture(1000, 2000, core0);
    int wr = first_loud(1, 2000, 300);
    CHECK(wr - dry >= 640 + 38 - 6 && wr - dry <= 640 + 38 + 6);
    /* only the core that has the reverb and the voice */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    capture(1000, 2000, core1);
    CHECK_EQ(loud_count(0, 0, 2000, 0), 0);
    /* the right input volume (vRIN) and the right wet bit (VMIXER) */
    wet_note(0x08, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    h.rev[0].reg[vRIN_] = 0x7fff; h.rev[0].reg[vLIN_] = 0;
    capture(1000, 2000, core0);
    CHECK_EQ(loud_count(0, 0, 2000, 0), 0);
    int rr = first_loud(1, 2000, 300);
    CHECK(near_dry(cap[2 * 1500 + 1], 10)); /* through the right DIFF's IIR */
    /* the right APF1 reads the right DIFF of the same step (1250 - 250 = 1000):
     * only dAPF2's 30 units = 240 frames */
    CHECK(rr - dry >= 240 + 38 - 6 && rr - dry <= 240 + 38 + 6);
}

/* steady level of the dry note (left, core 0) */
static int dry_lvl = -1;
static int dry_level(void) {
    if (dry_lvl < 0) {
        static int16_t save[2 * CAP];
        memcpy(save, cap, sizeof save);
        Ps2Hsyn* keep = malloc(sizeof h);
        if (keep) memcpy(keep, &h, sizeof h);
        wet_note(0x01, 0xffffffffu, 0, 0);
        capture(1000, 2000, core0);
        dry_lvl = cap[2 * 1500];
        if (keep) { memcpy(&h, keep, sizeof h); free(keep); }
        memcpy(cap, save, sizeof save);
    }
    return dry_lvl;
}
static int near_dry(int x, int pct) { return x * 100 >= dry_level() * (100 - pct) && x * 100 <= dry_level() * (100 + pct); }

/* a comb (register vCOMB1-4 = vol, its left address 50 units behind mLSAME),
 * APF1 on its own data (dAPF1 20, coefficient apf1), APF2 a 30-unit delay */
static void comb_regs(Ps2HsynReverb* r, int vol, int addr, uint16_t apf1) {
    delay_regs(r, 0);
    r->reg[vIIR_] = 0x7fff;
    r->reg[12] = r->reg[14] = r->reg[20] = r->reg[22] = 1900;
    r->reg[addr] = 150;
    r->reg[vol] = 0x7fff;
    r->reg[0] = 20;      /* mLAPF1 400 - 20 */
    r->reg[8] = apf1;    /* vAPF1 */
}

static void reverb_stages(void) {
    int dry = 0;
    { wet_note(0x01, 0xffffffffu, 0, 0); capture(1000, 2000, core0); dry = first_loud(0, 2000, 300); }
    static const int vols[4] = {3, 4, 5, 6}, addrs[4] = {12, 14, 20, 22};
    for (int k = 0; k < 4; ++k) { /* each comb: 50 + 20 + 30 units = 800 frames */
        wet_note(0x04, 3, 0x7fff, 0x7fff);
        comb_regs(&h.rev[0], vols[k], addrs[k], 0);
        capture(1000, 3000, core0);
        int f = first_loud(0, 3000, 300);
        CHECK(f - dry >= 800 + 38 - 6 && f - dry <= 800 + 38 + 6);
        CHECK(near_dry(cap[2 * 2500], 10));
    }
    /* APF1 at 0.5: its direct path comes 20 units early at half level; then
     * the all-pass gives the input level back (in / (1 + v) x (1 + v)) */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    comb_regs(&h.rev[0], 3, 12, 0x4000);
    capture(1000, 3000, core0);
    int f = first_loud(0, 3000, 300);
    CHECK(f - dry >= 640 + 38 - 6 && f - dry <= 640 + 38 + 6);
    CHECK(cap[2 * (dry + 640 + 38 + 100)] * 100 >= dry_level() * 45 && cap[2 * (dry + 640 + 38 + 100)] * 100 <= dry_level() * 55);
    CHECK(near_dry(cap[2 * 2800], 10));
    /* the input is saturated to 16 bits: 20 loud voices on core 0 */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    h.rev[0].reg[vIIR_] = 0x7fff;
    for (uint32_t i = 0; i < 40; ++i) note(3, 0x90, 5, 127, 0x40, 0, 2 + i);
    ps2_hsyn_tick(&h, 1000);
    capture(1000, 3000, core0);
    CHECK(h.rev_clips > 0);
    int neg = 0;
    for (uint32_t i = 1200; i < 3000; ++i) neg += cap[2 * i] < 0;
    CHECK_EQ(neg, 0);
    CHECK(cap[2 * 2500] > 20000);
    /* LIBSD masks only bit 0x100: other high bits make the mode >= 10 */
    reset();
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 0x203, 1, 1, 1000), -100);
    /* a new work area (new size, so new ESA): the buffer address restarts there */
    wet_note(0x0c, 3, 0x7fff, 0x7fff);
    capture(1000, 1000, core0);
    CHECK(h.rev[0].pos > 0);
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 1, 0x7fff, 0x7fff, 2000), 0);
    CHECK_EQ(h.rev[0].pos, 0);
    CHECK_EQ(h.rev[0].size, 0x4d8 * 4);
    /* a change applies from its frame: what came before keeps the old setting */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    capture(1000, 1000, core0);                         /* rendered up to 2000 */
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 3, 0, 0, 3000), 0); /* depth 0 from 3000 */
    capture(2000, 1000, core0);
    CHECK(loud_count(0, 0, 1000, 300) > 900);
    capture(3100, 500, core0);
    CHECK_EQ(loud_count(0, 0, 500, 0), 0);
    /* the wet input of a frame is used once, also after the ring wraps */
    wet_note(0x04, 3, 0x7fff, 0x7fff);
    delay_regs(&h.rev[0], 0);
    capture(1000, 2000, core0);
    int lvl = cap[2 * 1500];
    for (uint64_t t = 3000; t < 3000 + 2 * PS2_HSYN_RING; t += 1000) capture(t, 1000, core0);
    capture(3000 + 2 * PS2_HSYN_RING, 1000, core0);
    CHECK(cap[2 * 500] * 10 > lvl * 9 && cap[2 * 500] * 10 < lvl * 11);
}

static void reverb_preset(void) {
    /* dry-only voices are not changed by the reverb */
    wet_note(0x03, 0xffffffffu, 0, 0);
    capture(1000, 4000, core0);
    static int16_t ref[2 * 4000];
    memcpy(ref, cap, sizeof ref);
    wet_note(0x03, 3, 0x7fff, 0x7fff);
    capture(1000, 4000, core0);
    CHECK(memcmp(ref, cap, sizeof ref) == 0);
    /* mode 3 on a wet-only voice: silent before the shortest write-to-read
     * distance of the preset, then the reverb */
    const uint16_t* r = ps2_hsyn_rev_preset(3);
    int mind = 0x7fffffff;
    const int writes[4] = {10, 11, 18, 19}, combs[8] = {12, 13, 14, 15, 20, 21, 22, 23};
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 8; ++k) {
            int d = (int)r[writes[i]] - (int)r[combs[k]];
            if (d > 0 && d < mind) mind = d;
        }
    CHECK_EQ(mind, 0x5ec - 0x50f);
    wet_note(0x0c, 3, 0x7fff, 0x4000);
    capture(1000, 4000, core0);
    int dry = 30; /* about the onset of this note (reverb_delay: below 100) */
    int f = first_loud(0, 4000, 4);
    CHECK(f >= dry + 8 * mind - 40);
    CHECK(f >= 0 && f <= dry + 8 * mind + 200);
    CHECK(loud_count(0, 2500, 4000, 20) > 500);
    CHECK(loud_count(1, 2500, 4000, 20) > 500);
    /* EVOL: the run with depth_r 0x4000 against the same run with 0x7fff */
    static int16_t half[2 * 4000];
    memcpy(half, cap, sizeof half);
    wet_note(0x0c, 3, 0x7fff, 0x7fff);
    capture(1000, 4000, core0);
    int ok = 1;
    for (uint32_t i = 0; i < 4000; ++i) {
        int d = cap[2 * i + 1] - 2 * half[2 * i + 1];
        if (d > 3 || d < -3) ok = 0;
        if (cap[2 * i] != half[2 * i]) ok = 0;
    }
    CHECK(ok);
    /* depth 0: nothing */
    wet_note(0x0c, 3, 0, 0);
    capture(1000, 4000, core0);
    CHECK_EQ(loud_count(0, 0, 4000, 0) + loud_count(1, 0, 4000, 0), 0);
    /* the tail: voices stopped, the reverb keeps sounding... */
    wet_note(0x0c, 3, 0x7fff, 0x7fff);
    capture(1000, 4000, core0);
    ps2_hsyn_sound_off(&h, 3, 5000);
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 3, 0x7fff, 0x7fff, 5000), 0); /* no clear bit: the area stays */
    capture(5000, 1000, core0);
    CHECK(loud_count(0, 0, 1000, 20) > 300);
    /* ...until the work area is cleared (bit 0x100) */
    CHECK_EQ(ps2_hsyn_set_reverb(&h, 0, 0x103, 0x7fff, 0x7fff, 6000), 0);
    capture(6000, 1000, core0);
    CHECK_EQ(loud_count(0, 0, 1000, 0) + loud_count(1, 0, 1000, 0), 0);
    /* mode 0: off, no step */
    wet_note(0x0c, 0x100, 0x7fff, 0x7fff);
    capture(1000, 2000, core0);
    CHECK_EQ(loud_count(0, 0, 2000, 0), 0);
    CHECK_EQ(h.rev_steps, 0);
}

/* ---- MIDI port 15 and Prog banks (DEC-071) --------------------------------- */
#define HD2 0x4000u
#define PROG0 (HD2 + 0x420u)
#define SPLITA (PROG0 + 0x24u)
#define SPLITB (SPLITA + 0x14u)
#define SMPL0 (HD2 + 0x220u)
#define SMPL1 (HD2 + 0x250u)

static void smpl_entry(uint32_t e, uint32_t vag, uint32_t vol, uint32_t attr) {
    memset(iop + e, 0, 0x2a);
    w16(e, vag);
    w8(e + 2, 1); w8(e + 3, 0x40); w8(e + 4, 0x7f);       /* velocities 1-127 */
    w8(e + 6, 1); w8(e + 9, 1);
    w8(e + 0xb, 0x3c);                                     /* recorded at C4 */
    w8(e + 0xd, 0x40);
    w8(e + 0xf, 10);
    w8(e + 0x10, vol);
    w8(e + 0x11, 0xff);
    w16(e + 0x12, 0x80ff);
    w16(e + 0x14, 0x5fcc);
    for (uint32_t k = 0x17; k < 0x20; k += 2) w8(e + k, 0x3c);
    w8(e + 0x29, attr);
}
static void split_entry(uint32_t e, uint32_t sset, uint32_t lo, uint32_t hi, uint32_t dn, uint32_t up) {
    memset(iop + e, 0, 0x14);
    w16(e, sset);
    w8(e + 2, lo); w8(e + 3, 0x41); w8(e + 4, hi);
    w16(e + 6, dn); w16(e + 8, up);
    w8(e + 0xb, 0x3c); w8(e + 0xd, 0x3c); w8(e + 0xf, 0x3c);
    w8(e + 0x10, 0x7f); w8(e + 0x11, 0x40);
}
/* a Prog bank laid out like the game's (DATA_JP.AFS): one program, split A
 * (notes 0-0x3b, sample 0, bend +-2) and split B (0x3c-0x7f, velocity >= 0x40,
 * sample 1 = the loop, bend -12 / +2) */
static void prog_bank(void) {
    memset(iop + HD2, 0, 0x600);
    w8(HD2 + 0xe, 2);
    for (uint32_t o = 0x14; o < 0x38; o += 4) w32(HD2 + 0x10 + o, 0xffffffffu);
    w32(HD2 + 0x10 + 0x14, 0x400); w32(HD2 + 0x10 + 0x18, 0x300); w32(HD2 + 0x10 + 0x1c, 0x200); w32(HD2 + 0x10 + 0x20, 0x100);
    w32(HD2 + 0x10c, 1); w32(HD2 + 0x110, 0x20); w32(HD2 + 0x114, 0x30);           /* Vagi */
    w32(HD2 + 0x120, 0x00); w16(HD2 + 0x124, 48000);
    w32(HD2 + 0x130, 0x80); w16(HD2 + 0x134, 48000);
    w32(HD2 + 0x20c, 1); w32(HD2 + 0x210, 0x20); w32(HD2 + 0x214, 0x50);           /* Smpl */
    smpl_entry(SMPL0, 0, 0x7f, 0x0f);
    smpl_entry(SMPL1, 1, 0x64, 0x13);                                              /* dry only, core 0 */
    w8(SMPL1 + 2, 0x50);                                                           /* sample velocities from 0x50 */
    w32(HD2 + 0x30c, 1); w32(HD2 + 0x310, 0x20); w32(HD2 + 0x314, 0x30);           /* Sset */
    w8(HD2 + 0x321, 1); w8(HD2 + 0x322, 0x7f); w8(HD2 + 0x323, 1); w16(HD2 + 0x324, 0);
    w8(HD2 + 0x331, 0x40); w8(HD2 + 0x332, 0x7f); w8(HD2 + 0x333, 1); w16(HD2 + 0x334, 1);
    w32(HD2 + 0x40c, 1); w32(HD2 + 0x410, 0x20); w32(HD2 + 0x414, 0x80);           /* Prog: programs 0 and 1 (no split) */
    memset(iop + HD2 + 0x480, 0, 0x24);
    w32(HD2 + 0x480, 0x24);
    memset(iop + PROG0, 0, 0x24);
    w32(PROG0, 0x24); w8(PROG0 + 4, 2); w8(PROG0 + 5, 0x14); w8(PROG0 + 6, 0x78); w8(PROG0 + 7, 0x40);
    w8(PROG0 + 0xb, 0x3c); w8(PROG0 + 0xd, 0xff);
    w8(PROG0 + 0x14, 0x64); w8(PROG0 + 0x16, 0x64);
    for (uint32_t k = 0x18; k < 0x20; k += 2) w8(PROG0 + k, 0x80);
    split_entry(SPLITA, 0, 0, 0x3b, 0x100, 0x100);
    split_entry(SPLITB, 1, 0x3c, 0x7f, 0x600, 0x100);
}

static uint64_t mt; /* frame of the next MIDI tick */
static void midi_reset(void) {
    reset();
    prog_bank();
    ps2_hsyn_load(&h, 15, BD, HD2);
    mt = 2000;
}
static void midi3(uint32_t a, uint32_t b, uint32_t c, int n) {
    uint8_t m[3] = {(uint8_t)a, (uint8_t)b, (uint8_t)c};
    CHECK_EQ(ps2_hsyn_midi_put(&h, m, (uint32_t)n), 0);
}
static void mtick(void) { ps2_hsyn_tick(&h, mt); mt += 200; }
static uint32_t midi_on(void) {
    uint32_t n = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) n += h.v[i].on && h.v[i].midi;
    return n;
}
static uint16_t pitch_of(uint32_t note, int32_t fine) { return (uint16_t)((uint32_t)ps2_hsyn_note2pitch(0x3c, 0, note, fine) * 0x10000u >> 16); }

static void note2pitch(void) {
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 60, 0), 0x1000);
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 72, 0), 0x2000);
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 48, 0), 0x800);
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 84, 0), 0x4000);   /* two octaves: no shift */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 96, 0), 0x4000);   /* three: LIBSD does not shift left */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 61, 0), 0x10f4);   /* (0x879c x 0x8000 >> 16 + 2) >> 2 */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 59, 0), 0xf1a);    /* semitone 11 of the octave below */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 60, 64), 0x1078);  /* half a semitone: 0x83c0 */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 60, 128), 0x10f4); /* 128 / 128 = one semitone */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 64, 60, 64), 0x10f4); /* the centre's fine is added */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 60, -1), 0xffe);   /* f < 0: semitone 11 and step 127 of the octave below */
    CHECK_EQ(ps2_hsyn_note2pitch(72, 0, 60, 0), 0x800);
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 0, 0), 0x80);      /* five octaves down: 0x4000 >> 7 */
    CHECK_EQ(ps2_hsyn_note2pitch(60, 0, 60, -129), 0);     /* LIBSD would read before its table (MODHSYN never sends it) */
}

static void midi_notes(void) {
    midi_reset();
    /* no program yet: the note is ignored */
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    CHECK_EQ(midi_on(), 0);
    CHECK_EQ(h.midi_no_prog, 1);
    /* program 0, then C4 at full velocity: split B, sample 1 (loop, mix 3, core 0) */
    midi3(0xc0, 0, 0, 2);
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    CHECK_EQ(h.midi_progs, 1);
    CHECK_EQ(h.midi_prog_fail, 0);
    CHECK_EQ(midi_on(), 1);
    Ps2HsynVoice* v = last();
    CHECK_EQ(v->port, 15);
    CHECK_EQ(v->d1, 0x3c);
    CHECK_EQ(v->pending, 0);
    CHECK_EQ(v->core, 0);
    CHECK_EQ(v->mix, 3);
    CHECK_EQ(v->adsr1, 0x80ff);
    CHECK_EQ(v->adsr2, 0x5fcc);
    CHECK_EQ(v->pitch, 0x1000);                            /* 48 kHz sample at its own note */
    CHECK_EQ(v->bank_vol, 0x78 * 0x7f * 0x64 * 0x7f / 16384);
    CHECK_EQ(v->base_vol, v->bank_vol);                    /* volume and expression 0x80 at init */
    CHECK_EQ(v->vol_reg[0], v->bank_vol);
    CHECK_EQ(v->vol_reg[1], v->bank_vol);
    CHECK_EQ(v->addr, BD + 0x80);
    /* an octave up, lower velocity: split B refuses it (Sset from 0x40), so nothing sounds */
    midi3(0x90, 0x48, 0x20, 3);
    mtick();
    CHECK_EQ(midi_on(), 1);
    CHECK_EQ(h.midi_no_split, 1);
    /* the octave below the split: split A, sample 0 (both cores, mix 0xf) */
    midi3(0x90, 0x30, 0x40, 3);
    mtick();
    CHECK_EQ(midi_on(), 2);
    v = last();
    CHECK_EQ(v->pitch, 0x800);
    CHECK_EQ(v->mix, 0xf);
    CHECK_EQ(v->bank_vol, 0x78 * 0x7f * 0x7f * 0x40 / 16384);
    CHECK_EQ(v->addr, BD);                                 /* sample 0: first block being played */
    /* velocity 0x45: Sset 1 accepts it (from 0x40), its sample does not (from 0x50) */
    uint64_t made = h.midi_voices;
    midi3(0x90, 0x3d, 0x45, 3);
    mtick();
    CHECK_EQ(h.midi_voices, made);
    CHECK_EQ(h.midi_no_split, 2);
    w8(SMPL1 + 2, 1);                                      /* the sample would take 0x30, its Sset does not */
    midi3(0x90, 0x3d, 0x30, 3);
    mtick();
    CHECK_EQ(h.midi_voices, made);
    w8(SMPL1 + 2, 0x50);
    /* note-off of C4 (8x takes one data byte: its velocity is skipped) */
    midi3(0x80, 0x3c, 0x40, 3);
    mtick();
    CHECK_EQ(h.midi_note_offs, 1);
    int rel = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) if (h.v[i].on && h.v[i].d1 == 0x3c) rel = h.v[i].released;
    CHECK_EQ(rel, 1);
    /* the sample's core (attribute bits 4-5): core 0 even when core 1 has more free voices */
    midi_reset();
    midi3(0xc0, 0, 0, 2);
    midi3(0x90, 0x30, 0x7f, 3);                            /* split A: any core -> 0 */
    midi3(0x90, 0x3c, 0x7f, 3);                            /* split B: core 0 */
    mtick();
    CHECK_EQ(last()->core, 0);
    CHECK_EQ(last()->d1, 0x3c);
    /* pitch above 0x3fff is clamped */
    midi3(0x90, 0x5a, 0x7f, 3);
    mtick();
    CHECK_EQ(last()->pitch, 0x3fff);
    /* transpose of the program */
    midi_reset();
    w8(PROG0 + 8, 12);
    midi3(0xc0, 0, 0, 2);
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    CHECK_EQ(last()->pitch, 0x2000);
    /* program 1 has no split: refused */
    midi3(0xc1, 1, 0, 2);
    mtick();
    CHECK_EQ(h.mch[1].prog, 0);
    CHECK_EQ(h.midi_prog_fail, 1);
    /* note-on then note-off within one tick: never keyed on, freed */
    midi_reset();
    midi3(0xc0, 0, 0, 2);
    midi3(0x90, 0x3c, 0x7f, 3);
    midi3(0x90, 0x3c, 0x00, 3);                            /* velocity 0 = note-off */
    mtick();
    CHECK_EQ(midi_on(), 0);
    CHECK_EQ(h.midi_freed, 1);
    /* data bytes without a status (no running status) and a message cut by the end are dropped */
    midi_reset();
    midi3(0xc1, 0, 0, 2);
    uint8_t m[5] = {0x91, 0x3c, 0x7f, 0x3e, 0x7f};
    CHECK_EQ(ps2_hsyn_midi_put(&h, m, 5), 0);
    midi3(0x91, 0x3e, 0, 2);
    mtick();
    CHECK_EQ(midi_on(), 1);
    CHECK_EQ(h.midi_msgs, 2);
    /* the stream holds 0x408 bytes */
    uint8_t big[PS2_HSYN_STREAM];
    memset(big, 0, sizeof big);
    CHECK_EQ(ps2_hsyn_midi_put(&h, big, PS2_HSYN_STREAM), 0);
    CHECK_EQ(ps2_hsyn_midi_put(&h, big, 1), -1);
    CHECK_EQ(h.midi_overruns, 1);
    mtick();
    /* sound: the loop renders */
    mix(mt, 200, unity);
    int loud = 0;
    for (int i = 0; i < 400; ++i) loud |= out[i] != 0;
    CHECK(loud);
}

static void midi_controllers(void) {
    midi_reset();
    midi3(0xc0, 0, 0, 2);
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    Ps2HsynVoice* v = last();
    uint32_t bv = v->bank_vol;
    /* 7 = 64 -> 64 / 128 */
    midi3(0xb0, 7, 64, 3);
    mtick();
    CHECK_EQ(h.mch[0].vol, 64);
    CHECK_EQ(v->base_vol, 64u * 128u * bv >> 14);
    midi3(0xb0, 7, 127, 3);
    midi3(0xb0, 11, 32, 3);                                /* expression 32 -> 32 */
    mtick();
    CHECK_EQ(h.mch[0].vol, 128);
    CHECK_EQ(h.mch[0].expr, 32);
    CHECK_EQ(v->base_vol, 128u * 32u * bv >> 14);
    /* pan right then left */
    midi3(0xb0, 10, 0x7f, 3);
    mtick();
    CHECK_EQ(h.mch[0].pan, 0x3f);
    CHECK_EQ(v->pan_l, 0);
    CHECK_EQ(v->pan_r, 0x80);
    midi3(0xb0, 10, 0x00, 3);
    mtick();
    CHECK_EQ(h.mch[0].pan, -0x3f);
    CHECK_EQ(v->pan_l, 0x80);
    CHECK_EQ(v->pan_r, 0);
    midi3(0xb0, 10, 0x50, 3);                              /* +0x10 */
    mtick();
    CHECK_EQ(v->pan_l, ((0x3f - 0x10) << 7) / 0x3f);
    CHECK_EQ(v->pan_r, 0x80);
    /* mono (sceHSyn_SetOutputMode 0): the next pan computed is centred */
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 0), 0);
    midi3(0xb0, 10, 0x7f, 3);
    mtick();
    CHECK_EQ(v->pan_l, 0x80);
    CHECK_EQ(v->pan_r, 0x80);
    CHECK_EQ(ps2_hsyn_set_output_mode(&h, 1), 0);
    midi3(0xb0, 10, 0x50, 3);
    mtick();
    CHECK_EQ(v->pan_l, ((0x3f - 0x10) << 7) / 0x3f);
    /* bank pan right of centre (split 0x60) + channel right: past the edge, left side 0 */
    w8(SPLITB + 0x11, 0x60);
    midi3(0xb0, 10, 0x7f, 3);
    midi3(0x90, 0x3d, 0x7f, 3);
    mtick();
    CHECK_EQ(last()->bank_pan, 0x60);
    CHECK_EQ(last()->pan_l, 0);
    CHECK_EQ(last()->pan_r, 0x80);
    midi3(0x80, 0x3d, 0, 2);
    midi3(0xb0, 10, 0x50, 3);
    mtick();
    w8(SPLITB + 0x11, 0x40);
    /* port volume */
    ps2_hsyn_set_volume(&h, 15, 0x80);
    CHECK_EQ(v->vol_reg[1], (128u * 32u * bv >> 14) * 0x80u >> 8);
    ps2_hsyn_set_volume(&h, 15, 0x100);
    /* bend: full up = +2 semitones (range 0x100 x 0x1f80 >> 13 = 252), full down = -12 (split B) */
    midi3(0xe0, 0x00, 0x7f, 3);
    mtick();
    CHECK_EQ(h.mch[0].bend, 0x1f80);
    CHECK_EQ(v->bend_fine, 252);
    CHECK_EQ(v->pitch, pitch_of(0x3c, 252));
    midi3(0xe0, 0x00, 0x00, 3);
    mtick();
    CHECK_EQ(v->bend_fine, -0x600);
    CHECK_EQ(v->pitch, 0x800);
    midi3(0xe0, 0x00, 0x20, 3);                            /* -0x1000: -6 semitones */
    mtick();
    CHECK_EQ(v->pitch, pitch_of(0x36, 0));
    midi3(0xe0, 0x01, 0x40, 3);                            /* +1: 0x100 / 8192 rounds to 0 */
    mtick();
    CHECK_EQ(v->bend_fine, 0);
    CHECK_EQ(v->pitch, 0x1000);
    midi3(0xe0, 0x7f, 0x3f, 3);                            /* -1: -0x600 / 8192 rounds towards 0 */
    mtick();
    CHECK_EQ(v->bend_fine, 0);
    /* -64 / 128 of a semitone (split A, range 0x100): the note one lower, fine 64 */
    midi3(0xe0, 0x00, 0x30, 3);                            /* -0x800 */
    midi3(0x90, 0x30, 0x7f, 3);
    mtick();
    CHECK_EQ(last()->bend_fine, -64);
    CHECK_EQ(last()->pitch, pitch_of(0x2f, 64));
    /* a note keyed on during a bend starts bent */
    midi3(0xe0, 0x00, 0x60, 3);                            /* +0x1000 = +1 semitone */
    midi3(0x90, 0x3e, 0x7f, 3);                            /* split B: the loop keeps sounding */
    mtick();
    CHECK_EQ(last()->pitch, pitch_of(0x3f, 0));
    /* sustain: note-off held, released by the pedal */
    midi3(0xb0, 64, 0x7f, 3);
    midi3(0x80, 0x3e, 0, 2);
    mtick();
    CHECK_EQ(last()->released, 0);
    CHECK_EQ(last()->sustained, 1);
    midi3(0xb0, 64, 0, 3);
    mtick();
    CHECK_EQ(last()->released, 1);
    /* all notes off (123): keyed voices released */
    CHECK_EQ(v->released, 0);
    midi3(0xb0, 123, 0, 3);
    mtick();
    CHECK_EQ(v->released, 1);
    /* all sound off (120): quick release */
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    v = last();
    midi3(0xb0, 120, 0, 3);
    mtick();
    CHECK_EQ(v->released, 1);
    CHECK_EQ(v->adsr2, 0xc021);
    /* reset all controllers (121) */
    midi3(0xb0, 7, 10, 3);
    midi3(0xb0, 121, 0, 3);
    mtick();
    CHECK_EQ(h.mch[0].vol, 128);
    CHECK_EQ(h.mch[0].expr, 128);
    CHECK_EQ(h.mch[0].pan, 0);
    CHECK_EQ(h.mch[0].bend, 0);
    /* other channels keep their state */
    CHECK_EQ(h.mch[1].vol, 128);
    /* bank 1 has no record: the program is refused; a program past the table too */
    midi3(0xb2, 0, 1, 3);
    midi3(0xc2, 0, 0, 2);
    midi3(0xc3, 5, 0, 2);
    midi3(0x92, 0x3c, 0x7f, 3);
    mtick();
    CHECK_EQ(h.mch[2].prog, 0);
    CHECK_EQ(h.mch[3].prog, 0);
    CHECK_EQ(h.midi_prog_fail, 2);
    /* modulation (LFO depth) is counted, not reproduced */
    uint64_t un = h.midi_unsupported;
    midi3(0xb0, 1, 0x40, 3);
    mtick();
    CHECK_EQ(h.midi_unsupported, un + 1);
    CHECK_EQ(h.midi_cc[1], 1);
    /* a malformed bank only makes its notes fail */
    midi_reset();
    midi3(0xc0, 0, 0, 2);
    mtick();
    w32(PROG0, 0xfff0u);                                   /* splits outside IOP memory */
    midi3(0x90, 0x3c, 0x7f, 3);
    mtick();
    CHECK_EQ(midi_on(), 0);
    CHECK_EQ(h.fail_lookup, 1);
}

int main(void) {
    adpcm();
    pitch();
    one_shot();
    second_output();
    loop_and_offs();
    pan_phase_volume();
    output_mode();
    failures_and_limits();
    stealing();
    envelope();
    loops_interp();
    envelope2();
    ring();
    reverb_tables();
    reverb_delay();
    reverb_preset();
    reverb_stages();
    note2pitch();
    midi_notes();
    midi_controllers();
    printf("hsyn: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
