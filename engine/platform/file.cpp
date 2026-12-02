// FR : Fichiers : différences Windows / Linux isolées ici.
#include "platform/file.hpp"

#include "core/error.hpp"

#include <cstdio>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#endif

namespace ps2 {
namespace {

std::FILE* open_file(const std::filesystem::path& path, bool write_exclusive) {
#ifdef _WIN32
    std::FILE* f = nullptr;
    if (!write_exclusive) {
        _wfopen_s(&f, path.c_str(), L"rb");
        return f;
    }
    // "x" is a UCRT mode: msvcrt.dll (MinGW 32-bit) refuses it, _O_EXCL works with both
    int fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return nullptr;
    f = _wfdopen(fd, L"wb");
    if (!f) _close(fd);
    return f;
#else
    return std::fopen(path.c_str(), write_exclusive ? "wbx" : "rb");
#endif
}

bool seek64(std::FILE* f, std::uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

} // namespace

ReadOnlyFile::ReadOnlyFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) throw IoError("not a regular file: " + path.string());
    size_ = std::filesystem::file_size(path, ec);
    if (ec) throw IoError("cannot stat file: " + path.string());
    std::FILE* f = open_file(path, false);
    if (!f) throw IoError("cannot open file: " + path.string());
    handle_ = f;
}

ReadOnlyFile::~ReadOnlyFile() {
    if (handle_) std::fclose(static_cast<std::FILE*>(handle_));
}

void ReadOnlyFile::read_at(std::uint64_t offset, std::span<std::uint8_t> out) const {
    if (!contains(offset, out.size())) throw FormatError("file read beyond end of file");
    if (out.empty()) return;
    auto* f = static_cast<std::FILE*>(handle_);
    if (!seek64(f, offset)) throw IoError("seek failed");
    if (std::fread(out.data(), 1, out.size(), f) != out.size()) throw IoError("short read");
}

NewFile::NewFile(const std::filesystem::path& path) : path_(path) {
    std::FILE* f = open_file(path, true);
    if (!f) throw IoError("cannot create file (already exists or not writable): " + path.string());
    handle_ = f;
}

NewFile::~NewFile() {
    if (handle_) std::fclose(static_cast<std::FILE*>(handle_));
}

void NewFile::write(std::span<const std::uint8_t> data) {
    if (!handle_) throw IoError("write after close: " + path_.string());
    if (data.empty()) return;
    if (std::fwrite(data.data(), 1, data.size(), static_cast<std::FILE*>(handle_)) != data.size()) {
        throw IoError("write failed: " + path_.string());
    }
}

void NewFile::close() {
    if (!handle_) return;
    int rc = std::fclose(static_cast<std::FILE*>(handle_));
    handle_ = nullptr;
    if (rc != 0) throw IoError("close failed: " + path_.string());
}

void write_new_file(const std::filesystem::path& path, std::span<const std::uint8_t> data) {
    NewFile f(path);
    f.write(data);
    f.close();
}

} // namespace ps2
