// FR : Page « Kit mod HD x4 » de DBZ Studio : version ciblée, import de textures, vérifications, comparaison, export du mod (DEC-140).
// "Kit mod HD x4" page of DBZ Studio (DEC-140). The artist picks the game
// version the mod is for, imports replacement pictures named after the
// textures (16 hex digits, the game's pack rule), and sees for each one the
// checks of hd_check.h against the original (from the open disc's catalogue
// or the textures exported by the game) with a side-by-side comparison. The
// export writes a mod folder "mods/<game>-<serial>-<name>" whose mod.json
// names the version: the game loads it only for that version. Refused
// pictures are never exported; existing mods are replaced only after asking.
#include "../game_data.h"
#include "../mod_store.h"
#include "../pages/page_registry.h"
#include "hd_check.h"

#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>

#include <atomic>
#include <memory>

namespace {

struct HdItem {
    QString path;
    HdCheck check;
};

QImage readImage(const QString& path) {
    QImageReader r(path);
    r.setAutoTransform(false);
    const QSize s = r.size();
    if (s.isValid() && (s.width() > 4 * kHdMaxSide || s.height() > 4 * kHdMaxSide)) return {}; // far too large: not decoded
    return r.read();
}

class ModKitPage : public QWidget {
public:
    explicit ModKitPage(StudioContext& ctx) : ctx_(ctx) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(28, 22, 28, 18);
        auto* title = new QLabel(QStringLiteral("Kit mod HD x4"));
        title->setObjectName(QStringLiteral("title"));
        auto* sub = new QLabel(QStringLiteral(
            "Créez un mod de textures haute définition pour une version précise du jeu : importez vos images (nommées comme les textures "
            "du jeu), vérifiez-les, comparez-les à l'original, puis exportez le mod. Les images refusées ne sont jamais exportées."));
        sub->setWordWrap(true);
        sub->setObjectName(QStringLiteral("muted"));
        root->addWidget(title);
        root->addWidget(sub);

        auto* form = new QFormLayout;
        target_ = new QComboBox;
        for (const HdTarget& t : hdTargets())
            target_->addItem(QString::fromUtf8(t.label) + (t.playable ? QString() : QStringLiteral("  — reconnu, pas encore lancé par le moteur")));
        name_ = new QLineEdit(QStringLiteral("Textures HD x4"));
        version_ = new QLineEdit(QStringLiteral("1.0"));
        author_ = new QLineEdit;
        desc_ = new QLineEdit(QStringLiteral("Textures agrandies x4."));
        idLabel_ = new QLabel;
        idLabel_->setObjectName(QStringLiteral("muted"));
        form->addRow(QStringLiteral("Version du jeu :"), target_);
        form->addRow(QStringLiteral("Nom du mod :"), name_);
        form->addRow(QStringLiteral("Version du mod :"), version_);
        form->addRow(QStringLiteral("Auteur :"), author_);
        form->addRow(QStringLiteral("Description :"), desc_);
        form->addRow(QStringLiteral("Dossier créé :"), idLabel_);
        root->addLayout(form);

        auto* irow = new QHBoxLayout;
        auto* addDir = new QPushButton(QStringLiteral("Importer un dossier…"));
        auto* addFiles = new QPushButton(QStringLiteral("Importer des images…"));
        auto* remove = new QPushButton(QStringLiteral("Retirer la sélection"));
        recheck_ = new QPushButton(QStringLiteral("Vérifier à nouveau"));
        counts_ = new QLabel;
        irow->addWidget(addDir);
        irow->addWidget(addFiles);
        irow->addWidget(remove);
        irow->addWidget(recheck_);
        irow->addWidget(counts_, 1);
        root->addLayout(irow);

        auto* split = new QSplitter;
        list_ = new QTreeWidget;
        list_->setColumnCount(5);
        list_->setHeaderLabels({QStringLiteral("Texture"), QStringLiteral("Image"), QStringLiteral("Original"), QStringLiteral("Facteur"),
                                QStringLiteral("Vérification")});
        list_->setRootIsDecorated(false);
        list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        list_->header()->setSectionResizeMode(4, QHeaderView::Stretch);
        split->addWidget(list_);
        auto* cmp = new QWidget;
        auto* cl = new QVBoxLayout(cmp);
        cl->setContentsMargins(0, 0, 0, 0);
        auto* pics = new QHBoxLayout;
        before_ = new QLabel;
        after_ = new QLabel;
        for (auto* l : {before_, after_}) {
            l->setMinimumSize(256, 256);
            l->setAlignment(Qt::AlignCenter);
            l->setStyleSheet(QStringLiteral("background: #101216; border: 1px solid #2a2e36;"));
        }
        auto* bcol = new QVBoxLayout;
        bcol->addWidget(new QLabel(QStringLiteral("Original")));
        bcol->addWidget(before_, 1);
        auto* acol = new QVBoxLayout;
        acol->addWidget(new QLabel(QStringLiteral("Nouvelle image")));
        acol->addWidget(after_, 1);
        pics->addLayout(bcol);
        pics->addLayout(acol);
        cl->addLayout(pics, 1);
        detail_ = new QLabel;
        detail_->setWordWrap(true);
        cl->addWidget(detail_);
        split->addWidget(cmp);
        split->setStretchFactor(0, 3);
        split->setStretchFactor(1, 2);
        root->addWidget(split, 1);

        auto* erow = new QHBoxLayout;
        export_ = new QPushButton(QStringLiteral("Exporter le mod"));
        export_->setObjectName(QStringLiteral("primary"));
        progress_ = new QProgressBar;
        progress_->setVisible(false);
        erow->addWidget(export_);
        erow->addWidget(progress_, 1);
        root->addLayout(erow);
        auto* note = new QLabel(QStringLiteral(
            "Les noms de texture se trouvent sur la page Textures (« Nom dans un pack ») ou dans le dossier des textures exportées par le jeu. "
            "Le mod s'active ensuite dans le launcher (écran Mods) ou sur la page Mods. Un mod fait pour une version n'est pas chargé par une autre."));
        note->setWordWrap(true);
        note->setObjectName(QStringLiteral("muted"));
        root->addWidget(note);

        connect(target_, &QComboBox::currentIndexChanged, this, [this] { updateId(); });
        connect(name_, &QLineEdit::textChanged, this, [this] { updateId(); });
        connect(addDir, &QPushButton::clicked, this, [this] {
            const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier des images HD"));
            if (d.isEmpty()) return;
            QStringList files;
            QDirIterator it(d, {QStringLiteral("*.png"), QStringLiteral("*.PNG")}, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) files << it.next();
            addPaths(files);
        });
        connect(addFiles, &QPushButton::clicked, this, [this] {
            addPaths(QFileDialog::getOpenFileNames(this, QStringLiteral("Images HD"), QString(), QStringLiteral("Images PNG (*.png)")));
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            const auto sel = list_->selectedItems();
            std::vector<int> rows;
            for (auto* it : sel) rows.push_back(it->data(0, Qt::UserRole).toInt());
            std::sort(rows.rbegin(), rows.rend());
            for (int r : rows) items_.erase(items_.begin() + r);
            fillList();
        });
        connect(recheck_, &QPushButton::clicked, this, [this] {
            originals_.clear();
            discTex_.clear();
            exported_.clear();
            originalsBuilt_ = false;
            QStringList paths;
            for (const auto& i : items_) paths << i.path;
            items_.clear();
            addPaths(paths);
        });
        connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] { showSelected(); });
        connect(export_, &QPushButton::clicked, this, [this] { exportMod(); });
        updateId();
        fillList();
        // checks without a screen: a folder of pictures imported at start
        if (const QString d = qEnvironmentVariable("DBZ_STUDIO_HDKIT_DIR"); !d.isEmpty()) {
            QStringList files;
            QDirIterator it(d, {QStringLiteral("*.png")}, QDir::Files);
            while (it.hasNext()) files << it.next();
            files.sort();
            addPaths(files);
            if (list_->topLevelItemCount() > 0) list_->setCurrentItem(list_->topLevelItem(0));
        }
    }

private:
    const HdTarget& target() const { return hdTargets()[static_cast<size_t>(std::max(0, target_->currentIndex()))]; }
    QString modId() const { return hdModId(target(), name_->text()); }
    void updateId() {
        idLabel_->setText(QDir::toNativeSeparators(QDir(studioModsDir()).filePath(modId())) +
                          (*target().serial ? QString() : QStringLiteral("  (chargé par toutes les versions)")));
    }

    // Originals by name: the open disc's catalogue (when it is the version
    // aimed at), then the textures exported by the game. Built once.
    void indexOriginals() {
        if (originalsBuilt_) return;
        originalsBuilt_ = true;
        GameData* g = ctx_.game;
        if (g && g->isOpen() && g->catalogued())
            for (size_t i = 0; i < g->textures().size(); ++i)
                if (g->textures()[i].name) discTex_.insert(g->textures()[i].name, static_cast<int>(i));
        QDirIterator it(studioExportDir(), {QStringLiteral("*.png")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString p = it.next();
            quint64 n;
            if (hdParseName(p, &n) && !exported_.contains(n)) exported_.insert(n, p);
        }
    }
    QImage original(quint64 name) {
        if (auto c = originals_.find(name); c != originals_.end()) return *c;
        QImage img;
        GameData* g = ctx_.game;
        if (auto d = discTex_.find(name); d != discTex_.end() && g) img = g->textureImage(g->textures()[static_cast<size_t>(*d)]);
        if (img.isNull())
            if (auto e = exported_.find(name); e != exported_.end()) img = readImage(*e);
        originals_.insert(name, img);
        return img;
    }

    void addPaths(const QStringList& paths) {
        if (paths.isEmpty()) return;
        indexOriginals();
        QSet<QString> have;
        for (const auto& i : items_) have.insert(QFileInfo(i.path).absoluteFilePath());
        for (const QString& p : paths) {
            if (have.contains(QFileInfo(p).absoluteFilePath())) continue;
            HdItem it;
            it.path = p;
            quint64 n = 0;
            it.check = hdCheck(p, readImage(p), hdParseName(p, &n) ? original(n) : QImage());
            items_.push_back(it);
        }
        fillList();
    }

    void fillList() {
        list_->clear();
        QHash<quint64, int> first;
        int ok = 0, warn = 0, bad = 0;
        for (size_t i = 0; i < items_.size(); ++i) {
            HdCheck c = items_[i].check;
            if (c.level != HdLevel::Error && c.name) {
                if (first.contains(c.name)) {
                    c.level = HdLevel::Error;
                    c.notes << QStringLiteral("même texture qu'une autre image de la liste (%1)").arg(QFileInfo(items_[static_cast<size_t>(first[c.name])].path).fileName());
                } else {
                    first.insert(c.name, static_cast<int>(i));
                }
            }
            items_[i].check.level = c.level;
            items_[i].check.notes = c.notes;
            (c.level == HdLevel::Ok ? ok : c.level == HdLevel::Warning ? warn : bad)++;
            auto* row = new QTreeWidgetItem({c.name ? hdNameText(c.name) : QFileInfo(items_[i].path).fileName(),
                                             c.size.isValid() ? QStringLiteral("%1×%2").arg(c.size.width()).arg(c.size.height()) : QStringLiteral("—"),
                                             c.original.isValid() ? QStringLiteral("%1×%2").arg(c.original.width()).arg(c.original.height()) : QStringLiteral("inconnu"),
                                             c.factor > 0 ? QStringLiteral("x%1").arg(c.factor, 0, 'g', 3) : QStringLiteral("—"), c.summary()});
            row->setData(0, Qt::UserRole, static_cast<int>(i));
            row->setToolTip(4, c.notes.join(QLatin1Char('\n')));
            const QColor col = c.level == HdLevel::Ok ? QColor(0x7c, 0xd9, 0x92) : c.level == HdLevel::Warning ? QColor(0xf2, 0xc2, 0x4b) : QColor(0xff, 0x6b, 0x6b);
            row->setForeground(4, col);
            list_->addTopLevelItem(row);
        }
        counts_->setText(items_.empty() ? QStringLiteral("Aucune image importée.")
                                        : QStringLiteral("%1 image(s) : %2 OK, %3 avec avertissement, %4 refusée(s)").arg(items_.size()).arg(ok).arg(warn).arg(bad));
        export_->setEnabled(ok + warn > 0);
    }

    void showSelected() {
        const auto sel = list_->selectedItems();
        if (sel.isEmpty()) return;
        const HdItem& it = items_[static_cast<size_t>(sel.front()->data(0, Qt::UserRole).toInt())];
        const QImage now = readImage(it.path);
        const QImage was = it.check.name ? original(it.check.name) : QImage();
        const QSize box = after_->size().boundedTo(QSize(512, 512));
        // the original is enlarged without smoothing so its real pixels stay visible
        before_->setPixmap(was.isNull() ? QPixmap() : QPixmap::fromImage(was.scaled(box, Qt::KeepAspectRatio, Qt::FastTransformation)));
        if (was.isNull()) before_->setText(QStringLiteral("Original inconnu"));
        after_->setPixmap(now.isNull() ? QPixmap() : QPixmap::fromImage(now.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        detail_->setText(QStringLiteral("%1\n%2").arg(QDir::toNativeSeparators(it.path), it.check.summary()));
    }

    void exportMod() {
        if (job_) return;
        std::vector<HdItem> keep;
        for (const auto& i : items_)
            if (i.check.level != HdLevel::Error) keep.push_back(i);
        if (keep.empty()) return;
        if (name_->text().trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Kit mod HD"), QStringLiteral("Donnez un nom au mod."));
            return;
        }
        ModStore store(studioModsDir());
        ModDraft d;
        d.id = modId();
        if (QFileInfo::exists(store.modPath(d.id)) &&
            QMessageBox::question(this, QStringLiteral("Kit mod HD"),
                                  QStringLiteral("Le mod « %1 » existe déjà : ses textures de même nom seront remplacées par celles-ci. Continuer ?").arg(d.id)) !=
                QMessageBox::Yes)
            return;
        const HdTarget& t = target();
        d.name = name_->text().trimmed();
        d.version = version_->text().trimmed().isEmpty() ? QStringLiteral("1.0") : version_->text().trimmed();
        d.author = author_->text().trimmed();
        d.description = desc_->text().trimmed() + QStringLiteral(" (%1)").arg(QString::fromUtf8(t.label));
        d.game = QString::fromLatin1(t.serial);
        d.textures = QStringLiteral("textures");
        d.scope = QStringLiteral("launcher");
        QString err;
        if (!store.save(d, &err)) {
            QMessageBox::warning(this, QStringLiteral("Kit mod HD"), err);
            return;
        }
        const QString out = store.modPath(d.id) + QStringLiteral("/textures");
        QDir().mkpath(out);
        auto done = std::make_shared<std::atomic<int>>(0);
        progress_->setRange(0, static_cast<int>(keep.size()));
        progress_->setVisible(true);
        export_->setEnabled(false);
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this, done] { progress_->setValue(done->load()); });
        timer->start(100);
        job_ = new QFutureWatcher<QStringList>(this);
        const QString id = d.id;
        connect(job_, &QFutureWatcher<QStringList>::finished, this, [this, timer, id] {
            timer->stop();
            timer->deleteLater();
            const QStringList r = job_->result();
            job_->deleteLater();
            job_ = nullptr;
            progress_->setVisible(false);
            export_->setEnabled(true);
            ctx_.status(QStringLiteral("Mod « %1 » : %2").arg(id, r.value(0)));
            QMessageBox::information(this, QStringLiteral("Kit mod HD"),
                                     QStringLiteral("Mod « %1 » : %2\n\nActivez-le dans le launcher (écran Mods) ou sur la page Mods.%3")
                                         .arg(id, r.value(0), r.size() > 1 ? QStringLiteral("\n\n") + r.mid(1, 20).join(QLatin1Char('\n')) : QString()));
        });
        job_->setFuture(QtConcurrent::run([keep, out, done]() -> QStringList {
            QStringList problems;
            int written = 0;
            for (const HdItem& i : keep) {
                done->fetch_add(1);
                // written as PNG named exactly after the texture (the file is read again: never a stale copy)
                const QImage img = readImage(i.path);
                const QString dst = QStringLiteral("%1/%2.png").arg(out, hdNameText(i.check.name));
                if (img.isNull() || !img.save(dst, "PNG")) problems << QStringLiteral("%1 : écriture impossible").arg(QFileInfo(i.path).fileName());
                else ++written;
            }
            return QStringList{QStringLiteral("%1 texture(s) exportée(s)").arg(written)} + problems;
        }));
    }

    StudioContext& ctx_;
    std::vector<HdItem> items_;
    QHash<quint64, int> discTex_;
    QHash<quint64, QString> exported_;
    QHash<quint64, QImage> originals_;
    bool originalsBuilt_ = false;
    QComboBox* target_;
    QLineEdit *name_, *version_, *author_, *desc_;
    QLabel *idLabel_, *counts_, *before_, *after_, *detail_;
    QTreeWidget* list_;
    QPushButton *recheck_, *export_;
    QProgressBar* progress_;
    QFutureWatcher<QStringList>* job_ = nullptr;
};

} // namespace

DBZ_STUDIO_PAGE(140, "Kit mod HD x4", [](StudioContext& ctx) -> QWidget* { return new ModKitPage(ctx); });
