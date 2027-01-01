// FR : Représentation intermédiaire (IR) des instructions.
#include "ir/ir.hpp"

#include <cstdio>
#include <set>

namespace ps2::ir {
namespace {

std::string hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

std::string addr8(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

bool is_data_dst_op(Op op) {
    switch (op) {
    case Op::Mov: case Op::Add32: case Op::Sub32: case Op::Add32Ov: case Op::Sub32Ov: case Op::Add64:
    case Op::Sub64: case Op::Add64Ov: case Op::Sub64Ov: case Op::And: case Op::Or: case Op::Xor: case Op::Nor:
    case Op::Shl32: case Op::Shr32: case Op::Sar32: case Op::Shl64: case Op::Shr64: case Op::Sar64:
    case Op::SltS: case Op::SltU: case Op::Eq: case Op::Ne: case Op::LtzS: case Op::LezS: case Op::GtzS:
    case Op::GezS: case Op::Select:
        return true;
    default: return false;
    }
}

} // namespace

bool is_terminator(Op op) {
    switch (op) {
    case Op::Jump: case Op::Branch: case Op::TailCall: case Op::Return: case Op::Switch:
    case Op::IndirectJump: case Op::Break:
        return true;
    default: return false;
    }
}

const char* op_name(Op op) {
    switch (op) {
#define N(x) case Op::x: return #x;
    N(Mov) N(Add32) N(Sub32) N(Add32Ov) N(Sub32Ov) N(Add64) N(Sub64) N(Add64Ov) N(Sub64Ov) N(And) N(Or) N(Xor)
    N(Nor) N(Shl32) N(Shr32) N(Sar32) N(Shl64) N(Shr64) N(Sar64) N(SltS) N(SltU) N(Eq) N(Ne) N(LtzS) N(LezS)
    N(GtzS) N(GezS) N(Select) N(MulS32) N(MulU32) N(MaddS32) N(MaddU32) N(DivS32) N(DivU32) N(Load) N(Store) N(LoadQ) N(StoreQ)
    N(LoadPart) N(StorePart) N(Mmi) N(Fpu) N(Vu) N(Label) N(Jump) N(Branch) N(Call) N(CallIndirect) N(TailCall) N(Return)
    N(Switch) N(IndirectJump) N(Trap) N(Syscall) N(Break) N(Nop) N(Cop0Read) N(IntrEnable) N(Unsupported)
#undef N
    }
    return "?";
}

const char* fop_name(Fop f) {
    static const char* n[] = {"add.s", "sub.s", "mul.s", "div.s", "sqrt.s", "rsqrt.s", "abs.s", "neg.s", "mov.s",
                              "adda.s", "suba.s", "mula.s", "madd.s", "msub.s", "madda.s", "msuba.s", "cvt.w.s",
                              "cvt.s.w", "max.s", "min.s", "c.f.s", "c.eq.s", "c.lt.s", "c.le.s", "mfc1", "mtc1",
                              "cfc1", "ctc1", "getc"};
    return n[static_cast<int>(f)];
}

const char* vop_name(Vop v) {
    static const char* n[] = {"vadd", "vsub", "vmul", "vmadd", "vmsub", "vmax", "vmini", "vadda", "vsuba", "vmula",
                              "vmadda", "vmsuba", "vopmula", "vopmsub", "vmove", "vmr32", "vdiv", "vsqrt", "vrsqrt", "vftoi0",
                              "qmtc2", "qmfc2", "cfc2", "ctc2"};
    return n[static_cast<int>(v)];
}

std::string to_string(const Value& v) {
    switch (v.kind) {
    case Kind::None: return "_";
    case Kind::Gpr: return "r" + std::to_string(v.index);
    case Kind::Temp: return "t" + std::to_string(v.index);
    case Kind::Imm: return v.alt_mask ? hex(v.imm) + "|variant:" + hex(v.alt) : hex(v.imm);
    case Kind::Lo: return v.index ? "LO1" : "LO";
    case Kind::Hi: return v.index ? "HI1" : "HI";
    case Kind::Sa: return "SA";
    case Kind::Vf: return "vf" + std::to_string(v.index);
    case Kind::Fpr: return "f" + std::to_string(v.index);
    }
    return "?";
}

std::string to_string(const Label& l) { return l.synthetic ? "S" + std::to_string(l.id) : "L_" + addr8(l.id); }

std::string to_string(const Inst& i) {
    std::string s = op_name(i.op);
    switch (i.op) {
    case Op::Label: return to_string(i.target) + ":";
    case Op::Jump: return s + " " + to_string(i.target);
    case Op::Branch: return s + " " + to_string(i.a) + " ? " + to_string(i.target) + " : " + to_string(i.target2);
    case Op::Call: case Op::TailCall: return s + " " + addr8(i.addr);
    case Op::Switch: {
        s += " " + to_string(i.a) + " [";
        for (const auto& [k, l] : i.cases) s += addr8(k) + "->" + to_string(l) + " ";
        return s + "]";
    }
    case Op::Load: case Op::LoadQ: case Op::LoadPart:
        return to_string(i.dst) + " = " + s + std::to_string(i.size) + (i.sign ? "s" : "u") + " [" + to_string(i.a) +
               (i.offset ? " + " + std::to_string(i.offset) : "") + "]";
    case Op::Store: case Op::StoreQ: case Op::StorePart:
        return s + std::to_string(i.size) + " [" + to_string(i.a) + (i.offset ? " + " + std::to_string(i.offset) : "") +
               "] = " + to_string(i.b);
    case Op::Unsupported: return s + " word=" + hex(i.word) + " @" + addr8(i.guest);
    case Op::MulS32: case Op::MulU32: case Op::MaddS32: case Op::MaddU32: case Op::DivS32: case Op::DivU32:
        return (i.dst.is_none() ? "" : to_string(i.dst) + " = ") + s + (i.pipe ? "[1] " : " ") + to_string(i.a) + ", " + to_string(i.b);
    case Op::Vu: {
        static const char* lanes = "xyzw";
        std::string out = i.dst.is_none() ? "" : to_string(i.dst) + " = ";
        out += vop_name(i.vop);
        out += ".";
        for (int k = 0; k < 4; ++k) if (i.vdest & (8 >> k)) out += lanes[k];
        if (!i.a.is_none()) out += " " + to_string(i.a);
        if (!i.b.is_none()) out += ", " + to_string(i.b);
        if (i.vsel < 4) out += std::string(".") + lanes[i.vsel] + "(bc)";
        if (i.vsel == 5) out += ", Q";
        return out;
    }
    case Op::Cop0Read: return to_string(i.dst) + " = " + s + " $" + std::to_string(i.addr);
    case Op::IntrEnable: return s + " " + (i.a.is_none() ? std::to_string(i.addr) : "status " + to_string(i.a));
    case Op::Fpu: {
        std::string out = i.dst.is_none() ? "" : to_string(i.dst) + " = ";
        out += fop_name(i.fop);
        if (!i.a.is_none()) out += " " + to_string(i.a);
        if (!i.b.is_none()) out += ", " + to_string(i.b);
        return out;
    }
    case Op::Mmi: {
        static const char* n[] = {"pand", "por", "pxor", "pnor", "pcpyld", "pcpyud", "psubb", "paddub", "psubw", "pcpyh", "qfsrv",
                                  "paddh", "paddsh", "padduw", "pcgth", "pmaxh", "pminh", "pextlb", "pextub", "ppacb", "psllh", "psrlh", "psrah"};
        if (i.mmi >= Mmi::PSLLH) return to_string(i.dst) + ".q = " + n[static_cast<int>(i.mmi)] + " " + to_string(i.b) + ".q, " + std::to_string(i.offset);
        return to_string(i.dst) + ".q = " + n[static_cast<int>(i.mmi)] + " " + to_string(i.a) + ".q, " + to_string(i.b) + ".q";
    }
    default: break;
    }
    std::string out;
    if (!i.dst.is_none()) out = to_string(i.dst) + " = ";
    out += s;
    if (!i.a.is_none()) out += " " + to_string(i.a);
    if (!i.b.is_none()) out += ", " + to_string(i.b);
    return out;
}

std::string to_string(const Function& f) {
    std::string s = "function " + addr8(f.entry) + " temps=" + std::to_string(f.temp_count) + "\n";
    for (const auto& i : f.code) s += (i.op == Op::Label ? "" : "    ") + to_string(i) + "\n";
    return s;
}

std::vector<std::string> verify(const Function& f) {
    std::vector<std::string> errs;
    std::set<Label> defined;
    for (const auto& i : f.code) {
        if (i.op == Op::Label && !defined.insert(i.target).second) errs.push_back("duplicate label " + to_string(i.target));
    }
    auto check_value = [&](const Value& v, const char* what, std::size_t n) {
        if (v.kind == Kind::Fpr && v.index >= 32) errs.push_back(std::string("bad fpr in ") + what + " #" + std::to_string(n));
        if (v.kind == Kind::Gpr && v.index >= 32) errs.push_back(std::string("bad gpr in ") + what + " #" + std::to_string(n));
        if (v.kind == Kind::Vf && v.index >= 32) errs.push_back(std::string("bad vf in ") + what + " #" + std::to_string(n));
        if ((v.kind == Kind::Lo || v.kind == Kind::Hi) && v.index > 1) errs.push_back(std::string("bad LO/HI pipeline in ") + what + " #" + std::to_string(n));
        if (v.kind == Kind::Temp && v.index >= f.temp_count) errs.push_back(std::string("bad temp in ") + what + " #" + std::to_string(n));
    };
    auto check_label = [&](const Label& l, std::size_t n) {
        if (!defined.count(l)) errs.push_back("undefined label " + to_string(l) + " #" + std::to_string(n));
    };
    std::set<std::uint32_t> assigned_temps;
    for (std::size_t n = 0; n < f.code.size(); ++n) {
        const Inst& i = f.code[n];
        check_value(i.dst, "dst", n);
        check_value(i.a, "a", n);
        check_value(i.b, "b", n);
        if (i.dst.kind == Kind::Gpr && i.dst.index == 0) errs.push_back("write to r0 #" + std::to_string(n));
        if (i.dst.kind == Kind::Imm) errs.push_back("immediate destination #" + std::to_string(n));
        for (const Value* v : {&i.a, &i.b}) {
            if (v->kind == Kind::Temp && !assigned_temps.count(v->index))
                errs.push_back("temp read before assignment #" + std::to_string(n));
        }
        if (i.dst.kind == Kind::Temp) assigned_temps.insert(i.dst.index);
        if (is_data_dst_op(i.op) && i.dst.is_none()) errs.push_back("data op without destination #" + std::to_string(n));
        if ((i.op == Op::Load || i.op == Op::Store) && i.size != 1 && i.size != 2 && i.size != 4 && i.size != 8)
            errs.push_back("bad access size #" + std::to_string(n));
        if ((i.op == Op::LoadQ && i.dst.kind != Kind::Gpr && i.dst.kind != Kind::Vf && !i.dst.is_none()) ||
            (i.op == Op::StoreQ && i.b.kind != Kind::Gpr && i.b.kind != Kind::Vf))
            errs.push_back("128-bit access needs a gpr #" + std::to_string(n));
        if (i.dst.kind == Kind::Fpr && i.op != Op::Fpu && i.op != Op::Load)
            errs.push_back("fpr destination outside FPU/load #" + std::to_string(n));
        if (i.op == Op::Load && i.dst.kind == Kind::Fpr && i.size != 4) errs.push_back("lwc1 must be 4 bytes #" + std::to_string(n));
        if (i.op == Op::Mmi && (i.dst.kind != Kind::Gpr || i.a.kind != Kind::Gpr || i.b.kind != Kind::Gpr))
            errs.push_back("MMI operands must be gprs #" + std::to_string(n));
        if (i.dst.kind == Kind::Vf && i.op != Op::Vu && i.op != Op::LoadQ)
            errs.push_back("vf destination outside VU/lqc2 #" + std::to_string(n));
        if (i.op == Op::Vu && (i.vdest > 15 || i.vsel > 5 || i.vfsf > 3 || i.vftf > 3)) errs.push_back("bad VU field #" + std::to_string(n));
        if (i.pipe > 1) errs.push_back("bad pipeline #" + std::to_string(n));
        if (i.op == Op::Cop0Read && i.addr != 12 && i.addr != 28) errs.push_back("COP0 register without native meaning #" + std::to_string(n));
        if (i.op == Op::Jump) check_label(i.target, n);
        if (i.op == Op::Branch) { check_label(i.target, n); check_label(i.target2, n); }
        if (i.op == Op::Switch) for (const auto& c : i.cases) check_label(c.second, n);
        // Explicit control flow: a label may only follow a terminator.
        if (i.op == Op::Label && n > 0 && !is_terminator(f.code[n - 1].op) && f.code[n - 1].op != Op::Label)
            errs.push_back("implicit fallthrough into " + to_string(i.target));
    }
    if (f.code.empty() || f.code.front().op != Op::Label) errs.push_back("function must start with a label");
    else if (f.code.front().target.synthetic || f.code.front().target.id != f.entry)
        errs.push_back("function must start with its entry label");
    if (!f.code.empty() && !is_terminator(f.code.back().op)) errs.push_back("function must end with a terminator");
    return errs;
}

} // namespace ps2::ir
