// FR : SHA-256 par OpenSSL (instructions SHA du processeur quand elles existent).
#include "core/FileHasher.hpp"

#include <QByteArray>
#include <QFile>

#include <openssl/evp.h>

#include <memory>

namespace dbzl {

HashResult sha256File(const QString& path, const ProgressFn& progress, const std::atomic_bool* cancel, qint64 blockSize) {
    HashResult r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = f.errorString();
        return r;
    }
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) {
        r.error = QStringLiteral("OpenSSL : SHA-256 indisponible");
        return r;
    }
    const qint64 total = f.size();
    QByteArray buf(blockSize, Qt::Uninitialized);
    qint64 done = 0;
    for (;;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            r.status = HashResult::Status::Cancelled;
            return r;
        }
        const qint64 n = f.read(buf.data(), buf.size());
        if (n < 0) {
            r.error = QStringLiteral("lecture : %1").arg(f.errorString());
            return r;
        }
        if (n == 0) break;
        if (EVP_DigestUpdate(ctx.get(), buf.constData(), static_cast<size_t>(n)) != 1) {
            r.error = QStringLiteral("OpenSSL : échec du calcul");
            return r;
        }
        done += n;
        if (progress) progress(done, total);
    }
    if (done != total) {
        r.error = QStringLiteral("taille lue (%1) différente de la taille du fichier (%2) : fichier modifié pendant la lecture ?")
                      .arg(done)
                      .arg(total);
        return r;
    }
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (EVP_DigestFinal_ex(ctx.get(), md, &len) != 1 || len != 32) {
        r.error = QStringLiteral("OpenSSL : échec du calcul");
        return r;
    }
    r.sha256 = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(md), 32).toHex());
    r.status = HashResult::Status::Ok;
    return r;
}

} // namespace dbzl
