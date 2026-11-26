// Abstract read-only random-access byte source (host file, file inside an
// ISO, in-memory buffer). Lets parsers work without loading whole files.
#pragma once

#include "core/error.hpp"

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ps2 {

class Source {
public:
    virtual ~Source() = default;
    virtual std::uint64_t size() const = 0;
    // Must throw FormatError if [offset, offset+out.size()) exceeds size().
    virtual void read_at(std::uint64_t offset, std::span<std::uint8_t> out) const = 0;

    bool contains(std::uint64_t offset, std::uint64_t length) const {
        return offset <= size() && length <= size() - offset;
    }

    std::vector<std::uint8_t> read_vec(std::uint64_t offset, std::size_t length) const {
        std::vector<std::uint8_t> v(length);
        read_at(offset, v);
        return v;
    }
};

class MemorySource final : public Source {
public:
    explicit MemorySource(std::span<const std::uint8_t> data) : data_(data) {}
    std::uint64_t size() const override { return data_.size(); }
    void read_at(std::uint64_t offset, std::span<std::uint8_t> out) const override {
        if (!contains(offset, out.size())) throw FormatError("memory source read out of bounds");
        if (!out.empty()) std::memcpy(out.data(), data_.data() + offset, out.size());
    }

private:
    std::span<const std::uint8_t> data_;
};

} // namespace ps2
