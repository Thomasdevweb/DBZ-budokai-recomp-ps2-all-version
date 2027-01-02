// FR : Menu du jeu.
#include "ui/GamePage.hpp"

#include "core/Lang.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/AppContext.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QBoxLayout>
#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>

namespace dbzl::ui {

GamePage::GamePage(QWidget* parent) : QWidget(parent) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    scroll->setWidget(content);

    main_ = new QBoxLayout(QBoxLayout::LeftToRight, content);
    main_->setContentsMargins(32, 24, 32, 24);
    main_->setSpacing(32);

    cover_ = new CoverWidget;
    cover_->setMinimumWidth(220);
    cover_->setMaximumWidth(380);
    cover_->setFocusPolicy(Qt::NoFocus); // here the cover is only a picture; "Changer la jaquette" is a button
    cover_->setCursor(Qt::ArrowCursor);
    main_->addWidget(cover_, 2);

    auto* right = new QVBoxLayout;
    right->setSpacing(12);
    main_->addLayout(right, 3);

    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("gameTitle"));
    title_->setWordWrap(true);
    badges_ = new QLabel;
    badges_->setTextFormat(Qt::RichText);
    badges_->setWordWrap(true);
    state_ = new QLabel;
    state_->setWordWrap(true);
    state_->setTextFormat(Qt::RichText);
    right->addWidget(title_);
    right->addWidget(badges_);
    right->addWidget(state_);

    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("card"));
    grid_ = new QGridLayout(card);
    grid_->setContentsMargins(18, 14, 18, 14);
    grid_->setHorizontalSpacing(16);
    grid_->setVerticalSpacing(8);
    grid_->setColumnStretch(1, 1);
    platform_ = new QLabel;
    iso_ = new ElidedLabel;
    size_ = new QLabel;
    sha_ = new ElidedLabel(nullptr, Qt::ElideRight);
    sha_->setObjectName(QStringLiteral("mono"));
    folder_ = new ElidedLabel;
    addRow(TR("Plateforme"), platform_);
    addRow(QStringLiteral("ISO"), iso_);
    addRow(TR("Taille"), size_);
    addRow(QStringLiteral("SHA-256"), sha_);
    addRow(TR("Dossier du projet"), folder_);
    right->addWidget(card);

    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->setTextFormat(Qt::RichText);
    notice_->setObjectName(QStringLiteral("muted"));
    right->addWidget(notice_);

    primary_ = new SlantButton;
    primary_->setObjectName(QStringLiteral("primary"));
    primary_->setMinimumHeight(56);
    redo_ = new SlantButton(TR("REFAIRE LA PRÉPARATION"));
    redo_->setObjectName(QStringLiteral("secondary"));
    redo_->hide();
    addIso_ = new SlantButton(TR("AJOUTER / REMPLACER VOTRE ISO"));
    addIso_->setObjectName(QStringLiteral("secondary"));
    right->addSpacing(6);
    right->addWidget(primary_);
    right->addWidget(redo_);
    right->addWidget(addIso_);

    auto* tools = new QHBoxLayout;
    cover2_ = new SlantButton(TR("Changer la jaquette"));
    folderBtn_ = new SlantButton(TR("Ouvrir le dossier"));
    library_ = new SlantButton(TR("Mes jeux"));
    rebuild_ = new SlantButton(TR("Reconstruire seulement"));
    rebuild_->setToolTip(TR("Mode développeur : recompile les sources modifiées sans lancer le jeu"));
    back_ = new SlantButton(TR("Retour"));
    for (QPushButton* b : {cover2_, folderBtn_, library_}) tools->addWidget(b);
    tools->addStretch(1);
    right->addLayout(tools);
    auto* tools2 = new QHBoxLayout;
    tools2->addWidget(rebuild_);
    tools2->addStretch(1);
    tools2->addWidget(back_);
    right->addLayout(tools2);
    right->addStretch(1);

    connect(primary_, &QPushButton::clicked, this, [this] {
        if (action_ == Action::Play) Q_EMIT playRequested();
        else if (action_ == Action::Decompile) Q_EMIT decompileRequested();
    });
    connect(redo_, &QPushButton::clicked, this, &GamePage::decompileRequested);
    connect(addIso_, &QPushButton::clicked, this, &GamePage::addIsoRequested);
    connect(cover2_, &QPushButton::clicked, this, &GamePage::changeCoverRequested);
    connect(folderBtn_, &QPushButton::clicked, this, &GamePage::openFolderRequested);
    connect(library_, &QPushButton::clicked, this, &GamePage::libraryRequested);
    connect(rebuild_, &QPushButton::clicked, this, &GamePage::rebuildRequested);
    connect(back_, &QPushButton::clicked, this, &GamePage::back);
}

void GamePage::addRow(const QString& label, QWidget* value) {
    auto* l = new QLabel(label);
    l->setObjectName(QStringLiteral("muted"));
    grid_->addWidget(l, gridRows_, 0, Qt::AlignTop);
    grid_->addWidget(value, gridRows_, 1);
    ++gridRows_;
}

void GamePage::setProject(const Project& p, const QString& coverPath, const QString& logoPath, const GamePageInfo& info) {
    cover_->setCover(coverPath, p.title, QStringLiteral("%1 · %2").arg(translated(p.region), p.serial), logoPath);
    title_->setText(p.title + (p.edition.isEmpty() ? QString() : QStringLiteral(" — ") + p.edition));
    badges_->setText(QStringLiteral("<span>%1</span> &nbsp;·&nbsp; <b>%2</b> &nbsp;·&nbsp; %3 %4")
                         .arg(p.platformName.toHtmlEscaped(), translated(p.region).toHtmlEscaped(), p.serial.toHtmlEscaped(),
                              p.localTitle.isEmpty() ? QString() : QStringLiteral("&nbsp;·&nbsp; ") + p.localTitle.toHtmlEscaped()));
    platform_->setText(p.platformName);
    iso_->setFullText(p.isoPath);
    size_->setText(humanSize(p.isoSize));
    sha_->setFullText(info.showTechnical ? p.sha256 : p.sha256.left(16) + QStringLiteral("…"));
    sha_->setToolTip(p.sha256);
    folder_->setFullText(p.dir);

    QString stateHtml;
    QString notice;
    const bool redo = info.outdated && p.state == ProjectState::Decompiled;
    if (redo)
        notice += (QStringLiteral("<span style='color:") + hex("warning") + QStringLiteral("'>%1</span><br>"))
                      .arg(TR("Jeu préparé avec une ancienne version : refaites la préparation pour jouer à 60 images/s."));
    action_ = Action::None;
    primary_->setEnabled(true);
    switch (p.state) {
    case ProjectState::Decompiled:
        stateHtml = (QStringLiteral("<b style='color:") + hex("success") + TR("'>● Prêt à jouer</b> — décompilé et vérifié"));
        primary_->setText(info.gameRunning ? TR("JEU EN COURS…") : playLabel());
        action_ = Action::Play;
        break;
    case ProjectState::Decompiling:
        stateHtml = (QStringLiteral("<b style='color:") + hex("warning") + TR("'>● Décompilation interrompue</b> — le travail déjà fait est conservé"));
        primary_->setText(TR("REPRENDRE LA DÉCOMPILATION"));
        action_ = Action::Decompile;
        break;
    case ProjectState::Failed:
        stateHtml = (QStringLiteral("<b style='color:") + hex("danger") + TR("'>● Échec de la dernière décompilation</b> — voir logs/decompile.log"));
        primary_->setText(TR("RÉESSAYER LA DÉCOMPILATION"));
        action_ = Action::Decompile;
        break;
    case ProjectState::Registered:
        stateHtml = (QStringLiteral("<b style='color:") + hex("info") + TR("'>● ISO vérifiée</b> — pas encore décompilée"));
        primary_->setText(TR("DÉCOMPILER"));
        action_ = Action::Decompile;
        break;
    }
    if (!info.modifiedSources.isEmpty())
        notice += TR("✎ %1 fichier(s) source modifié(s) depuis la traduction : seuls ceux-là seront recompilés au lancement.<br>")
                      .arg(info.modifiedSources.size());
    if (!info.lastRun.isEmpty()) notice += TR("Dernière partie : %1<br>").arg(info.lastRun.toHtmlEscaped());
    if (!info.lastRunWarning.isEmpty())
        notice += (QStringLiteral("<span style='color:") + hex("warning") + QStringLiteral("'>%1</span><br>")).arg(info.lastRunWarning.toHtmlEscaped());
    if (!info.isoPresent) {
        notice += QStringLiteral("<span style='color:") + hex("danger") + TR("'>ISO introuvable à son emplacement : rebranchez son disque ou "
                                 "ajoutez-la à nouveau (le projet sera retrouvé grâce à son empreinte).</span><br>");
        primary_->setEnabled(false);
    }
    if (!info.toolsError.isEmpty()) {
        notice += (QStringLiteral("<span style='color:") + hex("danger") + QStringLiteral("'>%1</span><br>")).arg(info.toolsError.toHtmlEscaped());
        primary_->setEnabled(false);
    }
    if (info.gameRunning || info.busy) primary_->setEnabled(false);
    redo_->setVisible(redo);
    redo_->setEnabled(primary_->isEnabled());
    addIso_->setEnabled(!info.busy);
    rebuild_->setVisible(info.developer && p.state == ProjectState::Decompiled);
    rebuild_->setEnabled(primary_->isEnabled());
    state_->setText(stateHtml);
    notice_->setText(notice);
    notice_->setVisible(!notice.isEmpty());
}

void GamePage::focusPrimary() {
    if (primary_->isEnabled()) primary_->setFocus(Qt::OtherFocusReason);
    else addIso_->setFocus(Qt::OtherFocusReason);
}

void GamePage::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    // narrow window: cover above the details instead of beside them
    const bool narrow = width() < 700;
    main_->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    main_->setStretch(0, narrow ? 0 : 2);
    main_->setStretch(1, narrow ? 0 : 3);
    main_->setAlignment(cover_, narrow ? Qt::AlignHCenter : Qt::AlignVCenter);
    cover_->setMinimumWidth(180);
    cover_->setMaximumWidth(narrow ? 220 : 380);
}

void GamePage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_Back) {
        Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
