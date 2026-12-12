// FR : Page « Vidéo SFD » de DBZ Studio : informations, extraction et conversion sans perte des SFD en MKV / MP4 / AVI (DEC-137).
// "Vidéo SFD" page of DBZ Studio (DEC-137). The SFD movies of the open ISO
// (or loose .SFD files) are demultiplexed and indexed by sfd.c; the MPEG-1
// video is copied unchanged into MKV, MP4 or AVI with the ADX sound decoded
// to 16-bit PCM (mux.c), or extracted raw (.m1v, .adx, .wav, .sfd). Work runs
// on a worker thread with progress and cancel; existing files are never
// overwritten. Pictures are not decoded by the project: in-app playback and
// upscaling need an MPEG-1 decoder that is not part of it yet (KNOWN_ISSUES);
// the preview opens a converted copy in the system's video player.
#include "../game_data.h"
#include "../pages/page_registry.h"
#include "iso_access.h"
#include "media_util.h"

extern "C" {
#include "adx_codec.h"
#include "media_pcm.h"
#include "mux.h"
#include "sfd.h"
#include "wav_io.h"
}

#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QRegularExpression>
#include <QPushButton>
#include <QShowEvent>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <atomic>
#include <cstdlib>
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

class VideoPage : public QWidget {
public:
    explicit VideoPage(StudioContext& ctx) : ctx_(ctx) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(28, 22, 28, 18);
        auto* title = new QLabel(QStringLiteral("Vidéo SFD"));
        title->setObjectName(QStringLiteral("title"));
        auto* sub = new QLabel(QStringLiteral(
            "Cinématiques SFD (Budokai 2 et 3) : informations, extraction et conversion en MKV, MP4 ou AVI. La vidéo MPEG-1 est recopiée telle "
            "quelle, sans perte ; le son ADX est converti en PCM 16 bits. L'ISO n'est jamais modifiée."));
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
        split->addWidget(info_);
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
        preview_ = new QPushButton(QStringLiteral("Aperçu (lecteur du système)"));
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
            "Limites : le projet ne décode pas encore les images MPEG-1, donc pas de lecture ni d'agrandissement HD dans le studio (l'aperçu ouvre "
            "une copie MKV dans le lecteur vidéo du système). Remplacer une cinématique dans le jeu n'est pas possible : les mods ne remplacent "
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
        connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] { showInfo(); });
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
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        refreshIso();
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
        if (qEnvironmentVariableIsSet("DBZ_STUDIO_SCREENSHOTS") && list_->topLevelItemCount() > 0) list_->setCurrentItem(list_->topLevelItem(0));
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
        for (auto* b : {convert_, convertAll_, preview_}) b->setEnabled(!busy);
        cancel_->setEnabled(busy);
        progress_->setVisible(busy);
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
    QPushButton *convert_, *convertAll_, *preview_, *cancel_;
    QProgressBar* progress_;
    QFutureWatcher<QStringList>* job_ = nullptr;
    std::shared_ptr<std::atomic<bool>> cancelFlag_;
    int infoToken_ = 0;
};

} // namespace

DBZ_STUDIO_PAGE(110, "Vidéo SFD", [](StudioContext& ctx) -> QWidget* { return new VideoPage(ctx); });
