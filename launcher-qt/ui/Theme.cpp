// FR : Chargement des feuilles de style QSS et résolution des $variables.
#include "ui/Theme.hpp"

#include "core/Logger.hpp"

#include <QApplication>
#include <QFile>
#include <QPalette>
#include <QRegularExpression>

#include <algorithm>

static void dbzlInitUiResources() { Q_INIT_RESOURCE(ui); }

namespace dbzl::ui {

namespace {
Palette g_current;
QHash<QString, QString> g_vars;

QString readText(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(f.readAll());
}

QColor color(const QHash<QString, QString>& v, const char* name, const char* fallback) {
    const QColor c(v.value(QString::fromLatin1(name), QString::fromLatin1(fallback)));
    return c.isValid() ? c : QColor(QString::fromLatin1(fallback));
}
} // namespace

QHash<QString, QString> parseVariables(const QString& text) {
    QHash<QString, QString> out;
    // comments first, then "$name: value;"
    QString t = text;
    t.remove(QRegularExpression(QStringLiteral("/\\*.*?\\*/"), QRegularExpression::DotMatchesEverythingOption));
    static const QRegularExpression re(QStringLiteral("\\$([A-Za-z_][A-Za-z0-9_-]*)\\s*:\\s*([^;]+);"));
    for (auto it = re.globalMatch(t); it.hasNext();) {
        const auto m = it.next();
        out.insert(m.captured(1), m.captured(2).trimmed());
    }
    return out;
}

QString resolveVariables(QString qss, const QHash<QString, QString>& vars) {
    QStringList names = vars.keys();
    // "$accentAlt" before "$accent"
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& n : names) qss.replace(QLatin1Char('$') + n, vars.value(n));
    static const QRegularExpression left(QStringLiteral("\\$[A-Za-z_][A-Za-z0-9_-]*"));
    const auto m = left.match(qss);
    if (m.hasMatch()) Logger::instance().warning(QStringLiteral("theme"), QStringLiteral("variable inconnue %1").arg(m.captured(0)));
    return qss;
}

void applyTheme(QApplication& app, const QString& theme, const QString& userQss) {
    dbzlInitUiResources();
    const QString name = theme == QStringLiteral("light") ? QStringLiteral("light") : QStringLiteral("dark");
    g_vars = parseVariables(readText(QStringLiteral(":/dbzl/style/palette-%1.qss").arg(name)));
    const QHash<QString, QString>& v = g_vars;
    g_current = {color(v, "bg", "#0f1116"),      color(v, "surface", "#171a20"), color(v, "surfaceAlt", "#1d2129"),
                 color(v, "border", "#282d36"),  color(v, "text", "#edf0f4"),    color(v, "muted", "#929baa"),
                 color(v, "accent", "#ff8b24"),  color(v, "accentAlt", "#ffb36b"), color(v, "onAccent", "#1a0e02"),
                 color(v, "success", "#52e37b"), color(v, "warning", "#f5c04e"), color(v, "danger", "#ff4f5e"),
                 color(v, "info", "#00a9f4"),    color(v, "primary", "#00a9f4")};

    QString qss = readText(QStringLiteral(":/dbzl/style/launcher.qss"));
    if (!userQss.isEmpty()) {
        const QString extra = readText(userQss);
        if (!extra.isEmpty()) {
            qss += QStringLiteral("\n/* user.qss */\n") + extra;
            Logger::instance().info(QStringLiteral("theme"), QStringLiteral("feuille personnelle ajoutée : %1").arg(userQss));
        }
    }

    QPalette qp = app.palette();
    qp.setColor(QPalette::Window, g_current.background);
    qp.setColor(QPalette::WindowText, g_current.text);
    qp.setColor(QPalette::Base, g_current.surfaceAlt);
    qp.setColor(QPalette::Text, g_current.text);
    qp.setColor(QPalette::Button, g_current.surfaceAlt);
    qp.setColor(QPalette::ButtonText, g_current.text);
    qp.setColor(QPalette::Highlight, g_current.primary);
    qp.setColor(QPalette::HighlightedText, g_current.background);
    qp.setColor(QPalette::PlaceholderText, g_current.muted);
    app.setPalette(qp);
    app.setStyleSheet(resolveVariables(qss, g_vars));
}

const Palette& current() { return g_current; }

QString hex(const char* name) {
    const QColor c(g_vars.value(QString::fromLatin1(name)));
    return c.isValid() ? c.name() : QStringLiteral("#888888");
}

} // namespace dbzl::ui
