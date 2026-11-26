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

namespace ps2::ir {

Function lift(const ee::Function& f, const ee::CodeImage& image);

} // namespace ps2::ir
