// FR : Page « Mes jeux ».
#include "ui/LibraryPage.hpp"

#include "ui/AppContext.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

namespace dbzl::ui {

namespace {
QIcon thumb(const QString& path, const QString& logo, const QString& title) {
    QPixmap pm(72, 102);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, 72, 102), 8, 8);
    p.setClipPath(clip);
    const QPixmap img = path.isEmpty() ? QPixmap() : QPixmap(path);
    if (!img.isNull()) {
        const QPixmap s = img.scaled(pm.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        p.drawPixmap((72 - s.width()) / 2, (102 - s.height()) / 2, s);
    } else {
        QLinearGradient g(0, 0, 72, 102);
        g.setColorAt(0, QColor(0x2b3445));
        g.setColorAt(1, QColor(0x151a24));
        p.fillRect(pm.rect(), g);
        p.fillRect(QRect(0, 0, 72, 14), QColor(0xff8a1f));
        if (const QPixmap l = logo.isEmpty() ? QPixmap() : QPixmap(logo); !l.isNull()) {
            const QPixmap s = l.scaled(QSize(66, 76), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            p.drawPixmap((72 - s.width()) / 2, 14 + (88 - s.height()) / 2, s);
            p.end();
            QIcon icon(pm);
            icon.addPixmap(pm, QIcon::Selected);
            return icon;
        }
        p.setPen(QColor(0xeef1f6));
        QFont f = p.font();
        f.setPointSizeF(7);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRect(4, 18, 64, 80), Qt::AlignCenter | Qt::TextWordWrap, title);
    }
    p.end();
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected); // not tinted when selected
    return icon;
}
} // namespace

LibraryPage::LibraryPage(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 28, 40, 28);
    root->setSpacing(14);
    auto* title = new QLabel(QStringLiteral("Mes jeux"));
    title->setObjectName(QStringLiteral("pageTitle"));
    auto* sub = new QLabel(QStringLiteral("Chaque ISO a son propre projet. Retirer un projet le déplace dans les sauvegardes : rien n'est effacé."));
    sub->setObjectName(QStringLiteral("muted"));
    sub->setWordWrap(true);
    root->addWidget(title);
    root->addWidget(sub);

    list_ = new QListWidget;
    list_->setIconSize(QSize(72, 102));
    list_->setSpacing(2);
    list_->setUniformItemSizes(true);
    list_->setWordWrap(true);
    empty_ = new QLabel(QStringLiteral("Aucun jeu pour l'instant. Ajoutez l'ISO de votre jeu pour commencer."));
    empty_->setObjectName(QStringLiteral("hint"));
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setWordWrap(true);
    root->addWidget(list_, 1);
    root->addWidget(empty_, 1);

    auto* buttons = new QHBoxLayout;
    open_ = new QPushButton(QStringLiteral("Ouvrir"));
    open_->setObjectName(QStringLiteral("secondary"));
    add_ = new QPushButton(QStringLiteral("AJOUTER UNE ISO"));
    add_->setObjectName(QStringLiteral("secondary"));
    folder_ = new QPushButton(QStringLiteral("Ouvrir le dossier"));
    remove_ = new QPushButton(QStringLiteral("Retirer…"));
    remove_->setObjectName(QStringLiteral("danger"));
    back_ = new QPushButton(QStringLiteral("Retour"));
    buttons->addWidget(open_);
    buttons->addWidget(add_);
    buttons->addWidget(folder_);
    buttons->addStretch(1);
    buttons->addWidget(remove_);
    buttons->addWidget(back_);
    root->addLayout(buttons);

    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) { Q_EMIT openRequested(it->data(Qt::UserRole).toString()); });
    connect(list_, &QListWidget::currentRowChanged, this, [this] { updateButtons(); });
    connect(open_, &QPushButton::clicked, this, [this] {
        if (!selectedId().isEmpty()) Q_EMIT openRequested(selectedId());
    });
    connect(add_, &QPushButton::clicked, this, &LibraryPage::addRequested);
    connect(folder_, &QPushButton::clicked, this, [this] {
        if (!selectedId().isEmpty()) Q_EMIT openFolderRequested(selectedId());
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (!selectedId().isEmpty()) Q_EMIT removeRequested(selectedId());
    });
    connect(back_, &QPushButton::clicked, this, &LibraryPage::back);
}

void LibraryPage::setProjects(const QList<Project>& projects, const QHash<QString, QString>& covers, const QHash<QString, QString>& logos, const QString& selectedId, bool busy) {
    busy_ = busy;
    list_->clear();
    int sel = 0;
    for (const Project& p : projects) {
        const bool isoThere = QFileInfo::exists(p.isoPath);
        const QString text = QStringLiteral("%1%2\n%3 · %4 · %5\n%6%7")
                                 .arg(p.title, p.edition.isEmpty() ? QString() : QStringLiteral(" — ") + p.edition, p.region, p.serial,
                                      stateLabel(p.state), p.isoFileName,
                                      isoThere ? QStringLiteral("  (%1)").arg(humanSize(p.isoSize)) : QStringLiteral("  — ISO introuvable"));
        auto* it = new QListWidgetItem(thumb(covers.value(p.id), logos.value(p.id), p.title), text);
        it->setData(Qt::UserRole, p.id);
        it->setToolTip(p.dir);
        list_->addItem(it);
        if (p.id == selectedId) sel = list_->count() - 1;
    }
    list_->setVisible(!projects.isEmpty());
    empty_->setVisible(projects.isEmpty());
    if (!projects.isEmpty()) list_->setCurrentRow(sel);
    updateButtons();
}

QString LibraryPage::selectedId() const {
    const QListWidgetItem* it = list_->currentItem();
    return it ? it->data(Qt::UserRole).toString() : QString();
}

void LibraryPage::focusList() {
    if (list_->isVisible()) list_->setFocus(Qt::OtherFocusReason);
    else add_->setFocus(Qt::OtherFocusReason);
}

void LibraryPage::updateButtons() {
    const bool has = !selectedId().isEmpty();
    open_->setEnabled(has);
    folder_->setEnabled(has);
    remove_->setEnabled(has && !busy_);
    add_->setEnabled(!busy_);
}

void LibraryPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        Q_EMIT back();
        return;
    }
    if (e->key() == Qt::Key_Delete && remove_->isEnabled()) {
        Q_EMIT removeRequested(selectedId());
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
