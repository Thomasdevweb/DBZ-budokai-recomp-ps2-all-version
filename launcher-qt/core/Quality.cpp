// FR : Calcul de la meilleure qualité d'image et mesure en arrière-plan (DEC-208).
#include "core/Quality.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dbzl {

namespace {

constexpr double kFightLayers = 9.0; // RTX 5060: 5.6 ms at 2160 lines, 14.2 ms at 3600 (heaviest 10 s of the scripted fight)
// Without the pixel interlock (phones, some AMD) the measured draws, all one
// over another, each wait for the last: only their cost per pixel compares
// with a fight's. S24 Ultra: 4 ms at the console's size, 14 to 18 at 1440
// lines 4:3; RTX 5060 held to that path: 9 to 14 layers.
constexpr double kFightLayersNoInterlock = 21.0, kFightFixedMsNoInterlock = 3.0;
constexpr double kBudgetMs = 10.0;   // of 16.7: single pictures cost up to 1.8 times the average of those seconds
constexpr double kBudgetPhoneMs = 8.0; // and a warm phone slows down
constexpr int kConsole = 448;
constexpr std::array<int, 8> kSizes = {4320, 2160, 1440, 1080, 900, 720, 540, kConsole};

QHash<QString, QString> keys(const QString& text) {
    QHash<QString, QString> h;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) h.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
    return h;
}

QString readAll(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(64 * 1024)) : QString();
}

QString file(const QString& root) { return root + QStringLiteral("/quality.ini"); }

// memory of the larger images: two thirds of 8 GiB were enough for 3600 lines
bool memoryFor(const MachineMeasure& m, int lines) {
    if (m.integrated || m.vramMib <= 0) return lines <= 1440 || m.ramMib <= 0 || m.ramMib >= (lines > 2160 ? 24000 : 7000);
    return lines <= 1440 || m.vramMib >= (lines > 2160 ? 11000 : 3500);
}

} // namespace

MachineMeasure MachineMeasure::parse(const QString& text) {
    const auto h = keys(text);
    MachineMeasure m;
    m.gpu = h.value(QStringLiteral("gpu")).simplified();
    const QString kind = h.value(QStringLiteral("kind"));
    m.software = kind == QStringLiteral("software");
    m.integrated = kind == QStringLiteral("integrated");
    m.interlock = h.value(QStringLiteral("interlock")) != QStringLiteral("0");
    m.vramMib = h.value(QStringLiteral("vram_mib")).toInt();
    m.ramMib = h.value(QStringLiteral("ram_mib")).toInt();
    m.cpuSpeed = h.value(QStringLiteral("cpu_speed")).toInt();
    m.lowPixels = h.value(QStringLiteral("low_w")).toDouble() * h.value(QStringLiteral("low_h")).toDouble();
    m.highPixels = h.value(QStringLiteral("high_w")).toDouble() * h.value(QStringLiteral("high_h")).toDouble();
    m.lowUs = h.value(QStringLiteral("draw_us_low")).toDouble();
    m.highUs = h.value(QStringLiteral("draw_us_high")).toDouble();
    return m;
}

QString Quality::name() const {
    if (lines >= 4320) return QStringLiteral("8K");
    if (lines >= 2160) return QStringLiteral("4K");
    if (lines <= 0) return {};
    return lines <= kConsole ? QStringLiteral("PS2 (448p)") : QStringLiteral("%1p").arg(lines);
}

double fightMs(const MachineMeasure& m, int lines) {
    const double perPixel = std::max(0.0, (m.highUs - m.lowUs) / (m.highPixels - m.lowPixels));
    const double pixels = lines * lines * 16.0 / 9.0;
    if (!m.interlock) return kFightFixedMsNoInterlock + kFightLayersNoInterlock * perPixel * pixels / 1000.0;
    const double fixed = std::max(0.0, m.lowUs - perPixel * m.lowPixels);
    return kFightLayers * (fixed + perPixel * pixels) / 1000.0;
}

Quality bestQuality(const MachineMeasure& m, QSize screen, bool android) {
    Quality q;
    if (!m.valid()) return q;
    q.gpu = m.gpu;
    q.lines = kConsole;
    if (!m.software) {
        const int screenLines = std::min(screen.width(), screen.height());
        for (int lines : kSizes) {
            if (android && screenLines > 0 && lines > screenLines) continue;
            if (!memoryFor(m, lines) || fightMs(m, lines) > (android ? kBudgetPhoneMs : kBudgetMs)) continue;
            q.lines = lines;
            break;
        }
    }
    q.frameMs = fightMs(m, q.lines);
    return q;
}

Quality keepBest(const Quality& before, const Quality& now, bool asked) {
    return !asked && before.valid() && before.gpu == now.gpu && before.lines > now.lines ? before : now;
}

Quality loadQuality(const QString& root) {
    const auto h = keys(readAll(file(root)));
    Quality q;
    const int lines = h.value(QStringLiteral("lines")).toInt();
    if (std::find(kSizes.begin(), kSizes.end(), lines) == kSizes.end()) return q; // absent or damaged
    q.lines = lines;
    q.frameMs = h.value(QStringLiteral("frame_ms")).toDouble();
    q.gpu = h.value(QStringLiteral("gpu"));
    return q;
}

bool saveQuality(const QString& root, const Quality& q) {
    QSaveFile f(file(root));
    return f.open(QIODevice::WriteOnly) &&
           f.write(QStringLiteral("# qualité calculée par le lanceur (DEC-208)\nlines = %1\nframe_ms = %2\ngpu = %3\n")
                       .arg(q.lines).arg(q.frameMs, 0, 'f', 2).arg(q.gpu).toUtf8()) > 0 &&
           f.commit();
}

QualityProbe::QualityProbe(QString program, QString dataRoot, QObject* parent)
    : QObject(parent), program_(std::move(program)), root_(std::move(dataRoot)), out_(root_ + QStringLiteral("/measure.txt")) {}

QualityProbe::~QualityProbe() {
    if (process_) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished(1000);
    }
    if (thread_) { // about two seconds at most
        thread_->disconnect(this);
        thread_->wait();
        delete thread_;
    }
}

bool QualityProbe::running() const { return process_ || thread_; }

bool QualityProbe::start(QSize screen, bool asked) {
    if (running() || !QFileInfo::exists(program_)) return false;
    screen_ = screen;
    asked_ = asked;
    QFile::remove(out_);
#ifdef Q_OS_ANDROID
    // a driver that would stop this process does it once: the mark stays
    const QString mark = root_ + QStringLiteral("/measure.running");
    if (QFileInfo::exists(mark)) return false;
    QFile m(mark);
    if (!m.open(QIODevice::WriteOnly)) return false;
    m.close();
    auto code = std::make_shared<int>(1);
    thread_ = QThread::create([out = out_, mark, code] {
        *code = android::measureMachine(out);
        QFile::remove(mark);
    });
    connect(thread_, &QThread::finished, this, [this, code] {
        thread_->deleteLater();
        thread_ = nullptr;
        done(*code);
    });
    thread_->start();
#else
    process_ = std::make_unique<QProcess>();
    process_->setStandardInputFile(QProcess::nullDevice());
    process_->setStandardOutputFile(QProcess::nullDevice());
    process_->setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    process_->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    connect(process_.get(), &QProcess::finished, this, [this](int code, QProcess::ExitStatus s) { done(s == QProcess::NormalExit ? code : 1); });
    connect(process_.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) done(1);
    });
    QTimer::singleShot(20000, process_.get(), [p = process_.get()] { p->kill(); }); // a driver that never answers
    process_->start(program_, {QStringLiteral("--measure"), out_});
#endif
    return true;
}

void QualityProbe::done(int code) {
    if (process_) process_.release()->deleteLater(); // called by it
    const Quality before = loadQuality(root_);
    const MachineMeasure m = code == 0 ? MachineMeasure::parse(readAll(out_)) : MachineMeasure{};
    disturbed_ = m.disturbed();
    if (disturbed_) {
        Q_EMIT finished(before, QStringLiteral("machine occupée, mesure refusée (%1 et %2 µs)").arg(m.lowUs).arg(m.highUs));
        return;
    }
    const Quality now = code == 0 ? bestQuality(m, screen_,
#ifdef Q_OS_ANDROID
                                                true
#else
                                                false
#endif
                                                )
                                  : Quality{};
    if (!now.valid()) {
        Q_EMIT finished(before, code == 77 ? QStringLiteral("aucune carte graphique utilisable") : QStringLiteral("mesure impossible (code %1)").arg(code));
        return;
    }
    const Quality q = keepBest(before, now, asked_);
    const bool saved = saveQuality(root_, q);
    Q_EMIT finished(q, saved ? QString() : QStringLiteral("écriture impossible : %1").arg(file(root_)));
}

} // namespace dbzl
