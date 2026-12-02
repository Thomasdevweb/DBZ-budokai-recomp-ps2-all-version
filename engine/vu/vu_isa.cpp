// FR : Décodage et affichage des instructions VU.
// See vu_isa.hpp.
#include "vu/vu_isa.hpp"

#include <cstdio>

namespace ps2::vu {

namespace {
struct Row { const char* mn; std::uint32_t mask, value; };
const Row kUpper[] = {
#define U(name, mn, m, v) {mn, m, v},
#include "vu/vu_upper.def"
#undef U
};
const Row kLower[] = {
#define L(name, mn, m, v) {mn, m, v},
#include "vu/vu_lower.def"
#undef L
};
constexpr std::size_t kUpperCount = sizeof kUpper / sizeof kUpper[0];
constexpr std::size_t kLowerCount = sizeof kLower / sizeof kLower[0];
static_assert(kUpperCount + 1 == static_cast<std::size_t>(Up::Count));
static_assert(kLowerCount + 1 == static_cast<std::size_t>(Lo::Count));
} // namespace

const char* up_name(Up op) {
    auto i = static_cast<std::size_t>(op);
    return i >= 1 && i <= kUpperCount ? kUpper[i - 1].mn : "invalid";
}
const char* lo_name(Lo op) {
    auto i = static_cast<std::size_t>(op);
    return i >= 1 && i <= kLowerCount ? kLower[i - 1].mn : "invalid";
}

Up decode_upper(std::uint32_t w) {
    w &= 0x07ffffffu; // I E M D T
    for (std::size_t i = 0; i < kUpperCount; ++i)
        if ((w & kUpper[i].mask) == kUpper[i].value) return static_cast<Up>(i + 1);
    return Up::Invalid;
}
Lo decode_lower(std::uint32_t w) {
    for (std::size_t i = 0; i < kLowerCount; ++i)
        if ((w & kLower[i].mask) == kLower[i].value) return static_cast<Lo>(i + 1);
    return Lo::Invalid;
}
Pair decode(std::uint32_t lower, std::uint32_t upper) {
    Pair p;
    p.lower = lower;
    p.upper = upper;
    p.up = decode_upper(upper);
    p.lo = (upper & kIBit) ? Lo::Invalid : decode_lower(lower);
    return p;
}

Arith arith(Up op) {
    static const struct { const char* prefix; Fam fam; } fams[] = {
        {"madd", Fam::MADD}, {"msub", Fam::MSUB}, {"mini", Fam::MINI}, {"max", Fam::MAX},
        {"mul", Fam::MUL}, {"add", Fam::ADD}, {"sub", Fam::SUB},
    };
    static const struct { const char* rest; Form form; bool acc; } forms[] = {
        {"", Form::Vec, false}, {"bc", Form::Bc, false}, {"q", Form::Q, false}, {"i", Form::I, false},
        {"a", Form::Vec, true}, {"abc", Form::Bc, true}, {"aq", Form::Q, true}, {"ai", Form::I, true},
    };
    const std::string mn = op == Up::Invalid ? "" : up_name(op);
    for (const auto& f : fams) {
        const std::string p = f.prefix;
        if (mn.rfind(p, 0) != 0) continue;
        const std::string rest = mn.substr(p.size());
        for (const auto& r : forms)
            if (rest == r.rest) return {f.fam, r.form, r.acc};
    }
    return {};
}

bool is_branch(Lo op) {
    switch (op) {
    case Lo::B: case Lo::BAL: case Lo::IBEQ: case Lo::IBNE: case Lo::IBGEZ: case Lo::IBGTZ: case Lo::IBLEZ: case Lo::IBLTZ:
    case Lo::JR: case Lo::JALR: return true;
    default: return false;
    }
}
bool is_indirect(Lo op) { return op == Lo::JR || op == Lo::JALR; }
bool is_conditional(Lo op) {
    switch (op) {
    case Lo::IBEQ: case Lo::IBNE: case Lo::IBGEZ: case Lo::IBGTZ: case Lo::IBLEZ: case Lo::IBLTZ: return true;
    default: return false;
    }
}

namespace {
std::string dest(unsigned d) {
    std::string s = ".";
    if (d & 8) s += 'x';
    if (d & 4) s += 'y';
    if (d & 2) s += 'z';
    if (d & 1) s += 'w';
    return d ? s : ".none";
}
const char kLane[] = "xyzw";
std::string vf(unsigned r) { return "vf" + std::to_string(r); }
std::string vi(unsigned r) { return "vi" + std::to_string(r); }
std::string hex(std::uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "0x%x", v); return b; }
std::string sdec(std::int32_t v) { return std::to_string(v); }

std::string fmt_upper(Up op, std::uint32_t w) {
    std::string mn = up_name(op);
    const unsigned d = f_dest(w), ft = f_ft(w), fs = f_fs(w), fd = f_fd(w);
    if (op == Up::NOP) return mn;
    if (op == Up::CLIPW) return mn + dest(d) + " " + vf(fs) + ", " + vf(ft) + ".w";
    if (op == Up::ABS || (op >= Up::FTOI0 && op <= Up::ITOF15)) return mn + dest(d) + " " + vf(ft) + ", " + vf(fs);
    if (op == Up::OPMULA) return mn + dest(d) + " ACC, " + vf(fs) + ", " + vf(ft);
    if (op == Up::OPMSUB) return mn + dest(d) + " " + vf(fd) + ", " + vf(fs) + ", " + vf(ft);
    const Arith a = arith(op);
    std::string third = a.form == Form::Bc ? vf(ft) + "." + kLane[f_bc(w)] : a.form == Form::Q ? "Q" : a.form == Form::I ? "I" : vf(ft);
    return mn + dest(d) + " " + (a.acc ? std::string("ACC") : vf(fd)) + ", " + vf(fs) + ", " + third;
}

std::string target(std::uint32_t w, std::uint32_t pc) { return hex((pc + 8 + static_cast<std::uint32_t>(imm11(w) * 8)) & 0x3fff); }

std::string fmt_lower(Lo op, std::uint32_t w, std::uint32_t pc) {
    std::string mn = lo_name(op);
    const unsigned d = f_dest(w), t = f_ft(w), s = f_fs(w), id = f_fd(w);
    auto fsf = [&] { return std::string(".") + kLane[f_fsf(w)]; };
    auto ftf = [&] { return std::string(".") + kLane[f_ftf(w)]; };
    switch (op) {
    case Lo::LQ: return mn + dest(d) + " " + vf(t) + ", " + sdec(imm11(w)) + "(" + vi(s) + ")";
    case Lo::SQ: return mn + dest(d) + " " + vf(s) + ", " + sdec(imm11(w)) + "(" + vi(t) + ")";
    case Lo::LQI: return mn + dest(d) + " " + vf(t) + ", (" + vi(s) + "++)";
    case Lo::LQD: return mn + dest(d) + " " + vf(t) + ", (--" + vi(s) + ")";
    case Lo::SQI: return mn + dest(d) + " " + vf(s) + ", (" + vi(t) + "++)";
    case Lo::SQD: return mn + dest(d) + " " + vf(s) + ", (--" + vi(t) + ")";
    case Lo::ILW: case Lo::ISW: return mn + dest(d) + " " + vi(t) + ", " + sdec(imm11(w)) + "(" + vi(s) + ")";
    case Lo::ILWR: case Lo::ISWR: return mn + dest(d) + " " + vi(t) + ", (" + vi(s) + ")";
    case Lo::IADD: case Lo::ISUB: case Lo::IAND: case Lo::IOR: return mn + " " + vi(id) + ", " + vi(s) + ", " + vi(t);
    case Lo::IADDI: return mn + " " + vi(t) + ", " + vi(s) + ", " + sdec(imm5(w));
    case Lo::IADDIU: case Lo::ISUBIU: return mn + " " + vi(t) + ", " + vi(s) + ", " + hex(imm15(w));
    case Lo::DIV: case Lo::RSQRT: return mn + " Q, " + vf(s) + fsf() + ", " + vf(t) + ftf();
    case Lo::SQRT: return mn + " Q, " + vf(t) + ftf();
    case Lo::WAITQ: case Lo::WAITP: return mn;
    case Lo::MOVE: case Lo::MR32: return mn + dest(d) + " " + vf(t) + ", " + vf(s);
    case Lo::MFIR: return mn + dest(d) + " " + vf(t) + ", " + vi(s);
    case Lo::MTIR: return mn + " " + vi(t) + ", " + vf(s) + fsf();
    case Lo::XTOP: case Lo::XITOP: case Lo::FCGET: return mn + " " + vi(t);
    case Lo::XGKICK: return mn + " " + vi(s);
    case Lo::FCAND: case Lo::FCOR: case Lo::FCEQ: return mn + " vi1, " + hex(imm24(w));
    case Lo::FCSET: return mn + " " + hex(imm24(w));
    case Lo::FMAND: case Lo::FMEQ: case Lo::FMOR: return mn + " " + vi(t) + ", " + vi(s);
    case Lo::FSAND: case Lo::FSEQ: case Lo::FSOR: return mn + " " + vi(t) + ", " + hex((w & 0x7ff) | ((w >> 21) & 1) << 11);
    case Lo::FSSET: return mn + " " + hex((w & 0x7ff) | ((w >> 21) & 1) << 11);
    case Lo::B: return mn + " " + target(w, pc);
    case Lo::BAL: return mn + " " + vi(t) + ", " + target(w, pc);
    case Lo::IBEQ: case Lo::IBNE: return mn + " " + vi(t) + ", " + vi(s) + ", " + target(w, pc);
    case Lo::IBGEZ: case Lo::IBGTZ: case Lo::IBLEZ: case Lo::IBLTZ: return mn + " " + vi(s) + ", " + target(w, pc);
    case Lo::JR: return mn + " " + vi(s);
    case Lo::JALR: return mn + " " + vi(t) + ", " + vi(s);
    case Lo::MFP: return mn + dest(d) + " " + vf(t) + ", P";
    case Lo::RGET: case Lo::RNEXT: return mn + dest(d) + " " + vf(t) + ", R";
    case Lo::RINIT: case Lo::RXOR: return mn + " R, " + vf(s) + fsf();
    case Lo::EATAN: case Lo::EEXP: case Lo::ERCPR: case Lo::ERSQRT: case Lo::ESIN: case Lo::ESQRT:
        return mn + " P, " + vf(s) + fsf();
    case Lo::EATANXY: case Lo::EATANXZ: case Lo::ELENG: case Lo::ERLENG: case Lo::ERSADD: case Lo::ESADD: case Lo::ESUM:
        return mn + " P, " + vf(s);
    default: return "invalid " + hex(w);
    }
}
} // namespace

std::string format(const Pair& p, std::uint32_t pc) {
    std::string u = p.up == Up::Invalid ? "invalid " + hex(p.upper & 0x07ffffffu) : fmt_upper(p.up, p.upper);
    std::string flags;
    if (p.upper & kEBit) flags += 'e';
    if (p.upper & kMBit) flags += 'm';
    if (p.upper & kDBit) flags += 'd';
    if (p.upper & kTBit) flags += 't';
    if (!flags.empty()) u += " [" + flags + "]";
    std::string l = p.ibit() ? "loi " + hex(p.lower) : fmt_lower(p.lo, p.lower, pc);
    return u + " | " + l;
}

} // namespace ps2::vu
