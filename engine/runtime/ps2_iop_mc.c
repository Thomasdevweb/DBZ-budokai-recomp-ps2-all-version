/* Native IOP side of MCSERV.IRX / MCMAN.IRX (DEC-023): see ps2_iop_mc.h and
 * docs/technical/MC_PHASE5.md. Offsets in comments are those of the modules'
 * .text, whose behaviour is reproduced. */
#include "runtime/ps2_iop_mc.h"
#include "runtime/ps2_iop.h"

#include <stdlib.h>
#include <string.h>

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_MC_SID, fno, what); }

static void SW(Ps2Iop* p, uint32_t a, uint32_t v) {
    uint8_t* b = ps2_iop_mem(p, a, 4);
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}

static uint32_t LW(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static void put32(uint8_t* b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

/* MCMAN export 21 (0x9ac) for port/slot. The card hardware is not modelled:
 * a card is the image the host attached to the port (slot 0 only, no
 * multitap). Once a card has been probed (cardform != 0) the module only
 * checks that it is still there and returns 0 - also for an unformatted card,
 * which therefore gives -2 once and then 0, as MCMAN does. The first probe
 * reads the superblock: -1 (new formatted card) or -2 (unformatted). Without a
 * card the PS2 and PS1 probes fail: type and cardform reset, -11. */
/* State of a port/slot: only slot 0 of ports 0-1 can hold a card here (MCMAN
 * keeps one entry per port and slot: other slots stay empty, and their queries
 * do not touch slot 0). */
static struct Ps2McPort* slot_state(Ps2Iop* p, uint32_t port, uint32_t slot) {
    return (port < 2 && slot == 0) ? &p->mc->port[port] : NULL;
}

static int32_t detect(Ps2Iop* p, uint32_t port, uint32_t slot) {
    Ps2IopMc* m = p->mc;
    struct Ps2McPort* s = slot_state(p, port, slot);
    ++m->detects;
    if (!s) return PS2_MC_RES_NO_CARD;
    Ps2McCard* card = p->mcard[port];
    if (!card || !card->raw) {
        s->type = 0;
        s->form = 0;
        return PS2_MC_RES_NO_CARD;
    }
    s->type = 2;
    if (s->card != card) s->form = 0;   /* another image attached: a new card, probed again */
    s->card = card;
    if (s->form != 0) return PS2_MC_RES_SUCCEED;
    s->form = -1;
    if (ps2_mcard_probe(card, &s->info) != PS2_MC_RES_SUCCEED) return PS2_MC_RES_NOFORMAT;
    s->form = 1;
    return PS2_MC_RES_CHANGED;
}

/* MCMAN export 5 (0x760), the check every file function makes first: a card
 * that has been probed answers 0 (formatted) or -2 (not formatted) through
 * 0x351c. A card never probed is probed here as export 21 does ⚠ (0x351c then
 * reports a changed card and the PS1 probe follows; the game always asks
 * sceMcGetInfo first). No card: -11, state reset. */
static int32_t check_card(Ps2Iop* p, uint32_t port, uint32_t slot) {
    struct Ps2McPort* s = slot_state(p, port, slot);
    if (!s || s->form == 0 || !p->mcard[port] || !p->mcard[port]->raw || s->card != p->mcard[port]) return detect(p, port, slot);
    return s->form > 0 ? PS2_MC_RES_SUCCEED : PS2_MC_RES_NOFORMAT;
}

/* MCMAN export 12 (0x14f0): sceMcGetDir for one card */
static int32_t mcman_getdir(Ps2Iop* p, uint32_t port, uint32_t slot, const char* name, uint32_t flags, int32_t maxent,
                            uint8_t* out) {
    int32_t r = check_card(p, port, slot);
    if (r != 0) return r;
    if (!name[0]) return PS2_MC_RES_NOENTRY;
    struct Ps2McPort* s = slot_state(p, port, slot);
    r = ps2_mcard_getdir(p->mcard[port], &s->info, &p->mc->dir, name, flags & 0xffffu, maxent, out);
    if (r == PS2_MC_RES_BROKEN) fault(p, 0xd, "MCSERV: memory card image unreadable (directory chain outside the card)");
    if (r == PS2_MC_RES_UNSUPPORTED) fault(p, 0xd, "MCSERV: path with \"..\" not implemented yet");
    return r; /* below -9 MCMAN also drops its handles and cache: none is kept here */
}

/* MCMAN export 38 (0x308): 0 unless formatted; FAT count; "full" (-3) -> 0 */
static int32_t free_clusters(Ps2Iop* p, uint32_t port, uint32_t slot) {
    struct Ps2McPort* s = slot_state(p, port, slot);
    Ps2McCard* card = s ? p->mcard[port] : NULL;
    if (!s || s->form <= 0 || s->type != 2 || !card || !card->raw) return 0;
    return ps2_mcard_free_clusters(card, &s->info);
}

int ps2_iop_mc_start(Ps2Iop* p) {
    Ps2IopMc* m = calloc(1, sizeof *m);
    if (!m) fault(p, 0, "out of host memory");
    free(p->mc);
    p->mc = m;
    m->reply = ps2_iop_static(p, 0x40);
    m->dir.cluster = -1;  /* 0xf50 = -1 in the module's data */
    return 1;
}

uint32_t ps2_iop_mc_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopMc* m = p->mc;
    (void)buf; (void)ssize;
    ++m->calls;
    ++m->per_fno[fno & 0xffu];
    switch (fno) {
    case 0xfe: /* 0x41c: init: {MCMAN export 37 (returns 0), MCSERV version, MCMAN version} */
        SW(p, m->reply, 0);
        SW(p, m->reply + 4, PS2_MC_SERV_VERSION);
        SW(p, m->reply + 8, PS2_MC_MAN_VERSION);
        return m->reply;
    case 0x15: /* 0x684: MCMAN export 26 (port = word 1): SIO2MAN export 59 with
                * (port & 1) | 2, which calls the multitap hook if a module
                * (MTAPMAN) registered one, and returns 1 otherwise. No such module
                * is native here, so the result is 1. */
        ++m->port_checks;
        SW(p, m->reply, 1);
        return m->reply;
    case 1: { /* 0xd0c sceMcGetInfo(buf = {.., port, slot, format?, free?, type?, .., ee}) */
        uint32_t port = LW(p, buf + 4), slot = LW(p, buf + 8);
        uint8_t info[PS2_MC_INFO_SIZE]; /* stack block of the module: fields not set are undefined there (0 here ⚠) */
        memset(info, 0, sizeof info);
        int32_t r = detect(p, port, slot), f = 0;
        ++m->infos;
        struct Ps2McPort* s = slot_state(p, port, slot);
        if (LW(p, buf + 0x14)) put32(info, s ? s->type : 0);  /* export 39 */
        if (r < -1) {                       /* not usable: no free space, not formatted */
            put32(info + 4, 0);
            put32(info + 0x90, 0);
        } else {
            if (LW(p, buf + 0x10)) {
                f = free_clusters(p, port, slot);
                if (f < 0) { f = -0xb; put32(info, 0); put32(info + 4, 0); put32(info + 0x90, 0); }
                else put32(info + 4, (uint32_t)f);
            }
            if (LW(p, buf + 0xc) && f >= 0) /* export 22: cardform > 0 */
                put32(info + 0x90, s && s->form > 0);
        }
        memcpy(ps2_iop_ee_mem(p, LW(p, buf + 0x1c), PS2_MC_INFO_SIZE), info, PS2_MC_INFO_SIZE); /* sceSifSetDma, then wait */
        SW(p, m->reply, (uint32_t)(f < 0 ? f : r));
        return m->reply;
    }
    case 0xd: { /* 0xabc sceMcGetDir(buf = {port, slot, flags, maxent, ee table, name}) */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4), flags = LW(p, buf + 8), table = LW(p, buf + 0x10);
        int32_t maxent = (int32_t)LW(p, buf + 0xc), r = 0;
        char name[PS2_MC_SVRBUF - 0x14 + 1]; /* the name and what follows it in the server buffer */
        memcpy(name, ps2_iop_mem(p, buf + 0x14, PS2_MC_SVRBUF - 0x14), PS2_MC_SVRBUF - 0x14);
        name[PS2_MC_SVRBUF - 0x14] = 0;
        ++m->getdirs;
        if (maxent < 0) {
            r = mcman_getdir(p, port, slot, name, flags, -1, NULL);   /* count only */
        } else {
            uint8_t ent[PS2_MCARD_GETDIR_ENTRY];                     /* module buffer 0x12a0 */
            for (; maxent > 0; --maxent) {                             /* one entry per MCMAN call */
                int32_t k = mcman_getdir(p, port, slot, name, flags, 1, ent);
                if (k < 0) { r = k; break; }
                if (k == 0) break;
                memcpy(ps2_iop_ee_mem(p, table, PS2_MCARD_GETDIR_ENTRY), ent, PS2_MCARD_GETDIR_ENTRY); /* sceSifSetDma */
                table += PS2_MCARD_GETDIR_ENTRY;
                ++r;
                ++m->getdir_entries;
                flags = 1;                                             /* the next calls continue the listing */
            }
        }
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 2: case 3: case 4: case 5: case 6: case 0xa: case 0xc: case 0xe:
    case 0xf: case 0x10: case 0x11: case 0x12: case 0x14: case 0x33:
        fault(p, fno, "MCSERV: function not implemented yet");
    default:
        /* not in the module's dispatch (0x310): nothing is called and the reply
         * area (0x1290) keeps its previous contents */
        ++m->unknown;
        return m->reply;
    }
}
