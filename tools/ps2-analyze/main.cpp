// FR : Outil ps2-analyze : analyse d'une ISO en lecture seule, extraction facultative.
// ps2-analyze: read-only analysis of a PS2 disc image, optional extraction.
//
//   ps2-analyze <image.iso> [--report out.json] [--sha256] [--extract <dir>]
//
// The image is opened read-only. Extraction refuses non-empty directories
// and never overwrites files.
#include "analyzer/report.hpp"
#include "extractor/extract.hpp"
#include "platform/file.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

namespace {

int usage() {
    std::fprintf(stderr, "usage: ps2-analyze <image.iso> [--report out.json] [--sha256] [--extract <dir>]\n");
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path image, report_path, extract_dir;
    ps2::AnalyzeOptions opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sha256") opt.hash_image = true;
        else if (a == "--report" && i + 1 < argc) report_path = argv[++i];
        else if (a == "--extract" && i + 1 < argc) extract_dir = argv[++i];
        else if (!a.empty() && a[0] == '-') return usage();
        else if (image.empty()) image = a;
        else return usage();
    }
    if (image.empty()) return usage();

    try {
        ps2::ReadOnlyFile file(image);
        auto report = ps2::analyze_image(file, image.string(), opt);
        std::string json = ps2::report_to_json(report);
        if (report_path.empty()) {
            std::fwrite(json.data(), 1, json.size(), stdout);
        } else {
            ps2::write_new_file(report_path, std::span(reinterpret_cast<const std::uint8_t*>(json.data()), json.size()));
            std::fprintf(stderr, "report written: %s\n", report_path.string().c_str());
        }
        if (!extract_dir.empty()) {
            ps2::IsoImage iso(file);
            auto manifest = ps2::extract_all(iso, extract_dir);
            ps2::write_manifest(manifest, extract_dir);
            std::fprintf(stderr, "extracted %zu files to %s\n", manifest.size(), extract_dir.string().c_str());
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
