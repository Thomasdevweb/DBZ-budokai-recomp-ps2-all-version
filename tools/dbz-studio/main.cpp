// FR : DBZ Studio : outil de mods pour Dragon Ball Z Budokai recompilé (textures, archives, modèles, mods), thème sombre (DEC-102).
// DBZ Studio: a modding tool for the recompiled Dragon Ball Z Budokai
// (DEC-102). Reads the user's ISO (never written), shows and extracts the
// textures and models of its AFS archives, upscales textures into a mod and
// edits mods (mod.json, DEC-101). Nothing read from the disc is executed.
#include "studio_window.h"

#include <QApplication>
#include <QStyleFactory>

static const char* kStyle = R"(
* { font-size: 10pt; }
QWidget { background: #16181d; color: #e4e6eb; }
QListWidget#nav { background: #0f1115; border: none; padding-top: 18px; font-size: 11pt; }
QListWidget#nav::item { padding: 12px 20px; border-left: 3px solid transparent; }
QListWidget#nav::item:selected { background: #1f232b; color: #ffb547; border-left: 3px solid #ff8a1f; }
QListWidget#nav::item:hover:!selected { background: #181b21; }
QLabel#title { font-size: 22pt; font-weight: 600; color: #ffb547; }
QLabel#muted { color: #8b93a1; }
QGroupBox { border: 1px solid #2a2f39; border-radius: 8px; margin-top: 14px; padding: 12px; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 4px; color: #aeb5c2; }
QPushButton { background: #252a33; border: 1px solid #333a46; border-radius: 6px; padding: 7px 14px; }
QPushButton:hover { background: #2d333e; }
QPushButton:pressed { background: #1d2129; }
QPushButton:disabled { color: #5b6270; background: #1c1f26; }
QPushButton#primary { background: #ff8a1f; border-color: #ff8a1f; color: #16181d; font-weight: 600; }
QPushButton#primary:hover { background: #ffa04a; }
QPushButton#link { background: transparent; border: none; color: #6cb6ff; text-align: left; padding: 2px; }
QLineEdit, QComboBox, QPlainTextEdit { background: #1e2128; border: 1px solid #333a46; border-radius: 6px; padding: 5px 8px; selection-background-color: #ff8a1f; }
QLineEdit:focus, QComboBox:focus { border-color: #ff8a1f; }
QComboBox QAbstractItemView { background: #1e2128; selection-background-color: #ff8a1f; selection-color: #16181d; }
QListView, QTreeWidget, QTableWidget { background: #1a1d23; border: 1px solid #2a2f39; border-radius: 6px; alternate-background-color: #1d2027; }
QListView::item:selected, QTreeWidget::item:selected, QTableWidget::item:selected { background: #3a2a17; color: #ffb547; }
QHeaderView::section { background: #20242c; color: #aeb5c2; border: none; padding: 6px; }
QScrollArea { border: 1px solid #2a2f39; border-radius: 6px; }
QSlider::groove:horizontal { height: 4px; background: #333a46; border-radius: 2px; }
QSlider::handle:horizontal { background: #ff8a1f; width: 14px; margin: -6px 0; border-radius: 7px; }
QProgressBar { border: 1px solid #333a46; border-radius: 6px; text-align: center; }
QProgressBar::chunk { background: #ff8a1f; border-radius: 5px; }
QStatusBar { background: #0f1115; color: #aeb5c2; }
QSplitter::handle { background: #16181d; width: 6px; }
QCheckBox::indicator, QListWidget::indicator { width: 15px; height: 15px; border: 1px solid #6b7383; border-radius: 3px; background: #1e2128; }
QCheckBox::indicator:checked, QListWidget::indicator:checked { background: #ff8a1f; border-color: #ff8a1f; }
)";

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("DBZ Studio"));
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    app.setStyleSheet(QString::fromUtf8(kStyle));
    StudioWindow w;
    w.show();
    const QString shots = qEnvironmentVariable("DBZ_STUDIO_SCREENSHOTS");
    if (!shots.isEmpty()) {
        w.screenshots(shots);
        return 0;
    }
    return app.exec();
}
