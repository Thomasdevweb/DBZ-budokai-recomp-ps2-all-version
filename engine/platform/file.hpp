// Portable host file access. All OS-specific file code lives in file.cpp.
#pragma once

#include "core/source.hpp"

#include <cstdint>
#include <filesystem>
#include <span>

namespace ps2 {

// Read-only random-access host file.
class ReadOnlyFile final : public Source {
public:
    explicit ReadOnlyFile(const std::filesystem::path& path);
    ~ReadOnlyFile() override;
    ReadOnlyFile(const ReadOnlyFile&) = delete;
    ReadOnlyFile& operator=(const ReadOnlyFile&) = delete;

    std::uint64_t size() const override { return size_; }
    void read_at(std::uint64_t offset, std::span<std::uint8_t> out) const override;

private:
    void* handle_ = nullptr;
    std::uint64_t size_ = 0;
};

// Newly created file. Creation fails if the path already exists, so the
// engine never silently overwrites anything (including original data).
class NewFile {
public:
    explicit NewFile(const std::filesystem::path& path);
    ~NewFile();
    NewFile(const NewFile&) = delete;
    NewFile& operator=(const NewFile&) = delete;

    void write(std::span<const std::uint8_t> data);
    void close(); // flushes; throws IoError on failure

private:
    void* handle_ = nullptr;
    std::filesystem::path path_;
};

void write_new_file(const std::filesystem::path& path, std::span<const std::uint8_t> data);

} // namespace ps2
