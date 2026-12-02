// FR : Détection des boucles d'attente active (sautées sans changer ce que le jeu observe).
#include "ir/idle.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

namespace ps2::ir {
namespace {

using Key = std::pair<Kind, std::uint32_t>;

bool is_storage(const Value& v) {
    return v.kind != Kind::None && v.kind != Kind::Imm && !(v.kind == Kind::Gpr && v.index == 0);
}
Key key(const Value& v) { return {v.kind, v.index}; }

// Operations allowed inside a pure loop: register computations, loads (whose
// device side is checked at run time, see ps2_idle), control flow inside the
// function. Anything that writes memory, calls, changes the interrupt state,
// reads COP0 (Count follows the clock), uses LO/HI, the FPU, MMI or VU0 is
// refused (kept simple on purpose: a wait loop needs none of them).
bool allowed(const Inst& i) {
    switch (i.op) {
    case Op::Mov: case Op::Add32: case Op::Sub32: case Op::Add64: case Op::Sub64:
    case Op::And: case Op::Or: case Op::Xor: case Op::Nor:
    case Op::Shl32: case Op::Shr32: case Op::Sar32: case Op::Shl64: case Op::Shr64: case Op::Sar64:
    case Op::SltS: case Op::SltU: case Op::Eq: case Op::Ne: case Op::LtzS: case Op::LezS: case Op::GtzS: case Op::GezS:
    case Op::Select: case Op::Label: case Op::Jump: case Op::Branch: case Op::Nop:
        return true;
    case Op::Load: return i.dst.kind == Kind::None || i.dst.kind == Kind::Gpr || i.dst.kind == Kind::Temp;
    case Op::LoadQ: return i.dst.kind == Kind::None || i.dst.kind == Kind::Gpr;
    case Op::LoadPart: return i.part == Part::LWL || i.part == Part::LWR || i.part == Part::LDL || i.part == Part::LDR;
    default: return false;
    }
}

// Values an instruction reads (Select keeps its destination when the
// condition is false: the destination is read too).
std::vector<Value> reads(const Inst& i) {
    std::vector<Value> r;
    if (i.op == Op::Jump || i.op == Op::Label || i.op == Op::Nop) return r;
    if (is_storage(i.a)) r.push_back(i.a);
    if (is_storage(i.b)) r.push_back(i.b);
    if (i.op == Op::Select && is_storage(i.dst)) r.push_back(i.dst);
    return r;
}

struct Block {
    std::size_t begin = 0, end = 0; // code indices [begin, end), begin = label
    std::size_t term = SIZE_MAX;    // terminator index, if any
    int fall = -1;                  // next block when this one is a bare label
    std::vector<int> succ;
    bool pure = true;
    std::size_t insns = 0;          // guest instructions
};

} // namespace

IdleLoops find_idle_loops(const Function& f) {
    IdleLoops out;
    out.edges.assign(f.code.size(), 0);
    std::vector<Block> blocks;
    std::map<Label, int> block_of;
    for (std::size_t n = 0; n < f.code.size(); ++n) {
        const Inst& i = f.code[n];
        if (i.op == Op::Label) {
            if (!blocks.empty() && blocks.back().term == SIZE_MAX) blocks.back().fall = static_cast<int>(blocks.size());
            if (!blocks.empty()) blocks.back().end = n;
            blocks.push_back({});
            blocks.back().begin = n;
            block_of[i.target] = static_cast<int>(blocks.size()) - 1;
            continue;
        }
        if (blocks.empty()) return out; // verify() requires a leading label
        Block& b = blocks.back();
        if (b.term != SIZE_MAX) { b.pure = false; continue; } // unreachable code after a terminator: not analysed
        if (!allowed(i)) b.pure = false;
        if (i.word != 0xffffffffu) ++b.insns;
        if (is_terminator(i.op)) b.term = n;
    }
    if (blocks.empty()) return out;
    blocks.back().end = f.code.size();

    std::set<Label> switch_targets;
    for (const auto& i : f.code)
        if (i.op == Op::Switch) for (const auto& c : i.cases) switch_targets.insert(c.second);

    for (auto& b : blocks) {
        if (b.fall >= 0) b.succ.push_back(b.fall);
        if (b.term == SIZE_MAX) continue;
        const Inst& t = f.code[b.term];
        auto add = [&](const Label& l) {
            auto it = block_of.find(l);
            if (it != block_of.end()) b.succ.push_back(it->second);
        };
        if (t.op == Op::Jump) add(t.target);
        else if (t.op == Op::Branch) { add(t.target); add(t.target2); }
        else if (t.op == Op::Switch) for (const auto& c : t.cases) add(c.second);
    }
    const int nb = static_cast<int>(blocks.size());
    std::vector<std::vector<int>> preds(nb);
    for (int b = 0; b < nb; ++b)
        for (int s : blocks[b].succ) preds[s].push_back(b);

    // strongly connected components (Tarjan, iterative)
    std::vector<int> index(nb, -1), low(nb, 0), comp(nb, -1), stack;
    std::vector<bool> on(nb, false);
    std::vector<std::vector<int>> comps;
    int counter = 0;
    for (int root = 0; root < nb; ++root) {
        if (index[root] >= 0) continue;
        std::vector<std::pair<int, std::size_t>> work{{root, 0}};
        index[root] = low[root] = counter++;
        stack.push_back(root);
        on[root] = true;
        while (!work.empty()) {
            auto& [v, k] = work.back();
            if (k < blocks[v].succ.size()) {
                int w = blocks[v].succ[k++];
                if (index[w] < 0) {
                    index[w] = low[w] = counter++;
                    stack.push_back(w);
                    on[w] = true;
                    work.push_back({w, 0});
                } else if (on[w]) low[v] = std::min(low[v], index[w]);
                continue;
            }
            int done = v;
            work.pop_back();
            if (!work.empty()) low[work.back().first] = std::min(low[work.back().first], low[done]);
            if (low[done] == index[done]) {
                comps.emplace_back();
                for (int w = -1; w != done;) {
                    w = stack.back();
                    stack.pop_back();
                    on[w] = false;
                    comp[w] = static_cast<int>(comps.size()) - 1;
                    comps.back().push_back(w);
                }
            }
        }
    }

    for (std::size_t ci = 0; ci < comps.size(); ++ci) {
        const auto& members = comps[ci];
        const int id = static_cast<int>(ci);
        auto inside = [&](int b) { return comp[b] == id; };
        if (members.size() == 1 && std::find(blocks[members[0]].succ.begin(), blocks[members[0]].succ.end(), members[0]) == blocks[members[0]].succ.end())
            continue; // no cycle
        std::size_t insns = 0;
        bool ok = true;
        for (int b : members) { ok = ok && blocks[b].pure && blocks[b].term != SIZE_MAX; insns += blocks[b].insns; }
        if (!ok || insns > kIdleLoopMaxInsns) continue;
        // a single head: the only block entered from outside the loop
        int head = -1, heads = 0;
        for (int b : members) {
            bool entered = b == 0;
            for (int p : preds[b]) entered = entered || !inside(p);
            if (entered) { head = b; ++heads; }
        }
        if (heads != 1) continue;
        const Label head_label = f.code[blocks[head].begin].target;
        if (head_label.synthetic || switch_targets.count(head_label)) continue;
        // back edges need a jump instruction to carry the marker
        bool bare_back = false;
        for (int p : preds[head]) bare_back = bare_back || (inside(p) && blocks[p].fall == head);
        if (bare_back) continue;
        // every cycle goes through the head: without the edges into it the loop is acyclic
        std::map<int, int> indeg;
        for (int b : members) indeg[b] = 0;
        for (int b : members)
            for (int s : blocks[b].succ) if (inside(s) && s != head) ++indeg[s];
        std::vector<int> order, ready{head};
        if (indeg[head] != 0) continue;
        while (!ready.empty()) {
            int b = ready.back();
            ready.pop_back();
            order.push_back(b);
            for (int s : blocks[b].succ)
                if (inside(s) && s != head && --indeg[s] == 0) ready.push_back(s);
        }
        if (order.size() != members.size()) continue;
        // nothing carried between iterations: every value the loop writes is
        // written before it is read, on every path from the head
        std::set<Key> written;
        for (int b : members)
            for (std::size_t n = blocks[b].begin; n < blocks[b].end; ++n)
                if (is_storage(f.code[n].dst)) written.insert(key(f.code[n].dst));
        std::map<int, std::set<Key>> def_out;
        for (int b : order) {
            std::set<Key> def;
            bool first = true;
            if (b != head)
                for (int p : preds[b]) {
                    if (!inside(p)) continue;
                    if (first) { def = def_out[p]; first = false; continue; }
                    std::set<Key> both;
                    std::set_intersection(def.begin(), def.end(), def_out[p].begin(), def_out[p].end(), std::inserter(both, both.end()));
                    def.swap(both);
                }
            for (std::size_t n = blocks[b].begin; n < blocks[b].end && ok; ++n) {
                const Inst& i = f.code[n];
                for (const Value& v : reads(i))
                    if (written.count(key(v)) && !def.count(key(v))) ok = false;
                if (is_storage(i.dst)) def.insert(key(i.dst));
            }
            def_out[b] = std::move(def);
        }
        if (!ok) continue;

        out.heads.insert(head_label.id);
        if (head == 0) out.entry_head = true;
        for (int b = 0; b < nb; ++b) {
            if (blocks[b].fall == head && !inside(b)) out.label_entries.insert(blocks[head].begin);
            if (blocks[b].term == SIZE_MAX) continue;
            const Inst& t = f.code[blocks[b].term];
            if (t.op != Op::Jump && t.op != Op::Branch) continue;
            unsigned bits = 0;
            if (t.target == head_label) bits |= inside(b) ? 1u : 4u;
            if (t.op == Op::Branch && t.target2 == head_label) bits |= inside(b) ? 2u : 8u;
            out.edges[blocks[b].term] = static_cast<std::uint8_t>(out.edges[blocks[b].term] | bits);
        }
    }
    return out;
}

} // namespace ps2::ir
