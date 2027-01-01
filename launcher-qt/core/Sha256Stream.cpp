// FR : SHA-256 au fil de l'eau : Windows CNG sous Windows, instructions ARM sous Android, OpenSSL ailleurs.
#include "core/Sha256Stream.hpp"

#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#elif defined(__ANDROID__)
#include <QCryptographicHash>

#include <arm_neon.h>
#include <asm/hwcap.h>
#include <cstring>
#include <sys/auxv.h>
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
#elif defined(__ANDROID__)
// Android (DEC-203): no OpenSSL in the package. The SHA-256 instructions of
// the ARMv8 processor; without them, Qt's own code.
namespace {
struct ArmSha {
    std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::uint64_t size = 0;
    unsigned char rest[64];
    std::size_t held = 0;
};
struct State {
    bool arm = (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
    ArmSha a;
    QCryptographicHash q{QCryptographicHash::Sha256};
};

alignas(16) const std::uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

__attribute__((target("sha2"))) void blocks(std::uint32_t* h, const unsigned char* p, std::size_t n) {
    uint32x4_t abcd = vld1q_u32(h), efgh = vld1q_u32(h + 4);
    for (; n > 0; --n, p += 64) {
        const uint32x4_t a0 = abcd, e0 = efgh;
        uint32x4_t w[4];
        for (int i = 0; i < 4; ++i) w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
        for (int i = 0; i < 16; ++i) {
            const uint32x4_t k = vaddq_u32(w[i & 3], vld1q_u32(K + 4 * i));
            const uint32x4_t t = abcd;
            abcd = vsha256hq_u32(abcd, efgh, k);
            efgh = vsha256h2q_u32(efgh, t, k);
            if (i < 12) w[i & 3] = vsha256su1q_u32(vsha256su0q_u32(w[i & 3], w[(i + 1) & 3]), w[(i + 2) & 3], w[(i + 3) & 3]);
        }
        abcd = vaddq_u32(abcd, a0);
        efgh = vaddq_u32(efgh, e0);
    }
    vst1q_u32(h, abcd);
    vst1q_u32(h + 4, efgh);
}

void add(ArmSha& s, const unsigned char* p, std::size_t n) {
    s.size += n;
    if (s.held) {
        const std::size_t k = std::min(n, 64 - s.held);
        std::memcpy(s.rest + s.held, p, k);
        s.held += k;
        p += k;
        n -= k;
        if (s.held < 64) return;
        blocks(s.h, s.rest, 1);
        s.held = 0;
    }
    blocks(s.h, p, n / 64);
    s.held = n % 64;
    std::memcpy(s.rest, p + n - s.held, s.held);
}
} // namespace

Sha256Stream::Sha256Stream() {
    ctx_ = new State;
    ok_ = true;
}

Sha256Stream::~Sha256Stream() { delete static_cast<State*>(ctx_); }

bool Sha256Stream::update(const void* data, std::size_t n) {
    auto* s = static_cast<State*>(ctx_);
    if (n == 0) return ok_;
    if (s->arm) add(s->a, static_cast<const unsigned char*>(data), n);
    else s->q.addData(QByteArrayView(static_cast<const char*>(data), qsizetype(n)));
    return ok_;
}

QByteArray Sha256Stream::finish() {
    auto* s = static_cast<State*>(ctx_);
    if (!s->arm) return s->q.result();
    const std::uint64_t bits = s->a.size * 8;
    unsigned char pad[72] = {0x80};
    const std::size_t z = (s->a.held < 56 ? 56 : 120) - s->a.held;
    for (int i = 0; i < 8; ++i) pad[z + std::size_t(i)] = static_cast<unsigned char>(bits >> (56 - 8 * i));
    add(s->a, pad, z + 8);
    QByteArray md(32, Qt::Uninitialized);
    for (int i = 0; i < 32; ++i) md[i] = char(s->a.h[i / 4] >> (24 - 8 * (i % 4)));
    return md;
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
