// FR : Dessin des éléments repris du site OpenDBZDC (DEC-204).
#include "ui/SiteWidgets.hpp"

#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QTimerEvent>

#include <algorithm>
#include <cmath>

namespace dbzl::ui {

namespace {
constexpr qreal kButtonSlant = 0.249; // tan(14 degrees)
constexpr qreal kGaugeSlant = 0.445;  // tan(24 degrees)
constexpr qreal kInk = 3;             // outline
constexpr qreal kRing = 2.5;          // focus ring, outside the outline

QPolygonF slanted(const QRectF& r, qreal slant) {
    const qreal d = r.height() * slant;
    return {QPointF(r.left() + d, r.top()), QPointF(r.right(), r.top()), QPointF(r.right() - d, r.bottom()), QPointF(r.left(), r.bottom())};
}

// the same shape, smaller by n on every side: horizontally the edge is longer
QPolygonF slantedInset(const QRectF& r, qreal slant, qreal n) {
    const qreal side = n * std::sqrt(1 + slant * slant);
    const qreal d = r.height() * slant, k = n * slant;
    return {QPointF(r.left() + d - k + side, r.top() + n), QPointF(r.right() - k - side, r.top() + n),
            QPointF(r.right() - d + k - side, r.bottom() - n), QPointF(r.left() + k + side, r.bottom() - n)};
}

QColor tone(const char* name) { return QColor(hex(name)); }

void outlined(QPainter& p, const QPainterPath& path, const QColor& fill, qreal width) {
    p.setPen(QPen(tone("ink"), width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawPath(path);
}

QFont valueFont(const QWidget* w, int px) {
    QFont f = w->font();
    f.setFamily(QStringLiteral("Kanit"));
    f.setWeight(QFont::Bold);
    f.setItalic(true);
    f.setPixelSize(px);
    return f;
}

// letters of a title: the base letter, and the accent drawn above it
struct TitlePath {
    QPainterPath path;
    qreal width = 0;
};

TitlePath titlePath(const QString& text, int px) {
    QFont big(QStringLiteral("Saiyan Sans"));
    big.setPixelSize(px);
    QFont other(QStringLiteral("Kanit"));
    other.setWeight(QFont::Bold);
    other.setItalic(true);
    other.setPixelSize(int(px * 0.62));
    const QFontMetricsF bm(big), om(other);
    TitlePath t;
    t.path.setFillRule(Qt::WindingFill);
    qreal x = 0;
    bool word = true; // first letter of a word: the font's larger capital
    for (const QChar c : text) {
        const QString d = QString(c).normalized(QString::NormalizationForm_D);
        const QChar base = d.at(0);
        if (c == QLatin1Char(' ')) {
            x += px * 0.22;
            word = true;
            continue;
        }
        const bool letter = (base >= QLatin1Char('a') && base <= QLatin1Char('z')) || (base >= QLatin1Char('A') && base <= QLatin1Char('Z'));
        if (!letter) {
            t.path.addText(x, 0, other, QString(c));
            x += om.horizontalAdvance(c);
            continue;
        }
        QPainterPath g;
        g.addText(0, 0, big, QString(word ? base.toUpper() : base));
        const QRectF b = g.boundingRect();
        if (d.size() > 1) {
            const qreal u = px * 0.10, cx = b.center().x(), y = b.top() - u * 0.5;
            QPolygonF a;
            const char16_t mark = d.at(1).unicode();
            if (mark == 0x0301) a = {QPointF(cx - u * 0.9, y), QPointF(cx + u * 0.4, y - u * 1.5), QPointF(cx + u * 1.8, y - u * 1.2), QPointF(cx + u * 0.5, y)};
            else if (mark == 0x0300) a = {QPointF(cx + u * 0.9, y), QPointF(cx - u * 0.4, y - u * 1.5), QPointF(cx - u * 1.8, y - u * 1.2), QPointF(cx - u * 0.5, y)};
            else if (mark == 0x0302) a = {QPointF(cx - u * 1.6, y), QPointF(cx, y - u * 1.6), QPointF(cx + u * 1.6, y), QPointF(cx, y - u * 0.5)};
            if (!a.isEmpty()) {
                a << a.first();
                g.addPolygon(a);
            }
        }
        t.path.addPath(g.translated(x, 0));
        x += bm.horizontalAdvance(word ? base.toUpper() : base);
        word = false;
    }
    t.width = x;
    return t;
}

} // namespace

// ============================================================== button ==
QSize SlantButton::sizeHint() const {
    const QSize s = QPushButton::sizeHint();
    return {s.width() + int(s.height() * kButtonSlant), s.height()};
}

void SlantButton::enterEvent(QEnterEvent* e) {
    QPushButton::enterEvent(e);
    update();
}

void SlantButton::leaveEvent(QEvent* e) {
    QPushButton::leaveEvent(e);
    update();
}

void SlantButton::paintEvent(QPaintEvent*) {
    const QString role = objectName();
    const bool nav = role == QLatin1String("nav");
    const bool yellow = isChecked() || role == QLatin1String("primary") || role == QLatin1String("installLaunch");
    const bool over = isEnabled() && underMouse();

    QColor fill = tone("ink"), text = tone("inkText");
    if (yellow) {
        fill = tone("primary");
        text = tone("onPrimary");
    }
    if (role == QLatin1String("danger")) text = tone("dangerText");
    if (over) {
        if (nav && !yellow) fill = tone("sky");
        else if (!nav) {
            fill = tone("primaryHover");
            text = tone("onPrimary");
        }
    }
    if (!isEnabled()) {
        fill = tone("disabledBg");
        text = tone("disabledText");
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
    if (isDown()) r.translate(0, 1);
    p.setPen(Qt::NoPen);
    if (hasFocus()) { // keyboard and gamepad: always visible, whatever the button's colour
        p.setBrush(nav ? tone("primary") : tone("focusRing"));
        p.drawPolygon(slanted(r, kButtonSlant));
    }
    if (!nav) {
        p.setBrush(tone("ink"));
        p.drawPolygon(slantedInset(r, kButtonSlant, kRing));
    }
    if (!nav || yellow || over || hasFocus()) {
        p.setBrush(fill);
        p.drawPolygon(slantedInset(r, kButtonSlant, nav ? kRing : kRing + (yellow || over ? kInk : 1)));
    }
    p.setPen(text);
    p.setFont(font());
    p.drawText(r, Qt::AlignCenter | Qt::TextShowMnemonic, this->text());
}

// =============================================================== gauge ==
GaugeBar::GaugeBar(QWidget* parent) : QProgressBar(parent) { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }

bool GaugeBar::thin() const { return objectName() == QLatin1String("thin") || !isTextVisible(); }

int GaugeBar::valueWidth() const {
    if (thin()) return 0;
    const QFontMetrics fm(valueFont(this, 24));
    // room for the longest value, so that the gauge does not move
    const QString longest = format().contains(QLatin1Char('%')) ? QStringLiteral("100,0 %") : text();
    return std::max(fm.horizontalAdvance(longest), fm.horizontalAdvance(text())) + 18;
}

QSize GaugeBar::sizeHint() const { return {thin() ? 160 : 180 + valueWidth(), thin() ? 18 : 34}; }
QSize GaugeBar::minimumSizeHint() const { return {thin() ? 60 : 80 + valueWidth(), sizeHint().height()}; }

void GaugeBar::timerEvent(QTimerEvent* e) {
    if (e->timerId() != timer_) return QProgressBar::timerEvent(e);
    busy_ = (busy_ + 2) % 130;
    update();
}

void GaugeBar::paintEvent(QPaintEvent*) {
    const bool unknown = minimum() == maximum();
    if (unknown && !timer_ && animationsEnabled()) timer_ = startTimer(40);
    if (!unknown && timer_) {
        killTimer(timer_);
        timer_ = 0;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -valueWidth() - 0.5, -0.5);
    const qreal white = thin() ? 1.5 : 2, ink = thin() ? 2 : 3;
    p.setPen(Qt::NoPen);
    p.setBrush(tone("focusRing"));
    p.drawPolygon(slanted(r, kGaugeSlant));
    p.setBrush(tone("ink"));
    p.drawPolygon(slantedInset(r, kGaugeSlant, white));
    const QPolygonF hole = slantedInset(r, kGaugeSlant, white + ink);
    p.setBrush(tone("gaugeEmpty"));
    p.drawPolygon(hole);

    const QRectF b = hole.boundingRect();
    qreal from = 0, to = 0;
    if (unknown) {
        from = timer_ ? std::max(0, busy_ - 30) / 100.0 : 0;
        to = timer_ ? std::min(100, busy_) / 100.0 : 1;
    } else to = qreal(std::clamp(value(), minimum(), maximum()) - minimum()) / (maximum() - minimum());
    if (to > from) {
        const qreal d = b.height() * kGaugeSlant, w = b.width() - d;
        const QPolygonF full{QPointF(b.left() + d + w * from, b.top()), QPointF(b.left() + d + w * to, b.top()),
                             QPointF(b.left() + w * to, b.bottom()), QPointF(b.left() + w * from, b.bottom())};
        QPainterPath clip;
        clip.addPolygon(full);
        p.save();
        p.setClipPath(clip);
        p.fillRect(QRectF(b.left(), b.top(), b.width(), b.height()), tone("gaugeLow"));
        p.fillRect(QRectF(b.left(), b.top(), b.width(), b.height() * 0.62), tone("primary"));
        p.fillRect(QRectF(b.left(), b.top(), b.width(), b.height() * 0.28), tone("gaugeLight"));
        p.restore();
    }
    if (thin() || unknown) return;
    const QFont f = valueFont(this, 24);
    const QFontMetricsF fm(f);
    QPainterPath t;
    t.addText(width() - fm.horizontalAdvance(text()) - 5, (height() + fm.capHeight()) / 2, f, text());
    outlined(p, t, tone("primary"), 5);
}

// =============================================================== title ==
PageTitle::PageTitle(const QString& text, QWidget* parent) : QLabel(text, parent) {
    setObjectName(QStringLiteral("pageTitle"));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

QSize PageTitle::sizeHint() const { return {int(titlePath(text(), px_).width) + 12, px_ * 5 / 4}; }
QSize PageTitle::minimumSizeHint() const { return {60, px_ * 5 / 4}; }

void PageTitle::setSmall(bool on) {
    px_ = on ? 32 : 46;
    updateGeometry();
    update();
}

void PageTitle::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const TitlePath t = titlePath(text(), px_);
    const qreal fit = std::min<qreal>(1, (width() - 12) / std::max<qreal>(1, t.width));
    p.translate(5, height() - px_ / 5);
    p.scale(fit, fit);
    outlined(p, t.path, tone("title"), px_ * 0.15);
}

// ================================================================= sky ==
void SkyWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    if (hex("skyPicture") != hex("sky")) { // light theme: a plain colour
        p.fillRect(rect(), tone("bg"));
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const QSize want = (QSizeF(size()) * dpr).toSize();
    if (scaled_.size() != want) {
        static const QPixmap sky(QStringLiteral(":/dbzl/style/img/sky.jpg"));
        const QPixmap s = sky.scaled(want, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        scaled_ = s.copy(QRect((s.width() - want.width()) / 2, (s.height() - want.height()) / 2, want.width(), want.height()));
        scaled_.setDevicePixelRatio(dpr);
    }
    p.drawPixmap(0, 0, scaled_);
}

} // namespace dbzl::ui
