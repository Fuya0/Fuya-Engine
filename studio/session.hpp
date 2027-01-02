#pragma once
#include "fuya/project.hpp"
#include <deque>
#include <map>
#include <functional>
#include <optional>

namespace studio {
using namespace fuya::studio;
using fuya::Vec2;
std::string utf8(std::wstring_view text);
std::wstring wide(std::string_view text);
std::wstring kindName(Shape);
std::string readScript(const fs::path&);
// All component references are retained, including disabled instances. The
// slot is one-based for UI labels. Node zero denotes a Lua script resource.
template<class Visit>
inline void visitComponentAssets(const std::vector<Component>& components,Visit visit){
    for(std::size_t slot=0;slot<components.size();++slot){
        const auto& c=components[slot];
        if(c.kind==ComponentKind::Script&&!c.script.empty())visit(c.script,slot+1,0,std::string_view{});
        if(c.kind!=ComponentKind::Logic)continue;
        auto inspect=[&](const LogicGraph& graph,std::string_view function){
            for(const auto& n:graph.nodes)if(n.op==LogicOp::Sound&&!n.text.empty())
                visit(n.text,slot+1,n.id,function);
        };
        inspect(c.logic,{});
        for(const auto& fn:c.functions)inspect(fn.graph,fn.name);
    }
}
inline bool usesComponentAsset(const std::vector<Component>& components,std::string_view name){
    bool used=false;
    visitComponentAssets(components,[&](const auto& key,std::size_t,int,std::string_view){used|=key==name;});
    return used;
}
inline std::string componentUsage(std::size_t slot,int node,std::string_view function){
    if(!node)return " / 脚本组件 "+std::to_string(slot);
    auto text=" / 逻辑图 "+std::to_string(slot);
    if(!function.empty())text+=" / "+std::string(function);
    return text+" · 音效节点 "+std::to_string(node);
}

struct Snapshot {
    std::string title;
    Scene active;
    int selection,entry;
    std::vector<Scene> scenes;
    std::vector<Entity> prefabs;
    int width{},height{};
    std::uint64_t state{};
    std::string label;
    // Scene edits never duplicate texture, model or audio buffers. A detached
    // asset moves between this entry and the project on undo/redo.
    std::string assetName;
    std::size_t assetIndex{};
    std::optional<Asset> detached;
    std::size_t bytes{};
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
    DriveAdjustment driveEdit{};
    struct DriveComparison {
        struct Measure {
            V3 origin{},last{};
            float distance{},displacement{},slip{},rut{},damage{};
            int contacts{};
        } values[2];
        std::unique_ptr<Game> trials[2];
        std::vector<Pad> controls;
        int owner{},scene{};
        size_t frame{};
    };
    std::unique_ptr<DriveComparison> comparison;
    bool commitDrive(int id);
    bool compareDrive(int id);
    void advanceComparison();
    std::function<void(const std::wstring&,bool)> logSink;
    void notifyLog(const std::wstring& line,bool error) noexcept;

    Entity* selected() {return project.find(selection);}
    bool say(std::wstring text,bool error=false);
    void mark(std::string label="");
    std::size_t undoCount() const {return past_.size();}
    std::size_t redoCount() const {return future_.size();}
    std::string undoLabel(std::size_t offset=0) const;
    std::string redoLabel(std::size_t offset=0) const;
    std::uint64_t editRevision() const {return revision_+assetRevision;}
    bool jumpHistory(int steps); // negative for undo, positive for redo
    void markRecovered();
    void undo(bool redo=false);
    bool canAddEntities(std::size_t count=1,bool newScene=false);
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
    bool newBehavior(int objectId);
    bool attachBehavior(int objectId,const std::string& script);
    bool editScript(std::string name,std::string code,bool external=false);
    void watch();
    bool save();
    bool open(const fs::path& path);
    bool fresh(const fs::path& path,bool sample=false);
    bool build(const fs::path& player);
    bool ruins(const fs::path& path,bool blank=false,bool highlands=false,bool dawn=false,bool frontier=false,bool horizon=false,bool tides=false,bool wilds=false,bool frost=false,bool summit=false);
    bool gallery(const fs::path& path);
    bool skyway(const fs::path& path,bool blank=false,bool scripted=false);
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
    std::uint64_t revision_{},state_{},savedState_{};
    unsigned trackedAssets_{};
    Snapshot snapshot(std::string label) const;
    void record(Snapshot change);
    void trimHistory();
    void trackAssetChanges();
    void initDocument(const fs::path&);
    void readStamps();
    int nextId() const;
    void sample();
};
} // namespace studio
