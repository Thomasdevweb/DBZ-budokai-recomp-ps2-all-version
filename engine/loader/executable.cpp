// FR : Chargement de l'exécutable depuis une ISO ou un fichier ELF.
#include "loader/executable.hpp"

#include "core/error.hpp"
#include "formats/system_cnf.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

namespace ps2 {
namespace {

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path, std::string& name) {
    ReadOnlyFile file(path);
    if (file.size() >= 4) {
        auto magic = file.read_vec(0, 4);
        if (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F') {
            if (file.size() > kMaxElfBytes) throw FormatError("ELF too large");
            name = path.filename().string();
            return file.read_vec(0, static_cast<std::size_t>(file.size()));
        }
    }
    IsoImage iso(file);
    auto cnf_entry = iso.find("/SYSTEM.CNF");
    if (!cnf_entry || cnf_entry->size > 4096) throw FormatError("no usable SYSTEM.CNF in image");
    auto cnf = parse_system_cnf(iso.open(*cnf_entry).read_vec(0, cnf_entry->size));
    auto exe = iso.find(cnf.boot_path);
    if (!exe) throw FormatError("boot executable not found: " + cnf.boot_path);
    if (exe->size > kMaxElfBytes) throw FormatError("ELF too large");
    name = exe->path;
    return iso.open(*exe).read_vec(0, exe->size);
}

} // namespace

LoadedExecutable load_executable(const std::filesystem::path& path) {
    LoadedExecutable x;
    x.bytes = read_bytes(path, x.name);
    x.elf = parse_elf(x.bytes);
    bool found = false;
    for (std::size_t i = 0; i < x.elf.segments.size(); ++i) {
        const auto& s = x.elf.segments[i];
        if (s.type == kPtLoad && s.file_size > 0 && x.elf.entry >= s.vaddr && x.elf.entry - s.vaddr < s.file_size) {
            x.code_index = i;
            found = true;
        }
    }
    if (!found) throw FormatError("no loadable segment contains the entry point");
    return x;
}

} // namespace ps2
