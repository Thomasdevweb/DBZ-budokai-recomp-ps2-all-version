// SYSTEM.CNF: PS2 boot configuration ("BOOT2 = cdrom0:\SLUS_123.45;1").
#pragma once

#include <map>
#include <optional>
#include <span>
#include <string>
#include <cstdint>

namespace ps2 {

struct SystemCnf {
    std::map<std::string, std::string> values; // raw key/value pairs, keys upper-case
    std::string boot2;      // full BOOT2 value
    std::string boot_path;  // ISO path of the executable, e.g. "/SLPS_251.74"
    std::string serial;     // "SLPS-25174" when derivable, else empty
    std::string version;    // VER
    std::string video_mode; // VMODE (NTSC/PAL)
};

// Throws FormatError on oversized or structurally invalid input.
SystemCnf parse_system_cnf(std::span<const std::uint8_t> text);

// "SLPS_251.74" -> "SLPS-25174"; nullopt if the name does not look like a
// product code (4 letters + 5 digits).
std::optional<std::string> serial_from_boot_name(const std::string& name);

} // namespace ps2
