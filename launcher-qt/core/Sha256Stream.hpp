// FR : SHA-256 au fil de l'eau : Windows CNG sous Windows, OpenSSL ailleurs (DEC-192).
// Streaming SHA-256. Both providers use the processor's SHA instructions.
// Windows has it in the system (bcrypt.dll), so the package needs no OpenSSL.
#pragma once

#include <QByteArray>

#include <cstddef>

namespace dbzl {

class Sha256Stream {
public:
    Sha256Stream();
    ~Sha256Stream();
    Sha256Stream(const Sha256Stream&) = delete;
    Sha256Stream& operator=(const Sha256Stream&) = delete;

    bool ok() const { return ok_; }              // false once any step failed
    bool update(const void* data, std::size_t n); // returns ok()
    QByteArray finish();                          // 32 bytes; empty on failure. Call once.

private:
    void* ctx_ = nullptr;
    bool ok_ = false;
};

} // namespace dbzl
