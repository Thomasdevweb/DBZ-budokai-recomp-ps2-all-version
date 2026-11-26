// VU micro-mode instruction set (VU1, also valid for VU0 micro mode).
//
// An instruction is a 64-bit pair: the lower word (bits 0..31) holds the
// lower instruction, the upper word (bits 32..63) the upper instruction and
// the I/E/M/D/T bits. Encodings come from the documented opcode table of
// the DVP assembler (used as documentation only, see DEC-017); decoding is
// total: every word maps to a defined op or to Invalid.
#pragma once

#include <cstdint>
#include <string>

namespace ps2::vu {

enum class Up : std::uint8_t {
    Invalid,
#define U(name, mn, m, v) name,
#include "vu/vu_upper.def"
#undef U
    Count
};
enum class Lo : std::uint8_t {
    Invalid,
#define L(name, mn, m, v) name,
#include "vu/vu_lower.def"
#undef L
    Count
};

const char* up_name(Up op);
const char* lo_name(Lo op);

// Upper-word flag bits.
constexpr std::uint32_t kIBit = 1u << 31, kEBit = 1u << 30, kMBit = 1u << 29, kDBit = 1u << 28, kTBit = 1u << 27;

struct Pair {
    std::uint32_t lower = 0, upper = 0;
    Up up = Up::Invalid;
    Lo lo = Lo::Invalid; // Lo::Invalid with the I bit set means "lower word is the I immediate"
    bool ibit() const { return upper & kIBit; }
    bool ebit() const { return upper & kEBit; }
    bool valid() const { return up != Up::Invalid && (ibit() || lo != Lo::Invalid); }
};

Up decode_upper(std::uint32_t w);
Lo decode_lower(std::uint32_t w);
Pair decode(std::uint32_t lower, std::uint32_t upper);

// Field accessors (same positions in both words where they exist).
constexpr unsigned f_dest(std::uint32_t w) { return (w >> 21) & 15; } // bit 3 = x .. bit 0 = w
constexpr unsigned f_ft(std::uint32_t w) { return (w >> 16) & 31; }  // lower: it
constexpr unsigned f_fs(std::uint32_t w) { return (w >> 11) & 31; }  // lower: is
constexpr unsigned f_fd(std::uint32_t w) { return (w >> 6) & 31; }   // lower: id
constexpr unsigned f_bc(std::uint32_t w) { return w & 3; }
constexpr unsigned f_fsf(std::uint32_t w) { return (w >> 21) & 3; }
constexpr unsigned f_ftf(std::uint32_t w) { return (w >> 23) & 3; }
constexpr std::int32_t imm5(std::uint32_t w) { return static_cast<std::int32_t>((w >> 6) & 31) - (((w >> 6) & 16) ? 32 : 0); }
constexpr std::int32_t imm11(std::uint32_t w) { return static_cast<std::int32_t>(w & 0x7ff) - ((w & 0x400) ? 0x800 : 0); }
constexpr std::uint32_t imm15(std::uint32_t w) { return (w & 0x7ff) | (((w >> 21) & 15) << 11); }
constexpr std::uint32_t imm24(std::uint32_t w) { return w & 0xffffff; }

// Upper arithmetic: family, operand form and destination.
enum class Fam : std::uint8_t { None, ADD, SUB, MUL, MADD, MSUB, MAX, MINI };
enum class Form : std::uint8_t { Vec, Bc, Q, I };
struct Arith { Fam fam = Fam::None; Form form = Form::Vec; bool acc = false; };
Arith arith(Up op); // fam == None for abs, clipw, ftoi*, itof*, nop, opmula, opmsub

// Classification of the lower instructions.
bool is_branch(Lo op);       // b bal ib* jr jalr (one delay slot)
bool is_indirect(Lo op);     // jr jalr
bool is_conditional(Lo op);  // ib*

// Text form for listings and reports ("mulabc.xyzw ACC, vf1, vf20x | iaddiu vi1, vi0, 8").
std::string format(const Pair& p, std::uint32_t pc);

} // namespace ps2::vu
