#include "runtime/ps2_runtime.h"

#include <stdio.h>
#include <stdlib.h>

const char* ps2_fault_name(int kind) {
    switch (kind) {
    case PS2_FAULT_ADDRESS: return "address";
    case PS2_FAULT_ALIGN: return "alignment";
    case PS2_FAULT_OVERFLOW: return "overflow";
    case PS2_FAULT_TRAP: return "trap";
    case PS2_FAULT_BREAK: return "break";
    case PS2_FAULT_SYSCALL: return "syscall";
    case PS2_FAULT_UNSUPPORTED: return "unsupported";
    case PS2_FAULT_CALL: return "call";
    case PS2_FAULT_JUMP: return "jump";
    case PS2_FAULT_BUDGET: return "budget";
    case PS2_FAULT_EXIT: return "exit";
    case PS2_FAULT_DEPTH: return "call depth";
    case PS2_FAULT_DEADLOCK: return "deadlock";
    case PS2_FAULT_IOP: return "iop";
    case PS2_FAULT_STOP: return "stop";
    default: return "unknown";
    }
}

void ps2_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) {
    if (c->fault) c->fault(c, kind, pc, addr);
    fprintf(stderr, "ps2 runtime: unhandled %s fault at pc=%08x addr=%08x\n", ps2_fault_name(kind), (unsigned)pc,
            (unsigned)addr);
    abort();
}

void ps2_call(Ps2Ctx* c, uint32_t addr, uint32_t pc) {
    size_t lo = 0, hi = c->func_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (c->funcs[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    if (lo < c->func_count && c->funcs[lo].addr == addr) {
        ps2_enter(c, pc);
        c->funcs[lo].fn(c);
        ps2_leave(c);
        return;
    }
    ps2_fault(c, PS2_FAULT_CALL, pc, addr);
}

void ps2_tick(Ps2Ctx* c, uint32_t pc) {
    ++c->idle_seq; /* an event point: memory and devices may change */
    if (c->tick) c->tick(c, pc);
    else c->deadline = UINT64_MAX;
}

void ps2_idle(Ps2Ctx* c, uint32_t head) {
    if (head && c->idle_head == head && c->idle_mark == c->idle_seq && c->deadline != UINT64_MAX &&
        c->deadline > c->clock && c->clock > c->idle_clock) {
        uint64_t period = c->clock - c->idle_clock;      /* cycles of one iteration */
        uint64_t n = (c->deadline - c->clock - 1) / period; /* iterations ending before the deadline */
        c->clock += n * period;
        c->idle_skipped += n * period;
    }
    c->idle_head = head;
    c->idle_clock = c->clock;
    c->idle_mark = c->idle_seq;
}

void ps2_syscall(Ps2Ctx* c, uint32_t pc, uint32_t code) {
    if (!c->syscall) ps2_fault(c, PS2_FAULT_SYSCALL, pc, code);
    c->syscall(c, pc, code);
}
