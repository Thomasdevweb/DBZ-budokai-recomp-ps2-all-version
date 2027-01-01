// FR : Traduction en C des microprogrammes VU1.
// See vu_recomp.hpp. Semantics of the emitted code: runtime/ps2_vu1.h and
// docs/technical/VU1_PHASE5.md.
#include "vu/vu_recomp.hpp"

#include "vu/vu_isa.hpp"

#include <stdexcept>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <set>

namespace ps2::vu {

namespace {

std::uint32_t rd32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

// Why a pair cannot be recompiled (empty = supported).
std::string reject_reason(const Pair& p) {
    if (p.up == Up::Invalid) return "invalid upper";
    if (!p.ibit() && p.lo == Lo::Invalid) return "invalid lower";
    if ((p.up == Up::OPMULA || p.up == Up::OPMSUB) && f_dest(p.upper) != 0xe) return std::string("upper ") + up_name(p.up) + " without .xyz";
    if (p.ibit()) return {};
    switch (p.lo) {
    case Lo::FMEQ: case Lo::FMOR: case Lo::FSAND: case Lo::FSEQ: case Lo::FSOR: case Lo::FSSET:
        return std::string("MAC/status flags: ") + lo_name(p.lo);
    case Lo::MFP: case Lo::WAITP: case Lo::EATAN: case Lo::EATANXY: case Lo::EATANXZ: case Lo::EEXP: case Lo::ELENG:
    case Lo::ERCPR: case Lo::ERLENG: case Lo::ERSADD: case Lo::ERSQRT: case Lo::ESADD: case Lo::ESIN: case Lo::ESQRT:
    case Lo::ESUM:
        return std::string("EFU: ") + lo_name(p.lo);
    case Lo::RGET: case Lo::RINIT: case Lo::RNEXT: case Lo::RXOR: return std::string("R register: ") + lo_name(p.lo);
    default: return {};
    }
}

unsigned lanes_of(unsigned dest) { return dest & 15; } // bit 3 = x
unsigned lane_bit(unsigned lane) { return 8u >> lane; }

// VF fields read and written, for the FMAC stall estimate (latency 4).
struct Use { unsigned rr[3] = {0, 0, 0}, rm[3] = {0, 0, 0}; unsigned wr[2] = {0, 0}, wm[2] = {0, 0}; };
Use uses(const Pair& p) {
    Use u;
    int nr = 0, nw = 0;
    auto rd = [&](unsigned r, unsigned m) { if (r && m && nr < 3) { u.rr[nr] = r; u.rm[nr++] = m; } };
    auto wr = [&](unsigned r, unsigned m) { if (r && m && nw < 2) { u.wr[nw] = r; u.wm[nw++] = m; } };
    const std::uint32_t U = p.upper, L = p.lower;
    const Arith a = arith(p.up);
    if (a.fam != Fam::None) {
        rd(f_fs(U), lanes_of(f_dest(U)));
        if (a.form == Form::Vec) rd(f_ft(U), lanes_of(f_dest(U)));
        if (a.form == Form::Bc) rd(f_ft(U), lane_bit(f_bc(U)));
        if (!a.acc) wr(f_fd(U), lanes_of(f_dest(U)));
    } else if (p.up == Up::ABS || (p.up >= Up::FTOI0 && p.up <= Up::ITOF15)) {
        rd(f_fs(U), lanes_of(f_dest(U)));
        wr(f_ft(U), lanes_of(f_dest(U)));
    } else if (p.up == Up::CLIPW) {
        rd(f_fs(U), 0xe);
        rd(f_ft(U), 0x1);
    } else if (p.up == Up::OPMULA || p.up == Up::OPMSUB) {
        rd(f_fs(U), 0xe);
        rd(f_ft(U), 0xe);
        if (p.up == Up::OPMSUB) wr(f_fd(U), 0xe);
    }
    if (p.ibit()) return u;
    switch (p.lo) {
    case Lo::LQ: case Lo::LQI: case Lo::LQD: case Lo::MFIR: wr(f_ft(L), lanes_of(f_dest(L))); break;
    case Lo::MOVE: case Lo::MR32: rd(f_fs(L), 0xf); wr(f_ft(L), lanes_of(f_dest(L))); break;
    case Lo::SQ: case Lo::SQI: case Lo::SQD: rd(f_fs(L), lanes_of(f_dest(L))); break;
    case Lo::MTIR: rd(f_fs(L), lane_bit(f_fsf(L))); break;
    case Lo::DIV: case Lo::RSQRT: rd(f_fs(L), lane_bit(f_fsf(L))); rd(f_ft(L), lane_bit(f_ftf(L))); break;
    case Lo::SQRT: rd(f_ft(L), lane_bit(f_ftf(L))); break;
    default: break;
    }
    return u;
}

// Upper instructions that write the MAC flags: add, sub, mul, madd, msub in
// all their forms and the outer products (not max, mini, abs, conversions, clipw).
bool writes_mac(const Pair& p) {
    const Fam f = arith(p.up).fam;
    return f == Fam::ADD || f == Fam::SUB || f == Fam::MUL || f == Fam::MADD || f == Fam::MSUB || p.up == Up::OPMULA || p.up == Up::OPMSUB;
}

const char* kFamOp[] = {"?", "0", "1", "2", "3", "4", "5", "6"}; // Fam -> ps2_vu_arith op

struct Emitter {
    const Image& im;
    Stats& st;
    std::vector<Pair> pairs;
    std::vector<unsigned> cost;
    std::string out;
    std::set<std::size_t> mac_from;              // pairs whose MAC flags are read by an FMAND (DEC-187)
    std::map<std::size_t, std::size_t> mac_of;   // FMAND pair -> the pair that wrote its flags
    std::map<std::size_t, std::string> mac_why;  // FMAND pairs whose writer is not known

    std::uint32_t pc_of(std::size_t k) const { return im.base + 8u * static_cast<std::uint32_t>(k); }
    bool in_image(std::uint32_t pc) const { return pc >= im.base && pc < im.base + 8u * pairs.size() && (pc & 7) == 0; }
    std::size_t index_of(std::uint32_t pc) const { return (pc - im.base) / 8u; }
    std::uint32_t branch_target(std::size_t k) const {
        return (pc_of(k) + 8u + static_cast<std::uint32_t>(imm11(pairs[k].lower) * 8)) & 0x3fffu;
    }

    void decode() {
        const std::size_t n = im.code.size() / 8;
        for (std::size_t k = 0; k < n; ++k) pairs.push_back(vu::decode(rd32(&im.code[8 * k]), rd32(&im.code[8 * k + 4])));
    }

    // Block leaders: the stall estimate restarts there (all VF fields ready).
    void costs() {
        std::set<std::size_t> leaders{0};
        for (std::size_t k = 0; k < pairs.size(); ++k) {
            const Pair& p = pairs[k];
            if (!p.ibit() && is_branch(p.lo)) {
                leaders.insert(k + 2);
                if (!is_indirect(p.lo) && in_image(branch_target(k))) leaders.insert(index_of(branch_target(k)));
            }
            if (p.ebit()) leaders.insert(k + 2);
        }
        std::vector<long long> at(pairs.size(), 0); // issue cycle, for the MAC flags
        std::size_t leader = 0;
        long long ready[32][4] = {};
        long long t = 0;
        cost.assign(pairs.size(), 1);
        for (std::size_t k = 0; k < pairs.size(); ++k) {
            if (leaders.count(k)) { leader = k; for (auto& r : ready) for (auto& x : r) x = 0; }
            const Use u = uses(pairs[k]);
            long long issue = t + 1;
            for (int i = 0; i < 3; ++i)
                for (unsigned l = 0; l < 4; ++l)
                    if (u.rr[i] && (u.rm[i] & lane_bit(l))) issue = std::max(issue, ready[u.rr[i]][l]);
            for (int i = 0; i < 2; ++i)
                for (unsigned l = 0; l < 4; ++l)
                    if (u.wr[i] && (u.wm[i] & lane_bit(l))) ready[u.wr[i]][l] = issue + 4;
            cost[k] = static_cast<unsigned>(issue - t);
            st.stall_cycles += cost[k] - 1;
            t = issue;
            at[k] = issue;
            if (!pairs[k].ibit() && pairs[k].lo == Lo::FMAND) mac_writer(k, leader, at);
        }
    }

    // The MAC flags become visible 4 cycles after the instruction that writes
    // them. Only the pair an FMAND really reads computes them: it is looked
    // for in the straight line before it. Anything that makes the distance
    // depend on the run (a wait for Q) or leaves the line is refused.
    void mac_writer(std::size_t k, std::size_t leader, const std::vector<long long>& at) {
        for (std::size_t w = k; w-- > leader;) {
            const Pair& p = pairs[w];
            if (!p.ibit() && (p.lo == Lo::WAITQ || p.lo == Lo::DIV || p.lo == Lo::SQRT || p.lo == Lo::RSQRT)) break;
            if (!writes_mac(p) || at[k] - at[w] < 4) continue;
            mac_from.insert(w);
            mac_of[k] = w;
            return;
        }
        mac_why[k] = "MAC flags of an unknown instruction: fmand";
    }

    void reject(std::size_t k, const std::string& why) {
        ++st.rejected_pairs;
        ++st.rejected[why];
        if (st.rejected_sites.size() < 64)
            st.rejected_sites.push_back(fmt("%s+0x%x: ", im.name.c_str(), pc_of(k)) + format(pairs[k], pc_of(k)) + " (" + why + ")");
        out += fmt("    ps2_vu_stop(v, PS2_VUU_INSN, 0x%xu);\n    return;\n", pc_of(k));
    }

    // Upper: compute into u / cf (reads only).
    std::string upper_compute(const Pair& p) {
        const std::uint32_t U = p.upper;
        const unsigned d = f_dest(U), ft = f_ft(U), fs = f_fs(U);
        const Arith a = arith(p.up);
        if (a.fam != Fam::None) {
            if (!d) return {};
            unsigned sel = a.form == Form::Vec ? 4u : a.form == Form::Bc ? f_bc(U) : a.form == Form::Q ? 5u : 6u;
            return fmt("    ps2_vu_arith(v, u, %s, %u, %u, %u);\n", kFamOp[static_cast<int>(a.fam)], fs, ft, sel);
        }
        if (p.up == Up::ABS) return d ? fmt("    ps2_vu_abs(v, u, %u);\n", fs) : std::string();
        if (p.up >= Up::FTOI0 && p.up <= Up::FTOI15) {
            static const unsigned sh[] = {0, 4, 12, 15};
            return d ? fmt("    ps2_vu_ftoi(v, u, %u, %u);\n", fs, sh[static_cast<int>(p.up) - static_cast<int>(Up::FTOI0)]) : std::string();
        }
        if (p.up >= Up::ITOF0 && p.up <= Up::ITOF15) {
            static const unsigned sh[] = {0, 4, 12, 15};
            return d ? fmt("    ps2_vu_itof(v, u, %u, %u);\n", fs, sh[static_cast<int>(p.up) - static_cast<int>(Up::ITOF0)]) : std::string();
        }
        if (p.up == Up::OPMULA) return fmt("    ps2_vu_opm(v, u, %u, %u, 0);\n", fs, ft);
        if (p.up == Up::OPMSUB) return fmt("    ps2_vu_opm(v, u, %u, %u, 1);\n", fs, ft);
        if (p.up == Up::CLIPW) return fmt("    cf = ps2_vu_clipw(v, %u, %u);\n", fs, ft);
        return {}; // nop
    }
    std::string upper_commit(const Pair& p) {
        const std::uint32_t U = p.upper;
        const unsigned d = f_dest(U);
        const Arith a = arith(p.up);
        if (a.fam != Fam::None) {
            if (!d) return {};
            return a.acc ? fmt("    ps2_vu_acc_put(v, 0x%xu, u);\n", d) : fmt("    ps2_vu_put(v, %u, 0x%xu, u);\n", f_fd(U), d);
        }
        if (p.up == Up::ABS || (p.up >= Up::FTOI0 && p.up <= Up::ITOF15))
            return d ? fmt("    ps2_vu_put(v, %u, 0x%xu, u);\n", f_ft(U), d) : std::string();
        if (p.up == Up::OPMULA) return "    ps2_vu_acc_put(v, 0xeu, u);\n";
        if (p.up == Up::OPMSUB) return fmt("    ps2_vu_put(v, %u, 0xeu, u);\n", f_fd(U));
        if (p.up == Up::CLIPW) return "    ps2_vu_clip_push(v, cf);\n";
        return {};
    }

    // Lower (reads the state before the pair: the upper result is not written yet).
    // Branches set ctl and the target; returns false if the lower was not handled.
    std::string lower(const Pair& p, std::size_t k) {
        if (p.ibit()) return fmt("    v->i = 0x%08xu;\n", p.lower);
        const std::uint32_t L = p.lower;
        const unsigned d = f_dest(L), it = f_ft(L), is = f_fs(L), id = f_fd(L);
        const std::uint32_t pc = pc_of(k), link = (pc + 16u) / 8u;
        const std::int32_t i11 = imm11(L);
        switch (p.lo) {
        case Lo::MOVE: case Lo::MR32:
            if (!d || !it) return {};
            return fmt("    { uint32_t m[4] = {ps2_vu_vf(v, %u, %u), ps2_vu_vf(v, %u, %u), ps2_vu_vf(v, %u, %u), ps2_vu_vf(v, %u, %u)}; ps2_vu_put(v, %u, 0x%xu, m); }\n",
                       is, p.lo == Lo::MOVE ? 0u : 1u, is, p.lo == Lo::MOVE ? 1u : 2u, is, p.lo == Lo::MOVE ? 2u : 3u, is,
                       p.lo == Lo::MOVE ? 3u : 0u, it, d);
        case Lo::LQ: return fmt("    ps2_vu_lq(v, 0x%xu, %u, (uint32_t)v->vi[%u] + (uint32_t)%d);\n", d, it, is, i11);
        case Lo::SQ: return fmt("    ps2_vu_sq(v, 0x%xu, %u, (uint32_t)v->vi[%u] + (uint32_t)%d);\n", d, is, it, i11);
        case Lo::LQI: return fmt("    { uint32_t a = v->vi[%u]; ps2_vu_lq(v, 0x%xu, %u, a); ps2_vu_vi_put(v, %u, a + 1u); }\n", is, d, it, is);
        case Lo::LQD: return fmt("    { uint32_t a = (v->vi[%u] - 1u) & 0xffffu; ps2_vu_vi_put(v, %u, a); ps2_vu_lq(v, 0x%xu, %u, a); }\n", is, is, d, it);
        case Lo::SQI: return fmt("    { uint32_t a = v->vi[%u]; ps2_vu_sq(v, 0x%xu, %u, a); ps2_vu_vi_put(v, %u, a + 1u); }\n", it, d, is, it);
        case Lo::SQD: return fmt("    { uint32_t a = (v->vi[%u] - 1u) & 0xffffu; ps2_vu_vi_put(v, %u, a); ps2_vu_sq(v, 0x%xu, %u, a); }\n", it, it, d, is);
        case Lo::ILW: return fmt("    ps2_vu_vi_put(v, %u, ps2_vu_ilw(v, 0x%xu, (uint32_t)v->vi[%u] + (uint32_t)%d));\n", it, d, is, i11);
        case Lo::ILWR: return fmt("    ps2_vu_vi_put(v, %u, ps2_vu_ilw(v, 0x%xu, v->vi[%u]));\n", it, d, is);
        case Lo::ISW: return fmt("    ps2_vu_isw(v, 0x%xu, (uint32_t)v->vi[%u] + (uint32_t)%d, v->vi[%u]);\n", d, is, i11, it);
        case Lo::ISWR: return fmt("    ps2_vu_isw(v, 0x%xu, v->vi[%u], v->vi[%u]);\n", d, is, it);
        case Lo::IADD: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] + v->vi[%u]);\n", id, is, it);
        case Lo::ISUB: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] - v->vi[%u]);\n", id, is, it);
        case Lo::IAND: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] & v->vi[%u]);\n", id, is, it);
        case Lo::IOR: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] | v->vi[%u]);\n", id, is, it);
        case Lo::IADDI: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] + (uint32_t)%d);\n", it, is, imm5(L));
        case Lo::IADDIU: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] + 0x%xu);\n", it, is, imm15(L));
        case Lo::ISUBIU: return fmt("    ps2_vu_vi_put(v, %u, (uint32_t)v->vi[%u] - 0x%xu);\n", it, is, imm15(L));
        case Lo::DIV:
            return fmt("    { uint32_t fl = 0; ps2_vu_q_start(v, ps2f_div(ps2_vu_vf(v, %u, %u), ps2_vu_vf(v, %u, %u), &fl), 7u); }\n", is,
                       f_fsf(L), it, f_ftf(L));
        case Lo::SQRT: return fmt("    { uint32_t fl = 0; ps2_vu_q_start(v, ps2f_sqrt(ps2_vu_vf(v, %u, %u), &fl), 7u); }\n", it, f_ftf(L));
        case Lo::RSQRT:
            return fmt("    { uint32_t fl = 0; ps2_vu_q_start(v, ps2f_div(ps2_vu_vf(v, %u, %u), ps2f_sqrt(ps2_vu_vf(v, %u, %u), &fl), &fl), 13u); }\n",
                       is, f_fsf(L), it, f_ftf(L));
        case Lo::WAITQ: return "    ps2_vu_waitq(v);\n";
        case Lo::MFIR:
            if (!d || !it) return {};
            return fmt("    { uint32_t x = (((uint32_t)v->vi[%u] ^ 0x8000u) - 0x8000u), m[4] = {x, x, x, x}; ps2_vu_put(v, %u, 0x%xu, m); }\n", is, it, d);
        case Lo::MTIR: return fmt("    ps2_vu_vi_put(v, %u, ps2_vu_vf(v, %u, %u) & 0xffffu);\n", it, is, f_fsf(L));
        case Lo::XTOP: return fmt("    ps2_vu_vi_put(v, %u, v->top);\n", it);
        case Lo::XITOP: return fmt("    ps2_vu_vi_put(v, %u, v->itop);\n", it);
        case Lo::XGKICK: return fmt("    ps2_vu_xgkick(v, v->vi[%u]);\n", is);
        case Lo::FCAND: return fmt("    ps2_vu_vi_put(v, 1, (ps2_vu_clip(v) & 0x%xu) != 0);\n", imm24(L));
        case Lo::FCOR: return fmt("    ps2_vu_vi_put(v, 1, ((ps2_vu_clip(v) | 0x%xu) & 0xffffffu) == 0xffffffu);\n", imm24(L));
        case Lo::FCEQ: return fmt("    ps2_vu_vi_put(v, 1, ps2_vu_clip(v) == 0x%xu);\n", imm24(L));
        case Lo::FMAND: return fmt("    ps2_vu_vi_put(v, %u, ps2_vu_fmand(v, mf%zu, v->vi[%u], 0x%xu));\n", it, mac_of.at(k), is, pc);
        case Lo::FCGET: return fmt("    ps2_vu_vi_put(v, %u, ps2_vu_clip(v) & 0xfffu);\n", it);
        case Lo::FCSET: return fmt("    ps2_vu_clip_set(v, 0x%xu);\n", imm24(L));
        case Lo::B: return "    ctl = 1;\n";
        case Lo::BAL: return fmt("    ctl = 1;\n    ps2_vu_vi_put(v, %u, 0x%xu);\n", it, link);
        case Lo::IBEQ: return fmt("    ctl = v->vi[%u] == v->vi[%u];\n", it, is);
        case Lo::IBNE: return fmt("    ctl = v->vi[%u] != v->vi[%u];\n", it, is);
        case Lo::IBGEZ: return fmt("    ctl = v->vi[%u] < 0x8000u;\n", is);
        case Lo::IBGTZ: return fmt("    ctl = v->vi[%u] != 0 && v->vi[%u] < 0x8000u;\n", is, is);
        case Lo::IBLEZ: return fmt("    ctl = v->vi[%u] == 0 || v->vi[%u] >= 0x8000u;\n", is, is);
        case Lo::IBLTZ: return fmt("    ctl = v->vi[%u] >= 0x8000u;\n", is);
        case Lo::JR: return fmt("    ctl = 1;\n    jt = (uint32_t)v->vi[%u] * 8u;\n", is);
        case Lo::JALR: return fmt("    ctl = 1;\n    jt = (uint32_t)v->vi[%u] * 8u;\n    ps2_vu_vi_put(v, %u, 0x%xu);\n", is, it, link);
        default: return {};
        }
    }

    void count(const Pair& p) {
        ++st.mnemonics[up_name(p.up)];
        ++st.mnemonics[p.ibit() ? "loi" : lo_name(p.lo)];
    }

    void emit() {
        decode();
        costs();
        st.images += 1;
        st.pairs += pairs.size();
        out += fmt("/* image %s: %zu instructions at micro address 0x%x (found at 0x%08x) */\n", im.name.c_str(), pairs.size(), im.base,
                   im.source);
        out += fmt("static void %s(Ps2Vu* v, uint32_t pc) {\n", im.name.c_str());
        out += "    uint32_t u[4], cf = 0, jt = 0;\n    int ctl = 0;\n    (void)u; (void)cf; (void)jt;\n";
        for (std::size_t w : mac_from) out += fmt("    uint32_t mf%zu = PS2_VU_MAC_UNKNOWN; /* MAC flags of L%zu, read by an fmand */\n", w, w);
        out += "    goto dispatch;\n";
        for (std::size_t k = 0; k < pairs.size(); ++k) {
            const Pair& p = pairs[k];
            count(p);
            const bool after_ctl = k > 0 && ((!pairs[k - 1].ibit() && is_branch(pairs[k - 1].lo)) || pairs[k - 1].ebit());
            out += fmt("L%zu: /* %05x: %s */\n", k, pc_of(k), format(p, pc_of(k)).c_str());
            if (after_ctl) out += fmt("    ctl = 0;\nD%zu:\n", k);
            out += fmt("    v->cyc += %uu;\n", cost[k]);
            std::string why = reject_reason(p);
            if (why.empty() && mac_why.count(k)) why = mac_why[k];
            const bool is_ctl = (!p.ibit() && is_branch(p.lo)) || p.ebit();
            if (why.empty() && p.ebit() && !p.ibit() && is_branch(p.lo)) why = "E bit on a branch";
            if (why.empty() && after_ctl && is_ctl) why = "branch or E bit in a delay slot";
            if (why.empty() && is_ctl && k + 1 >= pairs.size()) why = "delay slot outside the image";
            if (!why.empty()) { reject(k, why); continue; }
            if (p.upper & (kDBit | kTBit)) { // debug break / trap: only when enabled in FBRST (DE1 bit 10, TE1 bit 11)
                ++st.mnemonics[(p.upper & kDBit) ? "[d bit]" : "[t bit]"];
                out += fmt("    if (v->fbrst & 0x%xu) { ps2_vu_stop(v, PS2_VUU_DEBUG, 0x%xu); return; }\n",
                           ((p.upper & kDBit) ? 0x400u : 0u) | ((p.upper & kTBit) ? 0x800u : 0u), pc_of(k));
            }
            out += upper_compute(p);
            out += lower(p, k);
            if (mac_from.count(k)) out += fmt("    mf%zu = ps2_vu_mac(u, 0x%xu);\n", k, f_dest(p.upper));
            out += upper_commit(p);
            if (p.ebit()) out += "    ctl = 1;\n";
            if (is_ctl) out += fmt("    goto D%zu;\n", k + 1);
            if (after_ctl) emit_transfer(k - 1);
        }
        out += fmt("    ps2_vu_stop(v, PS2_VUU_PC, 0x%xu);\n    return;\n", pc_of(pairs.size()));
        out += "dispatch:\n    switch (pc) {\n";
        for (std::size_t k = 0; k < pairs.size(); ++k) out += fmt("    case 0x%xu: goto L%zu;\n", pc_of(k), k);
        out += "    default: ps2_vu_stop(v, PS2_VUU_PC, pc); return;\n    }\n}\n\n";
    }

    // After the delay slot of the control pair b.
    void emit_transfer(std::size_t b) {
        const Pair& p = pairs[b];
        if (p.ebit()) {
            out += fmt("    if (ctl) { v->tpc = 0x%xu; return; }\n", pc_of(b + 2));
            return;
        }
        const char* runaway = "if (--v->left == 0) { ps2_vu_stop(v, PS2_VUU_RUNAWAY, ";
        if (is_indirect(p.lo)) {
            out += fmt("    if (ctl) { %sjt); return; } pc = jt & 0x3fffu; goto dispatch; }\n", runaway);
            return;
        }
        const std::uint32_t t = branch_target(b);
        if (in_image(t)) out += fmt("    if (ctl) { %s0x%xu); return; } goto L%zu; }\n", runaway, t, index_of(t));
        else out += fmt("    if (ctl) { ps2_vu_stop(v, PS2_VUU_PC, 0x%xu); return; }\n", t);
    }
};

} // namespace

std::string emit_image(const Image& im, Stats& st) {
    Emitter e{im, st, {}, {}, {}};
    e.emit();
    return e.out;
}

std::vector<std::string> emit_module_parts(const std::vector<Image>& images, std::size_t parts, Stats& st) {
    if (parts == 0) throw std::invalid_argument("emit_module_parts: parts must be at least 1");
    const std::string head =
        "/* Generated by ps2-vurecomp: VU1 microprograms recompiled to C (DEC-017).\n"
        " * Derived from the input executable: do not distribute with game data. */\n"
        "#include \"runtime/ps2_vu1.h\"\n\n"
        "/* tables found by the game host in a shared library (DEC-063) */\n"
        "#ifndef PS2_EXPORT\n#if defined(_WIN32)\n#define PS2_EXPORT __declspec(dllexport)\n#elif defined(__GNUC__) || defined(__clang__)\n"
        "#define PS2_EXPORT __attribute__((visibility(\"default\")))\n"
        "#else\n#define PS2_EXPORT\n#endif\n#endif\n\n";
    std::vector<std::string> bodies;
    std::size_t total = 0;
    for (const Image& im : images) {
        bodies.push_back(emit_image(im, st));
        if (parts > 1) { // functions shared between the parts: external linkage
            const std::string s = "static void " + im.name + "(";
            auto at = bodies.back().find(s);
            if (at != std::string::npos) bodies.back().erase(at, 7);
        }
        total += bodies.back().size();
    }
    std::vector<std::string> out(parts, head);
    if (parts > 1)
        for (const Image& im : images) out[0] += fmt("void %s(Ps2Vu* v, uint32_t pc);\n", im.name.c_str());
    std::size_t done = 0, k = 0;
    for (auto& b : bodies) { // images in order, balanced by size
        while (k + 1 < parts && done >= total * (k + 1) / parts) ++k;
        out[k] += b;
        done += b.size();
    }
    std::string& o = out[0];
    for (const Image& im : images) {
        o += fmt("static const uint8_t %s_code[%zu] = {", im.name.c_str(), im.code.size());
        for (std::size_t i = 0; i < im.code.size(); ++i) o += fmt("%s%u", i == 0 ? "\n    " : i % 32 ? "," : ",\n    ", im.code[i]);
        o += "\n};\n";
    }
    o += fmt("PS2_EXPORT const Ps2VuImage ps2_vu1_images[%zu] = {\n", images.empty() ? std::size_t(1) : images.size());
    for (const Image& im : images)
        o += fmt("    {0x%xu, %zuu, %s_code, %s, \"%s\"},\n", im.base, im.code.size(), im.name.c_str(), im.name.c_str(), im.name.c_str());
    if (images.empty()) o += "    {0, 0, 0, 0, 0},\n";
    o += fmt("};\nPS2_EXPORT const size_t ps2_vu1_image_count = %zu;\n", images.size());
    return out;
}

std::string emit_module(const std::vector<Image>& images, Stats& st) { return emit_module_parts(images, 1, st).front(); }

std::vector<Image> scan_mpg(const std::uint8_t* data, std::size_t size, std::uint32_t vaddr) {
    struct Block { std::size_t off, end; std::uint32_t addr, num; };
    std::vector<Block> blocks;
    std::size_t skip_to = 0;
    for (std::size_t o = 0; o + 4 <= size; o += 4) {
        if (o < skip_to) continue;
        const std::uint32_t w = rd32(data + o);
        if (((w >> 24) & 0x7f) != 0x4a) continue;
        const std::uint32_t num = ((w >> 16) & 0xff) ? ((w >> 16) & 0xff) : 256u, addr = w & 0xffff;
        if (size - (o + 4) < std::size_t(num) * 8) continue;
        bool ok = true;
        for (std::uint32_t i = 0; i < num && ok; ++i) {
            const std::uint8_t* p = data + o + 4 + 8 * i;
            ok = decode(rd32(p), rd32(p + 4)).valid();
        }
        if (!ok) continue;
        blocks.push_back({o, o + 4 + std::size_t(num) * 8, addr, num});
        skip_to = blocks.back().end;
    }
    std::vector<Image> images;
    std::set<std::pair<std::uint32_t, std::vector<std::uint8_t>>> seen;
    for (std::size_t b = 0; b < blocks.size();) {
        std::size_t e = b + 1;
        std::uint32_t next = blocks[b].addr + blocks[b].num;
        while (e < blocks.size() && blocks[e].off <= blocks[e - 1].end + 16 && blocks[e].addr == next) {
            next += blocks[e].num;
            ++e;
        }
        Image im;
        im.base = 8u * blocks[b].addr;
        im.source = vaddr + static_cast<std::uint32_t>(blocks[b].off);
        for (std::size_t i = b; i < e; ++i)
            im.code.insert(im.code.end(), data + blocks[i].off + 4, data + blocks[i].end);
        if (im.base + im.code.size() <= 16384 && seen.insert({im.base, im.code}).second) {
            im.name = fmt("vu1_%08x", im.source);
            images.push_back(std::move(im));
        }
        b = e;
    }
    return images;
}

} // namespace ps2::vu
