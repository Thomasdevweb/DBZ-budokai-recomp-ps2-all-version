/* FR : Pilote manettes PADMAN réécrit en natif. */
/* Native IOP side of PADMAN.IRX (DEC-024, DEC-025): see ps2_iop_pad.h and
 * docs/technical/PAD_PHASE5.md. Offsets in comments are those of the
 * module's .text, whose behaviour is reproduced; "+0x..." are offsets in a
 * slot's state, which lives in IOP memory with the module's layout (the EE
 * writes into it by DMA, and the frame sent to the EE is built in it). */
#include "runtime/ps2_iop_pad.h"
#include "runtime/ps2_iop.h"

#include <stdlib.h>
#include <string.h>

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_PAD_SID, fno, what); }

static uint32_t W(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static void SW(Ps2Iop* p, uint32_t a, uint32_t v) {
    uint8_t* b = ps2_iop_mem(p, a, 4);
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}
static uint32_t H(Ps2Iop* p, uint32_t a) { const uint8_t* b = ps2_iop_mem(p, a, 2); return (uint32_t)b[0] | (uint32_t)b[1] << 8; }
static void SH(Ps2Iop* p, uint32_t a, uint32_t v) { uint8_t* b = ps2_iop_mem(p, a, 2); b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static uint8_t B(Ps2Iop* p, uint32_t a) { return *ps2_iop_mem(p, a, 1); }
static void SB(Ps2Iop* p, uint32_t a, uint32_t v) { *ps2_iop_mem(p, a, 1) = (uint8_t)v; }

/* slot state offsets */
enum {
    O_ACTBUF = 0x80,  /* two 0x20-byte act-direct buffers written by the EE: counter, flag, -, 6 bytes */
    O_CONFIG = 0xc0,  /* 1: no configuration mode, 2: configuration mode (frame +0x64) */
    O_ID = 0xc1,      /* current ID byte (+0x65) */
    O_MODEL = 0xc2, O_NMODES = 0xc3, O_MODEOFF = 0xc4, O_NACT = 0xc5, O_NCOMB = 0xc6,
    O_FIRST = 0xc7,   /* first search since the port was opened */
    O_ACTDATA = 0xc8, /* 0x46 replies, 4 bytes per actuator */
    O_COMBDATA = 0xd8,/* 0x47 replies */
    O_MODETAB = 0xe8, /* 0x4c replies, one halfword per mode */
    O_PMASK = 0xf0,   /* 0x4f argument */
    O_PCAPS = 0xf4,   /* 0x41 reply */
    O_PATTR = 0xf8,   /* 0x40 values, 12 bytes */
    O_PRESS = 0x106,  /* pressure mode entered */
    O_TX = 0x108, O_RX = 0x128, O_RXC = 0x148, /* 32 bytes each */
    O_READY = 0x168,  /* button data ready (halfword) */
    O_MODE = 0x16a, O_LOCK = 0x16b, /* 0x44 arguments */
    O_ACTDIR = 0x16c, /* motor values, 6 bytes */
    O_NACTDIR = 0x174,
    O_ALIGN = 0x176,  /* 0x4d argument, 6 bytes */
    O_STATE = 0x17c, O_REQSTATE = 0x17e,
    O_COUNT = 0x180, O_EEADDR = 0x184, O_RETRY = 0x188,
    O_PORT = 0x1ac, O_SLOT = 0x1ae,
    O_ACTIVITY = 0x1b0, /* 1 poll, 2 search, 3 close, 4 set mode, 5 align, 6/7 pressure (frame +0x72) */
    O_REQUEST = 0x1b2,  /* activity asked by a command, started by the VBLANK loop */
    O_MTAP = 0x1b8,
};
enum { A_POLL = 1, A_FIND = 2, A_CLOSE = 3, A_SETMODE = 4, A_ALIGN = 5, A_PENTER = 6, A_PEXIT = 7 };
enum { W_NONE, W_FIND, W_SETMODE, W_ALIGN, W_PENTER };
enum { F_READID, F_ENTER, F_STATUS, F_DIGITAL, F_ACT, F_COMB, F_MODE, F_ALIGN, F_PCAPS, F_EXIT, F_READID2 };

#define TRIES 10

uint32_t ps2_iop_pad_slot_addr(const Ps2Iop* p, int port, int slot) {
    return p->pad->base + (uint32_t)port * PS2_PAD_PORT_SIZE + (uint32_t)slot * PS2_PAD_SLOT_SIZE;
}
static void check_ps(Ps2Iop* p, uint32_t cmd, uint32_t port, uint32_t slot) {
    if (port >= PS2_PAD_PORTS || slot >= PS2_PAD_SLOTS)
        fault(p, cmd, "PADMAN: port or slot out of range (the module does not check them)");
}

int ps2_iop_pad_start(Ps2Iop* p, const char* args, uint32_t nargs) {
    Ps2IopPad* d = calloc(1, sizeof *d);
    if (!d) fault(p, 0, "out of host memory");
    free(p->pad);
    p->pad = d;
    d->flag_8078 = 1;
    d->base = ps2_iop_static(p, PS2_PAD_PORTS * PS2_PAD_PORT_SIZE); /* module .bss: zero */
    memset(ps2_iop_mem(p, d->base, PS2_PAD_PORTS * PS2_PAD_PORT_SIZE), 0, PS2_PAD_PORTS * PS2_PAD_PORT_SIZE);
    ps2_ds2_reset(&d->ds2[0], 1);
    ps2_ds2_reset(&d->ds2[1], 0);
    d->last_vblank = p->k->vblank_count;
    (void)args; (void)nargs;
    return 1;
}

/* ---- one pad exchange (a SIO2 transfer in the module) ---------------------- */
/* Expected reply length for an ID (0x5b64): 3 + 2 x (low nibble), ID 0 taken as 0x41. */
static int len_of(uint8_t id) { return 3 + 2 * ((id ? id : 0x41) & 0xf); }
/* 0x594c: the high nibble of the ID must be a registered pad type
 * (0x6304..0x7200 register 0-7, 0xe and 0xf) */
static int valid_id(uint8_t id) { uint8_t t = id >> 4; return t <= 7 || t == 0xe || t == 0xf; }

/* Builds {0x01, cmd, 0x00, args} in +0x108, clears +0x128, exchanges `len`
 * bytes with the device of the slot and copies the reply into +0x128.
 * Returns 1 if something answered (status 0), 0 otherwise (status 1 ⚠: the
 * module sets 1 when SIO2 reports no reply, bit 13). */
static int xfer(Ps2Iop* p, uint32_t s, int port, int slot, int len, uint8_t cmd, const uint8_t* args, int nargs) {
    Ps2IopPad* d = p->pad;
    uint8_t* tx = ps2_iop_mem(p, s + O_TX, 32);
    uint8_t* rx = ps2_iop_mem(p, s + O_RX, 32);
    memset(tx, 0, 32);
    memset(rx, 0, 32);
    tx[0] = 0x01;
    tx[1] = cmd;
    for (int i = 0; i < nargs && 3 + i < 32; ++i) tx[3 + i] = args[i];
    uint8_t reply[PS2_DS2_MAX_REPLY];
    int r = slot == 0 ? ps2_ds2_transfer(&d->ds2[port], tx, len, reply) : 0; /* no multitap: slots 1-3 empty */
    ++d->transfers;
    if (r == 0) { ++d->failed_transfers; return 0; }
    memcpy(rx, reply, (size_t)(r < len ? r : len));
    SW(p, s + O_MTAP, 0); /* no multitap (0x48e0) ⚠ */
    return 1;
}
static int cfg(Ps2Iop* p, uint32_t s, int port, int slot, uint8_t cmd, const uint8_t* a, int n) {
    return xfer(p, s, port, slot, len_of(0xf3), cmd, a, n);
}
static int f3(Ps2Iop* p, uint32_t s) { return B(p, s + O_RX + 1) == 0xf3; }

/* 0xe60: poll with the generic builder, keeps the ID if valid */
static int read_id(Ps2Iop* p, uint32_t s, int port, int slot) {
    if (!xfer(p, s, port, slot, len_of(0), 0x42, NULL, 0)) return 0;
    uint8_t id = B(p, s + O_RX + 1);
    if (!id || !valid_id(id)) return 0;
    SB(p, s + O_ID, id);
    return 1;
}
/* 0x1010: enter configuration mode (0x43 01), with the length of `id` */
static int enter_cfg(Ps2Iop* p, uint32_t s, int port, int slot, uint8_t id) {
    static const uint8_t one = 1;
    return xfer(p, s, port, slot, len_of(id), 0x43, &one, 1);
}
/* 0x117c: leave configuration mode (0x43 00) */
static int exit_cfg(Ps2Iop* p, uint32_t s, int port, int slot) {
    static const uint8_t zero = 0;
    return cfg(p, s, port, slot, 0x43, &zero, 1);
}

/* ---- threads ------------------------------------------------------------------ */
static void worker_exit(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s) { SH(p, s + O_ACTIVITY, A_POLL); sl->worker = W_NONE; }

/* search thread 0x25e0: entry code, run when the thread is started ⚠ */
static void find_start(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s) {
    SB(p, s + O_ID, 0); SB(p, s + O_CONFIG, 0); SB(p, s + O_MODEL, 0); SB(p, s + O_NMODES, 0);
    SB(p, s + O_NACT, 0); SB(p, s + O_NCOMB, 0);
    SH(p, s + O_READY, 0); SH(p, s + O_NACTDIR, 0); SW(p, s + O_RETRY, 0);
    for (uint32_t i = 0; i < 4; ++i) { SB(p, s + O_PMASK + i, 0); SB(p, s + O_PCAPS + i, 0); }
    SB(p, s + O_ALIGN, 0); SB(p, s + O_ALIGN + 1, 1);
    for (uint32_t i = 2; i < 6; ++i) SB(p, s + O_ALIGN + i, 0xff);
    for (uint32_t i = 0; i < 6; ++i) SB(p, s + O_ACTDIR + i, 0);
    sl->worker = W_FIND; sl->pc = F_READID; sl->tries = 0; sl->idx = 0;
    ++p->pad->finds;
}
/* failed exchange in a loop of at most TRIES: 1 = try again at the next VBLANK */
static int retry(Ps2PadSlot* sl) { return ++sl->tries < TRIES; }
static void next(Ps2PadSlot* sl, int pc) { sl->pc = (uint8_t)pc; sl->tries = 0; sl->idx = 0; }

static void find_after_status(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s);
static void find_act(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s) {
    if (B(p, s + O_NACT)) next(sl, F_ACT);
    else if (B(p, s + O_NCOMB)) next(sl, F_COMB);
    else if (B(p, s + O_NMODES)) next(sl, F_MODE);
    else next(sl, F_ALIGN);
}
static void find_after_status(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s) {
    if (B(p, s + O_FIRST) == 1 && B(p, s + O_MODEOFF) != 0) { /* first search, analog: back to digital */
        SB(p, s + O_MODE, 0); SB(p, s + O_LOCK, 0);
        next(sl, F_DIGITAL);
    } else {
        find_act(p, sl, s);
    }
}

static void find_step(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s, int port, int slot) {
    uint8_t a[6];
    switch (sl->pc) {
    case F_READID:
        if (read_id(p, s, port, slot) && B(p, s + O_ID) != 0xff) {
            sl->id = B(p, s + O_ID);
            SB(p, s + O_ID, 0);
            SH(p, s + O_STATE, PS2_PAD_BUSY);
            if (B(p, s + O_FIRST)) for (uint32_t i = 0; i < 6; ++i) SB(p, s + O_ALIGN + i, 0xff);
            next(sl, F_ENTER);
        } else {
            SH(p, s + O_STATE, PS2_PAD_DISCONN);
            SB(p, s + O_FIRST, 1);
        }
        return;
    case F_ENTER:
        if (enter_cfg(p, s, port, slot, sl->id)) { SB(p, s + O_CONFIG, 2); next(sl, F_STATUS); }
        else if (!retry(sl)) { SB(p, s + O_CONFIG, 1); SB(p, s + O_ID, sl->id); worker_exit(p, sl, s); }
        return;
    case F_STATUS: /* 0x15fc: 0x45, counts capped at 4 */
        if (cfg(p, s, port, slot, 0x45, NULL, 0) && f3(p, s)) {
            uint32_t rx = s + O_RX;
            uint8_t nact = B(p, rx + 6), ncomb = B(p, rx + 7), nmodes = B(p, rx + 4);
            SB(p, s + O_MODEL, B(p, rx + 3));
            SB(p, s + O_NMODES, nmodes < 4 ? nmodes : 4);
            SB(p, s + O_MODEOFF, B(p, rx + 5));
            SB(p, s + O_NACT, nact < 4 ? nact : 4);
            SB(p, s + O_NCOMB, ncomb < 4 ? ncomb : 4);
            find_after_status(p, sl, s);
        } else if (!retry(sl)) { SB(p, s + O_ID, 0); worker_exit(p, sl, s); }
        return;
    case F_DIGITAL: /* 0x12e4: 0x44 mode, lock; the module does not leave configuration mode here */
        a[0] = B(p, s + O_MODE); a[1] = B(p, s + O_LOCK);
        if (cfg(p, s, port, slot, 0x44, a, 2) && f3(p, s)) {
            SB(p, s + O_ID, 0); SB(p, s + O_FIRST, 0); worker_exit(p, sl, s);
        } else if (!retry(sl)) { SH(p, s + O_REQSTATE, PS2_PAD_REQ_FAILED); worker_exit(p, sl, s); }
        return;
    case F_ACT: case F_COMB: case F_MODE: {
        static const uint8_t cmds[] = {[F_ACT] = 0x46, [F_COMB] = 0x47, [F_MODE] = 0x4c};
        a[0] = sl->idx;
        if (cfg(p, s, port, slot, cmds[sl->pc], a, 1) && f3(p, s)) {
            uint32_t rx = s + O_RX;
            if (sl->pc == F_MODE) {
                SH(p, s + O_MODETAB + 2u * sl->idx, (uint32_t)B(p, rx + 5) << 8 | B(p, rx + 6));
            } else {
                uint32_t dst = (sl->pc == F_ACT ? O_ACTDATA : O_COMBDATA) + 4u * sl->idx;
                for (int i = 0; i < 4; ++i) SB(p, s + dst + (uint32_t)i, B(p, rx + 5 + (uint32_t)i));
            }
            sl->tries = 0;
            uint8_t n = B(p, s + (sl->pc == F_ACT ? O_NACT : sl->pc == F_COMB ? O_NCOMB : O_NMODES));
            if (++sl->idx < n) return;
            if (sl->pc == F_ACT && B(p, s + O_NCOMB)) next(sl, F_COMB);
            else if (sl->pc != F_MODE && B(p, s + O_NMODES)) next(sl, F_MODE);
            else next(sl, F_ALIGN);
        } else if (!retry(sl)) { SB(p, s + O_ID, 0); worker_exit(p, sl, s); }
        return;
    }
    case F_ALIGN: /* 0x146c: 0x4d with +0x176 */
        for (int i = 0; i < 6; ++i) a[i] = B(p, s + O_ALIGN + (uint32_t)i);
        if (cfg(p, s, port, slot, 0x4d, a, 6) && f3(p, s)) {
            /* lw +0xc0 & 0x000200ff == 0x00020002: configuration mode and model bit 1 */
            if (B(p, s + O_CONFIG) == 2 && (B(p, s + O_MODEL) & 2)) next(sl, F_PCAPS);
            else next(sl, F_EXIT);
        } else if (!retry(sl)) { SH(p, s + O_REQSTATE, PS2_PAD_REQ_FAILED); worker_exit(p, sl, s); }
        return;
    case F_PCAPS: /* 0x1e70: 0x41, kept only if the sixth data byte is 0x5a */
        if (cfg(p, s, port, slot, 0x41, NULL, 0)) {
            int good = B(p, s + O_RX + 8) == 0x5a;
            for (int i = 0; i < 4; ++i) SB(p, s + O_PCAPS + (uint32_t)i, good ? B(p, s + O_RX + 3 + (uint32_t)i) : 0);
            next(sl, F_EXIT);
        } else if (!retry(sl)) { SB(p, s + O_ID, 0); worker_exit(p, sl, s); }
        return;
    case F_EXIT:
        if (exit_cfg(p, s, port, slot)) next(sl, F_READID2);
        else if (!retry(sl)) { SB(p, s + O_ID, 0); worker_exit(p, sl, s); }
        return;
    case F_READID2:
        if (read_id(p, s, port, slot)) {
            uint8_t id = B(p, s + O_ID);
            SH(p, s + O_STATE, PS2_PAD_BUSY);
            SB(p, s + O_FIRST, 0);
            SB(p, s + O_ID, id);
            worker_exit(p, sl, s);
        } else if (!retry(sl)) { SB(p, s + O_ID, 0); worker_exit(p, sl, s); }
        return;
    }
}

/* command threads 0x2b30 (0x44), 0x2c68 (0x4d), 0x2da0 (0x4f + 12 x 0x40):
 * enter configuration mode, the command(s), leave; any exchange failing
 * TRIES times: request failed */
static void worker_start(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s, int kind) {
    SH(p, s + O_READY, 0);
    SH(p, s + O_STATE, PS2_PAD_BUSY);
    sl->worker = (uint8_t)kind; sl->pc = 0; sl->tries = 0; sl->idx = 0;
}
static void cmd_step(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s, int port, int slot) {
    uint8_t a[6];
    int ok;
    int last = sl->worker == W_PENTER ? 3 : 2;
    if (sl->pc == 0) {
        ok = enter_cfg(p, s, port, slot, B(p, s + O_ID));
    } else if (sl->pc == last) {
        ok = exit_cfg(p, s, port, slot);
    } else if (sl->worker == W_SETMODE) {
        a[0] = B(p, s + O_MODE); a[1] = B(p, s + O_LOCK);
        ok = cfg(p, s, port, slot, 0x44, a, 2) && f3(p, s);
    } else if (sl->worker == W_ALIGN) {
        for (int i = 0; i < 6; ++i) a[i] = B(p, s + O_ALIGN + (uint32_t)i);
        ok = cfg(p, s, port, slot, 0x4d, a, 6) && f3(p, s);
    } else if (sl->pc == 1) { /* W_PENTER: 0x201c */
        for (int i = 0; i < 4; ++i) a[i] = B(p, s + O_PMASK + (uint32_t)i);
        ok = cfg(p, s, port, slot, 0x4f, a, 4) && f3(p, s);
    } else { /* W_PENTER: 0x1cec, twelve times */
        a[0] = sl->idx; a[1] = B(p, s + O_PATTR + sl->idx);
        ok = cfg(p, s, port, slot, 0x40, a, 2) && f3(p, s);
        if (ok && ++sl->idx < 12) { sl->tries = 0; return; }
    }
    if (!ok) {
        if (!retry(sl)) { SH(p, s + O_REQSTATE, PS2_PAD_REQ_FAILED); worker_exit(p, sl, s); }
        return;
    }
    if (sl->pc == last) {
        if (sl->worker == W_PENTER) SH(p, s + O_PRESS, 1);
        worker_exit(p, sl, s);
        return;
    }
    next(sl, sl->pc + 1);
}

/* 0x2324 with 0x21ac: motor current budget. Current drawn by the other open
 * slots, then each motor of `data` that would take the total to 0x3d or more
 * is turned off ("padman: Over consumption"). */
static void power_budget(Ps2Iop* p, int port, int slot, uint8_t* data) {
    Ps2IopPad* d = p->pad;
    uint32_t sum = 0;
    for (int q = 0; q < PS2_PAD_PORTS; ++q)
        for (int r = 0; r < PS2_PAD_SLOTS; ++r) {
            if ((q == port && r == slot) || !d->slot[q][r].open) continue;
            uint32_t o = ps2_iop_pad_slot_addr(p, q, r);
            if (!B(p, o + O_ID) || !H(p, o + O_NACTDIR)) continue;
            for (uint32_t i = 0; i < H(p, o + O_NACTDIR); ++i) {
                uint8_t m = B(p, o + O_ALIGN + i);
                if (m != 0xff && B(p, o + O_ACTDIR + m)) sum += B(p, o + O_ACTDATA + 4u * m + 3);
            }
        }
    uint32_t s = ps2_iop_pad_slot_addr(p, port, slot);
    for (uint32_t i = 0; i < 6; ++i) {
        uint8_t m = B(p, s + O_ALIGN + i);
        if (m == 0xff) continue;
        if (m >= 6) fault(p, 7, "PADMAN: motor alignment past the 6 motor bytes not implemented"); /* the module reads past them */
        if (!data[m]) continue;
        uint32_t t = sum + B(p, s + O_ACTDATA + 4u * m + 3);
        if (t < 0x3d) sum = t;
        else data[m] = 0;
    }
}
/* 0x42bc (command 7, and the EE's DMA buffers): motor values */
static uint32_t act_direct(Ps2Iop* p, int port, int slot, uint32_t data) {
    uint32_t s = ps2_iop_pad_slot_addr(p, port, slot);
    if (B(p, s + O_CONFIG) == 1 || H(p, s + O_ACTIVITY) != A_POLL) return 0;
    uint8_t v[6];
    memcpy(v, ps2_iop_mem(p, data, 6), 6);
    power_budget(p, port, slot, v);
    memcpy(ps2_iop_mem(p, data, 6), v, 6);
    for (uint32_t i = 0; i < 6; ++i) SB(p, s + O_ACTDIR + i, v[i]);
    SH(p, s + O_NACTDIR, 6);
    return 1;
}

/* poll thread 0x2450 */
static void poll_step(Ps2Iop* p, Ps2PadSlot* sl, uint32_t s, int port, int slot) {
    /* 0x0: the newer of the two EE buffers, if flagged */
    uint32_t b = s + O_ACTBUF + (W(p, s + O_ACTBUF) < W(p, s + O_ACTBUF + 0x20) ? 0x20u : 0u);
    if (W(p, b + 4)) { act_direct(p, port, slot, b + 0xc); SW(p, b + 4, 0); }
    /* 0xc84: poll with the motor values */
    uint8_t a[6] = {0};
    for (uint32_t i = 0; i < H(p, s + O_NACTDIR) && i < 6; ++i)
        a[i] = B(p, s + O_ALIGN + i) == 0xff ? 0 : B(p, s + O_ACTDIR + i);
    uint8_t id = B(p, s + O_ID);
    if (!xfer(p, s, port, slot, len_of(id), 0x42, a, 6)) {
        SH(p, s + O_READY, 0);
        SH(p, s + O_STATE, PS2_PAD_ERROR);
        SW(p, s + O_RETRY, W(p, s + O_RETRY) + 1);
        sl->poll_errors += 1; /* status of the failed transfer (1) ⚠ */
        if (sl->poll_errors >= TRIES) {
            sl->poll_errors = 0;
            find_start(p, sl, s);
            SH(p, s + O_ACTIVITY, A_FIND);
        }
        return;
    }
    sl->poll_errors = 0;
    uint32_t rx = s + O_RX;
    if (B(p, rx + 2) != 0x5a || B(p, rx + 1) != id || id == 0xf3) { /* another pad or mode: search again */
        SH(p, s + O_READY, 0);
        SH(p, s + O_STATE, PS2_PAD_BUSY);
        find_start(p, sl, s);
        SH(p, s + O_ACTIVITY, A_FIND);
        return;
    }
    memcpy(ps2_iop_mem(p, s + O_RXC, 32), ps2_iop_mem(p, rx, 32), 32);
    SH(p, s + O_READY, 1);
    SH(p, s + O_STATE, B(p, s + O_CONFIG) == 1 ? PS2_PAD_FINDCTP1 : PS2_PAD_STABLE);
    if (H(p, s + O_REQSTATE) == PS2_PAD_REQ_BUSY && H(p, s + O_REQUEST) == 0) SH(p, s + O_REQSTATE, PS2_PAD_REQ_COMPLETE);
}

/* 0x3b38: button data of the frame; returns its length */
static uint32_t frame_data(Ps2Iop* p, uint32_t s) {
    uint8_t* o = ps2_iop_mem(p, s, 32);
    const uint8_t* rc = ps2_iop_mem(p, s + O_RXC, 32);
    uint8_t id = B(p, s + O_ID);
    o[0] = 0;
    o[1] = id;
    o[0x1f] = rc[2];
    for (int i = 2; i < 0x1f; ++i) o[i] = rc[i + 1];
    if (id == 0x12) { o[2] = o[3] = 0xff; o[4] = o[5] = 0; }
    if (id == 0x79) {
        /* pressure bytes follow the digital bits: at least 1 when pressed, 0 when released */
        static const uint16_t bit[12] = {0x2000, 0x8000, 0x1000, 0x4000, 0x10, 0x20, 0x40, 0x80, 0x4, 0x8, 0x1, 0x2};
        uint16_t pressed = (uint16_t)~((uint16_t)o[2] << 8 | o[3]);
        for (int i = 0; i < 12; ++i) {
            if (pressed & bit[i]) { if (!o[8 + i]) o[8 + i] = 1; }
            else o[8 + i] = 0;
        }
    }
    if (id == 0x31) fault(p, 0, "PADMAN: pad type 0x31 not implemented");
    return 0x20;
}

/* 0x340: frame of every open slot, sent to the EE area (+0 or +0x80 by parity) */
static void send_frames(Ps2Iop* p) {
    Ps2IopPad* d = p->pad;
    for (int port = 0; port < PS2_PAD_PORTS; ++port)
        for (int slot = 0; slot < PS2_PAD_SLOTS; ++slot) {
            if (!d->slot[port][slot].open) continue;
            uint32_t s = ps2_iop_pad_slot_addr(p, port, slot);
            uint32_t n = W(p, s + O_COUNT);
            SW(p, s + 0x58, n);
            SW(p, s + O_COUNT, n + 1);
            SW(p, s + 0x5c, W(p, s + O_RETRY));
            static const uint16_t bytes[][2] = {
                {0x64, O_CONFIG}, {0x65, O_ID}, {0x66, O_MODEL}, {0x67, O_READY}, {0x68, O_NMODES},
                {0x69, O_MODEOFF}, {0x6a, O_NACT}, {0x6b, O_NCOMB}, {0x6c, O_PRESS}, {0x6d, O_MODE},
                {0x6e, O_LOCK}, {0x6f, O_NACTDIR}, {0x70, O_STATE}, {0x71, O_REQSTATE}, {0x72, O_ACTIVITY},
                {0x73, O_REQUEST}, {0x74, O_MTAP},
            };
            for (size_t i = 0; i < sizeof bytes / sizeof bytes[0]; ++i) SB(p, s + bytes[i][0], B(p, s + bytes[i][1]));
            uint8_t* m = ps2_iop_mem(p, s, PS2_PAD_SLOT_SIZE);
            memmove(m + 0x20, m + O_ACTDIR, 8);  /* +0x16c..0x173 */
            memmove(m + 0x28, m + O_ALIGN, 8);   /* +0x176..0x17d */
            memmove(m + 0x30, m + O_ACTDATA, 0x28); /* +0xc8..0xef */
            memmove(m + 0x79, m + O_PCAPS, 4);
            memmove(m + 0x75, m + O_PMASK, 4);
            SW(p, s + 0x60, H(p, s + O_READY) == 1 ? frame_data(p, s) : 0);
            uint32_t ee = W(p, s + O_EEADDR) + ((n & 1) ? PS2_PAD_FRAME : 0);
            memcpy(ps2_iop_ee_mem(p, ee, PS2_PAD_FRAME), m, PS2_PAD_FRAME); /* sceSifSetDma */
            ++d->frames;
        }
}

/* 0x888: block of 0x80 bytes: count, 1, then for the 4 ports: opened, multitap
 * present, error (1: nothing answered). */
static void mtap_frame(Ps2Iop* p) {
    Ps2IopMtap* d = &p->mtap;
    if (!d->loaded || !d->ee) return;
    uint32_t w[0x20] = {0};
    w[0] = ++d->count;
    w[1] = 1;
    for (int i = 0; i < 4; ++i) { w[2 + i] = d->open[i]; w[10 + i] = 1; }
    uint8_t* m = ps2_iop_ee_mem(p, d->ee, sizeof w);
    for (int i = 0; i < 0x20; ++i)
        for (int b = 0; b < 4; ++b) m[4 * i + b] = (uint8_t)(w[i] >> (8 * b));
}
/* 0x92c: once per VBLANK */
void ps2_iop_pad_vblank(Ps2Iop* p) {
    Ps2IopPad* d = p->pad;
    if (!d->initialised) return;
    ++d->vblanks;
    if (p->pad_input) /* host input sampled once per VBLANK (DEC-027) */
        for (int port = 0; port < PS2_PAD_PORTS; ++port)
            if (d->ds2[port].connected) p->pad_input(p->pad_input_user, port, &d->ds2[port]);
    for (int port = 0; port < PS2_PAD_PORTS; ++port)
        for (int slot = 0; slot < PS2_PAD_SLOTS; ++slot) {
            Ps2PadSlot* sl = &d->slot[port][slot];
            if (!sl->open) continue;
            uint32_t s = ps2_iop_pad_slot_addr(p, port, slot);
            uint32_t req = H(p, s + O_REQUEST);
            if (req == A_CLOSE) fault(p, 0xe, "PADMAN: port close not implemented yet");
            if (req) {
                if (H(p, s + O_ACTIVITY) == A_POLL) { /* StartThread(+0x1b4) */
                    static const uint8_t kind[] = {[A_SETMODE] = W_SETMODE, [A_ALIGN] = W_ALIGN, [A_PENTER] = W_PENTER};
                    if (req >= sizeof kind || !kind[req]) fault(p, req, "PADMAN: request not implemented yet");
                    worker_start(p, sl, s, kind[req]);
                    SH(p, s + O_REQUEST, 0);
                    SH(p, s + O_REQSTATE, PS2_PAD_REQ_BUSY);
                    SH(p, s + O_ACTIVITY, req);
                } else {
                    SH(p, s + O_REQUEST, 0);
                    SH(p, s + O_REQSTATE, PS2_PAD_REQ_FAILED);
                }
            }
            uint32_t act = H(p, s + O_ACTIVITY);
            if (act == A_POLL) {
                poll_step(p, sl, s, port, slot);
            } else if (act == A_FIND || act == A_SETMODE || act == A_ALIGN || act == A_PENTER) {
                SH(p, s + O_READY, 0);
                if (act == A_FIND && sl->worker == W_FIND) find_step(p, sl, s, port, slot);
                else if (act != A_FIND && sl->worker != W_NONE && sl->worker != W_FIND) cmd_step(p, sl, s, port, slot);
                else fault(p, act, "PADMAN: activity without its thread");
            } else if (act) {
                fault(p, act, "PADMAN: activity not implemented yet");
            }
        }
    send_frames(p);
    mtap_frame(p); /* sio2_mtap_update_slots (0xa80 of padman 4.21), run by MTAPMAN's own thread */
}

/* ---- MTAPMAN (addresses: MTAPMAN.IRX 3.10 of Budokai 3) ---- */
void ps2_iop_mtap_start(Ps2Iop* p) {
    memset(&p->mtap, 0, sizeof p->mtap);
    p->mtap.loaded = 1;
}
uint32_t ps2_iop_mtap_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopMtap* d = &p->mtap;
    if (fno >= 1 && fno <= 6 && ssize < 12) fault(p, fno, "MTAPMAN: short request");
    uint32_t port = fno ? W(p, buf) : 0;
    switch (fno) {
    case 1: /* 0xea8: port opened and looked for once; 0 only for a port above 3 */
        if (port < 4) d->open[port] = 1;
        SW(p, buf + 4, port < 4);
        return buf;
    case 2: /* 0xf3c */
        if (port >= 4) fault(p, fno, "MTAPMAN: port out of range (the module does not check it)");
        d->open[port] = 0;
        SW(p, buf + 4, 1);
        return buf;
    case 3: /* 0xf60: 1 if a multitap answered on that port */
        if (port >= 4) fault(p, fno, "MTAPMAN: port out of range (the module does not check it)");
        SW(p, buf + 4, 0);
        return buf;
    case 4: /* 0x1224: thread priorities, no effect here; 1 if both are in 9..123 */
        SW(p, buf + 8, port - 9u < 0x73u && W(p, buf + 4) - 9u < 0x73u);
        return buf;
    case 5: SW(p, buf, PS2_MTAP_VERSION); return buf; /* 0x10e8 */
    case 6: /* 0x7d0: address of the EE state block, 0 to stop */
        d->ee = W(p, buf + 4);
        SW(p, buf, 1);
        return buf;
    default: return buf; /* 0: nothing; others: "invalid function code" */
    }
}

/* 0x37ac: scePadPortOpen(port, slot, EE area); word 5 = IOP address of the
 * act-direct buffers */
static uint32_t port_open(Ps2Iop* p, uint32_t port, uint32_t slot, uint32_t ee, uint32_t w5) {
    if (port >= PS2_PAD_PORTS || slot >= PS2_PAD_SLOTS) return 0;
    Ps2IopPad* d = p->pad;
    uint32_t s = ps2_iop_pad_slot_addr(p, (int)port, (int)slot);
    SW(p, w5, s + O_ACTBUF);
    for (uint32_t o = 0; o < 0xc; o += 4) { SW(p, s + O_ACTBUF + o, 0); SW(p, s + O_ACTBUF + 0x20 + o, 0); }
    Ps2PadSlot* sl = &d->slot[port][slot];
    if (sl->open) return 0;
    sl->open = 1;
    sl->worker = W_NONE;
    sl->poll_errors = 0;
    SH(p, s + O_PORT, port); SH(p, s + O_SLOT, slot);
    SH(p, s + O_STATE, PS2_PAD_BUSY);
    SB(p, s + O_ID, 0);
    SH(p, s + O_REQSTATE, 0);
    SW(p, s + O_COUNT, 0);
    SW(p, s + O_EEADDR, ee);
    SH(p, s + O_READY, 0); SH(p, s + O_NACTDIR, 0); SH(p, s + O_PRESS, 0);
    SH(p, s + O_ACTIVITY, 0); SH(p, s + O_REQUEST, 0);
    SW(p, s + 0x1bc, 0);
    SB(p, s + O_FIRST, 1);
    SW(p, s + O_MTAP, 0);
    /* event flag and six threads created; poll thread started */
    if (H(p, s + O_ACTIVITY) < 2) SH(p, s + O_ACTIVITY, A_POLL);
    return 1;
}

static uint32_t slot_of(Ps2Iop* p, uint32_t cmd, uint32_t port, uint32_t slot) {
    check_ps(p, cmd, port, slot);
    return ps2_iop_pad_slot_addr(p, (int)port, (int)slot);
}
/* 0x437c: scePadSetMainMode(mode, lock) */
static uint32_t set_main_mode(Ps2Iop* p, uint32_t port, uint32_t slot, uint32_t mode, uint32_t lock) {
    uint32_t s = slot_of(p, 6, port, slot);
    if (H(p, s + O_ACTIVITY) != A_POLL || B(p, s + O_CONFIG) < 2 || (int32_t)mode >= (int32_t)B(p, s + O_NMODES)) return 0;
    if (H(p, s + O_REQSTATE) == PS2_PAD_REQ_BUSY) return 0;
    SB(p, s + O_MODE, mode); SB(p, s + O_LOCK, lock);
    SH(p, s + O_REQUEST, A_SETMODE);
    SH(p, s + O_REQSTATE, PS2_PAD_REQ_BUSY);
    return 1;
}
/* 0x442c: scePadSetActAlign(6 bytes) */
static uint32_t set_act_align(Ps2Iop* p, uint32_t port, uint32_t slot, uint32_t data) {
    uint32_t s = slot_of(p, 8, port, slot);
    if (H(p, s + O_ACTIVITY) != A_POLL || B(p, s + O_CONFIG) < 2 || H(p, s + O_REQSTATE) == PS2_PAD_REQ_BUSY) return 0;
    for (uint32_t i = 0; i < 6; ++i) SB(p, s + O_ALIGN + i, B(p, data + i));
    SH(p, s + O_REQSTATE, PS2_PAD_REQ_BUSY);
    SH(p, s + O_REQUEST, A_ALIGN);
    return 1;
}
/* 0x45a8: pressure mode with a button mask (scePadEnterPressMode: 0xfff,
 * scePadExitPressMode: 0) */
static uint32_t press_mode(Ps2Iop* p, uint32_t port, uint32_t slot, uint32_t mask) {
    uint32_t s = slot_of(p, 0xa, port, slot);
    if (H(p, s + O_ACTIVITY) != A_POLL || B(p, s + O_CONFIG) < 2 || !(B(p, s + O_MODEL) & 2)) return 0;
    if (H(p, s + O_REQSTATE) == PS2_PAD_REQ_BUSY) return 0;
    uint32_t m = mask << 6 | 0x3f;
    for (uint32_t i = 0; i < 4; ++i) SB(p, s + O_PMASK + i, m >> (8 * i));
    for (uint32_t i = 0; i < 12; ++i) SB(p, s + O_PATTR + i, 2);
    SH(p, s + O_REQUEST, A_PENTER);
    SH(p, s + O_REQSTATE, PS2_PAD_REQ_BUSY);
    return 1;
}

/* command server (0x76fc): command = word 0 of the buffer, handlers write
 * their result into the buffer, which is the reply */
uint32_t ps2_iop_pad_call(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopPad* d = p->pad;
    (void)fno; (void)ssize;
    if (sid == PS2_PAD_SID_EXT) { /* 0x792c: "Extend Service : this service is not support" */
        ++d->ext_calls;
        return buf;
    }
    ++d->calls;
    uint32_t cmd = W(p, buf);
    if (cmd >= 1 && cmd < PS2_PAD_CMDS) ++d->per_cmd[cmd];
    uint32_t w1 = W(p, buf + 4), w2 = W(p, buf + 8);
    switch (cmd) {
    case 0x12: /* 0x73dc: module version (word 3) */
        SW(p, buf + 0xc, PS2_PAD_VERSION);
        return buf;
    case 0x13: /* table entry 0x7884: nothing */
        return buf;
    case 0x14: /* 0x73a8 -> 0x4768: .data 0x8078 = word 1; result 1 (word 2) */
        d->flag_8078 = (int32_t)w1;
        SW(p, buf + 8, 1);
        return buf;
    case 0x10:
        /* 0x72f0 -> 0x3344 (word 4 = argument, kept): if already initialised,
         * ends first (0x368c); .data 0x8078 = 1; port states cleared; event
         * flag, two threads (VBLANK loop 0x92c, transfers 0x8e8) and two VBLANK
         * handlers created; result 1 (word 3), 0 if the kernel refuses a thread. */
        for (int q = 0; q < PS2_PAD_PORTS; ++q)
            for (int r = 0; r < PS2_PAD_SLOTS; ++r)
                if (d->slot[q][r].open) fault(p, cmd, "PADMAN: scePadInit with open ports not implemented yet");
        ++d->inits;
        d->init_arg = W(p, buf + 0x10);
        d->flag_8078 = 1;
        d->initialised = 1;
        d->last_vblank = p->k->vblank_count;
        SW(p, buf + 0xc, 1);
        return buf;
    case 1: /* 0x7408 -> 0x37ac: scePadPortOpen(word 1, word 2, word 4); result word 3, IOP address word 5 */
        SW(p, buf + 0xc, port_open(p, w1, w2, W(p, buf + 0x10), buf + 0x14));
        return buf;
    case 6: /* 0x7540 -> 0x437c: scePadSetMainMode(word 3, word 4); result word 5 */
        SW(p, buf + 0x14, set_main_mode(p, w1, w2, W(p, buf + 0xc), W(p, buf + 0x10)));
        return buf;
    case 7: /* 0x7580 -> 0x42bc: motor values (bytes at +0xc); result word 5 */
        check_ps(p, cmd, w1, w2);
        SW(p, buf + 0x14, act_direct(p, (int)w1, (int)w2, buf + 0xc));
        return buf;
    case 8: /* 0x75b8 -> 0x442c: scePadSetActAlign (bytes at +0xc); result word 5 */
        SW(p, buf + 0x14, set_act_align(p, w1, w2, buf + 0xc));
        return buf;
    case 0xa: /* 0x7628 -> 0x45a8: pressure mode (word 3 = mask); result word 4 */
        SW(p, buf + 0x10, press_mode(p, w1, w2, W(p, buf + 0xc)));
        return buf;
    case 3: case 4: case 5: case 9: case 0xb: case 0xc:
    case 0xd: case 0xe: case 0xf: case 0x15: case 0x16:
        fault(p, cmd, "PADMAN: command not implemented yet");
    default: /* 2, 0x11 and codes outside 1-0x16: "invalid function code (%03x)", buffer unchanged */
        ++d->invalid;
        return buf;
    }
}
