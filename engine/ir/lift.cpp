// FR : Traduction des instructions R5900 vers l'IR.
#include "ir/lift.hpp"

#include <set>

namespace ps2::ir {
namespace {

using ee::Op;
using ee::f_rs;
using ee::f_rt;
using ee::f_rd;
using ee::f_sa;
using ee::f_simm;
using ee::f_uimm;
using ee::f_fd;
using ee::f_fs;
using ee::f_ft;

constexpr std::uint32_t kRa = 31;

class Lifter {
public:
    Lifter(const ee::Function& f, const ee::CodeImage& img, const CodeVariant* v) : f_(f), img_(img), var_(v) {
        for (const auto& b : f.blocks) starts_.insert(b.start);
        out_.entry = f.entry;
    }

    Function run() {
        // The entry block comes first: the generated code runs from the top.
        // Blocks below the entry (the target of a tail jump into code that is
        // not a function of its own, e.g. a syscall stub) follow in address order.
        for (const auto& b : f_.blocks) if (b.start == f_.entry) lift_block(b);
        for (const auto& b : f_.blocks) if (b.start != f_.entry) lift_block(b);
        return std::move(out_);
    }

private:
    // Reading r0 always yields 0.
    static Value G(std::uint32_t r) { return r == 0 ? Value::imm64(0) : Value::gpr(r); }
    static Value simm(std::uint32_t w) { return Value::imm64(static_cast<std::uint64_t>(static_cast<std::int64_t>(f_simm(w)))); }
    static Value uimm(std::uint32_t w) { return Value::imm64(f_uimm(w)); }
    static Value luimm(std::uint32_t w) { return Value::imm64(static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(f_uimm(w) << 16)))); }
    // The immediate `v` of `ins`, with its code-variant value when the table
    // lists this address (DEC-130). FR : immediat avec sa valeur de variante.
    Value vimm(const ee::Instruction& ins, Value v, Value (*read)(std::uint32_t)) const {
        if (!var_) return v;
        const auto it = var_->words.find(ins.addr);
        if (it == var_->words.end()) return v;
        v.alt_mask = var_->bit;
        v.alt = read(it->second.word).imm;
        if (it->second.lo) v.alt = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(static_cast<std::uint32_t>(v.alt) | it->second.lo)));
        return v;
    }
    Value temp() { return Value::temp(out_.temp_count++); }
    Label synth() { return Label{true, out_.synthetic_count++}; }
    static Label at(std::uint32_t a) { return Label{false, a}; }
    bool has_block(std::uint32_t a) const { return starts_.count(a) != 0; }

    Inst base(const ee::Instruction& ins) const {
        Inst i;
        i.guest = ins.addr;
        i.word = ins.word;
        return i;
    }
    void push(Inst i) { out_.code.push_back(std::move(i)); }
    void label(Label l) { Inst i; i.op = ir::Op::Label; i.target = l; push(i); }
    void jump(Label l, const ee::Instruction& ins) { Inst i = base(ins); i.op = ir::Op::Jump; i.target = l; push(i); }

    // Pure data op; dropped when the destination is r0 (no side effect).
    void data(ir::Op op, std::uint32_t rd, Value a, Value b, const ee::Instruction& ins) {
        if (rd == 0) return;
        Inst i = base(ins);
        i.op = op;
        i.dst = Value::gpr(rd);
        i.a = a;
        i.b = b;
        push(i);
    }
    Value compute(ir::Op op, Value a, Value b, const ee::Instruction& ins) {
        Inst i = base(ins);
        i.op = op;
        i.dst = temp();
        i.a = a;
        i.b = b;
        push(i);
        return i.dst;
    }
    void unsupported(const ee::Instruction& ins) {
        Inst i = base(ins);
        i.op = ir::Op::Unsupported;
        push(i);
        out_.unsupported.push_back(ins.addr);
    }
    void mem(ir::Op op, const ee::Instruction& ins, std::uint8_t size, bool sign, Value dst, Value b) {
        Inst i = base(ins);
        i.op = op;
        i.a = G(f_rs(ins.word));
        i.offset = f_simm(ins.word);
        i.size = size;
        i.sign = sign;
        i.dst = dst;
        i.b = b;
        push(i);
    }
    void part(const ee::Instruction& ins, Part p, bool is_store) {
        std::uint32_t rt = f_rt(ins.word);
        Inst i = base(ins);
        i.op = is_store ? ir::Op::StorePart : ir::Op::LoadPart;
        i.a = G(f_rs(ins.word));
        i.offset = f_simm(ins.word);
        i.part = p;
        i.size = (p == Part::LDL || p == Part::LDR || p == Part::SDL || p == Part::SDR) ? 8 : 4;
        i.b = G(rt); // value to store, or previous register value merged by a partial load
        if (!is_store && rt != 0) i.dst = Value::gpr(rt);
        push(i);
    }
    void trap_if(Value cond, const ee::Instruction& ins) {
        Inst i = base(ins);
        i.op = ir::Op::Trap;
        i.a = cond;
        push(i);
    }

    Value branch_cond(const ee::Instruction& ins) {
        std::uint32_t w = ins.word;
        switch (ins.op) {
        case Op::BEQ: case Op::BEQL: return compute(ir::Op::Eq, G(f_rs(w)), G(f_rt(w)), ins);
        case Op::BNE: case Op::BNEL: return compute(ir::Op::Ne, G(f_rs(w)), G(f_rt(w)), ins);
        case Op::BLEZ: case Op::BLEZL: return compute(ir::Op::LezS, G(f_rs(w)), Value::none(), ins);
        case Op::BGTZ: case Op::BGTZL: return compute(ir::Op::GtzS, G(f_rs(w)), Value::none(), ins);
        case Op::BLTZ: case Op::BLTZL: case Op::BLTZAL: case Op::BLTZALL:
            return compute(ir::Op::LtzS, G(f_rs(w)), Value::none(), ins);
        case Op::BGEZ: case Op::BGEZL: case Op::BGEZAL: case Op::BGEZALL:
            return compute(ir::Op::GezS, G(f_rs(w)), Value::none(), ins);
        case Op::BC1T: case Op::BC1TL: case Op::BC1F: case Op::BC1FL: {
            Inst i = base(ins);
            i.op = ir::Op::Fpu;
            i.fop = Fop::GETC;
            i.dst = temp();
            push(i);
            if (ins.op == Op::BC1T || ins.op == Op::BC1TL) return i.dst;
            return compute(ir::Op::Eq, i.dst, Value::imm64(0), ins);
        }
        default: return Value::none(); // bc0x / bc2x: unsupported
        }
    }

    void fpu(Fop op, Value dst, Value a, Value b, const ee::Instruction& ins) {
        Inst i = base(ins);
        i.op = ir::Op::Fpu;
        i.fop = op;
        i.dst = dst;
        i.a = a;
        i.b = b;
        push(i);
    }
    void lift_simple(const ee::Instruction& ins);
    Inst vu(const ee::Instruction& ins, Vop op, unsigned dest, unsigned sel) const;
    bool vu_arith(const ee::Instruction& ins);
    void lift_cti(const ee::Instruction& ins, const ee::Instruction& ds, const ee::BasicBlock& b);
    void lift_block(const ee::BasicBlock& b);
    std::uint32_t eret_return(const ee::BasicBlock& b) const;

    const ee::Function& f_;
    const ee::CodeImage& img_;
    const CodeVariant* var_;
    std::set<std::uint32_t> starts_;
    Function out_;
};

void Lifter::lift_simple(const ee::Instruction& ins) {
    const std::uint32_t w = ins.word, rs = f_rs(w), rt = f_rt(w), rd = f_rd(w), sa = f_sa(w);
    using O = ir::Op;
    switch (ins.op) {
    case Op::ADDIU: data(O::Add32, rt, G(rs), vimm(ins, simm(w), simm), ins); break;
    case Op::ADDI: if (rt) data(O::Add32Ov, rt, G(rs), simm(w), ins); else { Inst i = base(ins); i.op = O::Add32Ov; i.dst = temp(); i.a = G(rs); i.b = simm(w); push(i); } break;
    case Op::DADDIU: data(O::Add64, rt, G(rs), vimm(ins, simm(w), simm), ins); break;
    case Op::DADDI: if (rt) data(O::Add64Ov, rt, G(rs), simm(w), ins); else { Inst i = base(ins); i.op = O::Add64Ov; i.dst = temp(); i.a = G(rs); i.b = simm(w); push(i); } break;
    case Op::SLTI: data(O::SltS, rt, G(rs), vimm(ins, simm(w), simm), ins); break;
    case Op::SLTIU: data(O::SltU, rt, G(rs), vimm(ins, simm(w), simm), ins); break;
    case Op::ANDI: data(O::And, rt, G(rs), vimm(ins, uimm(w), uimm), ins); break;
    case Op::ORI: data(O::Or, rt, G(rs), vimm(ins, uimm(w), uimm), ins); break;
    case Op::XORI: data(O::Xor, rt, G(rs), uimm(w), ins); break;
    case Op::LUI:
        data(O::Mov, rt, vimm(ins, luimm(w), luimm), Value::none(), ins);
        break;
    case Op::SLL: data(O::Shl32, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::SRL: data(O::Shr32, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::SRA: data(O::Sar32, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::SLLV: data(O::Shl32, rd, G(rt), G(rs), ins); break;
    case Op::SRLV: data(O::Shr32, rd, G(rt), G(rs), ins); break;
    case Op::SRAV: data(O::Sar32, rd, G(rt), G(rs), ins); break;
    case Op::DSLL: data(O::Shl64, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::DSRL: data(O::Shr64, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::DSRA: data(O::Sar64, rd, G(rt), Value::imm64(sa), ins); break;
    case Op::DSLL32: data(O::Shl64, rd, G(rt), Value::imm64(sa + 32), ins); break;
    case Op::DSRL32: data(O::Shr64, rd, G(rt), Value::imm64(sa + 32), ins); break;
    case Op::DSRA32: data(O::Sar64, rd, G(rt), Value::imm64(sa + 32), ins); break;
    case Op::DSLLV: data(O::Shl64, rd, G(rt), G(rs), ins); break;
    case Op::DSRLV: data(O::Shr64, rd, G(rt), G(rs), ins); break;
    case Op::DSRAV: data(O::Sar64, rd, G(rt), G(rs), ins); break;
    case Op::ADDU: data(O::Add32, rd, G(rs), G(rt), ins); break;
    case Op::SUBU: data(O::Sub32, rd, G(rs), G(rt), ins); break;
    case Op::DADDU: data(O::Add64, rd, G(rs), G(rt), ins); break;
    case Op::DSUBU: data(O::Sub64, rd, G(rs), G(rt), ins); break;
    case Op::ADD: case Op::SUB: case Op::DADD: case Op::DSUB: {
        O op = ins.op == Op::ADD ? O::Add32Ov : ins.op == Op::SUB ? O::Sub32Ov : ins.op == Op::DADD ? O::Add64Ov : O::Sub64Ov;
        Inst i = base(ins);
        i.op = op;
        i.dst = rd ? Value::gpr(rd) : temp(); // the overflow check happens even if rd is r0
        i.a = G(rs);
        i.b = G(rt);
        push(i);
        break;
    }
    case Op::AND: data(O::And, rd, G(rs), G(rt), ins); break;
    case Op::OR: data(O::Or, rd, G(rs), G(rt), ins); break;
    case Op::XOR: data(O::Xor, rd, G(rs), G(rt), ins); break;
    case Op::NOR: data(O::Nor, rd, G(rs), G(rt), ins); break;
    case Op::SLT: data(O::SltS, rd, G(rs), G(rt), ins); break;
    case Op::SLTU: data(O::SltU, rd, G(rs), G(rt), ins); break;
    case Op::MOVN: data(O::Select, rd, G(rs), G(rt), ins); break;
    case Op::MOVZ:
        if (rd) data(O::Select, rd, G(rs), compute(O::Eq, G(rt), Value::imm64(0), ins), ins);
        break;
    // Multiply/divide unit; the "1" forms use pipeline 1 (LO1/HI1).
    case Op::MULT: case Op::MULTU: case Op::MULT1: case Op::MULTU1:
    case Op::MADD: case Op::MADDU: case Op::MADD1: case Op::MADDU1: {
        Inst i = base(ins);
        i.op = (ins.op == Op::MULT || ins.op == Op::MULT1) ? O::MulS32
             : (ins.op == Op::MULTU || ins.op == Op::MULTU1) ? O::MulU32
             : (ins.op == Op::MADD || ins.op == Op::MADD1) ? O::MaddS32 : O::MaddU32;
        i.pipe = (ins.op == Op::MULT1 || ins.op == Op::MULTU1 || ins.op == Op::MADD1 || ins.op == Op::MADDU1) ? 1 : 0;
        if (rd) i.dst = Value::gpr(rd);
        i.a = G(rs);
        i.b = G(rt);
        push(i);
        break;
    }
    case Op::DIV: case Op::DIVU: case Op::DIV1: case Op::DIVU1: {
        Inst i = base(ins);
        i.op = (ins.op == Op::DIV || ins.op == Op::DIV1) ? O::DivS32 : O::DivU32;
        i.pipe = (ins.op == Op::DIV1 || ins.op == Op::DIVU1) ? 1 : 0;
        i.a = G(rs);
        i.b = G(rt);
        push(i);
        break;
    }
    case Op::MFHI: data(O::Mov, rd, Value::hi(), Value::none(), ins); break;
    case Op::MFLO: data(O::Mov, rd, Value::lo(), Value::none(), ins); break;
    case Op::MFHI1: data(O::Mov, rd, Value::hi(1), Value::none(), ins); break;
    case Op::MFLO1: data(O::Mov, rd, Value::lo(1), Value::none(), ins); break;
    case Op::MTHI: case Op::MTLO: case Op::MTHI1: case Op::MTLO1: {
        Inst i = base(ins);
        i.op = O::Mov;
        std::uint32_t p = (ins.op == Op::MTHI1 || ins.op == Op::MTLO1) ? 1 : 0;
        i.dst = (ins.op == Op::MTHI || ins.op == Op::MTHI1) ? Value::hi(p) : Value::lo(p);
        i.a = G(rs);
        push(i);
        break;
    }
    // SA register, held as a byte count 0..15 (docs/technical/RUNTIME_PHASE4.md).
    case Op::MTSAB: case Op::MTSAH: {
        Value x = compute(O::Xor, G(rs), uimm(w), ins);
        Inst i = base(ins);
        i.op = O::And;
        i.dst = Value::sa();
        i.a = x;
        i.b = Value::imm64(ins.op == Op::MTSAB ? 15 : 7);
        if (ins.op == Op::MTSAH) { // halfword count -> byte count
            i.dst = temp();
            push(i);
            Inst k = base(ins);
            k.op = O::Shl64;
            k.dst = Value::sa();
            k.a = i.dst;
            k.b = Value::imm64(1);
            push(k);
        } else {
            push(i);
        }
        break;
    }
    case Op::MTSA: { Inst i = base(ins); i.op = O::And; i.dst = Value::sa(); i.a = G(rs); i.b = Value::imm64(15); push(i); break; }
    case Op::MFSA: data(O::Mov, rd, Value::sa(), Value::none(), ins); break;
    // COP0: only what has a native meaning; anything else stays unsupported.
    case Op::MFC0: {
        std::uint32_t reg = f_rd(w);
        if (reg != 12 && reg != 28) { unsupported(ins); break; }
        if (rt == 0) break;
        Inst i = base(ins);
        i.op = O::Cop0Read;
        i.dst = Value::gpr(rt);
        i.addr = reg;
        push(i);
        break;
    }
    case Op::MTC0: {
        if (f_rd(w) != 6) { unsupported(ins); break; } // Wired: no TLB natively
        Inst i = base(ins);
        i.op = O::Nop;
        push(i);
        break;
    }
    case Op::EI: case Op::DI: { Inst i = base(ins); i.op = O::IntrEnable; i.addr = ins.op == Op::EI ? 1 : 0; push(i); break; }
    case Op::TGE: trap_if(compute(O::Eq, compute(O::SltS, G(rs), G(rt), ins), Value::imm64(0), ins), ins); break;
    case Op::TGEU: trap_if(compute(O::Eq, compute(O::SltU, G(rs), G(rt), ins), Value::imm64(0), ins), ins); break;
    case Op::TLT: trap_if(compute(O::SltS, G(rs), G(rt), ins), ins); break;
    case Op::TLTU: trap_if(compute(O::SltU, G(rs), G(rt), ins), ins); break;
    case Op::TEQ: trap_if(compute(O::Eq, G(rs), G(rt), ins), ins); break;
    case Op::TNE: trap_if(compute(O::Ne, G(rs), G(rt), ins), ins); break;
    case Op::TGEI: trap_if(compute(O::Eq, compute(O::SltS, G(rs), simm(w), ins), Value::imm64(0), ins), ins); break;
    case Op::TGEIU: trap_if(compute(O::Eq, compute(O::SltU, G(rs), simm(w), ins), Value::imm64(0), ins), ins); break;
    case Op::TLTI: trap_if(compute(O::SltS, G(rs), simm(w), ins), ins); break;
    case Op::TLTIU: trap_if(compute(O::SltU, G(rs), simm(w), ins), ins); break;
    case Op::TEQI: trap_if(compute(O::Eq, G(rs), simm(w), ins), ins); break;
    case Op::TNEI: trap_if(compute(O::Ne, G(rs), simm(w), ins), ins); break;
    case Op::SYSCALL: { Inst i = base(ins); i.op = O::Syscall; i.addr = (w >> 6) & 0xfffff; push(i); break; }
    case Op::BREAK: { Inst i = base(ins); i.op = O::Break; i.addr = (w >> 6) & 0xfffff; push(i); break; }
    case Op::SYNC: case Op::CACHE: case Op::PREF: { Inst i = base(ins); i.op = O::Nop; push(i); break; }
    case Op::LB: mem(O::Load, ins, 1, true, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LBU: mem(O::Load, ins, 1, false, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LH: mem(O::Load, ins, 2, true, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LHU: mem(O::Load, ins, 2, false, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LW: mem(O::Load, ins, 4, true, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LWU: mem(O::Load, ins, 4, false, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::LD: mem(O::Load, ins, 8, false, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::SB: mem(O::Store, ins, 1, false, Value::none(), G(rt)); break;
    case Op::SH: mem(O::Store, ins, 2, false, Value::none(), G(rt)); break;
    case Op::SW: mem(O::Store, ins, 4, false, Value::none(), G(rt)); break;
    case Op::SD: mem(O::Store, ins, 8, false, Value::none(), G(rt)); break;
    case Op::LQ: mem(O::LoadQ, ins, 16, false, rt ? Value::gpr(rt) : Value::none(), Value::none()); break;
    case Op::SQ: mem(O::StoreQ, ins, 16, false, Value::none(), Value::gpr(rt)); break;
    case Op::LWL: part(ins, Part::LWL, false); break;
    case Op::LWR: part(ins, Part::LWR, false); break;
    case Op::LDL: part(ins, Part::LDL, false); break;
    case Op::LDR: part(ins, Part::LDR, false); break;
    case Op::SWL: part(ins, Part::SWL, true); break;
    case Op::SWR: part(ins, Part::SWR, true); break;
    case Op::SDL: part(ins, Part::SDL, true); break;
    case Op::SDR: part(ins, Part::SDR, true); break;
    // ---- COP1 (EE FPU): fd = sa field, fs = rd field, ft = rt field
    case Op::ADD_S: case Op::SUB_S: case Op::MUL_S: case Op::DIV_S: case Op::RSQRT_S: case Op::MADD_S:
    case Op::MSUB_S: case Op::MAX_S: case Op::MIN_S: {
        Fop f = ins.op == Op::ADD_S ? Fop::ADD : ins.op == Op::SUB_S ? Fop::SUB : ins.op == Op::MUL_S ? Fop::MUL
              : ins.op == Op::DIV_S ? Fop::DIV : ins.op == Op::RSQRT_S ? Fop::RSQRT : ins.op == Op::MADD_S ? Fop::MADD
              : ins.op == Op::MSUB_S ? Fop::MSUB : ins.op == Op::MAX_S ? Fop::MAX : Fop::MIN;
        fpu(f, Value::fpr(f_fd(w)), Value::fpr(f_fs(w)), Value::fpr(f_ft(w)), ins);
        break;
    }
    case Op::SQRT_S: fpu(Fop::SQRT, Value::fpr(f_fd(w)), Value::none(), Value::fpr(f_ft(w)), ins); break;
    case Op::ABS_S: case Op::MOV_S: case Op::NEG_S: case Op::CVT_W_S: case Op::CVT_S_W: {
        Fop f = ins.op == Op::ABS_S ? Fop::ABS : ins.op == Op::MOV_S ? Fop::MOV : ins.op == Op::NEG_S ? Fop::NEG
              : ins.op == Op::CVT_W_S ? Fop::CVTW : Fop::CVTS;
        fpu(f, Value::fpr(f_fd(w)), Value::fpr(f_fs(w)), Value::none(), ins);
        break;
    }
    case Op::ADDA_S: case Op::SUBA_S: case Op::MULA_S: case Op::MADDA_S: case Op::MSUBA_S:
    case Op::C_F_S: case Op::C_EQ_S: case Op::C_LT_S: case Op::C_LE_S: {
        Fop f = ins.op == Op::ADDA_S ? Fop::ADDA : ins.op == Op::SUBA_S ? Fop::SUBA : ins.op == Op::MULA_S ? Fop::MULA
              : ins.op == Op::MADDA_S ? Fop::MADDA : ins.op == Op::MSUBA_S ? Fop::MSUBA : ins.op == Op::C_F_S ? Fop::CF
              : ins.op == Op::C_EQ_S ? Fop::CEQ : ins.op == Op::C_LT_S ? Fop::CLT : Fop::CLE;
        fpu(f, Value::none(), Value::fpr(f_fs(w)), Value::fpr(f_ft(w)), ins);
        break;
    }
    case Op::MFC1: if (rt) fpu(Fop::MFC1, Value::gpr(rt), Value::fpr(f_fs(w)), Value::none(), ins); break;
    case Op::MTC1: fpu(Fop::MTC1, Value::fpr(f_fs(w)), G(rt), Value::none(), ins); break;
    case Op::CFC1: if (rt) fpu(Fop::CFC1, Value::gpr(rt), Value::imm64(f_fs(w)), Value::none(), ins); break;
    case Op::CTC1: fpu(Fop::CTC1, Value::none(), G(rt), Value::imm64(f_fs(w)), ins); break;
    case Op::LWC1: mem(O::Load, ins, 4, false, Value::fpr(rt), Value::none()); break;
    case Op::SWC1: mem(O::Store, ins, 4, false, Value::none(), Value::fpr(rt)); break;
    case Op::PAND: case Op::POR: case Op::PXOR: case Op::PNOR: case Op::PCPYLD: case Op::PCPYUD: case Op::PSUBB: case Op::PADDUB:
    case Op::PSUBW: case Op::PCPYH: case Op::QFSRV: {
        if (rd == 0) break; // no side effect
        Inst i = base(ins);
        i.op = O::Mmi;
        i.mmi = ins.op == Op::PAND ? Mmi::PAND : ins.op == Op::POR ? Mmi::POR : ins.op == Op::PXOR ? Mmi::PXOR
              : ins.op == Op::PNOR ? Mmi::PNOR : ins.op == Op::PCPYLD ? Mmi::PCPYLD : ins.op == Op::PCPYUD ? Mmi::PCPYUD
              : ins.op == Op::PSUBB ? Mmi::PSUBB : ins.op == Op::PADDUB ? Mmi::PADDUB : ins.op == Op::PSUBW ? Mmi::PSUBW
              : ins.op == Op::PCPYH ? Mmi::PCPYH : Mmi::QFSRV;
        i.dst = Value::gpr(rd);
        i.a = Value::gpr(rs); // $zero reads as 128 zero bits (never written)
        i.b = Value::gpr(rt);
        push(i);
        break;
    }
    case Op::PADDH: case Op::PADDSH: case Op::PADDUW: case Op::PCGTH: case Op::PMAXH: case Op::PMINH:
    case Op::PEXTLB: case Op::PEXTUB: case Op::PPACB: case Op::PSLLH: case Op::PSRLH: case Op::PSRAH: {
        if (rd == 0) break; // no side effect
        Inst i = base(ins);
        i.op = O::Mmi;
        i.dst = Value::gpr(rd);
        i.a = Value::gpr(rs);
        i.b = Value::gpr(rt);
        switch (ins.op) {
        case Op::PADDH: i.mmi = Mmi::PADDH; break;
        case Op::PADDSH: i.mmi = Mmi::PADDSH; break;
        case Op::PADDUW: i.mmi = Mmi::PADDUW; break;
        case Op::PCGTH: i.mmi = Mmi::PCGTH; break;
        case Op::PMAXH: i.mmi = Mmi::PMAXH; break;
        case Op::PMINH: i.mmi = Mmi::PMINH; break;
        case Op::PEXTLB: i.mmi = Mmi::PEXTLB; break;
        case Op::PEXTUB: i.mmi = Mmi::PEXTUB; break;
        case Op::PPACB: i.mmi = Mmi::PPACB; break;
        default: // halfword shifts by an immediate, count modulo 16
            i.mmi = ins.op == Op::PSLLH ? Mmi::PSLLH : ins.op == Op::PSRLH ? Mmi::PSRLH : Mmi::PSRAH;
            i.offset = static_cast<std::int32_t>(sa & 15);
            break;
        }
        push(i);
        break;
    }
    // ---- COP2: VU0 macro mode (docs/technical/VU0_MACRO.md)
    case Op::LQC2: mem(O::LoadQ, ins, 16, false, Value::vf(rt), Value::none()); break;
    case Op::SQC2: mem(O::StoreQ, ins, 16, false, Value::none(), Value::vf(rt)); break;
    case Op::QMTC2: { // .i/.ni interlock: no VU0 microprogram ever runs natively, so no effect
        Inst i = vu(ins, Vop::QMTC2, 0xf, 4);
        i.dst = Value::vf(f_rd(w));
        i.a = G(rt);
        push(i);
        break;
    }
    case Op::QMFC2: {
        if (rt == 0) break;
        Inst i = vu(ins, Vop::QMFC2, 0xf, 4);
        i.dst = Value::gpr(rt);
        i.a = Value::vf(f_rd(w));
        push(i);
        break;
    }
    // VU1 control from the EE (milestone 5.4): FBRST (vi28) and VPU-STAT (vi29)
    // only; VU0 integer registers are not modelled.
    case Op::CFC2: case Op::CTC2: {
        const unsigned reg = f_rd(w);
        if (reg != 28 && reg != 29) { unsupported(ins); break; }
        Inst i = vu(ins, ins.op == Op::CFC2 ? Vop::CFC2 : Vop::CTC2, 0, 4);
        if (ins.op == Op::CFC2) { if (rt) i.dst = Value::gpr(rt); }
        else i.a = Value::gpr(rt); // $zero reads as 0 (never written)
        i.addr = reg;
        push(i);
        break;
    }
    case Op::VNOP: case Op::VWAITQ: { Inst i = base(ins); i.op = O::Nop; push(i); break; } // Q is written immediately
    case Op::VMOVE: case Op::VMR32: {
        Inst i = vu(ins, ins.op == Op::VMOVE ? Vop::MOVE : Vop::MR32, ee::f_dest(w), 4);
        i.dst = Value::vf(ee::f_ft(w));
        i.a = Value::vf(ee::f_fs(w));
        push(i);
        break;
    }
    case Op::VFTOI0: {
        Inst i = vu(ins, Vop::FTOI0, ee::f_dest(w), 4);
        i.dst = Value::vf(ee::f_ft(w));
        i.a = Value::vf(ee::f_fs(w));
        push(i);
        break;
    }
    case Op::VDIV: case Op::VRSQRT: {
        Inst i = vu(ins, ins.op == Op::VDIV ? Vop::DIV : Vop::RSQRT, 0, 4);
        i.a = Value::vf(ee::f_fs(w));
        i.b = Value::vf(ee::f_ft(w));
        i.vfsf = static_cast<std::uint8_t>((w >> 21) & 3);
        i.vftf = static_cast<std::uint8_t>((w >> 23) & 3);
        push(i);
        break;
    }
    case Op::VSQRT: {
        Inst i = vu(ins, Vop::SQRT, 0, 4);
        i.b = Value::vf(ee::f_ft(w));
        i.vftf = static_cast<std::uint8_t>((w >> 23) & 3);
        push(i);
        break;
    }
    case Op::VOPMULA: case Op::VOPMSUB: {
        if (ee::f_dest(w) != 0xe) { unsupported(ins); break; } // only the documented .xyz form
        bool acc = ins.op == Op::VOPMULA;
        Inst i = vu(ins, acc ? Vop::OPMULA : Vop::OPMSUB, 0xe, 4);
        if (!acc) i.dst = Value::vf(ee::f_fd(w));
        i.a = Value::vf(ee::f_fs(w));
        i.b = Value::vf(ee::f_ft(w));
        push(i);
        break;
    }
    default:
        if (!vu_arith(ins)) unsupported(ins);
        break;
    }
}

Inst Lifter::vu(const ee::Instruction& ins, Vop op, unsigned dest, unsigned sel) const {
    Inst i = base(ins);
    i.op = ir::Op::Vu;
    i.vop = op;
    i.vdest = static_cast<std::uint8_t>(dest);
    i.vsel = static_cast<std::uint8_t>(sel);
    return i;
}

// Lane-wise arithmetic in its vector / broadcast (bc) / Q forms, writing fd or ACC.
bool Lifter::vu_arith(const ee::Instruction& ins) {
    struct Row { Op op; Vop vop; unsigned form; }; // form: 0 vector, 1 bc, 2 Q
    static const Row rows[] = {
        {Op::VADD, Vop::ADD, 0}, {Op::VADDBC, Vop::ADD, 1}, {Op::VADDQ, Vop::ADD, 2},
        {Op::VSUB, Vop::SUB, 0}, {Op::VSUBBC, Vop::SUB, 1}, {Op::VSUBQ, Vop::SUB, 2},
        {Op::VMUL, Vop::MUL, 0}, {Op::VMULBC, Vop::MUL, 1}, {Op::VMULQ, Vop::MUL, 2},
        {Op::VMADD, Vop::MADD, 0}, {Op::VMADDBC, Vop::MADD, 1}, {Op::VMADDQ, Vop::MADD, 2},
        {Op::VMSUB, Vop::MSUB, 0}, {Op::VMSUBBC, Vop::MSUB, 1}, {Op::VMSUBQ, Vop::MSUB, 2},
        {Op::VMAX, Vop::MAX, 0}, {Op::VMAXBC, Vop::MAX, 1},
        {Op::VMINI, Vop::MINI, 0}, {Op::VMINIBC, Vop::MINI, 1},
        {Op::VADDA, Vop::ADDA, 0}, {Op::VADDABC, Vop::ADDA, 1}, {Op::VADDAQ, Vop::ADDA, 2},
        {Op::VSUBA, Vop::SUBA, 0}, {Op::VSUBABC, Vop::SUBA, 1}, {Op::VSUBAQ, Vop::SUBA, 2},
        {Op::VMULA, Vop::MULA, 0}, {Op::VMULABC, Vop::MULA, 1}, {Op::VMULAQ, Vop::MULA, 2},
        {Op::VMADDA, Vop::MADDA, 0}, {Op::VMADDABC, Vop::MADDA, 1}, {Op::VMADDAQ, Vop::MADDA, 2},
        {Op::VMSUBA, Vop::MSUBA, 0}, {Op::VMSUBABC, Vop::MSUBA, 1}, {Op::VMSUBAQ, Vop::MSUBA, 2},
    };
    const std::uint32_t w = ins.word;
    for (const auto& r : rows) {
        if (r.op != ins.op) continue;
        unsigned sel = r.form == 0 ? 4u : r.form == 1 ? ee::f_bc(w) : 5u;
        Inst i = vu(ins, r.vop, ee::f_dest(w), sel);
        bool to_acc = r.vop == Vop::ADDA || r.vop == Vop::SUBA || r.vop == Vop::MULA || r.vop == Vop::MADDA || r.vop == Vop::MSUBA;
        if (!to_acc) i.dst = Value::vf(ee::f_fd(w));
        i.a = Value::vf(ee::f_fs(w));
        if (r.form != 2) i.b = Value::vf(ee::f_ft(w));
        push(i);
        return true;
    }
    return false;
}

void Lifter::lift_cti(const ee::Instruction& ins, const ee::Instruction& ds, const ee::BasicBlock& b) {
    using O = ir::Op;
    const std::uint32_t a = ins.addr, w = ins.word, next = a + 8;
    const bool likely = ins.has(ee::flag::LK);

    if (ins.has(ee::flag::LN)) { // calls: block continues after them
        if (ins.op == Op::JAL) {
            data(O::Mov, kRa, Value::imm64(next), Value::none(), ins);
            lift_simple(ds);
            Inst c = base(ins); c.op = O::Call; c.addr = ee::jump_target(a, w); push(c);
            return;
        }
        if (ins.op == Op::JALR) {
            Value t = compute(O::Mov, G(f_rs(w)), Value::none(), ins);
            data(O::Mov, f_rd(w), Value::imm64(next), Value::none(), ins);
            lift_simple(ds);
            Inst c = base(ins); c.op = O::CallIndirect; c.a = t; push(c);
            return;
        }
        // bltzal / bgezal (+likely): link register is always written.
        Value c = branch_cond(ins);
        data(O::Mov, kRa, Value::imm64(next), Value::none(), ins);
        Label do_call = synth(), after = synth();
        if (!likely) lift_simple(ds);
        Inst br = base(ins); br.op = O::Branch; br.a = c; br.target = do_call; br.target2 = after; push(br);
        label(do_call);
        if (likely) lift_simple(ds);
        Inst call = base(ins); call.op = O::Call; call.addr = ee::branch_target(a, w); push(call);
        jump(after, ins);
        label(after);
        return;
    }

    if (ins.has(ee::flag::BR)) {
        const std::uint32_t target = ee::branch_target(a, w);
        const bool T = has_block(target), N = has_block(next);
        const bool cop = ins.op != Op::BEQ && ins.op != Op::BEQL && ins.op != Op::BNE && ins.op != Op::BNEL &&
                         ins.op != Op::BLEZ && ins.op != Op::BLEZL && ins.op != Op::BGTZ && ins.op != Op::BGTZL &&
                         ins.op != Op::BLTZ && ins.op != Op::BLTZL && ins.op != Op::BGEZ && ins.op != Op::BGEZL &&
                         ins.op != Op::BC1T && ins.op != Op::BC1TL && ins.op != Op::BC1F && ins.op != Op::BC1FL;
        if (cop || (!T && !N)) { // bc0x / bc2x (COP0/COP2 condition), or no successor known
            unsupported(ins);
            Inst r = base(ins); r.op = O::Return; push(r); // unreachable after the fault
            return;
        }
        // Analysis keeps only the reachable successors: one of them is missing
        // for always/never-taken branches; then no condition is evaluated.
        // (A likely branch to its own fall-through still depends on the
        // condition: the delay slot runs only when taken.)
        const bool two_way = T && N && (likely || target != next);
        Value c = two_way ? branch_cond(ins) : Value::none(); // read before the delay slot
        if (!likely) {
            lift_simple(ds);
            if (two_way) { Inst br = base(ins); br.op = O::Branch; br.a = c; br.target = at(target); br.target2 = at(next); push(br); }
            else jump(at(T ? target : next), ins);
        } else if (two_way) {
            Label taken = synth();
            Inst br = base(ins); br.op = O::Branch; br.a = c; br.target = taken; br.target2 = at(next); push(br);
            label(taken);
            lift_simple(ds);
            jump(at(target), ins);
        } else if (T) {
            lift_simple(ds); // always taken: delay slot executes
            jump(at(target), ins);
        } else {
            jump(at(next), ins); // never taken: likely delay slot nullified
        }
        return;
    }

    if (ins.op == Op::J) {
        lift_simple(ds);
        const std::uint32_t target = ee::jump_target(a, w);
        if (b.kind == ee::BlockEnd::TailCall) { Inst t = base(ins); t.op = O::TailCall; t.addr = target; push(t); }
        else jump(at(target), ins);
        return;
    }

    // jr: the target register is read before the delay slot (unless it is a return)
    Value t = b.kind == ee::BlockEnd::Return ? Value::none() : compute(O::Mov, G(f_rs(w)), Value::none(), ins);
    lift_simple(ds);
    Inst j = base(ins);
    switch (b.kind) {
    case ee::BlockEnd::Return: j.op = O::Return; break;
    case ee::BlockEnd::JumpTable:
        j.op = O::Switch;
        j.a = t;
        for (auto s : b.successors) j.cases.push_back({s, at(s)});
        break;
    default: j.op = O::IndirectJump; j.a = t; break;
    }
    push(j);
}

// DEC-187: a block ending in `mtc0 Status; ...; mtc0 $ra, ErrorEPC; eret`
// returns to the caller. Between the last mtc0 and the eret only sync and nop
// are accepted, and exactly one write of each register: any other eret stays
// unsupported. Returns the address of the Status write, or 0.
std::uint32_t Lifter::eret_return(const ee::BasicBlock& b) const {
    std::uint32_t status = 0, epc = 0;
    for (std::uint32_t a = b.start; a < b.end; a += 4) {
        const auto ins = ee::decode_at(a, *img_.word(a));
        if (ins.has_delay_slot()) return 0;
        if (ins.op == Op::ERET) return a + 4 == b.end && status && epc ? status : 0;
        if (epc && ins.op != Op::SYNC && ins.word != 0) return 0;
        if (ins.op != Op::MTC0) continue;
        if (f_rd(ins.word) == 12 && !status) status = a;
        else if (f_rd(ins.word) == 30 && f_rt(ins.word) == kRa && status) epc = a;
        else return 0;
    }
    return 0;
}

void Lifter::lift_block(const ee::BasicBlock& b) {
    const std::uint32_t status_write = eret_return(b);
    label(at(b.start));
    bool terminated = false;
    for (std::uint32_t a = b.start; a < b.end;) {
        auto ins = ee::decode_at(a, *img_.word(a));
        if (ins.has_delay_slot()) {
            auto ds = ee::decode_at(a + 4, *img_.word(a + 4));
            lift_cti(ins, ds, b);
            terminated = !ins.has(ee::flag::LN);
            a += 8;
            continue;
        }
        if (status_write && ins.op == Op::MTC0) {
            Inst i = base(ins);
            i.op = a == status_write ? ir::Op::IntrEnable : ir::Op::Nop; // ErrorEPC = $ra: the return below
            if (a == status_write) i.a = G(f_rt(ins.word));
            push(i);
        } else if (ins.op == Op::ERET) {
            if (!status_write) unsupported(ins);
            Inst r = base(ins); r.op = ir::Op::Return; push(r);
            terminated = true;
        } else {
            lift_simple(ins);
            terminated = ins.op == Op::BREAK;
        }
        a += 4;
    }
    if (!terminated) {
        // Attributed to the block's last instruction (no source instruction of its own).
        Inst k = base(ee::decode_at(b.end - 4, *img_.word(b.end - 4)));
        if (!b.successors.empty() && has_block(b.successors[0])) {
            k.op = ir::Op::Jump;
            k.target = at(b.successors[0]);
        } else {
            k.op = ir::Op::Return; // not expected for analysed code
        }
        push(k);
    }
}

} // namespace

bool variant_word_ok(std::uint32_t word, std::uint32_t alt) {
    if ((word & 0xffff0000u) != (alt & 0xffff0000u)) return false; // opcode, rs, rt
    switch (ee::decode(word)) {
    case ee::Op::ADDIU: case ee::Op::DADDIU: case ee::Op::SLTI: case ee::Op::SLTIU: case ee::Op::ANDI: case ee::Op::ORI: case ee::Op::LUI: return true;
    default: return false;
    }
}

Function lift(const ee::Function& f, const ee::CodeImage& image, const CodeVariant* variant) { return Lifter(f, image, variant).run(); }

} // namespace ps2::ir
