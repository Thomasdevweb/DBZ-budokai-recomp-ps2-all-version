/* FR : Séquenceur d'effets sonores (MODSESQ) réécrit en C. */
/* Native MODSESQ, Sony's SE sequencer (MODSESQ.IRX "SE_Sequencer_Module",
 * PsIImodsesq 2420), as AMSOUND uses it (DEC-052). The module is never loaded
 * or executed: its behaviour was established by static analysis of the module
 * (no symbols; exports 4-13 named by AMSOUND's import stubs) and is
 * reimplemented here in C over the state of ps2_iop_am.h. Addresses in comments
 * are MODSESQ .text offsets. docs/technical/AMSOUND_PHASE5.md (milestone 5.37)
 * describes the data format and the rules. */
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop.h"

#include <string.h>

typedef struct Ps2AmSesq Env;
typedef struct Ps2AmSesqSlot Slot;

#define SESQ_STREAM_SIZE 0x408u /* amSesqInitModuleContext: size word of each output stream */
#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_AM_SID, fno, what); }

static uint8_t rd8(Ps2Iop* p, uint32_t a) { return *ps2_iop_mem(p, a, 1); }
static uint32_t rd32(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static uint16_t rd16(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 2);
    return (uint16_t)(b[0] | b[1] << 8);
}

/* slot reset of Load, Unselect, PlaySwitch and the end of a sequence */
static void slot_free(Slot* s) {
    memset(s, 0, sizeof *s);
    s->set = s->seq = 0xff;
    memset(s->vol, 0x7f, 4);
    memset(s->pan, 0x40, 4);
    for (int i = 0; i < 4; ++i) s->ts[i] = 1000;
    s->id = 0xffffffffu;
}

static void block_reset(Env* e) {
    e->sequ = e->sesq = e->sesg = 0;
    e->bvol = e->bvol2 = 0x7f;
    e->bpan = e->bpan2 = 0x40;
    e->bts = e->bts2 = 1000;
    e->mask = e->play = 0;
    for (int i = 0; i < 32; ++i) slot_free(&e->slot[i]);
}

/* sceSESq_Init (0x160) through amSesqSetup: every group gets output port 0xff,
 * its 32 port pairs 0xff and free slots; amSesqSetup clears AMSOUND's handles. */
void ps2_sesq_init(Ps2IopAm* a) {
    for (int g = 0; g < PS2_AM_SESQ_GROUPS; ++g) {
        Env* e = &a->sesq[g];
        e->def_port = 0xff;
        memset(e->pset, 0xff, sizeof e->pset);
        memset(e->port, 0xff, sizeof e->port);
        block_reset(e);
        for (int i = 0; i < 16; ++i) e->sqid[i] = -1;
        e->count = 0;
    }
    for (int i = 0; i < PS2_AM_SESQ_OUTS; ++i) a->sesq_out[i].pos = 0;
    a->sesq_last_slot = 0x1f; /* .data initial value */
}

/* 0x370: chunk header {w0, w1}: the bytes of each word, last first, spell the tags */
static int chunk_is(Ps2Iop* p, uint32_t at, uint32_t id) { return rd32(p, at) == TAG('S', 'C', 'E', 'I') && rd32(p, at + 4) == id; }

/* sceSESq_Load (0x480). AMSOUND keeps env +0xc and the port pairs across the
 * call (amSesqSetSq saves and restores them), so they are not reset here. */
int32_t ps2_sesq_load(Ps2Iop* p, Ps2IopAm* a, uint32_t grp) {
    Env* e = &a->sesq[grp];
    uint32_t data = e->data;
    if (!data) return -1;
    e->volume = 0x7f;
    e->panpot = 0x40;
    e->timescale = 1000;
    e->flags = 0;
    block_reset(e);
    if (!chunk_is(p, data, TAG('V', 'e', 'r', 's'))) return -1;
    uint32_t sequ = data + rd32(p, data + 8);
    if (!sequ || !chunk_is(p, sequ, TAG('S', 'e', 'q', 'u'))) return -1;
    uint32_t off = rd32(p, sequ + 0x18);
    if (off == 0xffffffffu) return -1;
    uint32_t sesq = data + off;
    if (!sesq || !chunk_is(p, sesq, TAG('S', 'e', 's', 'q'))) return -1;
    uint32_t sesg = 0;
    off = rd32(p, sequ + 0x1c);
    if (off != 0xffffffffu) {
        sesg = data + off;
        if (sesg && !chunk_is(p, sesg, TAG('S', 'e', 's', 'g'))) sesg = 0;
    }
    e->sequ = sequ; e->sesq = sesq; e->sesg = sesg;
    e->bvol = e->bvol2 = rd8(p, sesq + 0x14);
    e->bpan = e->bpan2 = rd8(p, sesq + 0x15);
    e->bts = e->bts2 = rd16(p, sesq + 0x16);
    e->flags = 1;
    return 0;
}

/* 0x800: steps of the slot's clock; a tick adds PS2_AM_SESQ_TICK to the remainder */
static void slot_tempo(Ps2Iop* p, uint32_t fno, Env* e, Slot* s) {
    uint32_t t = (uint32_t)s->ts[0] * s->ts[1] / 1000u;
    t = t * s->ts[2] / 1000u;
    t = t * s->ts[3] / 1000u;
    t = t * e->bts / 1000u;
    t = t * e->timescale / 1000u;
    if (!t) fault(p, fno, "MODSESQ: time scale 0 (division trap in the module)");
    s->incr = 128000000u / t;
}

/* 0x8c8: variable-length delta (7 bits per byte, high bit = more) added to at */
static void slot_delta(Ps2Iop* p, Slot* s) {
    uint32_t v = 0, b;
    do { b = rd8(p, s->rd++); v = (v << 7) + (b & 0x7f); } while (b & 0x80);
    s->at += v;
}

/* 0x1d64: back to the first message */
static void slot_rewind(Ps2Iop* p, uint32_t fno, Env* e, Slot* s) {
    s->rd = s->data;
    s->status = 0;
    s->now = 0;
    s->at = 0;
    s->incr = 0;
    s->vol[1] = s->vol[0]; s->vol[3] = s->vol[2];
    s->pan[1] = s->pan[0]; s->pan[3] = s->pan[2];
    s->ts[1] = s->ts[0];
    slot_tempo(p, fno, e, s);
    slot_delta(p, s);
}

/* sceSESq_SelectSeq (0x21f8): a free slot (round robin over 32, shared by the
 * groups), then sequence seq of set set in the Sesq chunk. */
int32_t ps2_sesq_select(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, uint8_t set, uint8_t seq) {
    Env* e = &a->sesq[grp];
    uint32_t k = a->sesq_last_slot + 1u, c = 0;
    for (; c < 32; ++c, ++k) {
        if (k >= 32) k = 0;
        if (!(e->mask >> k & 1)) { a->sesq_last_slot = k; break; }
    }
    if (c == 32) return -1;
    uint32_t q = e->sesq;
    if (!q || rd32(p, q + 0xc) < set) return -1;
    uint32_t setoff = rd32(p, q + 0x10 + rd32(p, q + 0x10) + 4u * set);
    if (setoff == 0xffffffffu) return -1;
    uint32_t st = q + setoff;
    if (rd32(p, st) < seq) return -1;
    uint32_t seqoff = rd32(p, st + 4 + rd32(p, st + 4) + 4u * seq);
    if (seqoff == 0xffffffffu) return -1;
    uint32_t sq = q + seqoff;
    Slot* s = &e->slot[k];
    e->mask |= 1u << k;
    slot_free(s);
    s->set = set; s->seq = seq;
    s->data = sq + rd32(p, sq);
    s->vol[2] = rd8(p, st + 8); s->pan[2] = rd8(p, st + 9); s->ts[2] = rd16(p, st + 0xa);
    s->vol[0] = rd8(p, sq + 4); s->pan[0] = rd8(p, sq + 5); s->ts[0] = rd16(p, sq + 6);
    s->handle = rd32(p, sq + 8);
    slot_rewind(p, fno, e, s);
    s->status = 1;
    if (!e->flags) e->flags = 1;
    ++a->sesq_selects;
    return (int32_t)k;
}

/* the slot test of exports 8-13: bit (slot & 31) of the mask, then the slot */
static Slot* slot_at(Ps2Iop* p, Env* e, uint32_t fno, int32_t slot) {
    if (!(e->mask >> ((uint32_t)slot & 31) & 1)) return NULL;
    if ((uint32_t)slot >= 32) fault(p, fno, "MODSESQ: slot past the table (undefined in the module)");
    return &e->slot[slot];
}

static void slot_release(Env* e, uint32_t k) {
    e->mask &= ~(1u << k);
    slot_free(&e->slot[k]);
    if (!e->mask && (e->flags & 1)) e->flags &= ~1u;
}

/* sceSESq_UnselectSeq (0x2490): refused while the slot plays */
int32_t ps2_sesq_unselect(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot) {
    Env* e = &a->sesq[grp];
    if (!slot_at(p, e, fno, slot) || (e->play >> slot & 1)) return -1;
    slot_release(e, (uint32_t)slot);
    return 0;
}

int32_t ps2_sesq_status(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot) {
    Slot* s = slot_at(p, &a->sesq[grp], fno, slot);
    return s ? (int32_t)s->status : -1;            /* sceSESq_SeqGetStatus (0x2664) */
}
int32_t ps2_sesq_in_play(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot) {
    Slot* s = slot_at(p, &a->sesq[grp], fno, slot);
    return s ? (int32_t)(s->status >> 1 & 1) : -1; /* sceSESq_SeqIsInPlay (0x26d8) */
}

/* 0x970: output port of a set: the group's port, unless the first pair is
 * used, then the port of the first pair of that set */
static uint32_t port_of(const Env* e, int32_t set) {
    if (e->port[0] == 0xff) return e->def_port;
    for (int i = 0; i < PS2_AM_SESQ_PORTS; ++i)
        if ((int32_t)e->pset[i] == set) return e->port[i];
    return e->def_port;
}

/* 0x9b8 (sendChMsg): fe 01, 4 id bytes, then the message, appended to the
 * stream of the port; dropped when it does not fit. */
static void send_rec(Ps2IopAm* a, uint32_t port, uint32_t id, const uint8_t* msg, uint32_t n) {
    struct Ps2AmSesqOut* o = &a->sesq_out[port];
    if (o->pos + n + 0xe > SESQ_STREAM_SIZE) { ++o->overruns; return; }
    o->last[0] = 0xfe; o->last[1] = 1;
    for (int i = 0; i < 4; ++i) o->last[2 + i] = (uint8_t)(id >> (8 * i));
    memcpy(o->last + 6, msg, n);
    o->last_len = (uint8_t)(6 + n);
    o->pos += n + 6;
    ++o->msgs;
    ps2_hsyn_put(&a->hsyn, port, id, msg, n); /* read by MODHSYN at the end of this tick */
    uint8_t* l = a->sesq_log[a->sesq_log_n++ % 8];
    l[0] = (uint8_t)port;
    l[1] = o->last_len;
    memcpy(l + 2, o->last, o->last_len);
}

/* 0xb8c: a message of slot k to the port of its set */
static void send_slot(Ps2IopAm* a, uint32_t g, uint32_t k, const uint8_t* msg, uint32_t n) {
    Env* e = &a->sesq[g];
    Slot* s = &e->slot[k];
    uint32_t port = port_of(e, (int8_t)s->set);
    if (port == 0xff || port >= PS2_AM_SESQ_OUTS) return;
    uint32_t id = s->id;
    if (id == 0xffffffffu) id = port | g << 8 | k << 16 | 0xf1000000u;
    send_rec(a, port, id, msg, n);
}

/* 0x1a50: c0 1f to the slot's port (end of a sequence without ff, stop) */
static void send_cut(Ps2IopAm* a, uint32_t g, uint32_t k) {
    static const uint8_t msg[2] = {0xc0, 0x1f};
    send_slot(a, g, k, msg, 2);
    ++a->sesq_cuts;
}

/* 0xc40, 0xcd4 */
static uint8_t velocity(const Env* e, const Slot* s, uint32_t v) {
    uint32_t x = v * e->volume * e->bvol2 / 16129u;
    x = x * s->vol[3] * s->vol[1] / 16129u;
    return (uint8_t)(x >= 0x80 ? 0x7f : x);
}
static uint8_t panpot(const Env* e, const Slot* s, uint32_t v) {
    int32_t x = (int8_t)v + (int8_t)e->panpot + (int8_t)e->bpan2 + (int8_t)s->pan[3] + (int8_t)s->pan[1] - 0x100;
    if (x >= 0x80) return 0x7f;
    if (x < -0x7f) return (uint8_t)-0x7f;
    return (uint8_t)x;
}

typedef struct Msg { uint8_t b[16]; uint32_t len; } Msg;

static void put(Ps2Iop* p, uint32_t fno, Msg* m, uint8_t v) {
    if (m->len >= sizeof m->b) fault(p, fno, "MODSESQ: message longer than the module's buffer (undefined in the module)");
    m->b[m->len++] = v;
}
static void copy(Ps2Iop* p, uint32_t fno, Slot* s, Msg* m, int n) {
    for (int i = 0; i < n; ++i) put(p, fno, m, rd8(p, s->rd++));
}
/* 0x90c: bytes up to the first one without bit 7, copied; their count */
static uint32_t copy_var(Ps2Iop* p, uint32_t fno, Slot* s, Msg* m) {
    uint32_t k = 0, b;
    do { b = rd8(p, s->rd++); put(p, fno, m, (uint8_t)b); ++k; } while (b & 0x80);
    return k;
}

/* 0xd2c: the messages that are due. 1: waiting for the next one; 0: the
 * sequence is over (ff, a byte without bit 7 or a status the module does not
 * know). */
static int parse(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t g, uint32_t k) {
    Env* e = &a->sesq[g];
    Slot* s = &e->slot[k];
    if (s->now < s->at) return 1;
    for (;;) {
        uint32_t st = rd8(p, s->rd++);
        if (!(st & 0x80)) return 0;
        Msg m = {{0}, 0};
        uint32_t n = 0, x;
        switch (st & 0xf0) {
        case 0x90: case 0xa0:
            put(p, fno, &m, (uint8_t)st);
            copy(p, fno, s, &m, 2);
            put(p, fno, &m, velocity(e, s, rd8(p, s->rd++)));
            put(p, fno, &m, panpot(e, s, 0x40));
            n = 7;
            break;
        case 0xb0:
            switch (rd8(p, s->rd + 2)) {
            case 0x00: case 0x01: case 0x0a: case 0x0c: case 0x0d:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); x = copy_var(p, fno, s, &m); copy(p, fno, s, &m, 1); n = x + 6; break;
            case 0x03: case 0x04: case 0x0e: case 0x0f:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); x = copy_var(p, fno, s, &m); copy(p, fno, s, &m, 2); n = x + 6; break;
            case 0x02:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); n = 4; break;
            case 0x05: case 0x20: case 0x21:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 4); n = 6; break;
            case 0x06:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); x = copy_var(p, fno, s, &m); x += copy_var(p, fno, s, &m); n = x + 4; break;
            case 0x07:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); x = copy_var(p, fno, s, &m);
                put(p, fno, &m, velocity(e, s, rd8(p, s->rd++))); n = x + 6; break;
            case 0x10: case 0x11:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 5); n = 6; break;
            case 0x12: case 0x22:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); x = copy_var(p, fno, s, &m); n = x + 4; break;
            default: /* "SE sequence parse: unknown status" (printed when verbose) */
                ++a->sesq_unknown;
                return 0;
            }
            break;
        case 0xc0:
            switch (x = rd8(p, s->rd)) {
            case 0x13: put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 5); n = 6; break;
            case 0x10: put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 7); n = 8; break;
            case 0x00: case 0x11: case 0x12: put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 4); n = 6; break;
            case 0x20: case 0x30: put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 3); n = 4; break;
            case 0x31:
                put(p, fno, &m, (uint8_t)st); copy(p, fno, s, &m, 1); x = copy_var(p, fno, s, &m); copy(p, fno, s, &m, 2); n = x + 4; break;
            case 0x7f: ++s->rd; break;
            case 0x1f: { /* to every selected slot of the group playing sequence b of set a */
                uint32_t sa = rd8(p, s->rd + 1), sb = rd8(p, s->rd + 2);
                s->rd += 3;
                uint32_t port = port_of(e, (int32_t)sa) & 0xff;
                if (port == 0xff || port >= PS2_AM_SESQ_OUTS) break;
                for (uint32_t i = 0; i < 32; ++i) {
                    if (!(e->mask >> i & 1) || (int8_t)e->slot[i].set != (int32_t)sa || (int8_t)e->slot[i].seq != (int32_t)sb) continue;
                    put(p, fno, &m, (uint8_t)st);   /* the module's write pointer moves on at each match */
                    put(p, fno, &m, 0x1f);
                    send_rec(a, port, port | g << 8 | i << 16 | 0xf1000000u, m.b, 2);
                }
                break;
            }
            default: break; /* nothing sent; the byte is read again as the delta */
            }
            break;
        case 0xf0:
            if (st == 0xff) { s->status |= 4; ++a->sesq_ends; return 0; }
            break;
        default: /* 0x8x, 0xdx, 0xex: "SE sequence parse: unknown status" */
            ++a->sesq_unknown;
            return 0;
        }
        if (n) send_slot(a, g, k, m.b, n);
        slot_delta(p, s);
        if (s->now < s->at) return 1;
    }
}

/* the common end of a slot (0x1af4 at the end of a sequence, 0x1fdc for a stop) */
static void slot_stop(Env* e, uint32_t k) {
    Slot* s = &e->slot[k];
    e->play &= ~(1u << k);
    s->status &= ~2u;
    if (!e->play) e->flags &= ~2u;
    if (s->status & 0x100) slot_release(e, k);
}

/* sceSESq_SeqPlaySwitch (0x1e24): mode (low byte) 1 play, 0 stop, 2 cut then
 * stop; bit 8 with 1: free the slot at the end. */
int32_t ps2_sesq_play_switch(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot, uint32_t mode) {
    Env* e = &a->sesq[grp];
    Slot* s = slot_at(p, e, fno, slot);
    if (!s) return -1;
    uint32_t k = (uint32_t)slot;
    switch (mode & 0xff) {
    case 1:
        if ((s->status & 3) != 1) return -1;
        if (s->status & 4) { slot_rewind(p, fno, e, s); s->status = 1; }
        s->status |= (mode & 0x100) ? 0x102u : 2u;
        e->play |= 1u << k;
        e->flags |= 2u;
        return 0;
    case 0:
        if (!(s->status & 2)) return 0;
        send_cut(a, grp, k);
        slot_stop(e, k);
        return 0;
    case 2:
        send_cut(a, grp, k);
        if (s->status & 2) slot_stop(e, k);
        return 0;
    default:
        return 0;
    }
}

/* sceSESq_ATick (0x770 -> 0x1af4 per group whose flags have bit 1) */
int ps2_sesq_tick(Ps2Iop* p, Ps2IopAm* a) {
    int playing = 0;
    for (uint32_t g = 0; g < PS2_AM_SESQ_GROUPS; ++g) {
        Env* e = &a->sesq[g];
        if (!(e->flags & 2) || !e->mask) continue;
        for (uint32_t k = 0; k < 32; ++k) {
            Slot* s = &e->slot[k];
            if (!(e->mask >> k & 1) || !(s->status & 2)) continue;
            uint32_t frac = s->frac + PS2_AM_SESQ_TICK;
            for (;;) {
                if (!parse(p, a, 0, g, k)) {
                    if (!(s->status & 4)) send_cut(a, g, k);
                    slot_stop(e, k);
                    frac = 0;
                    break;
                }
                if (frac < s->incr) break;
                frac -= s->incr;
                ++s->now;
            }
            s->frac = frac;
        }
        playing |= (e->flags & 2) != 0;
    }
    for (int i = 0; i < PS2_AM_SESQ_OUTS; ++i) a->sesq_out[i].pos = 0; /* MODHSYN's tick empties the streams (0x173c) */
    return playing;
}
