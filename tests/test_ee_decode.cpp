#include "test.hpp"

#include "ee_asm.hpp"
#include "ee/ee_isa.hpp"

#include <random>
#include <set>
#include <vector>

using namespace ps2::ee;
using namespace asmt;

namespace {

std::string dis(std::uint32_t word, std::uint32_t addr = 0x00100000) { return format(decode_at(addr, word)); }

} // namespace

TEST_CASE("ee: words from SLPS-25174 entry code") {
    // Bytes observed in the boot ELF at 0x10000c..0x10002c (see GAME_SLPS-25174.md).
    CHECK_EQ(dis(0x3c030061), "lui     $v1, 0x61");
    CHECK_EQ(dis(0x2442fa80), "addiu   $v0, $v0, -0x580");
    CHECK_EQ(dis(0x7c400000), "sq      $zero, 0x0($v0)"); // LLVM mips decodes this as 'ext'
    CHECK_EQ(dis(0x0043082b), "sltu    $at, $v0, $v1");
    CHECK_EQ(dis(0x1420fffa, 0x0010002c), "bne     $at, $zero, 0x00100018");
    CHECK_EQ(dis(0x0080e025), "or      $gp, $a0, $zero");
}

TEST_CASE("ee: base MIPS encodings") {
    CHECK_EQ(dis(NOP), "sll     $zero, $zero, 0");
    CHECK_EQ(dis(JR_RA), "jr      $ra");
    CHECK_EQ(dis(Jt(3, 0x00123450)), "jal     0x00123450");
    CHECK_EQ(dis(R(a0, 0, ra, 0, 0x09)), "jalr    $ra, $a0");
    CHECK_EQ(dis(I(0x23, sp, ra, 0x1c)), "lw      $ra, 0x1c($sp)");
    CHECK_EQ(dis(I(0x37, sp, 16, -8)), "ld      $s0, -0x8($sp)");
    CHECK_EQ(dis(I(0x0d, a0, v0, 0xffff)), "ori     $v0, $a0, 0xffff");
    CHECK_EQ(dis(R(0, a1, v0, 0, 0x38 + 4)), "dsll32  $v0, $a1, 0");
    CHECK_EQ(dis(R(0, 0, 0, 0, 0x0c)), "syscall");
    CHECK_EQ(dis(R(0, 0, 0, 7, 0x0d)), "break   0x7");
    CHECK_EQ(dis(R(a0, a1, v0, 0, 0x18)), "mult    $v0, $a0, $a1"); // EE 3-operand form
    CHECK_EQ(dis(R(a0, a1, 0, 0, 0x1a)), "div     $a0, $a1");
}

TEST_CASE("ee: MMI, SA and pipeline-1 encodings") {
    CHECK_EQ(dis(R(a0, a1, v0, 0x00, 0x08, 0x1c)), "paddw   $v0, $a0, $a1");
    CHECK_EQ(dis(R(a0, a1, v0, 0x0e, 0x09, 0x1c)), "pcpyld  $v0, $a0, $a1");
    CHECK_EQ(dis(R(a0, a1, v0, 0x12, 0x29, 0x1c)), "por     $v0, $a0, $a1");
    CHECK_EQ(dis(R(a0, a1, v0, 0x1b, 0x28, 0x1c)), "qfsrv   $v0, $a0, $a1");
    CHECK_EQ(dis(R(0, 0, v0, 0x00, 0x30, 0x1c)), "pmfhl.lw $v0");
    CHECK_EQ(dis(R(0, 0, v0, 0x04, 0x30, 0x1c)), "pmfhl.sh $v0");
    CHECK_EQ(dis(R(a0, a1, v0, 0, 0x18, 0x1c)), "mult1   $v0, $a0, $a1");
    CHECK_EQ(dis(R(a0, 0, 0, 0, 0x11, 0x1c)), "mthi1   $a0");
    CHECK_EQ(dis(I(0x1e, sp, a0, 0x20)), "lq      $a0, 0x20($sp)");
    CHECK_EQ(dis(R(0, 0, v0, 0, 0x28)), "mfsa    $v0");
    CHECK_EQ(dis(I(1, a0, 0x18, 4)), "mtsab   $a0, 0x4");
    // Reserved sub-encodings
    CHECK(decode(R(a0, a1, v0, 0x00, 0x28, 0x1c)) == Op::Invalid);   // MMI1 sa=0 reserved
    CHECK(decode(R(0, 0, v0, 0x05, 0x30, 0x1c)) == Op::Invalid);      // pmfhl sa=5
    CHECK(decode(R(a0, 0, 0, 0x01, 0x31, 0x1c)) == Op::Invalid);      // pmthl sa=1
}

TEST_CASE("ee: COP0 and COP1 encodings") {
    CHECK_EQ(dis(R(0x00, v0, 12, 0, 0, 0x10)), "mfc0    $v0, $12");
    CHECK_EQ(dis(R(0x10, 0, 0, 0, 0x18, 0x10)), "eret");
    CHECK_EQ(dis(R(0x10, 0, 0, 0, 0x38, 0x10)), "ei");
    CHECK_EQ(dis(R(0x10, 2, 1, 0, 0x00, 0x11)), "add.s   $f0, $f1, $f2");
    CHECK_EQ(dis(R(0x10, 2, 0, 3, 0x04, 0x11)), "sqrt.s  $f3, $f2");      // EE: fd, ft
    CHECK_EQ(dis(R(0x10, 2, 1, 0, 0x1e, 0x11)), "madda.s $f1, $f2");
    CHECK_EQ(dis(R(0x10, 2, 1, 0, 0x34, 0x11)), "c.lt.s  $f1, $f2");
    CHECK_EQ(dis(R(0x14, 0, 1, 3, 0x20, 0x11)), "cvt.s.w $f3, $f1");
    CHECK_EQ(dis(R(0x00, v0, 4, 0, 0, 0x11)), "mfc1    $v0, $f4");
    CHECK(decode(R(0x11, 2, 1, 0, 0x00, 0x11)) == Op::Invalid);  // double precision: absent on EE
    CHECK(decode(R(0x10, 2, 1, 0, 0x33, 0x11)) == Op::Invalid);  // c.ueq.s: absent on EE
}

TEST_CASE("ee: COP2 / VU0 macro encodings") {
    const std::uint32_t co = (0x12u << 26) | (1u << 25);
    auto vu = [&](std::uint32_t dest, std::uint32_t ft, std::uint32_t fs, std::uint32_t fd, std::uint32_t funct) {
        return co | (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct;
    };
    CHECK_EQ(dis(vu(0xf, 3, 2, 1, 0x28)), "vadd.xyzw $vf1, $vf2, $vf3");
    CHECK_EQ(dis(vu(0x8, 3, 2, 1, 0x02)), "vaddz.x $vf1, $vf2, $vf3z");
    CHECK_EQ(dis(vu(0xe, 3, 2, 1, 0x1c)), "vmulq.xyz $vf1, $vf2, $Q");
    // special2: index = (bits 10..6) << 2 | (funct & 3), funct = 0x3c..0x3f
    CHECK_EQ(dis(vu(0xf, 5, 4, 0x18 >> 2, 0x3c | (0x18 & 3))), "vmulax.xyzw $ACC, $vf4, $vf5x");
    CHECK_EQ(dis(vu(0x0, 0, 0, 0x2f >> 2, 0x3c | (0x2f & 3))), "vnop");
    CHECK_EQ(dis(vu(0x0, 0, 0, 0x3b >> 2, 0x3c | (0x3b & 3))), "vwaitq");
    CHECK_EQ(dis(vu(0xf, 2, 1, 0x30 >> 2, 0x3c | (0x30 & 3))), "vmove.xyzw $vf2, $vf1");
    CHECK_EQ(dis(vu(0x0, 3, 2, 1, 0x30)), "viadd   $vi1, $vi2, $vi3");
    CHECK_EQ(dis(co | (0x123u << 6) | 0x38), "vcallms 0x918");
    CHECK_EQ(dis((0x12u << 26) | (0x01u << 21) | (v0 << 16) | (5u << 11) | 1), "qmfc2.i $v0, $vf5");
    CHECK_EQ(dis(I(0x36, a0, 7, 0x10)), "lqc2    $vf7, 0x10($a0)");
    CHECK(decode(vu(0, 0, 0, 0x2b >> 2, 0x3c | (0x2b & 3))) == Op::Invalid); // special2 0x2b reserved
    CHECK(decode(vu(0, 0, 0, 0x44 >> 2, 0x3c | (0x44 & 3))) == Op::Invalid); // beyond vrxor
    CHECK(decode(vu(0, 0, 0, 0, 0x33)) == Op::Invalid);                        // special1 0x33 reserved
}

TEST_CASE("ee: reserved primary and SPECIAL encodings") {
    CHECK(decode(RESERVED) == Op::Invalid);
    CHECK(decode(0x74000000) == Op::Invalid); // opcode 0x1d
    CHECK(decode(R(0, 0, 0, 0, 0x01)) == Op::Invalid);
    CHECK(decode(R(0, 0, 0, 0, 0x1c)) == Op::Invalid); // dmult: absent on EE
    CHECK(decode(I(1, 0, 0x04, 0)) == Op::Invalid);    // REGIMM rt=4
    CHECK_EQ(dis(RESERVED), ".word 0x4c000000");
}

TEST_CASE("ee: every table entry is reachable by some encoding") {
    std::vector<bool> seen(op_count(), false);
    auto mark = [&](std::uint32_t w) {
        Op op = decode(w);
        auto i = static_cast<std::size_t>(op);
        if (!seen[i]) {
            seen[i] = true;
            CHECK(!format(decode_at(0x100000, w)).empty());
        }
    };
    for (std::uint32_t op = 0; op < 64; ++op)
        for (std::uint32_t rs = 0; rs < 32; ++rs)
            for (std::uint32_t rt = 0; rt < 32; ++rt)
                for (std::uint32_t funct = 0; funct < 64; ++funct) mark(R(rs, rt, 0, 0, funct, op));
    for (std::uint32_t op : {0x1cu, 0x12u})
        for (std::uint32_t rs = 0; rs < 32; ++rs)
            for (std::uint32_t sa = 0; sa < 32; ++sa)
                for (std::uint32_t funct = 0; funct < 64; ++funct) mark(R(rs, 0, 0, sa, funct, op));
    std::size_t missing = 0;
    for (std::size_t i = 1; i < op_count(); ++i) {
        if (!seen[i]) {
            ++missing;
            std::fprintf(stderr, "  unreachable op: %s\n", op_info(static_cast<Op>(i)).mnemonic);
        }
    }
    CHECK_EQ(missing, 0u);
}

TEST_CASE("ee: random words decode and format without failure") {
    std::mt19937 rng(42);
    std::size_t valid = 0;
    for (int i = 0; i < 200000; ++i) {
        std::uint32_t w = static_cast<std::uint32_t>(rng());
        auto ins = decode_at(0x100000 + 4u * static_cast<std::uint32_t>(i % 1024), w);
        auto text = format(ins);
        CHECK(!text.empty());
        valid += ins.valid() ? 1 : 0;
    }
    CHECK(valid > 0);
}
