// FR : Meilleure qualité d'image pour cette machine (DEC-208) : mesure par le moteur, calcul, fichier, lancement en arrière-plan.
#pragma once

#include <QObject>
#include <QSize>
#include <QString>

#include <memory>

class QProcess;
class QThread;

namespace dbzl {

// what "ps2-game --measure" writes (engine/host/ps2_measure.h)
struct MachineMeasure {
    QString gpu;
    bool software = false, integrated = false, interlock = true;
    int vramMib = 0, ramMib = 0, cpuSpeed = 0;
    double lowPixels = 0, lowUs = 0, highPixels = 0, highUs = 0; // one whole picture drawn
    bool valid() const { return !gpu.isEmpty() && lowUs > 0 && highUs > 0 && highPixels > lowPixels && lowPixels > 0; }
    // Nine times the pixels cost hardly more: the processor was busy with
    // something else and held the GPU back, the figures say nothing about it.
    bool disturbed() const { return valid() && !software && highUs < lowUs * (interlock ? 1.6 : 1.1); }
    static MachineMeasure parse(const QString& text);
};

struct Quality {
    int lines = 0;     // lines of the picture drawn by render_scale "auto" (0: not measured)
    double frameMs = 0; // expected time of the heaviest pictures of a fight at that size
    QString gpu;
    bool valid() const { return lines > 0; }
    QString name() const; // "1080p", "4K", "8K"
};

// Expected GPU time, in ms, of the heaviest pictures of a fight drawn 16:9 at
// this many lines. The factors come from comparing the measure with the game
// itself (DEC-208).
double fightMs(const MachineMeasure& m, int lines);
// The best size that keeps a margin below 1/60 s: console, 540p ... 4K, 8K.
// On a phone never above its screen (heat, battery), elsewhere up to 8K.
Quality bestQuality(const MachineMeasure& m, QSize screen, bool android);

// A machine busy with something else measures too slow: with the same GPU a
// lower size does not replace the one already found, unless asked for.
Quality keepBest(const Quality& before, const Quality& now, bool asked);

// <root>/quality.ini
Quality loadQuality(const QString& dataRoot);
bool saveQuality(const QString& dataRoot, const Quality& q);

// Measures in the background: the game's program on a computer, a thread of
// this process on Android. Never touches the game's settings.
class QualityProbe : public QObject {
    Q_OBJECT
public:
    QualityProbe(QString program, QString dataRoot, QObject* parent = nullptr);
    ~QualityProbe() override;
    // false when it cannot start (no program) or already runs
    // asked: by the player, the result replaces the former one even if lower
    bool start(QSize screen, bool asked = false);
    bool running() const;
    bool disturbed() const { return disturbed_; } // the last measure: refused, worth another try later

Q_SIGNALS:
    void finished(const dbzl::Quality& quality, const QString& error); // error: nothing measured, the former choice is kept

private:
    void done(int code);
    QString program_, root_, out_;
    QSize screen_;
    bool asked_ = false, disturbed_ = false;
    std::unique_ptr<QProcess> process_;
    QThread* thread_ = nullptr;
};

} // namespace dbzl
