// FR : Petites fonctions d'affichage partagées.
#include "ui/AppContext.hpp"

#include <QLocale>

namespace dbzl::ui {

QString humanSize(qint64 bytes) {
    if (bytes < 0) return QStringLiteral("—");
    static const char* units[] = {"o", "Ko", "Mo", "Go", "To"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    return u == 0 ? QStringLiteral("%1 o").arg(bytes)
                  : QStringLiteral("%1 %2").arg(QLocale(QLocale::French).toString(v, 'f', v < 10 ? 2 : 1), QString::fromLatin1(units[u]));
}

QString stateLabel(ProjectState s) {
    switch (s) {
    case ProjectState::Registered: return QStringLiteral("ISO vérifiée, à décompiler");
    case ProjectState::Decompiling: return QStringLiteral("décompilation interrompue");
    case ProjectState::Decompiled: return QStringLiteral("prêt à jouer");
    case ProjectState::Failed: return QStringLiteral("échec de la décompilation");
    }
    return {};
}

} // namespace dbzl::ui
