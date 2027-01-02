/* Native sound-effect synthesizer: what MODHSYN.IRX (Sony's CSL hardware
 * synthesizer) and the SPU2 voices do for the game's sound effects
 * (DEC-065). Nothing is emulated: MODHSYN was analysed statically (read as
 * data, no symbols) and its sound-effect path ("Setb" banks, ports 0-14) is
 * rewritten here in C; the SPU2 voice behaviour it relies on (ADPCM
 * samples, ADSR envelope, pitch, volumes) is reimplemented from the public
 * descriptions (psx-spx, used as documentation) and mixed on the host at
 * 48 kHz. docs/technical/AMSOUND_PHASE5.md (jalon 5.40) lists the rules and what
 * is not reproduced (LFOs, ...). The MIDI port (15) and its "Prog" banks
 * (instruments: Prog -> split -> Sset -> Smpl -> Vagi) follow MODHSYN's MIDI
 * path (jalon 5.42, DEC-071), with LIBSD's sceSdNote2Pitch (export 13, its
 * two tables read from LIBSD.IRX). The reverb of each core
 * (jalon 5.41, DEC-066) follows LIBSD's sceSdSetEffectAttr (presets and work
 * sizes read from LIBSD.IRX) and the SPU reverb formula of psx-spx.
 *
 * The module does not know Ps2Iop: it reads the banks' HD from a view of IOP
 * memory and the samples from the native SPU2 memory, both bound-checked
 * (a malformed bank only makes its notes fail). */
#ifndef PS2_HSYN_H
#define PS2_HSYN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_HSYN_PORTS 16       /* MODHSYN port table (AMSOUND: 0-8 SESQ, 9-14 SEIN, 15 MIDI) */
#define PS2_HSYN_SE_PORTS 15    /* ports in sound-effect mode (amHsynSetup: env +2 = env +3 = 1) */
#define PS2_HSYN_MIDI_PORT 15   /* port in MIDI mode: its input is MODMIDI's output stream (AMSOUND 0x1ecc: 0x118b8 + 15 x 0x408) */
#define PS2_HSYN_VOICES 48      /* 2 SPU2 cores x 24 voices */
#define PS2_HSYN_RATE 48000u    /* SPU2 output rate; pitch 0x1000 = one sample per frame */
#define PS2_HSYN_RING 16384u    /* frames kept between rendering and output */
#define PS2_HSYN_STREAM 0x408u  /* size word of an input stream (amSesqInitModuleContext, MODSEIN) */
#define PS2_HSYN_QUEUE 128      /* records kept per port between two ticks (a record is >= 8 bytes) */
#define PS2_HSYN_REV_MODES 10   /* sceSdSetEffectAttr: mode < 10 (off, room, studio 1-3, hall, space, echo, delay, pipe) */
#define PS2_HSYN_REV_MAX 0xc020u /* largest work area in samples (modes 7-8: 0x3008 x 8 bytes) */
#define PS2_HSYN_REV_TAPS 39    /* reverb input / output resampling filter (psx-spx) */

/* Reverb of one SPU2 core: the 32 registers of the psx-spx order (dAPF1,
 * dAPF2, vIIR, vCOMB1-4, vWALL, vAPF1-2, mLSAME, mRSAME, mLCOMB1, mRCOMB1,
 * mLCOMB2, mRCOMB2, dLSAME, dRSAME, mLDIFF, mRDIFF, mLCOMB3, mRCOMB3, mLCOMB4,
 * mRCOMB4, dLDIFF, dRDIFF, mLAPF1, mRAPF1, mLAPF2, mRAPF2, vLIN, vRIN), with
 * the address ones in units of 8 bytes, as in LIBSD's presets. */
typedef struct Ps2HsynReverb {
    uint32_t mode;              /* 0 = off (preset 0: no output) */
    uint16_t reg[32];
    int16_t evol[2];            /* EVOLL / EVOLR = the attribute's depth */
    uint32_t size;              /* work area in 16-bit samples (EEA - ESA + 1 bytes / 2) */
    uint32_t pos;               /* current buffer address, sample index from ESA */
    int16_t buf[PS2_HSYN_REV_MAX]; /* private copy of the work area ⚠ not written to SPU2 memory */
    int32_t in_hist[2][PS2_HSYN_REV_TAPS];  /* 48 kHz reverb input (wet voices) */
    int32_t out_hist[2][PS2_HSYN_REV_TAPS]; /* 24 kHz output, zero-stuffed to 48 kHz */
    uint32_t hist_at;           /* next slot of both histories */
} Ps2HsynReverb;

typedef struct Ps2HsynRec {
    uint32_t id;
    uint8_t n;                  /* message bytes: status then data */
    uint8_t m[23];
} Ps2HsynRec;

typedef struct Ps2HsynVoice {
    uint8_t on;                 /* 0 free, 1 sounding */
    uint8_t released;           /* key-off given (envelope in release) */
    uint8_t port, ch, d0, d1, core;
    uint8_t group;              /* entry +7: exclusive group (0 none) */
    uint8_t mix;                /* entry +0xd: bits 0-1 dry left / right (VMIXL/R), bits 2-3 reverb left / right (VMIXEL/ER) */
    uint16_t prio;              /* entry +9 + port priority (env +0) */
    uint32_t id;
    uint64_t age;               /* note-on order, for stealing */
    /* SPU2 voice */
    uint32_t addr, lsa;         /* current ADPCM block, loop start (bytes in SPU2 memory) */
    uint8_t flags;              /* flags byte of the current block */
    uint8_t idx;                /* next sample of the block (0-28) */
    int16_t dec[28];
    int32_t old, older;         /* ADPCM history */
    int32_t prev, cur;          /* samples around the read position */
    uint32_t counter;           /* pitch counter, 12 fractional bits */
    uint16_t pitch;             /* 0x1000 = 48 kHz */
    uint16_t vol_reg[2];        /* VOLL / VOLR as MODHSYN writes them (fixed mode) */
    uint16_t base_vol;          /* v +0x18: entry volume x velocity */
    uint8_t pan_l, pan_r, phase; /* v +0x4c, +0x4d, +0x53 (0: phase inverted) */
    uint16_t adsr1, adsr2;
    uint8_t env_phase;          /* 0 attack, 1 decay, 2 sustain, 3 release */
    int32_t env;                /* ENVX, 0-0x7fff */
    uint32_t env_counter;       /* envelope counter: one step when bit 15 is set (psx-spx) */
    /* MIDI port voices (Prog banks, DEC-071) */
    uint8_t midi;               /* 1: started by the MIDI port (ch = channel, d1 = note) */
    uint8_t pending;            /* key-on not given yet (flag 8 of v +0x10): a note-off frees it */
    uint8_t sustained;          /* note-off held by the sustain pedal */
    uint8_t bank_pan;           /* v +0x1e: program + split + sample pan, 0x40 = centre */
    uint16_t bank_vol;          /* v +0x16: program x split x sample volume x velocity */
    int16_t note_t;             /* note + program and split transpose */
    int16_t fine;               /* program + sample + split detune (1/128 semitone) */
    int16_t bend_fine;          /* v +0x34: pitch bend x split range >> 13 */
    uint8_t base;               /* sample +0xb: note of the recorded pitch */
    uint16_t bend_dn, bend_up;  /* split +6 / +8: bend range down / up (1/128 semitone) */
    uint32_t k;                 /* v +0x3c: sample rate factor */
    uint8_t aux;                /* DEC-215: also in the second output (the tag given by pick), 0: no */
} Ps2HsynVoice;

/* MIDI channel of the MIDI port (0x760: 0x38 bytes) */
typedef struct Ps2HsynMidiCh {
    uint32_t prog;              /* +0x18: Prog entry (IOP address), 0 = none */
    uint8_t vol, expr;          /* +0x2b / +0x2c: controllers 7 and 11 scaled to 0-128 (0x80 at init) */
    uint8_t sustain;            /* +0x32: controller 64 */
    uint8_t bank;               /* +0x2a: controller 0 */
    int8_t pan;                 /* +0x31: controller 10 - 0x40, from -0x3f */
    int16_t bend;               /* +0x26: -0x2000..0x1fff */
} Ps2HsynMidiCh;

typedef struct Ps2Hsyn {
    const uint8_t* iop;         /* IOP memory (HD banks) */
    uint32_t iop_size;
    const uint8_t* spu;         /* SPU2 memory (BD samples) */
    uint32_t spu_size;          /* power of two: addresses wrap */
    struct Ps2HsynBank {        /* sceHSyn_Load(ctx, port, bd, hd, 0): record 0 of the port */
        uint8_t loaded;
        uint32_t hd, bd;
    } bank[PS2_HSYN_PORTS];
    uint16_t port_vol[PS2_HSYN_PORTS]; /* env +0x14, 0x100 = unity (sceHSyn_Init) */
    struct Ps2HsynQueue {       /* input stream of a port, emptied at each tick */
        uint32_t bytes;
        uint32_t n;
        Ps2HsynRec r[PS2_HSYN_QUEUE];
    } in[PS2_HSYN_SE_PORTS];
    uint8_t midi_in[PS2_HSYN_STREAM]; /* MIDI port: raw bytes since the last tick */
    uint32_t midi_n;
    Ps2HsynMidiCh mch[16];
    Ps2HsynVoice v[PS2_HSYN_VOICES];
    uint64_t next_age;
    /* rendering: frame f of the output at ring[f % PS2_HSYN_RING], per core */
    int32_t ring[PS2_HSYN_RING][2][2];
    int32_t wet[PS2_HSYN_RING][2][2]; /* reverb input of the same frames */
    Ps2HsynReverb rev[2];
    int32_t aux[PS2_HSYN_RING]; /* DEC-215: the voices chosen, mono, same frames */
    uint64_t rendered;          /* frames rendered so far */
    uint8_t started;
    uint8_t mono;               /* sceHSyn_SetOutputMode: 1 = mono (byte 0xf0c0, 0 at init = stereo) */
    uint64_t output_mode_sets;
    /* diagnostics */
    uint64_t recs, overruns, note_ons, note_offs, cuts, all_offs, sound_offs, steals, drops;
    uint64_t fail_bank, fail_lookup, fail_sample, unsupported_curve;
    uint64_t ctrl[0x23];        /* Bx sub-commands received (not reproduced) */
    uint64_t ctrl_other, cx_other, other_status, ends, late_frames, mixed_frames;
    uint32_t peak_voices;
    uint64_t rev_sets, rev_bad_mode, rev_steps, rev_clips;
    uint64_t midi_bytes, midi_overruns, midi_msgs, midi_note_ons, midi_note_offs, midi_voices, midi_freed;
    uint64_t midi_progs, midi_prog_fail, midi_no_prog, midi_no_split, midi_bends, midi_cc[128];
    uint64_t midi_unsupported;  /* fields and messages the game does not use (LFO, key / velocity follow, crossfade, ...) */
    uint64_t midi_other;        /* system messages (f9 / fd: SE messages in a MIDI stream, not reproduced) */
} Ps2Hsyn;

/* sceHSyn_Init: no bank, port volumes 0x100, no voice. */
void ps2_hsyn_init(Ps2Hsyn* h, const uint8_t* iop, uint32_t iop_size, const uint8_t* spu, uint32_t spu_size);
/* sceHSyn_Load(ctx, port, bd, hd, 0) */
void ps2_hsyn_load(Ps2Hsyn* h, uint32_t port, uint32_t bd, uint32_t hd);
/* sceHSyn_SetVolume(ctx, port, vol): sounding voices of the port follow */
void ps2_hsyn_set_volume(Ps2Hsyn* h, uint32_t port, uint16_t vol);
/* A record "fe 01 id message" appended to the input stream of an SE port
 * (MODSESQ sendChMsg, MODSEIN export 8). 0, or -1 when it does not fit
 * (n + 0xe bytes over the stream size, the rule of MODSESQ ⚠ for MODSEIN). */
int ps2_hsyn_put(Ps2Hsyn* h, uint32_t port, uint32_t id, const uint8_t* msg, uint32_t n);
/* sceHSyn_ATick at output frame `frame`: renders up to it, then reads and
 * empties the SE streams. Returns 1 if a voice sounds. */
int ps2_hsyn_tick(Ps2Hsyn* h, uint64_t frame);
/* sceHSyn_SEAllNoteOff(ctx, port): key-off of the port's voices;
 * sceHSyn_AllSoundOff(ctx, port): the port's voices stop at once. */
void ps2_hsyn_note_off_all(Ps2Hsyn* h, uint32_t port, uint64_t frame);
void ps2_hsyn_sound_off(Ps2Hsyn* h, uint32_t port, uint64_t frame);
/* Adds frames [end - n, end) to lr (stereo, n frames), core c scaled by
 * gain[2 * c + side] (Q15, the core's master volume). */
void ps2_hsyn_mix(Ps2Hsyn* h, uint64_t end, int16_t* lr, uint32_t n, const int32_t* gain);
/* FR : seconde sortie (haut-parleur de la manette) : voix choisies a leur depart (DEC-215). */
/* DEC-215: a second output, mono, of chosen voices (the normal one is not
 * changed). pick: called at each note-on of an SE port, returns the tag of
 * the voice (0: not chosen); it may call ps2_hsyn_aux_tag. out: the sound of
 * each ps2_hsyn_mix, the same frames. NULL: none. */
typedef struct Ps2HsynAux {
    void* user;
    int (*pick)(void* user, struct Ps2Hsyn* h, uint32_t port, uint32_t d1);
    void (*out)(void* user, const int16_t* mono, uint32_t n);
} Ps2HsynAux;
void ps2_hsyn_aux(const Ps2HsynAux* a);
/* the sounding voices of a port (-1: all) whose tag is `was` and for which
 * want(d1) is not 0 (NULL: all) get the tag `tag` */
void ps2_hsyn_aux_tag(struct Ps2Hsyn* h, int port, int was, int tag, int (*want)(uint32_t d1));
/* Renders the voices up to output frame `frame` (nothing if already there). */
void ps2_hsyn_render_to(Ps2Hsyn* h, uint64_t frame);
/* SPU2 ADPCM block (16 bytes) -> 28 samples; old / older: filter history */
void ps2_hsyn_adpcm(const uint8_t* blk, int16_t* out, int32_t* old, int32_t* older);
/* MODHSYN 0x52b0 / 0x5500: pitch register of a Setb note from the sample
 * rate (mod = the note's 14-bit value: used as the pitch when not 0) */
uint16_t ps2_hsyn_pitch(uint32_t rate, uint32_t mod);
uint32_t ps2_hsyn_voices(const Ps2Hsyn* h);
/* MODMIDI sendChMsg: raw MIDI bytes appended to the MIDI port's input stream,
 * read at the next tick. 0, or -1 when they do not fit. */
int ps2_hsyn_midi_put(Ps2Hsyn* h, const uint8_t* b, uint32_t n);
/* LIBSD sceSdNote2Pitch (0x3050): pitch register of `note` + `fine` / 128
 * for a sample recorded at center_note + center_fine / 128 (0x1000 = same) */
uint16_t ps2_hsyn_note2pitch(uint32_t center_note, uint32_t center_fine, uint32_t note, int32_t fine);
/* sceSdSetEffectAttr(core, {mode, depth_L, depth_R}) at output frame `frame`
 * (rendering first goes up to it). mode bit 0x100 clears the work area
 * (sceSdClearEffectWorkArea); a mode >= 10 is refused as by LIBSD (-100,
 * nothing changes). Returns 0 or -100. Delay / feedback of modes 7-8 are not
 * reproduced (the game uses mode 3). */
int ps2_hsyn_set_reverb(Ps2Hsyn* h, uint32_t core, uint32_t mode, uint16_t depth_l, uint16_t depth_r, uint64_t frame);
/* sceHSyn_SetOutputMode (MODHSYN export 18, 0x2044): mode 0 = mono (every
 * voice started afterwards is centred: both sides 0x80, phase normal, in the
 * SE and MIDI pan paths, 0x4b14), 1 = stereo; returns 0, or -1 for another
 * mode (nothing changes). Voices already sounding keep their pan, as in the
 * module (the flag is read only when a pan is computed). */
int ps2_hsyn_set_output_mode(Ps2Hsyn* h, uint32_t mode);
/* LIBSD's tables (data 0x4158, 0x4180): work size in units of 8 bytes and the
 * 32 registers of mode m; NULL / 0 for m >= 10. */
uint32_t ps2_hsyn_rev_size(uint32_t mode);
const uint16_t* ps2_hsyn_rev_preset(uint32_t mode);

#ifdef __cplusplus
}
#endif
#endif
