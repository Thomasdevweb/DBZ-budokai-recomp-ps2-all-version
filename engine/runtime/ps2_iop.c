/* FR : Côté IOP natif : protocole SIF entre l'EE et les pilotes. */
/* Native IOP side of the SIF protocol (DEC-019): see ps2_iop.h. */
#include "runtime/ps2_iop.h"
#include "runtime/ps2_iop_cri.h"
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop_sdr.h"
#include "runtime/ps2_iop_mc.h"
#include "runtime/ps2_iop_pad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SIF command ids (system table, bit 31) and RPC packet fields */
#define CMD_CHANGE_SADDR 0x80000000u
#define CMD_SET_SREG 0x80000001u
#define CMD_INIT_CMD 0x80000002u
#define CMD_RESET 0x80000003u
#define CMD_RPC_END 0x80000008u
#define CMD_RPC_BIND 0x80000009u
#define CMD_RPC_CALL 0x8000000au
#define CMD_RPC_RDATA 0x8000000cu
#define SIF_DMA_INT_O 0x4u
#define CHCR_STR 0x100u
#define CIS5 (1u << 5)

enum { V0 = 2, A0 = 4, A1 = 5 }; /* GPR numbers */

#define SID_FILEIO 0x80000001u
#define SID_IOPHEAP 0x80000003u
#define SID_LOADFILE 0x80000006u
#define SID_CD_INIT 0x80000592u
#define SID_CD_SCMD 0x80000593u
#define SID_CD_NCMD 0x80000595u
#define SID_CD_SEARCH 0x80000597u
#define SID_CD_DISKREADY 0x8000059au
#define SID_CD_DISKREADY2 0x8000059cu /* newer libcdvd (Budokai 2 and 3, DEC-187) */

#define E_NOFILE (-203) /* loadfile / heap: file not found (to confirm: KE_NOFILE) */

static Ps2Iop* P(Ps2Ctx* c) { return (Ps2Iop*)((Ps2Kernel*)c->user)->ext_user; }

PS2_NORETURN static void iop_fault(Ps2Iop* p, uint32_t sid, uint32_t fno, const char* what) {
    p->fault_sid = sid;
    p->fault_fno = fno;
    p->fault_what = what;
    ps2_fault(p->c, PS2_FAULT_IOP, p->last_pc, sid);
}

/* ---- memory --------------------------------------------------------------- */
static uint8_t* ee_ptr(Ps2Iop* p, uint32_t a, uint32_t n) {
    uint32_t ph = ps2_phys(a);
    if ((a >> 28) == 7 || ph >= PS2_RAM_SIZE || n > PS2_RAM_SIZE - ph) ps2_fault(p->c, PS2_FAULT_ADDRESS, p->last_pc, a);
    return p->c->ram + ph;
}
static uint32_t iop_phys(Ps2Iop* p, uint32_t a, uint32_t n) {
    uint32_t ph = a & 0x1fffffffu;
    if (ph >= PS2_IOP_RAM_SIZE || n > PS2_IOP_RAM_SIZE - ph) iop_fault(p, a, n, "IOP address outside IOP RAM");
    return ph;
}
static uint32_t rd(const uint8_t* b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static void wr(uint8_t* b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint32_t iop_rd(Ps2Iop* p, uint32_t a) { return rd(p->ram + iop_phys(p, a, 4)); }
static void iop_wr(Ps2Iop* p, uint32_t a, uint32_t v) { wr(p->ram + iop_phys(p, a, 4), v); }
/* NUL-terminated string of at most max-1 characters in IOP memory; 0 if not terminated */
static int iop_str(Ps2Iop* p, uint32_t a, uint32_t max, char* out) {
    const uint8_t* s = p->ram + iop_phys(p, a, max);
    for (uint32_t i = 0; i < max; ++i) {
        out[i] = (char)s[i];
        if (!s[i]) return 1;
    }
    out[max - 1] = 0;
    return 0;
}
static uint32_t static_alloc(Ps2Iop* p, uint32_t size) {
    uint32_t a = p->static_top;
    p->static_top = (p->static_top + size + 63u) & ~63u;
    if (p->static_top > PS2_IOP_HEAP_BASE) iop_fault(p, 0, size, "IOP static area full");
    return a;
}

uint8_t* ps2_iop_mem(Ps2Iop* p, uint32_t a, uint32_t n) { return p->ram + iop_phys(p, a, n); }
uint8_t* ps2_iop_ee_mem(Ps2Iop* p, uint32_t a, uint32_t n) { return ee_ptr(p, a, n); }
uint32_t ps2_iop_static(Ps2Iop* p, uint32_t size) { return static_alloc(p, size); }
void ps2_iop_fault(Ps2Iop* p, uint32_t sid, uint32_t fno, const char* what) { iop_fault(p, sid, fno, what); }

/* ---- disc paths ------------------------------------------------------------ */
/* "cdrom0:\DIR\NAME.EXT;1" -> "/DIR/NAME.EXT"; 0 if not a disc path or unsafe */
static int disc_path(const char* in, char* out, size_t n) {
    const char* s = in;
    if (!strncmp(s, "cdrom0:", 7)) s += 7;
    else if (!strncmp(s, "cdrom:", 6)) s += 6;
    else if (in[0] != '\\' && in[0] != '/') return 0; /* sceCdSearchFile names start with a separator */
    size_t o = 0;
    if (*s != '\\' && *s != '/') { if (o + 1 >= n) return 0; out[o++] = '/'; }
    for (; *s && *s != ';'; ++s) {
        char ch = *s == '\\' ? '/' : *s;
        if ((unsigned char)ch < 0x20) return 0;
        if (ch == '/' && o && out[o - 1] == '/') continue; /* "\\\\USR\\..." of Budokai 2 and 3 (DEC-187) */
        if (o + 1 >= n) return 0;
        out[o++] = ch;
    }
    out[o] = 0;
    if (strstr(out, "/../") || strstr(out, "/./") || (o >= 3 && !strcmp(out + o - 3, "/..")) || out[o - 1] == '/') return 0;
    return 1;
}
static int disc_find(Ps2Iop* p, const char* program_path, uint32_t* lsn, uint32_t* size) {
    char path[256];
    if (!p->disc.find || !disc_path(program_path, path, sizeof path)) return 0;
    return p->disc.find(p->disc.user, path, lsn, size);
}

/* ---- EE <-> IOP transfers ---------------------------------------------------- */
static void flush_out(Ps2Iop* p) {
    while (p->nout && (p->sif_chcr[0] & CHCR_STR) && p->ee_pktbuf && !(p->hw->d_stat & CIS5)) {
        Ps2IopPacket* o = &p->out[0];
        memcpy(ee_ptr(p, p->ee_pktbuf, (o->size + 15u) & ~15u), o->data, (o->size + 15u) & ~15u);
        p->sif_chcr[0] &= ~CHCR_STR; /* one packet per arming: the EE handler re-arms the chain (to confirm) */
        p->hw->d_stat |= CIS5;
        ++p->replies;
        memmove(&p->out[0], &p->out[1], (size_t)(p->nout - 1) * sizeof p->out[0]);
        --p->nout;
        p->c->deadline = 0;
    }
}
/* Sends a command to the EE: extra data goes straight to its EE destination
 * (as the SIF0 DMA would), the packet waits until SIF0 is armed. */
static void send_cmd(Ps2Iop* p, uint32_t cid, uint8_t* pkt, uint32_t psize, const uint8_t* extra, uint32_t ee_dest, uint32_t esize) {
    if (p->nout == PS2_IOP_QUEUE) iop_fault(p, cid, 0, "IOP -> EE queue full");
    if (esize) memcpy(ee_ptr(p, ee_dest, esize), extra, esize);
    wr(pkt + 0, (psize & 0xffu) | esize << 8);
    wr(pkt + 4, esize ? ee_dest : 0);
    wr(pkt + 8, cid);
    Ps2IopPacket* o = &p->out[p->nout++];
    memset(o, 0, sizeof *o);
    o->size = psize;
    memcpy(o->data, pkt, psize);
    flush_out(p);
}

/* ---- RPC servers ------------------------------------------------------------- */
typedef uint32_t (*ServerFn)(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize);

static void put_result(Ps2Iop* p, uint32_t buf, uint32_t v) { iop_wr(p, buf, v); }

static uint32_t srv_loadfile(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)rsize;
    if (fno == 0xff) { /* version: 4 characters, read from the booted LOADFILE module (its "PsII" build tag) */
        if (!p->loadfile_version[0]) iop_fault(p, sid, fno, "loadfile version unknown (no IOPRP image booted: ROM modules are not available)");
        memcpy(p->ram + iop_phys(p, buf, 4), p->loadfile_version, 4);
        return buf;
    }
    if (fno != 0) iop_fault(p, sid, fno, "loadfile function"); /* only LoadModule (from a file) */
    if (ssize < 260) iop_fault(p, sid, fno, "loadfile: short request");
    char path[252];
    if (!iop_str(p, buf + 8, sizeof path, path)) { put_result(p, buf, (uint32_t)-1); return buf; }
    if (!strncmp(path, "cdrom", 5)) {
        uint32_t lsn, size;
        if (!disc_find(p, path, &lsn, &size)) {
            put_result(p, buf, (uint32_t)E_NOFILE);
            iop_wr(p, buf + 4, 0);
            return buf;
        }
    } else {
        iop_fault(p, sid, fno, "loadfile: path outside the disc (rom0:, host:)"); /* no console ROM in this project */
    }
    if (p->nmodules == PS2_IOP_MODULES) iop_fault(p, sid, fno, "loadfile: module table full");
    Ps2IopModule* m = &p->modules[p->nmodules++];
    memset(m, 0, sizeof *m);
    strncpy(m->path, path, sizeof m->path - 1);
    const char* base = path;
    for (const char* s = path; *s; ++s)
        if (*s == '\\' || *s == '/' || *s == ':') base = s + 1;
    size_t i = 0;
    for (; base[i] && base[i] != '.' && base[i] != ';' && i + 1 < sizeof m->name; ++i)
        m->name[i] = (char)(base[i] >= 'a' && base[i] <= 'z' ? base[i] - 32 : base[i]);
    m->id = p->next_module_id++;
    if (!strcmp(m->name, "CRI_ADXI")) { /* CRI ADX driver: native (DEC-020) */
        uint32_t nargs = iop_rd(p, buf); /* request: arg_len, modres, path[252], args[252] */
        if (nargs > 252) nargs = 252;
        char args[253] = {0};
        memcpy(args, p->ram + iop_phys(p, buf + 260, nargs), nargs);
        int32_t version = 7;
        uint32_t lsn, size;
        if (disc_find(p, path, &lsn, &size) && size && size <= (4u << 20)) { /* the module's own version text, read as data */
            uint32_t n = (size + 2047u) / 2048u;
            uint8_t* irx = malloc((size_t)n * 2048u);
            if (irx && p->disc.read(p->disc.user, lsn, n, irx)) version = ps2_iop_cri_version(irx, size);
            free(irx);
        }
        m->native = ps2_iop_cri_start_version(p, args, nargs, version);
    } else if (!strcmp(m->name, "SDRDRV")) { /* LIBSD remote access: native (DEC-022) */
        uint32_t nargs = iop_rd(p, buf);
        if (nargs > 252) nargs = 252;
        char args[253] = {0};
        memcpy(args, p->ram + iop_phys(p, buf + 260, nargs), nargs);
        m->native = ps2_iop_sdr_start(p, args, nargs);
    } else if (!strcmp(m->name, "PADMAN")) { /* pad driver: native (DEC-024) */
        uint32_t nargs = iop_rd(p, buf);
        if (nargs > 252) nargs = 252;
        char args[253] = {0};
        memcpy(args, p->ram + iop_phys(p, buf + 260, nargs), nargs);
        m->native = ps2_iop_pad_start(p, args, nargs);
    } else if (!strcmp(m->name, "MTAPMAN")) { /* multitap: native (DEC-187) */
        ps2_iop_mtap_start(p);
        m->native = 1;
    } else if (!strcmp(m->name, "MCSERV")) { /* memory card server: native (DEC-023) */
        m->native = ps2_iop_mc_start(p);
    } else if (!strcmp(m->name, "AMSOUND")) { /* the game's sound driver: native (DEC-021) */
        m->native = ps2_iop_am_start(p);
    } else {
        m->native = 0; /* no native counterpart */
        ++p->unsupported[PS2_IOPU_MODULE_NO_NATIVE];
    }
    put_result(p, buf, (uint32_t)m->id);
    iop_wr(p, buf + 4, 0); /* start result: resident (to confirm) */
    return buf;
}

static uint32_t heap_alloc(Ps2Iop* p, uint32_t size) {
    size = (size + 15u) & ~15u; /* to confirm: alignment of the IOP allocator */
    if (!size || p->nheap == PS2_IOP_HEAP_BLOCKS) return 0;
    uint32_t at = PS2_IOP_HEAP_BASE;
    int i = 0;
    for (; i <= p->nheap; ++i) {
        uint32_t end = i < p->nheap ? p->heap[i].addr : PS2_IOP_HEAP_END;
        if (end >= at && end - at >= size) break;
        if (i < p->nheap) at = p->heap[i].addr + p->heap[i].size;
    }
    if (i > p->nheap) return 0;
    memmove(&p->heap[i + 1], &p->heap[i], (size_t)(p->nheap - i) * sizeof p->heap[0]);
    p->heap[i].addr = at;
    p->heap[i].size = size;
    ++p->nheap;
    return at;
}
static int heap_free(Ps2Iop* p, uint32_t a) {
    a &= 0x1fffffffu;
    for (int i = 0; i < p->nheap; ++i)
        if (p->heap[i].addr == a) {
            memmove(&p->heap[i], &p->heap[i + 1], (size_t)(p->nheap - i - 1) * sizeof p->heap[0]);
            --p->nheap;
            return 1;
        }
    return 0;
}
uint32_t ps2_iop_heap_alloc(Ps2Iop* p, uint32_t size) { return heap_alloc(p, size); }
int ps2_iop_heap_free(Ps2Iop* p, uint32_t addr) { return heap_free(p, addr); }
static uint32_t srv_iopheap(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)ssize; (void)rsize;
    switch (fno) {
    case 1: put_result(p, buf, heap_alloc(p, iop_rd(p, buf))); return buf; /* alloc: address, 0 if no memory */
    case 2: /* free; -1 if the address is not a block (to confirm: error code) */
        put_result(p, buf, heap_free(p, iop_rd(p, buf)) ? 0u : (uint32_t)-1);
        return buf;
    case 3: { /* load a file into IOP memory */
        uint32_t a = iop_rd(p, buf);
        char path[252];
        uint32_t lsn, size;
        if (!iop_str(p, buf + 4, sizeof path, path) || !disc_find(p, path, &lsn, &size)) { put_result(p, buf, (uint32_t)E_NOFILE); return buf; }
        uint32_t ph = iop_phys(p, a, size);
        uint32_t n = (size + 2047u) / 2048u;
        uint8_t* tmp = malloc((size_t)n * 2048u);
        if (!tmp || !p->disc.read(p->disc.user, lsn, n, tmp)) { free(tmp); put_result(p, buf, (uint32_t)-1); return buf; }
        memcpy(p->ram + ph, tmp, size);
        free(tmp);
        put_result(p, buf, 0);
        return buf;
    }
    default: iop_fault(p, sid, fno, "IOP heap function");
    }
}

/* sceCdRead (N-command 1). Request (0x18 bytes, built at 0x10d35c in SLPS-25174):
 *  +0 lsn, +4 sectors, +8 EE buffer, +0xc mode {trycount, spindle, datapattern},
 *  +0x10 EE address of a 0x90-byte block {size1, size2, dest1, dest2, head[64],
 *  tail[64]} that the EE end function (0x10c2f8) copies to dest1 / dest2,
 *  +0x14 EE address of a word the EE zeroes before the call (not read back by the game ⚠,
 *  left untouched).
 * The sectors are read from the image straight into the EE buffer, whatever its
 * alignment, so the head and tail sizes are 0: the end function copies nothing.
 * The read completes at once ⚠ (drive timing is not modelled). Only 2048-byte
 * sectors (datapattern 0) are supported. */
static void cd_read(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf) {
    uint32_t lsn = iop_rd(p, buf), n = iop_rd(p, buf + 4), dst = iop_rd(p, buf + 8);
    uint32_t pattern = p->ram[iop_phys(p, buf + 0xe, 1)];
    uint32_t info = iop_rd(p, buf + 0x10);
    if (pattern != 0) iop_fault(p, sid, fno, "sceCdRead: sector size other than 2048 bytes");
    if (!p->disc.read) iop_fault(p, sid, fno, "sceCdRead: no disc");
    if (n == 0 || n > PS2_RAM_SIZE / 2048u) iop_fault(p, sid, fno, "sceCdRead: sector count");
    uint8_t* out = ee_ptr(p, dst, n * 2048u);
    if (!p->disc.read(p->disc.user, lsn, n, out)) iop_fault(p, sid, fno, "sceCdRead: sectors outside the image");
    memset(ee_ptr(p, info, 16), 0, 16); /* size1, size2, dest1, dest2 */
    ++p->cd_reads;
    p->cd_read_sectors += n;
}

/* sceCdReadClock (S-command 1). SLPS-25174's libcdvd (0x10d6d8, strings
 * "Libcdvd call Clock read 1/2") sends nothing, asks for a 16-byte reply,
 * copies the 8 bytes at +4 into the caller's clock and returns the word at +0.
 * Layout of those 8 bytes (sceCdCLOCK, ps2sdk read as documentation ⚠): stat,
 * second, minute, hour, pad, day, month, year, in BCD, year 2000 + yy. Result
 * 1 (done), stat 0. The time is the fixed start date plus the guest time. */
static uint8_t bcd(unsigned v) { return (uint8_t)((v / 10u) << 4 | v % 10u); }
void ps2_iop_clock_now(const Ps2Iop* p, unsigned f[6]) {
    int64_t t = (p->clock_epoch ? p->clock_epoch : PS2_IOP_CLOCK_DEFAULT_EPOCH) + (int64_t)(p->c->clock / PS2_EE_HZ);
    unsigned sec = (unsigned)(t % 60), min = (unsigned)(t / 60 % 60), hour = (unsigned)(t / 3600 % 24);
    int64_t days = t / 86400;
    unsigned year = 2000, month = 1;
    for (;;) {
        unsigned ylen = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 366u : 365u;
        if (days < ylen) break;
        days -= ylen;
        ++year;
    }
    static const unsigned mlen[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (;; ++month) {
        unsigned n = mlen[month - 1] + (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        if (days < n) break;
        days -= n;
    }
    f[0] = sec; f[1] = min; f[2] = hour; f[3] = (unsigned)days + 1u; f[4] = month; f[5] = year;
}
static void cd_clock(Ps2Iop* p, uint32_t buf) {
    unsigned f[6];
    ps2_iop_clock_now(p, f);
    uint8_t* b = ps2_iop_mem(p, buf, 16);
    memset(b, 0, 16);
    b[0] = 1;                                   /* result: done */
    b[4] = 0;                                   /* stat */
    b[5] = bcd(f[0]); b[6] = bcd(f[1]); b[7] = bcd(f[2]);
    b[9] = bcd(f[3]); b[10] = bcd(f[4]); b[11] = bcd(f[5] % 100u);
}

static uint32_t srv_cd(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)rsize;
    switch (sid) {
    case SID_CD_INIT:
        if (fno != 0) break;
        /* result, cdvdfsv version, cdvdman version, verbose (values to confirm) */
        iop_wr(p, buf, 1); iop_wr(p, buf + 4, 0); iop_wr(p, buf + 8, 0); iop_wr(p, buf + 12, 0);
        return buf;
    case SID_CD_SCMD:
        ++p->cd_scmd[fno & 0x3f];
        if (fno == 0x22) { put_result(p, buf, 1); return buf; } /* sceCdMmode: accepted */
        if (fno == 0x04) { put_result(p, buf, 0); return buf; } /* sceCdGetError: SCECdErNO */
        if (fno == 0x01) { cd_clock(p, buf); return buf; }       /* sceCdReadClock */
        /* sceCdStatus (identified by libcdvd's "status called" message in
         * SLPS-25174): the image is always in the drive, tray closed, reads
         * complete at once: SCECdStatPause (0x0a) ⚠ (Stop / Spin / Pause are
         * not told apart by the game, which tests only 1 open, -1, 0x20) */
        if (fno == 0x0c) { put_result(p, buf, 0x0a); return buf; }
        break;
    case SID_CD_NCMD:
        ++p->cd_ncmd[fno & 0x3f];
        /* N-command 14: sceCdDiskReady through the N-command server (SLPS-25174's
         * libcdvd, 0x10ca38: no send data, 4-byte reply; its sceCdRead skips the
         * read when it is 6, SCECdNotReady). The image is always ready. */
        if (fno == 0x0e) { put_result(p, buf, 2); return buf; } /* SCECdComplete */
        if (fno == 0x01 && ssize == 0x18) { /* sceCdRead, see cd_read */
            cd_read(p, sid, fno, buf);
            return buf;
        }
        break;
    case SID_CD_DISKREADY:
        if (fno == 0) { put_result(p, buf, 2); return buf; } /* SCECdComplete: the image is always ready */
        break;
    case SID_CD_DISKREADY2:
        /* sceCdDiskReady of the newer libcdvd (SLPS-25330, 0x1177f0): the wait
         * mode in 4 bytes, the same status back. Nothing to wait for here. */
        if (fno == 0 && ssize == 4) { put_result(p, buf, 2); return buf; }
        break;
    case SID_CD_SEARCH: {
        /* Three request layouts, told apart by the size libcdvd sends:
         *  292 bytes: sceCdlFILE (32) at +0, name (256) at +32, EE destination at +288;
         *  296 bytes (0x128, SLPS-25174's libcdvd, 0x10c718): sceCdlFILE (36) at +0,
         *  name at +0x24, destination at +0x124 (the request buffer itself; the EE
         *  copies 36 bytes from it);
         *  300 bytes (0x12c, SLPS-25330's libcdvd, 0x116dd8): the same, then the
         *  disc layer at +0x128. Only layer 0 (the image's own file system). */
        if (fno != 0 || (ssize != 292 && ssize != 0x128 && ssize != 0x12c)) break;
        int wide = ssize != 292;
        if (ssize == 0x12c && iop_rd(p, buf + 0x128) != 0) iop_fault(p, sid, fno, "sceCdSearchFile: second disc layer");
        uint32_t fsize = wide ? 36u : 32u;
        char name[256];
        uint32_t lsn, size;
        uint32_t dest = iop_rd(p, buf + fsize + 256);
        int ok = iop_str(p, buf + fsize, sizeof name, name) && disc_find(p, name, &lsn, &size);
        ++p->cd_searches;
        if (!ok) {
            ++p->cd_search_misses;
            snprintf(p->cd_last_miss, sizeof p->cd_last_miss, "%s", name);
        }
        if (ok) { /* sceCdlFILE: lsn, size, name[16], date[8] (date not provided: zero), then for
                   * the 36-byte layout one more word, written 0 ⚠ (meaning not established) */
            uint8_t f[36] = {0};
            wr(f, lsn);
            wr(f + 4, size);
            const char* base = name;
            for (const char* s = name; *s; ++s)
                if (*s == '\\' || *s == '/') base = s + 1;
            strncpy((char*)f + 8, base, 15);
            memcpy(ee_ptr(p, dest, fsize), f, fsize);
        }
        put_result(p, buf, ok ? 1u : 0u);
        return buf;
    }
    default: break;
    }
    iop_fault(p, sid, fno, "cdvdfsv function");
}

static uint32_t srv_none(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)buf; (void)ssize; (void)rsize;
    iop_fault(p, sid, fno, "RPC function without native implementation");
}

typedef struct Server {
    uint32_t sid, buf_size;
    ServerFn fn;
} Server;
/* Servers of the IOP boot modules (present after every boot). */
static const Server servers[] = {
    {SID_FILEIO, 0x500, srv_none},
    {SID_IOPHEAP, 0x100, srv_iopheap},
    {SID_LOADFILE, 0x200, srv_loadfile},
    {SID_CD_INIT, 0x10, srv_cd},
    {SID_CD_SCMD, 0x400, srv_cd},
    {SID_CD_NCMD, 0x400, srv_cd},
    {SID_CD_SEARCH, 0x130, srv_cd},
    {SID_CD_DISKREADY, 0x10, srv_cd},
    {SID_CD_DISKREADY2, 0x10, srv_cd},
};
static uint32_t srv_cri(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)sid; (void)rsize;
    return ps2_iop_cri_call(p, fno, buf, ssize);
}
static const Server cri_server = {PS2_CRI_SID, PS2_CRI_SVRBUF, srv_cri};
static const Server cri_server8 = {PS2_CRI_SID8, PS2_CRI_SVRBUF, srv_cri};
static uint32_t srv_am(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    uint32_t out = ps2_iop_am_call(p, fno, buf, ssize);
    if (!out && rsize) iop_fault(p, sid, fno, "AMSOUND: reply expected from a NULL buffer (to confirm)");
    return out;
}
static const Server am_server = {PS2_AM_SID, PS2_AM_SVRBUF, srv_am};
static uint32_t srv_sdr(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)sid; (void)rsize;
    return ps2_iop_sdr_call(p, fno, buf, ssize);
}
static const Server sdr_server = {PS2_SDR_SID, PS2_SDR_SVRBUF, srv_sdr};
static uint32_t srv_mc(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)sid; (void)rsize;
    return ps2_iop_mc_call(p, fno, buf, ssize);
}
static const Server mc_server = {PS2_MC_SID, PS2_MC_SVRBUF, srv_mc};
static uint32_t srv_pad(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)rsize;
    return ps2_iop_pad_call(p, sid, fno, buf, ssize);
}
static uint32_t srv_mtap(Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize, uint32_t rsize) {
    (void)sid; (void)rsize;
    return ps2_iop_mtap_call(p, fno, buf, ssize);
}
static const Server mtap_server = {PS2_MTAP_SID, 0x80, srv_mtap};
static const Server pad_server = {PS2_PAD_SID, PS2_PAD_SVRBUF, srv_pad};
static const Server pad_ext_server = {PS2_PAD_SID_EXT, PS2_PAD_SVRBUF, srv_pad};
static const Server* server_of_iop(Ps2Iop* p, uint32_t sid) {
    if (p->cri && sid == ps2_iop_cri_sid(p)) return p->cri->version >= 8 ? &cri_server8 : &cri_server; /* registered by CRI_ADXI.IRX */
    if (sid == PS2_AM_SID && p->am) return &am_server;    /* registered by AMSOUND.IRX */
    if (sid == PS2_SDR_SID && p->sdr) return &sdr_server; /* registered by SDRDRV.IRX */
    if (sid == PS2_MC_SID && p->mc) return &mc_server;    /* registered by MCSERV.IRX */
    if (sid == PS2_PAD_SID && p->pad) return &pad_server; /* registered by PADMAN.IRX */
    if (sid == PS2_PAD_SID_EXT && p->pad) return &pad_ext_server;
    if (sid == PS2_MTAP_SID && p->mtap.loaded) return &mtap_server; /* registered by MTAPMAN.IRX */
    for (size_t i = 0; i < sizeof servers / sizeof servers[0]; ++i)
        if (servers[i].sid == sid) return &servers[i];
    return NULL;
}

/* ---- command processing ------------------------------------------------------- */
static void rpc_end(Ps2Iop* p, const uint8_t* req, uint32_t kind, uint32_t sd, uint32_t buf, const uint8_t* extra, uint32_t ee_dest, uint32_t esize) {
    uint8_t r[64] = {0};
    memcpy(r + 0x10, req + 0x10, 12); /* rec_id, pkt_addr, rpc_id of the request */
    wr(r + 0x1c, rd(req + 0x1c));     /* client data (EE) */
    wr(r + 0x20, kind);
    wr(r + 0x24, sd);
    wr(r + 0x28, buf);
    wr(r + 0x2c, 0);                  /* cbuf */
    send_cmd(p, CMD_RPC_END, r, 0x30, extra, ee_dest, esize);
}

/* Version tags of the modules in a reset image: each Sony IOP module carries
 * "PsII" + name (8 characters, space padded) + version (4 characters). The
 * image is only read as data (DEC-019): nothing in it is executed. */
static void image_versions(Ps2Iop* p, uint32_t lsn, uint32_t size) {
    static const char tag[] = "PsIIloadfile";
    uint32_t n = (size + 2047u) / 2048u;
    uint8_t* img = size && size <= (8u << 20) ? malloc((size_t)n * 2048u) : NULL;
    if (!img || !p->disc.read(p->disc.user, lsn, n, img)) { free(img); iop_fault(p, CMD_RESET, 0, "IOP reset image unreadable"); }
    for (uint32_t i = 0; i + 16 <= size; ++i)
        if (!memcmp(img + i, tag, 12)) { memcpy(p->loadfile_version, img + i + 12, 4); break; }
    free(img);
}

static void reboot(Ps2Iop* p, const uint8_t* pkt) {
    uint32_t arglen = rd(pkt + 16);
    char arg[81] = {0};
    if (arglen > 80) arglen = 80;
    memcpy(arg, pkt + 24, arglen);
    const char* img = NULL;
    if (!strncmp(arg, "rom0:UDNL", 9)) {
        img = arg + 9;
        while (*img == ' ') ++img;
        if (!*img) img = NULL;
    } else if (arg[0]) {
        iop_fault(p, CMD_RESET, 0, "IOP reset argument other than rom0:UDNL [image]");
    }
    uint32_t lsn, size;
    if (img && !disc_find(p, img, &lsn, &size)) iop_fault(p, CMD_RESET, 0, "IOP reset image not found on the disc");
    memset(p->image, 0, sizeof p->image);
    memset(p->loadfile_version, 0, sizeof p->loadfile_version);
    if (img) {
        strncpy(p->image, img, sizeof p->image - 1);
        image_versions(p, lsn, size);
    }
    ++p->reboots;
    p->up = 0;
    p->boot_at = p->c->clock + p->reboot_cycles;
    /* a new IOP: no module loaded from the disc, no binding, empty heap and queues */
    p->nmodules = p->nbinds = p->nheap = p->nin = p->nout = 0;
    p->static_top = PS2_IOP_STATIC_BASE;
    p->ee_pktbuf = 0;
    memset(p->sregs, 0, sizeof p->sregs);
    free(p->cri);
    p->cri = NULL;
    ps2_iop_am_free(p->am);
    p->am = NULL;
    free(p->sdr);
    p->sdr = NULL;
    free(p->mc);
    p->mc = NULL;
    free(p->pad);
    p->pad = NULL;
    memset(&p->mtap, 0, sizeof p->mtap);
}

static void process(Ps2Iop* p, const Ps2IopPacket* in) {
    const uint8_t* q = in->data;
    uint32_t cid = rd(q + 8);
    ++p->commands;
    switch (cid) {
    case CMD_INIT_CMD:
        if (rd(q + 12) == 0) { p->ee_pktbuf = rd(q + 16); flush_out(p); }
        else { /* SifInitRpc asks the IOP to confirm RPC: SET_SREG(SIF_SREG_RPCINIT = 0, 1) (to confirm) */
            uint8_t r[32] = {0};
            wr(r + 16, 0);
            wr(r + 20, 1);
            send_cmd(p, CMD_SET_SREG, r, 24, NULL, 0, 0);
        }
        return;
    case CMD_CHANGE_SADDR: p->ee_pktbuf = rd(q + 16); flush_out(p); return;
    case CMD_SET_SREG: p->sregs[rd(q + 16) & 31u] = rd(q + 20); return;
    case CMD_RESET: reboot(p, q); return;
    case CMD_RPC_BIND: {
        uint32_t sid = rd(q + 0x20);
        const Server* s = server_of_iop(p, sid);
        if (!s) iop_fault(p, sid, 0, "RPC bind: no native server");
        Ps2IopBind* b = NULL;
        for (int i = 0; i < p->nbinds; ++i)
            if (p->binds[i].sid == sid) b = &p->binds[i];
        if (!b) {
            if (p->nbinds == PS2_IOP_BINDS) iop_fault(p, sid, 0, "RPC bind table full");
            b = &p->binds[p->nbinds++];
            b->sid = sid;
            b->sd = static_alloc(p, 0x44); /* server descriptor (its contents are not used by the EE) */
            b->buf = static_alloc(p, s->buf_size);
        }
        ++p->rpc_binds;
        rpc_end(p, q, CMD_RPC_BIND, b->sd, b->buf, NULL, 0, 0);
        return;
    }
    case CMD_RPC_CALL: {
        uint32_t fno = rd(q + 0x20), ssize = rd(q + 0x24), recvbuf = rd(q + 0x28), rsize = rd(q + 0x2c), rmode = rd(q + 0x30), sd = rd(q + 0x34);
        Ps2IopBind* b = NULL;
        for (int i = 0; i < p->nbinds; ++i)
            if (p->binds[i].sd == sd) b = &p->binds[i];
        if (!b) iop_fault(p, sd, fno, "RPC call: unknown server descriptor");
        const Server* s = server_of_iop(p, b->sid);
        if (ssize > s->buf_size) iop_fault(p, b->sid, fno, "RPC call: request larger than the server buffer");
        if (rmode == 0) ++p->unsupported[PS2_IOPU_RMODE0];
        ++p->rpc_calls;
        uint32_t out = s->fn(p, b->sid, fno, b->buf, ssize, rsize);
        const uint8_t* data = rsize ? p->ram + iop_phys(p, out, rsize) : NULL;
        rpc_end(p, q, CMD_RPC_CALL, b->sd, b->buf, data, recvbuf, rsize);
        return;
    }
    default:
        iop_fault(p, cid, 0, "SIF command without native implementation"); /* includes RPC_RDATA */
    }
}

/* ---- kernel extension ---------------------------------------------------------- */
static uint64_t next_event(void* user) {
    Ps2Iop* p = user;
    if (!p->up) return p->boot_at;
    return p->nin ? p->in[0].due : UINT64_MAX;
}
static void poll(Ps2Ctx* c, void* user) {
    Ps2Iop* p = user;
    if (!p->up && c->clock >= p->boot_at) {
        p->up = 1;
        p->smcom = PS2_IOP_CMD_BUF;
        p->smflg |= PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT | PS2_SIF_STAT_BOOTEND;
    }
    while (p->up && p->nin && p->in[0].due <= c->clock) {
        Ps2IopPacket pk = p->in[0];
        memmove(&p->in[0], &p->in[1], (size_t)(p->nin - 1) * sizeof p->in[0]);
        --p->nin;
        process(p, &pk);
    }
    while (p->up && p->cri && p->cri->last_vblank != p->k->vblank_count) { /* the driver's loop: once per VBLANK */
        ++p->cri->last_vblank;
        ps2_iop_cri_tick(p);
    }
    while (p->up && p->pad && p->pad->last_vblank != p->k->vblank_count) { /* PADMAN's VBLANK loop (0x92c) */
        ++p->pad->last_vblank;
        ps2_iop_pad_vblank(p);
    }
    flush_out(p);
}

static uint32_t get_reg(Ps2Iop* p, uint32_t r) {
    switch (r) {
    case 1: return p->mscom;
    case 2: return p->smcom;
    case 3: return p->msflg;
    case 4: return p->smflg;
    default:
        if ((r & 0xffffffe0u) == 0x80000000u) return p->sysreg[r & 31u];
        ++p->unsupported[PS2_IOPU_REG];
        return 0;
    }
}
static void set_reg(Ps2Iop* p, uint32_t r, uint32_t v) {
    switch (r) {
    case 1: p->mscom = v; return;
    case 3: p->msflg |= v; return;  /* EE writes set MSFLG bits (to confirm) */
    case 4: p->smflg &= ~v; return; /* EE writes clear SMFLG bits (to confirm) */
    default:
        if ((r & 0xffffffe0u) == 0x80000000u) { p->sysreg[r & 31u] = v; return; }
        ++p->unsupported[PS2_IOPU_REG]; /* SMCOM (2) is written by the IOP only */
    }
}

static void set_dma(Ps2Iop* p, uint32_t list, int32_t count) {
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* t = ee_ptr(p, list + 16u * (uint32_t)i, 16);
        uint32_t src = rd(t), dest = rd(t + 4), size = (rd(t + 8) + 15u) & ~15u, attr = rd(t + 12); /* whole quadwords (to confirm) */
        uint32_t d = iop_phys(p, dest, size);
        memcpy(p->ram + d, ee_ptr(p, src, size), size);
        ++p->transfers;
        p->transfer_bytes += size;
        if (attr & SIF_DMA_INT_O) { /* interrupt on the IOP: a command packet has arrived at dest */
            if (!p->up) { ++p->unsupported[PS2_IOPU_DROPPED]; continue; }
            if (p->nin == PS2_IOP_QUEUE) iop_fault(p, 0, 0, "EE -> IOP queue full");
            Ps2IopPacket* in = &p->in[p->nin++];
            memset(in, 0, sizeof *in);
            in->due = p->c->clock;
            in->size = p->ram[d] ? p->ram[d] : 16u;
            if (in->size > sizeof in->data) iop_fault(p, rd(p->ram + d + 8), in->size, "SIF packet larger than 128 bytes");
            memcpy(in->data, p->ram + d, in->size);
        }
    }
}

static int ext_syscall(Ps2Ctx* c, void* user, int32_t n, uint32_t pc) {
    Ps2Iop* p = user;
    int32_t s = n < 0 ? -n : n;
    p->last_pc = pc;
    switch (s) {
    case 0x6b: p->sif_chcr[0] &= ~CHCR_STR; c->gpr[V0][0] = 0; return 1;            /* sceSifStopDma */
    case 0x76: c->gpr[V0][0] = ps2_sext32((uint32_t)-1); return 1;                  /* sceSifDmaStat: transfers complete at once (to confirm: < 0 = done) */
    case 0x77: {                                                                     /* sceSifSetDma(list, count) */
        int32_t count = (int32_t)(uint32_t)c->gpr[A1][0];
        if (count <= 0) { c->gpr[V0][0] = 0; return 1; }
        set_dma(p, (uint32_t)c->gpr[A0][0], count);
        p->next_trid = (p->next_trid + 1u) & 0xffffu;
        if (!p->next_trid) p->next_trid = 1;
        c->gpr[V0][0] = p->next_trid;
        return 1;
    }
    case 0x78: p->sif_chcr[0] |= CHCR_STR; flush_out(p); c->gpr[V0][0] = 0; return 1; /* sceSifSetDChain: SIF0 armed */
    case 0x79: {                                                                     /* sceSifSetReg(reg, value): previous value (to confirm) */
        if (n < 0) return 0;
        uint32_t r = (uint32_t)c->gpr[A0][0], old = get_reg(p, r);
        set_reg(p, r, (uint32_t)c->gpr[A1][0]);
        c->gpr[V0][0] = ps2_sext32(old);
        return 1;
    }
    case 0x7a:                                                                       /* sceSifGetReg(reg) */
        if (n < 0) return 0;
        c->gpr[V0][0] = ps2_sext32(get_reg(p, (uint32_t)c->gpr[A0][0]));
        return 1;
    default: return 0;
    }
}

/* ---- registers ------------------------------------------------------------------ */
static int sif_chan(uint32_t phys, int* ch, int* reg) {
    uint32_t base = phys & ~0x3ffu, off = phys & 0x3ffu;
    if (base == PS2_HW_D5_CHCR) *ch = 0;
    else if (base == PS2_HW_D6_CHCR) *ch = 1;
    else if (base == PS2_HW_D7_CHCR) *ch = 2;
    else return 0;
    if (off > 0x30u || (off & 15u)) return 0;
    *reg = (int)(off >> 4);
    return 1;
}
static int io_store(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc) {
    Ps2Iop* p = P(c);
    int ch, reg;
    if (size == 4 && sif_chan(phys, &ch, &reg)) {
        uint32_t* r[4] = {&p->sif_chcr[ch], &p->sif_madr[ch], &p->sif_qwc[ch], &p->sif_tadr[ch]};
        if (reg == 0 && (v & CHCR_STR) && !(p->sif_chcr[ch] & CHCR_STR)) ++p->unsupported[PS2_IOPU_SIF_CHCR];
        *r[reg] = (uint32_t)v;
        return 1;
    }
    if (size == 4 && phys >= PS2_SIF_MSCOM && phys <= PS2_SIF_SMFLG && !(phys & 15u)) {
        set_reg(p, 1u + ((phys - PS2_SIF_MSCOM) >> 4), (uint32_t)v);
        return 1;
    }
    return p->prev_store ? p->prev_store(c, phys, size, v, pc) : 0;
}
static int io_load(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc) {
    Ps2Iop* p = P(c);
    int ch, reg;
    if (size == 4 && sif_chan(phys, &ch, &reg)) {
        uint32_t r[4] = {p->sif_chcr[ch], p->sif_madr[ch], p->sif_qwc[ch], p->sif_tadr[ch]};
        *v = r[reg];
        return 1;
    }
    if (size == 4 && phys >= PS2_SIF_MSCOM && phys <= PS2_SIF_SMFLG && !(phys & 15u)) {
        *v = get_reg(p, 1u + ((phys - PS2_SIF_MSCOM) >> 4));
        return 1;
    }
    return p->prev_load ? p->prev_load(c, phys, size, v, pc) : 0;
}

int ps2_iop_install(Ps2Ctx* c, Ps2Kernel* k, Ps2Hw* hw, Ps2Iop* p) {
    if (!c || !k || !hw || c->user != k) return 0;
    p->ram = calloc(PS2_IOP_RAM_SIZE, 1);
    if (!p->ram) return 0;
    p->c = c;
    p->k = k;
    p->hw = hw;
    if (!p->reboot_cycles) p->reboot_cycles = PS2_EE_HZ / 10u;
    /* booted by the console before the program: command buffer published, flags set (to confirm) */
    p->up = 1;
    p->smcom = PS2_IOP_CMD_BUF;
    p->smflg = PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT | PS2_SIF_STAT_BOOTEND;
    p->static_top = PS2_IOP_STATIC_BASE;
    p->next_module_id = 1;
    k->ext_user = p;
    k->ext_syscall = ext_syscall;
    k->ext_next_event = next_event;
    k->ext_poll = poll;
    p->prev_store = c->io_store;
    p->prev_load = c->io_load;
    c->io_store = io_store;
    c->io_load = io_load;
    return 1;
}

void ps2_iop_free(Ps2Iop* p) {
    free(p->cri);
    p->cri = NULL;
    ps2_iop_am_free(p->am);
    p->am = NULL;
    free(p->sdr);
    p->sdr = NULL;
    free(p->mc);
    p->mc = NULL;
    free(p->pad);
    p->pad = NULL;
    free(p->ram);
    p->ram = NULL;
}
