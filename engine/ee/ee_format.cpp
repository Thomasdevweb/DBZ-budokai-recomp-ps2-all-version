// FR : Affichage texte des instructions décodées (listing du désassembleur).
// Text rendering of decoded R5900 instructions. Conventions:
// registers with $ names, signed immediates in hex, branch/jump targets as
// absolute addresses, VU0 fields as vfN.dest / viN / ACC / Q / I / R.
#include "ee/ee_isa.hpp"

#include <cstdio>

namespace ps2::ee {
namespace {

constexpr const char* kGpr[32] = {
    "zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
    "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"};

constexpr const char* kXyzw = "xyzw";

std::string hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%x", v);
    return b;
}

std::string shex(std::int32_t v) {
    char b[16];
    if (v < 0) std::snprintf(b, sizeof b, "-0x%x", static_cast<unsigned>(-static_cast<std::int64_t>(v)));
    else std::snprintf(b, sizeof b, "0x%x", static_cast<unsigned>(v));
    return b;
}

std::string addr(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08x", v);
    return b;
}

std::string g(unsigned r) { return std::string("$") + kGpr[r & 31]; }
std::string fpr(unsigned r) { return "$f" + std::to_string(r & 31); }
std::string vf(unsigned r) { return "$vf" + std::to_string(r & 31); }
std::string vi(unsigned r) { return "$vi" + std::to_string(r & 31); }

std::string dest_suffix(std::uint32_t w) {
    std::string s = ".";
    std::uint32_t d = f_dest(w);
    for (int i = 0; i < 4; ++i) {
        if (d & (8u >> i)) s.push_back(kXyzw[i]);
    }
    return s == "." ? "" : s;
}

std::string mem(std::uint32_t w) { return shex(f_simm(w)) + "(" + g(f_rs(w)) + ")"; }

} // namespace

std::string_view gpr_name(unsigned r) { return kGpr[r & 31]; }

std::string format(const Instruction& ins) {
    const std::uint32_t w = ins.word;
    if (!ins.valid()) return ".word " + addr(w);
    const OpInfo& info = ins.info();
    std::string mn = info.mnemonic;
    std::string ops;
    const std::string d = dest_suffix(w);
    auto bc = [&] { return std::string(1, kXyzw[f_bc(w)]); };
    auto fsf = [&] { return std::string(1, kXyzw[(w >> 21) & 3]); };
    auto ftf = [&] { return std::string(1, kXyzw[(w >> 23) & 3]); };

    switch (info.fmt) {
    case Fmt::None: break;
    case Fmt::Target: ops = addr(jump_target(ins.addr, w)); break;
    case Fmt::RsRtOff: ops = g(f_rs(w)) + ", " + g(f_rt(w)) + ", " + addr(branch_target(ins.addr, w)); break;
    case Fmt::RsOff: ops = g(f_rs(w)) + ", " + addr(branch_target(ins.addr, w)); break;
    case Fmt::Off: ops = addr(branch_target(ins.addr, w)); break;
    case Fmt::RtRsImm: ops = g(f_rt(w)) + ", " + g(f_rs(w)) + ", " + shex(f_simm(w)); break;
    case Fmt::RtRsUimm: ops = g(f_rt(w)) + ", " + g(f_rs(w)) + ", " + hex(f_uimm(w)); break;
    case Fmt::RtImm: ops = g(f_rt(w)) + ", " + hex(f_uimm(w)); break;
    case Fmt::RtMem: ops = g(f_rt(w)) + ", " + mem(w); break;
    case Fmt::FtMem: ops = fpr(f_rt(w)) + ", " + mem(w); break;
    case Fmt::VftMem: ops = vf(f_rt(w)) + ", " + mem(w); break;
    case Fmt::CacheMem: ops = hex(f_rt(w)) + ", " + mem(w); break;
    case Fmt::PrefMem: ops = std::to_string(f_rt(w)) + ", " + mem(w); break;
    case Fmt::RdRtSa: ops = g(f_rd(w)) + ", " + g(f_rt(w)) + ", " + std::to_string(f_sa(w)); break;
    case Fmt::RdRtRs: ops = g(f_rd(w)) + ", " + g(f_rt(w)) + ", " + g(f_rs(w)); break;
    case Fmt::Rs: ops = g(f_rs(w)); break;
    case Fmt::Rd: ops = g(f_rd(w)); break;
    case Fmt::RdRs: ops = g(f_rd(w)) + ", " + g(f_rs(w)); break;
    case Fmt::RsRt: ops = g(f_rs(w)) + ", " + g(f_rt(w)); break;
    case Fmt::RdRsRt: ops = g(f_rd(w)) + ", " + g(f_rs(w)) + ", " + g(f_rt(w)); break;
    case Fmt::RdRt: ops = g(f_rd(w)) + ", " + g(f_rt(w)); break;
    case Fmt::RsImm: ops = g(f_rs(w)) + ", " + shex(f_simm(w)); break;
    case Fmt::Code: if ((w >> 6) & 0xfffff) ops = hex((w >> 6) & 0xfffff); break;
    case Fmt::SyncType: if (f_sa(w) & 0x10) mn = "sync.p"; break;
    case Fmt::Pmfhl: {
        static const char* kSub[5] = {".lw", ".uw", ".slw", ".lh", ".sh"};
        mn += kSub[f_sa(w) <= 4 ? f_sa(w) : 0];
        ops = g(f_rd(w));
        break;
    }
    case Fmt::Pmthl: mn += ".lw"; ops = g(f_rs(w)); break;
    case Fmt::RtC0: ops = g(f_rt(w)) + ", $" + std::to_string(f_rd(w)); break;
    case Fmt::RtFs: ops = g(f_rt(w)) + ", " + fpr(f_rd(w)); break;
    case Fmt::RtFcr: ops = g(f_rt(w)) + ", $fcr" + std::to_string(f_rd(w)); break;
    case Fmt::FdFsFt: ops = fpr(f_sa(w)) + ", " + fpr(f_rd(w)) + ", " + fpr(f_rt(w)); break;
    case Fmt::FdFs: ops = fpr(f_sa(w)) + ", " + fpr(f_rd(w)); break;
    case Fmt::FdFt: ops = fpr(f_sa(w)) + ", " + fpr(f_rt(w)); break;
    case Fmt::FsFt: ops = fpr(f_rd(w)) + ", " + fpr(f_rt(w)); break;
    case Fmt::RtVf: mn += (w & 1) ? ".i" : ".ni"; ops = g(f_rt(w)) + ", " + vf(f_rd(w)); break;
    case Fmt::RtVi: mn += (w & 1) ? ".i" : ".ni"; ops = g(f_rt(w)) + ", " + vi(f_rd(w)); break;
    case Fmt::V3: mn += d; ops = vf(f_fd(w)) + ", " + vf(f_fs(w)) + ", " + vf(f_ft(w)); break;
    case Fmt::V3bc: mn += bc() + d; ops = vf(f_fd(w)) + ", " + vf(f_fs(w)) + ", " + vf(f_ft(w)) + bc(); break;
    case Fmt::VQ: mn += d; ops = vf(f_fd(w)) + ", " + vf(f_fs(w)) + ", $Q"; break;
    case Fmt::VI: mn += d; ops = vf(f_fd(w)) + ", " + vf(f_fs(w)) + ", $I"; break;
    case Fmt::VAcc3: mn += d; ops = "$ACC, " + vf(f_fs(w)) + ", " + vf(f_ft(w)); break;
    case Fmt::VAccbc: mn += bc() + d; ops = "$ACC, " + vf(f_fs(w)) + ", " + vf(f_ft(w)) + bc(); break;
    case Fmt::VAccQ: mn += d; ops = "$ACC, " + vf(f_fs(w)) + ", $Q"; break;
    case Fmt::VAccI: mn += d; ops = "$ACC, " + vf(f_fs(w)) + ", $I"; break;
    case Fmt::V2: mn += d; ops = vf(f_ft(w)) + ", " + vf(f_fs(w)); break;
    case Fmt::VI3: ops = vi(f_fd(w)) + ", " + vi(f_fs(w)) + ", " + vi(f_ft(w)); break;
    case Fmt::VIimm5: {
        std::int32_t imm = static_cast<std::int32_t>(f_fd(w));
        if (imm & 0x10) imm -= 0x20;
        ops = vi(f_ft(w)) + ", " + vi(f_fs(w)) + ", " + shex(imm);
        break;
    }
    case Fmt::VCallms: ops = hex(((w >> 6) & 0x7fff) * 8); break;
    case Fmt::VCallmsr: ops = "$vi27"; break;
    case Fmt::VClip: mn += ".xyz"; ops = vf(f_fs(w)) + ", " + vf(f_ft(w)); break;
    case Fmt::VDiv: ops = "$Q, " + vf(f_fs(w)) + fsf() + ", " + vf(f_ft(w)) + ftf(); break;
    case Fmt::VSqrt: ops = "$Q, " + vf(f_ft(w)) + ftf(); break;
    case Fmt::VLqi: mn += d; ops = vf(f_ft(w)) + ", (" + vi(f_fs(w)) + "++)"; break;
    case Fmt::VSqi: mn += d; ops = vf(f_fs(w)) + ", (" + vi(f_ft(w)) + "++)"; break;
    case Fmt::VLqd: mn += d; ops = vf(f_ft(w)) + ", (--" + vi(f_fs(w)) + ")"; break;
    case Fmt::VSqd: mn += d; ops = vf(f_fs(w)) + ", (--" + vi(f_ft(w)) + ")"; break;
    case Fmt::VMtir: ops = vi(f_ft(w)) + ", " + vf(f_fs(w)) + fsf(); break;
    case Fmt::VMfir: mn += d; ops = vf(f_ft(w)) + ", " + vi(f_fs(w)); break;
    case Fmt::VIlwr: mn += d; ops = vi(f_ft(w)) + ", (" + vi(f_fs(w)) + ")"; break;
    case Fmt::VRnext: mn += d; ops = vf(f_ft(w)) + ", $R"; break;
    case Fmt::VRinit: ops = "$R, " + vf(f_fs(w)) + fsf(); break;
    }
    if (ops.empty()) return mn;
    if (mn.size() < 8) mn.resize(8, ' ');
    else mn.push_back(' ');
    return mn + ops;
}

} // namespace ps2::ee
