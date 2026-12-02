// FR : Décodage des instructions du processeur R5900 (Emotion Engine).
#include "ee/ee_isa.hpp"

#include <array>

namespace ps2::ee {
namespace {

constexpr std::array<OpInfo, static_cast<std::size_t>(Op::Count)> kInfo = [] {
    using namespace flag;
    std::array<OpInfo, static_cast<std::size_t>(Op::Count)> t{};
    t[0] = {".word", Fmt::None, 0};
    std::size_t i = 1;
#define X(name, mn, fmt, fl) t[i++] = {mn, Fmt::fmt, static_cast<std::uint32_t>(fl)};
#include "ee/ee_ops.def"
#undef X
    return t;
}();

// Op enumerators (e.g. Op::LD) would clash with flag::LD above, so the
// enumerators are only brought into scope after the info table.
using enum Op;

// Lookup tables, indexed by the relevant selector field. Invalid = reserved.
constexpr Op kPrimary[64] = {
    Invalid, Invalid, J, JAL, BEQ, BNE, BLEZ, BGTZ,                 // 0x00 (SPECIAL/REGIMM handled apart)
    ADDI, ADDIU, SLTI, SLTIU, ANDI, ORI, XORI, LUI,                 // 0x08
    Invalid, Invalid, Invalid, Invalid, BEQL, BNEL, BLEZL, BGTZL,   // 0x10 (COP0/1/2 handled apart)
    DADDI, DADDIU, LDL, LDR, Invalid, Invalid, LQ, SQ,              // 0x18 (MMI handled apart)
    LB, LH, LWL, LW, LBU, LHU, LWR, LWU,                            // 0x20
    SB, SH, SWL, SW, SDL, SDR, SWR, CACHE,                          // 0x28
    Invalid, LWC1, Invalid, PREF, Invalid, Invalid, LQC2, LD,       // 0x30
    Invalid, SWC1, Invalid, Invalid, Invalid, Invalid, SQC2, SD,    // 0x38
};

constexpr Op kSpecial[64] = {
    SLL, Invalid, SRL, SRA, SLLV, Invalid, SRLV, SRAV,              // 0x00
    JR, JALR, MOVZ, MOVN, SYSCALL, BREAK, Invalid, SYNC,            // 0x08
    MFHI, MTHI, MFLO, MTLO, DSLLV, Invalid, DSRLV, DSRAV,           // 0x10
    MULT, MULTU, DIV, DIVU, Invalid, Invalid, Invalid, Invalid,     // 0x18
    ADD, ADDU, SUB, SUBU, AND, OR, XOR, NOR,                        // 0x20
    MFSA, MTSA, SLT, SLTU, DADD, DADDU, DSUB, DSUBU,                // 0x28
    TGE, TGEU, TLT, TLTU, TEQ, Invalid, TNE, Invalid,               // 0x30
    DSLL, Invalid, DSRL, DSRA, DSLL32, Invalid, DSRL32, DSRA32,     // 0x38
};

constexpr Op kRegimm[32] = {
    BLTZ, BGEZ, BLTZL, BGEZL, Invalid, Invalid, Invalid, Invalid,
    TGEI, TGEIU, TLTI, TLTIU, TEQI, Invalid, TNEI, Invalid,
    BLTZAL, BGEZAL, BLTZALL, BGEZALL, Invalid, Invalid, Invalid, Invalid,
    MTSAB, MTSAH, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,
};

constexpr Op kMmi[64] = {
    MADD, MADDU, Invalid, Invalid, PLZCW, Invalid, Invalid, Invalid,         // 0x00
    Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,  // 0x08 (MMI0/MMI2 apart)
    MFHI1, MTHI1, MFLO1, MTLO1, Invalid, Invalid, Invalid, Invalid,          // 0x10
    MULT1, MULTU1, DIV1, DIVU1, Invalid, Invalid, Invalid, Invalid,          // 0x18
    MADD1, MADDU1, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,     // 0x20
    Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,  // 0x28 (MMI1/MMI3 apart)
    PMFHL, PMTHL, Invalid, Invalid, PSLLH, Invalid, PSRLH, PSRAH,            // 0x30
    Invalid, Invalid, Invalid, Invalid, PSLLW, Invalid, PSRLW, PSRAW,        // 0x38
};

constexpr Op kMmi0[32] = {
    PADDW, PSUBW, PCGTW, PMAXW, PADDH, PSUBH, PCGTH, PMAXH,
    PADDB, PSUBB, PCGTB, Invalid, Invalid, Invalid, Invalid, Invalid,
    PADDSW, PSUBSW, PEXTLW, PPACW, PADDSH, PSUBSH, PEXTLH, PPACH,
    PADDSB, PSUBSB, PEXTLB, PPACB, Invalid, Invalid, PEXT5, PPAC5,
};

constexpr Op kMmi1[32] = {
    Invalid, PABSW, PCEQW, PMINW, PADSBH, PABSH, PCEQH, PMINH,
    Invalid, Invalid, PCEQB, Invalid, Invalid, Invalid, Invalid, Invalid,
    PADDUW, PSUBUW, PEXTUW, Invalid, PADDUH, PSUBUH, PEXTUH, Invalid,
    PADDUB, PSUBUB, PEXTUB, QFSRV, Invalid, Invalid, Invalid, Invalid,
};

constexpr Op kMmi2[32] = {
    PMADDW, Invalid, PSLLVW, PSRLVW, PMSUBW, Invalid, Invalid, Invalid,
    PMFHI, PMFLO, PINTH, Invalid, PMULTW, PDIVW, PCPYLD, Invalid,
    PMADDH, PHMADH, PAND, PXOR, PMSUBH, PHMSBH, Invalid, Invalid,
    Invalid, Invalid, PEXEH, PREVH, PMULTH, PDIVBW, PEXEW, PROT3W,
};

constexpr Op kMmi3[32] = {
    PMADDUW, Invalid, Invalid, PSRAVW, Invalid, Invalid, Invalid, Invalid,
    PMTHI, PMTLO, PINTEH, Invalid, PMULTUW, PDIVUW, PCPYUD, Invalid,
    Invalid, Invalid, POR, PNOR, Invalid, Invalid, Invalid, Invalid,
    Invalid, Invalid, PEXCH, PCPYH, Invalid, Invalid, PEXCW, Invalid,
};

constexpr Op kFpuS[64] = {
    ADD_S, SUB_S, MUL_S, DIV_S, SQRT_S, ABS_S, MOV_S, NEG_S,               // 0x00
    Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,
    Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, RSQRT_S, Invalid, // 0x10
    ADDA_S, SUBA_S, MULA_S, Invalid, MADD_S, MSUB_S, MADDA_S, MSUBA_S,     // 0x18
    Invalid, Invalid, Invalid, Invalid, CVT_W_S, Invalid, Invalid, Invalid, // 0x20
    MAX_S, MIN_S, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,     // 0x28
    C_F_S, Invalid, C_EQ_S, Invalid, C_LT_S, Invalid, C_LE_S, Invalid,      // 0x30
    Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,
};

constexpr Op kVuSpecial1[64] = {
    VADDBC, VADDBC, VADDBC, VADDBC, VSUBBC, VSUBBC, VSUBBC, VSUBBC,         // 0x00
    VMADDBC, VMADDBC, VMADDBC, VMADDBC, VMSUBBC, VMSUBBC, VMSUBBC, VMSUBBC, // 0x08
    VMAXBC, VMAXBC, VMAXBC, VMAXBC, VMINIBC, VMINIBC, VMINIBC, VMINIBC,     // 0x10
    VMULBC, VMULBC, VMULBC, VMULBC, VMULQ, VMAXI, VMULI, VMINII,            // 0x18
    VADDQ, VMADDQ, VADDI, VMADDI, VSUBQ, VMSUBQ, VSUBI, VMSUBI,             // 0x20
    VADD, VMADD, VMUL, VMAX, VSUB, VMSUB, VOPMSUB, VMINI,                   // 0x28
    VIADD, VISUB, VIADDI, Invalid, VIAND, VIOR, Invalid, Invalid,           // 0x30
    VCALLMS, VCALLMSR, Invalid, Invalid, Invalid, Invalid, Invalid, Invalid,// 0x38 (0x3C-0x3F: special2)
};

constexpr Op kVuSpecial2[128] = {
    VADDABC, VADDABC, VADDABC, VADDABC, VSUBABC, VSUBABC, VSUBABC, VSUBABC,         // 0x00
    VMADDABC, VMADDABC, VMADDABC, VMADDABC, VMSUBABC, VMSUBABC, VMSUBABC, VMSUBABC, // 0x08
    VITOF0, VITOF4, VITOF12, VITOF15, VFTOI0, VFTOI4, VFTOI12, VFTOI15,             // 0x10
    VMULABC, VMULABC, VMULABC, VMULABC, VMULAQ, VABS, VMULAI, VCLIPW,               // 0x18
    VADDAQ, VMADDAQ, VADDAI, VMADDAI, VSUBAQ, VMSUBAQ, VSUBAI, VMSUBAI,             // 0x20
    VADDA, VMADDA, VMULA, Invalid, VSUBA, VMSUBA, VOPMULA, VNOP,                    // 0x28
    VMOVE, VMR32, Invalid, Invalid, VLQI, VSQI, VLQD, VSQD,                         // 0x30
    VDIV, VSQRT, VRSQRT, VWAITQ, VMTIR, VMFIR, VILWR, VISWR,                        // 0x38
    VRNEXT, VRGET, VRINIT, VRXOR,                                                   // 0x40
    // 0x44-0x7F reserved (zero-initialised = Invalid)
};
static_assert(static_cast<int>(Invalid) == 0);

Op decode_cop0(std::uint32_t w) {
    switch (f_rs(w)) {
    case 0x00: return MFC0;
    case 0x04: return MTC0;
    case 0x08:
        switch (f_rt(w)) {
        case 0: return BC0F;
        case 1: return BC0T;
        case 2: return BC0FL;
        case 3: return BC0TL;
        default: return Invalid;
        }
    case 0x10:
        switch (f_funct(w)) {
        case 0x01: return TLBR;
        case 0x02: return TLBWI;
        case 0x06: return TLBWR;
        case 0x08: return TLBP;
        case 0x18: return ERET;
        case 0x38: return EI;
        case 0x39: return DI;
        default: return Invalid;
        }
    default: return Invalid;
    }
}

Op decode_cop1(std::uint32_t w) {
    switch (f_rs(w)) {
    case 0x00: return MFC1;
    case 0x02: return CFC1;
    case 0x04: return MTC1;
    case 0x06: return CTC1;
    case 0x08:
        switch (f_rt(w)) {
        case 0: return BC1F;
        case 1: return BC1T;
        case 2: return BC1FL;
        case 3: return BC1TL;
        default: return Invalid;
        }
    case 0x10: return kFpuS[f_funct(w)];
    case 0x14: return f_funct(w) == 0x20 ? CVT_S_W : Invalid;
    default: return Invalid;
    }
}

Op decode_cop2(std::uint32_t w) {
    if (w & (1u << 25)) { // CO: VU0 macro instruction
        std::uint32_t funct = f_funct(w);
        if (funct < 0x3c) return kVuSpecial1[funct];
        return kVuSpecial2[((w >> 4) & 0x7c) | (w & 3)];
    }
    switch (f_rs(w)) {
    case 0x01: return QMFC2;
    case 0x02: return CFC2;
    case 0x05: return QMTC2;
    case 0x06: return CTC2;
    case 0x08:
        switch (f_rt(w)) {
        case 0: return BC2F;
        case 1: return BC2T;
        case 2: return BC2FL;
        case 3: return BC2TL;
        default: return Invalid;
        }
    default: return Invalid;
    }
}

Op decode_mmi(std::uint32_t w) {
    switch (f_funct(w)) {
    case 0x08: return kMmi0[f_sa(w)];
    case 0x09: return kMmi2[f_sa(w)];
    case 0x28: return kMmi1[f_sa(w)];
    case 0x29: return kMmi3[f_sa(w)];
    case 0x30: return f_sa(w) <= 4 ? PMFHL : Invalid; // .lw .uw .slw .lh .sh
    case 0x31: return f_sa(w) == 0 ? PMTHL : Invalid; // .lw
    default: return kMmi[f_funct(w)];
    }
}

} // namespace

const OpInfo& op_info(Op op) {
    auto i = static_cast<std::size_t>(op);
    return kInfo[i < kInfo.size() ? i : 0];
}

Op decode(std::uint32_t w) {
    switch (f_op(w)) {
    case 0x00: return kSpecial[f_funct(w)];
    case 0x01: return kRegimm[f_rt(w)];
    case 0x10: return decode_cop0(w);
    case 0x11: return decode_cop1(w);
    case 0x12: return decode_cop2(w);
    case 0x1c: return decode_mmi(w);
    default: return kPrimary[f_op(w)];
    }
}

} // namespace ps2::ee
