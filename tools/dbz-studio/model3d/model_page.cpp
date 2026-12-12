// FR : Page « Visionneuse 3D » de DBZ Studio : modèles du jeu affichés (orbite, zoom, déplacement), parties, matériaux, textures, export OBJ et réimport (DEC-141).
// "Visionneuse 3D" page of DBZ Studio (DEC-141): the models of the open disc
// (catalogue of the Project page) drawn by the software renderer
// (soft_raster.h): orbit with the left button, pan with the right or middle
// button, zoom with the wheel; textured / plain / wireframe / normals; parts
// shown, hidden and highlighted; materials and textures listed; OBJ export
// with the list of what OBJ loses, and write-back of an OBJ exported from the
// same model into a new .amo file (the ISO is never modified).
#include "../game_data.h"
#include "../pages/page_registry.h"
#include "amo_mesh.h"
#include "obj_io.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QShowEvent>
#include <QSplitter>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

class Viewport : public QWidget {
public:
    explicit Viewport(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(320, 320);
        setFocusPolicy(Qt::StrongFocus);
    }
    void setMesh(const Mesh3D* m) {
        mesh_ = m;
        view_.yaw = 0;
        view_.pitch = 0.15f;
        view_.distance = 0;
        std::fill(view_.pan, view_.pan + 3, 0.0f);
        update();
    }
    RenderView& view() { return view_; }
    QImage grab(int w, int h) const { return mesh_ ? renderMesh(*mesh_, view_, w, h) : QImage(); }
    std::function<void(const RenderStats&)> onStats;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        if (!mesh_) {
            p.fillRect(rect(), QColor(0x16, 0x18, 0x1d));
            p.setPen(QColor(0x8a, 0x92, 0xa0));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Choisissez un modèle"));
            return;
        }
        const qreal dpr = devicePixelRatioF();
        RenderStats st;
        QImage img = renderMesh(*mesh_, view_, static_cast<int>(width() * dpr), static_cast<int>(height() * dpr), &st);
        img.setDevicePixelRatio(dpr);
        p.drawImage(0, 0, img);
        if (onStats) onStats(st);
    }
    void mousePressEvent(QMouseEvent* e) override { last_ = e->position(); }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!mesh_) return;
        const QPointF d = e->position() - last_;
        last_ = e->position();
        if (e->buttons() & Qt::LeftButton) {
            view_.yaw -= static_cast<float>(d.x()) * 0.01f;
            view_.pitch = std::clamp(view_.pitch + static_cast<float>(d.y()) * 0.01f, -1.5f, 1.5f);
        } else if (e->buttons() & (Qt::RightButton | Qt::MiddleButton)) {
            // pan in the view plane, scaled to the model
            const float size = std::max({mesh_->bmax[0] - mesh_->bmin[0], mesh_->bmax[1] - mesh_->bmin[1], mesh_->bmax[2] - mesh_->bmin[2]});
            const float k = size / static_cast<float>(std::max(1, height())) * (view_.distance > 0 ? 1.0f : 1.2f);
            const float cy = std::cos(view_.yaw), sy = std::sin(view_.yaw);
            view_.pan[0] -= static_cast<float>(d.x()) * k * cy;
            view_.pan[2] += static_cast<float>(d.x()) * k * sy;
            view_.pan[1] += static_cast<float>(d.y()) * k;
        } else {
            return;
        }
        update();
    }
    void wheelEvent(QWheelEvent* e) override {
        if (!mesh_) return;
        if (view_.distance <= 0) {
            const float dx = mesh_->bmax[0] - mesh_->bmin[0], dy = mesh_->bmax[1] - mesh_->bmin[1], dz = mesh_->bmax[2] - mesh_->bmin[2];
            view_.distance = std::sqrt(dx * dx + dy * dy + dz * dz) / 2 / std::sin(view_.fovY / 2) * 1.05f;
        }
        view_.distance *= std::pow(0.9f, static_cast<float>(e->angleDelta().y()) / 120.0f);
        update();
    }

private:
    const Mesh3D* mesh_ = nullptr;
    RenderView view_;
    QPointF last_;
};

class ModelPage : public QWidget {
public:
    explicit ModelPage(StudioContext& ctx) : ctx_(ctx) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(28, 22, 28, 18);
        auto* title = new QLabel(QStringLiteral("Visionneuse 3D"));
        title->setObjectName(QStringLiteral("title"));
        auto* sub = new QLabel(QStringLiteral(
            "Modèles du jeu dans leur pose de repos. Bouton gauche : tourner ; bouton droit ou du milieu : déplacer ; molette : zoom. "
            "Export OBJ avec ses textures, et réécriture d'un OBJ modifié sur le même modèle (nouveau fichier .amo, l'ISO n'est jamais modifiée)."));
        sub->setWordWrap(true);
        sub->setObjectName(QStringLiteral("muted"));
        root->addWidget(title);
        root->addWidget(sub);

        auto* split = new QSplitter;
        auto* left = new QWidget;
        auto* ll = new QVBoxLayout(left);
        ll->setContentsMargins(0, 0, 0, 0);
        filter_ = new QLineEdit;
        filter_->setPlaceholderText(QStringLiteral("Filtrer (entrée, nom)"));
        models_ = new QListWidget;
        empty_ = new QLabel;
        empty_->setWordWrap(true);
        empty_->setObjectName(QStringLiteral("muted"));
        ll->addWidget(filter_);
        ll->addWidget(models_, 1);
        ll->addWidget(empty_);
        left->setMinimumWidth(230);
        split->addWidget(left);

        view_ = new Viewport;
        split->addWidget(view_);

        auto* right = new QWidget;
        auto* rl = new QVBoxLayout(right);
        rl->setContentsMargins(0, 0, 0, 0);
        textured_ = new QCheckBox(QStringLiteral("Textures"));
        textured_->setChecked(true);
        lighting_ = new QCheckBox(QStringLiteral("Éclairage"));
        lighting_->setChecked(true);
        wire_ = new QCheckBox(QStringLiteral("Polygones (fil de fer)"));
        normals_ = new QCheckBox(QStringLiteral("Normales"));
        flipV_ = new QCheckBox(QStringLiteral("Inverser l'axe V des textures"));
        for (auto* c : {textured_, lighting_, wire_, normals_, flipV_}) rl->addWidget(c);
        texSource_ = new QComboBox;
        texSource_->setToolTip(QStringLiteral("Où prendre les textures du modèle. Automatique : le paquet du modèle, sinon l'entrée suivante."));
        rl->addWidget(new QLabel(QStringLiteral("Textures prises dans :")));
        rl->addWidget(texSource_);
        auto* tabs = new QTabWidget;
        parts_ = new QListWidget;
        materials_ = new QListWidget;
        materials_->setIconSize(QSize(48, 48));
        info_ = new QPlainTextEdit;
        info_->setReadOnly(true);
        tabs->addTab(info_, QStringLiteral("Infos"));
        tabs->addTab(parts_, QStringLiteral("Parties"));
        tabs->addTab(materials_, QStringLiteral("Matériaux"));
        rl->addWidget(tabs, 1);
        auto* exp = new QPushButton(QStringLiteral("Exporter en OBJ…"));
        auto* imp = new QPushButton(QStringLiteral("Réécrire un OBJ sur ce modèle…"));
        auto* shot = new QPushButton(QStringLiteral("Image PNG de la vue…"));
        for (auto* b : {exp, imp, shot}) rl->addWidget(b);
        split->addWidget(right);
        split->setStretchFactor(0, 1);
        split->setStretchFactor(1, 4);
        split->setStretchFactor(2, 1);
        root->addWidget(split, 1);
        stats_ = new QLabel;
        stats_->setObjectName(QStringLiteral("muted"));
        root->addWidget(stats_);
        view_->onStats = [this](const RenderStats& s) { stats_->setText(QStringLiteral("%1 triangles dessinés").arg(s.drawn)); };

        auto opt = [this] {
            RenderView& v = view_->view();
            v.textured = textured_->isChecked();
            v.lighting = lighting_->isChecked();
            v.wireframe = wire_->isChecked();
            v.normals = normals_->isChecked();
            v.flipV = flipV_->isChecked();
            view_->update();
        };
        for (auto* c : {textured_, lighting_, wire_, normals_, flipV_}) connect(c, &QCheckBox::toggled, this, opt);
        connect(filter_, &QLineEdit::textChanged, this, [this] { fillModels(); });
        connect(models_, &QListWidget::currentRowChanged, this, [this](int) { loadSelected(-2); });
        connect(texSource_, &QComboBox::activated, this, [this] { loadSelected(texSource_->currentData().toInt()); });
        connect(parts_, &QListWidget::itemChanged, this, [this] {
            RenderView& v = view_->view();
            v.hiddenParts.assign(static_cast<size_t>(parts_->count()), 0);
            for (int i = 0; i < parts_->count(); ++i) v.hiddenParts[static_cast<size_t>(i)] = parts_->item(i)->checkState() == Qt::Unchecked;
            view_->update();
        });
        connect(parts_, &QListWidget::currentRowChanged, this, [this](int r) {
            view_->view().highlightPart = r;
            view_->update();
        });
        connect(exp, &QPushButton::clicked, this, [this] { exportObj(); });
        connect(imp, &QPushButton::clicked, this, [this] { importObj(); });
        connect(shot, &QPushButton::clicked, this, [this] {
            if (!loaded_) return;
            const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Image de la vue"), baseName() + QStringLiteral(".png"), QStringLiteral("PNG (*.png)"));
            if (!f.isEmpty() && view_->grab(1600, 1600).save(f, "PNG")) ctx_.status(QStringLiteral("Écrit : %1").arg(f));
        });
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        fillModels();
    }

private:
    void fillModels() {
        GameData* g = ctx_.game;
        const bool ready = g && g->isOpen() && g->catalogued();
        const int keep = models_->currentItem() ? models_->currentItem()->data(Qt::UserRole).toInt() : -1;
        models_->blockSignals(true);
        models_->clear();
        if (!ready) {
            empty_->setText(QStringLiteral("Ouvrez l'ISO et lancez l'analyse sur la page Projet pour lister les modèles."));
            models_->blockSignals(false);
            return;
        }
        empty_->clear();
        const QString f = filter_->text().trimmed();
        for (size_t i = 0; i < g->models().size(); ++i) {
            const ModelRef& r = g->models()[i];
            if (!r.valid) continue;
            const QString label = QStringLiteral("%2%3 · %1 · %4 p.")
                                      .arg(QFileInfo(g->archives()[static_cast<size_t>(r.arch)].path).completeBaseName())
                                      .arg(r.entry, 4, 10, QLatin1Char('0'))
                                      .arg(r.bundleFile >= 0 ? QStringLiteral(" / %1").arg(r.bundleFile) : QString())
                                      .arg(r.amo.parts);
            if (!f.isEmpty() && !label.contains(f, Qt::CaseInsensitive)) continue;
            auto* it = new QListWidgetItem(label);
            it->setData(Qt::UserRole, static_cast<int>(i));
            models_->addItem(it);
            if (static_cast<int>(i) == keep) models_->setCurrentItem(it);
        }
        models_->blockSignals(false);
        if (!loaded_ && models_->count() > 0 && qEnvironmentVariableIsSet("DBZ_STUDIO_SCREENSHOTS")) {
            // checks without a screen: a character model shown
            for (int k = 0; k < models_->count(); ++k)
                if (g->models()[static_cast<size_t>(models_->item(k)->data(Qt::UserRole).toInt())].entry == 23) {
                    models_->setCurrentRow(k);
                    break;
                }
        }
    }

    QString baseName() const {
        if (!loaded_ || !ctx_.game) return QStringLiteral("modele");
        const ModelRef& r = ctx_.game->models()[static_cast<size_t>(index_)];
        return QStringLiteral("%1_e%2%3")
            .arg(QFileInfo(ctx_.game->archives()[static_cast<size_t>(r.arch)].path).completeBaseName().toLower())
            .arg(r.entry, 4, 10, QLatin1Char('0'))
            .arg(r.bundleFile >= 0 ? QStringLiteral("_%1").arg(r.bundleFile) : QString());
    }

    // texSource: -2 automatic (new selection), -1 none, -3 automatic again, else an entry number
    void loadSelected(int texSource) {
        GameData* g = ctx_.game;
        QListWidgetItem* it = models_->currentItem();
        if (!g || !it) return;
        index_ = it->data(Qt::UserRole).toInt();
        const ModelRef& r = g->models()[static_cast<size_t>(index_)];
        QString err;
        AmoMesh m;
        bool ok;
        if (texSource == -2 || texSource == -3) {
            ok = buildAmoMesh(*g, r, &m, &err);
        } else {
            std::vector<QImage> tex;
            if (texSource >= 0) {
                std::vector<const TexRef*> refs;
                for (const TexRef& t : g->textures())
                    if (t.arch == r.arch && t.entry == texSource) refs.push_back(&t);
                std::stable_sort(refs.begin(), refs.end(),
                                 [](const TexRef* a, const TexRef* b) { return a->arcOff != b->arcOff ? a->arcOff < b->arcOff : a->index < b->index; });
                for (const TexRef* t : refs) tex.push_back(g->textureImage(*t).convertToFormat(QImage::Format_RGBA8888));
            }
            ok = buildAmoMeshFromBytes(g->entry(r.arch, r.entry).mid(static_cast<qsizetype>(r.off), static_cast<qsizetype>(r.size)), tex, &m, &err);
        }
        if (!ok) {
            loaded_ = false;
            view_->setMesh(nullptr);
            info_->setPlainText(QStringLiteral("Modèle non affichable : %1").arg(err));
            return;
        }
        mesh_ = std::move(m);
        loaded_ = true;
        if (texSource == -2) {
            // texture sources: automatic, none, the entries around with textures
            texSource_->clear();
            texSource_->addItem(QStringLiteral("Automatique"), -3);
            texSource_->addItem(QStringLiteral("Aucune"), -1);
            for (int e = r.entry - 4; e <= r.entry + 4; ++e) {
                int n = 0;
                for (const TexRef& t : g->textures()) n += t.arch == r.arch && t.entry == e;
                if (n) texSource_->addItem(QStringLiteral("Entrée %1 (%2 textures)").arg(e).arg(n), e);
            }
        }
        view_->view().hiddenParts.clear();
        view_->view().highlightPart = -1;
        parts_->blockSignals(true);
        parts_->clear();
        for (size_t p = 0; p < mesh_.parts.size(); ++p) {
            const MeshPart& mp = mesh_.parts[p];
            auto* pi = new QListWidgetItem(mp.error.isEmpty() ? QStringLiteral("%1 %2 — %3 sommets, %4 triangles, %5 os")
                                                                    .arg(p)
                                                                    .arg(mp.name)
                                                                    .arg(mp.vertexCount)
                                                                    .arg(mp.triCount)
                                                                    .arg(mp.bones)
                                                              : QStringLiteral("%1 — non décodée : %2").arg(p).arg(mp.error));
            pi->setFlags(pi->flags() | Qt::ItemIsUserCheckable);
            pi->setCheckState(Qt::Checked);
            parts_->addItem(pi);
        }
        parts_->blockSignals(false);
        materials_->clear();
        for (size_t i = 0; i < mesh_.materials.size(); ++i) {
            const MeshMaterial& mt = mesh_.materials[i];
            QString t = QStringLiteral("mat%1 : ").arg(i);
            t += mt.gameTexture == 0xffffffffu ? QStringLiteral("sans texture")
                 : mt.texture >= 0             ? QStringLiteral("texture %1 (%2×%3)")
                                         .arg(mt.gameTexture)
                                         .arg(mesh_.mesh.textures[static_cast<size_t>(mt.texture)].width())
                                         .arg(mesh_.mesh.textures[static_cast<size_t>(mt.texture)].height())
                                               : QStringLiteral("texture %1 introuvable").arg(mt.gameTexture);
            t += QStringLiteral(", couleur %1 %2 %3%4%5")
                     .arg(mt.diffuse[0], 0, 'g', 3)
                     .arg(mt.diffuse[1], 0, 'g', 3)
                     .arg(mt.diffuse[2], 0, 'g', 3)
                     .arg(mt.hasNormal ? QStringLiteral(", normales") : QString(), mt.hasColor ? QStringLiteral(", couleurs de sommets") : QString());
            auto* mi = new QListWidgetItem(t);
            if (mt.texture >= 0) mi->setIcon(QIcon(QPixmap::fromImage(mesh_.mesh.textures[static_cast<size_t>(mt.texture)].scaled(48, 48, Qt::KeepAspectRatio))));
            materials_->addItem(mi);
        }
        info_->setPlainText(QStringLiteral("%1, entrée %2%3, %4 octets\n\n")
                                .arg(g->archives()[static_cast<size_t>(r.arch)].path)
                                .arg(r.entry)
                                .arg(r.bundleFile >= 0 ? QStringLiteral(" (fichier %1 du paquet #AMB)").arg(r.bundleFile) : QString())
                                .arg(r.size) +
                            mesh_.describe() +
                            QStringLiteral("\n\n⚠ Format #AMG (DEC-141) : décodé et vérifié sur les 3 658 parties de Budokai 1 (Japon) et par le rendu de "
                                           "personnages ; quelques triangles parasites relient parfois deux bandes, et le choix des textures "
                                           "« automatique » ne trouve pas toujours le bon paquet."));
        view_->setMesh(&mesh_.mesh);
        ctx_.status(QStringLiteral("Modèle : %1 triangles").arg(mesh_.mesh.tri.size() / 3));
    }

    void exportObj() {
        if (!loaded_) return;
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de l'export OBJ"), QDir(studioExportDir()).filePath(QStringLiteral("models")));
        if (dir.isEmpty()) return;
        const QString base = baseName();
        if (QFileInfo::exists(QDir(dir).filePath(base + QStringLiteral(".obj"))) &&
            QMessageBox::question(this, QStringLiteral("Export OBJ"), QStringLiteral("%1.obj existe déjà dans ce dossier. Le remplacer ?").arg(base)) != QMessageBox::Yes)
            return;
        ObjExport ex;
        QString err;
        if (!objWrite(mesh_, dir, base, &ex, &err)) {
            QMessageBox::warning(this, QStringLiteral("Export OBJ"), err);
            return;
        }
        ctx_.status(QStringLiteral("OBJ écrit : %1").arg(ex.objPath));
        QMessageBox::information(this, QStringLiteral("Export OBJ"),
                                 QStringLiteral("%1 fichier(s) écrit(s) :\n%2\n\nCe que le format OBJ ne garde pas :\n• %3")
                                     .arg(ex.written.size())
                                     .arg(QDir::toNativeSeparators(ex.objPath), ex.losses.join(QStringLiteral("\n• "))));
    }

    void importObj() {
        if (!loaded_ || !ctx_.game) return;
        const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("OBJ exporté de ce modèle"), QString(), QStringLiteral("OBJ (*.obj)"));
        if (f.isEmpty()) return;
        QFile in(f);
        if (!in.open(QIODevice::ReadOnly) || in.size() > (512 << 20)) {
            QMessageBox::warning(this, QStringLiteral("OBJ"), QStringLiteral("Lecture impossible : %1").arg(f));
            return;
        }
        ObjData od;
        QString err;
        if (!objRead(in.readAll(), &od, &err)) {
            QMessageBox::warning(this, QStringLiteral("OBJ"), err);
            return;
        }
        const ModelRef& r = ctx_.game->models()[static_cast<size_t>(index_)];
        QByteArray amo = ctx_.game->entry(r.arch, r.entry).mid(static_cast<qsizetype>(r.off), static_cast<qsizetype>(r.size));
        ObjApply ap;
        if (!objApplyToAmo(amo, mesh_, od, &ap, &err)) {
            QMessageBox::warning(this, QStringLiteral("OBJ refusé"), err);
            return;
        }
        const QString out = QFileDialog::getSaveFileName(this, QStringLiteral("Nouveau modèle .amo"), baseName() + QStringLiteral("_modifie.amo"),
                                                         QStringLiteral("Modèle du jeu (*.amo)"));
        if (out.isEmpty()) return;
        QSaveFile sf(out);
        if (!sf.open(QIODevice::WriteOnly) || sf.write(amo) != amo.size() || !sf.commit()) {
            QMessageBox::warning(this, QStringLiteral("OBJ"), QStringLiteral("Écriture impossible : %1").arg(out));
            return;
        }
        QMessageBox::information(
            this, QStringLiteral("OBJ réécrit"),
            QStringLiteral("%1 sommet(s) modifié(s), %2 inchangé(s). Écrit : %3\n%4\n\nPour l'utiliser dans le jeu : un mod qui remplace l'entrée %5 de %6 "
                           "(page Mods, fichiers remplacés)%7.")
                .arg(ap.moved)
                .arg(ap.unchanged)
                .arg(QDir::toNativeSeparators(out), ap.notes.join(QLatin1Char('\n')))
                .arg(r.entry)
                .arg(ctx_.game->archives()[static_cast<size_t>(r.arch)].path,
                     r.bundleFile >= 0 ? QStringLiteral(" ; ce modèle est dans un paquet #AMB : l'entrée entière doit être reconstruite, ce que le studio ne fait pas encore")
                                       : QString()));
    }

    StudioContext& ctx_;
    AmoMesh mesh_;
    bool loaded_ = false;
    int index_ = -1;
    QLineEdit* filter_;
    QListWidget *models_, *parts_, *materials_;
    QLabel *empty_, *stats_;
    Viewport* view_;
    QCheckBox *textured_, *lighting_, *wire_, *normals_, *flipV_;
    QComboBox* texSource_;
    QPlainTextEdit* info_;
};

} // namespace

DBZ_STUDIO_PAGE(120, "Visionneuse 3D", [](StudioContext& ctx) -> QWidget* { return new ModelPage(ctx); });
