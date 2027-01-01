// FR : Calculs d'adaptation à l'appareil (purs, testés).
#include "core/Device.hpp"

#include <algorithm>

namespace dbzl::device {

namespace {
QSize g_screen;
}

int autoScalePercent(QSize points, bool android) {
    const int w = std::max(points.width(), points.height()), h = std::min(points.width(), points.height());
    if (h <= 0) return android ? 80 : 100;
    if (android) return std::clamp(std::min(h * 100 / 450, w * 100 / 900), 50, 100);
    if (points.height() >= 1440) return std::min(points.height() * 100 / 1080 / 25 * 25, 300);
    return std::clamp(std::min(points.width() * 100 / 1000, points.height() * 100 / 640), 60, 100);
}

QSize gameWindow(QSize px) {
    if (px.isEmpty()) return {1440, 1080};
    // four fifths of the height, a multiple of 24 lines; never wider than the screen
    const int h = std::max(480, std::min(px.height() * 4 / 5, px.width() * 3 / 4) / 24 * 24);
    return {h * 4 / 3, h};
}

void setScreen(QSize pixels) { g_screen = pixels; }
QSize screen() { return g_screen; }

} // namespace dbzl::device
