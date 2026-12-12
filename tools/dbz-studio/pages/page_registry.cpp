// FR : Registre des pages de DBZ Studio.
#include "page_registry.h"
#include <algorithm>

std::vector<StudioPageDef>& studioPages() {
    static std::vector<StudioPageDef> pages;
    return pages;
}

StudioPageRegistrar::StudioPageRegistrar(int order, const char* name, std::function<QWidget*(StudioContext&)> make) {
    auto& v = studioPages();
    v.push_back({order, QString::fromUtf8(name), std::move(make)});
    std::stable_sort(v.begin(), v.end(), [](const StudioPageDef& a, const StudioPageDef& b) { return a.order < b.order; });
}
