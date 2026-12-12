// FR : Fenêtre principale de DBZ Studio : projet, archives AFS, textures, agrandissement HD, modèles 3D, mods (DEC-102).
#pragma once

#include "game_data.h"
#include "mod_store.h"

#include <QMainWindow>

#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QListWidget;
class QPlainTextEdit;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTableWidget;
class QTreeWidget;
class TextureModel;

#include "pages/page_registry.h"

class StudioWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit StudioWindow(QWidget* parent = nullptr);
    ~StudioWindow() override;
    // Writes a picture of every page to dir (page-1.png...): documentation
    // and checks without a screen (DBZ_STUDIO_SCREENSHOTS, main.cpp).
    void screenshots(const QString& dir);

private:
    // pages
    QWidget* buildHome();
    QWidget* buildArchives();
    QWidget* buildTextures();
    QWidget* buildUpscale();
    QWidget* buildModels();
    QWidget* buildMods();

    // actions
    void openIso(const QString& path);
    void analyse();
    void refreshArchives();
    void showEntry();
    void extractEntries(bool wholeArchive);
    void replaceEntryInMod();
    void refreshTextures();
    void showTexture();
    void saveTexturePng();
    void extractAllTextures();
    void replaceTextureInMod();
    void convertImages();
    void previewUpscale();
    void makeHdMod();
    void refreshModels();
    void showModel();
    void extractModels(bool all);
    void refreshMods();
    void loadModInEditor(const QString& id);
    void newMod();
    void saveMod();
    void draftToForm();
    void formToDraft();

    // A mod to add things into (the one in the editor, else a new one); empty if cancelled.
    QString targetMod(const QString& kind);
    // Runs work(progress) on a worker thread behind a progress dialog;
    // progress(done, total) returns false when cancelled.
    bool runTask(const QString& title, const std::function<void(const std::function<bool(int, int)>&)>& work);
    void status(const QString& text);

    std::unique_ptr<GameData> data_;
    StudioContext ctx_; // given to the pages of pages/page_registry.h
    ModStore store_;
    ModDraft draft_;
    bool draftLoaded_ = false;

    QStackedWidget* pages_ = nullptr;
    QListWidget* nav_ = nullptr;
    // home
    QLineEdit* isoEdit_ = nullptr;
    QLabel* isoInfo_ = nullptr;
    // archives
    QTreeWidget* archTree_ = nullptr;
    QLabel* entryInfo_ = nullptr;
    QPlainTextEdit* hex_ = nullptr;
    // textures
    QComboBox* texSource_ = nullptr;
    QLineEdit* texFilter_ = nullptr;
    QCheckBox* texNamedOnly_ = nullptr;
    QListView* texView_ = nullptr;
    TextureModel* texModel_ = nullptr;
    QLabel* texPreview_ = nullptr;
    QLabel* texInfo_ = nullptr;
    QSlider* texZoom_ = nullptr;
    // upscale
    QComboBox* upPreset_ = nullptr;
    QComboBox* upStyle_ = nullptr;
    QComboBox* upSource_ = nullptr;
    QLineEdit* upModName_ = nullptr;
    QLabel* upBefore_ = nullptr;
    QLabel* upAfter_ = nullptr;
    QLabel* upInfo_ = nullptr;
    // models
    QTableWidget* modelTable_ = nullptr;
    QTreeWidget* modelTree_ = nullptr;
    // mods
    QListWidget* modList_ = nullptr;
    QLineEdit* mId_ = nullptr;
    QLineEdit* mName_ = nullptr;
    QLineEdit* mVersion_ = nullptr;
    QLineEdit* mAuthor_ = nullptr;
    QLineEdit* mDesc_ = nullptr;
    QComboBox* mScope_ = nullptr;
    QCheckBox* mDefault_ = nullptr;
    QLineEdit* mTextures_ = nullptr;
    QTableWidget* mPatches_ = nullptr;
    QTableWidget* mFiles_ = nullptr;
    QLabel* modInfo_ = nullptr;
};
