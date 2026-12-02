// FR : Lecture de SYSTEM.CNF : nom de l'exécutable de démarrage.
#include "formats/system_cnf.hpp"

#include "core/error.hpp"

#include <algorithm>
#include <cctype>

namespace ps2 {
namespace {

constexpr std::size_t kMaxSize = 4096;

std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

} // namespace

std::optional<std::string> serial_from_boot_name(const std::string& name) {
    std::string letters, digits;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isalpha(u) && digits.empty()) letters.push_back(static_cast<char>(std::toupper(u)));
        else if (std::isdigit(u)) digits.push_back(c);
        else if (c != '_' && c != '.' && c != '-') return std::nullopt;
    }
    if (letters.size() != 4 || digits.size() != 5) return std::nullopt;
    return letters + "-" + digits;
}

SystemCnf parse_system_cnf(std::span<const std::uint8_t> text) {
    if (text.size() > kMaxSize) throw FormatError("SYSTEM.CNF too large");
    SystemCnf cnf;
    std::string line;
    auto flush = [&] {
        std::string l = trim(line);
        line.clear();
        if (l.empty()) return;
        auto eq = l.find('=');
        if (eq == std::string::npos) throw FormatError("SYSTEM.CNF line without '='");
        std::string key = trim(l.substr(0, eq));
        for (auto& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        cnf.values[key] = trim(l.substr(eq + 1));
    };
    for (std::uint8_t b : text) {
        if (b == '\n' || b == '\r') { flush(); continue; }
        if (b == 0) break; // some discs pad with NULs
        if (b < 0x20 && b != '\t') throw FormatError("control character in SYSTEM.CNF");
        line.push_back(static_cast<char>(b));
    }
    flush();

    auto get = [&](const char* k) { auto it = cnf.values.find(k); return it == cnf.values.end() ? std::string{} : it->second; };
    cnf.boot2 = get("BOOT2");
    cnf.version = get("VER");
    cnf.video_mode = get("VMODE");
    if (cnf.boot2.empty()) throw FormatError("SYSTEM.CNF has no BOOT2 entry");

    // Expected form: cdrom0:\DIR\NAME.EXT;1
    std::string v = cnf.boot2;
    const std::string prefix = "cdrom0:";
    if (v.size() < prefix.size() ||
        !std::equal(prefix.begin(), prefix.end(), v.begin(),
                    [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); })) {
        throw FormatError("BOOT2 does not point to cdrom0:");
    }
    v = v.substr(prefix.size());
    if (auto semi = v.find(';'); semi != std::string::npos) v.resize(semi);
    for (auto& c : v) if (c == '\\') c = '/';
    if (v.empty() || v[0] != '/') v.insert(v.begin(), '/');
    cnf.boot_path = v;
    std::string base = v.substr(v.rfind('/') + 1);
    cnf.serial = serial_from_boot_name(base).value_or("");
    return cnf;
}

} // namespace ps2
