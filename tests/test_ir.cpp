#include "test.hpp"

#include <algorithm>

#include "ee_asm.hpp"
#include "backends/c/c_emitter.hpp"
#include "ee/analysis.hpp"
#include "ir/idle.hpp"
#include "ir/lift.hpp"

using namespace ps2;
using namespace asmt;

namespace {

constexpr std::uint32_t BASE = 0x00100000;

struct Lifted {
    std::vector<std::uint8_t> bytes;
    ir::Function f;
};

Lifted lift_words(const std::vector<std::uint32_t>& words) {
    Lifted l;
    l.bytes = to_bytes(words);
    ee::CodeImage img(BASE, l.bytes);
    ee::AnalysisOptions opt;
    opt.scan_code_pointers = opt.scan_data_pointers = false;
    auto r = ee::analyze_code(img, BASE, opt);
    l.f = ir::lift(r.functions.at(BASE), img);
    return l;
}

std::size_t index_of(const ir::Function& f, ir::Op op, std::size_t from = 0) {
    for (std::size_t i = from; i < f.code.size(); ++i)
        if (f.code[i].op == op) return i;
    return SIZE_MAX;
}

} // namespace

TEST_CASE("ir: branch condition is computed before the delay slot") {
    // bne a0, zero, +2 ; addiu a0, zero, 0 (delay) ; jr ra ; nop ; jr ra ; nop
    auto l = lift_words({B(5, a0, 0, BASE, BASE + 16), I(9, 0, a0, 0), JR_RA, NOP, JR_RA, NOP});
    CHECK(ir::verify(l.f).empty());
    auto ne = index_of(l.f, ir::Op::Ne), add = index_of(l.f, ir::Op::Add32), br = index_of(l.f, ir::Op::Branch);
    CHECK(ne < add);
    CHECK(add < br);
    CHECK(l.f.code[br].a.kind == ir::Kind::Temp);
}

TEST_CASE("ir: likely branch puts the delay slot on the taken path only") {
    // beql a0, a1, +3 ; addiu v0, zero, 1 ; addiu v0, v0, 10 ; nop ; jr ra ; nop
    auto l = lift_words({B(0x14, a0, a1, BASE, BASE + 16), I(9, 0, v0, 1), I(9, v0, v0, 10), NOP, JR_RA, NOP});
    CHECK(ir::verify(l.f).empty());
    auto br = index_of(l.f, ir::Op::Branch);
    CHECK(br != SIZE_MAX);
    CHECK(l.f.code[br].target.synthetic);
    CHECK(l.f.code[br + 1].op == ir::Op::Label);           // synthetic taken label
    CHECK(l.f.code[br + 2].op == ir::Op::Add32);            // delay slot
    CHECK(l.f.code[br + 3].op == ir::Op::Jump);             // to the branch target
}

TEST_CASE("ir: jal sets ra, runs the delay slot, then calls") {
    auto l = lift_words({Jt(3, BASE + 16), I(9, a0, a0, 1), JR_RA, NOP, JR_RA, NOP});
    CHECK(ir::verify(l.f).empty());
    auto mov = index_of(l.f, ir::Op::Mov), add = index_of(l.f, ir::Op::Add32), call = index_of(l.f, ir::Op::Call);
    CHECK(mov < add);
    CHECK(add < call);
    CHECK_EQ(l.f.code[mov].dst.index, 31u);
    CHECK_EQ(l.f.code[mov].a.imm, std::uint64_t(BASE + 8));
    CHECK_EQ(l.f.code[call].addr, BASE + 16);
}

TEST_CASE("ir: writes to $zero are dropped, loads to $zero keep the access") {
    auto l = lift_words({I(9, a0, zero, 5), I(0x23, a0, zero, 0), JR_RA, NOP});
    CHECK(ir::verify(l.f).empty());
    CHECK(index_of(l.f, ir::Op::Add32) == SIZE_MAX);
    auto ld = index_of(l.f, ir::Op::Load);
    CHECK(ld != SIZE_MAX);
    CHECK(l.f.code[ld].dst.is_none());
}

TEST_CASE("ir: instructions outside the subset are recorded as unsupported") {
    auto l = lift_words({R(a0, a1, v0, 0, 0x08, 0x1c) /* paddw */, JR_RA, NOP});
    CHECK(ir::verify(l.f).empty());
    CHECK_EQ(l.f.unsupported.size(), 1u);
    CHECK_EQ(l.f.unsupported[0], BASE);
}

TEST_CASE("ir: verifier rejects implicit fallthrough and undefined labels") {
    ir::Function f;
    ir::Inst lab;
    lab.op = ir::Op::Label;
    lab.target = {false, BASE};
    ir::Inst mov;
    mov.op = ir::Op::Mov;
    mov.dst = ir::Value::gpr(2);
    mov.a = ir::Value::imm64(1);
    ir::Inst lab2 = lab;
    lab2.target = {false, BASE + 4};
    ir::Inst j;
    j.op = ir::Op::Jump;
    j.target = {false, BASE + 8};
    f.code = {lab, mov, lab2, j};
    auto errs = ir::verify(f);
    bool fallthrough = false, undefined = false;
    for (const auto& e : errs) {
        if (e.find("implicit fallthrough") != std::string::npos) fallthrough = true;
        if (e.find("undefined label") != std::string::npos) undefined = true;
    }
    CHECK(fallthrough);
    CHECK(undefined);
}

TEST_CASE("ir: entry block comes first when a tail jump reaches code below the entry") {
    // BASE: a 3-instruction stub that is not a function of its own (no jal targets it):
    //   addiu v1, zero, 0x24 ; syscall ; jr ra ; nop
    // BASE+16 (entry): addiu v0, zero, 1 ; j BASE ; nop
    // SLPS-25174's CRI threads end this way (j to the ExitDeleteThread stub): the stub
    // was lifted first, so the generated function started by ending the thread.
    const std::vector<std::uint32_t> words = {I(9, zero, v1, 0x24), 0x0000000cu, JR_RA, NOP,
                                              I(9, zero, v0, 1), Jt(2, BASE), NOP};
    auto bytes = to_bytes(words);
    ee::CodeImage img(BASE, bytes);
    ee::AnalysisOptions opt;
    opt.scan_code_pointers = opt.scan_data_pointers = false;
    auto r = ee::analyze_code(img, BASE + 16, opt);
    const auto& fn = r.functions.at(BASE + 16);
    bool has_stub = false;
    for (const auto& b : fn.blocks) has_stub |= b.start == BASE;
    CHECK(has_stub); // the stub is a block of the entry function, below its entry
    auto f = ir::lift(fn, img);
    CHECK(ir::verify(f).empty());
    CHECK(!f.code.empty());
    if (f.code.empty()) return;
    CHECK(f.code.front().op == ir::Op::Label);
    CHECK(!f.code.front().target.synthetic);
    CHECK_EQ(f.code.front().target.id, BASE + 16);
    std::vector<ir::Function> v{f};
    auto c = backend::emit_c(v);
    auto first = c.find("PS2_BLOCK(c, ");
    CHECK(first != std::string::npos);
    if (first == std::string::npos) return;
    CHECK(c.compare(first, 25, "PS2_BLOCK(c, 0x00100010u,") == 0);
    // the verifier rejects a function that does not start with its entry
    ir::Function g = f;
    std::rotate(g.code.begin(), std::find_if(g.code.begin() + 1, g.code.end(), [](const ir::Inst& i) {
        return i.op == ir::Op::Label && !i.target.synthetic; }), g.code.end());
    bool entry_err = false;
    for (const auto& e : ir::verify(g)) entry_err |= e.find("entry label") != std::string::npos;
    CHECK(entry_err);
}

TEST_CASE("c backend: emits module table and guest address comments") {
    auto l = lift_words({R(a0, a1, v0, 0, 0x21), JR_RA, NOP});
    std::vector<ir::Function> v{l.f};
    auto c = backend::emit_c(v);
    CHECK(c.find("void f_00100000(Ps2Ctx* c)") != std::string::npos);
    CHECK(c.find("/* 00100000  addu") != std::string::npos);
    CHECK(c.find("{0x00100000u, f_00100000}") != std::string::npos);
    CHECK(c.find("ps2_module_function_count = 1") != std::string::npos);
}

namespace {
// Loop body at BASE+8 .. BASE+32 (back edge `beq v0, zero, BASE+8`), exit at
// BASE+36; `body` replaces the instruction at BASE+24.
std::vector<std::uint32_t> poll_loop(std::uint32_t body) {
    return {I(0x0f, 0, v1, 0x1000),                 // lui v1, 0x1000
            I(0x0d, v1, v1, 0xf000),                // ori v1, v1, 0xf000 (INTC_STAT)
            I(0x23, v1, v0, 0),                     // loop: lw v0, 0(v1)
            I(0x0c, v0, v0, 4),                     // andi v0, v0, 4
            B(5, v0, 0, BASE + 16, BASE + 36),      // bne v0, zero, out
            NOP,
            body,
            B(4, v0, 0, BASE + 28, BASE + 8),       // beq v0, zero, loop
            NOP,
            JR_RA, NOP};
}
} // namespace

TEST_CASE("ir: idle loop = pure loop, marked at its back and entry edges (DEC-039)") {
    // SLPS-25174's VBLANK wait (0x101f50): INTC_STAT bit, then a flag on the stack
    auto l = lift_words(poll_loop(I(0x23, sp, v0, 0)));  // lw v0, 0(sp)
    CHECK(ir::verify(l.f).empty());
    auto idle = ir::find_idle_loops(l.f);
    CHECK(idle.heads == std::set<std::uint32_t>{BASE + 8});
    std::vector<ir::Function> v{l.f};
    auto c = backend::emit_c(v);
    CHECK(c.find("{ PS2_IDLE(c, 0x00100008u); goto L_00100008; }") != std::string::npos);
    CHECK(c.find("PS2_IDLE_ENTER(c)") != std::string::npos);
    std::size_t marks = 0;
    for (std::size_t p = 0; (p = c.find("PS2_IDLE(c,", p)) != std::string::npos; ++p) ++marks;
    CHECK_EQ(marks, 1u);
}

TEST_CASE("ir: loops with a side effect or a carried value are not idle loops") {
    const std::vector<std::pair<const char*, std::uint32_t>> bodies = {
        {"counter carried between iterations", I(9, a0, a0, 1)},            // addiu a0, a0, 1
        {"store", I(0x2b, sp, a0, 0)},                                     // sw a0, 0(sp)
        {"base register written after its use", I(9, v1, v1, 0)},          // addiu v1, v1, 0 (lw v0, 0(v1) reads it first)
        {"system call", 0x0000000cu},                                      // syscall
        {"multiply (LO/HI)", R(a0, a1, 0, 0, 0x18)},                       // mult a0, a1
    };
    for (const auto& [what, body] : bodies) {
        auto l = lift_words(poll_loop(body));
        CHECK(ir::verify(l.f).empty());
        auto idle = ir::find_idle_loops(l.f);
        if (!idle.heads.empty()) std::printf("  wrongly idle: %s\n", what);
        CHECK(idle.heads.empty());
    }
    // a call in the loop (the callee may write memory)
    {
        auto l = lift_words({Jt(3, BASE + 28), NOP,                           // loop: jal f
                             I(0x23, sp, v0, 0), B(4, v0, 0, BASE + 12, BASE), NOP, // lw v0, 0(sp) ; beq v0, zero, loop
                             JR_RA, NOP,
                             JR_RA, NOP});                                     // f
        CHECK(ir::verify(l.f).empty());
        CHECK(ir::find_idle_loops(l.f).heads.empty());
    }
    // movn keeps its destination when the condition is false: the destination is read
    {
        auto l = lift_words(poll_loop(R(a0, v0, t0, 0, 0x0b)));             // movn t0, a0, v0
        CHECK(ir::verify(l.f).empty());
        CHECK(ir::find_idle_loops(l.f).heads.empty());
    }
    // two entries into the loop (no single head)
    {
        auto l = lift_words({B(4, a0, 0, BASE, BASE + 16), NOP,                // beq a0, zero, mid
                             I(0x23, sp, v0, 0), NOP,                           // head: lw v0, 0(sp)
                             I(0x23, sp, v1, 4), B(4, v1, 0, BASE + 20, BASE + 8), NOP, // mid: lw v1, 4(sp) ; beq v1, zero, head
                             JR_RA, NOP});
        CHECK(ir::verify(l.f).empty());
        CHECK(ir::find_idle_loops(l.f).heads.empty());
    }
    // an inner cycle that does not go through the head
    {
        auto l = lift_words({I(9, 0, a0, 1), NOP,                               // addiu a0, zero, 1
                             I(0x23, sp, v0, 0), NOP,                           // head: lw v0, 0(sp)
                             I(0x23, sp, v1, 4), B(5, v1, 0, BASE + 20, BASE + 16), NOP, // inner: lw v1, 4(sp) ; bne v1, zero, inner
                             B(4, v0, 0, BASE + 28, BASE + 8), NOP,             // beq v0, zero, head
                             JR_RA, NOP});
        CHECK(ir::verify(l.f).empty());
        CHECK(ir::find_idle_loops(l.f).heads.empty());
    }
    // a value written in the loop and read only after being written is not carried
    auto l = lift_words(poll_loop(I(9, 0, a0, 7)));                         // addiu a0, zero, 7
    CHECK_EQ(ir::find_idle_loops(l.f).heads.size(), 1u);
}
