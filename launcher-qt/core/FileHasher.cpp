// FR : SHA-256 d'un fichier (instructions SHA du processeur quand elles existent).
#include "core/FileHasher.hpp"

#include "core/Sha256Stream.hpp"

#include <QByteArray>
#include <QFile>

namespace dbzl {

HashResult sha256File(const QString& path, const ProgressFn& progress, const std::atomic_bool* cancel, qint64 blockSize) {
    HashResult r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = f.errorString();
        return r;
    }
    Sha256Stream hash;
    if (!hash.ok()) {
        r.error = QStringLiteral("SHA-256 indisponible sur ce système");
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
        if (!hash.update(buf.constData(), static_cast<size_t>(n))) {
            r.error = QStringLiteral("SHA-256 : échec du calcul");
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
    const QByteArray md = hash.finish();
    if (!hash.ok()) {
        r.error = QStringLiteral("SHA-256 : échec du calcul");
        return r;
    }
    r.sha256 = QString::fromLatin1(md.toHex());
    r.status = HashResult::Status::Ok;
    return r;
}

} // namespace dbzl
