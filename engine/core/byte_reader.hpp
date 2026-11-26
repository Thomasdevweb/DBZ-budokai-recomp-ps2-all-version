// Bounds-checked little/big-endian reads over an immutable byte span.
// Every access is validated; out-of-range reads throw FormatError.
#pragma once

#include "core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ps2 {

class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) : data_(data) {}

    std::size_t size() const { return data_.size(); }
    std::span<const std::uint8_t> bytes() const { return data_; }

    // True if [offset, offset + length) lies inside the buffer (overflow-safe).
    bool contains(std::size_t offset, std::size_t length) const {
        return offset <= data_.size() && length <= data_.size() - offset;
    }

    void require(std::size_t offset, std::size_t length, const char* what) const {
        if (!contains(offset, length)) {
            throw FormatError(std::string("read out of bounds: ") + what);
        }
    }

    std::uint8_t u8(std::size_t offset) const {
        require(offset, 1, "u8");
        return data_[offset];
    }

    std::uint16_t u16le(std::size_t offset) const {
        require(offset, 2, "u16le");
        return static_cast<std::uint16_t>(data_[offset] | (data_[offset + 1] << 8));
    }

    std::uint32_t u32le(std::size_t offset) const {
        require(offset, 4, "u32le");
        return static_cast<std::uint32_t>(data_[offset]) |
               (static_cast<std::uint32_t>(data_[offset + 1]) << 8) |
               (static_cast<std::uint32_t>(data_[offset + 2]) << 16) |
               (static_cast<std::uint32_t>(data_[offset + 3]) << 24);
    }

    std::uint32_t u32be(std::size_t offset) const {
        require(offset, 4, "u32be");
        return (static_cast<std::uint32_t>(data_[offset]) << 24) |
               (static_cast<std::uint32_t>(data_[offset + 1]) << 16) |
               (static_cast<std::uint32_t>(data_[offset + 2]) << 8) |
               static_cast<std::uint32_t>(data_[offset + 3]);
    }

    std::span<const std::uint8_t> sub(std::size_t offset, std::size_t length) const {
        require(offset, length, "sub-span");
        return data_.subspan(offset, length);
    }

    // Raw bytes as text (no encoding conversion).
    std::string str(std::size_t offset, std::size_t length) const {
        auto s = sub(offset, length);
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    }

private:
    std::span<const std::uint8_t> data_;
};

// Removes trailing spaces and NULs (ISO 9660 a-/d-characters padding).
inline std::string trim_padding(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    return s;
}

} // namespace ps2
