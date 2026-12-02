// FR : Outil ps2-vurecomp : recompilation des microprogrammes VU1 en C.
// ps2-vurecomp: static recompilation of VU1 microprograms to C (DEC-017).
//
//   ps2-vurecomp <image.iso | program.elf> --out vu1.c [--report out.json] [--list out.txt]
//   ps2-vurecomp --raw <name>:<micro-address>:<code.bin>... --out vu1.c [...]
//
// The executable's loadable segments are scanned for VIF MPG commands whose
// data decodes completely; each run of contiguous MPGs is one image, emitted
// as a C function plus a copy of its code bytes (the runtime compares them
// with the micro memory at MSCAL). --raw takes microcode files directly
// (tests). --list writes the disassembly of every image. Nothing is
// executed. Outputs refuse to overwrite existing files and are derived from
// the user's game: they must not be distributed. --split N writes the module
// as N files <out>.0.c ... <out>.N-1.c compiled in parallel (part 0 holds the
// table).
#include "core/error.hpp"
#include "core/json_writer.hpp"
#include "loader/executable.hpp"
#include "platform/file.hpp"
#include "vu/vu_isa.hpp"
#include "vu/vu_recomp.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

using namespace ps2;

namespace {

int usage() {
    std::fprintf(stderr, "usage: ps2-vurecomp <image.iso|program.elf> --out vu1.c [--report out.json] [--list out.txt] [--split N]\n"
                         "       ps2-vurecomp --raw <name>:<micro-address>:<code.bin>... --out vu1.c [...]\n");
    return 2;
}

void write_text(const std::filesystem::path& p, const std::string& text) {
    write_new_file(p, std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

std::uint32_t rd32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path input, out_path, report_path, list_path;
    std::vector<std::string> raws;
    std::size_t split = 0;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        bool has = i + 1 < argc;
        if (a == "--out" && has) out_path = argv[++i];
        else if (a == "--report" && has) report_path = argv[++i];
        else if (a == "--list" && has) list_path = argv[++i];
        else if (a == "--split" && has) split = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--raw" && has) raws.push_back(argv[++i]);
        else if (!a.empty() && a[0] != '-' && input.empty()) input = a;
        else return usage();
    }
    if (out_path.empty() || (input.empty() == raws.empty())) return usage();
    try {
        std::vector<vu::Image> images;
        std::string source;
        if (!input.empty()) {
            LoadedExecutable exe = load_executable(input);
            source = exe.name;
            for (const auto& seg : exe.elf.segments) {
                if (seg.type != 1 || seg.file_size == 0) continue;
                if (seg.offset > exe.bytes.size() || seg.file_size > exe.bytes.size() - seg.offset)
                    throw FormatError("segment outside the file");
                auto found = vu::scan_mpg(exe.bytes.data() + seg.offset, seg.file_size, seg.vaddr);
                images.insert(images.end(), found.begin(), found.end());
            }
        } else {
            source = "raw";
            for (const std::string& r : raws) {
                auto c1 = r.find(':'), c2 = c1 == std::string::npos ? c1 : r.find(':', c1 + 1);
                if (c2 == std::string::npos) return usage();
                vu::Image im;
                im.name = r.substr(0, c1);
                im.base = static_cast<std::uint32_t>(std::strtoul(r.substr(c1 + 1, c2 - c1 - 1).c_str(), nullptr, 0));
                ReadOnlyFile f(r.substr(c2 + 1));
                if (f.size() > 16384) throw FormatError("raw image " + im.name + ": larger than micro memory");
                im.code.resize(static_cast<std::size_t>(f.size()));
                f.read_at(0, im.code);
                if (im.code.empty() || im.code.size() % 8 || im.base % 8 || im.base + im.code.size() > 16384)
                    throw FormatError("raw image " + im.name + ": size or address not valid");
                images.push_back(std::move(im));
            }
        }
        vu::Stats st;
        if (split == 0) write_text(out_path, vu::emit_module(images, st));
        else {
            // --split N: <out>.0.c ... <out>.N-1.c (parallel compilation)
            auto parts = vu::emit_module_parts(images, split, st);
            for (std::size_t k = 0; k < parts.size(); ++k) {
                auto p = std::filesystem::path(out_path);
                p.replace_extension("." + std::to_string(k) + ".c");
                write_text(p, parts[k]);
            }
        }
        if (!list_path.empty()) {
            std::string l;
            for (const auto& im : images) {
                l += "== " + im.name + "\n";
                for (std::size_t k = 0; k + 8 <= im.code.size(); k += 8) {
                    char b[16];
                    std::snprintf(b, sizeof b, "%05zx: ", im.base + k);
                    l += b + vu::format(vu::decode(rd32(&im.code[k]), rd32(&im.code[k + 4])), static_cast<std::uint32_t>(im.base + k)) + "\n";
                }
            }
            write_text(list_path, l);
        }
        JsonWriter j;
        j.begin_object();
        j.field("source", source);
        j.field("images", static_cast<std::uint64_t>(st.images));
        j.field("instructions", static_cast<std::uint64_t>(st.pairs));
        j.field("rejected_instructions", static_cast<std::uint64_t>(st.rejected_pairs));
        j.field("estimated_stall_cycles", static_cast<std::uint64_t>(st.stall_cycles));
        j.key("rejected");
        j.begin_object();
        for (const auto& [k, v] : st.rejected) j.field(k, static_cast<std::uint64_t>(v));
        j.end_object();
        j.key("rejected_sites");
        j.begin_array();
        for (const auto& s : st.rejected_sites) j.value(s);
        j.end_array();
        j.key("mnemonics");
        j.begin_object();
        for (const auto& [k, v] : st.mnemonics) j.field(k, static_cast<std::uint64_t>(v));
        j.end_object();
        j.end_object();
        std::string json = j.str() + "\n";
        if (report_path.empty()) std::fwrite(json.data(), 1, json.size(), stdout);
        else write_text(report_path, json);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ps2-vurecomp: %s\n", e.what());
        return 1;
    }
    return 0;
}
