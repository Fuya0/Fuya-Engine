#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <set>
#include <vector>

namespace studio {
struct App;

struct WavePreview {
    std::array<float,64> peaks{};
    float seconds{};
    unsigned hz{};
};

struct ImportRecord {
    std::string source,result;
    bool success{};
};
struct LibraryState {
    std::filesystem::path document;
    unsigned revision{~0u};
    std::vector<WavePreview> waves;
    int folder{},sort{},type{},index{-1},lastAsset{-1};
    bool rows{},expandSurface{},focusLandscape{},focusTiles{};
    std::string filter,prefabFilter;
    std::set<std::string> selection;
    std::string anchor,group,inspect,replace;
    bool focused{},openPreview{},openReport{},restoreLast{},openBatch{},replacementReport{};
    std::vector<ImportRecord> imports;
    int scene{},entity{};
    std::string original,expression;
};

void showProjectAsset(App&,int index);
void importProjectFiles(App&,const std::vector<std::filesystem::path>& paths);
void previewProjectAsset(App&,int index);
void replaceProjectAsset(App&,int index,bool previous=false);
void drawLibrary(App&);
void drawPrefabs(App&);
void drawMaterials(App&);
} // namespace studio
