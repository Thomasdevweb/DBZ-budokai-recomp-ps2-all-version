// FR : Fenêtre de DBZ Studio : explorateur AFS, galerie de textures (PNG), agrandissement HD en mod, modèles #AMO, éditeur de mods (DEC-102).
#include "studio_window.h"
#include "pages/page_registry.h"

extern "C" {
#include "graphics/ps2_upscale.h"
}

#include <QAbstractListModel>
#include <QApplication>
#include <QCache>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QEventLoop>
#include <QFontDatabase>
#include <QLocale>
#include <QSet>
#include <QSignalBlocker>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

#include <cstring>

namespace {

// Largest side of a replacement made by the tool: the OpenGL renderer's
// guaranteed texture size (ps2_gpu_gl.cpp, max_dim at least 4096 here).
constexpr int kMaxSide = 4096;

struct Preset {
    const char* label;
    int factor;
};
// FR : facteurs par rapport à l'image de la PS2 (448 à 480 lignes) : 720p ≈ x2 (arrondi), 1080p ≈ x2,25 → x3, 2160p ≈ x4,5 → x5, 4320p ≈ x9 → x8 (maximum).
const Preset kPresets[] = {{"HD (720p) : x2", 2}, {"Full HD (1080p) : x3", 3}, {"4K (2160p) : x5", 5}, {"8K (4320p) : x8", 8}};

QImage upscaleImage(const QImage& in, int n, int style, int* used) {
    QImage src = in.convertToFormat(QImage::Format_RGBA8888);
    const int w = src.width(), h = src.height();
    while (n >= PS2_UPSCALE_MIN && std::max(w, h) * n > kMaxSide) --n;
    if (used) *used = n;
    if (n < PS2_UPSCALE_MIN || w <= 0 || h <= 0) return {};
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) memcpy(px.data() + static_cast<size_t>(y) * w * 4, src.constScanLine(y), static_cast<size_t>(w) * 4);
    uint8_t* out = ps2_upscale(px.data(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), n, style);
    if (!out) return {};
    QImage r(w * n, h * n, QImage::Format_RGBA8888);
    for (int y = 0; y < h * n; ++y) memcpy(r.scanLine(y), out + static_cast<size_t>(y) * w * n * 4, static_cast<size_t>(w) * n * 4);
    std::free(out);
    return r;
}

// "<16 hex>..." at the start of a file name, as the game reads it
quint64 nameOfFile(const QString& file) {
    QString b = QFileInfo(file).completeBaseName();
    if (b.size() < 16) return 0;
    bool ok = false;
    quint64 h = b.left(16).toULongLong(&ok, 16);
    if (!ok || (b.size() > 16 && !QStringLiteral("_- .").contains(b.at(16)))) return 0;
    return h;
}

QString hexName(quint64 h) { return QStringLiteral("%1").arg(h, 16, 16, QChar('0')); }

QPixmap checker(const QImage& img, int w, int h) {
    QPixmap pm(w, h);
    QPainter p(&pm);
    for (int y = 0; y < h; y += 8)
        for (int x = 0; x < w; x += 8) p.fillRect(x, y, 8, 8, ((x + y) / 8) & 1 ? QColor(52, 56, 66) : QColor(40, 43, 51));
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    QSize s = img.size().scaled(w, h, Qt::KeepAspectRatio);
    p.drawImage(QRect((w - s.width()) / 2, (h - s.height()) / 2, s.width(), s.height()), img);
    return pm;
}

bool writePng(const QImage& img, const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || !img.save(&f, "PNG")) return false;
    return f.commit();
}

} // namespace

// ---- texture gallery model

struct TexItem {
    int disc = -1;   // index in GameData::textures(), -1 for a file
    QString path;    // PNG file (export folder)
    quint64 name = 0;
    QString caption;
};

class TextureModel : public QAbstractListModel {
public:
    explicit TextureModel(QObject* parent) : QAbstractListModel(parent), thumbs_(3000) {}
    GameData* game = nullptr;
    QList<TexItem> items;

    void reset(QList<TexItem> v) {
        beginResetModel();
        items = std::move(v);
        thumbs_.clear();
        endResetModel();
    }
    int rowCount(const QModelIndex& p) const override { return p.isValid() ? 0 : static_cast<int>(items.size()); }
    QImage image(int row) const {
        if (row < 0 || row >= items.size()) return {};
        const TexItem& it = items[row];
        if (it.disc >= 0 && game) return game->textureImage(game->textures()[static_cast<size_t>(it.disc)]);
        return QImage(it.path).convertToFormat(QImage::Format_RGBA8888);
    }
    QVariant data(const QModelIndex& i, int role) const override {
        if (!i.isValid() || i.row() >= items.size()) return {};
        const TexItem& it = items[i.row()];
        if (role == Qt::DisplayRole) return it.caption;
        if (role == Qt::ToolTipRole) return it.name ? hexName(it.name) : QStringLiteral("(pas de nom de pack)");
        if (role == Qt::DecorationRole) {
            if (QPixmap* p = thumbs_.object(i.row())) return *p;
            QPixmap pm = checker(image(i.row()), 96, 96);
            thumbs_.insert(i.row(), new QPixmap(pm));
            return pm;
        }
        return {};
    }

private:
    mutable QCache<int, QPixmap> thumbs_;
};

// ---- window

StudioWindow::StudioWindow(QWidget* parent) : QMainWindow(parent), data_(std::make_unique<GameData>()), store_(studioModsDir()) {
#ifndef DBZ_STUDIO_VERSION
#define DBZ_STUDIO_VERSION "dev"
#endif
    setWindowTitle(QStringLiteral("DBZ Studio %1 — Dragon Ball Z Budokai (SLPS-25174)").arg(QLatin1String(DBZ_STUDIO_VERSION)));
    resize(1360, 860);
    auto* central = new QWidget;
    auto* row = new QHBoxLayout(central);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    nav_ = new QListWidget;
    nav_->setObjectName(QStringLiteral("nav"));
    nav_->setFixedWidth(210);
    pages_ = new QStackedWidget;
    const QStringList names = {QStringLiteral("Projet"), QStringLiteral("Archives AFS"), QStringLiteral("Textures"),
                               QStringLiteral("Agrandissement HD"), QStringLiteral("Modèles 3D"), QStringLiteral("Mods")};
    for (const auto& n : names) nav_->addItem(n);
    pages_->addWidget(buildHome());
    pages_->addWidget(buildArchives());
    pages_->addWidget(buildTextures());
    pages_->addWidget(buildUpscale());
    pages_->addWidget(buildModels());
    pages_->addWidget(buildMods());
    // pages of the other modules (pages/page_registry.h)
    ctx_.game = data_.get();
    ctx_.status = [this](const QString& t) { status(t); };
    ctx_.dataDir = [] { return studioDataDir(); };
    for (const auto& def : studioPages()) {
        nav_->addItem(def.name);
        pages_->addWidget(def.make(ctx_));
    }
    connect(nav_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
    nav_->setCurrentRow(0);
    row->addWidget(nav_);
    row->addWidget(pages_, 1);
    setCentralWidget(central);
    status(QStringLiteral("Dossier des données : %1").arg(studioDataDir()));
    refreshMods();
    QString iso = launcherIso();
    if (!iso.isEmpty() && QFileInfo::exists(iso)) {
        isoEdit_->setText(iso);
        openIso(iso);
    }
}

StudioWindow::~StudioWindow() = default;

void StudioWindow::screenshots(const QString& dir) {
    QDir().mkpath(dir);
    if (data_->isOpen() && !data_->catalogued()) {
        data_->buildCatalogue({}, nullptr);
        refreshTextures();
        refreshModels();
    }
    if (texModel_->rowCount({}) > 0) {
        texView_->setCurrentIndex(texModel_->index(std::min(40, texModel_->rowCount({}) - 1)));
        previewUpscale();
    }
    if (modelTable_->rowCount() > 0) modelTable_->selectRow(0);
    for (int i = 0; i < pages_->count(); ++i) {
        nav_->setCurrentRow(i);
        QApplication::processEvents();
        grab().save(QStringLiteral("%1/page-%2.png").arg(dir).arg(i + 1));
    }
}

void StudioWindow::status(const QString& text) { statusBar()->showMessage(text); }

bool StudioWindow::runTask(const QString& title, const std::function<void(const std::function<bool(int, int)>&)>& work) {
    QProgressDialog dlg(title, QStringLiteral("Annuler"), 0, 100, this);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(0);
    dlg.setValue(0);
    std::atomic<bool> cancel{false};
    std::atomic<int> done{0}, total{1};
    connect(&dlg, &QProgressDialog::canceled, this, [&] { cancel = true; });
    QFutureWatcher<void> watch;
    QEventLoop loop;
    connect(&watch, &QFutureWatcher<void>::finished, &loop, &QEventLoop::quit);
    QTimer timer;
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        dlg.setMaximum(std::max(1, total.load()));
        dlg.setValue(std::min(done.load(), total.load()));
    });
    timer.start(100);
    watch.setFuture(QtConcurrent::run([&] {
        work([&](int d, int t) {
            done = d;
            total = t;
            return !cancel.load();
        });
    }));
    loop.exec();
    timer.stop();
    return !cancel.load();
}

// ---- Projet

QWidget* StudioWindow::buildHome() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(28, 24, 28, 24);
    auto* title = new QLabel(QStringLiteral("DBZ Studio"));
    title->setObjectName(QStringLiteral("title"));
    auto* sub = new QLabel(QStringLiteral("Explorer le disque, extraire les textures et les modèles, créer des mods. "
                                          "L'ISO n'est jamais modifiée : elle est lue seulement."));
    sub->setWordWrap(true);
    v->addWidget(title);
    v->addWidget(sub);
    auto* box = new QGroupBox(QStringLiteral("Disque du jeu (ISO)"));
    auto* bl = new QHBoxLayout(box);
    isoEdit_ = new QLineEdit;
    isoEdit_->setPlaceholderText(QStringLiteral("Chemin de l'ISO de Dragon Ball Z (SLPS-25174)"));
    auto* browse = new QPushButton(QStringLiteral("Parcourir..."));
    auto* open = new QPushButton(QStringLiteral("Ouvrir"));
    open->setObjectName(QStringLiteral("primary"));
    bl->addWidget(isoEdit_, 1);
    bl->addWidget(browse);
    bl->addWidget(open);
    v->addWidget(box);
    connect(browse, &QPushButton::clicked, this, [this] {
        QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Choisir l'ISO"), QFileInfo(isoEdit_->text()).absolutePath(),
                                                 QStringLiteral("Images de disque (*.iso *.ISO);;Tous les fichiers (*)"));
        if (!f.isEmpty()) {
            isoEdit_->setText(f);
            openIso(f);
        }
    });
    connect(open, &QPushButton::clicked, this, [this] { openIso(isoEdit_->text()); });
    isoInfo_ = new QLabel(QStringLiteral("Aucun disque ouvert."));
    isoInfo_->setWordWrap(true);
    isoInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(isoInfo_);
    auto* analyseB = new QPushButton(QStringLiteral("Analyser le disque (textures et modèles 3D)"));
    analyseB->setObjectName(QStringLiteral("primary"));
    connect(analyseB, &QPushButton::clicked, this, [this] { analyse(); });
    v->addWidget(analyseB, 0, Qt::AlignLeft);
    auto* paths = new QGroupBox(QStringLiteral("Dossiers partagés avec le launcher et le jeu"));
    auto* pf = new QFormLayout(paths);
    auto link = [this](const QString& path) {
        auto* b = new QPushButton(QDir::toNativeSeparators(path));
        b->setObjectName(QStringLiteral("link"));
        connect(b, &QPushButton::clicked, this, [path] {
            QDir().mkpath(path);
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        return b;
    };
    pf->addRow(QStringLiteral("Mods :"), link(studioModsDir()));
    pf->addRow(QStringLiteral("Textures exportées par le jeu :"), link(studioExportDir()));
    v->addWidget(paths);
    auto* note = new QLabel(QStringLiteral(
        "Les mods créés ici sont des dossiers « mods/<id> » avec un fichier mod.json. Ils s'activent dans le launcher (écran Mods) "
        "ou sur la page Mods de cet outil, et sont chargés au démarrage du jeu."));
    note->setWordWrap(true);
    note->setObjectName(QStringLiteral("muted"));
    v->addWidget(note);
    v->addStretch(1);
    return w;
}

void StudioWindow::openIso(const QString& path) {
    if (path.isEmpty()) return;
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    bool ok = data_->open(path, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("ISO"), QStringLiteral("Lecture impossible : %1").arg(err));
        return;
    }
    QString s = QStringLiteral("<b>%1</b> — exécutable %2%3<br>")
                    .arg(QFileInfo(path).fileName().toHtmlEscaped(), data_->bootName().toHtmlEscaped(),
                         data_->volumeId().isEmpty() ? QString() : QStringLiteral(", volume « %1 »").arg(data_->volumeId().toHtmlEscaped()));
    for (const auto& a : data_->archives())
        s += QStringLiteral("%1 : %2 entrées, %3 Mo<br>").arg(a.path).arg(a.entries.size()).arg(a.size / 1048576.0, 0, 'f', 1);
    if (data_->bootName() != QLatin1String("SLPS-25174"))
        s += QStringLiteral("<br>⚠ Ce n'est pas le disque SLPS-25174 : les formats du jeu peuvent ne pas être reconnus.");
    isoInfo_->setText(s);
    refreshArchives();
    texModel_->reset({});
    modelTable_->setRowCount(0);
    status(QStringLiteral("Disque ouvert. Lancez l'analyse pour lister les textures et les modèles."));
}

void StudioWindow::analyse() {
    if (!data_->isOpen()) {
        QMessageBox::information(this, QStringLiteral("Analyse"), QStringLiteral("Ouvrez d'abord l'ISO."));
        return;
    }
    GameData* d = data_.get();
    std::atomic<bool> stop{false};
    bool ok = runTask(QStringLiteral("Analyse des archives..."), [d, &stop](const std::function<bool(int, int)>& progress) {
        d->buildCatalogue([&](int a, int b) { if (!progress(a, b)) stop = true; }, &stop);
    });
    if (!ok) {
        status(QStringLiteral("Analyse annulée."));
        return;
    }
    size_t named = 0;
    for (const auto& t : d->textures()) named += t.name != 0;
    status(QStringLiteral("%1 textures (%2 avec un nom de pack), %3 modèles.").arg(d->textures().size()).arg(named).arg(d->models().size()));
    refreshTextures();
    refreshModels();
}

// ---- Archives

QWidget* StudioWindow::buildArchives() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    auto* split = new QSplitter;
    archTree_ = new QTreeWidget;
    archTree_->setHeaderLabels({QStringLiteral("Entrée"), QStringLiteral("Type"), QStringLiteral("Taille"), QStringLiteral("Position")});
    archTree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    archTree_->setUniformRowHeights(true);
    split->addWidget(archTree_);
    auto* right = new QWidget;
    auto* rv = new QVBoxLayout(right);
    entryInfo_ = new QLabel(QStringLiteral("Choisissez une entrée."));
    entryInfo_->setWordWrap(true);
    hex_ = new QPlainTextEdit;
    hex_->setReadOnly(true);
    hex_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    rv->addWidget(entryInfo_);
    rv->addWidget(hex_, 1);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    v->addWidget(split, 1);
    auto* buttons = new QHBoxLayout;
    auto* exSel = new QPushButton(QStringLiteral("Extraire la sélection..."));
    auto* exAll = new QPushButton(QStringLiteral("Extraire toute l'archive..."));
    auto* repl = new QPushButton(QStringLiteral("Remplacer l'entrée dans un mod..."));
    buttons->addWidget(exSel);
    buttons->addWidget(exAll);
    buttons->addStretch(1);
    buttons->addWidget(repl);
    v->addLayout(buttons);
    connect(archTree_, &QTreeWidget::itemSelectionChanged, this, [this] { showEntry(); });
    connect(exSel, &QPushButton::clicked, this, [this] { extractEntries(false); });
    connect(exAll, &QPushButton::clicked, this, [this] { extractEntries(true); });
    connect(repl, &QPushButton::clicked, this, [this] { replaceEntryInMod(); });
    return w;
}

void StudioWindow::refreshArchives() {
    archTree_->clear();
    const auto& arcs = data_->archives();
    for (int a = 0; a < static_cast<int>(arcs.size()); ++a) {
        auto* top = new QTreeWidgetItem({arcs[a].path, QStringLiteral("AFS"), QString::number(arcs[a].entries.size()) + QStringLiteral(" entrées"), {}});
        top->setData(0, Qt::UserRole, a);
        top->setData(0, Qt::UserRole + 1, -1);
        QList<QTreeWidgetItem*> kids;
        for (int e = 0; e < static_cast<int>(arcs[a].entries.size()); ++e) {
            const auto& x = arcs[a].entries[e];
            auto* it = new QTreeWidgetItem({QString::number(e), x.sig, QLocale().formattedDataSize(x.size), QStringLiteral("0x%1").arg(x.offset, 8, 16, QChar('0'))});
            it->setData(0, Qt::UserRole, a);
            it->setData(0, Qt::UserRole + 1, e);
            kids.append(it);
        }
        top->addChildren(kids);
        archTree_->addTopLevelItem(top);
    }
    archTree_->resizeColumnToContents(0);
}

void StudioWindow::showEntry() {
    auto* it = archTree_->currentItem();
    if (!it || it->data(0, Qt::UserRole + 1).toInt() < 0) return;
    int a = it->data(0, Qt::UserRole).toInt(), e = it->data(0, Qt::UserRole + 1).toInt();
    const auto& x = data_->archives()[static_cast<size_t>(a)].entries[static_cast<size_t>(e)];
    QByteArray b = data_->entry(a, e).left(1024);
    QString info = QStringLiteral("<b>%1, entrée %2</b> — %3, %4 octets").arg(data_->archives()[static_cast<size_t>(a)].path).arg(e).arg(x.sig).arg(x.size);
    if (x.sig == QLatin1String("#AMT")) info += QStringLiteral("<br>Archive de textures : voir la page Textures.");
    else if (x.sig == QLatin1String("#AMO")) info += QStringLiteral("<br>Modèle 3D : voir la page Modèles 3D.");
    else if (x.sig == QLatin1String("#AMB")) info += QStringLiteral("<br>Paquet (modèles, textures, animations...).");
    entryInfo_->setText(info);
    QString hex;
    for (int o = 0; o < b.size(); o += 16) {
        QString line = QStringLiteral("%1  ").arg(o, 6, 16, QChar('0')), asc;
        for (int k = 0; k < 16; ++k) {
            if (o + k < b.size()) {
                auto c = static_cast<unsigned char>(b[o + k]);
                line += QStringLiteral("%1 ").arg(c, 2, 16, QChar('0'));
                asc += c >= 32 && c < 127 ? QChar(c) : QChar('.');
            } else line += QStringLiteral("   ");
        }
        hex += line + QStringLiteral(" ") + asc + QLatin1Char('\n');
    }
    hex_->setPlainText(hex);
}

void StudioWindow::extractEntries(bool wholeArchive) {
    QList<QPair<int, int>> want;
    if (wholeArchive) {
        auto* it = archTree_->currentItem();
        if (!it) return;
        int a = it->data(0, Qt::UserRole).toInt();
        for (int e = 0; e < static_cast<int>(data_->archives()[static_cast<size_t>(a)].entries.size()); ++e) want.append({a, e});
    } else {
        for (auto* it : archTree_->selectedItems())
            if (it->data(0, Qt::UserRole + 1).toInt() >= 0) want.append({it->data(0, Qt::UserRole).toInt(), it->data(0, Qt::UserRole + 1).toInt()});
    }
    if (want.isEmpty()) return;
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de destination"));
    if (dir.isEmpty()) return;
    GameData* d = data_.get();
    std::atomic<int> written{0}, failed{0};
    runTask(QStringLiteral("Extraction..."), [&, d](const std::function<bool(int, int)>& progress) {
        for (int i = 0; i < want.size(); ++i) {
            if (!progress(i, static_cast<int>(want.size()))) return;
            auto [a, e] = want[i];
            const auto& x = d->archives()[static_cast<size_t>(a)].entries[static_cast<size_t>(e)];
            QString tag = x.sig;
            tag.remove(QLatin1Char('#'));
            QString base = QFileInfo(d->archives()[static_cast<size_t>(a)].path).completeBaseName();
            QString path = QStringLiteral("%1/%2/%3_%4.%5").arg(dir, base).arg(e, 4, 10, QChar('0')).arg(tag.isEmpty() ? QStringLiteral("bin") : tag, QStringLiteral("bin"));
            QDir().mkpath(QFileInfo(path).absolutePath());
            QByteArray b = d->entry(a, e);
            QSaveFile f(path);
            if (f.open(QIODevice::WriteOnly) && f.write(b) == b.size() && f.commit()) ++written;
            else ++failed;
        }
    });
    status(QStringLiteral("%1 fichier(s) écrit(s) dans %2%3").arg(written.load()).arg(dir).arg(failed ? QStringLiteral(", %1 échec(s)").arg(failed.load()) : QString()));
}

void StudioWindow::replaceEntryInMod() {
    auto* it = archTree_->currentItem();
    if (!it || it->data(0, Qt::UserRole + 1).toInt() < 0) {
        QMessageBox::information(this, QStringLiteral("Mod"), QStringLiteral("Choisissez une entrée d'archive."));
        return;
    }
    int a = it->data(0, Qt::UserRole).toInt(), e = it->data(0, Qt::UserRole + 1).toInt();
    QString src = QFileDialog::getOpenFileName(this, QStringLiteral("Fichier qui remplacera l'entrée %1").arg(e));
    if (src.isEmpty()) return;
    // FR : le fichier doit tenir à la place de l'original (jusqu'à l'entrée suivante) : le chargeur du jeu exige la disposition d'origine (DEC-101).
    const AfsInfo& arc = data_->archives()[static_cast<size_t>(a)];
    const quint32 off = arc.entries[static_cast<size_t>(e)].offset;
    quint64 next = arc.size;
    for (const auto& x : arc.entries)
        if (x.offset > off && x.offset < next) next = x.offset;
    const quint64 room = (next - off) / 2048 * 2048;
    if (QFileInfo(src).size() > static_cast<qint64>(room)) {
        QMessageBox::warning(this, QStringLiteral("Mod"),
                             QStringLiteral("Fichier trop grand : %1 octets, la place de l'original est de %2 octets. "
                                            "Le jeu exige que ses archives gardent leur disposition : un fichier plus grand n'est pas pris en charge.")
                                 .arg(QFileInfo(src).size())
                                 .arg(room));
        return;
    }
    QString id = targetMod(QStringLiteral("fichiers"));
    if (id.isEmpty()) return;
    QString rel = QStringLiteral("files/%1_%2.bin").arg(QFileInfo(data_->archives()[static_cast<size_t>(a)].path).completeBaseName()).arg(e);
    QString dst = store_.modPath(id) + QLatin1Char('/') + rel;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    QFile::remove(dst);
    if (!QFile::copy(src, dst)) {
        QMessageBox::warning(this, QStringLiteral("Mod"), QStringLiteral("Copie impossible vers %1").arg(dst));
        return;
    }
    const QString arch = data_->archives()[static_cast<size_t>(a)].path;
    draft_.files.erase(std::remove_if(draft_.files.begin(), draft_.files.end(),
                                      [&](const ModFileRow& r) { return r.archive.compare(arch, Qt::CaseInsensitive) == 0 && r.entry == static_cast<quint32>(e); }),
                       draft_.files.end());
    draft_.files.append({arch, static_cast<quint32>(e), rel});
    draftToForm();
    saveMod();
}

// ---- Textures

QWidget* StudioWindow::buildTextures() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    auto* top = new QHBoxLayout;
    texSource_ = new QComboBox;
    texSource_->addItems({QStringLiteral("Disque : textures #AMT"), QStringLiteral("Textures exportées par le jeu (dossier textures)")});
    texFilter_ = new QLineEdit;
    texFilter_->setPlaceholderText(QStringLiteral("Filtrer (nom de pack, n° d'entrée, taille...)"));
    texNamedOnly_ = new QCheckBox(QStringLiteral("Avec un nom de pack seulement"));
    top->addWidget(texSource_);
    top->addWidget(texFilter_, 1);
    top->addWidget(texNamedOnly_);
    v->addLayout(top);
    auto* split = new QSplitter;
    texView_ = new QListView;
    texView_->setViewMode(QListView::IconMode);
    texView_->setIconSize(QSize(96, 96));
    texView_->setGridSize(QSize(124, 136));
    texView_->setResizeMode(QListView::Adjust);
    texView_->setUniformItemSizes(true);
    texView_->setMovement(QListView::Static);
    texView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    texModel_ = new TextureModel(this);
    texModel_->game = data_.get();
    texView_->setModel(texModel_);
    split->addWidget(texView_);
    auto* right = new QWidget;
    auto* rv = new QVBoxLayout(right);
    auto* scroll = new QScrollArea;
    texPreview_ = new QLabel;
    texPreview_->setAlignment(Qt::AlignCenter);
    scroll->setWidget(texPreview_);
    scroll->setWidgetResizable(true);
    texZoom_ = new QSlider(Qt::Horizontal);
    texZoom_->setRange(1, 8);
    texZoom_->setValue(2);
    texInfo_ = new QLabel;
    texInfo_->setWordWrap(true);
    texInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rv->addWidget(scroll, 1);
    auto* zr = new QHBoxLayout;
    zr->addWidget(new QLabel(QStringLiteral("Zoom")));
    zr->addWidget(texZoom_, 1);
    rv->addLayout(zr);
    rv->addWidget(texInfo_);
    auto* save = new QPushButton(QStringLiteral("Enregistrer en PNG..."));
    auto* all = new QPushButton(QStringLiteral("Extraire toutes les images (PNG)..."));
    all->setObjectName(QStringLiteral("primary"));
    auto* repl = new QPushButton(QStringLiteral("Remplacer par une image (dans un mod)..."));
    auto* conv = new QPushButton(QStringLiteral("Convertir des images en PNG..."));
    for (auto* b : {all, save, repl, conv}) rv->addWidget(b);
    split->addWidget(right);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    v->addWidget(split, 1);
    connect(texSource_, &QComboBox::currentIndexChanged, this, [this] { refreshTextures(); });
    connect(texFilter_, &QLineEdit::textChanged, this, [this] { refreshTextures(); });
    connect(texNamedOnly_, &QCheckBox::toggled, this, [this] { refreshTextures(); });
    connect(texView_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { showTexture(); });
    connect(texZoom_, &QSlider::valueChanged, this, [this] { showTexture(); });
    connect(save, &QPushButton::clicked, this, [this] { saveTexturePng(); });
    connect(all, &QPushButton::clicked, this, [this] { extractAllTextures(); });
    connect(repl, &QPushButton::clicked, this, [this] { replaceTextureInMod(); });
    connect(conv, &QPushButton::clicked, this, [this] { convertImages(); });
    return w;
}

void StudioWindow::refreshTextures() {
    QList<TexItem> items;
    const QString f = texFilter_->text().trimmed().toLower();
    const bool namedOnly = texNamedOnly_->isChecked();
    if (texSource_->currentIndex() == 0) {
        const auto& t = data_->textures();
        for (int i = 0; i < static_cast<int>(t.size()); ++i) {
            const TexRef& r = t[static_cast<size_t>(i)];
            if (namedOnly && !r.name) continue;
            TexItem it;
            it.disc = i;
            it.name = r.name;
            it.caption = QStringLiteral("e%1 #%2\n%3x%4").arg(r.entry).arg(r.index).arg(r.t.w).arg(r.t.h);
            if (!f.isEmpty() && !(it.caption.toLower().contains(f) || hexName(r.name).contains(f) || r.fileStem().contains(f))) continue;
            items.append(it);
        }
    } else {
        QDir dir(studioExportDir());
        const QStringList files = dir.entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name);
        for (const auto& n : files) {
            TexItem it;
            it.path = dir.filePath(n);
            it.name = nameOfFile(n);
            if (namedOnly && !it.name) continue;
            it.caption = QFileInfo(n).completeBaseName().left(16);
            if (!f.isEmpty() && !n.toLower().contains(f)) continue;
            items.append(it);
        }
    }
    texModel_->reset(items);
    status(QStringLiteral("%1 texture(s) affichée(s).").arg(items.size()));
}

void StudioWindow::showTexture() {
    int row = texView_->currentIndex().row();
    QImage img = texModel_->image(row);
    if (img.isNull()) {
        texPreview_->clear();
        texInfo_->clear();
        return;
    }
    int z = texZoom_->value();
    texPreview_->setPixmap(checker(img, img.width() * z, img.height() * z));
    const TexItem& it = texModel_->items[row];
    QString s;
    if (it.disc >= 0) {
        const TexRef& r = data_->textures()[static_cast<size_t>(it.disc)];
        s = QStringLiteral("<b>%1</b><br>%2, entrée %3, archive #AMT à 0x%4, texture %5<br>")
                .arg(r.label(), data_->archives()[static_cast<size_t>(r.arch)].path)
                .arg(r.entry)
                .arg(r.arcOff, 0, 16)
                .arg(r.index);
    } else {
        s = QStringLiteral("<b>%1 x %2</b><br>%3<br>").arg(img.width()).arg(img.height()).arg(QDir::toNativeSeparators(it.path));
    }
    s += it.name ? QStringLiteral("Nom dans un pack de textures : <b>%1.png</b>").arg(hexName(it.name))
                 : QStringLiteral("⚠ Pas de nom de pack calculable (taille non puissance de 2) : utilisez le dossier exporté par le jeu.");
    texInfo_->setText(s);
}

void StudioWindow::saveTexturePng() {
    int row = texView_->currentIndex().row();
    QImage img = texModel_->image(row);
    if (img.isNull()) return;
    const TexItem& it = texModel_->items[row];
    QString stem = it.disc >= 0 ? data_->textures()[static_cast<size_t>(it.disc)].fileStem() : QFileInfo(it.path).completeBaseName();
    QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Enregistrer en PNG"), stem + QStringLiteral(".png"), QStringLiteral("PNG (*.png)"));
    if (f.isEmpty()) return;
    if (!writePng(img, f)) QMessageBox::warning(this, QStringLiteral("PNG"), QStringLiteral("Écriture impossible : %1").arg(f));
    else status(QStringLiteral("Écrit : %1").arg(f));
}

void StudioWindow::extractAllTextures() {
    if (texModel_->items.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Textures"), QStringLiteral("Aucune texture : ouvrez l'ISO et lancez l'analyse (page Projet)."));
        return;
    }
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier où écrire les PNG"));
    if (dir.isEmpty()) return;
    QList<TexItem> items = texModel_->items;
    GameData* d = data_.get();
    std::atomic<int> written{0}, failed{0};
    bool done = runTask(QStringLiteral("Extraction des images en PNG..."), [&, d](const std::function<bool(int, int)>& progress) {
        for (int i = 0; i < items.size(); ++i) {
            if (!progress(i, static_cast<int>(items.size()))) return;
            const TexItem& it = items[i];
            QImage img;
            QString path;
            if (it.disc >= 0) {
                const TexRef& r = d->textures()[static_cast<size_t>(it.disc)];
                img = d->textureImage(r);
                path = QStringLiteral("%1/%2/%3.png").arg(dir, QFileInfo(d->archives()[static_cast<size_t>(r.arch)].path).completeBaseName(), r.fileStem());
            } else {
                img = QImage(it.path);
                path = dir + QLatin1Char('/') + QFileInfo(it.path).fileName();
            }
            if (!img.isNull() && writePng(img, path)) ++written;
            else ++failed;
        }
    });
    status(QStringLiteral("%1%2 PNG écrit(s) dans %3%4")
               .arg(done ? QString() : QStringLiteral("Annulé : "))
               .arg(written.load())
               .arg(dir)
               .arg(failed ? QStringLiteral(", %1 échec(s)").arg(failed.load()) : QString()));
}

void StudioWindow::replaceTextureInMod() {
    int row = texView_->currentIndex().row();
    QImage orig = texModel_->image(row);
    if (orig.isNull()) return;
    const TexItem& it = texModel_->items[row];
    if (!it.name) {
        QMessageBox::information(this, QStringLiteral("Mod"),
                                 QStringLiteral("Cette texture n'a pas de nom de pack calculable. Lancez le jeu avec l'export des textures "
                                                "(launcher, écran Mods) puis choisissez-la dans « Textures exportées par le jeu »."));
        return;
    }
    QString src = QFileDialog::getOpenFileName(this, QStringLiteral("Nouvelle image"), {},
                                               QStringLiteral("Images (*.png *.jpg *.jpeg *.bmp *.tga *.webp *.tif *.tiff *.gif)"));
    if (src.isEmpty()) return;
    QImageReader reader(src);
    QImage img = reader.read();
    if (img.isNull()) {
        QMessageBox::warning(this, QStringLiteral("Image"), QStringLiteral("Lecture impossible : %1").arg(reader.errorString()));
        return;
    }
    // FR : jamais de déformation : même rapport largeur / hauteur que l'original (à 1 % près).
    double ro = double(orig.width()) / orig.height(), rn = double(img.width()) / img.height();
    if (std::abs(ro - rn) > 0.01 * ro) {
        QMessageBox::warning(this, QStringLiteral("Image"),
                             QStringLiteral("Proportions différentes : l'original fait %1 x %2, l'image %3 x %4. "
                                            "Le jeu étirerait l'image ; recadrez-la d'abord.")
                                 .arg(orig.width()).arg(orig.height()).arg(img.width()).arg(img.height()));
        return;
    }
    if (std::max(img.width(), img.height()) > kMaxSide) {
        QMessageBox::warning(this, QStringLiteral("Image"), QStringLiteral("Image trop grande : %1 pixels de côté au plus.").arg(kMaxSide));
        return;
    }
    QString id = targetMod(QStringLiteral("textures"));
    if (id.isEmpty()) return;
    if (draft_.textures.isEmpty()) {
        draft_.textures = QStringLiteral("textures");
        draftToForm();
        saveMod();
    }
    QString dst = QStringLiteral("%1/%2/%3.png").arg(store_.modPath(id), draft_.textures, hexName(it.name));
    if (!writePng(img.convertToFormat(QImage::Format_RGBA8888), dst)) {
        QMessageBox::warning(this, QStringLiteral("Mod"), QStringLiteral("Écriture impossible : %1").arg(dst));
        return;
    }
    status(QStringLiteral("Texture ajoutée au mod « %1 » : %2").arg(id, dst));
}

void StudioWindow::convertImages() {
    QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Images à convertir en PNG"), {},
                                                      QStringLiteral("Images (*.jpg *.jpeg *.bmp *.tga *.webp *.tif *.tiff *.gif *.ppm *.png)"));
    if (files.isEmpty()) return;
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier où écrire les PNG"));
    if (dir.isEmpty()) return;
    int ok = 0;
    QStringList bad;
    for (const auto& f : files) {
        QImage img = QImageReader(f).read();
        if (!img.isNull() && writePng(img.convertToFormat(QImage::Format_RGBA8888), dir + QLatin1Char('/') + QFileInfo(f).completeBaseName() + QStringLiteral(".png")))
            ++ok;
        else
            bad << QFileInfo(f).fileName();
    }
    status(QStringLiteral("%1 image(s) convertie(s)%2").arg(ok).arg(bad.isEmpty() ? QString() : QStringLiteral(", illisibles : ") + bad.join(QStringLiteral(", "))));
}

// ---- Agrandissement HD

QWidget* StudioWindow::buildUpscale() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    auto* form = new QFormLayout;
    upPreset_ = new QComboBox;
    for (const auto& p : kPresets) upPreset_->addItem(QString::fromUtf8(p.label), p.factor);
    upPreset_->setCurrentIndex(1);
    upStyle_ = new QComboBox;
    upStyle_->addItem(QStringLiteral("Standard (textures peintes, décors)"), PS2_UPSCALE_STANDARD);
    upStyle_->addItem(QStringLiteral("Art numérique (visages, logos, textes : contours nets)"), PS2_UPSCALE_DIGITAL);
    upSource_ = new QComboBox;
    upSource_->addItems({QStringLiteral("Textures sélectionnées (page Textures)"), QStringLiteral("Toutes les textures du disque qui ont un nom de pack"),
                         QStringLiteral("Toutes les textures exportées par le jeu (dossier textures)")});
    upModName_ = new QLineEdit(QStringLiteral("Textures HD"));
    form->addRow(QStringLiteral("Qualité :"), upPreset_);
    form->addRow(QStringLiteral("Style :"), upStyle_);
    form->addRow(QStringLiteral("Textures :"), upSource_);
    form->addRow(QStringLiteral("Nom du mod créé :"), upModName_);
    v->addLayout(form);
    auto* row = new QHBoxLayout;
    auto* prev = new QPushButton(QStringLiteral("Aperçu de la texture choisie"));
    auto* make = new QPushButton(QStringLiteral("Créer le mod de textures HD"));
    make->setObjectName(QStringLiteral("primary"));
    row->addWidget(prev);
    row->addWidget(make);
    row->addStretch(1);
    v->addLayout(row);
    auto* cmp = new QHBoxLayout;
    auto mk = [](QLabel*& l) {
        auto* s = new QScrollArea;
        l = new QLabel;
        l->setAlignment(Qt::AlignCenter);
        s->setWidget(l);
        s->setWidgetResizable(true);
        return s;
    };
    cmp->addWidget(mk(upBefore_), 1);
    cmp->addWidget(mk(upAfter_), 1);
    v->addLayout(cmp, 1);
    upInfo_ = new QLabel(QStringLiteral(
        "Les textures agrandies sont écrites dans un mod (mods/<id>/textures/<nom>.png) que le jeu charge à la place des originales, "
        "sans modifier le disque. Côté le plus grand limité à %1 pixels (limite du rendu) : le facteur est réduit pour les grandes textures. "
        "Le jeu garde jusqu'à 256 Mo de textures de remplacement à la fois et libère celles qui ne sont plus affichées.")
                              .arg(kMaxSide));
    upInfo_->setWordWrap(true);
    upInfo_->setObjectName(QStringLiteral("muted"));
    v->addWidget(upInfo_);
    connect(prev, &QPushButton::clicked, this, [this] { previewUpscale(); });
    connect(make, &QPushButton::clicked, this, [this] { makeHdMod(); });
    connect(upPreset_, &QComboBox::currentIndexChanged, this, [this] {
        upModName_->setText(QStringLiteral("Textures HD %1").arg(upPreset_->currentText().section(QLatin1Char(' '), 0, 1).remove(QLatin1Char(':')).trimmed()));
    });
    return w;
}

void StudioWindow::previewUpscale() {
    int row = texView_->currentIndex().row();
    QImage img = texModel_->image(row);
    if (img.isNull()) {
        QMessageBox::information(this, QStringLiteral("Aperçu"), QStringLiteral("Choisissez une texture sur la page Textures."));
        return;
    }
    int used = 0;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QImage up = upscaleImage(img, upPreset_->currentData().toInt(), upStyle_->currentData().toInt(), &used);
    QApplication::restoreOverrideCursor();
    // same display size for both: the original drawn larger without smoothing
    const int z = std::max(1, used);
    upBefore_->setPixmap(checker(img.scaled(img.width() * z, img.height() * z), img.width() * z, img.height() * z));
    if (up.isNull()) upAfter_->setText(QStringLiteral("Texture trop grande pour être agrandie."));
    else upAfter_->setPixmap(checker(up, up.width(), up.height()));
    status(QStringLiteral("Aperçu : %1 x %2 → x%3").arg(img.width()).arg(img.height()).arg(used));
}

void StudioWindow::makeHdMod() {
    QList<TexItem> items;
    const int src = upSource_->currentIndex();
    if (src == 0) {
        for (const auto& i : texView_->selectionModel()->selectedIndexes()) items.append(texModel_->items[i.row()]);
    } else if (src == 1) {
        const auto& t = data_->textures();
        for (int i = 0; i < static_cast<int>(t.size()); ++i)
            if (t[static_cast<size_t>(i)].name) items.append({i, {}, t[static_cast<size_t>(i)].name, {}});
    } else {
        QDir dir(studioExportDir());
        for (const auto& n : dir.entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name))
            if (quint64 h = nameOfFile(n)) items.append({-1, dir.filePath(n), h, {}});
    }
    // one picture per name (the disc holds the same texture in several files)
    QSet<quint64> seen;
    QList<TexItem> uniq;
    for (const auto& it : items)
        if (it.name && !seen.contains(it.name)) {
            seen.insert(it.name);
            uniq.append(it);
        }
    if (uniq.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Agrandissement"),
                                 QStringLiteral("Aucune texture avec un nom de pack. Ouvrez et analysez l'ISO, ou exportez les textures depuis le jeu."));
        return;
    }
    ModDraft d;
    d.name = upModName_->text().trimmed();
    d.id = ModStore::makeId(d.name);
    if (d.id.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Mod"), QStringLiteral("Donnez un nom au mod."));
        return;
    }
    if (QFileInfo::exists(store_.modPath(d.id)) &&
        QMessageBox::question(this, QStringLiteral("Mod"), QStringLiteral("Le mod « %1 » existe : ses textures de même nom seront remplacées. Continuer ?").arg(d.id)) !=
            QMessageBox::Yes)
        return;
    d.description = QStringLiteral("Textures agrandies x%1 (%2) par DBZ Studio.").arg(upPreset_->currentData().toInt()).arg(upStyle_->currentText().section(QLatin1Char(' '), 0, 1));
    d.textures = QStringLiteral("textures");
    d.scope = QStringLiteral("launcher");
    d.enabledByDefault = false;
    QString err;
    if (!store_.save(d, &err)) {
        QMessageBox::warning(this, QStringLiteral("Mod"), err);
        return;
    }
    const QString outDir = store_.modPath(d.id) + QStringLiteral("/textures");
    const int n = upPreset_->currentData().toInt(), style = upStyle_->currentData().toInt();
    GameData* g = data_.get();
    std::atomic<int> written{0}, small{0}, failed{0};
    bool done = runTask(QStringLiteral("Agrandissement des textures..."), [&, g](const std::function<bool(int, int)>& progress) {
        std::atomic<int> next{0}, count{0};
        auto worker = [&] {
            for (int i; (i = next++) < uniq.size();) {
                if (!progress(count.load(), static_cast<int>(uniq.size()))) return;
                const TexItem& it = uniq[i];
                QImage img = it.disc >= 0 ? g->textureImage(g->textures()[static_cast<size_t>(it.disc)]) : QImage(it.path);
                int used = 0;
                QImage up = img.isNull() ? QImage() : upscaleImage(img, n, style, &used);
                if (img.isNull()) ++failed;
                else if (up.isNull()) ++small;
                else if (writePng(up, QStringLiteral("%1/%2.png").arg(outDir, hexName(it.name)))) ++written;
                else ++failed;
                ++count;
            }
        };
        const int threads = std::max(1, QThread::idealThreadCount() - 1);
        QList<QFuture<void>> fs;
        for (int t = 1; t < threads; ++t) fs.append(QtConcurrent::run(worker));
        worker();
        for (auto& f : fs) f.waitForFinished();
    });
    refreshMods();
    status(QStringLiteral("%1Mod « %2 » : %3 texture(s) agrandie(s)%4%5. Activez-le dans le launcher ou la page Mods.")
               .arg(done ? QString() : QStringLiteral("Annulé : "), d.id)
               .arg(written.load())
               .arg(small ? QStringLiteral(", %1 trop grande(s)").arg(small.load()) : QString())
               .arg(failed ? QStringLiteral(", %1 échec(s)").arg(failed.load()) : QString()));
}

// ---- Modèles 3D

QWidget* StudioWindow::buildModels() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    auto* split = new QSplitter;
    modelTable_ = new QTableWidget(0, 6);
    modelTable_->setHorizontalHeaderLabels({QStringLiteral("Entrée"), QStringLiteral("Dans le paquet"), QStringLiteral("Os"), QStringLiteral("Parties"),
                                            QStringLiteral("Taille"), QStringLiteral("Premier nom")});
    modelTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    modelTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    modelTable_->horizontalHeader()->setStretchLastSection(true);
    modelTable_->verticalHeader()->hide();
    modelTree_ = new QTreeWidget;
    modelTree_->setHeaderLabels({QStringLiteral("Élément"), QStringLiteral("Détail")});
    split->addWidget(modelTable_);
    split->addWidget(modelTree_);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    v->addWidget(split, 1);
    auto* row = new QHBoxLayout;
    auto* one = new QPushButton(QStringLiteral("Extraire le modèle (.amo)..."));
    auto* all = new QPushButton(QStringLiteral("Extraire tous les modèles..."));
    auto* obj = new QPushButton(QStringLiteral("Exporter en OBJ / glTF"));
    auto* imp = new QPushButton(QStringLiteral("Importer (OBJ, glTF, FBX → #AMO)"));
    const QString why = QStringLiteral("En développement : la géométrie des blocs #AMG (sommets par poids d'os, ordre des triangles) "
                                       "n'est pas encore décodée (DEC-102). Rien n'est converti tant qu'elle n'est pas vérifiée.");
    for (auto* b : {obj, imp}) {
        b->setEnabled(false);
        b->setToolTip(why);
    }
    row->addWidget(one);
    row->addWidget(all);
    row->addStretch(1);
    row->addWidget(obj);
    row->addWidget(imp);
    v->addLayout(row);
    auto* note = new QLabel(QStringLiteral("Conversion de modèles : ") + why);
    note->setWordWrap(true);
    note->setObjectName(QStringLiteral("muted"));
    v->addWidget(note);
    connect(modelTable_, &QTableWidget::itemSelectionChanged, this, [this] { showModel(); });
    connect(one, &QPushButton::clicked, this, [this] { extractModels(false); });
    connect(all, &QPushButton::clicked, this, [this] { extractModels(true); });
    return w;
}

void StudioWindow::refreshModels() {
    const auto& m = data_->models();
    modelTable_->setRowCount(static_cast<int>(m.size()));
    for (int i = 0; i < static_cast<int>(m.size()); ++i) {
        const ModelRef& r = m[static_cast<size_t>(i)];
        QString first;
        if (r.valid && r.amo.names) {
            QByteArray b = data_->entry(r.arch, r.entry);
            char nm[33];
            if (b.size() >= static_cast<qsizetype>(r.off + r.size) &&
                dbz_amo_name(reinterpret_cast<const uint8_t*>(b.constData()) + r.off, r.size, &r.amo, 0, nm))
                first = QString::fromLatin1(nm);
        }
        const QStringList cells = {QString::number(r.entry), r.bundleFile >= 0 ? QString::number(r.bundleFile) : QStringLiteral("—"),
                                   r.valid ? QString::number(r.amo.bones) : QStringLiteral("?"), r.valid ? QString::number(r.amo.parts) : QStringLiteral("?"),
                                   QLocale().formattedDataSize(r.size), r.valid ? first : QStringLiteral("(structure non reconnue)")};
        for (int c = 0; c < cells.size(); ++c) modelTable_->setItem(i, c, new QTableWidgetItem(cells[c]));
    }
    modelTable_->resizeColumnsToContents();
}

void StudioWindow::showModel() {
    modelTree_->clear();
    int row = modelTable_->currentRow();
    if (row < 0 || row >= static_cast<int>(data_->models().size())) return;
    const ModelRef& r = data_->models()[static_cast<size_t>(row)];
    QByteArray b = data_->entry(r.arch, r.entry);
    if (!r.valid || b.size() < static_cast<qsizetype>(r.off + r.size)) return;
    const auto* d = reinterpret_cast<const uint8_t*>(b.constData()) + r.off;
    auto* head = new QTreeWidgetItem({QStringLiteral("Modèle"), r.label()});
    head->addChild(new QTreeWidgetItem({QStringLiteral("Os"), QString::number(r.amo.bones)}));
    auto* parts = new QTreeWidgetItem({QStringLiteral("Parties #AMG"), QString::number(r.amo.parts)});
    for (uint32_t i = 0; i < r.amo.parts; ++i)
        parts->addChild(new QTreeWidgetItem({QStringLiteral("Partie %1").arg(i),
                                             r.amo.part[i] ? QStringLiteral("0x%1, %2 octets").arg(r.amo.part[i], 0, 16).arg(dbz_amo_part_size(r.size, &r.amo, i))
                                                           : QStringLiteral("(vide)")}));
    auto* names = new QTreeWidgetItem({QStringLiteral("Noms"), QString::number(r.amo.names)});
    for (uint32_t i = 0; i < r.amo.names; ++i) {
        char nm[33];
        if (dbz_amo_name(d, r.size, &r.amo, i, nm)) names->addChild(new QTreeWidgetItem({QString::number(i), QString::fromLatin1(nm)}));
    }
    // textures embedded in the model
    uint32_t offs[64];
    uint32_t k = dbz_amt_find(d, r.size, offs, 64);
    auto* tex = new QTreeWidgetItem({QStringLiteral("Archives de textures"), QString::number(k)});
    for (uint32_t i = 0; i < k && i < 64; ++i) tex->addChild(new QTreeWidgetItem({QStringLiteral("#AMT"), QStringLiteral("0x%1").arg(offs[i], 0, 16)}));
    modelTree_->addTopLevelItem(head);
    for (auto* x : {parts, names, tex}) modelTree_->addTopLevelItem(x);
    head->setExpanded(true);
    names->setExpanded(true);
    modelTree_->resizeColumnToContents(0);
}

void StudioWindow::extractModels(bool all) {
    QList<int> rows;
    if (all) {
        for (int i = 0; i < static_cast<int>(data_->models().size()); ++i) rows.append(i);
    } else if (modelTable_->currentRow() >= 0) {
        rows.append(modelTable_->currentRow());
    }
    if (rows.isEmpty()) return;
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de destination"));
    if (dir.isEmpty()) return;
    GameData* g = data_.get();
    std::atomic<int> written{0};
    runTask(QStringLiteral("Extraction des modèles..."), [&, g](const std::function<bool(int, int)>& progress) {
        for (int i = 0; i < rows.size(); ++i) {
            if (!progress(i, static_cast<int>(rows.size()))) return;
            const ModelRef& r = g->models()[static_cast<size_t>(rows[i])];
            QByteArray b = g->entry(r.arch, r.entry);
            if (b.size() < static_cast<qsizetype>(r.off + r.size)) continue;
            QString name = r.bundleFile >= 0 ? QStringLiteral("e%1_f%2.amo").arg(r.entry, 4, 10, QChar('0')).arg(r.bundleFile, 3, 10, QChar('0'))
                                             : QStringLiteral("e%1.amo").arg(r.entry, 4, 10, QChar('0'));
            QSaveFile f(dir + QLatin1Char('/') + name);
            if (f.open(QIODevice::WriteOnly) && f.write(b.constData() + r.off, r.size) == r.size && f.commit()) ++written;
        }
    });
    status(QStringLiteral("%1 modèle(s) écrit(s) dans %2").arg(written.load()).arg(dir));
}

// ---- Mods

QWidget* StudioWindow::buildMods() {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    auto* left = new QVBoxLayout;
    modList_ = new QListWidget;
    auto* newB = new QPushButton(QStringLiteral("Nouveau mod"));
    newB->setObjectName(QStringLiteral("primary"));
    auto* reload = new QPushButton(QStringLiteral("Recharger"));
    auto* folder = new QPushButton(QStringLiteral("Ouvrir le dossier des mods"));
    left->addWidget(new QLabel(QStringLiteral("Mods (cocher = activé au prochain lancement)")));
    left->addWidget(modList_, 1);
    left->addWidget(newB);
    left->addWidget(reload);
    left->addWidget(folder);
    modInfo_ = new QLabel;
    modInfo_->setWordWrap(true);
    modInfo_->setObjectName(QStringLiteral("muted"));
    left->addWidget(modInfo_);
    h->addLayout(left, 2);
    auto* right = new QVBoxLayout;
    auto* form = new QFormLayout;
    mId_ = new QLineEdit;
    mId_->setPlaceholderText(QStringLiteral("a-z 0-9 . _ - (nom du dossier)"));
    mName_ = new QLineEdit;
    mVersion_ = new QLineEdit;
    mAuthor_ = new QLineEdit;
    mDesc_ = new QLineEdit;
    mScope_ = new QComboBox;
    mScope_->addItem(QStringLiteral("Launcher seulement (ex. textures HD)"), QStringLiteral("launcher"));
    mScope_->addItem(QStringLiteral("Jeu : aussi dans les options du jeu (⚠ pas encore proposé en jeu)"), QStringLiteral("game"));
    mDefault_ = new QCheckBox(QStringLiteral("Activé par défaut"));
    mTextures_ = new QLineEdit;
    mTextures_->setPlaceholderText(QStringLiteral("dossier de textures du mod (ex. textures), vide si aucun"));
    form->addRow(QStringLiteral("Identifiant :"), mId_);
    form->addRow(QStringLiteral("Nom :"), mName_);
    form->addRow(QStringLiteral("Version :"), mVersion_);
    form->addRow(QStringLiteral("Auteur :"), mAuthor_);
    form->addRow(QStringLiteral("Description :"), mDesc_);
    form->addRow(QStringLiteral("Gestion :"), mScope_);
    form->addRow(QString(), mDefault_);
    form->addRow(QStringLiteral("Textures :"), mTextures_);
    right->addLayout(form);
    right->addWidget(new QLabel(QStringLiteral("Comportement en jeu : valeurs écrites dans la mémoire du jeu à chaque image (adresse, type u8/u16/u32/f32, "
                                               "valeur, always/once, condition facultative)")));
    mPatches_ = new QTableWidget(0, 8);
    mPatches_->setHorizontalHeaderLabels({QStringLiteral("Adresse"), QStringLiteral("Type"), QStringLiteral("Valeur"), QStringLiteral("Quand"),
                                          QStringLiteral("Si adresse"), QStringLiteral("Si type"), QStringLiteral("Si égal à"), QStringLiteral("Commentaire")});
    mPatches_->horizontalHeader()->setStretchLastSection(true);
    right->addWidget(mPatches_, 2);
    auto* pr = new QHBoxLayout;
    auto* addP = new QPushButton(QStringLiteral("Ajouter une valeur"));
    auto* delP = new QPushButton(QStringLiteral("Retirer"));
    pr->addWidget(addP);
    pr->addWidget(delP);
    pr->addStretch(1);
    right->addLayout(pr);
    right->addWidget(new QLabel(QStringLiteral("Fichiers du disque remplacés (archive AFS, entrée, fichier dans le mod) — page Archives pour en ajouter")));
    mFiles_ = new QTableWidget(0, 3);
    mFiles_->setHorizontalHeaderLabels({QStringLiteral("Archive"), QStringLiteral("Entrée"), QStringLiteral("Fichier")});
    mFiles_->horizontalHeader()->setStretchLastSection(true);
    right->addWidget(mFiles_, 1);
    auto* fr = new QHBoxLayout;
    auto* delF = new QPushButton(QStringLiteral("Retirer le fichier"));
    auto* save = new QPushButton(QStringLiteral("Enregistrer le mod"));
    save->setObjectName(QStringLiteral("primary"));
    fr->addWidget(delF);
    fr->addStretch(1);
    fr->addWidget(save);
    right->addLayout(fr);
    auto* warn = new QLabel(QStringLiteral("Un mod ne contient jamais de code : le jeu est recompilé en code natif, les mods changent des données "
                                           "(valeurs en mémoire, textures, fichiers). Les adresses sont celles de la mémoire de la PS2 (EE RAM)."));
    warn->setWordWrap(true);
    warn->setObjectName(QStringLiteral("muted"));
    right->addWidget(warn);
    h->addLayout(right, 5);
    connect(newB, &QPushButton::clicked, this, [this] { newMod(); });
    connect(reload, &QPushButton::clicked, this, [this] { refreshMods(); });
    connect(folder, &QPushButton::clicked, this, [] {
        QDir().mkpath(studioModsDir());
        QDesktopServices::openUrl(QUrl::fromLocalFile(studioModsDir()));
    });
    connect(save, &QPushButton::clicked, this, [this] {
        formToDraft();
        saveMod();
    });
    connect(addP, &QPushButton::clicked, this, [this] {
        int r = mPatches_->rowCount();
        mPatches_->insertRow(r);
        const QStringList def = {QStringLiteral("0x00000000"), QStringLiteral("u32"), QStringLiteral("0"), QStringLiteral("always"), {}, {}, {}, {}};
        for (int c = 0; c < def.size(); ++c) mPatches_->setItem(r, c, new QTableWidgetItem(def[c]));
    });
    connect(delP, &QPushButton::clicked, this, [this] {
        if (mPatches_->currentRow() >= 0) mPatches_->removeRow(mPatches_->currentRow());
    });
    connect(delF, &QPushButton::clicked, this, [this] {
        if (mFiles_->currentRow() >= 0) mFiles_->removeRow(mFiles_->currentRow());
    });
    connect(modList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
        if (it) loadModInEditor(it->data(Qt::UserRole).toString());
    });
    connect(modList_, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
        QString err;
        if (!store_.setEnabled(it->data(Qt::UserRole).toString(), it->checkState() == Qt::Checked, &err)) QMessageBox::warning(this, QStringLiteral("Mods"), err);
    });
    return w;
}

void StudioWindow::refreshMods() {
    QString log;
    const QList<ModEntry> mods = store_.list(&log);
    QSignalBlocker block(modList_);
    QString current = modList_->currentItem() ? modList_->currentItem()->data(Qt::UserRole).toString() : draft_.id;
    modList_->clear();
    for (const auto& m : mods) {
        QString kind = m.legacy ? QStringLiteral("pack .zip") : m.zipped ? QStringLiteral(".zip") : QStringLiteral("dossier");
        auto* it = new QListWidgetItem(QStringLiteral("%1  [%2, %3]").arg(m.name.isEmpty() ? m.id : m.name, kind, m.scope));
        it->setData(Qt::UserRole, m.id);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(m.enabled ? Qt::Checked : Qt::Unchecked);
        it->setToolTip(QStringLiteral("%1\n%2 valeur(s), %3 fichier(s)%4\n%5").arg(m.description).arg(m.patches).arg(m.files)
                           .arg(m.hasTextures ? QStringLiteral(", textures") : QString(), QDir::toNativeSeparators(m.root)));
        modList_->addItem(it);
        if (m.id == current) modList_->setCurrentItem(it);
    }
    modInfo_->setText(QStringLiteral("%1 mod(s) dans %2%3").arg(mods.size()).arg(QDir::toNativeSeparators(store_.dir()))
                          .arg(log.isEmpty() ? QString() : QStringLiteral("\nIgnorés :\n") + log.trimmed()));
}

void StudioWindow::loadModInEditor(const QString& id) {
    ModDraft d;
    QString err;
    if (!store_.load(id, &d, &err)) {
        status(err);
        draftLoaded_ = false;
        return;
    }
    draft_ = d;
    draftLoaded_ = true;
    draftToForm();
}

void StudioWindow::newMod() {
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("Nouveau mod"), QStringLiteral("Nom du mod :"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    ModDraft d;
    d.name = name;
    d.id = ModStore::makeId(name);
    if (QFileInfo::exists(store_.modPath(d.id))) {
        QMessageBox::warning(this, QStringLiteral("Mod"), QStringLiteral("Un mod « %1 » existe déjà.").arg(d.id));
        return;
    }
    draft_ = d;
    draftLoaded_ = true;
    draftToForm();
    saveMod();
}

void StudioWindow::draftToForm() {
    mId_->setText(draft_.id);
    mName_->setText(draft_.name);
    mVersion_->setText(draft_.version);
    mAuthor_->setText(draft_.author);
    mDesc_->setText(draft_.description);
    mScope_->setCurrentIndex(draft_.scope == QLatin1String("game") ? 1 : 0);
    mDefault_->setChecked(draft_.enabledByDefault);
    mTextures_->setText(draft_.textures);
    mPatches_->setRowCount(static_cast<int>(draft_.patches.size()));
    for (int r = 0; r < draft_.patches.size(); ++r) {
        const auto& p = draft_.patches[r];
        const QStringList c = {p.address, p.type, p.value, p.when, p.ifAddress, p.ifType, p.ifEquals, p.comment};
        for (int k = 0; k < c.size(); ++k) mPatches_->setItem(r, k, new QTableWidgetItem(c[k]));
    }
    mFiles_->setRowCount(static_cast<int>(draft_.files.size()));
    for (int r = 0; r < draft_.files.size(); ++r) {
        const auto& f = draft_.files[r];
        const QStringList c = {f.archive, QString::number(f.entry), f.file};
        for (int k = 0; k < c.size(); ++k) mFiles_->setItem(r, k, new QTableWidgetItem(c[k]));
    }
}

void StudioWindow::formToDraft() {
    auto cell = [](QTableWidget* t, int r, int c) { return t->item(r, c) ? t->item(r, c)->text().trimmed() : QString(); };
    draft_.id = mId_->text().trimmed();
    draft_.name = mName_->text().trimmed();
    draft_.version = mVersion_->text().trimmed();
    draft_.author = mAuthor_->text().trimmed();
    draft_.description = mDesc_->text().trimmed();
    draft_.scope = mScope_->currentData().toString();
    draft_.enabledByDefault = mDefault_->isChecked();
    draft_.textures = mTextures_->text().trimmed();
    draft_.patches.clear();
    for (int r = 0; r < mPatches_->rowCount(); ++r)
        draft_.patches.append({cell(mPatches_, r, 0), cell(mPatches_, r, 1), cell(mPatches_, r, 2), cell(mPatches_, r, 3), cell(mPatches_, r, 4),
                               cell(mPatches_, r, 5), cell(mPatches_, r, 6), cell(mPatches_, r, 7)});
    draft_.files.clear();
    for (int r = 0; r < mFiles_->rowCount(); ++r) draft_.files.append({cell(mFiles_, r, 0), cell(mFiles_, r, 1).toUInt(nullptr, 0), cell(mFiles_, r, 2)});
}

void StudioWindow::saveMod() {
    QString err;
    if (!store_.save(draft_, &err)) {
        QMessageBox::warning(this, QStringLiteral("Mod non enregistré"), QStringLiteral("Le jeu refuserait ce mod.json : %1").arg(err));
        return;
    }
    draftLoaded_ = true;
    refreshMods();
    status(QStringLiteral("Mod « %1 » enregistré : %2/mod.json").arg(draft_.id, QDir::toNativeSeparators(store_.modPath(draft_.id))));
}

QString StudioWindow::targetMod(const QString& kind) {
    if (draftLoaded_ && !draft_.id.isEmpty() && QFileInfo::exists(store_.modPath(draft_.id) + QStringLiteral("/mod.json"))) {
        auto b = QMessageBox::question(this, QStringLiteral("Mod"),
                                       QStringLiteral("Ajouter les %1 au mod « %2 » (page Mods) ?\nNon : créer un nouveau mod.").arg(kind, draft_.id),
                                       QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
        if (b == QMessageBox::Cancel) return {};
        if (b == QMessageBox::Yes) return draft_.id;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("Nouveau mod"), QStringLiteral("Nom du mod :"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty()) return {};
    ModDraft d;
    d.name = name;
    d.id = ModStore::makeId(name);
    QString err;
    if (QFileInfo::exists(store_.modPath(d.id) + QStringLiteral("/mod.json"))) {
        if (!store_.load(d.id, &d, &err)) {
            QMessageBox::warning(this, QStringLiteral("Mod"), err);
            return {};
        }
    } else if (!store_.save(d, &err)) {
        QMessageBox::warning(this, QStringLiteral("Mod"), err);
        return {};
    }
    draft_ = d;
    draftLoaded_ = true;
    draftToForm();
    refreshMods();
    return d.id;
}
