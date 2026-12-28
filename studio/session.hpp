#pragma once
#include "fuya/project.hpp"
#include <deque>
#include <map>
#include <functional>

namespace studio {
using namespace fuya::studio;
using fuya::Vec2;
std::string utf8(std::wstring_view text);
std::wstring wide(std::string_view text);
std::wstring kindName(Shape);
std::string readScript(const fs::path&);
struct Snapshot {
    std::string title;
    Scene active;
    int selection,entry;
    std::vector<Scene> scenes;
    std::vector<Entity> prefabs;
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
    std::function<void(const std::wstring&,bool)> logSink;

    Entity* selected() {return project.find(selection);}
    bool say(std::wstring text,bool error=false);
    void mark();
    void undo(bool redo=false);
    void create(Shape shape);
    void duplicate();
    void remove();
    void order(int direction);
    void move(Vec2 delta);
    bool reparent(int child,int parent);
    // Caller groups an entire drag or a numeric edit under a single mark().
    void transform(int id,float x,float y,float w,float h,float angle);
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
    bool ruins(const fs::path& path,bool blank=false,bool highlands=false,bool dawn=false,bool frontier=false,bool horizon=false,bool tides=false,bool wilds=false,bool frost=false,bool summit=false);
    bool skyway(const fs::path& path,bool blank=false);
    bool demolition(const fs::path& path);
    bool device(int type);
    bool adventure(const fs::path& path);
    bool play(bool fromCurrent=false);
    bool selectScene(int id);
    bool addScene(std::string name,bool copy=false);
    bool removeScene();
    std::vector<const Scene*> orderedScenes() const;
    bool makePrefab(std::string name);
    bool placePrefab(int id);
    bool syncPrefab(bool revert=false);
    bool removePrefab(int id);
    bool keyframe(Keyframe value,bool erase=false,bool record=true);
    void stop();
    bool step(const Pad& input);
private:
    std::deque<Snapshot> past_,future_;
    unsigned consoleTicks_{},consoleLines_{};
    void relayConsole();
    std::map<std::string,std::pair<fs::file_time_type,std::uintmax_t>> stamps_;
    Snapshot snapshot() const;
    void initDocument(const fs::path&);
    void readStamps();
    int nextId() const;
    void sample();
};
} // namespace studio
