// FR : Trophées (DEC-194) : définitions (resources/trophies.json) et ceux obtenus (save/<version>/trophies.txt, écrit par le jeu).
// The game writes one file per installed version; a trophy counts for its game
// whichever version it was won on. The platinum is not written by the game:
// it is obtained when every other trophy of its game is.
#pragma once

#include "core/DataLayout.hpp"
#include "core/GameCatalog.hpp"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>

#include <optional>

namespace dbzl {

enum class TrophyGrade { Bronze, Silver, Gold, Platinum };

struct Trophy {
    QString id;     // "b1_saga_namek"
    QString gameId; // "budokai1"
    TrophyGrade grade = TrophyGrade::Bronze;
    QString icon;   // what is drawn without an image: story, saga, cup, team, mode, platinum
    QString name, text;
};

class TrophyManager {
public:
    // The list compiled into the launcher (:/dbzl/trophies.json).
    static TrophyManager builtin();
    static std::optional<TrophyManager> fromJson(const QByteArray& json, QString* error = nullptr);

    const QList<Trophy>& all() const { return all_; }
    QList<Trophy> of(const QString& gameId) const;
    QStringList games() const; // games with trophies, in the file's order

    // id -> date of every trophy of this game obtained on any of its versions, platinum included.
    QHash<QString, QDateTime> obtained(const QString& gameId, const GameCatalog& catalog, const DataLayout& layout) const;
    // Reads one trophies.txt ("<id> <ISO date>" per line); unknown or damaged lines are left out.
    static QHash<QString, QDateTime> parse(const QByteArray& text);

private:
    QList<Trophy> all_;
};

} // namespace dbzl
