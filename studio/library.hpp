#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace studio {
struct App;

struct WavePreview {
    std::array<float,64> peaks{};
    float seconds{};
    unsigned hz{};
};

struct LibraryState {
    std::filesystem::path document;
    unsigned revision{~0u};
    std::vector<WavePreview> waves;
    int folder{},sort{},type{},index{-1},lastAsset{-1};
    bool rows{},expandSurface{},focusLandscape{};
    std::string filter,prefabFilter;
    int scene{},entity{};
    std::string original,expression;
};

void drawLibrary(App&);
void drawPrefabs(App&);
void drawMaterials(App&);
} // namespace studio
