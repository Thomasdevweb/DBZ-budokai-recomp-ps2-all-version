/* FR : Serveur de cartes mémoire (MCSERV / MCMAN) réécrit en natif. */
/* Native IOP side of MCSERV.IRX / MCMAN.IRX (DEC-023): see ps2_iop_mc.h and
 * docs/technical/MC_PHASE5.md. Offsets in comments are those of the modules'
 * .text, whose behaviour is reproduced. */
#include "runtime/ps2_iop_mc.h"
#include "runtime/ps2_iop.h"

#include <stdlib.h>
#include <stdio.h>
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
    return r; /* below -9 MCMAN also drops its handles and cache: none is kept here */
}

/* MCMAN export 38 (0x308): 0 unless formatted; FAT count; "full" (-3) -> 0 */
static int32_t free_clusters(Ps2Iop* p, uint32_t port, uint32_t slot) {
    struct Ps2McPort* s = slot_state(p, port, slot);
    Ps2McCard* card = s ? p->mcard[port] : NULL;
    if (!s || s->form <= 0 || s->type != 2 || !card || !card->raw) return 0;
    return ps2_mcard_free_clusters(card, &s->info);
}

static void now(Ps2Iop* p, Ps2McTime* t) { /* 0x20b0: the CDVD clock, BCD converted */
    unsigned f[6];
    ps2_iop_clock_now(p, f);
    t->sec = (uint8_t)f[0]; t->min = (uint8_t)f[1]; t->hour = (uint8_t)f[2];
    t->day = (uint8_t)f[3]; t->month = (uint8_t)f[4]; t->year = (uint16_t)f[5];
}

/* results the image cannot give on a console: a card whose FAT leaves the
 * card, a case of MCMAN not reproduced */
static int32_t checked(Ps2Iop* p, uint32_t fno, int32_t r) {
    if (r == PS2_MC_RES_BROKEN) fault(p, fno, "MCSERV: memory card image unreadable (chain outside the card)");
    if (r == PS2_MC_RES_UNSUPPORTED) fault(p, fno, "MCSERV: case of MCMAN not implemented yet");
    return r;
}

/* a handle given by the EE (exports 7-10, 14): -5 unless open */
static Ps2McFile* handle(Ps2Iop* p, uint32_t fd) {
    return (fd < PS2_MC_FILES && p->mc->fh[fd].status) ? &p->mc->fh[fd] : NULL;
}

/* MCMAN exports 7 (McClose) and 14 (McFlush): the entry is marked closed */
static int32_t close_or_flush(Ps2Iop* p, uint32_t fno, uint32_t fd, int closing) {
    Ps2McFile* f = handle(p, fd);
    if (!f) return PS2_MC_RES_DENIED;
    if (closing) f->status = 0;
    int32_t r = check_card(p, f->port, 0);
    if (r != PS2_MC_RES_SUCCEED) return r;
    if (f->unknown2) {
        Ps2McTime t;
        now(p, &t);
        f->unknown2 = 0;
        r = checked(p, fno, ps2_mcard_update_entry(p->mcard[f->port], &slot_state(p, f->port, 0)->info, f, &t));
        if (r != PS2_MC_RES_SUCCEED) f->status = 0;
    }
    return r;
}

/* MCMAN export 8 (McRead) */
static int32_t mc_read(Ps2Iop* p, uint32_t fd, uint8_t* out, int32_t n) {
    Ps2McFile* f = handle(p, fd);
    if (!f || !f->rd) return PS2_MC_RES_DENIED;
    int32_t r = check_card(p, f->port, 0);
    if (r != PS2_MC_RES_SUCCEED) return r;
    r = checked(p, 5, ps2_mcard_read(p->mcard[f->port], &slot_state(p, f->port, 0)->info, f, out, n));
    if (r < 0) f->status = 0;
    else { ++p->mc->reads; p->mc->read_bytes += (uint64_t)r; }
    return r;
}

/* MCMAN export 9 (McWrite) */
static int32_t mc_write(Ps2Iop* p, uint32_t fd, const uint8_t* in, int32_t n) {
    Ps2McFile* f = handle(p, fd);
    if (!f || !f->wr) return PS2_MC_RES_DENIED;
    int32_t r = check_card(p, f->port, 0);
    if (r != PS2_MC_RES_SUCCEED) return r;
    Ps2McTime t;
    now(p, &t);
    r = checked(p, 6, ps2_mcard_write(p->mcard[f->port], &slot_state(p, f->port, 0)->info, f, in, n, &t));
    if (r < 0) f->status = 0;
    else { ++p->mc->writes; p->mc->written_bytes += (uint64_t)r; }
    return r;
}

/* the name in the server buffer (+0x14 onwards, NUL-terminated within it) */
static void svr_name(Ps2Iop* p, uint32_t buf, char name[PS2_MC_SVRBUF - 0x14 + 1]) {
    memcpy(name, ps2_iop_mem(p, buf + 0x14, PS2_MC_SVRBUF - 0x14), PS2_MC_SVRBUF - 0x14);
    name[PS2_MC_SVRBUF - 0x14] = 0;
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

static uint32_t mc_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);

/* after each request: a card changed and no longer being written is handed to
 * the host (MCMAN's data is on the card once its cache is flushed, which every
 * file function does before returning) */
uint32_t ps2_iop_mc_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    uint32_t r = mc_call(p, fno, buf, ssize);
    for (int port = 0; port < 2; ++port) {
        Ps2McCard* card = p->mcard[port];
        if (!card || !card->dirty || !p->mcard_changed) continue;
        int writing = 0;
        for (int i = 0; i < PS2_MC_FILES; ++i) writing |= p->mc->fh[i].status && p->mc->fh[i].port == port && p->mc->fh[i].wr;
        if (!writing) p->mcard_changed(p->mcard_changed_user, port);
    }
    return r;
}

static uint32_t mc_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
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
    case 2: { /* 0x6a8 sceMcOpen(buf = {port, slot, flags, .., name at +0x14}): MCMAN export 6 */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4), flags = LW(p, buf + 8);
        char name[PS2_MC_SVRBUF - 0x14 + 1];
        svr_name(p, buf, name);
        int32_t r = check_card(p, port, slot);
        if (r == PS2_MC_RES_SUCCEED) {
            Ps2McTime t;
            now(p, &t);
            r = checked(p, fno, ps2_mcard_open(p->mcard[port], &slot_state(p, port, slot)->info, m->fh, (int)port, name, flags, &t));
        }
        ++m->opens;
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 3: /* 0x6d8 sceMcClose(buf = {fd}): export 7 */
        SW(p, m->reply, (uint32_t)close_or_flush(p, fno, LW(p, buf), 1));
        return m->reply;
    case 0xa: /* 0xec0 sceMcFlush(buf = {fd}): export 14 */
        SW(p, m->reply, (uint32_t)close_or_flush(p, fno, LW(p, buf), 0));
        return m->reply;
    case 4: { /* 0x6fc sceMcSeek(buf = {fd, .., .., .., offset, origin}): export 10 */
        Ps2McFile* f = handle(p, LW(p, buf));
        int32_t off = (int32_t)LW(p, buf + 0x10), r;
        uint32_t origin = LW(p, buf + 0x14);
        if (!f) r = PS2_MC_RES_DENIED;
        else if ((r = check_card(p, f->port, 0)) == PS2_MC_RES_SUCCEED) {
            int64_t at = origin == 0 ? off : origin == 2 ? (int64_t)f->size + off : (int64_t)f->pos + off; /* SEEK_SET, SEEK_END, else SEEK_CUR */
            f->pos = at < 0 ? 0u : (uint32_t)at;
            r = (int32_t)f->pos;
        }
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 5: { /* 0x72c sceMcRead(buf = {fd, .., .., size, .., .., ee buffer, ee rdata}) */
        uint32_t fd = LW(p, buf), ea = LW(p, buf + 0x18);
        int32_t size = (int32_t)LW(p, buf + 0xc), total = 0, err = 0;
        /* rdata: {head size, tail size, head address, tail address, head[64],
         * tail[64]}: the parts of the EE buffer that are not whole 64-byte
         * lines, which libmc copies itself (DMA moves whole lines) */
        uint8_t rd[0xc0];
        memset(rd, 0, sizeof rd);             /* 0x90-0xc0: MCSERV's stack, sent too (0 here ⚠) */
        int32_t hsize = size <= 0x40 ? size : (int32_t)(((ea - 1u) & ~0x3fu) - (ea - 0x40u));
        size -= hsize;
        int32_t tsize = size & 0x3f;
        size -= tsize;
        uint32_t taddr = tsize ? ea + (uint32_t)hsize + (uint32_t)size : 0, haddr = 0;
        int done = 0;
        if (hsize) {
            int32_t r = mc_read(p, fd, rd + 0x10, hsize);
            if (r < 0) { hsize = 0; tsize = 0; err = r; done = 1; }
            else {
                total = r; haddr = ea; ea += (uint32_t)r;
                if (r != hsize) { hsize = r; tsize = 0; done = 1; }
            }
        }
        while (!done && size > 0) {
            int32_t chunk = size > 0x2000 ? 0x2000 : size;
            int32_t r = mc_read(p, fd, m->buf, chunk);
            if (r < 0) { tsize = 0; err = r; done = 1; break; }
            int32_t whole = r;
            if (r != chunk) {                 /* short: its last partial line goes to the tail */
                int32_t t = r & 0x3f;
                tsize = t;
                if (t) { taddr = ea + (uint32_t)(r & ~0x3f); memcpy(rd + 0x50, m->buf + (r & ~0x3f), (size_t)t); }
                whole = r - t;
            }
            if (whole) memcpy(ps2_iop_ee_mem(p, ea, (uint32_t)whole), m->buf, (size_t)whole); /* sceSifSetDma */
            total += r; size -= r; ea += (uint32_t)r;
            if (r != chunk) done = 1;
        }
        if (!done && tsize) {
            int32_t r = mc_read(p, fd, rd + 0x50, tsize);
            if (r < 0) { tsize = 0; err = r; }
            else { total += r; tsize = r; }
        }
        put32(rd, (uint32_t)hsize); put32(rd + 4, (uint32_t)tsize); put32(rd + 8, haddr); put32(rd + 0xc, taddr);
        memcpy(ps2_iop_ee_mem(p, LW(p, buf + 0x1c), sizeof rd), rd, sizeof rd);
        SW(p, m->reply, (uint32_t)(err ? err : total));
        return m->reply;
    }
    case 6: { /* 0x9b0 sceMcWrite(buf = {fd, .., .., size, .., head size, ee buffer, .., head[] at +0x20}) */
        uint32_t fd = LW(p, buf), ea = LW(p, buf + 0x18);
        int32_t hsize = (int32_t)LW(p, buf + 0x14), size = (int32_t)LW(p, buf + 0xc), total = 0, r = 0;
        if (getenv("PS2_MC_TRACE")) /* diagnostics: where the game's data comes from */
            fprintf(stderr, "mc: write fd=%u ee=%08x size=%d head=%d\n", (unsigned)fd, (unsigned)ea, (int)size, (int)hsize);
        if (hsize) {
            if (hsize > 0x40) fault(p, fno, "MCSERV: write head longer than a line");
            r = mc_write(p, fd, ps2_iop_mem(p, buf + 0x20, (uint32_t)hsize), hsize);
            if (r != hsize) { SW(p, m->reply, (uint32_t)r); return m->reply; }
            total = r;
        }
        while (size > 0) {
            int32_t chunk = size > 0x2000 ? 0x2000 : size;
            memcpy(m->buf, ps2_iop_ee_mem(p, ea, (uint32_t)chunk), (size_t)chunk); /* 0x10a8: sceSifGetOtherData */
            r = mc_write(p, fd, m->buf, chunk);
            if (r != chunk) { total = r >= 0 ? r + total : r; break; }
            total += chunk; size -= chunk; ea += (uint32_t)chunk;
        }
        SW(p, m->reply, (uint32_t)total);
        return m->reply;
    }
    case 0xc: { /* 0xc14 sceMcChdir(buf = {port, slot, .., .., ee buffer, name at +0x14}): export 15,
                * then 0x400 bytes of the module buffer go to the EE whatever the result */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4);
        char name[PS2_MC_SVRBUF - 0x14 + 1];
        svr_name(p, buf, name);
        int32_t r = check_card(p, port, slot);
        if (r == PS2_MC_RES_SUCCEED) {
            char cur[0x400];
            r = checked(p, fno, ps2_mcard_chdir(p->mcard[port], &slot_state(p, port, slot)->info, name, cur));
            if (r == PS2_MC_RES_SUCCEED) { memset(m->buf, 0, 0x400); memcpy(m->buf, cur, strlen(cur) + 1); }
        }
        memcpy(ps2_iop_ee_mem(p, LW(p, buf + 0x10), 0x400), m->buf, 0x400);
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 0xe: { /* 0xee4 sceMcSetFileInfo(buf = {port, slot, flags, .., ee table, name}): export 16 */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4), flags = LW(p, buf + 8);
        char name[PS2_MC_SVRBUF - 0x14 + 1];
        svr_name(p, buf, name);
        memcpy(m->buf, ps2_iop_ee_mem(p, LW(p, buf + 0x10), 0x40), 0x40); /* sceSifGetOtherData */
        int32_t r = check_card(p, port, slot);
        if (r == PS2_MC_RES_SUCCEED)
            r = checked(p, fno, ps2_mcard_setinfo(p->mcard[port], &slot_state(p, port, slot)->info, name, m->buf, flags));
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 0xf: { /* 0xe90 sceMcDelete(buf = {port, slot, flags, .., .., name}): export 13 */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4), flags = LW(p, buf + 8);
        char name[PS2_MC_SVRBUF - 0x14 + 1];
        svr_name(p, buf, name);
        int32_t r = check_card(p, port, slot);
        if (r == PS2_MC_RES_SUCCEED)
            r = checked(p, fno, ps2_mcard_delete(p->mcard[port], &slot_state(p, port, slot)->info, m->fh, (int)port, name, flags));
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 0x12: { /* 0xe64 sceMcGetEntSpace(buf = {port, slot, .., .., .., name}): export 23 */
        uint32_t port = LW(p, buf), slot = LW(p, buf + 4);
        char name[PS2_MC_SVRBUF - 0x14 + 1];
        svr_name(p, buf, name);
        int32_t r = check_card(p, port, slot);
        if (r == PS2_MC_RES_SUCCEED) r = checked(p, fno, ps2_mcard_entspace(p->mcard[port], &slot_state(p, port, slot)->info, name));
        SW(p, m->reply, (uint32_t)r);
        return m->reply;
    }
    case 0x10: case 0x11: case 0x14: case 0x33:
        fault(p, fno, "MCSERV: function not implemented yet");
    default:
        /* not in the module's dispatch (0x310): nothing is called and the reply
         * area (0x1290) keeps its previous contents */
        ++m->unknown;
        return m->reply;
    }
}
