// FR : Écran principal (disposition de la référence).
#include "ui/HomePage.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/Widgets.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QVBoxLayout>

namespace dbzl::ui {

namespace {
void repolish(QWidget* w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
}

// The reference greys a missing game's logo by painting the background colour over it
// (over the drawing only: the logos have a transparent background).
QPixmap dimmed(const QPixmap& src) {
    QPixmap out(src.size());
    out.setDevicePixelRatio(src.devicePixelRatio());
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.drawPixmap(0, 0, src);
    p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
    p.fillRect(out.rect(), QColor(15, 17, 22, 150));
    return out;
}
} // namespace

// =============================================================== logos ==
GameLogo::GameLogo(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("gameLogo"));
    setFixedHeight(100);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(8, 6, 8, 6);
    l->setSpacing(10);
    image_ = new QLabel;
    image_->setAlignment(Qt::AlignCenter);
    image_->setAttribute(Qt::WA_TransparentForMouseEvents);
    image_->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    text_ = new QLabel;
    text_->setObjectName(QStringLiteral("logoText"));
    text_->setWordWrap(true);
    text_->setAttribute(Qt::WA_TransparentForMouseEvents);
    l->addWidget(image_);
    l->addWidget(text_, 1);
}

void GameLogo::setGame(const HomeGame& g) {
    id_ = g.gameId;
    setAccessibleName(g.title);
    setToolTip(g.installed ? g.title : g.title + QStringLiteral(" — aucune ISO ajoutée"));
    const QPixmap logo = g.logoPath.isEmpty() ? QPixmap() : QPixmap(g.logoPath);
    text_->setProperty("installed", g.installed);
    repolish(text_);
    logo_ = logo.isNull() || g.installed ? logo : dimmed(logo);
    image_->setMinimumWidth(1);
    image_->setMaximumWidth(QWIDGETSIZE_MAX);
    if (!logo_.isNull()) { // a real logo fills the tile, like the reference
        text_->hide();
        image_->show();
        fitLogo();
        return;
    }
    // the tile names the game without the series prefix ("BUDOKAI 2"); full title in the tooltip
    QString shortTitle = g.title;
    for (const QString& prefix : {QStringLiteral("Dragon Ball Z: "), QStringLiteral("Dragon Ball Z ")})
        if (shortTitle.startsWith(prefix) && shortTitle.size() > prefix.size()) shortTitle = shortTitle.mid(prefix.size());
    text_->setText(shortTitle.toUpper());
    text_->show();
    const QPixmap thumb = g.thumbPath.isEmpty() ? QPixmap() : QPixmap(g.thumbPath);
    if (thumb.isNull()) {
        image_->hide();
        return;
    }
    const QPixmap s = thumb.scaled(62, 84, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image_->setPixmap(g.installed ? s : dimmed(s));
    image_->setFixedWidth(64);
    image_->show();
}

void GameLogo::fitLogo() {
    if (logo_.isNull()) return;
    const qreal dpr = devicePixelRatioF();
    QPixmap s = logo_.scaled(QSizeF(std::clamp(width() - 24, 60, 210) * dpr, 78 * dpr).toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    s.setDevicePixelRatio(dpr);
    image_->setPixmap(s);
}

void GameLogo::resizeEvent(QResizeEvent* e) {
    QFrame::resizeEvent(e);
    fitLogo();
}

void GameLogo::setSelected(bool on) {
    setProperty("selected", on);
    repolish(this);
}

void GameLogo::mouseReleaseEvent(QMouseEvent* e) {
    QFrame::mouseReleaseEvent(e);
    if (rect().contains(e->position().toPoint())) Q_EMIT clicked(id_);
}

void GameLogo::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) {
        Q_EMIT clicked(id_);
        return;
    }
    QFrame::keyPressEvent(e);
}

// ================================================================ page ==
HomePage::HomePage(QWidget* parent) : QWidget(parent) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(24, 18, 24, 24);
    root->setSpacing(18);

    // ---- left: JEUX ----------------------------------------------------
    auto* left = new QFrame;
    left->setObjectName(QStringLiteral("libraryFrame"));
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(14, 14, 14, 14);
    ll->setSpacing(7);
    auto* lh = new QHBoxLayout;
    auto* gamesLabel = new QLabel(QStringLiteral("JEUX"));
    gamesLabel->setObjectName(QStringLiteral("sectionTitle"));
    count_ = new QLabel;
    count_->setObjectName(QStringLiteral("countBadge"));
    lh->addWidget(gamesLabel);
    lh->addStretch(1);
    lh->addWidget(count_);
    ll->addLayout(lh);
    auto* lscroll = new QScrollArea;
    lscroll->setWidgetResizable(true);
    lscroll->setFrameShape(QFrame::NoFrame);
    lscroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    lscroll->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    auto* lw = new QWidget;
    logos_ = new QVBoxLayout(lw);
    logos_->setContentsMargins(0, 0, 0, 0);
    lw->setMinimumWidth(1); // the tiles follow the column's width
    logos_->setSpacing(7);
    logos_->addStretch(1);
    lscroll->setWidget(lw);
    ll->addWidget(lscroll, 1);
    // the installed version, as on the releases page; a build in between says which commits
    QString version = QStringLiteral("Launcher %1").arg(QStringLiteral(DBZL_VERSION));
#ifdef Q_OS_ANDROID
    version += QStringLiteral(" bêta"); // the APK, until it is played on more phones
#endif
    auto* versionLabel = new ElidedLabel;
    versionLabel->setFullText(version);
    versionLabel->setObjectName(QStringLiteral("muted"));
    versionLabel->setProperty("version", true);
    versionLabel->setAlignment(Qt::AlignCenter);
    versionLabel->setToolTip(version);
    ll->addWidget(versionLabel);
    quality_ = new ElidedLabel; // DEC-208
    quality_->setObjectName(QStringLiteral("muted"));
    quality_->setAlignment(Qt::AlignCenter);
    quality_->hide();
    ll->addWidget(quality_);

    // ---- right: detail -------------------------------------------------
    auto* right = new QFrame;
    right->setObjectName(QStringLiteral("detailFrame"));
    auto* rOuter = new QVBoxLayout(right);
    rOuter->setContentsMargins(0, 0, 0, 0);
    auto* rscroll = new QScrollArea;
    rscroll->setWidgetResizable(true);
    rscroll->setFrameShape(QFrame::NoFrame);
    rscroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rscroll->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    rOuter->addWidget(rscroll);
    detailContent_ = new QWidget;
    rscroll->setWidget(detailContent_);
    columns_ = new QHBoxLayout(detailContent_);
    columns_->setContentsMargins(20, 10, 20, 10);
    columns_->setSpacing(0);
    side_ = new QVBoxLayout; // phone (setCompact): the cover beside the text
    side_->setSpacing(9);
    columns_->addLayout(side_);
    main_ = new QVBoxLayout;
    main_->setSpacing(9);
    columns_->addLayout(main_, 1);
    QVBoxLayout* r = main_;

    auto* titleRow = new QHBoxLayout;
    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("detailTitle"));
    title_->setWordWrap(true);
    versions_ = new QComboBox;
    versions_->setObjectName(QStringLiteral("versionCombo"));
    versions_->setMinimumWidth(200);
    versions_->hide();
    titleRow->addWidget(title_, 1);
    r->addLayout(titleRow);
    r->addWidget(versions_); // several ISOs of this game: choose which one
    serial_ = new QLabel;
    serial_->setObjectName(QStringLiteral("meta"));
    region_ = new QLabel;
    region_->setObjectName(QStringLiteral("meta"));
    r->addWidget(serial_);
    r->addWidget(region_);

    banner_ = new QLabel;
    banner_->setAlignment(Qt::AlignCenter);
    banner_->hide();
    r->addWidget(banner_);

    cover_ = new CoverWidget;
    cover_->setToolTip(QStringLiteral("Ouvrir le menu du jeu"));
    r->addWidget(cover_, 0, Qt::AlignHCenter);

    badge_ = new QLabel;
    badge_->setObjectName(QStringLiteral("regionBadge"));
    badge_->hide();
    r->addWidget(badge_, 0, Qt::AlignHCenter);

    status_ = new QFrame;
    status_->setObjectName(QStringLiteral("statusPanel"));
    auto* sr = new QHBoxLayout(status_);
    sr->setContentsMargins(14, 10, 14, 10);
    statusIcon_ = new QLabel;
    statusIcon_->setObjectName(QStringLiteral("statusIcon"));
    statusIcon_->setFixedSize(48, 48);
    statusIcon_->setAlignment(Qt::AlignCenter);
    sr->addWidget(statusIcon_);
    auto* sb = new QVBoxLayout;
    sb->setSpacing(2);
    statusText_ = new QLabel;
    statusText_->setObjectName(QStringLiteral("statusText"));
    statusText_->setWordWrap(true);
    statusInfo_ = new QLabel;
    statusInfo_->setObjectName(QStringLiteral("statusInfo"));
    statusInfo_->setWordWrap(true);
    hash_ = new ElidedLabel(nullptr, Qt::ElideRight);
    hash_->setObjectName(QStringLiteral("hashValue"));
    sb->addWidget(statusText_);
    sb->addWidget(statusInfo_);
    sb->addWidget(hash_);
    sr->addLayout(sb, 1);
    r->addWidget(status_);

    auto* buttons = new QHBoxLayout;
    primary_ = new SlantButton;
    primary_->setObjectName(QStringLiteral("installLaunch"));
    selectIso_ = new SlantButton(QStringLiteral("SÉLECTIONNER ISO"));
    selectIso_->setObjectName(QStringLiteral("selectIso"));
    selectIso_->setToolTip(QStringLiteral("Ajouter ou remplacer une ISO : chaque disque a son propre projet, rien n'est écrasé"));
    buttons->addWidget(primary_, 3);
    buttons->addWidget(selectIso_, 2);
    r->addLayout(buttons);
    r->addStretch(1);

    root->addWidget(left, 3);
    root->addWidget(right, 7);

    connect(cover_, &CoverWidget::clicked, this, &HomePage::coverClicked);
    connect(primary_, &QPushButton::clicked, this, &HomePage::primaryClicked);
    connect(selectIso_, &QPushButton::clicked, this, &HomePage::selectIsoClicked);
    connect(versions_, &QComboBox::activated, this, [this](int i) { Q_EMIT versionSelected(versions_->itemData(i).toString()); });
}

void HomePage::setGames(const QList<HomeGame>& games, const QString& selectedGameId) {
    selectedGame_ = selectedGameId;
    while (logoWidgets_.size() > games.size()) delete logoWidgets_.takeLast();
    while (logoWidgets_.size() < games.size()) {
        auto* g = new GameLogo;
        connect(g, &GameLogo::clicked, this, &HomePage::gameSelected);
        logos_->insertWidget(int(logoWidgets_.size()), g);
        logoWidgets_ << g;
    }
    int installed = 0;
    for (int i = 0; i < games.size(); ++i) {
        logoWidgets_[i]->setGame(games[i]);
        logoWidgets_[i]->setSelected(games[i].gameId == selectedGameId);
        installed += games[i].installed ? 1 : 0;
    }
    count_->setText(QString::number(games.size()));
    count_->setToolTip(QStringLiteral("%1 jeu(x) avec une ISO ajoutée").arg(installed));
}

void HomePage::setDetail(const HomeDetail& d) {
    title_->setText(d.title);
    serial_->setText(d.serialLine);
    region_->setText(d.regionLine);
    serial_->setVisible(!d.serialLine.isEmpty());
    region_->setVisible(!d.regionLine.isEmpty());

    {
        const QSignalBlocker b(versions_);
        versions_->clear();
        for (const auto& v : d.versions) versions_->addItem(v.second, v.first);
        const int i = versions_->findData(d.currentProjectId);
        if (i >= 0) versions_->setCurrentIndex(i);
    }
    versions_->setVisible(d.versions.size() > 1);

    bannerPath_ = d.bannerPath;
    cover_->setCover(d.coverPath, d.coverTitle, d.coverSubtitle, d.logoPath);
    badge_->setText(d.regionBadge);
    badge_->setVisible(!d.regionBadge.isEmpty());

    const char* state = d.state == HomeDetail::State::Ok     ? "ok"
                        : d.state == HomeDetail::State::Warn ? "warn"
                        : d.state == HomeDetail::State::Bad  ? "bad"
                                                             : "none";
    status_->setProperty("state", QString::fromLatin1(state));
    for (QWidget* w : std::initializer_list<QWidget*>{status_, statusIcon_, statusText_, statusInfo_}) repolish(w);
    statusIcon_->setText(d.state == HomeDetail::State::Ok     ? QStringLiteral("✓")
                         : d.state == HomeDetail::State::Bad  ? QStringLiteral("✕")
                         : d.state == HomeDetail::State::Warn ? QStringLiteral("!")
                                                              : QStringLiteral("◌"));
    statusText_->setText(d.statusText);
    statusInfo_->setText(d.statusInfo);
    statusInfo_->setVisible(!d.statusInfo.isEmpty());
    hash_->setFullText(d.hash);
    hash_->setVisible(!d.hash.isEmpty());

    primary_->setText(d.primaryText);
    primary_->setEnabled(d.primaryEnabled);
    selectIso_->setEnabled(d.selectIsoEnabled);
    fitCover();
}

void HomePage::setCompact(bool on) {
    if (on == compact_) return;
    compact_ = on;
    layout()->setContentsMargins(on ? QMargins(10, 8, 10, 10) : QMargins(24, 18, 24, 24));
    columns_->setContentsMargins(on ? QMargins(12, 12, 12, 12) : QMargins(20, 10, 20, 10));
    columns_->setSpacing(on ? 16 : 0);
    for (QWidget* w : std::initializer_list<QWidget*>{cover_, badge_}) (on ? main_ : side_)->removeWidget(w);
    if (on) {
        side_->addWidget(cover_, 0, Qt::AlignHCenter);
        side_->addWidget(badge_, 0, Qt::AlignHCenter);
        side_->addStretch(1);
    } else {
        delete side_->takeAt(0); // the stretch
        const int at = main_->indexOf(banner_) + 1;
        main_->insertWidget(at, badge_, 0, Qt::AlignHCenter);
        main_->insertWidget(at, cover_, 0, Qt::AlignHCenter);
    }
}

void HomePage::setQuality(const QString& name, const QString& detail) {
    quality_->setVisible(!name.isEmpty());
    quality_->setFullText(QStringLiteral("Image : %1").arg(name));
    quality_->setToolTip(detail);
}

void HomePage::fitCover() {
    setCompact(height() < 480 && width() >= 840); // a phone, or a very low window
    if (compact_) {
        const int ch = std::clamp(height() - 90, 160, 380);
        cover_->setFixedSize(int(ch / 1.414), ch);
        banner_->hide();
        return;
    }
    // the cover takes what is left of the panel's height (reference: at least 300 px at 720 px);
    // the banner is shown only when there is room for both
    const QPixmap b = bannerPath_.isEmpty() ? QPixmap() : QPixmap(bannerPath_);
    const bool withBanner = !b.isNull() && height() >= 880;
    const int fixed = 392 + (versions_->isVisible() ? 44 : 0) + (withBanner ? 110 : 0);
    const int h = std::clamp(height() - fixed, 220, 560);
    cover_->setFixedSize(int(h / 1.414), h);
    if (!withBanner) {
        banner_->hide();
        return;
    }
    const int w = std::max(200, detailContent_->width() - 40);
    banner_->setPixmap(b.scaled(w, 100, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    banner_->show();
}

void HomePage::focusCover() {
    if (primary_->isEnabled()) primary_->setFocus(Qt::OtherFocusReason);
    else cover_->setFocus(Qt::OtherFocusReason);
}

void HomePage::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    fitCover();
}

void HomePage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_PageUp) {
        Q_EMIT previousProject();
        return;
    }
    if (e->key() == Qt::Key_PageDown) {
        Q_EMIT nextProject();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
