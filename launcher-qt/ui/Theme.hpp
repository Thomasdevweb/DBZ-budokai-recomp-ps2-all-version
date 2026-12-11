// FR : Thèmes : le style est dans ui/style/*.qss (CSS de Qt), les couleurs dans des $variables façon SCSS.
// launcher.qss is the stylesheet; palette-<theme>.qss declares "$name: value;"
// lines. applyTheme() substitutes the variables (longest name first) and adds
// the player's optional <data>/Library/theme/user.qss at the end. Qt has no
// SCSS compiler: only variables are supported, no nesting or mixins.
#pragma once

#include <QColor>
#include <QHash>
#include <QString>

class QApplication;

namespace dbzl::ui {

// Colours the C++ code needs (painted widgets, rich text), read from the palette.
struct Palette {
    QColor background, surface, surfaceAlt, border, text, muted, accent, accentAlt, onAccent, success, warning, danger, info, primary;
};

QHash<QString, QString> parseVariables(const QString& text); // "$name: value;" -> {name: value}
QString resolveVariables(QString qss, const QHash<QString, QString>& vars);

// userQss: optional extra stylesheet file (may not exist)
void applyTheme(QApplication& app, const QString& theme, const QString& userQss = {});
const Palette& current();
// "#rrggbb" of a palette variable, for rich text ("success", "danger", ...)
QString hex(const char* name);

} // namespace dbzl::ui
