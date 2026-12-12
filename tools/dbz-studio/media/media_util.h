// FR : Petites aides communes des pages médias (durée affichée).
// Small helpers shared by the media pages.
#pragma once
#include <QString>
#include <cmath>

// "m:ss.t" (or "h:mm:ss" past an hour) for a duration in seconds.
inline QString mediaTime(double seconds) {
    if (!(seconds > 0) || !std::isfinite(seconds)) return QStringLiteral("0:00.0");
    const long long tenths = static_cast<long long>(std::floor(seconds * 10.0 + 0.5));
    const long long s = tenths / 10, h = s / 3600, m = (s / 60) % 60, sec = s % 60;
    if (h > 0) return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(sec, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2.%3").arg(s / 60).arg(sec, 2, 10, QLatin1Char('0')).arg(tenths % 10);
}
