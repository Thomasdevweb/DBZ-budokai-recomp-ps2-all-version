// FR : Variantes de code connues (DEC-130) : tables d'immédiats de remplacement,
//      appliquées seulement si l'exécutable correspond mot pour mot.
// Known code variants (DEC-130). Each table lists instruction words of one
// executable and the word that replaces each of them when the runtime selects
// the variant (Ps2Ctx.variant & bit). A table is used only if every listed
// word matches the executable (another disc or version: no variant at all).
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps2::recomp {

struct KnownVariantWord {
    std::uint32_t addr, word, alt;
    std::uint16_t lo; // LUI only: low bits of the constant
};

struct KnownVariant {
    const char* name;
    std::uint32_t bit;
    const KnownVariantWord* words;
    std::size_t count;
};

// Dragon Ball Z Budokai PAL (SLES-51233): 60 Hz timing (immediates of the US
// version, SLUS-20591), built by tools/dbz_pal60.py.
inline constexpr KnownVariantWord kDbzPal60[] = {
#include "dbz_budokai/dbz_pal60.inc"
};

// Budokai 2 and 3 PAL (DEC-212): the 60 Hz branch of their own code, built by
// tools/dbz23_pal60.py.
inline constexpr KnownVariantWord kDbz2Pal60[] = {
#include "dbz_budokai/dbz_pal60_SLES-51839.inc"
};
inline constexpr KnownVariantWord kDbz3Pal60[] = {
#include "dbz_budokai/dbz_pal60_SLES-52730.inc"
};
inline constexpr KnownVariantWord kDbz3CollectorPal60[] = {
#include "dbz_budokai/dbz_pal60_SLES-53346.inc"
};

inline constexpr KnownVariant kKnownVariants[] = {
    {"pal60", 1u, kDbzPal60, sizeof kDbzPal60 / sizeof kDbzPal60[0]},
    {"pal60", 1u, kDbz2Pal60, sizeof kDbz2Pal60 / sizeof kDbz2Pal60[0]},
    {"pal60", 1u, kDbz3Pal60, sizeof kDbz3Pal60 / sizeof kDbz3Pal60[0]},
    {"pal60", 1u, kDbz3CollectorPal60, sizeof kDbz3CollectorPal60 / sizeof kDbz3CollectorPal60[0]},
};

} // namespace ps2::recomp
