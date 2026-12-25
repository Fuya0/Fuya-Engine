#pragma once
#include "fuya/project.hpp"
#include <deque>
#include <map>

namespace studio {
using namespace fuya::studio;
using fuya::Vec2;
std::string utf8(std::wstring_view text);
std::wstring wide(std::string_view text);
std::wstring kindName(Shape);
std::string readScript(const fs::path&);
struct Snapshot {
    std::string title;
    unsigned color;
    int goal,lives,selection;
    bool stars,hud;
    std::vector<Entity> entities;
};

class Session {
public:
    Project project;
    fs::path document, exported;
    int selection{};
    bool dirty{},running{},paused{},failed{};
    std::wstring message;
    unsigned assetRevision{}, reloads{};
    Game game;

    Entity* selected() {return project.find(selection);}
    bool say(std::wstring text,bool error=false);
    void mark();
    void undo(bool redo=false);
    void create(Shape shape);
    void duplicate();
    void remove();
    void order(int direction);
    void move(Vec2 delta);
    void bind(std::string_view name);
    bool addResource(const fs::path& file);
    bool removeResource(std::size_t index);
    bool newScript();
    bool editScript(std::string name,std::string code,bool external=false);
    void watch();
    bool save();
    bool open(const fs::path& path);
    bool fresh(const fs::path& path,bool sample=false);
    bool build(const fs::path& player);
    bool play();
    void stop();
    bool step(const Pad& input);
private:
    std::deque<Snapshot> past_,future_;
    std::map<std::string,std::pair<fs::file_time_type,std::uintmax_t>> stamps_;
    Snapshot snapshot() const;
    void initDocument(const fs::path&);
    void readStamps();
    int nextId() const;
    void sample();
};
} // namespace studio
