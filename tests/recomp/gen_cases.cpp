// Generates the instruction-level execution tests of the C backend.
//
//   ps2-gen-cases <out_dir>   -> out_dir/cases.c (recompiled code)
//                                out_dir/cases.h (addresses + guest image)
//
// Each case is a tiny hand-encoded EE program. It goes through the real
// pipeline (analysis -> IR lift -> verify -> C emission); harness.c then
// executes the native result and compares it with references written from
// the MIPS/EE specification (not from the recompiler's own helpers).
#include "../ee_asm.hpp"
#include "backends/c/c_emitter.hpp"
#include "ee/analysis.hpp"
#include "ir/lift.hpp"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <tuple>
#include <stdexcept>
#include <string>
#include <vector>

using namespace asmt;
using namespace ps2;

namespace {

constexpr std::uint32_t kBase = 0x00100000, kStride = 0x400;
enum : std::uint32_t { a2 = 6, a3 = 7, t1 = 9 };

struct Case {
    std::string name;
    std::vector<std::uint32_t> words;
    std::vector<std::uint32_t> extra_entries; // word indices of other functions (e.g. jalr targets)
};

// Encoders used below (field packing only).
std::uint32_t rtype(std::uint32_t funct, std::uint32_t rd, std::uint32_t rs, std::uint32_t rt, std::uint32_t sa = 0) {
    return R(rs, rt, rd, sa, funct);
}
std::uint32_t regimm(std::uint32_t kind, std::uint32_t rs, std::int32_t off) { return I(1, rs, kind, off); }

std::vector<Case> cases() {
    std::vector<Case> c;
    auto alu3 = [&](const char* n, std::uint32_t funct) { c.push_back({n, {rtype(funct, v0, a0, a1), JR_RA, NOP}, {}}); };
    auto alui = [&](const char* n, std::uint32_t op, std::int32_t imm) { c.push_back({n, {I(op, a0, v0, imm), JR_RA, NOP}, {}}); };
    auto shi = [&](const char* n, std::uint32_t funct, std::uint32_t sa) { c.push_back({n, {rtype(funct, v0, 0, a0, sa), JR_RA, NOP}, {}}); };
    auto shv = [&](const char* n, std::uint32_t funct) { c.push_back({n, {rtype(funct, v0, a1, a0), JR_RA, NOP}, {}}); };

    alu3("addu", 0x21); alu3("subu", 0x23); alu3("daddu", 0x2d); alu3("dsubu", 0x2f);
    alu3("and_", 0x24); alu3("or_", 0x25); alu3("xor_", 0x26); alu3("nor_", 0x27);
    alu3("slt", 0x2a); alu3("sltu", 0x2b); alu3("add", 0x20); alu3("sub", 0x22); alu3("dadd", 0x2c); alu3("dsub", 0x2e);
    alu3("movz", 0x0a); alu3("movn", 0x0b);
    alui("addiu", 0x09, -5); alui("daddiu", 0x19, -32768); alui("slti", 0x0a, -100); alui("sltiu", 0x0b, -1);
    alui("andi", 0x0c, 0x8001); alui("ori", 0x0d, 0x8001); alui("xori", 0x0e, 0xf00f); alui("addi", 0x08, 0x7fff);
    c.push_back({"lui", {I(0x0f, 0, v0, 0x8765), JR_RA, NOP}, {}});
    shi("sll", 0x00, 7); shi("srl", 0x02, 7); shi("sra", 0x03, 7);
    shi("dsll", 0x38, 5); shi("dsrl", 0x3a, 5); shi("dsra", 0x3b, 5);
    shi("dsll32", 0x3c, 3); shi("dsrl32", 0x3e, 3); shi("dsra32", 0x3f, 3);
    shv("sllv", 0x04); shv("srlv", 0x06); shv("srav", 0x07); shv("dsllv", 0x14); shv("dsrlv", 0x16); shv("dsrav", 0x17);
    // mult v0, a0, a1 (3-operand EE form); mfhi v1
    c.push_back({"mult", {rtype(0x18, v0, a0, a1), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"multu", {rtype(0x19, v0, a0, a1), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"div", {rtype(0x1a, 0, a0, a1), rtype(0x12, v0, 0, 0), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"divu", {rtype(0x1b, 0, a0, a1), rtype(0x12, v0, 0, 0), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    // ---- pipeline 1 and multiply-add (MMI opcode 0x1c; rd/rs/rt as R())
    auto mmi0 = [](std::uint32_t funct, std::uint32_t rd, std::uint32_t rs, std::uint32_t rt) { return R(rs, rt, rd, 0, funct, 0x1c); };
    c.push_back({"mult1", {mmi0(0x18, v0, a0, a1), mmi0(0x10, v1, 0, 0) /*mfhi1*/, JR_RA, NOP}, {}});
    c.push_back({"multu1", {mmi0(0x19, v0, a0, a1), mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"div1", {mmi0(0x1a, 0, a0, a1), mmi0(0x12, v0, 0, 0) /*mflo1*/, mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"divu1", {mmi0(0x1b, 0, a0, a1), mmi0(0x12, v0, 0, 0), mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"madd", {mmi0(0x00, v0, a0, a1), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"maddu", {mmi0(0x01, v0, a0, a1), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"madd1", {mmi0(0x20, v0, a0, a1), mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    c.push_back({"maddu1", {mmi0(0x21, v0, a0, a1), mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    // mtlo1 a0; mthi1 a1; mflo1 v0; mfhi1 v1
    c.push_back({"mtlohi1", {mmi0(0x13, 0, a0, 0), mmi0(0x11, 0, a0 + 1, 0), mmi0(0x12, v0, 0, 0), mmi0(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    // ---- SA: mtsab/mtsah a2, imm ; qfsrv v0, a0, a1 ; mfsa v1
    auto qfsrv = R(a0, a1, v0, 0x1b, 0x28, 0x1c);
    c.push_back({"mtsab_qfsrv", {I(1, a2, 0x18, 0x5), qfsrv, rtype(0x28, v1, 0, 0) /*mfsa*/, JR_RA, NOP}, {}});
    c.push_back({"mtsah_qfsrv", {I(1, a2, 0x19, 0x3), qfsrv, rtype(0x28, v1, 0, 0), JR_RA, NOP}, {}});
    // mfsa/mtsa round trip: mtsab a2,0 ; mfsa t0 ; mtsab zero,0 ; mtsa t0 ; qfsrv
    c.push_back({"sa_roundtrip", {I(1, a2, 0x18, 0), rtype(0x28, t0, 0, 0), I(1, 0, 0x18, 0), rtype(0x29, 0, t0, 0) /*mtsa*/, qfsrv, JR_RA, NOP}, {}});
    c.push_back({"qfsrv_alias", {I(1, a2, 0x18, 0), R(a0, a1, a0, 0x1b, 0x28, 0x1c) /*qfsrv a0, a0, a1*/, JR_RA, NOP}, {}});
    // ---- COP0 subset: di ; mfc0 v0,Status ; ei ; mfc0 v1,Status ; mfc0 a2,TagLo ; mtc0 zero,Wired
    c.push_back({"cop0_intr", {0x42000039u, (0x10u << 26) | (v0 << 16) | (12u << 11), 0x42000038u, (0x10u << 26) | (v1 << 16) | (12u << 11),
                               (0x10u << 26) | (a2 << 16) | (28u << 11), (0x10u << 26) | (4u << 21) | (6u << 11), JR_RA, NOP}, {}});
    c.push_back({"cop0_di", {0x42000039u, JR_RA, NOP}, {}});
    c.push_back({"cop0_count_unsupported", {(0x10u << 26) | (v0 << 16) | (9u << 11), JR_RA, NOP}, {}});
    c.push_back({"cop0_status_write_unsupported", {(0x10u << 26) | (4u << 21) | (a0 << 16) | (12u << 11), JR_RA, NOP}, {}});
    // DEC-187: mtc0 a0,Status ; sync.p ; sd a1,0(a2) ; mtc0 ra,ErrorEPC ; sync.p ; eret = return with a0's interrupt flag
    const std::uint32_t mtc0 = (0x10u << 26) | (4u << 21), eret = 0x42000018u, syncp = 0x40fu;
    const std::uint32_t st = mtc0 | (a0 << 16) | (12u << 11), epc = mtc0 | (31u << 16) | (30u << 11);
    c.push_back({"cop0_eret_return", {st, syncp, I(0x3f, a2, a1, 0), epc, syncp, eret, NOP}, {}});
    c.push_back({"cop0_eret_other_unsupported", {st, syncp, mtc0 | (a1 << 16) | (30u << 11), syncp, eret, NOP}, {}});
    c.push_back({"cop0_eret_alone_unsupported", {eret, NOP}, {}});
    // ---- VU0 macro (COP2). fd = vf3, fs = vf1, ft = vf2 unless stated. dest: x=8 y=4 z=2 w=1.
    auto vs1 = [](std::uint32_t funct, std::uint32_t dest, std::uint32_t fd, std::uint32_t fs, std::uint32_t ft) {
        return (0x12u << 26) | (1u << 25) | (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct;
    };
    auto vs2 = [](std::uint32_t idx, std::uint32_t dest, std::uint32_t fs, std::uint32_t ft) { // special2 table index
        return (0x12u << 26) | (1u << 25) | (dest << 21) | (ft << 16) | (fs << 11) | ((idx >> 2) << 6) | 0x3cu | (idx & 3u);
    };
    auto vcase = [&](const char* n, std::uint32_t word) { c.push_back({n, {word, JR_RA, NOP}, {}}); };
    vcase("vadd_xyzw", vs1(0x28, 0xf, 3, 1, 2));
    vcase("vsub_xz", vs1(0x2c, 0xa, 3, 1, 2));
    vcase("vmul_xyzw", vs1(0x2a, 0xf, 3, 1, 2));
    vcase("vmadd_yzw", vs1(0x29, 0x7, 3, 1, 2));
    vcase("vmsub_xyzw", vs1(0x2d, 0xf, 3, 1, 2));
    vcase("vmaddw_xyzw", vs1(0x08 | 3, 0xf, 3, 1, 2));
    vcase("vmsubx_yw", vs1(0x0c | 0, 0x5, 3, 1, 2));
    vcase("vaddy_x", vs1(0x00 | 1, 0x8, 3, 1, 2));
    vcase("vsubz_w", vs1(0x04 | 2, 0x1, 3, 1, 2));
    vcase("vmulx_xyz", vs1(0x18 | 0, 0xe, 3, 1, 2));
    vcase("vmaxy_xyzw", vs1(0x10 | 1, 0xf, 3, 1, 2));
    vcase("vmini_xyzw", vs1(0x2f, 0xf, 3, 1, 2));
    vcase("vminiw_xyzw", vs1(0x14 | 3, 0xf, 3, 1, 2));
    vcase("vmax_xyzw", vs1(0x2b, 0xf, 3, 1, 2));
    vcase("vmulq_xyz", vs1(0x1c, 0xe, 3, 1, 0));
    vcase("vaddq_xyzw", vs1(0x20, 0xf, 3, 1, 0));
    vcase("vmaddq_xyzw", vs1(0x21, 0xf, 3, 1, 0));
    vcase("vsubq_xyzw", vs1(0x24, 0xf, 3, 1, 0));
    vcase("vmsubq_xyzw", vs1(0x25, 0xf, 3, 1, 0));
    vcase("vadda_xyzw", vs2(0x28, 0xf, 1, 2));
    vcase("vsuba_xyzw", vs2(0x2c, 0xf, 1, 2));
    vcase("vmula_xz", vs2(0x2a, 0xa, 1, 2));
    vcase("vmadda_xyzw", vs2(0x29, 0xf, 1, 2));
    vcase("vmsuba_xyzw", vs2(0x2d, 0xf, 1, 2));
    vcase("vaddax_xyzw", vs2(0x00 | 0, 0xf, 1, 2));
    vcase("vmulaw_xyzw", vs2(0x18 | 3, 0xf, 1, 2));
    vcase("vmadday_xyw", vs2(0x08 | 1, 0xd, 1, 2));
    vcase("vmsubaz_xyzw", vs2(0x0c | 2, 0xf, 1, 2));
    vcase("vsubay_xyzw", vs2(0x04 | 1, 0xf, 1, 2));
    vcase("vmulaq_xyzw", vs2(0x1c, 0xf, 1, 0));
    vcase("vmaddaq_xyzw", vs2(0x21, 0xf, 1, 0));
    // cross product: vopmula.xyz ACC, vf1, vf2 ; vopmsub.xyz vf3, vf2, vf1
    c.push_back({"vopm_cross", {vs2(0x2e, 0xe, 1, 2), vs1(0x2e, 0xe, 3, 2, 1), JR_RA, NOP}, {}});
    vcase("vmove_xyzw", vs2(0x30, 0xf, 1, 3));    // vmove vf3, vf1 (ft = dest)
    vcase("vmove_yw", vs2(0x30, 0x5, 1, 3));
    vcase("vmr32_xyzw", vs2(0x31, 0xf, 1, 3));
    vcase("vftoi0_xyzw", vs2(0x14, 0xf, 1, 3));
    vcase("vmr32_alias", vs2(0x31, 0xf, 1, 1));   // vmr32 vf1, vf1
    vcase("vadd_vf0", vs1(0x28, 0xf, 3, 0, 2));   // vf3 = vf0 + vf2
    vcase("vmove_to_vf0", vs2(0x30, 0xf, 1, 0));  // ignored
    vcase("vadd_alias", vs1(0x28, 0xf, 1, 1, 2)); // vf1 = vf1 + vf2
    // vdiv Q, vf1x, vf2y ; vsqrt Q, vf2z ; vrsqrt Q, vf1w, vf2x ; each followed by vwaitq
    auto vdivw = [&](std::uint32_t idx, std::uint32_t fs, std::uint32_t fsf, std::uint32_t ft, std::uint32_t ftf) {
        return (0x12u << 26) | (1u << 25) | (ftf << 23) | (fsf << 21) | (ft << 16) | (fs << 11) | ((idx >> 2) << 6) | 0x3cu | (idx & 3u);
    };
    c.push_back({"vdiv_q", {vdivw(0x38, 1, 0, 2, 1), vdivw(0x3b, 0, 0, 0, 0) /*vwaitq*/, JR_RA, NOP}, {}});
    c.push_back({"vsqrt_q", {vdivw(0x39, 0, 0, 2, 2), JR_RA, NOP}, {}});
    c.push_back({"vrsqrt_q", {vdivw(0x3a, 1, 3, 2, 0), JR_RA, NOP}, {}});
    // qmtc2.ni a0, vf4 ; qmfc2.i v0, vf4 ; qmfc2.ni v1, vf0
    c.push_back({"qmtc2_qmfc2", {(0x12u << 26) | (5u << 21) | (a0 << 16) | (4u << 11), (0x12u << 26) | (1u << 21) | (v0 << 16) | (4u << 11) | 1u,
                                 (0x12u << 26) | (1u << 21) | (v1 << 16) | (0u << 11), JR_RA, NOP}, {}});
    // lqc2 vf5, 0(a0) ; sqc2 vf5, 16(a0) ; sqc2 vf0, 32(a0)
    c.push_back({"lqc2_sqc2", {I(0x36, a0, 5, 0), I(0x3e, a0, 5, 16), I(0x3e, a0, 0, 32), JR_RA, NOP}, {}});
    vcase("lqc2_misaligned", I(0x36, a0, 5, 4));
    vcase("cfc2_vi28_unsupported", (0x12u << 26) | (2u << 21) | (v0 << 16) | (28u << 11));
    vcase("vaddi_unsupported", vs1(0x22, 0xf, 3, 1, 0));
    vcase("vopmula_xyzw_unsupported", vs2(0x2e, 0xf, 1, 2));
    // mtlo a0; mthi a1; mflo v0; mfhi v1
    c.push_back({"mtlohi", {rtype(0x13, 0, a0, 0), rtype(0x11, 0, a1, 0), rtype(0x12, v0, 0, 0), rtype(0x10, v1, 0, 0), JR_RA, NOP}, {}});
    // writes to $zero are discarded: addiu zero, a0, 5; addu v0, zero, a0
    c.push_back({"zero_reg", {I(0x09, a0, zero, 5), rtype(0x21, v0, zero, a0), JR_RA, NOP}, {}});

    // memory: store a1 at a0+8, then read it back with every load width
    auto mem = [&](const char* n, std::uint32_t st, std::uint32_t ld, std::int32_t ld_off) {
        c.push_back({n, {I(st, a0, a1, 8), I(ld, a0, v0, 8 + ld_off), JR_RA, NOP}, {}});
    };
    mem("sd_ld", 0x3f, 0x37, 0); mem("sd_lw", 0x3f, 0x23, 4); mem("sd_lwu", 0x3f, 0x27, 4);
    mem("sd_lh", 0x3f, 0x21, 6); mem("sd_lhu", 0x3f, 0x25, 2); mem("sd_lb", 0x3f, 0x20, 7); mem("sd_lbu", 0x3f, 0x24, 5);
    mem("sw_ld", 0x2b, 0x37, 0); mem("sh_ld", 0x29, 0x37, 0); mem("sb_ld", 0x28, 0x37, 0);
    // lq/sq: sq a1, 0(a0); lq v0, 0(a0)  (128-bit)
    c.push_back({"lq_sq", {I(0x1f, a0, a1, 0), I(0x1e, a0, v0, 0), JR_RA, NOP}, {}});
    // unaligned pairs (little-endian): lwl rt,3(a0); lwr rt,0(a0) == unaligned word at a0
    c.push_back({"lwl_lwr", {I(0x22, a0, v0, 3), I(0x26, a0, v0, 0), JR_RA, NOP}, {}});
    c.push_back({"ldl_ldr", {I(0x1a, a0, v0, 7), I(0x1b, a0, v0, 0), JR_RA, NOP}, {}});
    c.push_back({"swl_swr", {I(0x2a, a0, a1, 3), I(0x2e, a0, a1, 0), JR_RA, NOP}, {}});
    c.push_back({"sdl_sdr", {I(0x2c, a0, a1, 7), I(0x2d, a0, a1, 0), JR_RA, NOP}, {}});

    // Delay slots. beq a0,a1,T ; [addiu v0,zero,1] ; addiu v0,v0,10 ; addiu v0,v0,100 ; T: jr ra ; nop
    c.push_back({"beq_delay", {B(4, a0, a1, 0, 16), I(9, 0, v0, 1), I(9, v0, v0, 10), I(9, v0, v0, 100), JR_RA, NOP}, {}});
    // Same with beql: delay slot nullified when not taken.
    c.push_back({"beql_delay", {B(0x14, a0, a1, 0, 16), I(9, 0, v0, 1), I(9, v0, v0, 10), I(9, v0, v0, 100), JR_RA, NOP}, {}});
    // Condition read before the delay slot: bne a0,zero,T ; [addiu a0,zero,0] ; addiu v0,zero,2 ; jr ra ; nop ; T: jr ra ; addiu v0,zero,3
    c.push_back({"cond_before_delay", {B(5, a0, 0, 0, 20), I(9, 0, a0, 0), I(9, 0, v0, 2), JR_RA, NOP, JR_RA, I(9, 0, v0, 3)}, {}});
    // Loop: v0 = sum(a0..1) for a0 > 0
    c.push_back({"loop_sum", {rtype(0x21, v0, 0, 0), B(6, a0, 0, 4, 28), NOP, rtype(0x21, v0, v0, a0), I(9, a0, a0, -1),
                              B(7, a0, 0, 20, 12), NOP, JR_RA, NOP}, {}});
    // Likely loop with work in the delay slot: do { v0 += 3 } while (--a0 > 0)  via bgtzl
    c.push_back({"likely_loop", {rtype(0x21, v0, 0, 0), I(9, a0, a0, -1), B(0x17, a0, 0, 8, 4), I(9, v0, v0, 3), JR_RA, NOP}, {}});
    // Call with delay slot and stack: v0 = 2 * (a0 + 1); ra saved/restored through memory
    c.push_back({"jal_call", {I(9, sp, sp, -16), I(0x2b, sp, ra, 0), Jt(3, 0) /*patched*/, I(9, a0, a0, 1),
                              I(0x23, sp, ra, 0), JR_RA, I(9, sp, sp, 16), NOP,
                              /*8: callee*/ JR_RA, rtype(0x00, v0, 0, a0, 1)}, {}});
    // Calls save/restore ra like compiled code does (C returns rely on that discipline).
    // jalr a1 (a1 = callee = entry + 32): v0 = 77
    c.push_back({"jalr_call", {I(9, sp, sp, -16), I(0x2b, sp, ra, 0), rtype(0x09, ra, a1, 0), NOP,
                               I(0x23, sp, ra, 0), JR_RA, I(9, sp, sp, 16), NOP,
                               /*8: callee*/ JR_RA, I(9, 0, v0, 77)}, {8}});
    // bltzal a0, CALLEE: v0 = (a0 < 0) ? 7 : unchanged
    c.push_back({"bltzal", {I(9, sp, sp, -16), I(0x2b, sp, ra, 0), regimm(0x10, a0, 5), NOP,
                            I(0x23, sp, ra, 0), JR_RA, I(9, sp, sp, 16), NOP,
                            /*8: callee*/ JR_RA, I(9, 0, v0, 7)}, {}});
    // Jump table (pattern of analysis tests): v0 = (a1 == 0) ? 10 : 20
    {
        Case k{"jump_table", {}, {}};
        k.words = {
            I(0x0b, a1, at, 2), B(4, at, zero, 4, 48), I(0x0f, 0, v1, 0) /*patched hi*/, I(0x09, v1, a0, 0) /*patched lo*/,
            R(0, a1, v1, 2, 0x00), R(v1, a0, v1, 0, 0x21), I(0x23, v1, v1, 0), R(v1, 0, 0, 0, 0x08), NOP,
            JR_RA, I(9, 0, v0, 10), NOP, JR_RA, I(9, 0, v0, 20), NOP, NOP,
            0 /*16: table[0] patched*/, 0 /*17: table[1] patched*/,
        };
        c.push_back(k);
    }
    // 128-bit MMI subset: op v0, a0, a1 (op 0x1c, sub-op in funct/sa)
    auto mmi = [&](const char* n, std::uint32_t funct, std::uint32_t sa) { c.push_back({n, {R(a0, a1, v0, sa, funct, 0x1c), JR_RA, NOP}, {}}); };
    mmi("psubb", 0x08, 0x09); mmi("paddub", 0x28, 0x18); mmi("pcpyld", 0x09, 0x0e); mmi("pand", 0x09, 0x12);
    mmi("pxor", 0x09, 0x13); mmi("pcpyud", 0x29, 0x0e); mmi("por", 0x29, 0x12); mmi("pnor", 0x29, 0x13);
    mmi("psubw", 0x08, 0x01);
    // DEC-187: halfword and byte forms of Budokai 2 and 3
    mmi("paddh", 0x08, 0x04); mmi("paddsh", 0x08, 0x14); mmi("padduw", 0x28, 0x10); mmi("pcgth", 0x08, 0x06);
    mmi("pmaxh", 0x08, 0x07); mmi("pminh", 0x28, 0x07); mmi("pextlb", 0x08, 0x1a); mmi("pextub", 0x28, 0x1a);
    mmi("ppacb", 0x08, 0x1b);
    for (std::uint32_t n : {0u, 1u, 7u, 15u}) { // rd = v0, rt = a1, immediate count
        const std::string k = std::to_string(n);
        c.push_back({"psllh_" + k, {R(0, a1, v0, n, 0x34, 0x1c), JR_RA, NOP}, {}});
        c.push_back({"psrlh_" + k, {R(0, a1, v0, n, 0x36, 0x1c), JR_RA, NOP}, {}});
        c.push_back({"psrah_" + k, {R(0, a1, v0, n, 0x37, 0x1c), JR_RA, NOP}, {}});
    }
    c.push_back({"ppacb_alias", {R(a0, a1, a1, 0x1b, 0x08, 0x1c), JR_RA, NOP}, {}});   // ppacb a1, a0, a1
    c.push_back({"pextlb_alias", {R(a0, a1, a0, 0x1a, 0x08, 0x1c), JR_RA, NOP}, {}});  // pextlb a0, a0, a1
    c.push_back({"pcpyh", {R(0, a1, v0, 0x1b, 0x29, 0x1c), JR_RA, NOP}, {}}); // pcpyh v0, a1
    // aliasing: pcpyud a0, a0, a1
    c.push_back({"pcpyud_alias", {R(a0, a1, a0, 0x0e, 0x29, 0x1c), JR_RA, NOP}, {}});
    // COP1 (EE FPU). Operands arrive as raw bits in a0..a3 (mtc1), result in v0 (mfc1), FCR31 in v1 (cfc1).
    auto cop1 = [](std::uint32_t fmt, std::uint32_t ft, std::uint32_t fs, std::uint32_t fd, std::uint32_t funct) {
        return (0x11u << 26) | (fmt << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct;
    };
    auto mtc1 = [&](std::uint32_t rt, std::uint32_t fs) { return cop1(0x04, rt, fs, 0, 0); };
    auto mfc1 = [&](std::uint32_t rt, std::uint32_t fs) { return cop1(0x00, rt, fs, 0, 0); };
    auto cfc1 = [&](std::uint32_t rt, std::uint32_t fcr) { return cop1(0x02, rt, fcr, 0, 0); };
    auto ctc1 = [&](std::uint32_t rt, std::uint32_t fcr) { return cop1(0x06, rt, fcr, 0, 0); };
    auto fbin = [&](const char* n, std::uint32_t funct) {
        c.push_back({n, {mtc1(a0, 2), mtc1(a1, 4), cop1(0x10, 4, 2, 6, funct), mfc1(v0, 6), cfc1(v1, 31), JR_RA, NOP}, {}});
    };
    auto fun = [&](const char* n, std::uint32_t fmt, std::uint32_t funct) {
        c.push_back({n, {mtc1(a0, 2), cop1(fmt, 0, 2, 6, funct), mfc1(v0, 6), cfc1(v1, 31), JR_RA, NOP}, {}});
    };
    fbin("add_s", 0x00); fbin("sub_s", 0x01); fbin("mul_s", 0x02); fbin("div_s", 0x03);
    fbin("rsqrt_s", 0x16); fbin("max_s", 0x28); fbin("min_s", 0x29);
    c.push_back({"sqrt_s", {mtc1(a1, 4), cop1(0x10, 4, 0, 6, 0x04), mfc1(v0, 6), cfc1(v1, 31), JR_RA, NOP}, {}});
    fun("abs_s", 0x10, 0x05); fun("mov_s", 0x10, 0x06); fun("neg_s", 0x10, 0x07);
    fun("cvt_w_s", 0x10, 0x24); fun("cvt_s_w", 0x14, 0x20);
    // accumulator: acc = a0*a1 (mula) then OP f6 = acc (+/-) a2*a3, or acc op= and read back via madd with 0
    auto facc = [&](const char* n, std::uint32_t funct, bool to_acc) {
        std::vector<std::uint32_t> w = {mtc1(a0, 2), mtc1(a1, 4), mtc1(a2, 8), mtc1(a3, 10), cop1(0x10, 4, 2, 0, 0x1a) /*mula f2,f4*/};
        if (to_acc) {
            w.push_back(cop1(0x10, 10, 8, 0, funct));      // op.a f8, f10 -> acc
            w.push_back(mtc1(0, 12));                       // f12 = +0
            w.push_back(cop1(0x10, 12, 12, 6, 0x1c));       // madd f6, f12, f12 : f6 = acc + 0*0
        } else {
            w.push_back(cop1(0x10, 10, 8, 6, funct));       // op f6, f8, f10
        }
        w.insert(w.end(), {mfc1(v0, 6), cfc1(v1, 31), JR_RA, NOP});
        c.push_back({n, w, {}});
    };
    facc("madd_s", 0x1c, false); facc("msub_s", 0x1d, false); facc("madda_s", 0x1e, true); facc("msuba_s", 0x1f, true);
    facc("adda_s", 0x18, true); facc("suba_s", 0x19, true);
    // compare + bc1t: v0 = cond ? 1 : 0
    auto fcmp = [&](const char* n, std::uint32_t funct) {
        c.push_back({n, {mtc1(a0, 2), mtc1(a1, 4), cop1(0x10, 4, 2, 0, funct), I(0x11, 0x08, 1, 3) /*bc1t +3*/, NOP,
                         I(9, 0, v0, 0), JR_RA, NOP, JR_RA, I(9, 0, v0, 1)}, {}});
    };
    fcmp("c_f_s", 0x30); fcmp("c_eq_s", 0x32); fcmp("c_lt_s", 0x34); fcmp("c_le_s", 0x36);
    // bc1fl with work in the delay slot: v0 = !(a0 < a1) ? 10 : 20
    c.push_back({"bc1fl", {mtc1(a0, 2), mtc1(a1, 4), cop1(0x10, 4, 2, 0, 0x34), I(0x11, 0x08, 2, 3) /*bc1fl +3*/,
                           I(9, 0, v0, 10), I(9, 0, v0, 20), JR_RA, NOP, JR_RA, NOP}, {}});
    // lwc1/swc1: f2 = mem[a0]; mem[a0+8] = f2; v0 = f2
    c.push_back({"lwc1_swc1", {I(0x31, a0, 2, 0), I(0x39, a0, 2, 8), mfc1(v0, 2), JR_RA, NOP}, {}});
    // ctc1/cfc1: FCR31 = a0 (writable bits), v0 = FCR31, v1 = FCR0
    c.push_back({"ctc1_cfc1", {ctc1(a0, 31), cfc1(v0, 31), cfc1(v1, 0), JR_RA, NOP}, {}});
    // Faults
    c.push_back({"add_overflow", {rtype(0x20, v0, a0, a1), JR_RA, NOP}, {}});
    c.push_back({"teq", {rtype(0x34, 0, a0, a1), I(9, 0, v0, 1), JR_RA, NOP}, {}});
    c.push_back({"lw_fault", {I(0x23, a0, v0, 0), JR_RA, NOP}, {}});
    c.push_back({"syscall", {I(9, 0, v1, 0x3c), (0x123u << 6) | 0x0c, I(9, 0, v0, 5), JR_RA, NOP}, {}});
    c.push_back({"break_", {(0x7u << 6) | 0x0d, JR_RA, NOP}, {}});
    c.push_back({"mmi_unsupported", {R(a0, a1, v0, 0, 0x08, 0x1c) /*paddw*/, JR_RA, NOP}, {}});
    c.push_back({"infinite_loop", {B(4, 0, 0, 0, 0), NOP}, {}});
    c.push_back({"self_recursion", {0 /*jal self, patched*/, NOP, JR_RA, NOP}, {}}); // unbounded recursion
    return c;
}

void patch(std::vector<Case>& cs) {
    for (std::size_t k = 0; k < cs.size(); ++k) {
        std::uint32_t base = kBase + static_cast<std::uint32_t>(k) * kStride;
        auto& c = cs[k];
        if (c.name == "jal_call") c.words[2] = Jt(3, base + 32);
        if (c.name == "self_recursion") c.words[0] = Jt(3, base);
        if (c.name == "jump_table") {
            std::uint32_t table = base + 64;
            c.words[2] = I(0x0f, 0, v1, static_cast<std::int32_t>(table >> 16));
            c.words[3] = I(0x09, v1, a0, static_cast<std::int32_t>(table & 0xffff));
            c.words[16] = base + 36;
            c.words[17] = base + 48;
        }
    }
}

std::string upper(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: ps2-gen-cases <out_dir>\n");
        return 2;
    }
    try {
        auto cs = cases();
        patch(cs);
        std::vector<std::uint32_t> words(cs.size() * kStride / 4, 0);
        for (std::size_t k = 0; k < cs.size(); ++k) {
            if (cs[k].words.size() * 4 > kStride) throw std::runtime_error("case too large: " + cs[k].name);
            for (std::size_t i = 0; i < cs[k].words.size(); ++i) words[k * kStride / 4 + i] = cs[k].words[i];
        }
        const std::map<std::string, ee::Op> expect_op = {
            {"psubb", ee::Op::PSUBB}, {"paddub", ee::Op::PADDUB}, {"pcpyld", ee::Op::PCPYLD}, {"pand", ee::Op::PAND},
            {"pxor", ee::Op::PXOR}, {"pcpyud", ee::Op::PCPYUD}, {"por", ee::Op::POR}, {"pnor", ee::Op::PNOR},
            {"lwc1_swc1", ee::Op::LWC1}, {"ctc1_cfc1", ee::Op::CTC1},
            {"pcpyud_alias", ee::Op::PCPYUD}, {"psubw", ee::Op::PSUBW}, {"paddh", ee::Op::PADDH},
            {"paddsh", ee::Op::PADDSH}, {"padduw", ee::Op::PADDUW}, {"pcgth", ee::Op::PCGTH}, {"pmaxh", ee::Op::PMAXH},
            {"pminh", ee::Op::PMINH}, {"pextlb", ee::Op::PEXTLB}, {"pextub", ee::Op::PEXTUB}, {"ppacb", ee::Op::PPACB},
            {"psllh_7", ee::Op::PSLLH}, {"psrlh_7", ee::Op::PSRLH}, {"psrah_7", ee::Op::PSRAH}, {"vftoi0_xyzw", ee::Op::VFTOI0},
            {"pcpyh", ee::Op::PCPYH}, {"mmi_unsupported", ee::Op::PADDW},
            {"mult1", ee::Op::MULT1}, {"multu1", ee::Op::MULTU1}, {"div1", ee::Op::DIV1}, {"divu1", ee::Op::DIVU1},
            {"madd", ee::Op::MADD}, {"maddu", ee::Op::MADDU}, {"madd1", ee::Op::MADD1}, {"maddu1", ee::Op::MADDU1},
            {"mtlohi1", ee::Op::MTLO1}, {"mtsab_qfsrv", ee::Op::MTSAB}, {"mtsah_qfsrv", ee::Op::MTSAH},
            {"qfsrv_alias", ee::Op::MTSAB}, {"cop0_intr", ee::Op::DI}, {"cop0_di", ee::Op::DI},
            {"cop0_count_unsupported", ee::Op::MFC0}, {"cop0_status_write_unsupported", ee::Op::MTC0},
            {"vadd_xyzw", ee::Op::VADD}, {"vsub_xz", ee::Op::VSUB}, {"vmul_xyzw", ee::Op::VMUL}, {"vmadd_yzw", ee::Op::VMADD},
            {"vmsub_xyzw", ee::Op::VMSUB}, {"vmaddw_xyzw", ee::Op::VMADDBC}, {"vmsubx_yw", ee::Op::VMSUBBC},
            {"vaddy_x", ee::Op::VADDBC}, {"vsubz_w", ee::Op::VSUBBC}, {"vmulx_xyz", ee::Op::VMULBC}, {"vmaxy_xyzw", ee::Op::VMAXBC},
            {"vmini_xyzw", ee::Op::VMINI}, {"vminiw_xyzw", ee::Op::VMINIBC}, {"vmax_xyzw", ee::Op::VMAX},
            {"vmulq_xyz", ee::Op::VMULQ}, {"vaddq_xyzw", ee::Op::VADDQ}, {"vmaddq_xyzw", ee::Op::VMADDQ},
            {"vsubq_xyzw", ee::Op::VSUBQ}, {"vmsubq_xyzw", ee::Op::VMSUBQ}, {"vadda_xyzw", ee::Op::VADDA},
            {"vsuba_xyzw", ee::Op::VSUBA}, {"vmula_xz", ee::Op::VMULA}, {"vmadda_xyzw", ee::Op::VMADDA},
            {"vmsuba_xyzw", ee::Op::VMSUBA}, {"vaddax_xyzw", ee::Op::VADDABC}, {"vmulaw_xyzw", ee::Op::VMULABC},
            {"vmadday_xyw", ee::Op::VMADDABC}, {"vmsubaz_xyzw", ee::Op::VMSUBABC}, {"vsubay_xyzw", ee::Op::VSUBABC},
            {"vmulaq_xyzw", ee::Op::VMULAQ}, {"vmaddaq_xyzw", ee::Op::VMADDAQ}, {"vopm_cross", ee::Op::VOPMULA},
            {"vmove_xyzw", ee::Op::VMOVE}, {"vmove_yw", ee::Op::VMOVE}, {"vmr32_xyzw", ee::Op::VMR32}, {"vmr32_alias", ee::Op::VMR32},
            {"vadd_vf0", ee::Op::VADD}, {"vmove_to_vf0", ee::Op::VMOVE}, {"vadd_alias", ee::Op::VADD},
            {"vdiv_q", ee::Op::VDIV}, {"vsqrt_q", ee::Op::VSQRT}, {"vrsqrt_q", ee::Op::VRSQRT}, {"qmtc2_qmfc2", ee::Op::QMTC2},
            {"lqc2_sqc2", ee::Op::LQC2}, {"lqc2_misaligned", ee::Op::LQC2}, {"cfc2_vi28_unsupported", ee::Op::CFC2},
            {"vaddi_unsupported", ee::Op::VADDI}, {"vopmula_xyzw_unsupported", ee::Op::VOPMULA}};
        for (const auto& k : cs)
            if (expect_op.count(k.name) && ee::decode(k.words[0]) != expect_op.at(k.name))
                throw std::runtime_error("encoding of case " + k.name + " decodes to " + ee::op_info(ee::decode(k.words[0])).mnemonic);
        // later words of multi-instruction cases (word index -> op)
        const std::vector<std::tuple<std::string, std::size_t, ee::Op>> expect_more = {
            {"mult1", 1, ee::Op::MFHI1}, {"div1", 1, ee::Op::MFLO1}, {"mtlohi1", 1, ee::Op::MTHI1},
            {"mtsab_qfsrv", 1, ee::Op::QFSRV}, {"mtsab_qfsrv", 2, ee::Op::MFSA}, {"sa_roundtrip", 3, ee::Op::MTSA},
            {"qfsrv_alias", 1, ee::Op::QFSRV}, {"cop0_intr", 1, ee::Op::MFC0}, {"cop0_intr", 2, ee::Op::EI},
            {"cop0_intr", 5, ee::Op::MTC0}, {"vopm_cross", 1, ee::Op::VOPMSUB}, {"vdiv_q", 1, ee::Op::VWAITQ},
            {"qmtc2_qmfc2", 1, ee::Op::QMFC2}, {"qmtc2_qmfc2", 2, ee::Op::QMFC2}, {"lqc2_sqc2", 1, ee::Op::SQC2}};
        for (const auto& [name, idx, op] : expect_more)
            for (const auto& k : cs)
                if (k.name == name && ee::decode(k.words[idx]) != op)
                    throw std::runtime_error("encoding of case " + k.name + " word " + std::to_string(idx) + " decodes to " +
                                             ee::op_info(ee::decode(k.words[idx])).mnemonic);
        const std::map<std::string, std::pair<std::size_t, std::string>> expect_mn = {
            {"add_s", {2, "add.s"}}, {"sub_s", {2, "sub.s"}}, {"mul_s", {2, "mul.s"}}, {"div_s", {2, "div.s"}},
            {"rsqrt_s", {2, "rsqrt.s"}}, {"max_s", {2, "max.s"}}, {"min_s", {2, "min.s"}}, {"sqrt_s", {1, "sqrt.s"}},
            {"abs_s", {1, "abs.s"}}, {"mov_s", {1, "mov.s"}}, {"neg_s", {1, "neg.s"}}, {"cvt_w_s", {1, "cvt.w.s"}},
            {"cvt_s_w", {1, "cvt.s.w"}}, {"madd_s", {5, "madd.s"}}, {"msub_s", {5, "msub.s"}}, {"madda_s", {5, "madda.s"}},
            {"msuba_s", {5, "msuba.s"}}, {"adda_s", {5, "adda.s"}}, {"suba_s", {5, "suba.s"}}, {"c_f_s", {2, "c.f.s"}},
            {"c_eq_s", {2, "c.eq.s"}}, {"c_lt_s", {2, "c.lt.s"}}, {"c_le_s", {2, "c.le.s"}}, {"bc1fl", {3, "bc1fl"}},
            {"lwc1_swc1", {1, "swc1"}}, {"ctc1_cfc1", {1, "cfc1"}}};
        for (const auto& k : cs)
            if (expect_mn.count(k.name)) {
                auto [idx, mn] = expect_mn.at(k.name);
                std::string got = ee::op_info(ee::decode(k.words[idx])).mnemonic;
                if (got != mn) throw std::runtime_error("encoding of case " + k.name + " word " + std::to_string(idx) + " decodes to " + got);
            }
        for (const auto& k : cs)
            if (k.name.size() > 2 && k.name.compare(k.name.size() - 2, 2, "_s") == 0)
                if (std::string(ee::op_info(ee::decode(k.words[0])).mnemonic) != "mtc1")
                    throw std::runtime_error("case " + k.name + " must start with mtc1");
        auto bytes = to_bytes(words);
        ee::CodeImage img(kBase, bytes);
        ee::AnalysisOptions opt;
        opt.scan_code_pointers = false;
        opt.scan_data_pointers = false;

        std::map<std::uint32_t, ir::Function> fns;
        std::string header = "/* Generated by ps2-gen-cases. */\n#pragma once\n#include <stdint.h>\n";
        for (std::size_t k = 0; k < cs.size(); ++k) {
            std::uint32_t base = kBase + static_cast<std::uint32_t>(k) * kStride;
            char line[128];
            std::snprintf(line, sizeof line, "#define CASE_%s 0x%08xu\n", upper(cs[k].name).c_str(), base);
            header += line;
            std::vector<std::uint32_t> entries = {base};
            for (auto e : cs[k].extra_entries) entries.push_back(base + 4 * e);
            for (auto e : entries) {
                auto res = ee::analyze_code(img, e, opt);
                if (!res.rejected.empty()) throw std::runtime_error("case rejected by analysis: " + cs[k].name + ": " + res.rejected[0].reason);
                for (const auto& [addr, f] : res.functions) {
                    if (fns.count(addr)) continue;
                    auto lifted = ir::lift(f, img);
                    auto errs = ir::verify(lifted);
                    if (!errs.empty()) throw std::runtime_error("invalid IR for " + cs[k].name + ": " + errs[0] + "\n" + ir::to_string(lifted));
                    fns.emplace(addr, std::move(lifted));
                }
            }
        }
        header += "#define CASE_IMAGE_BASE 0x" + std::string([] { char b[16]; std::snprintf(b, sizeof b, "%08x", kBase); return std::string(b); }()) + "u\n";
        header += "static const uint8_t case_image[" + std::to_string(bytes.size()) + "] = {";
        for (std::size_t i = 0; i < bytes.size(); ++i) header += (i % 32 ? "" : "\n") + std::to_string(bytes[i]) + ",";
        header += "\n};\n";

        std::vector<ir::Function> list;
        std::string ir_dump;
        for (auto& [a, f] : fns) {
            ir_dump += ir::to_string(f) + "\n";
            list.push_back(std::move(f));
        }
        backend::CEmitOptions eo;
        eo.table_prefix = "cases";
        std::string out_dir = argv[1];
        std::ofstream(out_dir + "/cases.c") << backend::emit_c(list, eo);
        std::ofstream(out_dir + "/cases.h") << header;
        std::ofstream(out_dir + "/cases.ir.txt") << ir_dump;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ps2-gen-cases: %s\n", e.what());
        return 1;
    }
    return 0;
}
