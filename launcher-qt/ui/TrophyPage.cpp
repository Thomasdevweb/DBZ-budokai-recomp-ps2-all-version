// FR : Page « Trophées ».
#include "ui/TrophyPage.hpp"

#include "ui/SiteWidgets.hpp"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace dbzl::ui {

namespace {
constexpr int kIcon = 84;

QColor gradeColor(TrophyGrade g) {
    switch (g) {
    case TrophyGrade::Bronze: return QColor(0xc9793c);
    case TrophyGrade::Silver: return QColor(0xc3ccd8);
    case TrophyGrade::Gold: return QColor(0xf2bd3a);
    case TrophyGrade::Platinum: return QColor(0x8fd3f5);
    }
    return {};
}

QPainterPath star(QPointF c, qreal r) {
    QPainterPath p;
    for (int i = 0; i < 10; ++i) {
        const qreal a = -M_PI / 2 + i * M_PI / 5, d = i % 2 ? r * 0.42 : r;
        const QPointF q(c.x() + d * std::cos(a), c.y() + d * std::sin(a));
        i ? p.lineTo(q) : p.moveTo(q);
    }
    p.closeSubpath();
    return p;
}

void ball(QPainter& p, QPointF c, qreal r, int stars) {
    QRadialGradient g(c - QPointF(r * 0.35, r * 0.4), r * 1.5);
    g.setColorAt(0, QColor(0xffe08a));
    g.setColorAt(0.45, QColor(0xff9a1f));
    g.setColorAt(1, QColor(0xb04a00));
    p.setBrush(g);
    p.drawEllipse(c, r, r);
    p.setBrush(QColor(0xd2231a));
    for (int i = 0; i < stars; ++i) {
        const qreal a = -M_PI / 2 + i * 2 * M_PI / std::max(1, stars);
        p.drawPath(star(stars == 1 ? c : c + QPointF(std::cos(a), std::sin(a)) * r * 0.45, r * (stars == 1 ? 0.5 : 0.27)));
    }
}

void cup(QPainter& p, const QColor& col) { // on a 100 x 100 field
    p.setPen(QPen(col, 5));
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(20, 26, 24, 26), 90 * 16, 180 * 16);
    p.drawArc(QRectF(56, 26, 24, 26), -90 * 16, 180 * 16);
    p.setPen(Qt::NoPen);
    QPainterPath b;
    b.moveTo(30, 22);
    b.lineTo(70, 22);
    b.cubicTo(70, 50, 62, 58, 54, 61);
    b.lineTo(54, 70);
    b.lineTo(64, 78);
    b.lineTo(36, 78);
    b.lineTo(46, 70);
    b.lineTo(46, 61);
    b.cubicTo(38, 58, 30, 50, 30, 22);
    p.setBrush(col);
    p.drawPath(b);
    p.setBrush(QColor(0xd2231a));
    p.drawPath(star(QPointF(50, 38), 10));
}

void fighter(QPainter& p, qreal x, qreal y, qreal s, const QColor& col) { // head with standing hair, shoulders
    p.setBrush(col);
    QPainterPath h;
    h.moveTo(x - 11 * s, y + 4 * s);
    h.lineTo(x - 17 * s, y - 10 * s);
    h.lineTo(x - 9 * s, y - 8 * s);
    h.lineTo(x - 10 * s, y - 22 * s);
    h.lineTo(x - 1 * s, y - 13 * s);
    h.lineTo(x + 6 * s, y - 25 * s);
    h.lineTo(x + 8 * s, y - 11 * s);
    h.lineTo(x + 17 * s, y - 14 * s);
    h.lineTo(x + 11 * s, y + 4 * s);
    h.quadTo(x + 8 * s, y + 14 * s, x, y + 16 * s);
    h.quadTo(x - 8 * s, y + 14 * s, x - 11 * s, y + 4 * s);
    p.drawPath(h);
    QPainterPath b;
    b.moveTo(x - 24 * s, y + 44 * s);
    b.quadTo(x - 24 * s, y + 20 * s, x - 7 * s, y + 18 * s);
    b.lineTo(x + 7 * s, y + 18 * s);
    b.quadTo(x + 24 * s, y + 20 * s, x + 24 * s, y + 44 * s);
    b.closeSubpath();
    p.drawPath(b);
}

void drawn(QPainter& p, const Trophy& t, int number) {
    const QColor col = gradeColor(t.grade);
    p.setPen(Qt::NoPen);
    // rays behind the picture, one sky per game
    const QColor sky(t.gameId == QLatin1String("budokai1") ? 0x1d4f8f : t.gameId == QLatin1String("budokai2") ? 0x6a2c86 : 0x8f2a1d);
    QRadialGradient g(QPointF(50, 50), 72);
    g.setColorAt(0, sky.lighter(165));
    g.setColorAt(1, sky.darker(190));
    p.fillRect(QRectF(0, 0, 100, 100), g);
    p.setBrush(QColor(255, 255, 255, 26));
    for (int i = 0; i < 12; ++i) {
        const qreal a = i * M_PI / 6;
        p.drawPolygon(QPolygonF{QPointF(50, 50), QPointF(50 + 90 * std::cos(a), 50 + 90 * std::sin(a)), QPointF(50 + 90 * std::cos(a + 0.22), 50 + 90 * std::sin(a + 0.22))});
    }
    if (t.icon == QLatin1String("cup")) cup(p, col);
    else if (t.icon == QLatin1String("team")) {
        fighter(p, 26, 48, 0.8, col.darker(170));
        fighter(p, 74, 48, 0.8, col.darker(170));
        fighter(p, 50, 50, 1.05, col);
    } else if (t.icon == QLatin1String("mode")) { // a door with light behind it
        p.setBrush(QColor(0xfff2b0));
        p.drawRoundedRect(QRectF(30, 18, 40, 62), 20, 20);
        p.setBrush(col.darker(150));
        p.drawPolygon(QPolygonF{QPointF(30, 24), QPointF(50, 32), QPointF(50, 88), QPointF(30, 80)});
        ball(p, QPointF(61, 50), 7, 1);
    } else if (t.icon == QLatin1String("saga")) { // the seven balls
        for (int i = 0; i < 6; ++i) ball(p, QPointF(50 + 27 * std::cos(i * M_PI / 3), 50 + 27 * std::sin(i * M_PI / 3)), 12, 1);
        ball(p, QPointF(50, 50), 12, 4);
    } else if (t.icon == QLatin1String("platinum")) {
        for (int i = 0; i < 7; ++i) {
            const qreal a = M_PI + i * M_PI / 6;
            ball(p, QPointF(50 + 37 * std::cos(a), 55 + 37 * std::sin(a)), 7, 1);
        }
        p.translate(50, 56);
        p.scale(0.82, 0.82);
        p.translate(-50, -50);
        cup(p, col);
    } else ball(p, QPointF(50, 50), 30, 1 + number % 7); // story: one of the seven balls
}
} // namespace

QString gradeLabel(TrophyGrade g) {
    switch (g) {
    case TrophyGrade::Bronze: return QStringLiteral("Bronze");
    case TrophyGrade::Silver: return QStringLiteral("Argent");
    case TrophyGrade::Gold: return QStringLiteral("Or");
    case TrophyGrade::Platinum: return QStringLiteral("Platine");
    }
    return {};
}

QPixmap trophyPixmap(const Trophy& t, const QString& image, bool obtained, int size) {
    QImage im(size, size, QImage::Format_ARGB32_Premultiplied);
    im.fill(Qt::transparent);
    {
        QPainter p(&im);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.scale(size / 100.0, size / 100.0);
        QPainterPath clip;
        clip.addRect(QRectF(3, 3, 94, 94));
        p.save();
        p.setClipPath(clip);
        const QPixmap own = image.isEmpty() ? QPixmap() : QPixmap(image);
        if (own.isNull()) {
            int n = 0; // the same ball every time, different from one trophy to the next
            for (const QChar c : t.id) n += c.unicode();
            drawn(p, t, n);
        } else { // whole picture, never stretched
            const QSizeF s = QSizeF(own.size()).scaled(QSizeF(100, 100), Qt::KeepAspectRatioByExpanding);
            p.drawPixmap(QRectF(50 - s.width() / 2, 50 - s.height() / 2, s.width(), s.height()), own, QRectF(own.rect()));
        }
        p.restore();
        p.setBrush(Qt::NoBrush); // flat frame of the grade's colour between two ink lines (DEC-204)
        p.setPen(QPen(QColor(0x120e26), 12, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.drawRect(QRectF(6, 6, 88, 88));
        p.setPen(QPen(gradeColor(t.grade), 5, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.drawRect(QRectF(6, 6, 88, 88));
    }
    if (obtained) return QPixmap::fromImage(im);
    for (int y = 0; y < size; ++y) {
        auto* l = reinterpret_cast<QRgb*>(im.scanLine(y));
        for (int x = 0; x < size; ++x) {
            const int v = qGray(l[x]) * 55 / 100;
            l[x] = qRgba(v, v, v, qAlpha(l[x]));
        }
    }
    return QPixmap::fromImage(im);
}

TrophyPage::TrophyPage(const AssetManager& assets, const GameCatalog& catalog, const DataLayout& layout, QWidget* parent)
    : QWidget(parent), assets_(assets), catalog_(catalog), layout_(layout), trophies_(TrophyManager::builtin()) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 24, 40, 20);
    root->setSpacing(10);
    auto* title = new PageTitle(QStringLiteral("Trophées"));
    root->addWidget(title);
    auto* tabs = new QHBoxLayout;
    for (const QString& id : trophies_.games()) {
        QString name = id;
        for (const CatalogVersion& v : catalog_.versions())
            if (v.gameId == id) {
                name = v.title;
                break;
            }
        name.remove(QStringLiteral("Dragon Ball Z: "));
        auto* b = new SlantButton(name == QStringLiteral("Budokai") ? QStringLiteral("Budokai 1") : name);
        b->setObjectName(QStringLiteral("trophyTab"));
        b->setProperty("game", id);
        b->setCheckable(true);
        connect(b, &QPushButton::clicked, this, [this, id] { showGame(id); });
        tabs->addWidget(b);
        tabs_ << b;
    }
    tabs->addStretch(1);
    root->addLayout(tabs);
    auto* head = new QHBoxLayout;
    summary_ = new QLabel;
    summary_->setWordWrap(true);
    bar_ = new GaugeBar;
    bar_->setMinimumWidth(320);
    head->addWidget(summary_, 1);
    head->addWidget(bar_);
    root->addLayout(head);
    list_ = new QListWidget;
    list_->setIconSize(QSize(kIcon, kIcon));
    list_->setWordWrap(true);
    list_->setSpacing(2);
    list_->setUniformItemSizes(false);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    root->addWidget(list_, 1);
    auto* bottom = new QHBoxLayout;
    auto* note = new QLabel(QStringLiteral("Le jeu enregistre les trophées pendant la partie, toutes versions d'un même jeu réunies."));
    note->setObjectName(QStringLiteral("muted"));
    note->setWordWrap(true);
    auto* back = new SlantButton(QStringLiteral("Retour"));
    bottom->addWidget(note, 1);
    bottom->addStretch();
    bottom->addWidget(back);
    root->addLayout(bottom);
    connect(back, &QPushButton::clicked, this, &TrophyPage::back);
}

void TrophyPage::showGame(const QString& gameId) {
    const QStringList games = trophies_.games();
    if (games.isEmpty()) return;
    const bool same = game_ == gameId;
    const int row = same ? list_->currentRow() : 0;
    game_ = games.contains(gameId) ? gameId : games.first(); // Infinite World has none
    for (QPushButton* b : tabs_) b->setChecked(b->property("game").toString() == game_);
    const auto won = trophies_.obtained(game_, catalog_, layout_);
    QList<Trophy> l = trophies_.of(game_);
    // the platinum first, as on a console
    std::stable_sort(l.begin(), l.end(), [](const Trophy& a, const Trophy& b) { return a.grade == TrophyGrade::Platinum && b.grade != TrophyGrade::Platinum; });
    list_->clear();
    int count[4] = {}, total[4] = {};
    for (const Trophy& t : l) {
        const QDateTime when = won.value(t.id);
        ++total[int(t.grade)];
        count[int(t.grade)] += when.isValid();
        const QString state = when.isValid() ? QStringLiteral("Obtenu le %1").arg(QLocale(QLocale::French).toString(when, QStringLiteral("d MMMM yyyy à HH:mm")))
                                             : QStringLiteral("À obtenir");
        const QPixmap pm = trophyPixmap(t, assets_.trophyIcon(t.id), when.isValid(), kIcon);
        QIcon icon(pm);
        icon.addPixmap(pm, QIcon::Selected); // not tinted when selected
        auto* it = new QListWidgetItem(icon,
                                       QStringLiteral("%1\n%2\n%3 · %4").arg(t.name, t.text, gradeLabel(t.grade), state));
        it->setData(Qt::UserRole, t.id);
        if (!when.isValid()) it->setForeground(palette().placeholderText());
        list_->addItem(it);
    }
    list_->setCurrentRow(std::clamp(row, 0, std::max(0, list_->count() - 1)));
    QStringList parts;
    for (const TrophyGrade g : {TrophyGrade::Platinum, TrophyGrade::Gold, TrophyGrade::Silver, TrophyGrade::Bronze})
        parts << QStringLiteral("<span style='color:%1'>●</span> %2 %3/%4").arg(gradeColor(g).name(), gradeLabel(g)).arg(count[int(g)]).arg(total[int(g)]);
    summary_->setText(parts.join(QStringLiteral(" &nbsp;&nbsp; ")));
    bar_->setRange(0, int(l.size()));
    bar_->setValue(int(won.size()));
    bar_->setFormat(QStringLiteral("%1 / %2").arg(won.size()).arg(l.size()));
}

void TrophyPage::step(int delta) {
    const QStringList games = trophies_.games();
    const int i = int(games.indexOf(game_));
    if (i >= 0) showGame(games[(i + delta + games.size()) % games.size()]);
}

void TrophyPage::focusList() { list_->setFocus(Qt::OtherFocusReason); }

void TrophyPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_Back) {
        Q_EMIT back();
        return;
    }
    if (e->key() == Qt::Key_PageUp || e->key() == Qt::Key_PageDown) {
        step(e->key() == Qt::Key_PageUp ? -1 : 1);
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
