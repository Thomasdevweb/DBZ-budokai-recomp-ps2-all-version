// FR : SHA-256 d'un gros fichier (Sha256Stream), par blocs, avec progression et annulation.
#pragma once

#include <QString>

#include <atomic>
#include <functional>

namespace dbzl {

struct HashResult {
    enum class Status { Ok, Cancelled, Error } status = Status::Error;
    QString sha256; // lower-case hex when Ok
    QString error;
};

// progress(bytesDone, bytesTotal) is called after each block (from the calling thread).
using ProgressFn = std::function<void(qint64 done, qint64 total)>;

HashResult sha256File(const QString& path, const ProgressFn& progress = {}, const std::atomic_bool* cancel = nullptr,
                      qint64 blockSize = 4 * 1024 * 1024);

} // namespace dbzl
