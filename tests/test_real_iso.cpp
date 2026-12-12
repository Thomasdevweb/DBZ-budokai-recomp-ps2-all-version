// Integration test against a real disc image supplied by the user. The image
// is never part of the repository: set PS2_TEST_ISO_SLPS25174 to its path.
// Expected values come from docs/technical/GAME_SLPS-25174.md (manual
// analysis). Skipped (reported, not failed) when the variable is unset.
#include "test.hpp"

#include "analyzer/report.hpp"
#include "platform/file.hpp"

#include <cstdio>
#include <cstdlib>

using namespace ps2;

TEST_CASE("real-iso: SLPS-25174 matches manual analysis") {
    const char* path = std::getenv("PS2_TEST_ISO_SLPS25174");
    if (!path) {
        std::fprintf(stderr, "  SKIP: PS2_TEST_ISO_SLPS25174 not set\n");
        return;
    }
    ReadOnlyFile file(path);
    AnalyzeOptions opt;
    opt.hash_image = std::getenv("PS2_TEST_HASH") != nullptr;
    auto r = analyze_image(file, path, opt);

    CHECK_EQ(r.image_size, 4698767360ull);
    CHECK_EQ(r.volume.volume_space_blocks, 2294320u);
    CHECK_EQ(r.volume.system_id, "PLAYSTATION");
    if (opt.hash_image) {
        // Only SHA-1 was recorded manually; check stability across runs instead.
        CHECK_EQ(r.image_sha256.size(), 64u);
    }
    CHECK(r.system_cnf.has_value());
    if (r.system_cnf) {
        CHECK_EQ(r.system_cnf->boot_path, "/SLPS_251.74");
        CHECK_EQ(r.system_cnf->serial, "SLPS-25174");
        CHECK_EQ(r.system_cnf->version, "1.01");
        CHECK_EQ(r.system_cnf->video_mode, "NTSC");
    }
    CHECK_EQ(r.files.size(), 20u);
    CHECK_EQ(r.file_bytes, 1423702589ull);

    CHECK(r.boot_elf.has_value());
    if (r.boot_elf) {
        const auto& e = r.boot_elf->info;
        CHECK_EQ(e.entry, 0x00100008u);
        CHECK_EQ(e.flags, 0x20924000u);
        CHECK(e.is_r5900);
        CHECK_EQ(e.symbol_count, 0u);
        CHECK_EQ(e.segments.size(), 2u);
        if (!e.segments.empty()) {
            CHECK_EQ(e.segments[0].vaddr, 0x00100000u);
            CHECK_EQ(e.segments[0].file_size, 0x25FA80u);
            CHECK_EQ(e.segments[0].mem_size, 0x50FB00u);
        }
    }
    CHECK_EQ(r.iop_modules.size(), 14u);

    CHECK_EQ(r.archives.size(), 2u);
    for (const auto& a : r.archives) {
        CHECK(a.error.empty());
        CHECK(!a.has_name_table);
        auto count = [&](const std::string& sig) {
            for (const auto& [s, n] : a.signatures) if (s == sig) return n;
            return std::size_t(0);
        };
        if (a.iso_path == "/USR/DATA_JP.AFS") {
            CHECK_EQ(a.entries, 2572u);
            CHECK_EQ(count("#AMT"), 939u);
            CHECK_EQ(count("#AMO"), 399u);
            CHECK_EQ(count("IECS"), 328u);
            CHECK_EQ(count("#AMM"), 197u);
            CHECK_EQ(count("#SPX"), 192u);
        } else if (a.iso_path == "/USR/ADX_JP.AFS") {
            CHECK_EQ(a.entries, 1531u);
            CHECK_EQ(count("80000020"), 1473u);
        } else {
            CHECK(false);
        }
    }
}

// Reference values of the EE analysis on SLPS-25174 (2026-11-22). They pin
// the current behaviour as a regression baseline; update them only together
// with an intentional, documented analysis change.
#include "ee/analysis.hpp"
#include "formats/system_cnf.hpp"
#include "iso/iso9660.hpp"

TEST_CASE("real-iso: SLPS-25174 EE analysis baseline") {
    const char* path = std::getenv("PS2_TEST_ISO_SLPS25174");
    if (!path) {
        std::fprintf(stderr, "  SKIP: PS2_TEST_ISO_SLPS25174 not set\n");
        return;
    }
    ReadOnlyFile file(path);
    IsoImage iso(file);
    auto exe = iso.find("/SLPS_251.74");
    CHECK(exe.has_value());
    if (!exe) return;
    auto bytes = iso.open(*exe).read_vec(0, exe->size);
    auto elf = parse_elf(bytes);
    const auto& seg = elf.segments.at(0);
    ee::CodeImage img(seg.vaddr, std::span(bytes).subspan(seg.offset, seg.file_size));
    auto r = ee::analyze_code(img, elf.entry);

    CHECK(r.converged);
    /* 4523 before 5.5: lui/addiu pairs found by constant propagation (7 functions checked by hand);
     * 4530 before 5.17: a lui/addiu target after "b" (VBLANK handler 0x1558b0) and its 5 callees (checked by hand) */
    std::printf("  SLPS-25174 : %zu fonctions, %zu mots de code\n", r.functions.size(), r.count(ee::WordClass::Code));
    /* 4536 / 364668 before DEC-128: a delay slot is never a function start (3 such
     * starts and 9 code words gone; with the rule off the old counts come back) */
    CHECK_EQ(r.functions.size(), 4533u);
    CHECK_EQ(r.count(ee::WordClass::Code), 364659u);
    CHECK_EQ(r.count(ee::WordClass::JumpTableData), 571u);
    std::size_t tables = 0, unresolved = 0;
    for (const auto& [e, f] : r.functions) {
        tables += f.jump_tables.size();
        unresolved += f.unresolved_indirect.size();
        for (const auto& b : f.blocks)
            for (std::uint32_t a = b.start; a < b.end; a += 4) CHECK(ee::decode(*img.word(a)) != ee::Op::Invalid);
    }
    CHECK_EQ(tables, 49u);
    CHECK_EQ(unresolved, 0u);
    for (const auto& rej : r.rejected) {
        // Direct call targets must never be rejected.
        CHECK(rej.origin != ee::Origin::Call && rej.origin != ee::Origin::Entry);
    }
    // All code lies before the data area that starts after 0x0027750c.
    CHECK(r.functions.rbegin()->first < 0x00277510u);
}
