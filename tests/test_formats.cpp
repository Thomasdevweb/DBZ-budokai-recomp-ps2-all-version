#include "test.hpp"

#include "iso_builder.hpp"
#include "analyzer/report.hpp"
#include "formats/afs.hpp"
#include "formats/elf.hpp"
#include "formats/system_cnf.hpp"

#include <cstring>

using namespace ps2;
using testiso::bytes;

namespace {

void put32(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v[off + std::size_t(i)] = std::uint8_t(x >> (8 * i));
}
void put16(std::vector<std::uint8_t>& v, std::size_t off, std::uint16_t x) {
    v[off] = std::uint8_t(x);
    v[off + 1] = std::uint8_t(x >> 8);
}

// Minimal EE executable: header + one PT_LOAD of 16 bytes, no sections.
std::vector<std::uint8_t> make_elf(std::uint32_t flags = 0x20924000) {
    std::vector<std::uint8_t> e(52 + 32 + 16, 0);
    std::memcpy(e.data(), "\x7f" "ELF", 4);
    e[4] = 1; e[5] = 1; e[6] = 1;
    put16(e, 16, 2);   // EXEC
    put16(e, 18, 8);   // MIPS
    put32(e, 20, 1);
    put32(e, 24, 0x100008);
    put32(e, 28, 52);  // phoff
    put32(e, 36, flags);
    put16(e, 40, 52);
    put16(e, 42, 32);
    put16(e, 44, 1);
    put16(e, 46, 40);
    std::size_t p = 52;
    put32(e, p, 1);          // PT_LOAD
    put32(e, p + 4, 84);     // offset
    put32(e, p + 8, 0x100000);
    put32(e, p + 16, 16);    // filesz
    put32(e, p + 20, 64);    // memsz
    put32(e, p + 24, 7);
    return e;
}

std::vector<std::uint8_t> make_afs() {
    // 2 entries: "#AMT" blob and one empty entry.
    std::vector<std::uint8_t> a(0x800 + 16, 0);
    std::memcpy(a.data(), "AFS\0", 4);
    put32(a, 4, 2);
    put32(a, 8, 0x800); put32(a, 12, 16);
    put32(a, 16, 0);    put32(a, 20, 0);
    std::memcpy(a.data() + 0x800, "#AMT", 4);
    return a;
}

} // namespace

TEST_CASE("system_cnf: parses PS2 boot configuration") {
    auto c = parse_system_cnf(bytes("BOOT2 = cdrom0:\\SLPS_251.74;1\r\nVER = 1.01\r\nVMODE = NTSC\r\n"));
    CHECK_EQ(c.boot_path, "/SLPS_251.74");
    CHECK_EQ(c.serial, "SLPS-25174");
    CHECK_EQ(c.version, "1.01");
    CHECK_EQ(c.video_mode, "NTSC");
    auto d = parse_system_cnf(bytes("boot2=cdrom0:\\DATA\\MAIN.ELF;1\n"));
    CHECK_EQ(d.boot_path, "/DATA/MAIN.ELF");
    CHECK_EQ(d.serial, "");
}

TEST_CASE("system_cnf: rejects malformed input") {
    CHECK_THROWS(FormatError, parse_system_cnf(bytes("VER = 1.00\n")));
    CHECK_THROWS(FormatError, parse_system_cnf(bytes("BOOT2 = host:\\X;1\n")));
    CHECK_THROWS(FormatError, parse_system_cnf(bytes("garbage line\n")));
    CHECK_THROWS(FormatError, parse_system_cnf(std::vector<std::uint8_t>(5000, 'A')));
    CHECK_THROWS(FormatError, parse_system_cnf(bytes("BOOT2 = cdrom0:\\A\x01;1\n")));
}

TEST_CASE("serial: product code extraction") {
    CHECK_EQ(serial_from_boot_name("SLUS_203.12").value_or(""), "SLUS-20312");
    CHECK(!serial_from_boot_name("MAIN.ELF").has_value());
    CHECK(!serial_from_boot_name("SLUS_2031.2X").has_value());
}

TEST_CASE("elf: parses EE executable") {
    auto e = parse_elf(make_elf());
    CHECK_EQ(e.entry, 0x100008u);
    CHECK(e.is_r5900);
    CHECK_EQ(e.segments.size(), 1u);
    CHECK_EQ(e.segments[0].mem_size, 64u);
    CHECK(!parse_elf(make_elf(0x00000000)).is_r5900);
}

TEST_CASE("elf: rejects malformed headers") {
    auto e = make_elf();
    CHECK_THROWS(FormatError, parse_elf(std::span(e).first(40)));
    auto bad_magic = e; bad_magic[1] = 'X';
    CHECK_THROWS(FormatError, parse_elf(bad_magic));
    auto be = e; be[5] = 2;
    CHECK_THROWS(FormatError, parse_elf(be));
    auto seg = e; put32(seg, 52 + 16, 0x10000); // filesz beyond file
    CHECK_THROWS(FormatError, parse_elf(seg));
    auto ph = e; put32(ph, 28, 0xfffffff0);     // phoff out of range
    CHECK_THROWS(FormatError, parse_elf(ph));
    auto mem = e; put32(mem, 52 + 20, 4);       // memsz < filesz
    CHECK_THROWS(FormatError, parse_elf(mem));
    auto wrap = e; put32(wrap, 52 + 8, 0xfffffff0); // vaddr + memsz wraps
    CHECK_THROWS(FormatError, parse_elf(wrap));
}

TEST_CASE("afs: parses archive and signatures") {
    auto a = make_afs();
    MemorySource src(a);
    CHECK(is_afs(src));
    auto afs = parse_afs(src);
    CHECK_EQ(afs.entries.size(), 2u);
    CHECK(!afs.has_name_table);
    CHECK_EQ(signature_of(src, afs.entries[0].offset, afs.entries[0].size), "#AMT");
    CHECK_EQ(signature_of(src, afs.entries[1].offset, afs.entries[1].size), "(empty)");
    std::vector<std::uint8_t> adx{0x80, 0x00, 0x00, 0x20};
    MemorySource s2(adx);
    CHECK_EQ(signature_of(s2, 0, 4), "80000020");
}

TEST_CASE("afs: rejects out-of-bounds entries and huge counts") {
    auto a = make_afs();
    put32(a, 12, 0x1000); // size past end
    MemorySource s1(a);
    CHECK_THROWS(FormatError, parse_afs(s1));
    auto b = make_afs();
    put32(b, 4, 0xffffffff);
    MemorySource s2(b);
    CHECK_THROWS(FormatError, parse_afs(s2));
    auto c = make_afs();
    put32(c, 4, 1000); // table larger than file
    MemorySource s3(c);
    CHECK_THROWS(FormatError, parse_afs(s3));
}

TEST_CASE("analyzer: end-to-end report on synthetic disc") {
    std::vector<testiso::File> files{
        {"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\SLUS_123.45;1\r\nVER = 1.00\r\nVMODE = PAL\r\n")},
        {"", "SLUS_123.45", make_elf()},
        {"USR", "DATA.AFS", make_afs()},
    };
    auto L = testiso::build(files);
    MemorySource src(L.image);
    AnalyzeOptions opt;
    opt.hash_image = true;
    auto r = analyze_image(src, "synthetic.iso", opt);
    CHECK(r.system_cnf.has_value());
    CHECK(r.boot_elf.has_value());
    if (r.boot_elf) CHECK_EQ(r.boot_elf->info.entry, 0x100008u);
    CHECK_EQ(r.archives.size(), 1u);
    if (!r.archives.empty()) {
        CHECK_EQ(r.archives[0].entries, 2u);
        CHECK_EQ(r.archives[0].non_empty, 1u);
    }
    CHECK_EQ(r.image_sha256.size(), 64u);
    CHECK(r.warnings.empty());
    auto json = report_to_json(r);
    CHECK(json.find("\"serial\": \"SLUS-12345\"") != std::string::npos);
    CHECK(json.find("\"kind\": \"boot-executable\"") != std::string::npos);
    CHECK(json.find("\"kind\": \"afs-archive\"") != std::string::npos);
}

TEST_CASE("analyzer: missing boot executable is a warning, not a crash") {
    std::vector<testiso::File> files{{"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\SLUS_999.99;1\n")}};
    auto L = testiso::build(files);
    MemorySource src(L.image);
    auto r = analyze_image(src, "x.iso", {});
    CHECK(!r.boot_elf.has_value());
    CHECK_EQ(r.warnings.size(), 2u);
}
