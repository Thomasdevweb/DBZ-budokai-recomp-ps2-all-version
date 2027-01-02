// FR : Langue du lanceur : textes français dans le code, traductions dans resources/lang.tsv (DEC-213).
// The French text in the source is the key: TR("…") gives the same text in
// the launcher's language, or the French one when it has no translation.
// Journal lines and what is written in files stay French.
#pragma once

#include <QLocale>
#include <QString>
#include <QStringList>

namespace dbzl {

// "fr", "en", "de", "it", "es", "ja"
QStringList languageCodes();
// the languages' own names, in the same order
QStringList languageNames();
// The language for the setting general/language: a code, or "auto": the first
// of the system's languages the launcher has, else English.
QString languageFor(const QString& setting);
// Called before the windows are made, with no worker thread running.
void setLanguage(const QString& code);
QString language();
QLocale languageLocale(); // numbers and dates
QString translated(const QString& french);

} // namespace dbzl

#define TR(s) ::dbzl::translated(QStringLiteral(s))
