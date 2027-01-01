// FR : Traduit la représentation intermédiaire (IR) d'une fonction EE en code C.
#include "backends/c/c_emitter.hpp"

#include "ee/ee_isa.hpp"
#include "ir/idle.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <vector>

namespace ps2::backend {
namespace {

using ir::Inst;
using ir::Kind;
using ir::Op;
using ir::Value;

std::string fmt(const char* f, auto... args) {
    char b[256];
    std::snprintf(b, sizeof b, f, args...);
    return b;
}

std::string label_name(const ir::Label& l) { return l.synthetic ? fmt("S_%u", l.id) : fmt("L_%08x", l.id); }

std::string val(const Value& v) {
    switch (v.kind) {
    case Kind::Gpr: return v.index == 0 ? "UINT64_C(0)" : fmt("c->gpr[%u][0]", v.index);
    case Kind::Temp: return fmt("t%u", v.index);
    case Kind::Imm:
        if (v.alt_mask) // code variant (DEC-130), chosen once by the runtime
            return fmt("(c->variant & 0x%xu ? UINT64_C(0x%llx) : UINT64_C(0x%llx))", v.alt_mask, static_cast<unsigned long long>(v.alt),
                       static_cast<unsigned long long>(v.imm));
        return fmt("UINT64_C(0x%llx)", static_cast<unsigned long long>(v.imm));
    case Kind::Lo: return fmt("c->lo[%u]", v.index);
    case Kind::Hi: return fmt("c->hi[%u]", v.index);
    case Kind::Sa: return "(uint64_t)c->sa";
    case Kind::Vf: return "/*vf*/0"; // never read as a scalar (VU helpers take register numbers)
    case Kind::Fpr: return fmt("(uint64_t)c->fpr[%u]", v.index);
    case Kind::None: break;
    }
    throw std::logic_error("C emitter: missing operand");
}

// Escape a disassembly string for a C comment.
std::string comment_safe(std::string s) {
    for (std::size_t p; (p = s.find("*/")) != std::string::npos;) s.replace(p, 2, "* /");
    return s;
}

class FunctionEmitter {
public:
    FunctionEmitter(const ir::Function& f, const std::set<std::uint32_t>& module, const CEmitOptions& opt)
        : f_(f), module_(module), opt_(opt), idle_(ir::find_idle_loops(f)) {
        for (const auto& i : f.code) {
            if (i.op == Op::Jump) used_.insert(i.target);
            if (i.op == Op::Branch) { used_.insert(i.target); used_.insert(i.target2); }
            if (i.op == Op::Switch) for (const auto& c : i.cases) used_.insert(c.second);
        }
    }

    std::string run() {
        std::string s = "void " + c_function_name(f_.entry) + "(Ps2Ctx* c) {\n";
        for (std::uint32_t t = 0; t < f_.temp_count; t += 12) {
            s += "    uint64_t";
            for (std::uint32_t u = t; u < std::min(f_.temp_count, t + 12); ++u) s += fmt("%s t%u = 0", u == t ? "" : ",", u);
            s += ";\n";
        }
        // Guest instructions of each block (from a guest label to the next):
        // the block's cost for the guest clock (PS2_BLOCK, DEC-018).
        std::vector<std::uint32_t> block_insns;
        {
            std::set<std::uint32_t> seen;
            for (const auto& i : f_.code) {
                if (i.op == Op::Label && !i.target.synthetic) { block_insns.push_back(0); seen.clear(); continue; }
                if (i.op != Op::Label && !block_insns.empty() && i.word != 0xffffffffu && seen.insert(i.guest).second)
                    ++block_insns.back();
            }
        }
        std::size_t block = 0;
        std::uint32_t last_guest = 0xffffffffu;
        // idle-wait loops (DEC-038): entering a loop forgets the last
        // iteration recorded by ps2_idle
        if (idle_.entry_head) s += "    PS2_IDLE_ENTER(c);\n";
        for (std::size_t n = 0; n < f_.code.size(); ++n) {
            const Inst& i = f_.code[n];
            if (i.op == Op::Label) {
                if (idle_.label_entries.count(n)) s += "    PS2_IDLE_ENTER(c);\n";
                if (used_.count(i.target)) s += label_name(i.target) + ":\n";
                if (!i.target.synthetic) s += fmt("    PS2_BLOCK(c, 0x%08xu, %uu);\n", i.target.id, block_insns[block++]);
                else if (used_.count(i.target)) s += "    ;\n";
                continue;
            }
            if (opt_.guest_comments && i.guest != last_guest && i.word != 0xffffffffu) {
                last_guest = i.guest;
                s += fmt("    /* %08x  ", i.guest) + comment_safe(ee::format(ee::decode_at(i.guest, i.word))) + " */\n";
            }
            s += stmt(i, idle_.edges[n]);
        }
        return s + "}\n";
    }

private:
    std::string pc(const Inst& i) const { return fmt("0x%08xu", i.guest); }
    std::string addr(const Inst& i) const {
        std::string base = val(i.a);
        if (i.offset == 0) return "(uint32_t)(" + base + ")";
        if (i.offset > 0) return "(uint32_t)(" + base + fmt(" + %uu)", static_cast<unsigned>(i.offset));
        return "(uint32_t)(" + base + fmt(" - %uu)", static_cast<unsigned>(-static_cast<std::int64_t>(i.offset)));
    }
    static std::string vu(const Inst& i) {
        using ir::Vop;
        const unsigned d = i.vdest, s = i.a.index, t = i.b.index, sel = i.vsel;
        const unsigned fd = i.dst.index;
        switch (i.vop) {
        case Vop::ADD: case Vop::SUB: case Vop::MUL: case Vop::MADD: case Vop::MSUB: case Vop::MAX: case Vop::MINI:
            return fmt("    ps2_%s(c, 0x%xu, %u, %u, %u, %u);\n", ir::vop_name(i.vop), d, fd, s, t, sel);
        case Vop::ADDA: case Vop::SUBA: case Vop::MULA: case Vop::MADDA: case Vop::MSUBA:
            return fmt("    ps2_%s(c, 0x%xu, %u, %u, %u);\n", ir::vop_name(i.vop), d, s, t, sel);
        case Vop::OPMULA: return fmt("    ps2_vopmula(c, %u, %u);\n", s, t);
        case Vop::OPMSUB: return fmt("    ps2_vopmsub(c, %u, %u, %u);\n", fd, s, t);
        case Vop::MOVE: case Vop::MR32: case Vop::FTOI0: return fmt("    ps2_%s(c, 0x%xu, %u, %u);\n", ir::vop_name(i.vop), d, fd, s);
        case Vop::DIV: case Vop::RSQRT: return fmt("    ps2_%s(c, %u, %u, %u, %u);\n", ir::vop_name(i.vop), s, i.vfsf, t, i.vftf);
        case Vop::SQRT: return fmt("    ps2_vsqrt(c, %u, %u);\n", t, i.vftf);
        case Vop::QMTC2: return fmt("    ps2_qmtc2(c, %u, c->gpr[%u]);\n", fd, i.a.index);
        case Vop::QMFC2: return fmt("    ps2_qmfc2(c, c->gpr[%u], %u);\n", fd, s);
        case Vop::CFC2:
            if (i.dst.is_none()) return fmt("    (void)ps2_cfc2(c, %u, 0x%08xu, 0x%08xu);\n", i.addr, i.guest, i.word);
            return fmt("    c->gpr[%u][0] = ps2_sext32(ps2_cfc2(c, %u, 0x%08xu, 0x%08xu));\n", fd, i.addr, i.guest, i.word);
        case Vop::CTC2: return fmt("    ps2_ctc2(c, %u, (uint32_t)c->gpr[%u][0], 0x%08xu, 0x%08xu);\n", i.addr, s, i.guest, i.word);
        }
        return "";
    }
    std::string call(std::uint32_t target, const Inst& i) const {
        if (module_.count(target))
            return "    ps2_enter(c, " + pc(i) + ");\n    " + c_function_name(target) + "(c);\n    ps2_leave(c);\n";
        return fmt("    ps2_call(c, 0x%08xu, ", target) + pc(i) + ");\n";
    }

    // goto with the idle-loop marker of the edge (bit 0/1: back edge, 2/3: entry)
    std::string go(const ir::Label& l, unsigned back, unsigned entry, std::uint8_t edge) const {
        if (edge & back) return fmt("{ PS2_IDLE(c, 0x%08xu); goto ", l.id) + label_name(l) + "; }";
        if (edge & entry) return "{ PS2_IDLE_ENTER(c); goto " + label_name(l) + "; }";
        return "goto " + label_name(l) + ";";
    }

    std::string stmt(const Inst& i, std::uint8_t edge = 0) const {
        const std::string D = i.dst.is_none() ? "" : val(i.dst);
        auto A = [&] { return val(i.a); };
        auto B = [&] { return val(i.b); };
        auto set = [&](const std::string& e) {
            if (i.dst.kind == Kind::Fpr) return fmt("    c->fpr[%u] = (uint32_t)(", i.dst.index) + e + ");\n";
            if (i.dst.kind == Kind::Sa) return "    c->sa = (uint32_t)(" + e + ");\n";
            return "    " + D + " = " + e + ";\n";
        };
        switch (i.op) {
        case Op::Mov: return set(A());
        case Op::Add32: return set("ps2_sext32(" + A() + " + " + B() + ")");
        case Op::Sub32: return set("ps2_sext32(" + A() + " - " + B() + ")");
        case Op::Add32Ov: return set("ps2_add32ov(c, " + A() + ", " + B() + ", " + pc(i) + ")");
        case Op::Sub32Ov: return set("ps2_sub32ov(c, " + A() + ", " + B() + ", " + pc(i) + ")");
        case Op::Add64Ov: return set("ps2_add64ov(c, " + A() + ", " + B() + ", " + pc(i) + ")");
        case Op::Sub64Ov: return set("ps2_sub64ov(c, " + A() + ", " + B() + ", " + pc(i) + ")");
        case Op::Add64: return set(A() + " + " + B());
        case Op::Sub64: return set(A() + " - " + B());
        case Op::And: return set(A() + " & " + B());
        case Op::Or: return set(A() + " | " + B());
        case Op::Xor: return set(A() + " ^ " + B());
        case Op::Nor: return set("~(" + A() + " | " + B() + ")");
        case Op::Shl32: return set("ps2_sext32((uint64_t)((uint32_t)" + A() + " << (" + B() + " & 31)))");
        case Op::Shr32: return set("ps2_sext32((uint64_t)((uint32_t)" + A() + " >> (" + B() + " & 31)))");
        case Op::Sar32: return set("ps2_sar32(" + A() + ", " + B() + ")");
        case Op::Shl64: return set(A() + " << (" + B() + " & 63)");
        case Op::Shr64: return set(A() + " >> (" + B() + " & 63)");
        case Op::Sar64: return set("ps2_sar64(" + A() + ", " + B() + ")");
        case Op::SltS: return set("ps2_slts(" + A() + ", " + B() + ")");
        case Op::SltU: return set("(uint64_t)(" + A() + " < " + B() + ")");
        case Op::Eq: return set("(uint64_t)(" + A() + " == " + B() + ")");
        case Op::Ne: return set("(uint64_t)(" + A() + " != " + B() + ")");
        case Op::LtzS: return set(A() + " >> 63");
        case Op::LezS: return set("(uint64_t)((" + A() + " >> 63) | (uint64_t)(" + A() + " == 0))");
        case Op::GtzS: return set("(uint64_t)((" + A() + " >> 63) == 0 && " + A() + " != 0)");
        case Op::GezS: return set("(uint64_t)((" + A() + " >> 63) == 0)");
        case Op::Select: return "    if (" + B() + ") " + D + " = " + A() + ";\n";
        case Op::MulS32: case Op::MulU32: case Op::MaddS32: case Op::MaddU32: {
            const char* fn = i.op == Op::MulS32 ? "ps2_mult" : i.op == Op::MulU32 ? "ps2_multu" : i.op == Op::MaddS32 ? "ps2_madd" : "ps2_maddu";
            std::string s = fmt("    %s(c, %u, ", fn, i.pipe) + A() + ", " + B() + ");\n";
            if (!D.empty()) s += "    " + D + fmt(" = c->lo[%u];\n", i.pipe);
            return s;
        }
        case Op::DivS32: return fmt("    ps2_div(c, %u, ", i.pipe) + A() + ", " + B() + ");\n";
        case Op::DivU32: return fmt("    ps2_divu(c, %u, ", i.pipe) + A() + ", " + B() + ");\n";
        case Op::Vu: return vu(i);
        case Op::Cop0Read: return set(fmt("ps2_cop0_read(c, %u)", i.addr));
        case Op::IntrEnable: /* ei: pending interrupts are delivered at the next event point */
            if (!i.a.is_none()) return "    ps2_status_return(c, (uint32_t)" + A() + ", " + pc(i) + fmt(", 0x%08xu);\n", i.word);
            return i.addr ? "    c->intr_disabled = 0;\n    c->deadline = 0;\n" : "    c->intr_disabled = 1;\n";
        case Op::Load: {
            std::string e = "ps2_ld(c, " + addr(i) + fmt(", %u, %d, ", i.size, i.sign ? 1 : 0) + pc(i) + ")";
            return D.empty() ? "    (void)" + e + ";\n" : set(e);
        }
        case Op::Store: return "    ps2_st(c, " + addr(i) + fmt(", %u, ", i.size) + B() + ", " + pc(i) + ");\n";
        case Op::LoadQ:
            if (i.dst.kind == Kind::Vf) return "    ps2_lqc2(c, " + addr(i) + fmt(", %u, ", i.dst.index) + pc(i) + ");\n";
            return "    ps2_lq(c, " + addr(i) + ", " + (D.empty() ? std::string("NULL") : fmt("c->gpr[%u]", i.dst.index)) + ", " + pc(i) + ");\n";
        case Op::StoreQ:
            if (i.b.kind == Kind::Vf) return "    ps2_sqc2(c, " + addr(i) + fmt(", %u, ", i.b.index) + pc(i) + ");\n";
            return "    ps2_sq(c, " + addr(i) + fmt(", c->gpr[%u], ", i.b.index) + pc(i) + ");\n";
        case Op::LoadPart: case Op::StorePart: {
            static const char* names[] = {"ps2_lwl", "ps2_lwr", "ps2_ldl", "ps2_ldr", "ps2_swl", "ps2_swr", "ps2_sdl", "ps2_sdr"};
            std::string e = std::string(names[static_cast<int>(i.part)]) + "(c, " + addr(i) + ", " + B() + ", " + pc(i) + ")";
            if (i.op == Op::StorePart) return "    " + e + ";\n";
            return D.empty() ? "    (void)" + e + ";\n" : set(e);
        }
        case Op::Fpu: {
            auto idx = [](const Value& v) { return v.is_none() ? 0u : v.index; };
            switch (i.fop) {
            case ir::Fop::MFC1: return "    " + D + fmt(" = ps2_sext32(c->fpr[%u]);\n", i.a.index);
            case ir::Fop::MTC1: return fmt("    c->fpr[%u] = (uint32_t)", i.dst.index) + A() + ";\n";
            case ir::Fop::CFC1: return "    " + D + fmt(" = ps2_sext32(ps2_cfc1(c, %u));\n", static_cast<unsigned>(i.a.imm));
            case ir::Fop::CTC1: return fmt("    ps2_ctc1(c, %u, (uint32_t)", static_cast<unsigned>(i.b.imm)) + A() + ");\n";
            case ir::Fop::GETC: return "    " + D + " = (uint64_t)((c->fcr31 >> 23) & 1u);\n";
            default: {
                std::string n = std::string("ps2_") + ir::fop_name(i.fop);
                for (auto& ch : n) if (ch == '.') ch = '_';
                return "    " + n + fmt("(c, %u, %u, %u);\n", idx(i.dst), idx(i.a), idx(i.b));
            }
            }
        }
        case Op::Mmi: {
            if (i.mmi == ir::Mmi::QFSRV)
                return fmt("    ps2_qfsrv(c->gpr[%u], c->gpr[%u], c->gpr[%u], c->sa);\n", i.dst.index, i.a.index, i.b.index);
            static const char* names[] = {"ps2_pand", "ps2_por", "ps2_pxor", "ps2_pnor", "ps2_pcpyld", "ps2_pcpyud", "ps2_psubb", "ps2_paddub", "ps2_psubw", "ps2_pcpyh", "ps2_qfsrv",
                                          "ps2_paddh", "ps2_paddsh", "ps2_padduw", "ps2_pcgth", "ps2_pmaxh", "ps2_pminh", "ps2_pextlb", "ps2_pextub", "ps2_ppacb",
                                          "ps2_psllh", "ps2_psrlh", "ps2_psrah"};
            if (i.mmi >= ir::Mmi::PSLLH)
                return std::string("    ") + names[static_cast<int>(i.mmi)] + fmt("(c->gpr[%u], c->gpr[%u], %u);\n", i.dst.index, i.b.index, static_cast<unsigned>(i.offset));
            return std::string("    ") + names[static_cast<int>(i.mmi)] + fmt("(c->gpr[%u], c->gpr[%u], c->gpr[%u]);\n", i.dst.index, i.a.index, i.b.index);
        }
        case Op::Jump: return "    " + go(i.target, 1, 4, edge) + "\n";
        case Op::Branch: return "    if (" + A() + ") " + go(i.target, 1, 4, edge) + " else " + go(i.target2, 2, 8, edge) + "\n";
        case Op::Call: return call(i.addr, i);
        case Op::CallIndirect: return "    ps2_call(c, (uint32_t)" + A() + ", " + pc(i) + ");\n";
        case Op::TailCall: return call(i.addr, i) + "    return;\n";
        case Op::Return: return "    return;\n";
        case Op::Switch: {
            std::string s = "    switch ((uint32_t)" + A() + ") {\n";
            std::set<std::uint32_t> seen;
            for (const auto& [k, l] : i.cases)
                if (seen.insert(k).second) s += fmt("    case 0x%08xu: goto ", k) + label_name(l) + ";\n";
            return s + "    default: ps2_fault(c, PS2_FAULT_JUMP, " + pc(i) + ", (uint32_t)" + A() + ");\n    }\n";
        }
        case Op::IndirectJump: return "    ps2_call(c, (uint32_t)" + A() + ", " + pc(i) + ");\n    return;\n";
        case Op::Trap: return "    if (" + A() + ") ps2_fault(c, PS2_FAULT_TRAP, " + pc(i) + ", 0);\n";
        case Op::Syscall: return "    ps2_syscall(c, " + pc(i) + fmt(", 0x%xu);\n", i.addr);
        case Op::Break: return "    ps2_fault(c, PS2_FAULT_BREAK, " + pc(i) + fmt(", 0x%xu);\n", i.addr);
        case Op::Nop: return "    /* no native effect */\n";
        case Op::Unsupported: return "    ps2_fault(c, PS2_FAULT_UNSUPPORTED, " + pc(i) + fmt(", 0x%08xu);\n", i.word);
        case Op::Label: break;
        }
        throw std::logic_error("C emitter: unhandled op");
    }

    const ir::Function& f_;
    const std::set<std::uint32_t>& module_;
    const CEmitOptions& opt_;
    std::set<ir::Label> used_;
    ir::IdleLoops idle_;
};

} // namespace

std::string c_function_name(std::uint32_t entry) { return fmt("f_%08x", entry); }

std::vector<std::string> emit_c_parts(const std::vector<ir::Function>& functions, std::size_t parts, const CEmitOptions& opt) {
    if (parts == 0) throw std::invalid_argument("emit_c_parts: parts must be at least 1");
    std::vector<const ir::Function*> sorted;
    std::set<std::uint32_t> module;
    for (const auto& f : functions) {
        auto errs = ir::verify(f);
        if (!errs.empty()) throw std::runtime_error(fmt("IR of %08x is invalid: ", f.entry) + errs.front());
        if (!module.insert(f.entry).second) throw std::runtime_error(fmt("duplicate function %08x", f.entry));
        sorted.push_back(&f);
    }
    std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->entry < b->entry; });

    // every part repeats the header and all prototypes (no static symbol is
    // emitted, so the parts link together); bodies are split in address
    // order, balanced by size; part 0 also holds the dispatch table
    std::string head = "/* Generated by ps2-recomp (C backend). Do not edit, do not distribute:\n"
                       " * derived from the user's game executable. */\n"
                       "#include \"runtime/ps2_runtime.h\"\n\n"
                       "/* tables found by the game host in a shared library (DEC-063) */\n"
                       "#ifndef PS2_EXPORT\n#if defined(_WIN32)\n#define PS2_EXPORT __declspec(dllexport)\n#elif defined(__GNUC__) || defined(__clang__)\n"
                       "#define PS2_EXPORT __attribute__((visibility(\"default\")))\n"
                       "#else\n#define PS2_EXPORT\n#endif\n#endif\n\n";
    for (auto* f : sorted) head += "void " + c_function_name(f->entry) + "(Ps2Ctx* c);\n";
    head += "\n";
    std::vector<std::string> bodies;
    std::size_t total = 0;
    for (auto* f : sorted) {
        bodies.push_back(FunctionEmitter(*f, module, opt).run() + "\n");
        total += bodies.back().size();
    }
    std::string table = "PS2_EXPORT const Ps2FuncEntry " + opt.table_prefix + "_functions[] = {\n";
    for (auto* f : sorted) table += fmt("    {0x%08xu, ", f->entry) + c_function_name(f->entry) + "},\n";
    if (sorted.empty()) table += "    {0, 0},\n";
    table += "};\nPS2_EXPORT const size_t " + opt.table_prefix + fmt("_function_count = %zu;\n", sorted.size());
    // code variants compiled in (DEC-130): the runtime enables only these bits
    table += "PS2_EXPORT const uint32_t " + opt.table_prefix + fmt("_code_variants = 0x%xu;\n", opt.code_variants);

    std::vector<std::string> out(parts, head);
    std::size_t done = 0, k = 0;
    for (auto& b : bodies) {
        // move to the next part once this one holds its share of the bytes
        while (k + 1 < parts && done >= total * (k + 1) / parts) ++k;
        out[k] += b;
        done += b.size();
    }
    out[0] += table;
    return out;
}

std::string emit_c(const std::vector<ir::Function>& functions, const CEmitOptions& opt) {
    return emit_c_parts(functions, 1, opt).front();
}

} // namespace ps2::backend
