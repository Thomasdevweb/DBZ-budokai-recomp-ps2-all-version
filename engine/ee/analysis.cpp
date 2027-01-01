// FR : Analyse statique de l'exécutable : découverte des fonctions, branches et appels.
#include "ee/analysis.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <cstdio>
#include <deque>
#include <set>
#include <variant>

namespace ps2::ee {
namespace {

constexpr std::uint32_t kRa = 31;
constexpr int kJumpTableBackScan = 12;
constexpr std::uint32_t kMaxJumpTableEntries = 1024;

// Register written by an instruction, or -1 if none / not a simple GPR write.
// Returns -2 for instructions we refuse to scan across (control transfers).
int written_gpr(const Instruction& ins) {
    if (!ins.valid() || ins.has_delay_slot()) return -2;
    const OpInfo& info = ins.info();
    if (info.flags & (flag::ST | flag::FP | flag::VU)) {
        // FP/VU moves into GPRs:
        if (ins.op == Op::MFC1 || ins.op == Op::CFC1 || ins.op == Op::QMFC2 || ins.op == Op::CFC2)
            return static_cast<int>(f_rt(ins.word));
        return -1;
    }
    switch (info.fmt) {
    case Fmt::RtRsImm: case Fmt::RtRsUimm: case Fmt::RtImm: return static_cast<int>(f_rt(ins.word));
    case Fmt::RtMem: return (info.flags & flag::LD) ? static_cast<int>(f_rt(ins.word)) : -1;
    case Fmt::RtC0: return ins.op == Op::MFC0 ? static_cast<int>(f_rt(ins.word)) : -1;
    case Fmt::RdRtSa: case Fmt::RdRtRs: case Fmt::Rd: case Fmt::RdRs: case Fmt::RdRsRt: case Fmt::RdRt:
    case Fmt::Pmfhl:
        return static_cast<int>(f_rd(ins.word));
    default: return -1;
    }
}

// Multiply(-add) instructions write HI/LO; their rd is an optional extra
// destination, so rd = $zero is the ordinary two-operand form.
bool rd_is_optional(Op op) {
    switch (op) {
    case Op::MULT: case Op::MULTU: case Op::MULT1: case Op::MULTU1:
    case Op::MADD: case Op::MADDU: case Op::MADD1: case Op::MADDU1:
    case Op::PMADDW: case Op::PMSUBW: case Op::PMULTW: case Op::PMADDH: case Op::PHMADH:
    case Op::PMSUBH: case Op::PHMSBH: case Op::PMULTH: case Op::PMADDUW: case Op::PMULTUW:
        return true;
    default: return false;
    }
}

// ---- constant propagation (lui / addiu / daddiu / ori chains) -------------
// Lattice per register: Undef (no path yet) > Const(v) > Unknown.
struct RegVal {
    enum K : std::uint8_t { Undef, Const, Unknown } k = Undef;
    std::uint32_t v = 0;
    bool operator==(const RegVal& o) const { return k == o.k && (k != Const || v == o.v); }
};
using RegState = std::array<RegVal, 32>;

RegVal meet(RegVal a, RegVal b) {
    if (a.k == RegVal::Undef) return b;
    if (b.k == RegVal::Undef) return a;
    if (a.k == RegVal::Const && b.k == RegVal::Const && a.v == b.v) return a;
    return {RegVal::Unknown, 0};
}

void transfer(RegState& s, const Instruction& ins) {
    // Calls and syscalls may change any register (conservative: no ABI assumption).
    if (ins.has(flag::LN) || ins.has(flag::SY)) {
        for (auto& r : s) r = {RegVal::Unknown, 0};
        s[0] = {RegVal::Const, 0};
        return;
    }
    int w = written_gpr(ins);
    if (w <= 0) return;
    RegVal out{RegVal::Unknown, 0};
    if (ins.op == Op::LUI) out = {RegVal::Const, f_uimm(ins.word) << 16};
    else if (ins.op == Op::ADDIU || ins.op == Op::DADDIU || ins.op == Op::ORI) {
        RegVal src = s[f_rs(ins.word)];
        if (src.k == RegVal::Const)
            out = {RegVal::Const, ins.op == Op::ORI ? (src.v | f_uimm(ins.word)) : src.v + static_cast<std::uint32_t>(f_simm(ins.word))};
        else if (src.k == RegVal::Undef) out = {RegVal::Undef, 0};
    }
    s[static_cast<std::size_t>(w)] = out;
}

// Applies the instructions of [start, end) in execution order: a delay slot
// runs before its control transfer; a likely branch's slot only on the taken
// path, so its effect is met with the untaken state. Stops before `stop`.
// Returns false if `stop` is a delay slot (no well-defined program point).
template <class Fetch>
bool walk(RegState& st, std::uint32_t start, std::uint32_t end, std::uint32_t stop, const Fetch& fetch) {
    for (std::uint32_t a = start; a < end;) {
        if (a == stop) return true;
        auto ins = fetch(a);
        if (!ins) { for (auto& r : st) r = {RegVal::Unknown, 0}; return a < stop ? false : true; }
        if (!ins->has_delay_slot()) { transfer(st, *ins); a += 4; continue; }
        if (stop == a + 4) return false;
        if (auto ds = fetch(a + 4)) {
            RegState taken = st;
            transfer(taken, *ds);
            if (ins->has(flag::LK))
                for (std::size_t r = 0; r < 32; ++r) st[r] = meet(st[r], taken[r]);
            else
                st = taken;
        }
        transfer(st, *ins);
        a += 8;
    }
    return stop >= end;
}

struct Term {
    BlockEnd kind;
    std::vector<std::uint32_t> succ;
};

class Builder {
public:
    Builder(const CodeImage& img, const std::set<std::uint32_t>& known, const AnalysisOptions& opt)
        : img_(img), known_(known), opt_(opt) {}

    std::variant<Function, std::string> build(std::uint32_t entry, Origin origin);

private:
    std::optional<Instruction> fetch(std::uint32_t a) const {
        auto w = img_.word(a);
        if (!w) return std::nullopt;
        return decode_at(a, *w);
    }
    // Scans backwards from `from` (exclusive) for the instruction writing reg.
    std::optional<Instruction> find_def(std::uint32_t from, unsigned reg, int max_back, bool allow_cti) const;
    // Value of reg just before `from` if built from lui (+ addiu/daddiu/ori).
    std::optional<std::uint32_t> resolve_constant(std::uint32_t from, unsigned reg, int depth) const;
    // base(at, reg): value of reg just before `at`, if known.
    using BaseFn = std::function<std::optional<std::uint32_t>(std::uint32_t, unsigned)>;
    std::optional<JumpTable> resolve_jump_table(std::uint32_t jr_addr, std::vector<std::uint32_t>& targets,
                                                const BaseFn& base_of, bool require_bound) const;
    void collect_constants(Function& f) const;
    std::variant<Function, std::string> build_impl(std::uint32_t entry, Origin origin, const std::set<std::uint32_t>& rejected,
                                                   std::vector<std::uint32_t>& newly_rejected);
    // Constant state at the start of each block of f (empty if no fixpoint).
    std::map<std::uint32_t, RegState> propagate_constants(const Function& f) const;
    std::optional<std::uint32_t> constant_at(const Function& f, const std::map<std::uint32_t, RegState>& in,
                                             std::uint32_t at, unsigned reg) const;

    const CodeImage& img_;
    const std::set<std::uint32_t>& known_;
    const AnalysisOptions& opt_;
};

std::optional<Instruction> Builder::find_def(std::uint32_t from, unsigned reg, int max_back, bool allow_cti) const {
    for (int k = 1; k <= max_back; ++k) {
        std::uint32_t a = from - 4u * static_cast<std::uint32_t>(k);
        auto ins = fetch(a);
        if (!ins || !ins->valid()) return std::nullopt;
        if (ins->has_delay_slot()) {
            // Crossing the conditional branch that guards a switch is expected
            // (bound check); any other control transfer stops the scan.
            if (allow_cti && ins->has(flag::BR) && !ins->has(flag::LN)) continue;
            return std::nullopt;
        }
        int w = written_gpr(*ins);
        if (w == static_cast<int>(reg)) return ins;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> Builder::resolve_constant(std::uint32_t from, unsigned reg, int depth) const {
    if (depth < 0) return std::nullopt;
    auto d = find_def(from, reg, kJumpTableBackScan, true);
    if (!d) return std::nullopt;
    if (d->op == Op::LUI) return f_uimm(d->word) << 16;
    if (d->op == Op::ADDIU || d->op == Op::DADDIU || d->op == Op::ORI) {
        auto hi = resolve_constant(d->addr, f_rs(d->word), depth - 1);
        if (!hi) return std::nullopt;
        return d->op == Op::ORI ? (*hi | f_uimm(d->word)) : *hi + static_cast<std::uint32_t>(f_simm(d->word));
    }
    return std::nullopt;
}

std::optional<JumpTable> Builder::resolve_jump_table(std::uint32_t jr_addr, std::vector<std::uint32_t>& targets,
                                                     const BaseFn& base_of, bool require_bound) const {
    auto jr = fetch(jr_addr);
    unsigned rx = f_rs(jr->word);
    auto lw = find_def(jr_addr, rx, kJumpTableBackScan, false);
    if (!lw || lw->op != Op::LW) return std::nullopt;
    unsigned rb = f_rs(lw->word);
    std::int32_t lo = f_simm(lw->word);
    auto add = find_def(lw->addr, rb, kJumpTableBackScan, false);
    if (!add || (add->op != Op::ADDU && add->op != Op::DADDU)) return std::nullopt;
    unsigned ra = f_rs(add->word), rc = f_rt(add->word);
    std::optional<std::uint32_t> base;
    unsigned index_reg = 0;
    for (auto [base_reg, idx] : {std::pair{ra, rc}, std::pair{rc, ra}}) {
        if ((base = base_of(add->addr, base_reg))) { index_reg = idx; break; }
    }
    if (!base) return std::nullopt;
    std::uint32_t table = *base + static_cast<std::uint32_t>(lo);

    // Bound: sll idx, i, 2 preceded by sltiu t, i, N (guarding branch crossed).
    std::uint32_t bound = 0;
    bool bounded = false;
    if (auto sll = find_def(add->addr, index_reg, kJumpTableBackScan, true); sll && sll->op == Op::SLL && f_sa(sll->word) == 2) {
        unsigned i = f_rt(sll->word);
        for (int k = 1; k <= kJumpTableBackScan; ++k) {
            auto c = fetch(sll->addr - 4u * static_cast<std::uint32_t>(k));
            if (!c || !c->valid()) break;
            if (c->op == Op::SLTIU && f_rs(c->word) == i) {
                bound = f_uimm(c->word);
                bounded = bound > 0 && bound <= kMaxJumpTableEntries;
                break;
            }
            if (written_gpr(*c) == static_cast<int>(i)) break;
        }
    }
    if (require_bound && !bounded) return std::nullopt;
    std::uint32_t limit = bounded ? bound : kMaxJumpTableEntries;
    std::uint32_t n = 0;
    for (; n < limit; ++n) {
        auto e = img_.word(table + 4 * n);
        if (!e) break;
        auto t = fetch(*e);
        if (!t || !t->valid()) break;
        targets.push_back(*e);
    }
    if (n == 0 || (bounded && n != bound)) {
        targets.clear();
        return std::nullopt;
    }
    return JumpTable{jr_addr, table, n, bounded};
}

void Builder::collect_constants(Function& f) const {
    std::set<std::uint32_t> out;
    for (const auto& b : f.blocks) {
        for (std::uint32_t a = b.start; a < b.end; a += 4) {
            auto ins = fetch(a);
            if (!ins || ins->op != Op::LUI) continue;
            unsigned r = f_rt(ins->word);
            std::uint32_t hi = f_uimm(ins->word) << 16;
            for (std::uint32_t k = a + 4; k < b.end && k < a + 4 * 9; k += 4) {
                auto n = fetch(k);
                if (!n || !n->valid()) break;
                std::optional<std::uint32_t> v;
                if ((n->op == Op::ADDIU || n->op == Op::DADDIU) && f_rs(n->word) == r) v = hi + static_cast<std::uint32_t>(f_simm(n->word));
                else if (n->op == Op::ORI && f_rs(n->word) == r) v = hi | f_uimm(n->word);
                else if (n->info().fmt == Fmt::RtMem && f_rs(n->word) == r) v = hi + static_cast<std::uint32_t>(f_simm(n->word));
                if (v && *v >= img_.base() && *v < img_.end()) out.insert(*v);
                if (written_gpr(*n) == static_cast<int>(r) || n->has_delay_slot()) break;
            }
        }
    }
    // Same candidates from constant propagation over the CFG, in execution
    // order (delay slots first): finds lui/addiu pairs any distance apart,
    // e.g. clang -O3 scheduling 9 instructions between them.
    const auto values = propagate_constants(f);
    for (const auto& b : f.blocks) {
        RegState st;
        auto it = values.find(b.start);
        if (it != values.end()) st = it->second;
        else { for (auto& r : st) r = {RegVal::Unknown, 0}; st[0] = {RegVal::Const, 0}; }
        auto visit = [&](const Instruction& n) {
            if (!n.valid()) return;
            const RegVal base = st[f_rs(n.word)];
            if (base.k != RegVal::Const) return;
            std::optional<std::uint32_t> v;
            if (n.op == Op::ADDIU || n.op == Op::DADDIU || n.info().fmt == Fmt::RtMem) v = base.v + static_cast<std::uint32_t>(f_simm(n.word));
            else if (n.op == Op::ORI) v = base.v | f_uimm(n.word);
            if (v && *v >= img_.base() && *v < img_.end()) out.insert(*v);
        };
        for (std::uint32_t a = b.start; a < b.end;) {
            auto ins = fetch(a);
            if (!ins) break;
            if (!ins->has_delay_slot()) { visit(*ins); transfer(st, *ins); a += 4; continue; }
            if (auto ds = fetch(a + 4)) {
                visit(*ds);
                RegState taken = st;
                transfer(taken, *ds);
                if (ins->has(flag::LK))
                    for (std::size_t r = 0; r < 32; ++r) st[r] = meet(st[r], taken[r]);
                else
                    st = taken;
            }
            transfer(st, *ins);
            a += 8;
        }
    }
    f.constants.assign(out.begin(), out.end());
}

// Base value a resolved jump table relies on: `reg` holds `value` before `at`.
struct BaseFact {
    std::uint32_t jr, at;
    unsigned reg;
    std::uint32_t value;
    bool from_flow; // found by propagation (else by the linear back-scan)
};

// Every table base is re-checked by constant propagation on the final CFG.
// A table whose base is contradicted (another path reaches the addu with a
// different or unknown value) is dropped and its jr left unresolved; the
// function is then rebuilt. The set of dropped jr only grows: this terminates.
std::variant<Function, std::string> Builder::build(std::uint32_t entry, Origin origin) {
    std::set<std::uint32_t> rejected;
    while (true) {
        std::vector<std::uint32_t> newly;
        auto r = build_impl(entry, origin, rejected, newly);
        if (newly.empty()) return r;
        rejected.insert(newly.begin(), newly.end());
    }
}

std::variant<Function, std::string> Builder::build_impl(std::uint32_t entry, Origin origin,
                                                        const std::set<std::uint32_t>& rejected,
                                                        std::vector<std::uint32_t>& newly_rejected) {
    auto hexs = [](std::uint32_t v) {
        char b[16];
        std::snprintf(b, sizeof b, "0x%08x", v);
        return std::string(b);
    };
    Function f;
    f.entry = entry;
    f.origin = origin;
    const bool pointer_origin = origin == Origin::CodePointer || origin == Origin::DataPointer;
    std::set<std::uint32_t> leaders{entry}, visited, calls, tails;
    std::map<std::uint32_t, Term> terms; // keyed by the control-transfer address
    std::deque<std::uint32_t> work{entry};
    std::vector<BaseFact> facts; // base values the resolved tables rely on
    std::vector<BaseFact> pending;
    auto record = [&pending](std::uint32_t jr, bool from_flow) {
        return [&pending, jr, from_flow](std::uint32_t at, unsigned reg, std::optional<std::uint32_t> v) {
            if (v) pending.push_back({jr, at, reg, *v, from_flow});
            return v;
        };
    };

  discover:
    while (!work.empty()) {
        std::uint32_t a = work.front();
        work.pop_front();
        while (true) {
            if (visited.count(a)) { leaders.insert(a); break; }
            if (visited.size() > opt_.max_function_instructions) return "function too large";
            auto ins = fetch(a);
            if (!ins) return "control flow leaves the image at " + hexs(a);
            if (!ins->valid()) return "reserved encoding reached at " + hexs(a);
            // Pointer-derived candidates are only hypotheses: compiled code
            // never writes $zero except through the canonical nop (word 0), so
            // such writes indicate data that happens to decode.
            if (pointer_origin && ins->word != 0 && written_gpr(*ins) == 0 && !rd_is_optional(ins->op))
                return "writes $zero at " + hexs(a) + " (data heuristic)";
            visited.insert(a);
            if (ins->has(flag::EX)) { terms[a] = {BlockEnd::Stop, {}}; break; }
            if (!ins->has_delay_slot()) { a += 4; continue; }

            auto ds = fetch(a + 4);
            if (!ds) return "delay slot outside the image at " + hexs(a + 4);
            if (!ds->valid()) return "reserved encoding in delay slot at " + hexs(a + 4);
            if (ds->has_delay_slot()) return "control transfer in delay slot at " + hexs(a + 4);
            visited.insert(a + 4);
            const std::uint32_t w = ins->word, next = a + 8;

            auto add_succ = [&](Term t) {
                for (auto s : t.succ) { leaders.insert(s); work.push_back(s); }
                terms[a] = std::move(t);
            };

            if (ins->has(flag::LN)) { // calls: jal, jalr, bal/bgezal/bltzal
                if (ins->op == Op::JALR) ++f.indirect_calls;
                else calls.insert(ins->op == Op::JAL ? jump_target(a, w) : branch_target(a, w));
                // Conditional calls (bltzal/bgezal) also continue at next.
                a = next;
                continue;
            }
            if (ins->has(flag::BR)) {
                std::uint32_t t = branch_target(a, w);
                bool always = ((ins->op == Op::BEQ || ins->op == Op::BEQL) && f_rs(w) == f_rt(w)) ||
                              ((ins->op == Op::BGEZ || ins->op == Op::BGEZL || ins->op == Op::BLEZ || ins->op == Op::BLEZL) && f_rs(w) == 0);
                bool never = ((ins->op == Op::BNE || ins->op == Op::BNEL) && f_rs(w) == f_rt(w)) ||
                             ((ins->op == Op::BLTZ || ins->op == Op::BLTZL || ins->op == Op::BGTZ || ins->op == Op::BGTZL) && f_rs(w) == 0);
                if (always) add_succ({BlockEnd::Jump, {t}});
                else if (never) add_succ({BlockEnd::Branch, {next}});
                else if (t == next) add_succ({BlockEnd::Branch, {next}});
                else add_succ({BlockEnd::Branch, {t, next}});
                break;
            }
            if (ins->op == Op::J) {
                std::uint32_t t = jump_target(a, w);
                if (t != entry && known_.count(t)) { tails.insert(t); terms[a] = {BlockEnd::TailCall, {}}; }
                else add_succ({BlockEnd::Jump, {t}});
                break;
            }
            // jr
            if (pointer_origin && f_rs(w) == 0) return "jr $zero at " + hexs(a) + " (data heuristic)";
            if (f_rs(w) == kRa) { terms[a] = {BlockEnd::Return, {}}; break; }
            std::vector<std::uint32_t> targets;
            pending.clear();
            auto rec = record(a, false);
            const BaseFn linear_base = [&](std::uint32_t at, unsigned reg) { return rec(at, reg, resolve_constant(at, reg, 2)); };
            std::optional<JumpTable> jt;
            if (!rejected.count(a)) jt = resolve_jump_table(a, targets, linear_base, false);
            if (jt) {
                facts.insert(facts.end(), pending.begin(), pending.end());
                f.jump_tables.push_back(*jt);
                std::sort(targets.begin(), targets.end());
                targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
                add_succ({BlockEnd::JumpTable, targets});
            } else {
                f.unresolved_indirect.push_back(a);
                terms[a] = {BlockEnd::IndirectJump, {}};
            }
            break;
        }
    }

    // Form basic blocks from leaders over the visited instruction set.
    f.blocks.clear();
    for (std::uint32_t leader : leaders) {
        if (!visited.count(leader)) continue;
        BasicBlock b;
        b.start = leader;
        std::uint32_t a = leader;
        while (true) {
            if (a != leader && leaders.count(a)) { b.end = a; b.kind = BlockEnd::Fallthrough; b.successors = {a}; break; }
            if (!visited.count(a)) { b.end = a; b.kind = BlockEnd::Fallthrough; break; } // unreachable in practice
            if (auto it = terms.find(a); it != terms.end()) {
                b.kind = it->second.kind;
                b.successors = it->second.succ;
                b.end = a + (b.kind == BlockEnd::Stop ? 4u : 8u);
                break;
            }
            auto ins = fetch(a);
            a += (ins && ins->has_delay_slot()) ? 8u : 4u; // calls keep the block going
        }
        f.blocks.push_back(std::move(b));
    }
    // Second chance for unresolved jr: table base computed by constant
    // propagation over the CFG found so far (e.g. lui hoisted out of a loop).
    // Only bounded tables are accepted; on success, discovery resumes.
    if (!f.unresolved_indirect.empty()) {
        auto values = propagate_constants(f);
        bool progress = false;
        std::vector<std::uint32_t> still;
        for (std::uint32_t jr : f.unresolved_indirect) {
            pending.clear();
            auto rec = record(jr, true);
            const BaseFn flow_base = [&](std::uint32_t at, unsigned reg) { return rec(at, reg, constant_at(f, values, at, reg)); };
            std::vector<std::uint32_t> targets;
            std::optional<JumpTable> jt;
            if (!rejected.count(jr)) jt = resolve_jump_table(jr, targets, flow_base, true);
            if (jt) {
                facts.insert(facts.end(), pending.begin(), pending.end());
                f.jump_tables.push_back(*jt);
                std::sort(targets.begin(), targets.end());
                targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
                for (auto s : targets) { leaders.insert(s); work.push_back(s); }
                terms[jr] = {BlockEnd::JumpTable, targets};
                progress = true;
            } else {
                still.push_back(jr);
            }
        }
        f.unresolved_indirect = still;
        if (progress) goto discover;
    }
    // Verification on the final CFG. With an unresolved jr left, the CFG
    // misses edges of unknown target: propagation proves nothing, so flow
    // facts are dropped, and linear facts are kept as before (heuristic,
    // ISSUE-020). Otherwise every fact must hold on the final CFG.
    if (!facts.empty()) {
        const bool complete = f.unresolved_indirect.empty();
        std::map<std::uint32_t, RegState> final_values;
        if (complete) final_values = propagate_constants(f);
        std::set<std::uint32_t> bad;
        for (const auto& q : facts) {
            if (!complete) {
                if (q.from_flow) bad.insert(q.jr);
                continue;
            }
            auto v = constant_at(f, final_values, q.at, q.reg);
            if (!v || *v != q.value) bad.insert(q.jr);
        }
        if (!bad.empty()) {
            newly_rejected.assign(bad.begin(), bad.end());
            return std::string("rebuild");
        }
    }
    f.calls.assign(calls.begin(), calls.end());
    f.tail_calls.assign(tails.begin(), tails.end());
    collect_constants(f);
    return f;
}


std::map<std::uint32_t, RegState> Builder::propagate_constants(const Function& f) const {
    std::map<std::uint32_t, RegState> in;
    std::map<std::uint32_t, const BasicBlock*> by_start;
    for (const auto& b : f.blocks) by_start[b.start] = &b;
    RegState entry_state;
    for (auto& r : entry_state) r = {RegVal::Unknown, 0};
    entry_state[0] = {RegVal::Const, 0};
    in[f.entry] = entry_state;
    auto fetch_fn = [this](std::uint32_t a) { return fetch(a); };
    std::deque<std::uint32_t> work{f.entry};
    // The lattice has height 2 per register: the worklist terminates; the
    // cap only guards against pathological sizes (no answer rather than a wrong one).
    const std::size_t cap = 64 * (f.blocks.size() + 1) * 32;
    std::size_t steps = 0;
    while (!work.empty()) {
        if (++steps > cap) return {};
        std::uint32_t s = work.front();
        work.pop_front();
        auto it = by_start.find(s);
        if (it == by_start.end()) continue;
        RegState st = in[s];
        walk(st, s, it->second->end, it->second->end, fetch_fn);
        for (auto succ : it->second->successors) {
            RegState& dst = in[succ];
            bool changed = false;
            for (std::size_t r = 0; r < 32; ++r) {
                RegVal m = meet(dst[r], st[r]);
                if (!(m == dst[r])) { dst[r] = m; changed = true; }
            }
            if (changed) work.push_back(succ);
        }
    }
    return in;
}

std::optional<std::uint32_t> Builder::constant_at(const Function& f, const std::map<std::uint32_t, RegState>& in,
                                                  std::uint32_t at, unsigned reg) const {
    if (reg >= 32) return std::nullopt;
    for (const auto& b : f.blocks) {
        if (at < b.start || at >= b.end) continue;
        auto it = in.find(b.start);
        if (it == in.end()) return std::nullopt;
        RegState st = it->second;
        if (!walk(st, b.start, b.end, at, [this](std::uint32_t a) { return fetch(a); })) return std::nullopt;
        if (st[reg].k == RegVal::Const) return st[reg].v;
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::uint32_t> CodeImage::word(std::uint32_t addr) const {
    if (!contains_word(addr)) return std::nullopt;
    const std::uint8_t* p = bytes_.data() + (addr - base_);
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

const char* origin_name(Origin o) {
    switch (o) {
    case Origin::Entry: return "entry";
    case Origin::Call: return "call";
    case Origin::TailCall: return "tail-call";
    case Origin::CodePointer: return "code-pointer";
    case Origin::DataPointer: return "data-pointer";
    }
    return "?";
}

const char* block_end_name(BlockEnd e) {
    switch (e) {
    case BlockEnd::Fallthrough: return "fallthrough";
    case BlockEnd::Branch: return "branch";
    case BlockEnd::Jump: return "jump";
    case BlockEnd::TailCall: return "tail-call";
    case BlockEnd::Return: return "return";
    case BlockEnd::JumpTable: return "jump-table";
    case BlockEnd::IndirectJump: return "indirect-jump";
    case BlockEnd::Stop: return "stop";
    }
    return "?";
}

std::size_t Function::instruction_count() const {
    std::size_t n = 0;
    for (const auto& b : blocks) n += (b.end - b.start) / 4;
    return n;
}

std::size_t AnalysisResult::count(WordClass c) const {
    return static_cast<std::size_t>(std::count(word_class.begin(), word_class.end(), c));
}

AnalysisResult analyze_code(const CodeImage& image, std::uint32_t entry, const AnalysisOptions& opt) {
    AnalysisResult res;
    std::set<std::uint32_t> known, rejected_set;
    std::deque<std::pair<std::uint32_t, Origin>> queue{{entry, Origin::Entry}};

    auto classify = [&] {
        res.word_class.assign(image.word_count(), WordClass::UnreachedValid);
        for (std::size_t i = 0; i < image.word_count(); ++i) {
            std::uint32_t a = image.base() + 4 * static_cast<std::uint32_t>(i);
            if (!decode_at(a, *image.word(a)).valid()) res.word_class[i] = WordClass::UnreachedInvalid;
        }
        for (const auto& [e, f] : res.functions) {
            for (const auto& b : f.blocks)
                for (std::uint32_t a = b.start; a < b.end; a += 4) res.word_class[(a - image.base()) / 4] = WordClass::Code;
            for (const auto& t : f.jump_tables)
                for (std::uint32_t k = 0; k < t.entries; ++k) {
                    std::uint32_t a = t.table_addr + 4 * k;
                    if (image.contains_word(a) && res.word_class[(a - image.base()) / 4] != WordClass::Code)
                        res.word_class[(a - image.base()) / 4] = WordClass::JumpTableData;
                }
        }
    };
    auto is_code = [&](std::uint32_t a) {
        return image.contains_word(a) && res.word_class[(a - image.base()) / 4] == WordClass::Code;
    };
    // Plausible function start for pointer-derived candidates: preceded
    // (after optional nop padding) by "jr $ra; <delay>" or "j; <delay>".
    // For lui/addiu pairs in code only (allow_b), also by the unconditional
    // branch "beq $zero, $zero; <delay>" (b): a function after one that ends
    // in a loop (SLPS-25174's VBLANK handler 0x1558b0). Not for words in data,
    // where it would take switch cases ("case: ...; b end") for functions.
    // allow_jr: also by a jr through another register, the end of a function
    // that calls a pointer last (SLPS-25330's state table 0x3955bc, DEC-187).
    // The same jr starts a switch, so callers need another sign.
    auto plausible_start = [&](std::uint32_t a, bool allow_b, bool allow_jr) {
        if (!image.contains_word(a)) return false;
        if (a == image.base()) return true;
        // A delay slot belongs to the transfer before it: never a function
        // start (SLES-51233: data word 0x15684c, the slot of a jr $ra, hid the
        // real entry 0x156850 behind it, DEC-128).
        // FR : un delay slot n'est jamais le début d'une fonction.
        if (image.contains_word(a - 4) && decode_at(a - 4, *image.word(a - 4)).has_delay_slot()) return false;
        std::uint32_t p = a - 4;
        for (int pad = 0; pad < 4 && image.contains_word(p) && *image.word(p) == 0; ++pad) p -= 4;
        // p is the last non-nop word (delay slot) or a nop delay slot itself.
        for (std::uint32_t cand : {p - 4, p}) {
            if (!image.contains_word(cand)) continue;
            auto ins = decode_at(cand, *image.word(cand));
            if ((ins.op == Op::JR && (allow_jr || f_rs(ins.word) == kRa)) || ins.op == Op::J) return true;
            if (allow_b && ins.op == Op::BEQ && f_rs(ins.word) == 0 && f_rt(ins.word) == 0) return true;
        }
        return false;
    };

    auto drain = [&] {
        while (!queue.empty()) {
            auto [e, origin] = queue.front();
            queue.pop_front();
            if (known.count(e) || rejected_set.count(e)) continue;
            Builder b(image, known, opt);
            auto r = b.build(e, origin);
            if (auto* err = std::get_if<std::string>(&r)) {
                rejected_set.insert(e);
                res.rejected.push_back({e, origin, *err});
                continue;
            }
            auto& f = std::get<Function>(r);
            known.insert(e);
            for (auto c : f.calls) queue.push_back({c, Origin::Call});
            res.functions.emplace(e, std::move(f));
        }
    };

    drain();
    for (int round = 0; round < opt.max_pointer_rounds; ++round) {
        res.pointer_rounds = round + 1;
        classify();
        std::size_t before = known.size();
        if (opt.scan_code_pointers) {
            // DEC-187: a function reached by a neighbour's `j` before its own
            // address was seen is taken for a part of that neighbour. When code
            // also builds its address (SLPS-25330: callback 0x160cb8, jumped to
            // by 0x160ce8), it is an entry of its own; the final pass turns the
            // jump into a tail call.
            // FR : fonction prise pour un morceau de sa voisine, qui y saute par « j ».
            std::set<std::uint32_t> jump_targets;
            for (const auto& [e, f] : res.functions)
                for (const auto& b : f.blocks) {
                    if (b.end - b.start < 8) continue;
                    const std::uint32_t a = b.end - 8;
                    if (decode_at(a, *image.word(a)).op == Op::J) jump_targets.insert(jump_target(a, *image.word(a)));
                }
            for (const auto& [e, f] : res.functions)
                for (auto c : f.constants)
                    if (!known.count(c) && (!is_code(c) || jump_targets.count(c)) && plausible_start(c, true, true))
                        queue.push_back({c, Origin::CodePointer});
        }
        if (opt.scan_data_pointers) {
            for (std::size_t i = 0; i < image.word_count(); ++i) {
                if (res.word_class[i] == WordClass::Code) continue;
                std::uint32_t v = *image.word(image.base() + 4 * static_cast<std::uint32_t>(i));
                if (known.count(v) || !image.contains_word(v) || is_code(v)) continue;
                // Beside a known function in a table of pointers, and not in a switch table.
                // FR : voisin d'une fonction connue dans une table de pointeurs.
                bool beside = false;
                if (res.word_class[i] != WordClass::JumpTableData)
                    for (std::uint32_t d : {static_cast<std::uint32_t>(i) - 1, static_cast<std::uint32_t>(i) + 1})
                        if (d < image.word_count() && known.count(*image.word(image.base() + 4 * d))) beside = true;
                if (plausible_start(v, false, beside))
                    queue.push_back({v, Origin::DataPointer});
            }
        }
        drain();
        if (known.size() == before) { res.converged = true; break; }
    }

    // Final pass: rebuild every function with the complete entry set so that
    // jumps to other functions become tail calls rather than shared bodies.
    std::map<std::uint32_t, Function> rebuilt;
    for (const auto& [e, f] : res.functions) {
        Builder b(image, known, opt);
        auto r = b.build(e, f.origin);
        if (auto* fn = std::get_if<Function>(&r)) rebuilt.emplace(e, std::move(*fn));
        else res.rejected.push_back({e, f.origin, "rebuild failed: " + std::get<std::string>(r)});
    }
    res.functions = std::move(rebuilt);
    classify();
    for (std::size_t i = 0; i < image.word_count(); ++i) {
        if (res.word_class[i] != WordClass::Code) continue;
        std::uint32_t a = image.base() + 4 * static_cast<std::uint32_t>(i);
        ++res.op_histogram_code[decode_at(a, *image.word(a)).info().mnemonic];
    }
    return res;
}

} // namespace ps2::ee
