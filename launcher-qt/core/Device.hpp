// FR : Adaptation du lanceur à l'appareil (écran, processeur, mémoire) : PC, Steam Deck, téléphone, tablette (DEC-205).
#pragma once

#include <QSize>
#include <QString>

namespace dbzl::device {

// Interface size, in percent, for a screen given in the system's own points
// (its display scaling already counted). A computer: 100 from 1000x640 up to
// 1439 points high, larger on a screen left at 100 % (4K, television), smaller
// on one that could not show the pages. A phone or a tablet (Android's dp):
// the pages made for 900x450 points fit, whatever the resolution.
int autoScalePercent(QSize points, bool android);

// First size of the game's window on a computer: 4:3, four fifths of the
// screen's height, 1440x1080 when the screen is unknown.
QSize gameWindow(QSize screenPixels);

// Screen of this machine in pixels, kept for GameRunner (empty: unknown)
void setScreen(QSize pixels);
QSize screen();

} // namespace dbzl::device
