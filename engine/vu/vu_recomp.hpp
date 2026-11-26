// Static recompilation of VU1 microprograms to C (DEC-017).
//
// An image is a run of instructions loaded at a micro-memory address by
// contiguous VIF MPG commands. Each image becomes one C function
// `void name(Ps2Vu* v, uint32_t pc)` that starts at byte address pc and
// returns at the end of the program (E bit + delay slot) or when it stops
// on an unsupported case (counted in Ps2Vu.unsupported). The generated code
// uses runtime/ps2_vu1.h only.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ps2::vu {

struct Image {
    std::string name;            // C identifier
    std::uint32_t base = 0;      // byte address in micro memory (multiple of 8)
    std::vector<std::uint8_t> code;
    std::uint32_t source = 0;    // where it was found (virtual address of the first MPG code), informative
};

struct Stats {
    std::size_t images = 0, pairs = 0;
    std::size_t rejected_pairs = 0;                      // pairs that stop the program when reached
    std::map<std::string, std::size_t> mnemonics;        // every upper/lower mnemonic used
    std::map<std::string, std::size_t> rejected;         // reason -> count
    std::size_t stall_cycles = 0;                        // FMAC stalls estimated at recompilation
    std::vector<std::string> rejected_sites;             // "image+pc: text (reason)", first 64
};

// VIF MPG commands found in a byte range of guest memory (e.g. an ELF
// segment). Each MPG's data must decode completely; consecutive MPGs at
// contiguous micro addresses (separated by at most one quadword of other
// VIF codes) form one image. Identical images are kept once.
std::vector<Image> scan_mpg(const std::uint8_t* data, std::size_t size, std::uint32_t vaddr);

// C source of one image (function only).
std::string emit_image(const Image& im, Stats& st);
// Whole translation unit: functions, code arrays, and the table
//   const Ps2VuImage ps2_vu1_images[]; const size_t ps2_vu1_image_count;
std::string emit_module(const std::vector<Image>& images, Stats& st);
// Same module as `parts` C files compiled separately (in parallel) and linked
// together: image functions get external linkage, part 0 holds their
// prototypes, the code arrays and the table. parts == 1 gives emit_module().
std::vector<std::string> emit_module_parts(const std::vector<Image>& images, std::size_t parts, Stats& st);

} // namespace ps2::vu
