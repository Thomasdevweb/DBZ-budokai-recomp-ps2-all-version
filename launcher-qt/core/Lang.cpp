// FR : Lecture de resources/lang.tsv (une ligne par texte, une colonne par langue).
#include "core/Lang.hpp"

#include <QFile>
#include <QHash>

static void dbzlInitCoreResources() { Q_INIT_RESOURCE(core); }

namespace dbzl {
namespace {
QString g_language = QStringLiteral("fr");
QHash<QString, QString> g_texts; // empty in French

QString unescape(const QByteArray& b) { return QString::fromUtf8(b).replace(QStringLiteral("\\n"), QStringLiteral("\n")); }
} // namespace

QStringList languageCodes() {
    return {QStringLiteral("fr"), QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("it"), QStringLiteral("es"), QStringLiteral("ja")};
}

QStringList languageNames() {
    return {QStringLiteral("Français"), QStringLiteral("English"), QStringLiteral("Deutsch"),
            QStringLiteral("Italiano"), QStringLiteral("Español"), QStringLiteral("日本語")};
}

QString languageFor(const QString& setting) {
    const QStringList codes = languageCodes();
    if (codes.contains(setting)) return setting;
    for (const QString& l : QLocale::system().uiLanguages())
        if (codes.contains(l.left(2))) return l.left(2);
    return QStringLiteral("en");
}

void setLanguage(const QString& code) {
    const qsizetype column = languageCodes().indexOf(code);
    g_texts.clear();
    g_language = QStringLiteral("fr");
    if (column <= 0) return;
    dbzlInitCoreResources();
    QFile f(QStringLiteral(":/dbzl/lang.tsv"));
    if (!f.open(QIODevice::ReadOnly)) return;
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray& line : lines) {
        const QList<QByteArray> cells = line.split('\t');
        if (cells.size() == languageCodes().size()) g_texts.insert(unescape(cells[0]), unescape(cells[column]));
    }
    g_language = code;
}

QString language() { return g_language; }

QLocale languageLocale() { return QLocale(g_language); }

QString translated(const QString& french) { return g_texts.value(french, french); }

} // namespace dbzl
