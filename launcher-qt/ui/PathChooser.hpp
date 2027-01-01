// FR : Choix d'un fichier ou d'un dossier : fenêtre du système sur PC, liste tactile sur Android (DEC-203).
// Android's own chooser gives "content://" addresses, which the recompilers
// and the game (separate programs reading a path) cannot open.
#pragma once

#include <QString>

class QDialog;
class QWidget;

namespace dbzl::ui {

// As QFileDialog's functions of the same use: an empty string if cancelled.
QString chooseFile(QWidget* parent, const QString& title, const QString& dir, const QString& filter);
QString chooseFolder(QWidget* parent, const QString& title, const QString& dir);

// The list itself (tests): filter as above ("Images (*.png *.jpg);;..."), empty
// = a folder is chosen. The answer is its property "path".
QDialog* makePathList(QWidget* parent, const QString& title, const QString& dir, const QString& filter);

} // namespace dbzl::ui
