// FR : Page GameCube de DBZ Studio : disque GCM lu sans jamais être modifié, fichiers, textures, modèles, extraction (DEC-139).
// GameCube page of DBZ Studio (DEC-139). The user's GameCube disc is opened
// read only through the bounded readers of games/dbz_budokai/assets/gc/:
// disc header and banner, the file table with each file's kind, a hex view,
// the textures of #ACT / .tpl files, the structure of #ACO models, and the
// extraction of files and textures (worker thread, progress, cancel).
// The game itself is not run: only PS2 code is rebuilt by this project.
#include "../game_data.h"
#include "../pages/page_registry.h"

extern "C" {
#include "dbz_budokai/assets/gc/gc_disc.h"
#include "dbz_budokai/assets/gc/gc_formats.h"
#include "dbz_budokai/assets/gc/gc_gx.h"
}

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMutex>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <atomic>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

constexpr uint32_t kMaxPreview = 64u << 20; // larger files are not loaded for preview

// The disc, shared by the UI and the extraction thread (reads under a lock:
// one FILE* for the whole disc).
struct GcSource {
    FILE* f = nullptr;
    GcDisc disc{};
    bool open = false;
    QMutex lock;
    ~GcSource() {
        if (open) gc_disc_close(&disc);
        if (f) std::fclose(f);
    }
    QByteArray file(uint32_t i, uint32_t limit) {
        QMutexLocker l(&lock);
        if (!open || i >= disc.count || disc.e[i].is_dir) return {};
        const uint32_t n = std::min(disc.e[i].b, limit);
        QByteArray b(static_cast<qsizetype>(n), Qt::Uninitialized);
        if (n && !gc_disc_read(&disc, i, 0, b.data(), n)) return {};
        return b;
    }
};

int readAt(void* user, uint64_t offset, void* dst, size_t size) { return gc_stdio_read(user, offset, dst, size); }

QString cText(const char* s) {
    // ASCII as is; anything else (Shift-JIS on Japanese discs: Qt is built
    // without ICU here) shown as Latin-1 with a note by the caller
    return QString::fromLatin1(s);
}
bool isAscii(const char* s) {
    for (; *s; ++s)
        if (static_cast<unsigned char>(*s) >= 0x80) return false;
    return true;
}

QString sizeText(uint64_t n) {
    if (n >= (1u << 20)) return QStringLiteral("%1 Mo").arg(static_cast<double>(n) / 1048576.0, 0, 'f', 1);
    if (n >= 1024) return QStringLiteral("%1 Ko").arg(static_cast<double>(n) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 o").arg(n);
}

QString hexDump(const QByteArray& b, int maxBytes) {
    QString out;
    const int n = static_cast<int>(std::min<qsizetype>(b.size(), maxBytes));
    for (int off = 0; off < n; off += 16) {
        QString hex, asc;
        for (int k = 0; k < 16; ++k) {
            if (off + k < n) {
                const auto c = static_cast<unsigned char>(b[off + k]);
                hex += QStringLiteral("%1 ").arg(c, 2, 16, QLatin1Char('0'));
                asc += (c >= 0x20 && c < 0x7f) ? QChar(c) : QChar('.');
            } else {
                hex += QStringLiteral("   ");
            }
        }
        out += QStringLiteral("%1  %2 %3\n").arg(off, 8, 16, QLatin1Char('0')).arg(hex, asc);
    }
    return out;
}

// Textures of an #ACT or .tpl file as images (empty list if neither).
struct GcTexture {
    GcTexInfo t{};
    QImage img;
};
std::vector<GcTexture> textures(const QByteArray& data) {
    std::vector<GcTexture> out;
    const auto* p = reinterpret_cast<const uint8_t*>(data.constData());
    const size_t n = static_cast<size_t>(data.size());
    uint32_t count = 0;
    const bool act = gc_act_check(p, n, &count);
    if (!act && !gc_tpl_check(p, n, &count)) return out;
    for (uint32_t i = 0; i < count && i < 4096; ++i) {
        GcTexture tx;
        if (!(act ? gc_act_texture(p, n, i, &tx.t) : gc_tpl_texture(p, n, i, &tx.t))) continue;
        if (tx.t.w == 0 || tx.t.h == 0 || tx.t.w > 4096 || tx.t.h > 4096) continue;
        QImage img(static_cast<int>(tx.t.w), static_cast<int>(tx.t.h), QImage::Format_RGBA8888);
        if (!gc_tex_info_decode(p, n, &tx.t, img.bits())) continue;
        tx.img = img;
        out.push_back(std::move(tx));
    }
    return out;
}

// Versions that can be chosen by hand when the disc header is not one of
// the known ones (damaged header, modified disc): only the labels and the
// folder names of the extraction depend on it, never the readers' checks.
struct GcVersion {
    const char* id;
    const char* label;
};
const GcVersion kVersions[] = {
    {"GD7E70", "Dragon Ball Z: Budokai — GameCube — États-Unis (GD7E70)"},
    {"GZBJB2", "Dragon Ball Z: Budokai — GameCube — Japon (GZBJB2)"},
};

class GameCubePage : public QWidget {
public:
    explicit GameCubePage(StudioContext& ctx) : ctx_(ctx) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(28, 22, 28, 18);
        auto* title = new QLabel(QStringLiteral("GameCube"));
        title->setObjectName(QStringLiteral("title"));
        auto* sub = new QLabel(QStringLiteral(
            "Disques GameCube de Budokai : fichiers, textures, structure des modèles et extraction. Le disque est lu sans jamais être modifié. "
            "Le jeu GameCube ne peut pas être lancé : ce projet ne reconstruit que du code PlayStation 2."));
        sub->setWordWrap(true);
        sub->setObjectName(QStringLiteral("muted"));
        root->addWidget(title);
        root->addWidget(sub);

        auto* row = new QHBoxLayout;
        path_ = new QLineEdit;
        path_->setPlaceholderText(QStringLiteral("ISO GameCube (.iso, .gcm : reconnue par son contenu, pas par son extension)"));
        auto* browse = new QPushButton(QStringLiteral("Ouvrir…"));
        row->addWidget(path_, 1);
        row->addWidget(browse);
        root->addLayout(row);

        auto* vrow = new QHBoxLayout;
        version_ = new QComboBox;
        version_->addItem(QStringLiteral("Version : automatique (en-tête du disque)"), QString());
        for (const GcVersion& v : kVersions) version_->addItem(QStringLiteral("Choisie manuellement : %1").arg(QString::fromUtf8(v.label)), QString::fromLatin1(v.id));
        version_->setToolTip(QStringLiteral("Si l'en-tête du disque n'est pas reconnu, choisissez la version : seuls les noms affichés et les dossiers "
                                            "d'extraction en dépendent. La lecture des fichiers garde toutes ses vérifications."));
        vrow->addWidget(version_, 1);
        root->addLayout(vrow);

        info_ = new QLabel(QStringLiteral("Aucun disque ouvert."));
        info_->setWordWrap(true);
        info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        banner_ = new QLabel;
        banner_->setFixedSize(192, 64);
        auto* infoRow = new QHBoxLayout;
        infoRow->addWidget(banner_);
        infoRow->addWidget(info_, 1);
        root->addLayout(infoRow);

        auto* split = new QSplitter;
        auto* left = new QWidget;
        auto* ll = new QVBoxLayout(left);
        ll->setContentsMargins(0, 0, 0, 0);
        auto* frow = new QHBoxLayout;
        kind_ = new QComboBox;
        kind_->addItem(QStringLiteral("Tous les types"), -1);
        for (int k = 0; k < GC_KIND_COUNT; ++k) kind_->addItem(QString::fromUtf8(gc_kind_name(static_cast<GcKind>(k))), k);
        filter_ = new QLineEdit;
        filter_->setPlaceholderText(QStringLiteral("Filtrer par nom"));
        frow->addWidget(kind_);
        frow->addWidget(filter_, 1);
        ll->addLayout(frow);
        files_ = new QTreeWidget;
        files_->setColumnCount(3);
        files_->setHeaderLabels({QStringLiteral("Fichier"), QStringLiteral("Type"), QStringLiteral("Taille")});
        files_->setRootIsDecorated(false);
        files_->setUniformRowHeights(true);
        files_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        files_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        ll->addWidget(files_, 1);
        auto* brow = new QHBoxLayout;
        extractSel_ = new QPushButton(QStringLiteral("Extraire la sélection…"));
        extractAll_ = new QPushButton(QStringLiteral("Extraire tout…"));
        exportTex_ = new QPushButton(QStringLiteral("Textures de la sélection en PNG…"));
        for (auto* b : {extractSel_, extractAll_, exportTex_}) b->setEnabled(false);
        brow->addWidget(extractSel_);
        brow->addWidget(extractAll_);
        brow->addWidget(exportTex_);
        brow->addStretch(1);
        ll->addLayout(brow);
        split->addWidget(left);

        preview_ = new QStackedWidget;
        hex_ = new QPlainTextEdit;
        hex_->setReadOnly(true);
        hex_->setFont(QFont(QStringLiteral("monospace")));
        auto* texBox = new QWidget;
        auto* tl = new QVBoxLayout(texBox);
        tl->setContentsMargins(0, 0, 0, 0);
        texList_ = new QListWidget;
        texList_->setViewMode(QListView::IconMode);
        texList_->setIconSize(QSize(128, 128));
        texList_->setResizeMode(QListView::Adjust);
        texList_->setSpacing(6);
        texInfo_ = new QLabel;
        texInfo_->setWordWrap(true);
        tl->addWidget(texList_, 1);
        tl->addWidget(texInfo_);
        model_ = new QPlainTextEdit;
        model_->setReadOnly(true);
        preview_->addWidget(hex_);
        preview_->addWidget(texBox);
        preview_->addWidget(model_);
        split->addWidget(preview_);
        split->setStretchFactor(0, 3);
        split->setStretchFactor(1, 2);
        root->addWidget(split, 1);

        connect(browse, &QPushButton::clicked, this, [this] {
            const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Disque GameCube"), QFileInfo(path_->text()).absolutePath());
            if (!p.isEmpty()) openDisc(p);
        });
        connect(path_, &QLineEdit::returnPressed, this, [this] { openDisc(path_->text()); });
        connect(version_, &QComboBox::currentIndexChanged, this, [this] { showInfo(); });
        connect(kind_, &QComboBox::currentIndexChanged, this, [this] { fillFiles(); });
        connect(filter_, &QLineEdit::textChanged, this, [this] { fillFiles(); });
        connect(files_, &QTreeWidget::itemSelectionChanged, this, [this] { showSelected(); });
        connect(texList_, &QListWidget::currentRowChanged, this, [this](int r) { showTextureInfo(r); });
        connect(extractSel_, &QPushButton::clicked, this, [this] { extract(selected(), false); });
        connect(extractAll_, &QPushButton::clicked, this, [this] {
            std::vector<uint32_t> all;
            for (uint32_t i = 1; src_ && i < src_->disc.count; ++i)
                if (!src_->disc.e[i].is_dir) all.push_back(i);
            extract(all, false);
        });
        connect(exportTex_, &QPushButton::clicked, this, [this] { extract(selected(), true); });
        // checks without a screen (with DBZ_STUDIO_SCREENSHOTS): a disc opened
        // at start, its first #ACT file shown
        if (const QString iso = qEnvironmentVariable("DBZ_STUDIO_GC_ISO"); !iso.isEmpty()) {
            openDisc(iso);
            kind_->setCurrentIndex(kind_->findData(static_cast<int>(GC_KIND_ACT)));
            if (files_->topLevelItemCount() > 0) files_->setCurrentItem(files_->topLevelItem(0));
        }
    }

private:
    void openDisc(const QString& path) {
        auto s = std::make_shared<GcSource>();
#ifdef _WIN32
        s->f = _wfopen(reinterpret_cast<const wchar_t*>(path.utf16()), L"rb");
#else
        s->f = std::fopen(QFile::encodeName(path).constData(), "rb");
#endif
        if (!s->f) {
            QMessageBox::warning(this, QStringLiteral("GameCube"), QStringLiteral("Impossible d'ouvrir %1").arg(path));
            return;
        }
        char err[256] = {0};
        const auto size = static_cast<uint64_t>(QFileInfo(path).size());
        if (!gc_disc_open(&s->disc, readAt, s->f, size, err, sizeof err)) {
            QMessageBox::warning(this, QStringLiteral("GameCube"),
                                 QStringLiteral("Ce fichier n'est pas un disque GameCube lisible : %1").arg(QString::fromUtf8(err)));
            return;
        }
        s->open = true;
        src_ = s;
        path_->setText(path);
        version_->setCurrentIndex(0);
        // kind of every file from its first bytes (a few Ko each)
        kinds_.assign(s->disc.count, GC_KIND_UNKNOWN);
        for (uint32_t i = 1; i < s->disc.count; ++i) {
            if (s->disc.e[i].is_dir) continue;
            uint8_t head[64] = {0};
            const uint32_t n = std::min<uint32_t>(sizeof head, s->disc.e[i].b);
            if (n) gc_disc_read(&s->disc, i, 0, head, n);
            int byMagic = 0;
            kinds_[i] = gc_identify(gc_disc_name(&s->disc, i), head, n, s->disc.e[i].b, &byMagic);
        }
        // banner picture
        banner_->clear();
        const int64_t bi = gc_disc_find(&s->disc, "/opening.bnr");
        bannerText_.clear();
        if (bi > 0) {
            const QByteArray b = s->file(static_cast<uint32_t>(bi), 1u << 20);
            GcBanner bn{};
            QImage pic(96, 32, QImage::Format_RGBA8888);
            const auto* p = reinterpret_cast<const uint8_t*>(b.constData());
            if (gc_bnr_read(p, static_cast<size_t>(b.size()), &bn) && gc_bnr_picture(p, static_cast<size_t>(b.size()), pic.bits())) {
                banner_->setPixmap(QPixmap::fromImage(pic.scaled(192, 64)));
                const char* name = bn.text[0].name[0] ? bn.text[0].name : bn.text[0].short_name;
                bannerText_ = isAscii(name) ? cText(name) : QStringLiteral("(texte en Shift-JIS)");
            }
        }
        for (auto* b : {extractSel_, extractAll_, exportTex_}) b->setEnabled(true);
        showInfo();
        fillFiles();
        ctx_.status(QStringLiteral("Disque GameCube ouvert : %1 fichiers").arg(s->disc.count - 1));
    }

    QString versionId() const {
        const QString manual = version_->currentData().toString();
        if (!manual.isEmpty()) return manual;
        return src_ ? QString::fromLatin1(src_->disc.h.game_id) : QString();
    }

    void showInfo() {
        if (!src_) return;
        const GcDiscHeader& h = src_->disc.h;
        QString known;
        for (const GcVersion& v : kVersions)
            if (versionId() == QLatin1String(v.id)) known = QString::fromUtf8(v.label);
        const bool manual = !version_->currentData().toString().isEmpty();
        uint32_t files = 0;
        for (uint32_t i = 1; i < src_->disc.count; ++i) files += src_->disc.e[i].is_dir ? 0 : 1;
        info_->setText(QStringLiteral("<b>%1</b>%2<br>Code du disque : %3 · version %4 · disque %5 · région %6<br>Titre de l'en-tête : %7%8<br>%9 fichiers, %10")
                           .arg(known.isEmpty() ? QStringLiteral("Version non répertoriée") : known.toHtmlEscaped(),
                                manual ? QStringLiteral(" <i>(choisie manuellement)</i>") : QString(), QString::fromLatin1(h.game_id))
                           .arg(h.version)
                           .arg(h.disc_number + 1)
                           .arg(QString::fromUtf8(gc_region_name(h.region)),
                                isAscii(h.title) ? cText(h.title).toHtmlEscaped() : QStringLiteral("(Shift-JIS, non affichable ici)"),
                                bannerText_.isEmpty() ? QString() : QStringLiteral(" · bannière : ") + bannerText_.toHtmlEscaped())
                           .arg(files)
                           .arg(sizeText(src_->disc.disc_size)));
    }

    void fillFiles() {
        files_->clear();
        if (!src_) return;
        const int want = kind_->currentData().toInt();
        const QString f = filter_->text().trimmed();
        QList<QTreeWidgetItem*> items;
        char path[GC_DISC_PATH_MAX];
        for (uint32_t i = 1; i < src_->disc.count; ++i) {
            if (src_->disc.e[i].is_dir) continue;
            if (want >= 0 && kinds_[i] != want) continue;
            if (!gc_disc_path(&src_->disc, i, path, sizeof path)) continue;
            const QString p = QString::fromLatin1(path);
            if (!f.isEmpty() && !p.contains(f, Qt::CaseInsensitive)) continue;
            auto* it = new QTreeWidgetItem({p, QString::fromUtf8(gc_kind_name(kinds_[i])), sizeText(src_->disc.e[i].b)});
            it->setData(0, Qt::UserRole, i);
            items.append(it);
        }
        files_->addTopLevelItems(items);
    }

    std::vector<uint32_t> selected() const {
        std::vector<uint32_t> out;
        for (QTreeWidgetItem* it : files_->selectedItems()) out.push_back(it->data(0, Qt::UserRole).toUInt());
        return out;
    }

    void showSelected() {
        const auto sel = selected();
        if (!src_ || sel.empty()) return;
        const uint32_t i = sel.front();
        const QByteArray bytes = src_->file(i, kMaxPreview);
        if (bytes.isEmpty() && src_->disc.e[i].b) {
            hex_->setPlainText(QStringLiteral("Lecture impossible ou fichier trop grand pour l'aperçu."));
            preview_->setCurrentWidget(hex_);
            return;
        }
        const GcKind k = kinds_[i];
        if (k == GC_KIND_ACT || k == GC_KIND_TPL) {
            shown_ = textures(bytes);
            texList_->clear();
            for (size_t t = 0; t < shown_.size(); ++t) {
                auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(shown_[t].img.scaled(128, 128, Qt::KeepAspectRatio))),
                                               QStringLiteral("%1 · %2×%3").arg(t).arg(shown_[t].t.w).arg(shown_[t].t.h));
                texList_->addItem(it);
            }
            texInfo_->setText(shown_.empty() ? QStringLiteral("Aucune texture lisible dans ce fichier.")
                                             : QStringLiteral("%1 texture(s). Choisissez-en une pour ses détails.").arg(shown_.size()));
            preview_->setCurrentIndex(1);
            return;
        }
        if (k == GC_KIND_ACO) {
            GcAco m{};
            const auto* p = reinterpret_cast<const uint8_t*>(bytes.constData());
            const size_t n = static_cast<size_t>(bytes.size());
            QString t;
            if (gc_aco_read(p, n, &m)) {
                t += QStringLiteral("Modèle #ACO : %1 os, %2 parties #ACG, %3 noms\n").arg(m.bones).arg(m.parts).arg(m.names);
                t += QStringLiteral("La géométrie des modèles GameCube n'est pas décodée : seule la structure est montrée.\n\n");
                char name[33];
                for (uint32_t b = 0; b < m.names && b < 512; ++b)
                    if (gc_aco_name(p, n, &m, b, name)) t += QStringLiteral("nom %1 : %2\n").arg(b).arg(QString::fromLatin1(name));
                for (uint32_t q = 0; q < m.parts && q < GC_ACO_MAX_PARTS; ++q)
                    t += QStringLiteral("partie %1 : position 0x%2, %3 octets\n").arg(q).arg(m.part[q], 0, 16).arg(gc_aco_part_size(n, &m, q));
            } else {
                t = QStringLiteral("Structure #ACO non lisible.\n\n") + hexDump(bytes, 512);
            }
            model_->setPlainText(t);
            preview_->setCurrentIndex(2);
            return;
        }
        hex_->setPlainText(QStringLiteral("%1 octets, type : %2\n\n").arg(bytes.size()).arg(QString::fromUtf8(gc_kind_name(k))) + hexDump(bytes, 4096));
        preview_->setCurrentWidget(hex_);
    }

    void showTextureInfo(int r) {
        if (r < 0 || r >= static_cast<int>(shown_.size())) return;
        const GcTexInfo& t = shown_[static_cast<size_t>(r)].t;
        texInfo_->setText(QStringLiteral("Texture %1 : %2×%3, format %4%5, niveaux réduits : %6")
                              .arg(r)
                              .arg(t.w)
                              .arg(t.h)
                              .arg(QString::fromUtf8(gc_tex_format_name(t.fmt)),
                                   t.has_pal ? QStringLiteral(" (palette %1, %2 couleurs)").arg(QString::fromUtf8(gc_tlut_format_name(t.tlut_fmt))).arg(t.pal_entries)
                                             : QString())
                              .arg(t.mips));
    }

    // Copies files (or their textures as PNG) to a folder named after the
    // version, on a worker thread; existing files are never overwritten.
    void extract(const std::vector<uint32_t>& which, bool texturesOnly) {
        if (!src_ || which.empty()) {
            QMessageBox::information(this, QStringLiteral("GameCube"), QStringLiteral("Choisissez d'abord des fichiers."));
            return;
        }
        const QString base = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de destination"), studioExportDir());
        if (base.isEmpty()) return;
        const QString outDir = QDir(base).filePath(QStringLiteral("gamecube-%1").arg(versionId().isEmpty() ? QStringLiteral("inconnu") : versionId()));
        auto src = src_;
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        auto done = std::make_shared<std::atomic<int>>(0);
        auto* dlg = new QProgressDialog(texturesOnly ? QStringLiteral("Export des textures…") : QStringLiteral("Extraction…"),
                                        QStringLiteral("Annuler"), 0, static_cast<int>(which.size()), this);
        dlg->setWindowModality(Qt::WindowModal);
        dlg->setMinimumDuration(0);
        auto* watch = new QFutureWatcher<QStringList>(this);
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, dlg, [dlg, done] { dlg->setValue(done->load()); });
        connect(dlg, &QProgressDialog::canceled, this, [cancel] { cancel->store(true); });
        connect(watch, &QFutureWatcher<QStringList>::finished, this, [this, watch, dlg, timer, outDir, cancel] {
            timer->stop();
            timer->deleteLater();
            dlg->close();
            dlg->deleteLater();
            const QStringList r = watch->result();
            watch->deleteLater();
            QString msg = QStringLiteral("%1 : %2").arg(cancel->load() ? QStringLiteral("Annulé") : QStringLiteral("Terminé"), r.value(0));
            if (r.size() > 1) msg += QStringLiteral("\n\nProblèmes :\n") + r.mid(1, 20).join(QLatin1Char('\n'));
            ctx_.status(msg.section(QLatin1Char('\n'), 0, 0));
            QMessageBox::information(this, QStringLiteral("GameCube"), msg + QStringLiteral("\n\nDossier : ") + outDir);
        });
        timer->start(100);
        watch->setFuture(QtConcurrent::run([src, which, texturesOnly, outDir, cancel, done]() -> QStringList {
            QStringList problems;
            int written = 0, skipped = 0;
            char path[GC_DISC_PATH_MAX];
            for (uint32_t i : which) {
                if (cancel->load()) break;
                done->fetch_add(1);
                if (!gc_disc_path(&src->disc, i, path, sizeof path)) continue;
                const QString rel = QString::fromLatin1(path).mid(1); // the FST names are ASCII; "/" prefix removed
                if (rel.contains(QLatin1String(".."))) { problems << rel + QStringLiteral(" : chemin refusé"); continue; }
                if (texturesOnly) {
                    const QByteArray bytes = src->file(i, kMaxPreview);
                    const auto tx = textures(bytes);
                    for (size_t t = 0; t < tx.size(); ++t) {
                        const QString out = QDir(outDir).filePath(QStringLiteral("%1_t%2.png").arg(rel).arg(t, 3, 10, QLatin1Char('0')));
                        if (QFileInfo::exists(out)) { ++skipped; continue; }
                        QDir().mkpath(QFileInfo(out).absolutePath());
                        if (tx[t].img.save(out)) ++written;
                        else problems << out + QStringLiteral(" : écriture impossible");
                    }
                    continue;
                }
                const QString out = QDir(outDir).filePath(rel);
                if (QFileInfo::exists(out)) { ++skipped; continue; }
                QDir().mkpath(QFileInfo(out).absolutePath());
#ifdef _WIN32
                FILE* f = _wfopen(reinterpret_cast<const wchar_t*>(out.utf16()), L"wb");
#else
                FILE* f = std::fopen(QFile::encodeName(out).constData(), "wb");
#endif
                if (!f) { problems << out + QStringLiteral(" : écriture impossible"); continue; }
                int ok;
                {
                    QMutexLocker l(&src->lock);
                    const volatile int stop = 0;
                    ok = gc_disc_copy(&src->disc, i, f, nullptr, nullptr, &stop);
                }
                if (std::fclose(f) != 0) ok = 0;
                if (!ok) {
                    QFile::remove(out);
                    problems << out + QStringLiteral(" : lecture ou écriture incomplète");
                } else {
                    ++written;
                }
            }
            QStringList r{QStringLiteral("%1 fichier(s) écrit(s), %2 déjà présent(s) (non remplacés)").arg(written).arg(skipped)};
            return r + problems;
        }));
    }

    StudioContext& ctx_;
    std::shared_ptr<GcSource> src_;
    std::vector<GcKind> kinds_;
    std::vector<GcTexture> shown_;
    QString bannerText_;
    QLineEdit* path_;
    QComboBox* version_;
    QLabel* info_;
    QLabel* banner_;
    QComboBox* kind_;
    QLineEdit* filter_;
    QTreeWidget* files_;
    QPushButton *extractSel_, *extractAll_, *exportTex_;
    QStackedWidget* preview_;
    QPlainTextEdit* hex_;
    QListWidget* texList_;
    QLabel* texInfo_;
    QPlainTextEdit* model_;
};

} // namespace

DBZ_STUDIO_PAGE(130, "GameCube", [](StudioContext& ctx) -> QWidget* { return new GameCubePage(ctx); });
