// FR : Vérifications du kit de mod HD (nom, taille, proportions, facteur, transparence).
#include "hd_check.h"

#include "../mod_store.h"

#include <cmath>

const std::vector<HdTarget>& hdTargets() {
    static const std::vector<HdTarget> t = {
        {"SLPS-25174", "budokai1", "Budokai 1 — Japon (SLPS-25174)", true},
        {"SLUS-20591", "budokai1", "Budokai 1 — États-Unis (SLUS-20591)", true},
        {"SLES-51233", "budokai1", "Budokai 1 — Europe (SLES-51233)", true},
        {"SLKA-25046", "budokai1", "Budokai 1 — Corée (SLKA-25046)", false},
        {"SLPS-25330", "budokai2", "Budokai 2 — Japon (SLPS-25330)", false},
        {"SLUS-20779", "budokai2", "Budokai 2 — États-Unis (SLUS-20779)", false},
        {"SLES-51839", "budokai2", "Budokai 2 — Europe (SLES-51839)", false},
        {"SLPS-25460", "budokai3", "Budokai 3 — Japon (SLPS-25460)", false},
        {"SLUS-20998", "budokai3", "Budokai 3 — États-Unis (SLUS-20998)", false},
        {"SLUS-21123", "budokai3", "Budokai 3 — États-Unis, Greatest Hits (SLUS-21123)", false},
        {"SLES-52730", "budokai3", "Budokai 3 — Europe (SLES-52730)", false},
        {"SLES-53346", "budokai3", "Budokai 3 — Europe, Collector (SLES-53346)", false},
        {"", "all", "Toutes les versions (pas de jeu indiqué dans mod.json)", true},
    };
    return t;
}

QString hdModId(const HdTarget& t, const QString& name) {
    QString s = QString::fromLatin1(t.game);
    if (*t.serial) s += QLatin1Char('-') + QString::fromLatin1(t.serial).remove(QLatin1Char('-'));
    return ModStore::makeId(s + QLatin1Char('-') + name);
}

bool hdParseName(const QString& fileName, quint64* name) {
    QString base = fileName.section(QLatin1Char('/'), -1);
    if (!base.endsWith(QLatin1String(".png"), Qt::CaseInsensitive)) return false;
    base.chop(4);
    if (base.size() < 16) return false;
    quint64 v = 0;
    for (int i = 0; i < 16; ++i) {
        const QChar c = base[i];
        int d;
        if (c >= QLatin1Char('0') && c <= QLatin1Char('9')) d = c.unicode() - '0';
        else if (c >= QLatin1Char('a') && c <= QLatin1Char('f')) d = c.unicode() - 'a' + 10;
        else if (c >= QLatin1Char('A') && c <= QLatin1Char('F')) d = c.unicode() - 'A' + 10;
        else return false;
        v = v << 4 | static_cast<quint64>(d);
    }
    if (base.size() > 16) {
        const QChar sep = base[16];
        if (sep != QLatin1Char('_') && sep != QLatin1Char('-') && sep != QLatin1Char(' ') && sep != QLatin1Char('.')) return false;
    }
    if (name) *name = v;
    return true;
}

QString hdNameText(quint64 name) { return QStringLiteral("%1").arg(name, 16, 16, QLatin1Char('0')); }

QString HdCheck::summary() const {
    const QString head = level == HdLevel::Ok ? QStringLiteral("OK") : level == HdLevel::Warning ? QStringLiteral("Avertissement") : QStringLiteral("Refusée");
    return notes.isEmpty() ? head : head + QStringLiteral(" : ") + notes.join(QStringLiteral(" ; "));
}

static bool hasTransparency(const QImage& img) {
    if (!img.hasAlphaChannel()) return false;
    const QImage a = img.convertToFormat(QImage::Format_RGBA8888);
    for (int y = 0; y < a.height(); ++y) {
        const uchar* p = a.constScanLine(y);
        for (int x = 0; x < a.width(); ++x)
            if (p[4 * x + 3] != 255) return true;
    }
    return false;
}

HdCheck hdCheck(const QString& fileName, const QImage& img, const QImage& original) {
    HdCheck c;
    auto warn = [&](const QString& s) {
        c.notes << s;
        if (c.level == HdLevel::Ok) c.level = HdLevel::Warning;
    };
    auto fail = [&](const QString& s) {
        c.notes << s;
        c.level = HdLevel::Error;
    };
    if (!hdParseName(fileName, &c.name)) fail(QStringLiteral("nom invalide : il doit commencer par les 16 chiffres hexadécimaux du nom de la texture (.png)"));
    if (img.isNull()) {
        fail(QStringLiteral("image illisible"));
        return c;
    }
    c.size = img.size();
    if (img.width() > kHdMaxSide || img.height() > kHdMaxSide) fail(QStringLiteral("plus de %1 pixels de côté : le jeu ne la lirait pas").arg(kHdMaxSide));
    if (original.isNull()) {
        warn(QStringLiteral("texture d'origine inconnue (ni sur le disque ouvert ni dans les textures exportées) : taille non vérifiable"));
        return c;
    }
    c.original = original.size();
    const qint64 lhs = static_cast<qint64>(img.width()) * original.height(), rhs = static_cast<qint64>(img.height()) * original.width();
    if (lhs != rhs) {
        fail(QStringLiteral("proportions différentes de l'original (%1×%2) : l'image serait déformée").arg(original.width()).arg(original.height()));
        return c;
    }
    c.factor = static_cast<double>(img.width()) / original.width();
    if (c.factor < 1.0) warn(QStringLiteral("plus petite que l'original (x%1) : perte de détail").arg(c.factor, 0, 'g', 3));
    else if (std::fabs(c.factor - 4.0) > 1e-9) warn(QStringLiteral("agrandie x%1 et non x4").arg(c.factor, 0, 'g', 3));
    if (hasTransparency(original) && !img.hasAlphaChannel()) warn(QStringLiteral("l'original a de la transparence, cette image n'en a pas"));
    return c;
}
