/* FR : VIF1 : décodage des commandes qui alimentent le VU1. */
/* See ps2_vif.h. VIF code layout: bits 0..15 IMMEDIATE, 16..23 NUM,
 * 24..30 CMD, 31 interrupt (ps2tek, VIF commands). */
#include "runtime/ps2_vif.h"

#include "graphics/ps2_gs.h"

void ps2_vif1_init(Ps2Vif1* f, Ps2Vu* vu, struct Ps2Gs* gs) {
    memset(f, 0, sizeof *f);
    f->vu = vu;
    f->gs = gs;
}

/* MSCAL/MSCALF/MSCNT: TOP and ITOP take the values prepared for this run,
 * then the double buffer flips: TOPS = BASE (DBF 0) or BASE + OFST (DBF 1).
 * (Order deduced from the register descriptions, to confirm.) */
static void start(Ps2Vif1* f, uint32_t pc) {
    f->top = f->tops;
    f->itop = f->itops;
    f->vu->top = f->top;
    f->vu->itop = f->itop;
    f->dbf ^= 1u;
    f->tops = f->dbf ? (f->base + f->ofst) & 0x3ffu : f->base;
    ++f->starts;
    ps2_vu1_start(f->vu, pc);
}

static void unpack_setup(Ps2Vif1* f, uint32_t cmd, uint32_t num, uint32_t imm) {
    uint32_t vn = ((cmd >> 2) & 3u) + 1u, vl = cmd & 3u, count = num ? num : 256u;
    uint32_t bits = vl == 3 ? 0 : 32u >> vl; /* V4-5 (vl 3, vn 4): 16 bits per vector */
    uint64_t total = vl == 3 ? (uint64_t)count * 16u : (uint64_t)count * vn * bits;
    f->left = (uint32_t)((total + 31u) / 32u);
    f->up_vn = vn;
    f->up_bits = bits;
    f->up_count = bits ? count : 0; /* unsupported format: data consumed, nothing written */
    if (!bits) ++f->unsupported[PS2_VIFU_UNPACK_FMT];
    if (cmd & 0x10u) ++f->unsupported[PS2_VIFU_UNPACK_MASK];
    if (f->mode & 3u) ++f->unsupported[PS2_VIFU_UNPACK_MODE];
    if ((f->cycle & 0xffu) != ((f->cycle >> 8) & 0xffu)) ++f->unsupported[PS2_VIFU_UNPACK_CYCLE];
    f->up_signed = !((imm >> 14) & 1u);
    f->up_addr = (imm & 0x3ffu) + (((imm >> 15) & 1u) ? f->tops : 0u);
    f->up_lane = 0;
    f->up_acc = 0;
    f->up_nacc = 0;
}

static void unpack_word(Ps2Vif1* f, uint32_t w) {
    /* words past the last vector are never read: not accumulated (the shift
     * would reach 64 bits). FR : les mots après le dernier vecteur ne sont
     * jamais lus ; on ne les accumule pas (décalage de 64 bits interdit). */
    if (f->up_count) {
        f->up_acc |= (uint64_t)w << f->up_nacc;
        f->up_nacc += 32u;
    }
    const uint32_t b = f->up_bits;
    while (f->up_count && f->up_nacc >= b) {
        uint32_t x = (uint32_t)(f->up_acc & ((UINT64_C(1) << b) - 1u));
        f->up_acc = b == 32 ? f->up_acc >> 32 : f->up_acc >> b;
        f->up_nacc -= b;
        if (b < 32 && f->up_signed && (x >> (b - 1u))) x |= ~((1u << b) - 1u);
        f->up_vec[f->up_lane++] = x;
        if (f->up_lane < f->up_vn) continue;
        uint8_t* q = ps2_vu_qw(f->vu, f->up_addr);
        /* S: one value to xyzw; V2/V3: the missing fields are left as they are
         * (undefined on hardware) */
        uint32_t lanes = f->up_vn == 1 ? 4u : f->up_vn;
        for (uint32_t k = 0; k < lanes; ++k) ps2_vu_wr32(q + 4 * k, f->up_vec[f->up_vn == 1 ? 0 : k]);
        f->up_lane = 0;
        ++f->up_addr;
        --f->up_count;
        ++f->unpacked;
    }
    if (f->left == 1) { f->up_acc = 0; f->up_nacc = 0; } /* padding to 32 bits */
}

/* Returns 0 for an undefined command. */
static int command(Ps2Vif1* f, uint32_t w) {
    const uint32_t cmd = (w >> 24) & 0x7fu, num = (w >> 16) & 0xffu, imm = w & 0xffffu;
    ++f->commands;
    if (w >> 31) ++f->unsupported[PS2_VIFU_IRQ];
    f->code = w;
    f->pos = 0;
    if ((cmd & 0x60u) == 0x60u) { unpack_setup(f, cmd, num, imm); return 1; }
    switch (cmd) {
    case 0x00: break;                                             /* NOP */
    case 0x01: f->cycle = imm; break;                             /* STCYCL: CL bits 0..7, WL 8..15 */
    case 0x02: f->ofst = imm & 0x3ffu; f->dbf = 0; f->tops = f->base; break; /* OFFSET */
    case 0x03: f->base = imm & 0x3ffu; break;                     /* BASE */
    case 0x04: f->itops = imm & 0x3ffu; break;                    /* ITOP */
    case 0x05: f->mode = imm & 3u; break;                         /* STMOD */
    case 0x06: f->mskpath3 = (imm >> 15) & 1u; break;             /* MSKPATH3 (no PATH3 concurrency natively) */
    case 0x07: f->mark = imm; break;                              /* MARK */
    case 0x10: case 0x11: case 0x13: break;                       /* FLUSHE/FLUSH/FLUSHA: VU1 and paths already idle */
    case 0x14: case 0x15: start(f, imm * 8u); break;              /* MSCAL / MSCALF */
    case 0x17: start(f, f->vu->tpc); break;                       /* MSCNT */
    case 0x20: f->left = 1; break;                                /* STMASK */
    case 0x30: case 0x31: f->left = 4; break;                     /* STROW / STCOL */
    case 0x4a: f->left = 2u * (num ? num : 256u); f->up_addr = imm; break; /* MPG: address in instructions */
    case 0x50: case 0x51:                                         /* DIRECT / DIRECTHL */
        f->left = 4u * (imm ? imm : 65536u);
        if (f->words_in % 4u) ++f->unsupported[PS2_VIFU_ALIGN];
        break;
    default: ++f->unsupported[PS2_VIFU_CMD]; return 0;
    }
    return 1;
}

static void data(Ps2Vif1* f, uint32_t w) {
    const uint32_t cmd = (f->code >> 24) & 0x7fu;
    if ((cmd & 0x60u) == 0x60u) { unpack_word(f, w); return; }
    switch (cmd) {
    case 0x20: f->mask = w; break;
    case 0x30: f->row[f->pos] = w; break;
    case 0x31: f->col[f->pos] = w; break;
    case 0x4a:
        f->buf[f->pos & 1u] = w;
        if (f->pos & 1u) {
            uint8_t ins[8];
            ps2_vu_wr32(ins, f->buf[0]);
            ps2_vu_wr32(ins + 4, f->buf[1]);
            ps2_vu1_mpg(f->vu, f->up_addr++, ins, 1);
            ++f->mpg_insns;
        }
        break;
    default: /* DIRECT */
        f->buf[f->pos & 3u] = w;
        if ((f->pos & 3u) == 3u) {
            uint8_t q[16];
            for (unsigned k = 0; k < 4; ++k) ps2_vu_wr32(q + 4 * k, f->buf[k]);
            if (f->gif_out) { int ended; f->gif_out(f->gif_user, q, 1, &ended); }
            else if (f->gs) ps2_gs_gif(f->gs, q, 1);
            ++f->direct_qwords;
        }
        break;
    }
}

void ps2_vif1_words(Ps2Vif1* f, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        uint32_t w = ps2_vu_rd32(p + 4 * i);
        ++f->words_in;
        if (f->left == 0) {
            if (!command(f, w)) return; /* the rest of the transfer cannot be decoded */
            continue;
        }
        data(f, w);
        ++f->pos;
        --f->left;
    }
}

/* Data runs that need no per-word work: at most `avail` words of p, the
 * command's data only. Returns the words taken (0: none, go word by word). */
static size_t data_run(Ps2Vif1* f, const uint8_t* p, size_t avail) {
    const uint32_t cmd = (f->code >> 24) & 0x7fu;
    size_t k = 0;
    if (cmd == 0x50 || cmd == 0x51) {                    /* DIRECT: whole quadwords */
        if (f->pos & 3u) return 0;
        size_t nq = (avail < f->left ? avail : f->left) / 4u;
        if (!nq) return 0;
        if (f->gif_out) { int ended; for (size_t i = 0; i < nq;) i += f->gif_out(f->gif_user, p + 16u * i, nq - i, &ended); }
        else if (f->gs) ps2_gs_gif(f->gs, p, nq);
        f->direct_qwords += nq;
        k = 4u * nq;
    } else if (cmd == 0x4a) {                            /* MPG: whole instructions */
        if (f->pos & 1u) return 0;
        size_t ni = (avail < f->left ? avail : f->left) / 2u;
        if (!ni) return 0;
        ps2_vu1_mpg(f->vu, f->up_addr, p, (uint32_t)ni);
        f->up_addr += (uint32_t)ni;
        f->mpg_insns += ni;
        k = 2u * ni;
    } else if ((cmd & 0x6fu) == 0x6cu) {                 /* UNPACK V4-32 (mask bit ignored, as word by word) */
        if (f->up_lane || f->up_nacc || f->up_bits != 32u || f->up_vn != 4u) return 0;
        size_t nv = (avail < f->left ? avail : f->left) / 4u;
        if (nv > f->up_count) nv = f->up_count;
        for (size_t i = 0; i < nv; ++i) memcpy(ps2_vu_qw(f->vu, f->up_addr++), p + 16u * i, 16);
        f->up_count -= (uint32_t)nv;
        f->unpacked += nv;
        k = 4u * nv;
    }
    if (!k) return 0;
    f->words_in += k;
    f->pos += (uint32_t)k;
    f->left -= (uint32_t)k;
    return k;
}

void ps2_vif1_qwords(Ps2Vif1* f, const uint8_t* q, size_t n) {
    const size_t words = 4u * n;
    size_t i = 0;
    while (i < words) {
        if (f->left) {
            size_t k = data_run(f, q + 4u * i, words - i);
            if (k) { i += k; continue; }
        }
        uint32_t w = ps2_vu_rd32(q + 4u * i);
        ++f->words_in;
        ++i;
        if (f->left == 0) {
            if (!command(f, w)) i = (i + 3u) & ~(size_t)3u; /* the rest of this quadword cannot be decoded */
            continue;
        }
        data(f, w);
        ++f->pos;
        --f->left;
    }
}

/* ---- memory-mapped registers -------------------------------------------- */
int ps2_vif1_reg_read(const Ps2Vif1* f, uint32_t off, uint32_t* v) {
    switch (off) {
    case 0x00: *v = (f->left ? 1u : 0u) | (f->dbf & 1u) << 7; return 1; /* STAT (to confirm: VPS while waiting) */
    case 0x10: *v = 0; return 1;                                         /* FBRST: write only */
    case 0x20: *v = f->err; return 1;
    case 0x30: *v = f->mark; return 1;
    case 0x40: *v = f->cycle; return 1;
    case 0x50: *v = f->mode; return 1;
    case 0x60: *v = f->left; return 1;                                   /* NUM: data words still expected (to confirm: unit) */
    case 0x70: *v = f->mask; return 1;
    case 0x80: *v = f->code; return 1;
    case 0x90: *v = f->itops; return 1;
    case 0xa0: *v = f->base; return 1;
    case 0xb0: *v = f->ofst; return 1;
    case 0xc0: *v = f->tops; return 1;
    case 0xd0: *v = f->itop; return 1;
    case 0xe0: *v = f->top; return 1;
    default:
        if (off >= 0x100 && off <= 0x170 && !(off & 15u)) {
            uint32_t i = (off - 0x100) >> 4;
            *v = i < 4 ? f->row[i] : f->col[i - 4];
            return 1;
        }
        return 0;
    }
}

int ps2_vif1_reg_write(Ps2Vif1* f, uint32_t off, uint32_t v) {
    switch (off) {
    case 0x10: /* FBRST */
        if (v & 1u) { /* RST */
            f->code = f->left = f->pos = 0;
            f->words_in = 0;
            f->up_count = f->up_nacc = f->up_lane = 0;
            f->up_acc = 0;
        }
        if (v & 6u) ++f->unsupported[PS2_VIFU_FBRST];
        return 1;
    case 0x20: f->err = v & 7u; return 1;
    case 0x30: f->mark = v & 0xffffu; return 1;
    default: return 0;
    }
}
