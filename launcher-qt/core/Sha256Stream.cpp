// FR : SHA-256 au fil de l'eau : Windows CNG sous Windows, OpenSSL ailleurs.
#include "core/Sha256Stream.hpp"

#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace dbzl {

#ifdef _WIN32
Sha256Stream::Sha256Stream() {
    // opened once, kept for the life of the program (thread safe)
    static const BCRYPT_ALG_HANDLE alg = [] {
        BCRYPT_ALG_HANDLE a = nullptr;
        return BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 ? a : nullptr;
    }();
    BCRYPT_HASH_HANDLE h = nullptr;
    ok_ = alg && BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    ctx_ = h;
}

Sha256Stream::~Sha256Stream() {
    if (ctx_) BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(ctx_));
}

bool Sha256Stream::update(const void* data, std::size_t n) {
    auto* p = static_cast<unsigned char*>(const_cast<void*>(data)); // (the API takes no const; it only reads)
    while (ok_ && n > 0) {
        const ULONG part = n > 0x40000000u ? 0x40000000u : static_cast<ULONG>(n); // ULONG is 32 bits
        ok_ = BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(ctx_), p, part, 0) >= 0;
        p += part;
        n -= part;
    }
    return ok_;
}

QByteArray Sha256Stream::finish() {
    QByteArray md(32, Qt::Uninitialized);
    ok_ = ok_ && BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(ctx_), reinterpret_cast<unsigned char*>(md.data()), 32, 0) >= 0;
    return ok_ ? md : QByteArray();
}
#else
Sha256Stream::Sha256Stream() {
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    ok_ = c && EVP_DigestInit_ex(c, EVP_sha256(), nullptr) == 1;
    ctx_ = c;
}

Sha256Stream::~Sha256Stream() { EVP_MD_CTX_free(static_cast<EVP_MD_CTX*>(ctx_)); }

bool Sha256Stream::update(const void* data, std::size_t n) {
    ok_ = ok_ && EVP_DigestUpdate(static_cast<EVP_MD_CTX*>(ctx_), data, n) == 1;
    return ok_;
}

QByteArray Sha256Stream::finish() {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    ok_ = ok_ && EVP_DigestFinal_ex(static_cast<EVP_MD_CTX*>(ctx_), md, &len) == 1 && len == 32;
    return ok_ ? QByteArray(reinterpret_cast<const char*>(md), 32) : QByteArray();
}
#endif

} // namespace dbzl
