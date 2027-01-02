// FR : Choix d'un fichier ou d'un dossier : fenêtre du système sous Windows, liste du lanceur sous Linux et Android (DEC-203, DEC-219).
// Android's own chooser gives "content://" addresses, which the recompilers
// and the game (separate programs reading a path) cannot open. On Linux the
// system's chooser is another program (portal): in the Steam Deck's game mode it
// may never appear, and no gamepad can drive it (DEC-219).
#pragma once

#include <QString>

class QDialog;
class QWidget;
class QUrl;

namespace dbzl::ui {

// As QFileDialog's functions of the same use: an empty string if cancelled.
QString chooseFile(QWidget* parent, const QString& title, const QString& dir, const QString& filter);
QString chooseFolder(QWidget* parent, const QString& title, const QString& dir);

// The list itself (tests): filter as above ("Images (*.png *.jpg);;..."), empty
// = a folder is chosen. The answer is its property "path".
QDialog* makePathList(QWidget* parent, const QString& title, const QString& dir, const QString& filter);

// A web page or a folder in the system's own program. On Linux through
// xdg-open, started apart: asking the system directly can block the launcher.
void openOutside(const QUrl& url);

} // namespace dbzl::ui
