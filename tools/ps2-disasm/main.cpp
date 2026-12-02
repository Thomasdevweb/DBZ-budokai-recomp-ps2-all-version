// FR : Outil ps2-disasm : désassemblage et analyse de l'exécutable.
// ps2-disasm: R5900 disassembly and static analysis of an EE executable.
//
//   ps2-disasm <image.iso | program.elf> [--stats out.json] [--listing out.txt] [--linear out.txt]
//              [--elf-out out.elf]
//
// With an ISO, the executable named by SYSTEM.CNF (BOOT2) is analysed.
// --listing : functions, basic blocks and instructions found by analysis
// --linear  : every word of the code segment, "addr word text" (oracle input)
// --elf-out : copy of the analysed executable (for external cross-checks)
// Nothing is executed; outputs refuse to overwrite existing files.
#include "core/json_writer.hpp"
#include "ee/analysis.hpp"
#include "loader/executable.hpp"
#include "platform/file.hpp"

#include <cctype>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <map>
#include <set>
#include <string>

using namespace ps2;

namespace {

int usage() {
    std::fprintf(stderr, "usage: ps2-disasm <image.iso|program.elf> [--stats out.json] [--listing out.txt] [--linear out.txt] [--elf-out out.elf]\n");
    return 2;
}

std::string hex8(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

// Printable NUL-terminated string at addr (for naming hints), or empty.
std::string string_at(const ee::CodeImage& img, std::uint32_t addr) {
    std::string s;
    auto bytes = img.bytes();
    for (std::uint32_t a = addr; a >= img.base() && a < img.end() && s.size() < 80; ++a) {
        std::uint8_t c = bytes[a - img.base()];
        if (c == 0) return s.size() >= 4 ? s : "";
        if (c < 0x20 || c > 0x7e) return "";
        s.push_back(static_cast<char>(c));
    }
    return "";
}

void write_text(const std::filesystem::path& p, const std::string& text) {
    write_new_file(p, std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path input, stats_path, listing_path, linear_path, elf_out_path;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--stats" && i + 1 < argc) stats_path = argv[++i];
        else if (a == "--listing" && i + 1 < argc) listing_path = argv[++i];
        else if (a == "--linear" && i + 1 < argc) linear_path = argv[++i];
        else if (a == "--elf-out" && i + 1 < argc) elf_out_path = argv[++i];
        else if (!a.empty() && a[0] == '-') return usage();
        else if (input.empty()) input = a;
        else return usage();
    }
    if (input.empty()) return usage();

    try {
        auto exe = load_executable(input);
        const std::string& exe_name = exe.name;
        const auto& elf = exe.elf;
        if (!elf_out_path.empty()) write_new_file(elf_out_path, exe.bytes);
        const ElfSegment* seg = &exe.code();
        ee::CodeImage img(seg->vaddr, std::span(exe.bytes).subspan(seg->offset, seg->file_size & ~3u));
        auto res = ee::analyze_code(img, elf.entry);

        if (!linear_path.empty()) {
            std::string out;
            out.reserve(img.word_count() * 48);
            for (std::size_t i = 0; i < img.word_count(); ++i) {
                std::uint32_t a = img.base() + 4 * static_cast<std::uint32_t>(i);
                auto ins = ee::decode_at(a, *img.word(a));
                out += hex8(a) + " " + hex8(ins.word) + " " + ee::format(ins) + "\n";
            }
            write_text(linear_path, out);
        }

        if (!listing_path.empty()) {
            std::string out = "; " + exe_name + " — static analysis listing (ps2-disasm)\n";
            for (const auto& [e, f] : res.functions) {
                out += "\nfunc_" + hex8(e) + ":  ; origin=" + ee::origin_name(f.origin) +
                       " insns=" + std::to_string(f.instruction_count()) + "\n";
                int shown = 0;
                for (auto c : f.constants) {
                    auto s = string_at(img, c);
                    if (!s.empty() && shown++ < 4) out += "    ; ref " + hex8(c) + " \"" + s + "\"\n";
                }
                for (const auto& b : f.blocks) {
                    out += "  loc_" + hex8(b.start) + ":\n";
                    for (std::uint32_t a = b.start; a < b.end; a += 4) {
                        auto ins = ee::decode_at(a, *img.word(a));
                        out += "    " + hex8(a) + "  " + hex8(ins.word) + "  " + ee::format(ins) + "\n";
                    }
                    out += "    ; -> " + std::string(ee::block_end_name(b.kind));
                    for (auto s : b.successors) out += " loc_" + hex8(s);
                    out += "\n";
                }
            }
            write_text(listing_path, out);
        }

        // Statistics
        std::map<std::string, std::size_t> by_origin, rejected_by_origin;
        std::size_t blocks = 0, tables = 0, bounded_tables = 0, unresolved = 0, jalr = 0, overlap_words = 0;
        std::vector<std::uint32_t> owner_count(img.word_count(), 0);
        for (const auto& [e, f] : res.functions) {
            ++by_origin[ee::origin_name(f.origin)];
            blocks += f.blocks.size();
            tables += f.jump_tables.size();
            for (const auto& t : f.jump_tables) bounded_tables += t.bounded ? 1 : 0;
            unresolved += f.unresolved_indirect.size();
            jalr += f.indirect_calls;
            std::set<std::uint32_t> mine;
            for (const auto& b : f.blocks)
                for (std::uint32_t a = b.start; a < b.end; a += 4) mine.insert(a);
            for (auto a : mine) ++owner_count[(a - img.base()) / 4];
        }
        for (auto c : owner_count) overlap_words += c > 1 ? 1 : 0;
        for (const auto& r : res.rejected) ++rejected_by_origin[ee::origin_name(r.origin)];

        std::size_t ee_specific = 0, vu = 0, fp = 0;
        for (std::size_t i = 0; i < img.word_count(); ++i) {
            if (res.word_class[i] != ee::WordClass::Code) continue;
            std::uint32_t a = img.base() + 4 * static_cast<std::uint32_t>(i);
            auto ins = ee::decode_at(a, *img.word(a));
            if (ins.has(ee::flag::EE)) ++ee_specific;
            if (ins.has(ee::flag::VU)) ++vu;
            if (ins.has(ee::flag::FP)) ++fp;
        }

        JsonWriter j;
        j.begin_object();
        j.field("format", "ps2-disasm-stats/1");
        j.field("executable", exe_name);
        j.field("entry", std::uint64_t(elf.entry));
        j.field("segment_vaddr", std::uint64_t(img.base()));
        j.field("segment_words", std::uint64_t(img.word_count()));
        j.key("word_classes");
        j.begin_object();
        j.field("code", std::uint64_t(res.count(ee::WordClass::Code)));
        j.field("jump_table_data", std::uint64_t(res.count(ee::WordClass::JumpTableData)));
        j.field("unreached_valid", std::uint64_t(res.count(ee::WordClass::UnreachedValid)));
        j.field("unreached_reserved_encoding", std::uint64_t(res.count(ee::WordClass::UnreachedInvalid)));
        j.end_object();
        j.field("discovery_rounds", std::uint64_t(res.pointer_rounds));
        j.field("discovery_converged", res.converged);
        j.field("functions", std::uint64_t(res.functions.size()));
        j.key("functions_by_origin");
        j.begin_object();
        for (const auto& [k, v] : by_origin) j.field(k, std::uint64_t(v));
        j.end_object();
        j.field("rejected_candidates", std::uint64_t(res.rejected.size()));
        j.key("rejected_by_origin");
        j.begin_object();
        for (const auto& [k, v] : rejected_by_origin) j.field(k, std::uint64_t(v));
        j.end_object();
        j.key("rejected");
        j.begin_array();
        for (const auto& r : res.rejected) {
            j.begin_object();
            j.field("entry", hex8(r.entry));
            j.field("origin", ee::origin_name(r.origin));
            j.field("reason", r.reason);
            j.end_object();
        }
        j.end_array();
        j.field("basic_blocks", std::uint64_t(blocks));
        j.field("jump_tables", std::uint64_t(tables));
        j.field("jump_tables_bounded", std::uint64_t(bounded_tables));
        j.field("unresolved_indirect_jumps", std::uint64_t(unresolved));
        j.field("indirect_calls_jalr", std::uint64_t(jalr));
        j.field("words_shared_by_several_functions", std::uint64_t(overlap_words));
        j.key("code_instruction_classes");
        j.begin_object();
        j.field("ee_specific", std::uint64_t(ee_specific));
        j.field("cop1_fpu", std::uint64_t(fp));
        j.field("cop2_vu0", std::uint64_t(vu));
        j.end_object();
        j.key("code_mnemonics");
        j.begin_object();
        for (const auto& [k, v] : res.op_histogram_code) j.field(k, std::uint64_t(v));
        j.end_object();
        j.end_object();
        std::string json = j.str() + "\n";
        if (stats_path.empty()) std::fwrite(json.data(), 1, json.size(), stdout);
        else write_text(stats_path, json);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
