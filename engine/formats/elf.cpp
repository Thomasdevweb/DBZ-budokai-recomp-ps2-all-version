// FR : Lecture de l'exécutable ELF PS2 (segments, point d'entrée).
#include "formats/elf.hpp"

#include "core/byte_reader.hpp"

namespace ps2 {
namespace {

constexpr std::uint16_t kMaxHeaders = 256;
constexpr std::uint32_t kEfMipsMachMask = 0x00ff0000;
constexpr std::uint32_t kEfMipsMach5900 = 0x00920000;
constexpr std::uint32_t kShtSymtab = 2;

} // namespace

ElfInfo parse_elf(std::span<const std::uint8_t> data) {
    ByteReader r(data);
    if (!r.contains(0, 52)) throw FormatError("ELF header truncated");
    if (r.u8(0) != 0x7f || r.str(1, 3) != "ELF") throw FormatError("not an ELF file");
    if (r.u8(4) != 1) throw FormatError("not ELF32");
    if (r.u8(5) != 1) throw FormatError("not little-endian ELF");

    ElfInfo info;
    info.type = r.u16le(16);
    info.machine = r.u16le(18);
    info.entry = r.u32le(24);
    std::uint32_t phoff = r.u32le(28);
    std::uint32_t shoff = r.u32le(32);
    info.flags = r.u32le(36);
    std::uint16_t phentsize = r.u16le(42), phnum = r.u16le(44);
    std::uint16_t shentsize = r.u16le(46), shnum = r.u16le(48), shstrndx = r.u16le(50);
    if (info.machine != 8) throw FormatError("ELF machine is not MIPS");
    info.is_r5900 = (info.flags & kEfMipsMachMask) == kEfMipsMach5900;

    if (phnum > kMaxHeaders || shnum > kMaxHeaders) throw FormatError("too many ELF headers");
    if (phnum && phentsize < 32) throw FormatError("bad program header size");
    if (shnum && shentsize < 40) throw FormatError("bad section header size");
    r.require(phoff, std::size_t(phnum) * phentsize, "program headers");
    r.require(shoff, std::size_t(shnum) * shentsize, "section headers");

    for (std::uint16_t i = 0; i < phnum; ++i) {
        std::size_t p = phoff + std::size_t(i) * phentsize;
        ElfSegment s{r.u32le(p), r.u32le(p + 4), r.u32le(p + 8), r.u32le(p + 16), r.u32le(p + 20), r.u32le(p + 24)};
        if (s.type == kPtLoad) {
            r.require(s.offset, s.file_size, "loadable segment data");
            if (s.mem_size < s.file_size) throw FormatError("segment mem_size < file_size");
            if (std::uint64_t(s.vaddr) + s.mem_size > 0x1'0000'0000ull) throw FormatError("segment wraps address space");
        }
        info.segments.push_back(s);
    }

    std::span<const std::uint8_t> strtab;
    if (shnum && shstrndx < shnum) {
        std::size_t p = shoff + std::size_t(shstrndx) * shentsize;
        std::uint32_t off = r.u32le(p + 16), size = r.u32le(p + 20);
        strtab = r.sub(off, size);
    }
    for (std::uint16_t i = 0; i < shnum; ++i) {
        std::size_t p = shoff + std::size_t(i) * shentsize;
        ElfSection s;
        std::uint32_t name_off = r.u32le(p);
        s.type = r.u32le(p + 4);
        s.flags = r.u32le(p + 8);
        s.addr = r.u32le(p + 12);
        s.offset = r.u32le(p + 16);
        s.size = r.u32le(p + 20);
        if (name_off < strtab.size()) {
            std::size_t end = name_off;
            while (end < strtab.size() && strtab[end] != 0) ++end;
            s.name.assign(reinterpret_cast<const char*>(strtab.data()) + name_off, end - name_off);
        }
        if (s.type == kShtSymtab) {
            std::uint32_t entsize = r.u32le(p + 36);
            if (s.size && entsize >= 16) {
                r.require(s.offset, s.size, "symbol table");
                std::size_t n = s.size / entsize;
                info.symbol_count += n > 0 ? n - 1 : 0;
            }
        }
        info.sections.push_back(std::move(s));
    }
    return info;
}

} // namespace ps2
