// FR : Éléments repris du site OpenDBZDC (DEC-204) : boutons inclinés, barre de vie, titres, fond de ciel.
#pragma once

#include <QLabel>
#include <QProgressBar>
#include <QPushButton>

namespace dbzl::ui {

// Slanted button with a thick ink outline. Its role is its objectName:
// primary / installLaunch / checked ones are yellow, nav ones have no outline,
// the others are ink. Sizes and fonts still come from launcher.qss.
class SlantButton : public QPushButton {
public:
    using QPushButton::QPushButton;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
};

// The fighting game's life gauge, its value written beside it. An objectName
// of "thin" or setTextVisible(false) leaves the value out.
class GaugeBar : public QProgressBar {
public:
    explicit GaugeBar(QWidget* parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void timerEvent(QTimerEvent*) override;

private:
    bool thin() const;
    int valueWidth() const;
    int busy_ = 0;
    int timer_ = 0;
};

// Page title in the series' letters, yellow with an ink outline, on one line.
// The font only has A to Z: accents are drawn, other characters use Kanit.
class PageTitle : public QLabel {
public:
    explicit PageTitle(const QString& text = {}, QWidget* parent = nullptr);
    void setSmall(bool on); // a phone
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    int px_ = 46;
};

// The window's background: the site's sky, never stretched out of proportion.
class SkyWidget : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QPixmap scaled_;
};

} // namespace dbzl::ui
