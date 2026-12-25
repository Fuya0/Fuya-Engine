#pragma once
#include "fuya/core.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <filesystem>
#include <cstdint>
#include <memory>

namespace fuya::studio {
namespace fs = std::filesystem;
enum class Shape { Box, Ball, Star, Ship, Label, Sprite, Gem, Spikes };
enum class Kind { Image, Audio, Lua };

struct Asset {
    std::string name; // UTF-8 leaf filename, unique in this project
    Kind kind{Kind::Image};
    std::string data; // Raw PNG, PCM WAV or UTF-8 Lua text
};
struct Entity {
    int id{};
    std::string name;
    float x{480}, y{270}, w{64}, h{64}, angle{}; // center, logical pixels, degrees
    unsigned color{0x54eac1};
    bool visible{true};
    Shape shape{Shape::Box};
    std::string text, image, script, sound; // text for Label, other fields refer to asset names
    bool body{}, collider{}, control{}, pickup{}, hazard{}, bounce{};
    float vx{}, vy{}, gravity{}, speed{340};
};
struct Project {
    std::string title{"Untitled"};
    unsigned background{0x0b1830};
    int width{960}, height{540}, goal{}, lives{3};
    bool stars{}, hud{};
    std::vector<Entity> entities;
    std::vector<Asset> assets;
    const Asset* asset(std::string_view key) const {
        for (auto& a:assets) if(a.name==key) return &a;
        return nullptr;
    }
    Entity* find(int id) {
        for(auto& e:entities) if(e.id==id) return &e;
        return nullptr;
    }
};

struct Pad {
    bool left{},right{},up{},down{},action{},click{};
    float mx{}, my{};
};
enum class Phase { Playing, Won, Lost };
struct World {
    std::vector<Entity> entities;
    int score{}, lives{};
    float time{};
    Phase phase{Phase::Playing};
    std::vector<std::string> sounds; // current tick only
};
class Game {
public:
    Game();
    ~Game();
    bool start(const Project& project,std::string& error);
    bool reload(const Project& project,std::string& error);
    void tick(float seconds,const Pad& pad);
    const World& world() const;
    std::string error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Project .fuya document plus editable files under assets/.
bool saveProject(const Project&,const fs::path& document,std::string& error);
bool loadProject(Project&,const fs::path& document,std::string& error);
bool importAsset(Project&,const fs::path& source,std::string& error);
bool exportGame(const Project&,const fs::path& player,const fs::path& output,std::string& error);
bool embeddedProject(Project&,std::string& error);
} // namespace fuya::studio
