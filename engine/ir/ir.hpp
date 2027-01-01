// Intermediate representation of recompiled EE code.
//
// The IR is a flat, explicitly sequenced list of three-address operations
// per function. Compared with decoded instructions it:
//   * linearises delay slots (branch conditions and jump targets are read
//     into temporaries before the delay slot executes),
//   * makes every control transfer explicit (no implicit fallthrough
//     between labels),
//   * fixes integer semantics independently of the source encoding
//     (32-bit results are sign-extended, overflow traps are explicit).
// Every operation keeps the guest address it comes from.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ps2::ir {

enum class Kind : std::uint8_t { None, Gpr, Temp, Imm, Lo, Hi, Fpr, Sa, Vf };

struct Value {
    Kind kind = Kind::None;
    std::uint32_t index = 0; // Gpr / Temp / Fpr number; Lo/Hi: pipeline (0, or 1 = LO1/HI1)
    std::uint64_t imm = 0;
    // Code variant (DEC-130): an immediate read as `alt` when the runtime
    // selects one of the variants in `alt_mask` (Ps2Ctx.variant), else `imm`.
    // FR : variante de code : immediat remplace par `alt` si la variante est choisie.
    std::uint32_t alt_mask = 0;
    std::uint64_t alt = 0;

    static Value none() { return {}; }
    static Value gpr(std::uint32_t r) { return {Kind::Gpr, r, 0, 0, 0}; }
    static Value temp(std::uint32_t t) { return {Kind::Temp, t, 0, 0, 0}; }
    static Value imm64(std::uint64_t v) { return {Kind::Imm, 0, v, 0, 0}; }
    static Value lo(std::uint32_t pipe = 0) { return {Kind::Lo, pipe, 0, 0, 0}; }
    static Value hi(std::uint32_t pipe = 0) { return {Kind::Hi, pipe, 0, 0, 0}; }
    static Value sa() { return {Kind::Sa, 0, 0, 0, 0}; } // shift amount register (byte count, see RUNTIME_PHASE4.md)
    static Value fpr(std::uint32_t r) { return {Kind::Fpr, r, 0, 0, 0}; }
    static Value vf(std::uint32_t r) { return {Kind::Vf, r, 0, 0, 0}; } // VU0 vector register (128 bits)
    bool is_none() const { return kind == Kind::None; }
};

// Labels: guest addresses (block starts) or synthetic labels created while
// linearising likely branches / conditional calls.
struct Label {
    bool synthetic = false;
    std::uint32_t id = 0; // address, or synthetic number
    bool operator==(const Label& o) const { return synthetic == o.synthetic && id == o.id; }
    bool operator<(const Label& o) const { return synthetic != o.synthetic ? synthetic < o.synthetic : id < o.id; }
};

enum class Op : std::uint8_t {
    // Data (dst is Gpr/Temp/Lo/Hi; Gpr 0 is never a destination)
    Mov,               // dst = a
    Add32, Sub32,      // dst = sext32(a +/- b)
    Add32Ov, Sub32Ov,  // same, trap on signed 32-bit overflow (dst unchanged)
    Add64, Sub64,
    Add64Ov, Sub64Ov,
    And, Or, Xor, Nor,
    Shl32, Shr32, Sar32, // shift count b & 31, result sext32
    Shl64, Shr64, Sar64, // shift count b & 63
    SltS, SltU,          // dst = (a < b) signed / unsigned, 64-bit
    Eq, Ne,              // dst = (a == b) / (a != b)
    LtzS, LezS, GtzS, GezS, // dst = signed comparison of a with 0
    Select,              // if (b != 0) dst = a
    // Multiply/divide unit: field pipe selects LO/HI (0) or LO1/HI1 (1).
    MulS32, MulU32,      // LO/HI = 32x32 product halves (sext32); dst (optional) = LO
    MaddS32, MaddU32,    // HI:LO += 32x32 product (64-bit accumulate), halves sext32; dst (optional) = LO
    DivS32, DivU32,      // LO = quotient, HI = remainder (EE division rules)
    // Memory (address = (uint32)(a + offset))
    Load,                // dst = mem[size], sign- or zero-extended to 64 bits
    Store,               // mem[size] = b
    LoadQ, StoreQ,       // 128-bit, address & ~15, dst / b is a Gpr (both lanes)
    LoadPart, StorePart, // lwl lwr ldl ldr / swl swr sdl sdr (part field)
    // 128-bit MMI (dst, a, b are Gprs, full 128 bits; field mmi)
    Mmi,
    // COP1 (EE FPU, field fop). Arithmetic: dst/a/b are Fprs (ACC implicit).
    // Moves: MFC1/CFC1 dst Gpr, MTC1/CTC1 a Gpr; GETC: dst Temp = condition bit.
    Fpu,
    // COP2 / VU0 macro (field vop, vdest, vsel, vfsf/vftf); dst/a/b are Vf, or Gpr for QMTC2 (a) / QMFC2 (dst).
    // LoadQ/StoreQ with a Vf operand are lqc2/sqc2.
    Vu,
    // Control
    Label,
    Jump,                // goto target
    Branch,              // if (a) goto target else goto target2
    Call,                // direct call of guest function `addr`
    CallIndirect,        // call through dispatcher, address a
    TailCall,            // call addr then return
    Return,
    Switch,              // goto table[a] (resolved jump table), else fault
    IndirectJump,        // unresolved jr: dispatcher call + return
    Trap,                // if (a) raise trap
    Syscall,
    Break,               // terminator
    Nop,                 // sync / cache / pref / mtc0 Wired: no native effect (documented)
    Cop0Read,            // dst = COP0 register `addr` (only registers with a native meaning)
    IntrEnable,          // ei (addr = 1) / di (addr = 0): native interrupt-delivery flag;
                         // with a: Status written before an eret to $ra (DEC-187)
    Unsupported,         // instruction outside the supported subset: runtime fault
};

enum class Part : std::uint8_t { LWL, LWR, LDL, LDR, SWL, SWR, SDL, SDR };

// Supported MMI subset (EE Core Instruction Set Manual semantics).
// Supported COP1 operations (EE FPU semantics, see docs/technical/EE_FPU.md).
enum class Fop : std::uint8_t {
    ADD, SUB, MUL, DIV, SQRT, RSQRT, ABS, NEG, MOV, ADDA, SUBA, MULA, MADD, MSUB, MADDA, MSUBA,
    CVTW, CVTS, MAX, MIN, CF, CEQ, CLT, CLE, MFC1, MTC1, CFC1, CTC1, GETC,
};
const char* fop_name(Fop f);

// Supported VU0 macro operations (docs/technical/VU0_MACRO.md).
enum class Vop : std::uint8_t {
    ADD, SUB, MUL, MADD, MSUB, MAX, MINI, ADDA, SUBA, MULA, MADDA, MSUBA, OPMULA, OPMSUB, MOVE, MR32, DIV, SQRT, RSQRT,
    FTOI0, // ft = int(fs), truncated and saturated (DEC-187)
    QMTC2, QMFC2,
    CFC2, CTC2, // VU1 control registers only (vi28 FBRST, vi29 VPU-STAT); register number in addr
};
const char* vop_name(Vop v);

enum class Mmi : std::uint8_t { PAND, POR, PXOR, PNOR, PCPYLD, PCPYUD, PSUBB, PADDUB, PSUBW, PCPYH, QFSRV /* uses SA */,
    // DEC-187 (Budokai 2 and 3); the shifts: b = rt, count in offset
    PADDH, PADDSH, PADDUW, PCGTH, PMAXH, PMINH, PEXTLB, PEXTUB, PPACB, PSLLH, PSRLH, PSRAH };

struct Inst {
    Op op = Op::Nop;
    Value dst, a, b;
    std::uint32_t guest = 0;   // source guest address
    std::uint32_t word = 0;    // source instruction word (diagnostics)
    std::int32_t offset = 0;   // memory offset
    std::uint8_t size = 0;     // memory access size in bytes
    bool sign = false;         // sign-extending load
    Part part = Part::LWL;
    Mmi mmi = Mmi::PAND;
    Fop fop = Fop::ADD;
    std::uint8_t pipe = 0;     // Mul/Madd/Div: 0 = LO/HI, 1 = LO1/HI1
    Vop vop = Vop::ADD;
    std::uint8_t vdest = 0;    // VU lane mask, bit 3 = x .. bit 0 = w
    std::uint8_t vsel = 0;     // VU ft operand: 0..3 broadcast lane, 4 = vector, 5 = Q
    std::uint8_t vfsf = 0, vftf = 0; // VU div/sqrt lane selectors
    std::uint32_t addr = 0;    // Call / TailCall target, Break / Syscall code
    Label target, target2;
    std::vector<std::pair<std::uint32_t, Label>> cases; // Switch
};

struct Function {
    std::uint32_t entry = 0;
    std::vector<Inst> code;
    std::uint32_t temp_count = 0;
    std::uint32_t synthetic_count = 0;
    std::vector<std::uint32_t> unsupported; // guest addresses lifted as Unsupported
};

bool is_terminator(Op op);
const char* op_name(Op op);
std::string to_string(const Value& v);
std::string to_string(const Label& l);
std::string to_string(const Inst& i);
std::string to_string(const Function& f);

// Structural checks; returns a list of problems (empty = valid).
std::vector<std::string> verify(const Function& f);

} // namespace ps2::ir
