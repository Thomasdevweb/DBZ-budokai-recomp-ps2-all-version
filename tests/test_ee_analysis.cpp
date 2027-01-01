#include "test.hpp"

#include "ee_asm.hpp"
#include "ee/analysis.hpp"

using namespace ps2::ee;
using namespace asmt;

namespace {

constexpr std::uint32_t BASE = 0x00100000;
constexpr std::uint32_t A(std::uint32_t index) { return BASE + 4 * index; }

struct Prog {
    std::vector<std::uint32_t> words;
    std::vector<std::uint8_t> bytes;
    CodeImage image() {
        bytes = to_bytes(words);
        return CodeImage(BASE, bytes);
    }
};

} // namespace

TEST_CASE("analysis: calls, unconditional branch skips data") {
    Prog p;
    p.words = {
        /*0*/ I(0x09, sp, sp, -16),
        /*1*/ Jt(3, A(7)),               // jal f1
        /*2*/ NOP,
        /*3*/ B(4, zero, zero, A(3), A(5)), // b L (beq $zero,$zero)
        /*4*/ NOP,
        /*5*/ JR_RA,                     // L: wait, index 5 is the target
        /*6*/ NOP,
        /*7*/ JR_RA,                     // f1
        /*8*/ NOP,
        /*9*/ RESERVED,                  // data, never reached
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK_EQ(r.functions.size(), 2u);
    CHECK(r.functions.count(A(7)) == 1);
    if (r.functions.count(A(7))) CHECK(r.functions.at(A(7)).origin == Origin::Call);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.calls.size(), 1u);
    CHECK_EQ(f.blocks.size(), 2u);
    CHECK(f.blocks[0].kind == BlockEnd::Jump);
    CHECK(f.blocks[1].kind == BlockEnd::Return);
    CHECK(r.word_class[9] == WordClass::UnreachedInvalid);
    CHECK_EQ(r.count(WordClass::Code), 9u);
    CHECK(r.rejected.empty());
}

TEST_CASE("analysis: conditional branch and likely branch successors") {
    Prog p;
    p.words = {
        /*0*/ B(5, a0, zero, A(0), A(4)),  // bnez a0, L4
        /*1*/ NOP,
        /*2*/ B(0x15, a1, zero, A(2), A(4)), // bnezl a1, L4
        /*3*/ I(0x09, zero, v0, 1),          // delay slot (likely)
        /*4*/ JR_RA,
        /*5*/ NOP,
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.blocks.size(), 3u);
    CHECK(f.blocks[0].kind == BlockEnd::Branch);
    CHECK_EQ(f.blocks[0].successors.size(), 2u);
    CHECK(f.blocks[1].start == A(2) && f.blocks[1].end == A(4));
    CHECK_EQ(f.blocks[2].start, A(4));
}

TEST_CASE("analysis: bounded jump table resolved") {
    // switch (a0) { case 0..2 } with table at A(20)
    const std::uint32_t table = A(20);
    Prog p;
    p.words = {
        /*0*/ I(0x0b, a0, v0, 3),                  // sltiu v0, a0, 3
        /*1*/ B(4, v0, zero, A(1), A(16)),         // beqz v0, default
        /*2*/ R(0, a0, v0, 0, 0x00),               // sll v0, a0, 2  (sa set below)
        /*3*/ I(0x0f, 0, at, static_cast<std::int32_t>(table >> 16)), // lui at, hi
        /*4*/ R(at, v0, at, 0, 0x21),              // addu at, at, v0
        /*5*/ I(0x23, at, v0, static_cast<std::int32_t>(table & 0xffff)), // lw v0, lo(at)
        /*6*/ R(v0, 0, 0, 0, 0x08),                // jr v0
        /*7*/ NOP,
        /*8*/ JR_RA, /*9*/ NOP,                    // case 0
        /*10*/ JR_RA, /*11*/ NOP,                  // case 1
        /*12*/ JR_RA, /*13*/ NOP,                  // case 2
        /*14*/ NOP, /*15*/ NOP,
        /*16*/ JR_RA, /*17*/ NOP,                  // default
        /*18*/ NOP, /*19*/ NOP,
        /*20*/ A(8), /*21*/ A(10), /*22*/ A(12),   // table
        /*23*/ A(8),                               // beyond bound: must not be used
    };
    p.words[2] = R(0, a0, v0, 2, 0x00);
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.jump_tables.size(), 1u);
    if (!f.jump_tables.empty()) {
        CHECK_EQ(f.jump_tables[0].table_addr, table);
        CHECK_EQ(f.jump_tables[0].entries, 3u);
        CHECK(f.jump_tables[0].bounded);
    }
    CHECK(f.unresolved_indirect.empty());
    CHECK(r.word_class[20] == WordClass::JumpTableData);
    CHECK(r.word_class[23] != WordClass::JumpTableData);
    CHECK(r.word_class[12] == WordClass::Code);
}

TEST_CASE("analysis: unresolved indirect jump is reported, not guessed") {
    Prog p;
    p.words = {R(a0, 0, 0, 0, 0x08), NOP}; // jr a0
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK_EQ(r.functions.at(BASE).unresolved_indirect.size(), 1u);
    CHECK(r.functions.at(BASE).blocks[0].kind == BlockEnd::IndirectJump);
}

TEST_CASE("analysis: tail call to a known function") {
    Prog p;
    p.words = {
        /*0*/ Jt(3, A(6)), /*1*/ NOP,     // jal g
        /*2*/ Jt(2, A(6)), /*3*/ NOP,     // j g  (tail call)
        /*4*/ NOP, /*5*/ NOP,
        /*6*/ JR_RA, /*7*/ NOP,           // g
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.tail_calls.size(), 1u);
    CHECK(f.blocks.back().kind == BlockEnd::TailCall);
    CHECK_EQ(f.instruction_count(), 4u); // g's body is not duplicated into f
}

TEST_CASE("analysis: invalid callee is rejected and reported") {
    Prog p;
    p.words = {Jt(3, A(4)), NOP, JR_RA, NOP, RESERVED};
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK_EQ(r.functions.size(), 1u);
    CHECK_EQ(r.rejected.size(), 1u);
    if (!r.rejected.empty()) CHECK(r.rejected[0].origin == Origin::Call);
}

TEST_CASE("analysis: control transfer in delay slot is rejected") {
    Prog p;
    p.words = {JR_RA, JR_RA, NOP};
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.empty());
    CHECK_EQ(r.rejected.size(), 1u);
}

TEST_CASE("analysis: flow leaving the image is rejected") {
    Prog p;
    p.words = {NOP, NOP}; // falls off the end
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.empty());
}

TEST_CASE("analysis: function found through a data pointer") {
    Prog p;
    p.words = {
        /*0*/ JR_RA, /*1*/ NOP,
        /*2*/ I(0x09, zero, v0, 5), /*3*/ JR_RA, /*4*/ NOP, // only referenced by data
        /*5*/ A(2),                                           // data word: pointer to it
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(2)) == 1);
    if (r.functions.count(A(2))) CHECK(r.functions.at(A(2)).origin == Origin::DataPointer);
    AnalysisOptions no_ptr;
    no_ptr.scan_data_pointers = false;
    no_ptr.scan_code_pointers = false;
    CHECK(analyze_code(img, BASE, no_ptr).functions.count(A(2)) == 0);
}

TEST_CASE("analysis: lui/addiu constant recorded as code pointer") {
    Prog p;
    p.words = {
        /*0*/ I(0x0f, 0, a0, static_cast<std::int32_t>(A(6) >> 16)),
        /*1*/ I(0x09, a0, a0, static_cast<std::int32_t>(A(6) & 0xffff)),
        /*2*/ JR_RA, /*3*/ NOP,
        /*4*/ NOP, /*5*/ NOP,
        /*6*/ JR_RA, /*7*/ NOP, // callback
    };
    auto img = p.image();
    AnalysisOptions only_code;
    only_code.scan_data_pointers = false;
    auto r = analyze_code(img, BASE, only_code);
    CHECK(r.functions.count(A(6)) == 1);
    if (r.functions.count(A(6))) CHECK(r.functions.at(A(6)).origin == Origin::CodePointer);
}

// SLES-51233: a data word equal to the address of a jr $ra delay slot was
// taken for a function start, hiding the real callback right after it (DEC-128)
TEST_CASE("analysis: a callback a neighbour jumps to is an entry of its own (DEC-187)") {
    // SLPS-25330: 0x160ce8 ends with j 0x160cb8, whose address is also built by code.
    constexpr std::uint32_t J7 = (0x02u << 26) | ((BASE + 4 * 9) >> 2 & 0x03ffffffu);
    Prog p;
    p.words = {
        /*0*/ (0x03u << 26) | (A(6) >> 2), /*1*/ NOP, // jal the neighbour
        /*2*/ I(0x0f, 0, a0, static_cast<std::int32_t>(A(9) >> 16)),
        /*3*/ I(0x09, a0, a0, static_cast<std::int32_t>(A(9) & 0xffff)),
        /*4*/ JR_RA, /*5*/ NOP,
        /*6*/ I(0x09, zero, v0, 1), /*7*/ J7, /*8*/ NOP,
        /*9*/ I(0x09, zero, v0, 2), /*10*/ JR_RA, /*11*/ NOP,
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(9)) == 1);
    CHECK(r.functions.count(A(6)) == 1);
    if (r.functions.count(A(6))) {
        CHECK(r.functions.at(A(6)).blocks.size() == 1);
        CHECK(r.functions.at(A(6)).blocks[0].kind == BlockEnd::TailCall);
    }
}

TEST_CASE("analysis: pointer table entry after a function that ends with jr (DEC-187)") {
    // SLPS-25330's state table: each function ends by calling a pointer
    // (jr $v0). Its neighbour in the table is accepted, a lone word is not.
    constexpr std::uint32_t JR_V0 = (v0 << 21) | 0x08u;
    Prog p;
    p.words = {
        /*0*/ JR_RA, /*1*/ NOP,
        /*2*/ I(0x09, zero, v0, 5), /*3*/ JR_V0, /*4*/ NOP, // after a jr $ra: accepted alone
        /*5*/ I(0x09, zero, v0, 6), /*6*/ JR_V0, /*7*/ NOP, // after a jr $v0: accepted beside it
        /*8*/ I(0x09, zero, v0, 7), /*9*/ JR_V0, /*10*/ NOP, // then beside that one
        /*11*/ I(0x09, zero, v0, 8), /*12*/ JR_V0, /*13*/ NOP, // only a lone word gives it
        /*14*/ A(8), /*15*/ A(5), /*16*/ A(2), /*17*/ 0, /*18*/ A(11), /*19*/ 0,
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(2)) == 1);
    CHECK(r.functions.count(A(5)) == 1);
    CHECK(r.functions.count(A(8)) == 1);
    CHECK(r.functions.count(A(11)) == 0);
}

TEST_CASE("analysis: a delay slot is never a pointer-derived function start") {
    Prog p;
    p.words = {
        /*0*/ JR_RA, /*1*/ NOP,
        // only reached through data: its constant is scanned one round later
        /*2*/ I(0x0f, 0, a0, static_cast<std::int32_t>(A(6) >> 16)),
        /*3*/ I(0x09, a0, a0, static_cast<std::int32_t>(A(6) & 0xffff)),
        /*4*/ JR_RA, /*5*/ NOP,                              // A(5): delay slot
        /*6*/ I(0x09, zero, v0, 1), /*7*/ JR_RA, /*8*/ NOP, // callback
        /*9*/ A(2), /*10*/ A(5),                             // data words
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(2)) == 1);
    CHECK(r.functions.count(A(5)) == 0);
    CHECK(r.functions.count(A(6)) == 1);
}

TEST_CASE("analysis: jump table with lui+addiu base (pattern seen in SLPS-25174)") {
    const std::uint32_t table = A(16);
    Prog p;
    p.words = {
        /*0*/ I(0x0b, a1, at, 2),                                          // sltiu at, a1, 2
        /*1*/ B(4, at, zero, A(1), A(12)),                                 // beqz at, default
        /*2*/ I(0x0f, 0, v1, static_cast<std::int32_t>(table >> 16)),      // lui v1, hi (delay slot)
        /*3*/ I(0x09, v1, a0, static_cast<std::int32_t>(table & 0xffff)),  // addiu a0, v1, lo
        /*4*/ R(0, a1, v1, 2, 0x00),                                       // sll v1, a1, 2
        /*5*/ R(v1, a0, v1, 0, 0x21),                                      // addu v1, v1, a0
        /*6*/ I(0x23, v1, v1, 0),                                          // lw v1, 0(v1)
        /*7*/ R(v1, 0, 0, 0, 0x08), /*8*/ NOP,                             // jr v1
        /*9*/ JR_RA, /*10*/ NOP,                                           // case 0
        /*11*/ NOP,
        /*12*/ JR_RA, /*13*/ NOP,                                          // default / case 1
        /*14*/ NOP, /*15*/ NOP,
        /*16*/ A(9), /*17*/ A(12),
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.jump_tables.size(), 1u);
    if (!f.jump_tables.empty()) {
        CHECK_EQ(f.jump_tables[0].table_addr, table);
        CHECK_EQ(f.jump_tables[0].entries, 2u);
        CHECK(f.jump_tables[0].bounded);
    }
    CHECK(f.unresolved_indirect.empty());
}

TEST_CASE("analysis: pointer candidate that writes $zero is rejected as data") {
    Prog p;
    p.words = {
        /*0*/ JR_RA, /*1*/ NOP,
        /*2*/ R(a1, 16, 0, 0, 0x04), /*3*/ JR_RA, /*4*/ NOP, // sllv $zero, ... : table data
        /*5*/ A(2),
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(2)) == 0);
    CHECK_EQ(r.rejected.size(), 1u);
    // The same bytes reached by a direct call are trusted (no heuristic).
    Prog q;
    q.words = {Jt(3, A(4)), NOP, JR_RA, NOP, R(a1, 16, 0, 0, 0x04), JR_RA, NOP};
    auto img2 = q.image();
    auto r2 = analyze_code(img2, BASE);
    CHECK(r2.functions.count(A(4)) == 1);
}

TEST_CASE("analysis: two-operand mult (rd = $zero) is not treated as data") {
    Prog p;
    p.words = {
        /*0*/ JR_RA, /*1*/ NOP,
        /*2*/ R(v1, v0, 0, 0, 0x18), /*3*/ JR_RA, /*4*/ NOP, // mult $v1, $v0
        /*5*/ A(2),
    };
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    CHECK(r.functions.count(A(2)) == 1);
}

namespace {
// Loop whose switch base (lui t0) is hoisted before the loop, as clang -O1+
// emits it: `addu at, at, t0 ; lw at, %lo(table)(at) ; jr at`.
// `between` (if non-zero) is placed at index 4 (after the bound check).
std::vector<std::uint32_t> hoisted_switch(std::uint32_t table_hi_override, std::uint32_t between) {
    const std::uint32_t table = A(20);
    std::uint32_t hi = table_hi_override ? table_hi_override : (table >> 16);
    return {
        /*0*/ I(0x0f, 0, t0, static_cast<std::int32_t>(hi)),                  // lui t0, hi(table)
        /*1*/ I(0x0b, a0, at, 2),                                             // loop: sltiu at, a0, 2
        /*2*/ B(4, at, zero, A(2), A(16)),                                    // beqz at, exit
        /*3*/ NOP,
        /*4*/ between,
        /*5*/ R(0, a0, at, 2, 0x00),                                          // sll at, a0, 2
        /*6*/ R(at, t0, at, 0, 0x21),                                         // addu at, at, t0
        /*7*/ I(0x23, at, at, static_cast<std::int32_t>(table & 0xffff)),     // lw at, lo(table)(at)
        /*8*/ R(at, 0, 0, 0, 0x08), /*9*/ NOP,                                // jr at
        /*10*/ I(0x09, a0, a0, 1),                                            // case 0: a0 += 1
        /*11*/ B(4, zero, zero, A(11), A(1)), /*12*/ NOP,                     // b loop
        /*13*/ I(0x09, a0, a0, 5),                                            // case 1: a0 += 5
        /*14*/ B(4, zero, zero, A(14), A(1)), /*15*/ NOP,                     // b loop
        /*16*/ JR_RA, /*17*/ NOP,                                             // exit
        /*18*/ JR_RA, /*19*/ NOP,                                             // callee (for the call variant)
        /*20*/ A(10), /*21*/ A(13),                                           // table
    };
}
} // namespace

TEST_CASE("analysis: jump table base hoisted out of a loop resolved by constant propagation") {
    Prog p;
    p.words = hoisted_switch(0, NOP);
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK_EQ(f.jump_tables.size(), 1u);
    if (!f.jump_tables.empty()) {
        CHECK_EQ(f.jump_tables[0].table_addr, A(20));
        CHECK_EQ(f.jump_tables[0].entries, 2u);
        CHECK(f.jump_tables[0].bounded);
    }
    CHECK(f.unresolved_indirect.empty());
    CHECK(r.word_class[13] == WordClass::Code);
}

TEST_CASE("analysis: hoisted base clobbered by a call stays unresolved") {
    Prog p;
    p.words = hoisted_switch(0, Jt(3, A(18))); // jal callee: t0 unknown afterwards
    p.words[3] = NOP;                          // (delay slot of beqz; jal's slot is index 5, the sll)
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK(f.jump_tables.empty());
    CHECK_EQ(f.unresolved_indirect.size(), 1u);
}

TEST_CASE("analysis: base with different values on two paths stays unresolved") {
    Prog p;
    p.words = hoisted_switch(0, NOP);
    // Path A enters the loop with the right base, path B (loop back edge from
    // case 1) with a different one: t0 is not a constant at the addu.
    p.words[13] = I(0x0f, 0, t0, 0x0040); // case 1: lui t0, 0x40 (instead of a0 += 5)
    auto img = p.image();
    auto r = analyze_code(img, BASE);
    const auto& f = r.functions.at(BASE);
    CHECK(f.jump_tables.empty());
    CHECK_EQ(f.unresolved_indirect.size(), 1u);
}
