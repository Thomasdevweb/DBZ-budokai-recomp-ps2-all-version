// FR : Jaquette animée, texte élidé, fondu.
#include "ui/Widgets.hpp"

#include "core/Lang.hpp"

#include "ui/Theme.hpp"

#include <QEnterEvent>
#include <QImageReader>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QVariantAnimation>

namespace dbzl::ui {

namespace {
bool g_animations = true;
}

void setAnimationsEnabled(bool on) { g_animations = on; }
bool animationsEnabled() { return g_animations; }

CoverWidget::CoverWidget(QWidget* parent) : QWidget(parent) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Preferred);
    sp.setHeightForWidth(true);
    setSizePolicy(sp);
    setAccessibleName(TR("Jaquette du jeu : ouvrir le menu"));
}

void CoverWidget::setCover(const QString& imagePath, const QString& title, const QString& subtitle, const QString& logoPath) {
    image_ = QPixmap();
    logo_ = logoPath.isEmpty() ? QPixmap() : QPixmap(logoPath);
    if (!imagePath.isEmpty()) {
        QImageReader r(imagePath);
        r.setAutoTransform(true);
        // keep memory bounded: big scans are reduced once, on load
        const QSize sz = r.size();
        if (sz.isValid() && (sz.width() > 1600 || sz.height() > 1600)) r.setScaledSize(sz.scaled(1600, 1600, Qt::KeepAspectRatio));
        image_ = QPixmap::fromImage(r.read());
    }
    title_ = title;
    subtitle_ = subtitle;
    update();
}

void CoverWidget::setCaption(const QString& caption) {
    subtitle_ = caption;
    update();
}

void CoverWidget::setLift(qreal v) {
    lift_ = v;
    update();
}

void CoverWidget::animateTo(qreal v) {
    if (!animationsEnabled()) {
        setLift(v);
        return;
    }
    if (!anim_) {
        anim_ = new QPropertyAnimation(this, "lift", this);
        anim_->setDuration(180);
        anim_->setEasingCurve(QEasingCurve::OutCubic);
    }
    anim_->stop();
    anim_->setStartValue(lift_);
    anim_->setEndValue(v);
    anim_->start();
}

void CoverWidget::enterEvent(QEnterEvent*) { animateTo(1.0); }
void CoverWidget::leaveEvent(QEvent*) { animateTo(hasFocus() ? 1.0 : 0.0); }
void CoverWidget::focusInEvent(QFocusEvent*) { animateTo(1.0); }
void CoverWidget::focusOutEvent(QFocusEvent*) { animateTo(underMouse() ? 1.0 : 0.0); }

void CoverWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (rect().contains(e->position().toPoint()) && e->button() == Qt::LeftButton) Q_EMIT clicked();
}

void CoverWidget::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) {
        Q_EMIT clicked();
        return;
    }
    QWidget::keyPressEvent(e);
}

void CoverWidget::paintEvent(QPaintEvent*) {
    const Palette& pal = current();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    // cover rectangle: DVD case ratio 1 : 1.414, centred, shrinks a little at rest to leave room for the lift
    const qreal margin = 18;
    QRectF area = QRectF(rect()).adjusted(margin, margin, -margin, -margin);
    qreal w = area.width(), h = w * 1.414;
    if (h > area.height()) {
        h = area.height();
        w = h / 1.414;
    }
    const qreal scale = 0.96 + 0.04 * lift_;
    w *= scale;
    h *= scale;
    QRectF r(area.center().x() - w / 2, area.center().y() - h / 2 - 6 * lift_, w, h);
    const qreal radius = std::max<qreal>(8, w * 0.035);

    // glow
    for (int i = 6; i >= 1; --i) {
        QColor g = pal.accent;
        g.setAlphaF(float(0.05 * lift_ * (7 - i) / 6.0));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(r.adjusted(-i * 2.5, -i * 2.5, i * 2.5, i * 2.5), radius + i * 2.5, radius + i * 2.5);
    }
    // shadow
    QColor sh(0, 0, 0, 110);
    p.setBrush(sh);
    p.drawRoundedRect(r.translated(0, 8 + 6 * lift_), radius, radius);

    QPainterPath clip;
    clip.addRoundedRect(r, radius, radius);
    p.save();
    p.setClipPath(clip);
    if (!image_.isNull()) {
        // cover fill (crop the overflow, never stretch)
        const QSizeF s = QSizeF(image_.size()).scaled(r.size(), Qt::KeepAspectRatioByExpanding);
        const QRectF dst(r.center().x() - s.width() / 2, r.center().y() - s.height() / 2, s.width(), s.height());
        p.drawPixmap(dst, image_, QRectF(image_.rect()));
    } else {
        // neutral cover drawn from the title (no copyrighted artwork shipped)
        QLinearGradient g(r.topLeft(), r.bottomRight());
        g.setColorAt(0, QColor(0x1b2a4a));
        g.setColorAt(0.55, QColor(0x2d1a3a));
        g.setColorAt(1, QColor(0x5a2a0a));
        p.fillRect(r, g);
        // energy rings
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 5; ++i) {
            QColor ring = pal.accent;
            ring.setAlphaF(float(0.10 - i * 0.015));
            p.setBrush(ring);
            const qreal d = w * (0.55 + i * 0.22);
            p.drawEllipse(QPointF(r.center().x(), r.top() + h * 0.42), d / 2, d / 2);
        }
        // top band
        const QRectF band(r.left(), r.top(), w, h * 0.075);
        p.fillRect(band, QColor(0, 0, 0, 120));
        QFont bf = font();
        bf.setBold(true);
        bf.setPixelSize(std::max(9, int(band.height() * 0.45)));
        bf.setLetterSpacing(QFont::AbsoluteSpacing, 2);
        p.setFont(bf);
        p.setPen(QColor(255, 255, 255, 220));
        p.drawText(band.adjusted(w * 0.05, 0, -w * 0.05, 0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("PlayStation 2"));
        // title
        QFont tf = font();
        tf.setBold(true);
        tf.setPixelSize(std::max(12, int(w * 0.095)));
        p.setFont(tf);
        p.setPen(QColor(0xfff3e0));
        const QRectF tr(r.left() + w * 0.08, r.top() + h * 0.60, w * 0.84, h * 0.24);
        if (!logo_.isNull()) { // the version's logo in the middle, never stretched
            const QSizeF s = QSizeF(logo_.size()).scaled(QSizeF(w * 0.88, h * 0.42), Qt::KeepAspectRatio);
            p.drawPixmap(QRectF(r.center().x() - s.width() / 2, r.top() + h * 0.45 - s.height() / 2, s.width(), s.height()), logo_, QRectF(logo_.rect()));
        } else p.drawText(tr, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, title_.isEmpty() ? TR("Ajoutez votre ISO") : title_);
        QFont sf = font();
        sf.setPixelSize(std::max(10, int(w * 0.045)));
        p.setFont(sf);
        p.setPen(QColor(255, 255, 255, 170));
        p.drawText(QRectF(r.left() + w * 0.08, r.top() + h * 0.86, w * 0.84, h * 0.1), Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextWordWrap,
                   subtitle_);
    }
    p.restore();
    // border
    QColor border = lift_ > 0.01 ? pal.accent : pal.border;
    border.setAlphaF(float(0.5 + 0.5 * lift_));
    p.setPen(QPen(border, 1.5 + 1.5 * lift_));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, radius, radius);
}

ElidedLabel::ElidedLabel(QWidget* parent, Qt::TextElideMode mode) : QLabel(parent), mode_(mode) {
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setTextInteractionFlags(Qt::TextSelectableByMouse);
}

void ElidedLabel::setFullText(const QString& t) {
    full_ = t;
    setToolTip(t);
    refresh();
}

QSize ElidedLabel::minimumSizeHint() const { return {40, QLabel::minimumSizeHint().height()}; }

void ElidedLabel::resizeEvent(QResizeEvent* e) {
    QLabel::resizeEvent(e);
    refresh();
}

void ElidedLabel::refresh() { setText(fontMetrics().elidedText(full_, mode_, std::max(10, width() - 2))); }

void fadeIn(QWidget* w, int ms) {
    if (!animationsEnabled() || !w) return;
    // a veil over the page, not QGraphicsOpacityEffect: with an interface size
    // that is not a whole number, that one cuts the page's left and top edges
    class Veil : public QWidget {
    public:
        using QWidget::QWidget;
        qreal alpha = 0.7;

    protected:
        void paintEvent(QPaintEvent*) override {
            QColor c = current().background;
            c.setAlphaF(float(alpha));
            QPainter(this).fillRect(rect(), c);
        }
    };
    auto* veil = new Veil(w);
    veil->setAttribute(Qt::WA_TransparentForMouseEvents);
    veil->resize(w->size());
    veil->show();
    veil->raise();
    auto* a = new QVariantAnimation(veil);
    a->setDuration(ms);
    a->setStartValue(0.7);
    a->setEndValue(0.0);
    a->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(a, &QVariantAnimation::valueChanged, veil, [veil](const QVariant& v) {
        veil->alpha = v.toReal();
        veil->update();
    });
    QObject::connect(a, &QVariantAnimation::finished, veil, &QObject::deleteLater);
    a->start();
}

} // namespace dbzl::ui
