// FR : Page « Vidéo SFD » de DBZ Studio : informations, lecture, extraction, conversion sans perte en MKV / MP4 / AVI, images PNG agrandies (DEC-137, DEC-142).
// "Vidéo SFD" page of DBZ Studio (DEC-137). The SFD movies of the open ISO
// (or loose .SFD files) are demultiplexed and indexed by sfd.c; the MPEG-1
// video is copied unchanged into MKV, MP4 or AVI with the ADX sound decoded
// to 16-bit PCM (mux.c), or extracted raw (.m1v, .adx, .wav, .sfd). Work runs
// on a worker thread with progress and cancel; existing files are never
// overwritten. DEC-142: pictures are decoded by pl_mpeg (mpeg_video.c) for
// in-app playback (a decoding thread, the picture follows the ADX sound
// clock) and for PNG picture export, at the original size or enlarged x2 to
// x4 with the engine's texture upscaler (ps2_upscale.c). A re-encoded HD
// movie is not made (no video encoder in the project): the PNG pictures and
// the WAV sound are what an external encoder needs.
#include "../game_data.h"
#include "../pages/page_registry.h"
#include "audio_player.h"
#include "iso_access.h"
#include "media_util.h"

extern "C" {
#include "adx_codec.h"
#include "media_pcm.h"
#include "graphics/ps2_upscale.h"
#include "mpeg_video.h"
#include "mux.h"
#include "sfd.h"
#include "wav_io.h"
}

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImage>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QRegularExpression>
#include <QPushButton>
#include <QHideEvent>
#include <QShowEvent>
#include <QSlider>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {

struct SfdSource {
    QString name;      // "OPENING.SFD"
    QString where;     // "/USR/OPENING.SFD" in the ISO, or a host path
    bool inIso = false;
    uint64_t offset = 0;
    uint32_t size = 0;
};

// One movie demultiplexed, indexed and its sound decoded.
struct SfdMovie {
    SfdStreams st{};
    SfdVideo v{};
    AdxHeader adx{};
    std::vector<int16_t> pcm;
    bool sound = false;
    QString error;
    SfdMovie() = default;
    SfdMovie(const SfdMovie&) = delete;
    SfdMovie& operator=(const SfdMovie&) = delete;
    ~SfdMovie() {
        sfd_video_free(&v);
        sfd_streams_free(&st);
    }
    bool load(const QByteArray& bytes) {
        const auto* d = reinterpret_cast<const uint8_t*>(bytes.constData());
        int r = sfd_demux(d, static_cast<size_t>(bytes.size()), &st);
        if (r == SFD_OK) r = sfd_video_index(st.video.p, st.video.n, &v);
        if (r != SFD_OK) {
            error = QString::fromUtf8(sfd_error_text(r));
            return false;
        }
        if (st.audio[0].n && adx_parse(st.audio[0].p, st.audio[0].n, &adx) == ADX_OK) {
            pcm.resize(static_cast<size_t>(adx.total_samples) * adx.channels);
            sound = adx_decode(&adx, st.audio[0].p, st.audio[0].n, pcm.data()) > 0;
        }
        return true;
    }
    QString describe() const {
        uint32_t keys = 0, bs = 0;
        for (uint32_t i = 0; i < v.count; ++i) {
            keys += v.pic[i].type == SFD_PIC_I;
            bs += v.pic[i].type == SFD_PIC_B;
        }
        const double fps = static_cast<double>(v.rate_num) / v.rate_den;
        QString t = QStringLiteral("Vidéo MPEG-1 : %1×%2, %3 images/s, %4 images (%5 clés, %6 B), durée %7\n")
                        .arg(v.width)
                        .arg(v.height)
                        .arg(fps, 0, 'f', 3)
                        .arg(v.count)
                        .arg(keys)
                        .arg(bs)
                        .arg(mediaTime(v.count / fps));
        t += QStringLiteral("Débit déclaré : %1\n").arg(v.bitrate ? QStringLiteral("%1 kbit/s").arg(v.bitrate / 1000) : QStringLiteral("variable"));
        if (sound)
            t += QStringLiteral("Son ADX : %1 Hz, %2 voie(s), durée %3\n").arg(adx.rate).arg(adx.channels).arg(mediaTime(double(adx.total_samples) / adx.rate));
        else
            t += QStringLiteral("Son : absent ou illisible\n");
        int others = 0;
        for (int k = 1; k < SFD_MAX_AUDIO; ++k) others += st.audio[k].n ? 1 : 0;
        if (others) t += QStringLiteral("%1 autre(s) piste(s) son (non converties)\n").arg(others);
        t += QStringLiteral("Paquets : %1, resynchronisations : %2").arg(st.packs).arg(st.resyncs);
        return t;
    }
};

enum Output { OutMkv, OutMp4, OutAvi, OutSfd, OutM1v, OutAdx, OutWav, OutCount };
const char* const kOutNames[OutCount] = {"MKV (vidéo d'origine + son PCM)", "MP4 (vidéo d'origine + son PCM)", "AVI (vidéo d'origine + son PCM)",
                                         "SFD brut (copie exacte)", "Vidéo MPEG-1 seule (.m1v)", "Son ADX seul (.adx)", "Son WAV (.wav)"};

bool writeFile(const QString& path, const void* d, size_t n) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const bool ok = f.write(static_cast<const char*>(d), static_cast<qint64>(n)) == static_cast<qint64>(n);
    f.close();
    if (!ok) f.remove();
    return ok;
}

// Pictures of one movie decoded ahead on a thread of their own, in display
// order: the page asks for an index (play, seek) and takes the decoded
// pictures from a short queue. A seek backwards restarts the decoding from
// the start of the stream (pl_mpeg has no random access here), decoding
// without colour conversion up to the asked picture.
// FR : décodage des images sur un fil à part, file d'attente courte.
class PictureFeed {
public:
    struct Pic {
        uint32_t index;
        QImage img;
    };
    // movie must outlive the feed (both owned by the page's Player)
    explicit PictureFeed(const SfdMovie& movie) {
        mv_ = mpeg_video_open(movie.st.video.p, movie.st.video.n);
        if (!mv_) return;
        w_ = mpeg_video_width(mv_);
        h_ = mpeg_video_height(mv_);
        th_ = std::thread([this] { loop(); });
    }
    ~PictureFeed() {
        {
            std::lock_guard<std::mutex> l(mu_);
            quit_ = true;
        }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
        mpeg_video_close(mv_);
    }
    PictureFeed(const PictureFeed&) = delete;
    PictureFeed& operator=(const PictureFeed&) = delete;
    bool ok() const { return mv_ != nullptr; }
    // Next pictures start at index (drops the queue).
    void seek(uint32_t index) {
        {
            std::lock_guard<std::mutex> l(mu_);
            q_.clear();
            seekTo_ = index;
            seekAsked_ = true;
            ended_ = false;
        }
        cv_.notify_all();
    }
    // The newest decoded picture with an index <= want (older ones dropped);
    // false if none is ready yet.
    bool take(uint32_t want, Pic* out) {
        bool got = false;
        {
            std::lock_guard<std::mutex> l(mu_);
            if (seekAsked_) return false;
            while (!q_.empty() && q_.front().index <= want) {
                *out = std::move(q_.front());
                q_.pop_front();
                got = true;
            }
        }
        if (got) cv_.notify_all();
        return got;
    }
    // True when the queue is empty and want is beyond what can still come
    // (a seek forward far away is better than decoding and dropping).
    bool behind(uint32_t want) {
        std::lock_guard<std::mutex> l(mu_);
        return !seekAsked_ && !ended_ && q_.empty() && want > produced_ + 45;
    }

private:
    void loop() {
        for (;;) {
            uint32_t target = 0;
            bool doSeek = false;
            {
                std::unique_lock<std::mutex> l(mu_);
                cv_.wait(l, [this] { return quit_ || seekAsked_ || (!ended_ && q_.size() < 6); });
                if (quit_) return;
                if (seekAsked_) {
                    doSeek = true;
                    target = seekTo_;
                    seekAsked_ = false;
                }
            }
            if (doSeek) {
                const int r = mpeg_video_seek(mv_, target);
                std::lock_guard<std::mutex> l(mu_);
                produced_ = target;
                if (!r) ended_ = true;
                continue;
            }
            QImage img(static_cast<int>(w_), static_cast<int>(h_), QImage::Format_RGBA8888);
            uint32_t idx = 0;
            const int got = mpeg_video_next(mv_, img.bits(), &idx);
            std::lock_guard<std::mutex> l(mu_);
            if (!got) {
                ended_ = true;
                continue;
            }
            if (seekAsked_) continue; // a seek came meanwhile: this picture is stale
            produced_ = idx;
            q_.push_back({idx, std::move(img)});
        }
    }
    MpegVideo* mv_ = nullptr;
    uint32_t w_ = 0, h_ = 0;
    std::thread th_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Pic> q_;
    uint32_t seekTo_ = 0, produced_ = 0;
    bool seekAsked_ = false, ended_ = false, quit_ = false;
};

// A movie open for playback: its data, picture feed and sound.
struct Player {
    SfdMovie movie; // destroyed after feed (whose thread reads its streams)
    std::unique_ptr<PictureFeed> feed;
    double fps = 0;
};

class VideoPage : public QWidget {
public:
    explicit VideoPage(StudioContext& ctx) : ctx_(ctx) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(28, 22, 28, 18);
        auto* title = new QLabel(QStringLiteral("Vidéo SFD"));
        title->setObjectName(QStringLiteral("title"));
        auto* sub = new QLabel(QStringLiteral(
            "Cinématiques SFD (Budokai 2 et 3) : lecture, informations, extraction et conversion en MKV, MP4 ou AVI (vidéo MPEG-1 recopiée "
            "telle quelle, sans perte ; son ADX converti en PCM 16 bits), images en PNG à la taille d'origine ou agrandies. L'ISO n'est jamais modifiée."));
        sub->setWordWrap(true);
        sub->setObjectName(QStringLiteral("muted"));
        root->addWidget(title);
        root->addWidget(sub);

        auto* srow = new QHBoxLayout;
        source_ = new QLabel;
        auto* addFiles = new QPushButton(QStringLiteral("Ajouter des fichiers SFD…"));
        srow->addWidget(source_, 1);
        srow->addWidget(addFiles);
        root->addLayout(srow);

        auto* split = new QSplitter;
        list_ = new QTreeWidget;
        list_->setColumnCount(3);
        list_->setHeaderLabels({QStringLiteral("Vidéo"), QStringLiteral("Taille"), QStringLiteral("Origine")});
        list_->setRootIsDecorated(false);
        list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        list_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        split->addWidget(list_);
        info_ = new QPlainTextEdit;
        info_->setReadOnly(true);
        info_->setPlaceholderText(QStringLiteral("Choisissez une vidéo pour ses informations."));
        tabs_ = new QTabWidget;
        tabs_->addTab(buildPlayer(), QStringLiteral("Lecture"));
        tabs_->addTab(info_, QStringLiteral("Informations"));
        split->addWidget(tabs_);
        split->setStretchFactor(0, 1);
        split->setStretchFactor(1, 1);
        root->addWidget(split, 1);

        auto* outs = new QHBoxLayout;
        auto* outCol1 = new QVBoxLayout;
        auto* outCol2 = new QVBoxLayout;
        for (int k = 0; k < OutCount; ++k) {
            out_[k] = new QCheckBox(QString::fromUtf8(kOutNames[k]));
            out_[k]->setChecked(k == OutMkv);
            (k < 3 ? outCol1 : outCol2)->addWidget(out_[k]);
        }
        outs->addLayout(outCol1);
        outs->addLayout(outCol2);
        outs->addStretch(1);
        root->addLayout(outs);

        auto* frow = new QHBoxLayout;
        folder_ = new QLineEdit(QDir(studioExportDir()).filePath(QStringLiteral("video")));
        auto* pick = new QPushButton(QStringLiteral("Dossier…"));
        frow->addWidget(new QLabel(QStringLiteral("Sortie :")));
        frow->addWidget(folder_, 1);
        frow->addWidget(pick);
        root->addLayout(frow);

        auto* brow = new QHBoxLayout;
        convert_ = new QPushButton(QStringLiteral("Convertir la sélection"));
        convert_->setObjectName(QStringLiteral("primary"));
        convertAll_ = new QPushButton(QStringLiteral("Tout convertir"));
        preview_ = new QPushButton(QStringLiteral("Ouvrir dans le lecteur du système"));
        cancel_ = new QPushButton(QStringLiteral("Annuler"));
        cancel_->setEnabled(false);
        progress_ = new QProgressBar;
        progress_->setVisible(false);
        brow->addWidget(convert_);
        brow->addWidget(convertAll_);
        brow->addWidget(preview_);
        brow->addWidget(cancel_);
        brow->addWidget(progress_, 1);
        root->addLayout(brow);

        auto* note = new QLabel(QStringLiteral(
            "Limites : l'agrandissement produit des images PNG (et le son WAV), pas une vidéo : le projet n'a pas d'encodeur vidéo, un outil "
            "externe (ffmpeg, HandBrake…) peut les assembler. Remplacer une cinématique dans le jeu n'est pas possible : les mods ne remplacent "
            "que des entrées d'archives AFS. Dans l'AVI, les images B sont rangées dans l'ordre de décodage (habituel pour le MPEG-1 en AVI)."));
        note->setWordWrap(true);
        note->setObjectName(QStringLiteral("muted"));
        root->addWidget(note);

        connect(addFiles, &QPushButton::clicked, this, [this] {
            const QStringList files =
                QFileDialog::getOpenFileNames(this, QStringLiteral("Vidéos SFD"), QString(), QStringLiteral("Vidéos SFD (*.sfd *.SFD);;Tous les fichiers (*)"));
            for (const QString& f : files) {
                SfdSource s;
                s.name = QFileInfo(f).fileName();
                s.where = f;
                s.size = static_cast<uint32_t>(std::min<qint64>(QFileInfo(f).size(), SFD_MAX_INPUT));
                addSource(s);
            }
        });
        connect(pick, &QPushButton::clicked, this, [this] {
            const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de sortie"), folder_->text());
            if (!d.isEmpty()) folder_->setText(d);
        });
        connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] {
            showInfo();
            openPlayer();
        });
        connect(convert_, &QPushButton::clicked, this, [this] { run(selectedRows(), folder_->text(), false); });
        connect(convertAll_, &QPushButton::clicked, this, [this] {
            std::vector<int> all;
            for (int i = 0; i < static_cast<int>(sources_.size()); ++i) all.push_back(i);
            run(all, folder_->text(), false);
        });
        connect(preview_, &QPushButton::clicked, this, [this] {
            const auto rows = selectedRows();
            if (rows.empty()) return;
            run({rows.front()}, QDir(studioDataDir()).filePath(QStringLiteral("cache/video-preview")), true);
        });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            if (cancelFlag_) cancelFlag_->store(true);
        });
        refreshIso();
        // the ISO may be opened after the pages are made
        if (qEnvironmentVariableIsSet("DBZ_STUDIO_VIDEO_CHECK")) QTimer::singleShot(500, this, [this] { refreshIso(); });
    }

    ~VideoPage() override {
        tick_->stop();
        audio_.unload();
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        refreshIso();
    }
    void hideEvent(QHideEvent* e) override {
        pausePlay(); // leaving the page stops the sound
        QWidget::hideEvent(e);
    }

private:
    void refreshIso() {
        GameData* g = ctx_.game;
        const QString path = g && g->isOpen() ? g->isoPath() : QString();
        if (path == isoPath_) return;
        isoPath_ = path;
        // keep the loose files, replace the ISO's
        std::vector<SfdSource> keep;
        for (const auto& s : sources_)
            if (!s.inIso) keep.push_back(s);
        sources_.clear();
        list_->clear();
        iso_ = std::make_shared<IsoAccess>();
        QString err;
        if (path.isEmpty()) {
            source_->setText(QStringLiteral("Aucune ISO ouverte (page Projet) : ajoutez des fichiers SFD ou ouvrez une ISO."));
        } else if (!iso_->open(path, &err)) {
            source_->setText(QStringLiteral("ISO illisible : %1").arg(err));
        } else {
            const auto files = iso_->files(QStringLiteral(".SFD"));
            source_->setText(files.empty() ? QStringLiteral("Cette ISO ne contient aucune vidéo SFD (Budokai 1 n'en a pas sur PS2).")
                                           : QStringLiteral("%1 vidéo(s) SFD dans l'ISO ouverte.").arg(files.size()));
            for (const auto& f : files) {
                SfdSource s;
                s.name = f.path.section(QLatin1Char('/'), -1);
                s.where = f.path;
                s.inIso = true;
                s.offset = f.offset;
                s.size = f.size;
                addSource(s);
            }
        }
        for (const auto& s : keep) addSource(s);
        // checks without a screen: first movie described at start
        if ((qEnvironmentVariableIsSet("DBZ_STUDIO_SCREENSHOTS") || qEnvironmentVariableIsSet("DBZ_STUDIO_VIDEO_CHECK")) && list_->topLevelItemCount() > 0) list_->setCurrentItem(list_->topLevelItem(0));
    }

    void addSource(const SfdSource& s) {
        sources_.push_back(s);
        auto* it = new QTreeWidgetItem({s.name, QStringLiteral("%1 Mo").arg(s.size / 1048576.0, 0, 'f', 1),
                                        s.inIso ? QStringLiteral("ISO : ") + s.where : s.where});
        it->setData(0, Qt::UserRole, static_cast<int>(sources_.size() - 1));
        list_->addTopLevelItem(it);
    }

    std::vector<int> selectedRows() const {
        std::vector<int> r;
        for (QTreeWidgetItem* it : list_->selectedItems()) r.push_back(it->data(0, Qt::UserRole).toInt());
        return r;
    }

    // Bytes of a source (ISO read or host file), capped at SFD_MAX_INPUT.
    static QByteArray readSource(const std::shared_ptr<IsoAccess>& iso, const SfdSource& s) {
        if (s.inIso) return iso->read(s.offset, s.size);
        QFile f(s.where);
        if (!f.open(QIODevice::ReadOnly)) return {};
        return f.read(SFD_MAX_INPUT);
    }

    void showInfo() {
        const auto rows = selectedRows();
        if (rows.empty()) return;
        const SfdSource s = sources_[static_cast<size_t>(rows.front())];
        info_->setPlainText(QStringLiteral("Analyse de %1…").arg(s.name));
        const int token = ++infoToken_;
        auto iso = iso_;
        auto* watch = new QFutureWatcher<QString>(this);
        connect(watch, &QFutureWatcher<QString>::finished, this, [this, watch, token] {
            if (token == infoToken_) info_->setPlainText(watch->result());
            watch->deleteLater();
        });
        watch->setFuture(QtConcurrent::run([iso, s]() -> QString {
            const QByteArray b = readSource(iso, s);
            if (b.isEmpty()) return QStringLiteral("%1 : lecture impossible").arg(s.name);
            SfdMovie m;
            if (!m.load(b)) return QStringLiteral("%1 : %2").arg(s.name, m.error);
            return QStringLiteral("%1 (%2 octets)\n\n").arg(s.name).arg(b.size()) + m.describe();
        }));
    }

    void setBusy(bool busy) {
        for (auto* b : {convert_, convertAll_, preview_, exportPng_}) b->setEnabled(!busy);
        cancel_->setEnabled(busy);
        progress_->setVisible(busy);
    }


    // ---------- playback (DEC-142) ----------
    QWidget* buildPlayer() {
        auto* w = new QWidget;
        auto* v = new QVBoxLayout(w);
        screen_ = new QLabel(QStringLiteral("Choisissez une vidéo."));
        screen_->setAlignment(Qt::AlignCenter);
        screen_->setMinimumSize(320, 240);
        screen_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        screen_->setStyleSheet(QStringLiteral("background:#000; color:#aaa;"));
        v->addWidget(screen_, 1);
        auto* ctl = new QHBoxLayout;
        play_ = new QPushButton(QStringLiteral("Lire"));
        auto* stop = new QPushButton(QStringLiteral("Arrêt"));
        seek_ = new QSlider(Qt::Horizontal);
        seek_->setRange(0, 0);
        time_ = new QLabel(QStringLiteral("0:00 / 0:00"));
        ctl->addWidget(play_);
        ctl->addWidget(stop);
        ctl->addWidget(seek_, 1);
        ctl->addWidget(time_);
        v->addLayout(ctl);
        auto* ex = new QHBoxLayout;
        scale_ = new QComboBox;
        scale_->addItem(QStringLiteral("Taille d'origine"), 1);
        for (int n = 2; n <= 4; ++n) scale_->addItem(QStringLiteral("Agrandie ×%1").arg(n), n);
        style_ = new QComboBox;
        style_->addItem(QStringLiteral("Lissé (standard)"), PS2_UPSCALE_STANDARD);
        style_->addItem(QStringLiteral("Art numérique (contours nets)"), PS2_UPSCALE_DIGITAL);
        auto* shot = new QPushButton(QStringLiteral("Image affichée en PNG…"));
        exportPng_ = new QPushButton(QStringLiteral("Exporter toutes les images (PNG + WAV)"));
        ex->addWidget(scale_);
        ex->addWidget(style_);
        ex->addWidget(shot);
        ex->addWidget(exportPng_);
        ex->addStretch(1);
        v->addLayout(ex);
        tick_ = new QTimer(this);
        tick_->setInterval(10);
        connect(tick_, &QTimer::timeout, this, [this] { onTick(); });
        connect(play_, &QPushButton::clicked, this, [this] {
            if (!player_ || !player_->feed) return;
            if (playing_) pausePlay();
            else startPlay();
        });
        connect(stop, &QPushButton::clicked, this, [this] {
            pausePlay();
            seekTo(0);
        });
        connect(seek_, &QSlider::sliderReleased, this, [this] { seekTo(static_cast<uint32_t>(seek_->value())); });
        connect(seek_, &QSlider::sliderMoved, this, [this](int val) { showTime(static_cast<uint32_t>(val)); });
        connect(shot, &QPushButton::clicked, this, [this] { saveShown(); });
        connect(exportPng_, &QPushButton::clicked, this, [this] { exportPictures(); });
        return w;
    }

    // Loads the selected movie for playback (worker thread), first picture shown.
    void openPlayer() {
        const auto rows = selectedRows();
        if (rows.empty()) return;
        pausePlay();
        tick_->stop();
        audio_.unload();
        player_.reset();
        shown_ = QImage();
        seek_->setRange(0, 0);
        const SfdSource s = sources_[static_cast<size_t>(rows.front())];
        screen_->setPixmap(QPixmap());
        screen_->setText(QStringLiteral("Chargement de %1…").arg(s.name));
        const int token = ++playToken_;
        auto iso = iso_;
        auto* watch = new QFutureWatcher<std::shared_ptr<Player>>(this);
        connect(watch, &QFutureWatcher<std::shared_ptr<Player>>::finished, this, [this, watch, token] {
            std::shared_ptr<Player> p = watch->result();
            watch->deleteLater();
            if (token != playToken_) return;
            if (!p || !p->feed || !p->feed->ok()) {
                screen_->setText(p && !p->movie.error.isEmpty() ? p->movie.error : QStringLiteral("Images illisibles."));
                return;
            }
            player_ = p;
            seek_->setRange(0, static_cast<int>(p->movie.v.count) - 1);
            audioClock_ = false;
            if (p->movie.sound) {
                QString err;
                audioClock_ = audio_.load(p->movie.pcm, p->movie.adx.rate, p->movie.adx.channels, &err);
                if (!audioClock_) ctx_.status(QStringLiteral("Son indisponible (lecture muette) : %1").arg(err));
            }
            shownIndex_ = wantShown_ = clockBase_ = 0;
            showTime(0);
            if (qEnvironmentVariableIsSet("DBZ_STUDIO_VIDEO_CHECK") && !checkDone_) {
                checkDone_ = true;
                playCheck();
            }
            tick_->start(); // shows the first picture
        });
        watch->setFuture(QtConcurrent::run([iso, s]() -> std::shared_ptr<Player> {
            auto p = std::make_shared<Player>();
            const QByteArray bytes = readSource(iso, s); // the demuxed streams are copies
            if (bytes.isEmpty()) {
                p->movie.error = QStringLiteral("%1 : lecture impossible").arg(s.name);
                return p;
            }
            if (!p->movie.load(bytes)) return p;
            p->fps = p->movie.v.rate_den ? static_cast<double>(p->movie.v.rate_num) / p->movie.v.rate_den : 30.0;
            p->feed = std::make_unique<PictureFeed>(p->movie);
            return p;
        }));
    }

    // Picture index heard now: from the sound position, or from a clock when
    // the movie has no sound.
    uint32_t clockIndex() const {
        if (!player_) return 0;
        double t;
        if (audioClock_) t = static_cast<double>(audio_.position()) / audio_.rate();
        else t = clockBase_ / player_->fps + (playing_ ? static_cast<double>(clock_.elapsed()) / 1000.0 : 0.0);
        const double last = player_->movie.v.count ? player_->movie.v.count - 1 : 0;
        return static_cast<uint32_t>(std::min(last, std::max(0.0, t * player_->fps)));
    }

    // Check without a screen (DBZ_STUDIO_VIDEO_CHECK=<folder>): plays the first
    // movie 4 s, grabs the page and writes clock / picture indexes, seeks to
    // picture 1000, grabs again, then quits. FR : vérification hors écran.
    void playCheck() {
        const QString dir = qEnvironmentVariable("DBZ_STUDIO_VIDEO_CHECK");
        resize(1280, 900);
        startPlay();
        QTimer::singleShot(4000, this, [this, dir] {
            QFile log(QDir(dir).filePath(QStringLiteral("video-check.txt")));
            if (log.open(QIODevice::WriteOnly | QIODevice::Text)) {
                log.write(QStringLiteral("son=%1 horloge=%2 image=%3\n").arg(audioClock_).arg(clockIndex()).arg(shownIndex_).toUtf8());
                grab().save(QDir(dir).filePath(QStringLiteral("video-play.png")));
                pausePlay();
                seekTo(1000);
                QTimer::singleShot(3000, this, [this, dir] {
                    QFile l2(QDir(dir).filePath(QStringLiteral("video-check.txt")));
                    if (l2.open(QIODevice::Append | QIODevice::Text)) l2.write(QStringLiteral("après saut à 1000 : image=%1\n").arg(shownIndex_).toUtf8());
                    grab().save(QDir(dir).filePath(QStringLiteral("video-seek.png")));
                    enlarge(shown_, 2, PS2_UPSCALE_STANDARD).save(QDir(dir).filePath(QStringLiteral("video-x2.png")));
                    // whole export of the smallest movie (ENDING00, 224 x 224), original size
                    for (int i = 0; i < list_->topLevelItemCount(); ++i)
                        if (list_->topLevelItem(i)->text(0).startsWith(QLatin1String("ENDING"))) list_->setCurrentItem(list_->topLevelItem(i));
                    folder_->setText(dir);
                    QTimer::singleShot(3000, this, [this] {
                        exportPictures();
                        if (!job_) {
                            QApplication::quit();
                            return;
                        }
                        connect(job_, &QFutureWatcher<QStringList>::finished, qApp, [] { QTimer::singleShot(500, qApp, &QApplication::quit); });
                    });
                });
            }
        });
    }

    void startPlay() {
        if (!player_) return;
        if (shownIndex_ + 1 >= player_->movie.v.count) seekTo(0);
        playing_ = true;
        play_->setText(QStringLiteral("Pause"));
        if (audioClock_) audio_.play();
        else {
            clockBase_ = shownIndex_;
            clock_.start();
        }
        tick_->start();
    }

    void pausePlay() {
        if (!playing_) return;
        if (!audioClock_) clockBase_ = clockIndex();
        playing_ = false;
        play_->setText(QStringLiteral("Lire"));
        if (audioClock_) audio_.pause();
        wantShown_ = shownIndex_;
    }

    void seekTo(uint32_t index) {
        if (!player_) return;
        if (audioClock_) audio_.seek(static_cast<uint64_t>(index / player_->fps * audio_.rate()));
        clockBase_ = index;
        clock_.restart();
        player_->feed->seek(index);
        wantShown_ = index;
        showTime(index);
        tick_->start();
    }

    void onTick() {
        if (!player_) return;
        const uint32_t want = playing_ ? clockIndex() : wantShown_;
        if (playing_ && player_->feed->behind(want)) player_->feed->seek(want);
        PictureFeed::Pic pic;
        if (player_->feed->take(want, &pic)) {
            shownIndex_ = pic.index;
            shown_ = std::move(pic.img);
            screen_->setPixmap(QPixmap::fromImage(shown_).scaled(screen_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
            if (!seek_->isSliderDown()) {
                const QSignalBlocker b(seek_);
                seek_->setValue(static_cast<int>(shownIndex_));
            }
            showTime(shownIndex_);
        }
        const bool atEnd = audioClock_ ? audio_.finished() : shownIndex_ + 1 >= player_->movie.v.count;
        if (playing_ && atEnd) pausePlay();
        if (!playing_ && shownIndex_ == wantShown_ && !shown_.isNull()) tick_->stop(); // paused and shown: idle
    }

    void showTime(uint32_t index) {
        if (!player_) return;
        time_->setText(QStringLiteral("%1 / %2  (image %3)")
                           .arg(mediaTime(index / player_->fps), mediaTime(player_->movie.v.count / player_->fps))
                           .arg(index));
    }

    void saveShown() {
        if (shown_.isNull()) return;
        const int n = scale_->currentData().toInt();
        const QString name = QStringLiteral("%1-%2%3.png")
                                 .arg(currentName(), QString::number(shownIndex_).rightJustified(5, QLatin1Char('0')),
                                      n > 1 ? QStringLiteral("-x%1").arg(n) : QString());
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Image PNG"), QDir(folder_->text()).filePath(name),
                                                          QStringLiteral("Images PNG (*.png)"));
        if (path.isEmpty()) return;
        const QImage img = enlarge(shown_, n, style_->currentData().toInt());
        if (img.isNull() || !img.save(path, "PNG")) QMessageBox::warning(this, QStringLiteral("Vidéo SFD"), QStringLiteral("Écriture impossible : %1").arg(path));
        else ctx_.status(QStringLiteral("Image enregistrée : %1").arg(path));
    }

    QString currentName() const {
        const auto rows = selectedRows();
        return rows.empty() ? QStringLiteral("video") : QFileInfo(sources_[static_cast<size_t>(rows.front())].name).completeBaseName();
    }

    // RGB picture, enlarged n times (n = 1: unchanged) by the engine's
    // texture upscaler. Null on failure.
    static QImage enlarge(const QImage& rgba, int n, int style) {
        QImage src = rgba.convertToFormat(QImage::Format_RGBA8888);
        if (n <= 1) return src.convertToFormat(QImage::Format_RGB888);
        const uint32_t w = static_cast<uint32_t>(src.width()), h = static_cast<uint32_t>(src.height());
        std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; ++y) std::memcpy(&px[static_cast<size_t>(y) * w * 4], src.constScanLine(static_cast<int>(y)), w * 4);
        uint8_t* out = ps2_upscale(px.data(), w, h, n, style);
        if (!out) return {};
        QImage big(static_cast<int>(w) * n, static_cast<int>(h) * n, QImage::Format_RGBA8888);
        for (int y = 0; y < big.height(); ++y) std::memcpy(big.scanLine(y), out + static_cast<size_t>(y) * big.width() * 4, static_cast<size_t>(big.width()) * 4);
        std::free(out);
        return big.convertToFormat(QImage::Format_RGB888);
    }

    // Every picture of the selected movie as numbered PNG files (enlarged as
    // chosen) and its sound as WAV, in a new folder <output>/<name>-png[-xN].
    // An existing folder is never written into.
    void exportPictures() {
        const auto rows = selectedRows();
        if (rows.empty() || job_) return;
        const SfdSource s = sources_[static_cast<size_t>(rows.front())];
        const int n = scale_->currentData().toInt();
        const int style = style_->currentData().toInt();
        const QString dir = QDir(folder_->text()).filePath(QFileInfo(s.name).completeBaseName() + QStringLiteral("-png") +
                                                            (n > 1 ? QStringLiteral("-x%1").arg(n) : QString()));
        if (QFileInfo::exists(dir)) {
            QMessageBox::information(this, QStringLiteral("Vidéo SFD"),
                                     QStringLiteral("Le dossier %1 existe déjà : il n'est jamais réutilisé. Déplacez-le ou choisissez une autre sortie.").arg(dir));
            return;
        }
        pausePlay();
        auto iso = iso_;
        cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
        auto cancel = cancelFlag_;
        auto step = std::make_shared<std::atomic<int>>(0);
        const int total = player_ && player_->movie.v.count ? static_cast<int>(player_->movie.v.count) : 1;
        progress_->setRange(0, total);
        progress_->setValue(0);
        setBusy(true);
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this, step] { progress_->setValue(step->load()); });
        timer->start(200);
        job_ = new QFutureWatcher<QStringList>(this);
        connect(job_, &QFutureWatcher<QStringList>::finished, this, [this, timer, cancel] {
            timer->stop();
            timer->deleteLater();
            const QStringList r = job_->result();
            job_->deleteLater();
            job_ = nullptr;
            setBusy(false);
            const QString head = (cancel->load() ? QStringLiteral("Annulé : ") : QStringLiteral("Terminé : ")) + r.value(0);
            ctx_.status(head);
            if (qEnvironmentVariableIsSet("DBZ_STUDIO_VIDEO_CHECK")) {
                QFile l(QDir(qEnvironmentVariable("DBZ_STUDIO_VIDEO_CHECK")).filePath(QStringLiteral("video-check.txt")));
                if (l.open(QIODevice::Append | QIODevice::Text)) l.write((head + QLatin1Char('\n')).toUtf8());
                return;
            }
            QMessageBox::information(this, QStringLiteral("Vidéo SFD"), head);
        });
        job_->setFuture(QtConcurrent::run([iso, s, n, style, dir, cancel, step]() -> QStringList {
            const QByteArray b = readSource(iso, s);
            SfdMovie m;
            if (b.isEmpty() || !m.load(b)) return {QStringLiteral("%1 illisible").arg(s.name)};
            MpegVideo* mv = mpeg_video_open(m.st.video.p, m.st.video.n);
            if (!mv) return {QStringLiteral("%1 : images illisibles").arg(s.name)};
            if (!QDir().mkpath(dir)) {
                mpeg_video_close(mv);
                return {QStringLiteral("dossier %1 impossible à créer").arg(dir)};
            }
            const int w = static_cast<int>(mpeg_video_width(mv)), h = static_cast<int>(mpeg_video_height(mv));
            int written = 0, failed = 0;
            // pictures decoded in order, enlarged and saved by batches in parallel
            std::vector<std::pair<uint32_t, QImage>> batch;
            auto flush = [&] {
                std::vector<int> ok(batch.size());
                QtConcurrent::blockingMap(batch, [&](std::pair<uint32_t, QImage>& f) {
                    const QImage img = enlarge(f.second, n, style);
                    const QString p = QDir(dir).filePath(QString::number(f.first).rightJustified(5, QLatin1Char('0')) + QStringLiteral(".png"));
                    ok[static_cast<size_t>(&f - batch.data())] = !img.isNull() && img.save(p, "PNG");
                });
                for (int k : ok) (k ? written : failed) += 1;
                step->fetch_add(static_cast<int>(batch.size()));
                batch.clear();
            };
            for (;;) {
                if (cancel->load()) break;
                QImage img(w, h, QImage::Format_RGBA8888);
                uint32_t idx = 0;
                if (!mpeg_video_next(mv, img.bits(), &idx)) break;
                batch.emplace_back(idx, std::move(img));
                if (batch.size() >= 16) flush();
            }
            if (!cancel->load() && !batch.empty()) flush();
            mpeg_video_close(mv);
            bool wavOk = false;
            if (m.sound && !cancel->load()) {
                MediaPcm a{};
                a.rate = m.adx.rate;
                a.channels = m.adx.channels;
                a.frames = m.adx.total_samples;
                a.pcm = m.pcm.data();
                size_t wn = 0;
                uint8_t* wav = wav_write(&a, &wn);
                wavOk = wav && writeFile(QDir(dir).filePath(QStringLiteral("son.wav")), wav, wn);
                std::free(wav);
            }
            return {QStringLiteral("%1 image(s) PNG écrite(s)%2, %3 échec(s)%4 — dossier %5")
                        .arg(written)
                        .arg(n > 1 ? QStringLiteral(" (×%1)").arg(n) : QString())
                        .arg(failed)
                        .arg(wavOk ? QStringLiteral(", son.wav écrit") : QString())
                        .arg(dir)};
        }));
    }

    // Converts the rows to the checked outputs in dir (preview: MKV only,
    // replacing the previous preview file, then opened in the system player).
    void run(const std::vector<int>& rows, const QString& dir, bool preview) {
        if (rows.empty()) {
            QMessageBox::information(this, QStringLiteral("Vidéo SFD"), QStringLiteral("Choisissez d'abord une ou plusieurs vidéos."));
            return;
        }
        if (job_) return;
        std::vector<bool> outs(OutCount);
        bool any = false;
        for (int k = 0; k < OutCount; ++k) any = any || (outs[static_cast<size_t>(k)] = preview ? k == OutMkv : out_[k]->isChecked());
        if (!any) {
            QMessageBox::information(this, QStringLiteral("Vidéo SFD"), QStringLiteral("Cochez au moins un format de sortie."));
            return;
        }
        std::vector<SfdSource> jobs;
        for (int r : rows) jobs.push_back(sources_[static_cast<size_t>(r)]);
        auto iso = iso_;
        cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
        auto cancel = cancelFlag_;
        auto step = std::make_shared<std::atomic<int>>(0);
        const int steps = static_cast<int>(jobs.size());
        progress_->setRange(0, steps);
        progress_->setValue(0);
        setBusy(true);
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this, step] { progress_->setValue(step->load()); });
        timer->start(150);
        job_ = new QFutureWatcher<QStringList>(this);
        connect(job_, &QFutureWatcher<QStringList>::finished, this, [this, timer, preview, cancel] {
            timer->stop();
            timer->deleteLater();
            const QStringList r = job_->result();
            job_->deleteLater();
            job_ = nullptr;
            setBusy(false);
            if (preview && !cancel->load() && r.size() >= 2 && r[1].startsWith(QLatin1String("file:"))) {
                ctx_.status(QStringLiteral("Aperçu : %1").arg(r[1].mid(5)));
                if (!QDesktopServices::openUrl(QUrl::fromLocalFile(r[1].mid(5))))
                    QMessageBox::information(this, QStringLiteral("Vidéo SFD"), QStringLiteral("Aucun lecteur vidéo trouvé. Fichier : %1").arg(r[1].mid(5)));
                return;
            }
            const QString head = (cancel->load() ? QStringLiteral("Annulé : ") : QStringLiteral("Terminé : ")) + r.value(0);
            ctx_.status(head);
            const QStringList rest = r.mid(1).filter(QRegularExpression(QStringLiteral("^(?!file:)")));
            QMessageBox::information(this, QStringLiteral("Vidéo SFD"), rest.isEmpty() ? head : head + QStringLiteral("\n\n") + rest.mid(0, 25).join(QLatin1Char('\n')));
        });
        job_->setFuture(QtConcurrent::run([iso, jobs, outs, dir, preview, cancel, step]() -> QStringList {
            QStringList notes;
            int written = 0, skipped = 0, failed = 0;
            QString previewFile;
            QDir().mkpath(dir);
            for (const SfdSource& s : jobs) {
                if (cancel->load()) break;
                const QByteArray b = readSource(iso, s);
                SfdMovie m;
                if (b.isEmpty() || !m.load(b)) {
                    ++failed;
                    notes << QStringLiteral("%1 : %2").arg(s.name, b.isEmpty() ? QStringLiteral("lecture impossible") : m.error);
                    step->fetch_add(1);
                    continue;
                }
                const QString base = QDir(dir).filePath(QFileInfo(s.name).completeBaseName());
                auto target = [&](const QString& ext, bool& go) -> QString {
                    const QString p = base + QLatin1Char('.') + ext;
                    go = true;
                    if (QFileInfo::exists(p)) {
                        if (preview) {
                            QFile::remove(p); // our own preview copy only (cache/video-preview)
                        } else {
                            ++skipped;
                            go = false;
                        }
                    }
                    return p;
                };
                for (int k = 0; k < OutCount && !cancel->load(); ++k) {
                    if (!outs[static_cast<size_t>(k)]) continue;
                    bool go = false;
                    bool ok = true;
                    QString p;
                    if (k <= OutAvi) {
                        const int kind = k == OutMkv ? MUX_MKV : k == OutMp4 ? MUX_MP4 : MUX_AVI;
                        p = target(QString::fromLatin1(mux_extension(kind)), go);
                        if (!go) continue;
                        MuxInput in{};
                        in.es = m.st.video.p;
                        in.video = &m.v;
                        if (m.sound) {
                            in.pcm = m.pcm.data();
                            in.frames = m.adx.total_samples;
                            in.rate = m.adx.rate;
                            in.channels = m.adx.channels;
                        }
                        in.app = "DBZ Studio";
                        const int r = mux_write_file(kind, &in, p.toUtf8().constData());
                        ok = r == MUX_OK;
                        if (!ok) notes << QStringLiteral("%1 : %2").arg(p, QString::fromUtf8(mux_error_text(r)));
                        if (ok && preview) previewFile = p;
                    } else if (k == OutSfd) {
                        p = target(QStringLiteral("sfd"), go);
                        if (!go) continue;
                        ok = writeFile(p, b.constData(), static_cast<size_t>(b.size()));
                    } else if (k == OutM1v) {
                        p = target(QStringLiteral("m1v"), go);
                        if (!go) continue;
                        ok = writeFile(p, m.st.video.p, m.st.video.n);
                    } else if (k == OutAdx || k == OutWav) {
                        if (!m.sound) {
                            notes << QStringLiteral("%1 : pas de son ADX lisible").arg(s.name);
                            continue;
                        }
                        p = target(k == OutAdx ? QStringLiteral("adx") : QStringLiteral("wav"), go);
                        if (!go) continue;
                        if (k == OutAdx) {
                            ok = writeFile(p, m.st.audio[0].p, m.st.audio[0].n);
                        } else {
                            MediaPcm a{};
                            a.rate = m.adx.rate;
                            a.channels = m.adx.channels;
                            a.frames = m.adx.total_samples;
                            a.pcm = m.pcm.data();
                            size_t n = 0;
                            uint8_t* wav = wav_write(&a, &n);
                            ok = wav && writeFile(p, wav, n);
                            std::free(wav);
                        }
                    }
                    if (ok) ++written;
                    else {
                        ++failed;
                        if (k > OutAvi) notes << QStringLiteral("%1 : écriture impossible").arg(p);
                    }
                }
                step->fetch_add(1);
            }
            QStringList r{QStringLiteral("%1 fichier(s) écrit(s), %2 déjà présent(s) (non remplacés), %3 échec(s) — dossier %4")
                              .arg(written)
                              .arg(skipped)
                              .arg(failed)
                              .arg(dir)};
            if (!previewFile.isEmpty()) r << QStringLiteral("file:") + previewFile;
            return r + notes;
        }));
    }

    StudioContext& ctx_;
    std::shared_ptr<IsoAccess> iso_ = std::make_shared<IsoAccess>();
    QString isoPath_ = QStringLiteral("\x01"); // forces the first refresh
    std::vector<SfdSource> sources_;
    QLabel* source_;
    QTreeWidget* list_;
    QPlainTextEdit* info_;
    QCheckBox* out_[OutCount];
    QLineEdit* folder_;
    QPushButton *convert_, *convertAll_, *preview_, *cancel_, *exportPng_ = nullptr;
    QTabWidget* tabs_;
    // playback
    QLabel* screen_ = nullptr;
    QLabel* time_ = nullptr;
    QPushButton* play_ = nullptr;
    QSlider* seek_ = nullptr;
    QComboBox *scale_ = nullptr, *style_ = nullptr;
    QTimer* tick_ = nullptr;
    AudioPlayer audio_;
    std::shared_ptr<Player> player_;
    QImage shown_;
    uint32_t shownIndex_ = 0, wantShown_ = 0, clockBase_ = 0;
    QElapsedTimer clock_;
    bool playing_ = false, audioClock_ = false, checkDone_ = false;
    int playToken_ = 0;
    QProgressBar* progress_;
    QFutureWatcher<QStringList>* job_ = nullptr;
    std::shared_ptr<std::atomic<bool>> cancelFlag_;
    int infoToken_ = 0;
};

} // namespace

DBZ_STUDIO_PAGE(110, "Vidéo SFD", [](StudioContext& ctx) -> QWidget* { return new VideoPage(ctx); });
