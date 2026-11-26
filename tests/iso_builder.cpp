#include "iso_builder.hpp"

#include <cstring>
#include <map>
#include <stdexcept>

namespace testiso {
namespace {

constexpr std::size_t S = 2048;

void put_u16_le(std::vector<std::uint8_t>& v, std::size_t off, std::uint16_t x) {
    v[off] = std::uint8_t(x);
    v[off + 1] = std::uint8_t(x >> 8);
}

void put_u32_le(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v[off + std::size_t(i)] = std::uint8_t(x >> (8 * i));
}

void put_u32_be(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v[off + std::size_t(i)] = std::uint8_t(x >> (24 - 8 * i));
}

void put_str(std::vector<std::uint8_t>& v, std::size_t off, const std::string& s, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) v[off + i] = i < s.size() ? std::uint8_t(s[i]) : ' ';
}

// Appends a directory record to dir (inside one sector); returns its offset in dir.
std::size_t add_record(std::vector<std::uint8_t>& dir, std::size_t& pos, std::uint32_t lba, std::uint32_t size,
                       bool is_dir, const std::string& name) {
    std::size_t len = 33 + name.size();
    if (len % 2) ++len;
    if (pos + len > S) throw std::runtime_error("test builder: directory exceeds one sector");
    std::size_t at = pos;
    dir[at] = std::uint8_t(len);
    put_u32_le(dir, at + 2, lba);
    put_u32_be(dir, at + 6, lba);
    put_u32_le(dir, at + 10, size);
    put_u32_be(dir, at + 14, size);
    dir[at + 25] = is_dir ? 2 : 0;
    put_u16_le(dir, at + 28, 1);
    dir[at + 32] = std::uint8_t(name.size());
    std::memcpy(dir.data() + at + 33, name.data(), name.size());
    pos += len;
    return at;
}

} // namespace

std::vector<std::uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }

void put_u32_both(std::vector<std::uint8_t>& img, std::size_t off, std::uint32_t v) {
    put_u32_le(img, off, v);
    put_u32_be(img, off + 4, v);
}

Layout build(const std::vector<File>& files, const std::string& system_id) {
    // Sector map: 0-15 system area, 16 PVD, 17 terminator, 18 root, 19 subdir, 20+ data.
    Layout L;
    L.root_lba = 18;
    const std::uint32_t sub_lba = 19;
    std::uint32_t next = 20;
    std::string subdir;
    for (const auto& f : files) {
        if (!f.dir.empty()) {
            if (!subdir.empty() && subdir != f.dir) throw std::runtime_error("test builder: one subdirectory max");
            subdir = f.dir;
        }
        L.file_lbas.push_back(next);
        next += std::uint32_t((f.data.size() + S - 1) / S);
    }
    const std::uint32_t total = next;
    L.image.assign(std::size_t(total) * S, 0);
    auto& img = L.image;

    // PVD
    std::size_t p = 16 * S;
    img[p] = 1;
    std::memcpy(&img[p + 1], "CD001", 5);
    img[p + 6] = 1;
    put_str(img, p + 8, system_id, 32);
    put_str(img, p + 40, "TESTVOL", 32);
    put_u32_le(img, p + 80, total);
    put_u32_be(img, p + 84, total);
    put_u16_le(img, p + 128, 2048);
    img[p + 156] = 34;
    put_u32_le(img, p + 156 + 2, L.root_lba);
    put_u32_be(img, p + 156 + 6, L.root_lba);
    put_u32_le(img, p + 156 + 10, S);
    put_u32_be(img, p + 156 + 14, S);
    img[p + 156 + 25] = 2;
    // Terminator
    img[17 * S] = 255;
    std::memcpy(&img[17 * S + 1], "CD001", 5);

    std::vector<std::uint8_t> root(S, 0), sub(S, 0);
    std::size_t rp = 0, sp = 0;
    add_record(root, rp, L.root_lba, S, true, std::string(1, '\0'));
    add_record(root, rp, L.root_lba, S, true, std::string(1, '\1'));
    std::size_t sub_rec = 0;
    if (!subdir.empty()) {
        sub_rec = add_record(root, rp, sub_lba, S, true, subdir);
        add_record(sub, sp, sub_lba, S, true, std::string(1, '\0'));
        add_record(sub, sp, L.root_lba, S, true, std::string(1, '\1'));
    }
    std::vector<std::size_t> rec_in_dir;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        auto& d = f.dir.empty() ? root : sub;
        auto& pos = f.dir.empty() ? rp : sp;
        std::size_t at = add_record(d, pos, L.file_lbas[i], std::uint32_t(f.data.size()), false, f.name + ";1");
        L.record_offsets.push_back((f.dir.empty() ? L.root_lba : sub_lba) * S + at);
        if (!f.data.empty()) std::memcpy(&img[std::size_t(L.file_lbas[i]) * S], f.data.data(), f.data.size());
    }
    std::memcpy(&img[L.root_lba * S], root.data(), S);
    if (!subdir.empty()) {
        std::memcpy(&img[sub_lba * S], sub.data(), S);
        L.subdir_record_offset = L.root_lba * S + sub_rec;
    }
    return L;
}

} // namespace testiso
