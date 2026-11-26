// Idle-wait loops (DEC-038).
//
// A loop of a recompiled function is "pure" when one iteration only reads
// memory and registers and computes into registers it has itself written
// earlier in the same iteration: no store, no call, no system call, no
// instruction with a side effect, and no value carried from one iteration to
// the next. Its iterations then depend only on memory and on registers the
// loop never writes, so while memory does not change two iterations are
// identical (same path, same guest cycles). Such a loop can only stop when
// something outside it changes memory or a register value it reads: an
// interrupt, another thread, a device. That is a wait (e.g. SLPS-25174 polls
// INTC_STAT for VBLANK at 0x101f50).
//
// The C backend marks the back edges of these loops with PS2_IDLE and their
// entry edges with PS2_IDLE_ENTER; the runtime (ps2_idle) then advances the
// guest clock by whole iterations up to the next event point, which the
// program cannot observe (see ps2_runtime.h).
#pragma once

#include "ir/ir.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

namespace ps2::ir {

struct IdleLoops {
    // Guest addresses of the heads of the pure loops found.
    std::set<std::uint32_t> heads;
    // Per instruction index (Jump / Branch): bit 0 = `target` is a back edge
    // to a head, bit 1 = `target2` is; bit 2 = `target` enters a head from
    // outside its loop, bit 3 = `target2` does.
    std::vector<std::uint8_t> edges;
    // Indices of head labels that follow another label from outside the loop
    // (an entry without a jump instruction).
    std::set<std::size_t> label_entries;
    // The function's entry block is a head (entered by the call itself).
    bool entry_head = false;
};

// Limit on the guest instructions of one loop (larger loops are not marked).
constexpr std::size_t kIdleLoopMaxInsns = 64;

IdleLoops find_idle_loops(const Function& f);

} // namespace ps2::ir
