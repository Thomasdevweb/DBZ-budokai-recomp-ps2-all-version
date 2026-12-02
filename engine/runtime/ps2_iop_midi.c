/* FR : Séquenceur MIDI (MODMIDI) réécrit en C. */
/* Native MODMIDI, Sony's MIDI sequencer (MODMIDI.IRX "Midi_Sequencer_Module",
 * PsIImodmidi 2400), MIDI path only, as AMSOUND uses it (DEC-054). The module
 * is never loaded or executed: its rules come from static analysis (no
 * symbols; exports named by AMSOUND's import stubs) and are rewritten here in C
 * over the state of ps2_iop_am.h. Addresses in comments are MODMIDI .text
 * offsets. docs/technical/MODMIDI_ANALYSIS.md describes the format and rules.
 *
 * Not reproduced: the "Song" part (exports 7-13, flag 0x100), which AMSOUND
 * does not import, and the four callbacks of the environment (message filter,
 * meta, SysEx, loop: env +0x34/+0x3c/+0x44/+0x4c), which AMSOUND always sets
 * to 0. AMSOUND has one sequence (id 0) and one output stream. */
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop.h"

#include <string.h>

typedef struct Ps2AmMidi Env;

#define MIDI_STREAM_SIZE 0x408u /* amMidiInitModuleContext: size word of the output stream */
#define MIDI_STREAMS 1u         /* entries of AMSOUND's stream table (gp - 0x7fa8) */
#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_AM_SID, fno, what); }

static uint8_t rd8(Ps2Iop* p, uint32_t a) { return *ps2_iop_mem(p, a, 1); }
static uint16_t rd16(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 2);
    return (uint16_t)(b[0] | b[1] << 8);
}
static uint32_t rd32(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* 0x2314 (and the same test in Load, PlaySwitch): entry 2 * id + 1 of a table
 * of 2 entries, compared unsigned (an id of 0x80000000 wraps to entry 1) */
static Env* env_of(Ps2IopAm* a, uint32_t id) { return 2u * id + 1u < 2u ? &a->midi : NULL; }

/* 0x958: MIDI steps of the tick remainder; both divisions trap on 0 */
static void calc_step(Ps2Iop* p, uint32_t fno, Env* e) {
    if (!e->div) fault(p, fno, "MODMIDI: 0 steps per quarter note (division trap in the module)");
    uint32_t t = (e->tempo << 7) / e->div;
    if (!e->rel) fault(p, fno, "MODMIDI: relative tempo 0 (division trap in the module)");
    e->incr = (t << 8) / e->rel;
}

/* 0x994: variable-length value (7 bits per byte, high bit = more) */
static uint32_t varlen(Ps2Iop* p, Env* e) {
    uint32_t v = 0, b;
    do { b = rd8(p, e->rd++); v = (v << 7) + (b & 0x7f); } while (b & 0x80);
    return v;
}

/* 0x9c8: the delta after an event, unless the last data byte had bit 7 */
static void next_delta(Ps2Iop* p, Env* e) {
    if (e->nodelta) { e->nodelta = 0; return; }
    e->at += varlen(p, e);
}

/* 0x19a4: back to the first event; channel state unknown, volumes 0x7f */
static void rewind_env(Ps2Iop* p, uint32_t fno, Env* e) {
    e->now = 0;
    e->at = e->frac = e->incr = 0;
    e->running = e->nodelta = 0;
    e->nrpn_val = e->nrpn_msb = 0xff;
    e->rd = e->start;
    for (int c = 0; c < 16; ++c) {
        e->vol[c] = 0x7f;
        memset(&e->ch[c], 0xff, sizeof e->ch[c]);
    }
    calc_step(p, fno, e);
    next_delta(p, e);
}

/* 0xdb4 (sendChMsg): bytes 1 and 2 lose bit 7; the channel is marked used,
 * then the n bytes go to each stream of the channel's mask (none for
 * SetLocation, out == 0). A message that does not fit is dropped. */
static void send(Ps2IopAm* a, Env* e, int out, uint32_t msg, uint32_t n) {
    msg &= 0x7f7fffu;
    uint32_t ch = msg & 0xf;
    e->used |= (uint16_t)(1u << ch);
    if (!out) return;
    for (uint32_t i = 0; i < 16; ++i) {
        if (!(e->chmask[ch] >> i & 1) || i >= MIDI_STREAMS) continue; /* 0xbf4: no such stream */
        struct Ps2AmMidiOut* o = &a->midi_out;
        if (o->pos + n + 8 > MIDI_STREAM_SIZE) { ++o->overruns; continue; } /* "sendChMsg Buffer OverRun" */
        o->pos += n;
        ++o->msgs;
        o->bytes += n;
        uint8_t* l = o->log[o->log_n++ % 16];
        l[0] = (uint8_t)n;
        for (uint32_t k = 0; k < 3; ++k) l[1 + k] = (uint8_t)(k < n ? msg >> (8 * k) : 0);
        ps2_hsyn_midi_put(&a->hsyn, l + 1, n); /* the stream is the input of HSYN port 15 (DEC-071) */
    }
}

/* 0xf40: volume of a channel as sent (controller 7) */
static uint32_t vol_of(const Env* e, uint32_t c) {
    uint32_t v = (uint32_t)e->vol[c] * e->vol2[c] * e->master >> 14;
    return v >= 0x80 ? 0x7f : v;
}
/* 0x1cf0: controller 7 of a channel, only while the sequence plays */
static void send_vol(Ps2IopAm* a, Env* e, uint32_t c) {
    if (e->flags & 2) send(a, e, 1, 0xb0u | c | 7u << 8 | vol_of(e, c) << 16, 3);
}

/* 0x14cc: sustain off then all notes off on each used channel */
static void notes_off(Ps2IopAm* a, Env* e, int out) {
    for (uint32_t c = 0; c < 16; ++c) {
        if (!(e->used >> c & 1)) continue;
        send(a, e, out, 0xb0u | c | 0x40u << 8, 3);
        send(a, e, out, 0xb0u | c | 0x7bu << 8, 3);
    }
    e->used = 0;
}

/* 0x1630: the known state of the 16 channels, before a sequence plays */
static void resend(Ps2IopAm* a, Env* e) {
    for (uint32_t c = 0; c < 16; ++c) {
        struct Ps2AmMidiCh* s = &e->ch[c];
        if (!(s->bank & 0x80)) send(a, e, 1, 0xb0u | c | 0x00u << 8 | (uint32_t)s->bank << 16, 3);
        if (!(s->prog & 0x80)) send(a, e, 1, 0xc0u | c | (uint32_t)s->prog << 8, 2);
        if (!(s->mod & 0x80)) send(a, e, 1, 0xb0u | c | 0x01u << 8 | (uint32_t)s->mod << 16, 3);
        if (!(s->breath & 0x80)) send(a, e, 1, 0xb0u | c | 0x02u << 8 | (uint32_t)s->breath << 16, 3);
        if (!(s->porta & 0x80)) send(a, e, 1, 0xb0u | c | 0x05u << 8 | (uint32_t)s->porta << 16, 3);
        if (!(s->vol & 0x80)) { e->vol[c] = s->vol; send_vol(a, e, c); }
        if (!(s->pan & 0x80)) send(a, e, 1, 0xb0u | c | 0x0au << 8 | (uint32_t)s->pan << 16, 3);
        if (!(s->expr & 0x80)) send(a, e, 1, 0xb0u | c | 0x0bu << 8 | (uint32_t)s->expr << 16, 3);
        if (!(s->sustain & 0x80)) send(a, e, 1, 0xb0u | c | 0x40u << 8 | (uint32_t)s->sustain << 16, 3);
        if (!(s->porta_sw & 0x80)) send(a, e, 1, 0xb0u | c | 0x41u << 8 | (uint32_t)s->porta_sw << 16, 3);
        if (!(s->pitch & 0x8080)) send(a, e, 1, 0xe0u | c | (uint32_t)s->pitch << 8, 3);
    }
}

/* 0x630: loop entry of an id (byte compare), NULL if none */
static struct Ps2AmMidiLoop* loop_find(Env* e, uint32_t id) {
    for (int i = 0; i < 8; ++i)
        if (e->loop[i].id == (uint8_t)id) return &e->loop[i];
    return NULL;
}

/* 0x664: NRPN loops. 0x63 chooses the role (0 start, 1 end); 0x06 at a start
 * records the position under its id; 0x26 at an end jumps back to the start
 * of its id, count times (count from the first pass; 0 = for ever). Jumps only
 * while playing (not within SetLocation). */
static void nrpn(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, Env* e, uint32_t ctl, uint32_t val, int out) {
    if (ctl == 0x63) { e->nrpn_msb = (uint8_t)val; e->nrpn_val = 0xff; return; }
    if (ctl == 0x06) {
        e->nrpn_val = (uint8_t)val;
        if (e->nrpn_msb != 0) return;
        struct Ps2AmMidiLoop* l = loop_find(e, val);
        if (!l) {
            l = loop_find(e, 0xff);
            if (!l) fault(p, fno, "MODMIDI: ninth loop start (written past the module's loop table)");
        } /* an id already started is overwritten ("loop start duplext", verbose only) */
        l->id = (uint8_t)val;
        l->count = 0xff;
        l->running = e->running;
        l->nodelta = e->nodelta;
        l->at = e->at;
        l->rd = e->rd;
        return;
    }
    if (ctl != 0x26) return; /* 0x62: nothing */
    if (e->nrpn_msb != 1 || e->nrpn_val == 0xff || (e->flags & 8) || !out) return;
    struct Ps2AmMidiLoop* l = loop_find(e, e->nrpn_val);
    if (!l) return; /* "not found loop start" (verbose only) */
    if (l->count == 0xff) l->count = (uint8_t)val;
    if (val && !l->count) { l->count = 0xff; return; } /* done: go on */
    e->rd = l->rd;
    e->now = e->at = l->at;
    e->nodelta = l->nodelta;
    e->running = l->running;
    if (val) --l->count;
    ++a->midi_loops;
}

/* 0xa64: meta event (type already read). 0x2f ends the sequence; 0x51 sets
 * the tempo (length 3, else the sequence ends); the others are skipped. */
static int meta(Ps2Iop* p, uint32_t fno, Env* e, uint32_t type) {
    uint32_t len = varlen(p, e);
    if (type == 0x2f) { e->flags |= 4; return 0; }
    if (type == 0x51) {
        if (len != 3) return 0; /* "parseMetaEvent tempo length error" */
        e->tempo = (uint32_t)rd8(p, e->rd) << 16 | (uint32_t)rd8(p, e->rd + 1) << 8 | rd8(p, e->rd + 2);
        e->rd += 3;
        calc_step(p, fno, e);
        return 1;
    }
    e->rd += len;
    return 1;
}

/* 0xc1c: SysEx. The length is read after the byte taken as the first data
 * byte; f0 and the data go to each stream of the SysEx mask. */
static void sysex(Ps2Iop* p, Ps2IopAm* a, Env* e, int out) {
    uint32_t len = varlen(p, e);
    if (out)
        for (uint32_t i = 0; i < 16; ++i) {
            if (!(e->sysmask >> i & 1) || i >= MIDI_STREAMS) continue;
            struct Ps2AmMidiOut* o = &a->midi_out;
            if (o->pos + len + 9 > MIDI_STREAM_SIZE) { ++o->overruns; continue; } /* "paesExcEvent Buffer OverRun" */
            o->pos += 1 + len;
            o->bytes += 1 + len;
            ++o->sysex;
        }
    e->rd += len;
}

/* 0xf88: the events that are due. 1: waiting; 0: the sequence is over (meta
 * 2f, tempo length error, running status missing, status f1-fe). */
static int parse(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, Env* e, int out) {
    if (e->now < e->at) return 1;
    for (uint32_t guard = 0;; ++guard) {
        if (guard >= (1u << 24)) fault(p, fno, "MODMIDI: endless loop of events within one step");
        uint32_t st = rd8(p, e->rd++), d1;
        if (st & 0x80) d1 = rd8(p, e->rd++);
        else {
            if (!e->running) return 0; /* "playEnv running status error" */
            d1 = st;
            st = e->running;
        }
        if (st < 0xf0) {
            uint32_t msg = st | d1 << 8, d2 = 0, n = 2, c = st & 0xf;
            e->running = (uint8_t)st;
            switch (st & 0xf0) {
            case 0x80: case 0xd0:
                break;
            case 0xc0:
                e->ch[c].prog = (uint8_t)(d1 & 0x7f);
                break;
            case 0x90: case 0xe0:
                d2 = rd8(p, e->rd++);
                msg |= d2 << 16;
                n = 3;
                if (st >= 0xe0) e->ch[c].pitch = (uint16_t)(msg >> 8);
                break;
            case 0xa0:
                if (e->table) { /* two message bytes from the table, the third from d1 */
                    uint32_t i = 2u * ((d1 & 0xf0) | c);
                    if (i < rd16(p, e->table + 2)) {
                        msg = rd8(p, e->table + 4 + i) | (uint32_t)rd8(p, e->table + 5 + i) << 8 | ((d1 & 0xf) << 3 | 7u) << 16;
                        n = 3;
                    } else n = 0;
                } else {
                    d2 = rd8(p, e->rd++);
                    msg |= d2 << 16;
                    n = 3;
                }
                break;
            default: /* 0xb0 */
                d2 = rd8(p, e->rd++);
                msg |= d2 << 16;
                n = 3;
                switch (d1) { /* jump table 0x36a8 (d1 < 0x64) */
                case 0x00: e->ch[c].bank = (uint8_t)(d2 & 0x7f); break;
                case 0x01: e->ch[c].mod = (uint8_t)(d2 & 0x7f); break;
                case 0x02: e->ch[c].breath = (uint8_t)(d2 & 0x7f); break;
                case 0x05: e->ch[c].porta = (uint8_t)(d2 & 0x7f); break;
                case 0x07:
                    e->vol[c] = e->ch[c].vol = (uint8_t)(d2 & 0x7f);
                    d2 = (d2 & 0x80) | vol_of(e, c);
                    msg = (msg & 0xffff) | d2 << 16;
                    break;
                case 0x0a: e->ch[c].pan = (uint8_t)(d2 & 0x7f); break;
                case 0x0b: e->ch[c].expr = (uint8_t)(d2 & 0x7f); break;
                case 0x20: e->chmask[c] = (uint16_t)(1u << (d2 & 0xf)); break;
                case 0x40: e->ch[c].sustain = (uint8_t)(d2 & 0x7f); break;
                case 0x41: e->ch[c].porta_sw = (uint8_t)(d2 & 0x7f); break;
                case 0x06: case 0x26: case 0x62: case 0x63: nrpn(p, a, fno, e, d1, d2 & 0x7f, out); break;
                default: break;
                }
                break;
            }
            if (n) send(a, e, out, msg, n);
            e->nodelta = (uint8_t)((d1 | d2) & 0x80);
        } else {
            e->nodelta = 0;
            if (st == 0xff) {
                if (!meta(p, fno, e, d1)) return 0;
            } else if (st == 0xf0) {
                sysex(p, a, e, out);
            } else if (st == 0xf7) { /* 0xa20: skipped */
                --e->rd;
                e->rd += varlen(p, e);
            } else {
                return 0; /* "playEnv unknown status" */
            }
        }
        next_delta(p, e);
        if (e->now < e->at) return 1;
    }
}

/* sceMidi_Init (0x140): every channel and SysEx to stream 0, then Load of
 * each sequence (no data yet: only its reset), streams emptied */
void ps2_midi_init(Ps2IopAm* a, uint32_t step) {
    a->midi_step = step << 7;
    Env* e = &a->midi;
    for (int c = 0; c < 16; ++c) e->chmask[c] = 1;
    e->sysmask = 1;
    a->midi_data = 0; /* amMidiInitModuleContext */
    ps2_midi_load(NULL, a, 0);
    a->midi_out.pos = 0;
}

/* 0x370 comparison: the bytes of each header word, last first, spell the tags */
static int chunk_is(Ps2Iop* p, uint32_t at, uint32_t id) { return rd32(p, at) == TAG('S', 'C', 'E', 'I') && rd32(p, at + 4) == id; }

/* sceMidi_Load (0x3a8): reset, then the chunks of the data (Midi required) */
int32_t ps2_midi_load(Ps2Iop* p, Ps2IopAm* a, uint32_t id) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    e->block = -1;
    e->now = 0;
    e->flags = 0;
    e->sequ = e->midi = e->song = 0;
    e->used = 0;
    memset(e->vol2, 0x80, sizeof e->vol2);
    e->master = 0x80;
    uint32_t data = a->midi_data;
    if (!data) return -1;
    if (!chunk_is(p, data, TAG('V', 'e', 'r', 's'))) return -1;
    uint32_t sequ = data + rd32(p, data + 8);
    if (!chunk_is(p, sequ, TAG('S', 'e', 'q', 'u'))) return -1;
    uint32_t off = rd32(p, sequ + 0x10), song = 0;
    if (off != 0xffffffffu) {
        song = data + off;
        if (!chunk_is(p, song, TAG('S', 'o', 'n', 'g'))) song = 0;
    }
    off = rd32(p, sequ + 0x14);
    if (off == 0xffffffffu) return -1;
    uint32_t midi = data + off;
    if (!chunk_is(p, midi, TAG('M', 'i', 'd', 'i'))) return -1;
    e->sequ = sequ; e->midi = midi; e->song = song;
    e->flags = 1;
    return 0;
}

/* sceMidi_MidiPlaySwitch (0x18d4): 1 plays (the channels' state first), 0
 * stops (notes off on the used channels) */
int32_t ps2_midi_play_switch(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t mode) {
    (void)p; (void)fno;
    Env* e = env_of(a, id);
    if (!e) return -1;
    if (mode == 0) {
        if (e->flags & 2) { notes_off(a, e, 1); e->flags &= ~2u; }
        return 0;
    }
    if (mode != 1) return 0;
    if ((e->flags & 5) != 1 || e->block == -1) return -1;
    resend(a, e);
    e->flags |= 2;
    return 0;
}

/* sceMidi_SelectMidi (0x1a5c): block of the Midi chunk, from its start */
int32_t ps2_midi_select(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t block) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    if (e->flags & 2) ps2_midi_play_switch(p, a, fno, id, 0);
    e->flags &= ~6u;
    e->block = -1;
    if (!(e->flags & 1) || rd32(p, e->midi + 0xc) < block) return -1;
    uint32_t bp = e->midi + rd32(p, e->midi + 0x10 + 4u * block); /* no test of -1 in the module */
    e->table = bp + 6;
    if (!(rd16(p, bp + 6) == 1 && rd16(p, bp + 8) != 0 && rd32(p, bp) >= 0xc)) e->table = 0;
    for (int i = 0; i < 8; ++i) e->loop[i].id = e->loop[i].count = 0xff;
    e->start = bp + rd32(p, bp);
    e->tempo = 500000;
    e->rel = 0x100;
    e->div = rd16(p, bp + 4);
    rewind_env(p, fno, e);
    e->block = (int32_t)block;
    return 0;
}

/* sceMidi_MidiSetLocation (0x1c00): runs the events up to time t without
 * sending them (the channels' state follows) */
int32_t ps2_midi_set_location(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t t) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    if (t < e->now) rewind_env(p, fno, e);
    while (e->now < t) {
        if (e->flags & 4) return -1;
        if (e->at < t) {
            e->now = e->at;
            if (!parse(p, a, fno, e, 0)) break;
        } else {
            e->now = t;
        }
    }
    return e->now == t ? 0 : -1;
}

/* sceMidi_MidiVolumeChange (0x1e64): volume of a channel, or of all (0xff) */
int32_t ps2_midi_volume_change(Ps2IopAm* a, uint32_t id, uint32_t ch, uint32_t vol) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    uint8_t v = (vol & 0x80) ? 0x7f : (uint8_t)vol;
    ch &= 0xff;
    if (ch < 16) { e->vol[ch] = e->ch[ch].vol = v; send_vol(a, e, ch); return 0; }
    if (ch != 0xff) return -1;
    for (uint32_t c = 0; c < 16; ++c) { e->vol[c] = e->ch[c].vol = v; send_vol(a, e, c); }
    return 0;
}

/* export 17 (0x1d74): second volume of a channel, or the sequence's (0xff) */
int32_t ps2_midi_volume2(Ps2IopAm* a, uint32_t id, uint32_t ch, uint32_t vol) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    ch &= 0xff;
    if (ch < 16) { e->vol2[ch] = (uint8_t)vol; send_vol(a, e, ch); return 0; }
    if (ch != 0xff) return -1;
    e->master = (uint8_t)vol;
    for (uint32_t c = 0; c < 16; ++c) send_vol(a, e, c);
    return 0;
}

/* sceMidi_MidiSetAbsoluteTempo (0x1f78) and exports 20-24 */
int32_t ps2_midi_set_abs_tempo(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t bpm) {
    Env* e = env_of(a, id);
    if (!e) return -1;
    if (!(bpm & 0xff)) fault(p, fno, "MODMIDI: tempo of 0 BPM (division trap in the module)");
    e->tempo = 60000000u / (bpm & 0xff);
    calc_step(p, fno, e);
    return 0;
}
int32_t ps2_midi_get_abs_tempo(Ps2IopAm* a, uint32_t id) { /* export 20 */
    Env* e = env_of(a, id);
    if (!e || e->block == -1 || !e->tempo) return 0;
    uint32_t b = 60000000u / e->tempo;
    return b < 20 ? 20 : b >= 0x100 ? 0xff : (int32_t)b;
}
int32_t ps2_midi_set_rel_tempo(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t f) { /* export 21 */
    Env* e = env_of(a, id);
    if (!e) return -1;
    e->rel = f & 0xffff;
    calc_step(p, fno, e);
    return 0;
}
int32_t ps2_midi_get_rel_tempo(Ps2IopAm* a, uint32_t id) { /* export 22 */
    Env* e = env_of(a, id);
    return !e || e->block == -1 ? 0 : (int32_t)(e->rel & 0xffff);
}
int32_t ps2_midi_set_tempo(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t us) { /* export 23 */
    Env* e = env_of(a, id);
    if (!e) return -1;
    e->tempo = us;
    calc_step(p, fno, e);
    return 0;
}
int32_t ps2_midi_get_tempo(Ps2IopAm* a, uint32_t id) { /* export 24 */
    Env* e = env_of(a, id);
    return !e || e->block == -1 ? 0 : (int32_t)e->tempo;
}

/* sceMidi_ATick (0x560 -> 0x1580 for a sequence that plays) */
int ps2_midi_tick(Ps2Iop* p, Ps2IopAm* a) {
    Env* e = &a->midi;
    int playing = 0;
    if (e->flags & 2) {
        if (!e->incr) fault(p, 0x13, "MODMIDI: MIDI step of 0 at the tick (endless loop in the module)");
        uint32_t frac = e->frac + a->midi_step;
        for (;;) {
            if (!parse(p, a, 0, e, 1)) {
                e->flags &= ~2u;
                notes_off(a, e, 1);
                frac = 0;
                ++a->midi_ends;
                break;
            }
            if (frac < e->incr) break;
            frac -= e->incr;
            ++e->now;
        }
        e->frac = frac;
        playing = (e->flags & 2) != 0;
    }
    a->midi_out.pos = 0; /* emptied by MODHSYN's tick, which follows (ps2_hsyn_tick) */
    return playing;
}
