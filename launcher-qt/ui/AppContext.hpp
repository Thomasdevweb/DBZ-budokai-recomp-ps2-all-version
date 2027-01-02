// FR : Objets du cœur partagés par les pages de l'interface.
#pragma once

#include "core/AssetManager.hpp"
#include "core/DataLayout.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"
#include "core/SettingsManager.hpp"
#include "core/SiteAccount.hpp"
#include "core/Toolchain.hpp"

#include <QString>

namespace dbzl::ui {

struct AppContext {
    DataLayout layout;
    SettingsManager settings;
    GameManager games;
    GameCatalog catalog;
    AssetManager assets;
    Toolchain tools;
    SiteAccount account;
    QString siteUrl; // DEC-217, set by main(); empty: the launcher never talks to the site
    QString toolsError; // non-empty: decompile / play impossible (shown, never hidden)

    explicit AppContext(const DataLayout& l)
        : layout(l), settings(l.settingsFile()), games(l), catalog(GameCatalog::builtin()), assets(l), account(l.library() + QStringLiteral("/site.json")) {}

    QString hashCache() const {
        return settings.boolValue(QStringLiteral("performance/cacheEnabled")) ? layout.cache() + QStringLiteral("/sha256.json") : QString();
    }
};

QString humanSize(qint64 bytes);
QString stateLabel(ProjectState s);

} // namespace dbzl::ui
