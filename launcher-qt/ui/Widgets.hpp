// FR : Widgets de l'interface : jaquette cliquable animée, texte élidé sans coupure, ligne d'information.
#pragma once

#include "core/Lang.hpp"

#include <QLabel>
#include <QPixmap>
#include <QWidget>

class QPropertyAnimation;

namespace dbzl::ui {

// Global switch for animations (Settings > Interface).
void setAnimationsEnabled(bool on);
bool animationsEnabled();

// Clickable game cover. Shows the player's image (aspect ratio kept, never
// stretched) or a neutral cover drawn from the title. Hover and keyboard /
// gamepad focus lift it with a glow.
class CoverWidget : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal lift READ lift WRITE setLift)
public:
    explicit CoverWidget(QWidget* parent = nullptr);
    // logoPath: drawn on the neutral cover instead of the title
    void setCover(const QString& imagePath, const QString& title, const QString& subtitle, const QString& logoPath = {});
    void setCaption(const QString& caption); // drawn under the cover when the image is the neutral one
    qreal lift() const { return lift_; }
    void setLift(qreal v);
    QSize sizeHint() const override { return {300, 424}; }
    QSize minimumSizeHint() const override { return {150, 212}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return int(w * 1.414); }

Q_SIGNALS:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    void animateTo(qreal v);
    QPixmap image_, logo_;
    QString title_, subtitle_;
    qreal lift_ = 0;
    QPropertyAnimation* anim_ = nullptr;
};

// The play button's text; the arrow is in no font of an Android phone
inline QString playLabel() {
#ifdef Q_OS_ANDROID
    return TR("JOUER");
#else
    return TR("►  JOUER");
#endif
}

// One-line label that elides in the middle instead of being cut (paths, hashes);
// the full text is in the tooltip.
class ElidedLabel : public QLabel {
    Q_OBJECT
public:
    explicit ElidedLabel(QWidget* parent = nullptr, Qt::TextElideMode mode = Qt::ElideMiddle);
    void setFullText(const QString& t);
    const QString& fullText() const { return full_; }
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent*) override;

private:
    void refresh();
    QString full_;
    Qt::TextElideMode mode_;
};

// Fades a widget in (pages, panels) when animations are on.
void fadeIn(QWidget* w, int ms = 220);

} // namespace dbzl::ui
