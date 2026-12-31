// FR : empreinte SHA-256 d'une ISO pour le lanceur SDL (DEC-177).
#include "launcher_games.h"

#include "core/sha256.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

extern "C" int lc_sha256_file(const char* path, char hex[65], int (*step)(void*, unsigned long long), void* user) try {
    hex[0] = 0;
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> f(std::fopen(path, "rb"), std::fclose);
    if (!f) return 0;
    std::setvbuf(f.get(), nullptr, _IONBF, 0);
    std::vector<std::uint8_t> buf(std::size_t{4} << 20);
    ps2::Sha256 h;
    unsigned long long done = 0;
    for (;;) {
        const std::size_t n = std::fread(buf.data(), 1, buf.size(), f.get());
        if (n) h.update({buf.data(), n});
        done += n;
        if (step && !step(user, done)) return 0;
        if (n < buf.size()) break;
    }
    if (std::ferror(f.get())) return 0;
    const std::string s = ps2::Sha256::hex(h.finish());
    std::memcpy(hex, s.c_str(), 65);
    return 1;
} catch (...) {
    return 0;
}
