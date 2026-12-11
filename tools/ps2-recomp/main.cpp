// FR : Outil ps2-recomp : recompilation des fonctions EE en C.
// ps2-recomp: static recompilation of EE functions to C (phase 3 subset).
//
//   ps2-recomp <image.iso | program.elf> --out module.c
//              [--select leaf|all] [--func 0xADDR]... [--max-insns N]
//              [--ir out.txt] [--report out.json] [--image-out image.bin]
//              [--split N]
//
// --select leaf (default): functions without any call, tail call or
//     indirect jump, entirely inside the supported integer subset, of at
//     most --max-insns instructions (default 200). Independent leaf
//     functions are the unit of validation of phase 3.
// --select all: every discovered function; instructions outside the subset
//     become runtime faults (PS2_FAULT_UNSUPPORTED).
// --func: explicit list (overrides --select).
// --split N: the C module is written as N files <out>.0.c ... <out>.N-1.c
//     that compile separately (in parallel) and link together; part 0 holds
//     the dispatch table.
// --image-out: loadable segments of the executable for test harnesses
//     ("PS2IMG01", u32 count, then per segment u32 vaddr, u32 mem_size,
//     u32 file_size, file bytes; little-endian).
// Known code variants (variants.hpp, DEC-130) whose every word matches the
// executable are compiled in: the listed immediates read their replacement
// when the runtime sets the variant bit (Ps2Ctx.variant); the report lists them.
// Nothing is executed. Outputs refuse to overwrite existing files and are
// derived from the user's game: they must not be distributed.
#include "backends/c/c_emitter.hpp"
#include "core/error.hpp"
#include "core/json_writer.hpp"
#include "ee/analysis.hpp"
#include "ir/lift.hpp"
#include "loader/executable.hpp"
#include "platform/file.hpp"
#include "variants.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace ps2;

namespace {

int usage() {
    std::fprintf(stderr, "usage: ps2-recomp <image.iso|program.elf> --out module.c [--select leaf|all] [--func 0xADDR]...\n"
                         "                  [--max-insns N] [--ir out.txt] [--report out.json] [--image-out image.bin] [--split N]\n");
    return 2;
}

std::string hex8(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

void write_text(const std::filesystem::path& p, const std::string& text) {
    write_new_file(p, std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

bool is_leaf(const ee::Function& f) {
    if (!f.calls.empty() || !f.tail_calls.empty() || f.indirect_calls || !f.unresolved_indirect.empty()) return false;
    for (const auto& b : f.blocks)
        if (b.kind == ee::BlockEnd::TailCall || b.kind == ee::BlockEnd::IndirectJump || b.kind == ee::BlockEnd::Stop) return false;
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path input, out_path, ir_path, report_path, image_path;
    std::string select = "leaf";
    std::set<std::uint32_t> explicit_funcs;
    std::size_t max_insns = 200, split = 0;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        bool has = i + 1 < argc;
        if (a == "--out" && has) out_path = argv[++i];
        else if (a == "--ir" && has) ir_path = argv[++i];
        else if (a == "--report" && has) report_path = argv[++i];
        else if (a == "--image-out" && has) image_path = argv[++i];
        else if (a == "--select" && has) select = argv[++i];
        else if (a == "--func" && has) explicit_funcs.insert(static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 16)));
        else if (a == "--max-insns" && has) max_insns = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--split" && has) split = std::strtoul(argv[++i], nullptr, 10);
        else if (!a.empty() && a[0] == '-') return usage();
        else if (input.empty()) input = a;
        else return usage();
    }
    if (input.empty() || out_path.empty() || (select != "leaf" && select != "all")) return usage();

    try {
        auto exe = load_executable(input);
        const auto& seg = exe.code();
        ee::CodeImage img(seg.vaddr, std::span(exe.bytes).subspan(seg.offset, seg.file_size & ~3u));
        auto res = ee::analyze_code(img, exe.elf.entry);

        // code variants whose table matches this executable word for word
        ir::CodeVariant variant;
        std::vector<const recomp::KnownVariant*> variants_used;
        for (const auto& kv : recomp::kKnownVariants) {
            bool all = kv.count != 0;
            for (std::size_t k = 0; k < kv.count && all; ++k) {
                const auto& e = kv.words[k];
                const auto w = img.word(e.addr);
                all = w && *w == e.word && ir::variant_word_ok(e.word, e.alt) && (!e.lo || ee::decode(e.word) == ee::Op::LUI);
            }
            if (!all) continue;
            for (std::size_t k = 0; k < kv.count; ++k) variant.words[kv.words[k].addr] = {kv.words[k].alt, kv.words[k].lo};
            variant.bit |= kv.bit;
            variants_used.push_back(&kv);
        }
        if (variants_used.size() > 1) throw FormatError("several code variants match one executable");
        const ir::CodeVariant* var = variants_used.empty() ? nullptr : &variant;

        std::vector<ir::Function> chosen;
        std::map<std::string, std::size_t> unsupported_hist;
        std::size_t considered = 0, rejected_not_leaf = 0, rejected_size = 0, rejected_unsupported = 0;
        for (const auto& [entry, f] : res.functions) {
            bool want = explicit_funcs.empty() ? true : explicit_funcs.count(entry) != 0;
            if (!want) continue;
            ++considered;
            auto lifted = ir::lift(f, img, var);
            for (auto a : lifted.unsupported) ++unsupported_hist[ee::op_info(ee::decode(*img.word(a))).mnemonic];
            if (explicit_funcs.empty() && select == "leaf") {
                if (!is_leaf(f)) { ++rejected_not_leaf; continue; }
                if (f.instruction_count() > max_insns) { ++rejected_size; continue; }
                if (!lifted.unsupported.empty()) { ++rejected_unsupported; continue; }
            }
            chosen.push_back(std::move(lifted));
        }
        for (auto e : explicit_funcs)
            if (!res.functions.count(e)) throw FormatError("--func " + hex8(e) + " is not a discovered function");

        backend::CEmitOptions eo;
        eo.code_variants = variant.bit;
        if (split == 0) write_text(out_path, backend::emit_c(chosen, eo));
        else {
            // --split N: <out>.0.c ... <out>.N-1.c (parallel compilation)
            auto parts = backend::emit_c_parts(chosen, split, eo);
            for (std::size_t k = 0; k < parts.size(); ++k) {
                auto p = out_path;
                p.replace_extension("." + std::to_string(k) + ".c");
                write_text(p, parts[k]);
            }
        }
        if (!ir_path.empty()) {
            std::string s;
            for (const auto& f : chosen) s += ir::to_string(f) + "\n";
            write_text(ir_path, s);
        }
        if (!image_path.empty()) {
            std::vector<std::uint8_t> blob = {'P', 'S', '2', 'I', 'M', 'G', '0', '1'};
            std::vector<const ElfSegment*> loads;
            for (const auto& s : exe.elf.segments)
                if (s.type == kPtLoad) loads.push_back(&s);
            put32(blob, static_cast<std::uint32_t>(loads.size()));
            for (auto* s : loads) {
                put32(blob, s->vaddr);
                put32(blob, s->mem_size);
                put32(blob, s->file_size);
                blob.insert(blob.end(), exe.bytes.begin() + s->offset, exe.bytes.begin() + s->offset + s->file_size);
            }
            write_new_file(image_path, blob);
        }

        std::size_t insns = 0;
        for (const auto& f : chosen) insns += f.code.size();
        JsonWriter j;
        j.begin_object();
        j.field("format", "ps2-recomp-report/1");
        j.field("executable", exe.name);
        j.field("entry", hex8(exe.elf.entry));
        j.field("selection", explicit_funcs.empty() ? select : std::string("explicit"));
        j.field("max_insns", std::uint64_t(max_insns));
        j.field("functions_discovered", std::uint64_t(res.functions.size()));
        j.field("functions_considered", std::uint64_t(considered));
        j.field("functions_emitted", std::uint64_t(chosen.size()));
        j.field("rejected_not_leaf", std::uint64_t(rejected_not_leaf));
        j.field("rejected_too_large", std::uint64_t(rejected_size));
        j.field("rejected_unsupported", std::uint64_t(rejected_unsupported));
        j.field("ir_instructions_emitted", std::uint64_t(insns));
        j.key("code_variants");
        j.begin_array();
        for (const auto* kv : variants_used) {
            j.begin_object();
            j.field("name", std::string(kv->name));
            j.field("bit", std::uint64_t(kv->bit));
            j.field("words", std::uint64_t(kv->count));
            j.end_object();
        }
        j.end_array();
        j.key("unsupported_mnemonics_in_considered");
        j.begin_object();
        for (const auto& [k, v] : unsupported_hist) j.field(k, std::uint64_t(v));
        j.end_object();
        j.key("emitted");
        j.begin_array();
        for (const auto& f : chosen) j.value(hex8(f.entry));
        j.end_array();
        j.end_object();
        std::string json = j.str() + "\n";
        if (report_path.empty()) std::fwrite(json.data(), 1, json.size(), stdout);
        else write_text(report_path, json);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ps2-recomp: %s\n", e.what());
        return 1;
    }
    return 0;
}
