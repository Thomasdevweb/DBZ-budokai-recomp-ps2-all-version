// R5900 instruction set: opcode identifiers, operand formats, flags and
// field accessors. Decoding is total: every 32-bit word maps either to a
// defined Op or to Op::Invalid (reserved encoding on the EE).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace ps2::ee {

enum class Fmt : std::uint8_t {
    None, Target, RsRtOff, RsOff, Off, RtRsImm, RtRsUimm, RtImm, RtMem, FtMem, VftMem, CacheMem, PrefMem,
    RdRtSa, RdRtRs, Rs, Rd, RdRs, RsRt, RdRsRt, RdRt, RsImm, Code, SyncType, Pmfhl, Pmthl,
    RtC0, RtFs, RtFcr, FdFsFt, FdFs, FdFt, FsFt, RtVf, RtVi,
    V3, V3bc, VQ, VI, VAcc3, VAccbc, VAccQ, VAccI, V2, VI3, VIimm5, VCallms, VCallmsr, VClip, VDiv, VSqrt,
    VLqi, VSqi, VLqd, VSqd, VMtir, VMfir, VIlwr, VRnext, VRinit,
};

namespace flag {
constexpr std::uint32_t BR = 1u << 0;  // conditional branch (16-bit offset)
constexpr std::uint32_t LK = 1u << 1;  // branch likely: delay slot nullified if not taken
constexpr std::uint32_t JD = 1u << 2;  // direct jump (26-bit target)
constexpr std::uint32_t LN = 1u << 3;  // writes return address (call)
constexpr std::uint32_t IN = 1u << 4;  // indirect jump through register
constexpr std::uint32_t LD = 1u << 5;  // memory load
constexpr std::uint32_t ST = 1u << 6;  // memory store
constexpr std::uint32_t TR = 1u << 7;  // conditional trap
constexpr std::uint32_t SY = 1u << 8;  // syscall / break
constexpr std::uint32_t EX = 1u << 9;  // never falls through (eret, break)
constexpr std::uint32_t M4 = 1u << 10; // MIPS IV instruction
constexpr std::uint32_t EE = 1u << 11; // Emotion Engine specific (not MIPS III/IV)
constexpr std::uint32_t FP = 1u << 12; // COP1
constexpr std::uint32_t VU = 1u << 13; // COP2 / VU0 macro
} // namespace flag

enum class Op : std::uint16_t {
    Invalid,
#define X(name, mn, fmt, fl) name,
#include "ee/ee_ops.def"
#undef X
    Count
};

struct OpInfo {
    const char* mnemonic;
    Fmt fmt;
    std::uint32_t flags;
};

const OpInfo& op_info(Op op);
inline std::size_t op_count() { return static_cast<std::size_t>(Op::Count); }

// Raw field accessors.
constexpr std::uint32_t f_op(std::uint32_t w) { return w >> 26; }
constexpr std::uint32_t f_rs(std::uint32_t w) { return (w >> 21) & 31; }
constexpr std::uint32_t f_rt(std::uint32_t w) { return (w >> 16) & 31; }
constexpr std::uint32_t f_rd(std::uint32_t w) { return (w >> 11) & 31; }
constexpr std::uint32_t f_sa(std::uint32_t w) { return (w >> 6) & 31; }
constexpr std::uint32_t f_funct(std::uint32_t w) { return w & 63; }
constexpr std::uint32_t f_uimm(std::uint32_t w) { return w & 0xffff; }
constexpr std::int32_t f_simm(std::uint32_t w) { return static_cast<std::int16_t>(w & 0xffff); }
constexpr std::uint32_t f_target(std::uint32_t w) { return w & 0x03ffffff; }
// VU macro fields
constexpr std::uint32_t f_dest(std::uint32_t w) { return (w >> 21) & 15; } // bit3=x .. bit0=w
constexpr std::uint32_t f_ft(std::uint32_t w) { return (w >> 16) & 31; }
constexpr std::uint32_t f_fs(std::uint32_t w) { return (w >> 11) & 31; }
constexpr std::uint32_t f_fd(std::uint32_t w) { return (w >> 6) & 31; }
constexpr std::uint32_t f_bc(std::uint32_t w) { return w & 3; }

// Address computations (delay-slot semantics: relative to the next instruction).
constexpr std::uint32_t branch_target(std::uint32_t addr, std::uint32_t w) {
    return addr + 4 + static_cast<std::uint32_t>(f_simm(w) * 4);
}
constexpr std::uint32_t jump_target(std::uint32_t addr, std::uint32_t w) {
    return ((addr + 4) & 0xf0000000u) | (f_target(w) << 2);
}

Op decode(std::uint32_t word);

struct Instruction {
    std::uint32_t addr = 0;
    std::uint32_t word = 0;
    Op op = Op::Invalid;

    const OpInfo& info() const { return op_info(op); }
    bool valid() const { return op != Op::Invalid; }
    bool has(std::uint32_t f) const { return (info().flags & f) != 0; }
    bool has_delay_slot() const { return has(flag::BR | flag::JD | flag::IN); }
};

inline Instruction decode_at(std::uint32_t addr, std::uint32_t word) { return {addr, word, decode(word)}; }

// "addiu $sp, $sp, -0x20". Invalid words render as ".word 0x...".
std::string format(const Instruction& ins);

std::string_view gpr_name(unsigned r);

} // namespace ps2::ee
