// FR : Rapport JSON de l'analyse d'une ISO (fichiers, exécutable, empreintes).
#include "analyzer/report.hpp"

#include "core/json_writer.hpp"
#include "core/sha256.hpp"
#include "formats/afs.hpp"

#include <algorithm>
#include <cctype>

namespace ps2 {
namespace {

constexpr std::uint32_t kMaxElfBytes = 32u * 1024u * 1024u; // EE RAM is 32 MiB
constexpr std::uint32_t kMaxCnfBytes = 4096;

std::string upper_ext(const std::string& path) {
    auto slash = path.rfind('/');
    auto dot = path.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    std::string e = path.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return e;
}

std::string hash_source(const Source& s) {
    Sha256 h;
    std::vector<std::uint8_t> buf(4u << 20);
    for (std::uint64_t off = 0; off < s.size();) {
        auto n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), s.size() - off));
        std::span<std::uint8_t> chunk(buf.data(), n);
        s.read_at(off, chunk);
        h.update(chunk);
        off += n;
    }
    return Sha256::hex(h.finish());
}

void write_elf(JsonWriter& j, const ElfReport& e) {
    j.begin_object();
    j.field("iso_path", e.iso_path);
    j.field("type", unsigned(e.info.type));
    j.field("entry", std::uint64_t(e.info.entry));
    j.field("flags", std::uint64_t(e.info.flags));
    j.field("is_r5900", e.info.is_r5900);
    j.field("symbol_count", std::uint64_t(e.info.symbol_count));
    j.key("segments");
    j.begin_array();
    for (const auto& s : e.info.segments) {
        j.begin_object();
        j.field("type", std::uint64_t(s.type));
        j.field("offset", std::uint64_t(s.offset));
        j.field("vaddr", std::uint64_t(s.vaddr));
        j.field("file_size", std::uint64_t(s.file_size));
        j.field("mem_size", std::uint64_t(s.mem_size));
        j.field("flags", std::uint64_t(s.flags));
        j.end_object();
    }
    j.end_array();
    j.key("sections");
    j.begin_array();
    for (const auto& s : e.info.sections) {
        j.begin_object();
        j.field("name", s.name);
        j.field("type", std::uint64_t(s.type));
        j.field("addr", std::uint64_t(s.addr));
        j.field("size", std::uint64_t(s.size));
        j.end_object();
    }
    j.end_array();
    j.end_object();
}

} // namespace

GameReport analyze_image(const Source& image, const std::string& image_path, const AnalyzeOptions& opt) {
    GameReport r;
    r.image_path = image_path;
    r.image_size = image.size();
    if (opt.hash_image) r.image_sha256 = hash_source(image);

    IsoImage iso(image);
    r.volume = iso.volume();
    r.warnings = iso.warnings();

    if (auto cnf = iso.find("/SYSTEM.CNF")) {
        if (cnf->size > kMaxCnfBytes) {
            r.warnings.push_back("SYSTEM.CNF too large");
        } else {
            try {
                r.system_cnf = parse_system_cnf(iso.open(*cnf).read_vec(0, cnf->size));
            } catch (const FormatError& e) {
                r.warnings.push_back(std::string("SYSTEM.CNF: ") + e.what());
            }
        }
    } else {
        r.warnings.push_back("no SYSTEM.CNF: not a bootable PS2 disc");
    }

    std::string boot_upper;
    if (r.system_cnf) {
        boot_upper = r.system_cnf->boot_path;
        for (auto& c : boot_upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (!iso.find(r.system_cnf->boot_path)) r.warnings.push_back("BOOT2 executable not found in image");
    }

    for (const auto& e : iso.entries()) {
        if (e.is_directory) continue;
        auto src = iso.open(e);
        FileReport f{e, "unknown", signature_of(src, 0, e.size)};
        r.file_bytes += e.size;
        std::string up = e.path;
        for (auto& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        std::string ext = upper_ext(e.path);

        if (f.signature == "7f454c46") { // \x7f E L F
            f.kind = (up == boot_upper) ? "boot-executable" : (ext == "IRX" ? "iop-module" : "elf");
            if (e.size > kMaxElfBytes) {
                r.warnings.push_back("ELF too large to analyse: " + e.path);
            } else {
                try {
                    ElfReport er{e.path, parse_elf(src.read_vec(0, e.size))};
                    if (f.kind == "boot-executable") r.boot_elf = er;
                    else if (f.kind == "iop-module") r.iop_modules.push_back(er);
                } catch (const FormatError& ex) {
                    r.warnings.push_back("ELF " + e.path + ": " + ex.what());
                }
            }
        } else if (is_afs(src)) {
            f.kind = "afs-archive";
            AfsReport ar;
            ar.iso_path = e.path;
            try {
                auto afs = parse_afs(src);
                ar.entries = afs.entries.size();
                ar.has_name_table = afs.has_name_table;
                std::map<std::string, std::size_t> counts;
                for (const auto& a : afs.entries) {
                    if (a.size) ++ar.non_empty;
                    ++counts[signature_of(src, a.offset, a.size)];
                }
                ar.signatures.assign(counts.begin(), counts.end());
                std::stable_sort(ar.signatures.begin(), ar.signatures.end(),
                                 [](const auto& a, const auto& b) { return a.second > b.second; });
            } catch (const FormatError& ex) {
                ar.error = ex.what();
            }
            r.archives.push_back(std::move(ar));
        } else if (up == "/SYSTEM.CNF") {
            f.kind = "boot-config";
        } else if (ext == "IMG" && up.find("IOPRP") != std::string::npos) {
            f.kind = "iop-replacement-image"; // name-based: content format not parsed yet
        }
        r.files.push_back(std::move(f));
    }
    if (r.system_cnf && !r.boot_elf) r.warnings.push_back("boot executable could not be analysed");
    return r;
}

std::string report_to_json(const GameReport& r) {
    JsonWriter j;
    j.begin_object();
    j.field("format", "ps2-analysis-report/1");
    j.key("image");
    j.begin_object();
    j.field("path", r.image_path);
    j.field("size", r.image_size);
    if (r.image_sha256.empty()) { j.key("sha256"); j.null(); } else { j.field("sha256", r.image_sha256); }
    j.field("system_id", r.volume.system_id);
    j.field("volume_id", r.volume.volume_id);
    j.field("volume_blocks", std::uint64_t(r.volume.volume_space_blocks));
    j.end_object();

    j.key("boot");
    if (r.system_cnf) {
        j.begin_object();
        j.field("boot2", r.system_cnf->boot2);
        j.field("executable", r.system_cnf->boot_path);
        j.field("serial", r.system_cnf->serial);
        j.field("version", r.system_cnf->version);
        j.field("video_mode", r.system_cnf->video_mode);
        j.key("values");
        j.begin_object();
        for (const auto& [k, v] : r.system_cnf->values) j.field(k, v);
        j.end_object();
        j.end_object();
    } else {
        j.null();
    }

    j.key("warnings");
    j.begin_array();
    for (const auto& w : r.warnings) j.value(w);
    j.end_array();

    j.field("file_count", std::uint64_t(r.files.size()));
    j.field("file_bytes", r.file_bytes);
    j.key("files");
    j.begin_array();
    for (const auto& f : r.files) {
        j.begin_object();
        j.field("path", f.entry.path);
        j.field("lba", std::uint64_t(f.entry.lba));
        j.field("size", std::uint64_t(f.entry.size));
        j.field("kind", f.kind);
        j.field("signature", f.signature);
        j.end_object();
    }
    j.end_array();

    j.key("boot_elf");
    if (r.boot_elf) write_elf(j, *r.boot_elf); else j.null();

    j.key("iop_modules");
    j.begin_array();
    for (const auto& m : r.iop_modules) write_elf(j, m);
    j.end_array();

    j.key("archives");
    j.begin_array();
    for (const auto& a : r.archives) {
        j.begin_object();
        j.field("iso_path", a.iso_path);
        j.field("format", "AFS");
        if (!a.error.empty()) j.field("error", a.error);
        j.field("entries", std::uint64_t(a.entries));
        j.field("non_empty", std::uint64_t(a.non_empty));
        j.field("has_name_table", a.has_name_table);
        j.key("signatures");
        j.begin_object();
        for (const auto& [sig, n] : a.signatures) j.field(sig, std::uint64_t(n));
        j.end_object();
        j.end_object();
    }
    j.end_array();
    j.end_object();
    return j.str() + "\n";
}

} // namespace ps2
