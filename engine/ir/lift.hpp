// Lifting of analysed EE functions to IR (integer subset, phase 3).
//
// Supported: MIPS integer ALU (32/64-bit), shifts, comparisons, MOVZ/MOVN,
// MULT/MULTU/DIV/DIVU with HI/LO, all integer loads/stores including LQ/SQ
// and unaligned LWL/LWR/LDL/LDR/SWL/SWR/SDL/SDR, branches (incl. likely),
// J/JAL/JR/JALR, jump tables, traps, SYSCALL/BREAK, SYNC/CACHE/PREF (no-ops),
// and the 128-bit MMI subset PAND/POR/PXOR/PNOR/PCPYLD/PCPYUD/PSUBB/PADDUB/
// PSUBW/PCPYH, and the whole COP1 (EE FPU) including LWC1/SWC1 and BC1x.
// Everything else (other MMI, SA, VU0, COP0) becomes Op::Unsupported and is
// listed in Function::unsupported.
#pragma once

#include "ee/analysis.hpp"
#include "ir/ir.hpp"

#include <cstdint>
#include <map>

namespace ps2::ir {

// Code variant (DEC-130): instruction words that replace the game's own words
// at run time when Ps2Ctx.variant has `bit` set. Only the immediate may differ
// (ADDIU, DADDIU, SLTI, SLTIU, ANDI, ORI, LUI: same opcode and registers); the
// caller checks the table against the executable (ps2-recomp: variants.hpp).
// A LUI may also take low bits (`lo`): the register then receives the whole
// 32-bit constant, for a value the original LUI/ORI pair cannot hold.
// FR : variante de code : mots d'instruction de remplacement, seul l'immediat change.
struct VariantWord {
    std::uint32_t word = 0;
    std::uint16_t lo = 0; // LUI only: low 16 bits of the constant
};
struct CodeVariant {
    std::uint32_t bit = 0;
    std::map<std::uint32_t, VariantWord> words; // guest address -> replacement
};

// True if `alt` may replace `word` in a variant (same instruction, other immediate).
bool variant_word_ok(std::uint32_t word, std::uint32_t alt);

Function lift(const ee::Function& f, const ee::CodeImage& image, const CodeVariant* variant = nullptr);

} // namespace ps2::ir
