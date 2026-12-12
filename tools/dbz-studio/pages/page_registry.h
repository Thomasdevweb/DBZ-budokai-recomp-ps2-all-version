// FR : Registre des pages de DBZ Studio : chaque module ajoute sa page sans modifier studio_window.cpp.
// Registry of DBZ Studio pages. A module adds its page from its own .cpp
// with DBZ_STUDIO_PAGE(order, "Name", factory); StudioWindow appends the
// registered pages after its built-in ones, sorted by order. This lets
// several modules (audio, video, 3D, GameCube, mod creator, menus) grow in
// separate files without editing the same window code.
#pragma once
#include <QString>
#include <functional>
#include <vector>

class QWidget;
class GameData;

// What a page may use from the window.
struct StudioContext {
    GameData* game = nullptr;                       // the opened ISO (may be closed)
    std::function<void(const QString&)> status;     // status bar message
    std::function<QString()> dataDir;               // studio / launcher data folder
};

struct StudioPageDef {
    int order = 0;                                  // place in the side list
    QString name;                                   // shown in the side list (French)
    std::function<QWidget*(StudioContext&)> make;   // builds the page
};

// Registered pages (built at static initialisation).
std::vector<StudioPageDef>& studioPages();

struct StudioPageRegistrar {
    StudioPageRegistrar(int order, const char* name, std::function<QWidget*(StudioContext&)> make);
};

#define DBZ_STUDIO_PAGE_CAT2(a, b) a##b
#define DBZ_STUDIO_PAGE_CAT(a, b) DBZ_STUDIO_PAGE_CAT2(a, b)
#define DBZ_STUDIO_PAGE(order, name, make) \
    static StudioPageRegistrar DBZ_STUDIO_PAGE_CAT(dbzStudioPage_, __LINE__)(order, name, make)
