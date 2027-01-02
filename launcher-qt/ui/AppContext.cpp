// FR : Petites fonctions d'affichage partagées.
#include "ui/AppContext.hpp"

#include "core/Lang.hpp"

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
    return u == 0 ? TR("%1 o").arg(bytes)
                  : QStringLiteral("%1 %2").arg(languageLocale().toString(v, 'f', v < 10 ? 2 : 1), translated(QString::fromLatin1(units[u])));
}

QString stateLabel(ProjectState s) {
    switch (s) {
    case ProjectState::Registered: return TR("ISO vérifiée, à décompiler");
    case ProjectState::Decompiling: return TR("décompilation interrompue");
    case ProjectState::Decompiled: return TR("prêt à jouer");
    case ProjectState::Failed: return TR("échec de la décompilation");
    }
    return {};
}

} // namespace dbzl::ui
