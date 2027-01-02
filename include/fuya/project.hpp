#pragma once
#include "fuya/core.hpp"
#include "fuya/graph.hpp"
#include "fuya/space.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <map>
#include <numbers>

namespace fuya::studio {
namespace fs = std::filesystem;
enum class Shape { Box, Ball, Star, Ship, Label, Sprite, Gem, Spikes, Panel, Button };
enum class Motion { None, Bob, Spin, Pulse, Slide, Keys };
struct Keyframe { float t{},dx{},dy{},angle{},scale{1}; bool operator==(const Keyframe&) const=default; };
enum class Kind { Image, Audio, Lua, Mesh };

struct GltfModel;
struct ImagePixels {
    unsigned width{},height{};
    std::vector<unsigned char> rgba;
};
struct Asset {
    std::string name; // UTF-8 leaf filename, unique in this project
    Kind kind{Kind::Image};
    std::string data; // Raw PNG, PCM WAV or UTF-8 Lua text
    // Runtime-only. mapped refers to immutable bytes in the player executable,
    // never to user-owned project files. Prepared data lives in the stream only.
    std::string_view mapped{};
    std::shared_ptr<const GltfModel> parsedGltf{};
    std::shared_ptr<const std::vector<Vertex3D>> parsedObj{};
    std::shared_ptr<const ImagePixels> decoded{};
    // Only the running module can mint a revision. This tiny source token
    // stays alive while SceneStream replaces decompressed objects. Its view
    // is never created from an editable buffer or a temporary file mapping.
    std::shared_ptr<const std::string_view> mappedRevision{};
    // Editable bytes always win over any prior executable mapping.
    std::string_view payload() const noexcept {
        return data.empty()?mapped:std::string_view(data);
    }
    bool originalMapping() const noexcept {
        return data.empty()&&!mapped.empty()&&mappedRevision&&
               mapped.data()==mappedRevision->data()&&mapped.size()==mappedRevision->size();
    }
};
enum class Rigid { Off, Static, Dynamic };
enum class Surface { Flat, Alloy, Plasma, Reactor, Glass };
enum class Emitter { Off, Sparks, Fire, Mist };
struct Particle {
    Vec2 pos{}, vel{};
    float life{}, duration{1}, size{3};
    unsigned color{0xffb456};
    int kind{}; // 0 streak, 1 flame, 2 smoke, 3 shockwave, 4 debris, 5 trail
};
struct ContactPoint { Vec2 pos{},normal{};float impulse{}; };

struct Entity {
    bool operator==(const Entity&) const=default;
    int id{};
    std::string name;
    float x{480}, y{270}, w{64}, h{64}, angle{}; // center, logical pixels, degrees
    unsigned color{0x54eac1};
    bool visible{true};
    Shape shape{Shape::Box};
    std::string text, image, script, sound; // text for Label, other fields refer to asset names
    bool body{}, collider{}, control{}, pickup{}, hazard{}, bounce{};
    float vx{}, vy{}, gravity{}, speed{340};
    int prefab{}, target{};
    bool ui{}, resetRun{};
    Motion motion{Motion::None};
    float amount{12}, period{2};
    std::vector<Keyframe> keys;
    Rigid rigid{Rigid::Off};
    float mass{1}, friction{.55f}, restitution{.24f}, spin{}; // degrees/sec
    bool launcher{}, explosive{};
    float launchPower{9.6f}, radius{168}, blast{810}, threshold{145};
    Surface surface{Surface::Flat};
    float roughness{.38f}, emission{1};
    Emitter emitter{Emitter::Off};
    int burst{76};
    float rate{}, lifetime{.8f}, spread{300};
    unsigned particleColor{0xffb65b};
    std::string shader;
    int parent{}; // Scene-local stable ID. Zero is the scene root. Poses stay in world space.
    std::vector<Component> behaviors;
};
enum class Trigger {Talk,Collect,Defeat,Camp,Boss,Choice,Reach,Cast};
enum class Prize {None,Blade,Armor,Storm,Ward,Heal};
struct Quest {
    int id{};
    float x{},y{};
    Trigger trigger{};
    int count{1};
    std::string speaker,text;
    Prize prize{};
    int next{},alt{};
    bool operator==(const Quest&) const=default;
};
struct Story {
    int entry{},boss{};
    std::vector<Quest> nodes;
    const Quest* find(int id) const {
        for(auto& q:nodes)if(q.id==id)return &q;
        return nullptr;
    }
    bool automaticCycle() const {
        for(auto& start:nodes){
            auto* q=&start;
            for(size_t n=0;q&&q->trigger!=Trigger::Choice&&q->trigger!=Trigger::Talk;++n){
                if(n>=nodes.size())return true;
                q=find(q->next);
            }
        }
        return false;
    }
    bool operator==(const Story&) const=default;
};
struct Journal {
    int initialGear{},initialEquipment{},initialChoice{},initialCount{};
    bool retry{};
    int node{},gear{},equipped{},completed{},choice{},casts{},lastCamp{};
    bool held{},stormHeld{},wardHeld{},gearHeld{},bag{},finished{},saving{},available{};
    float storm{},ward{},shield{},wave{},windup{},blast{},recharge{3},noticeTime{};
    V3 target{};
    std::string notice;
};
struct Scene {
    bool operator==(const Scene&) const=default;
    int sceneId{1}, onWin{}, onLose{};
    std::string sceneName{"Scene 1"};
    float zoom{1},camX{480},camY{270};
    bool follow{},cinematic{},industrial{};
    float acceleration{760};
    int ammo{};
    unsigned background{0x0b1830};
    int goal{}, lives{3};
    bool stars{}, hud{};
    std::vector<Entity> entities;
    Space space;
    Graph graph;
    Story story;
};

// The active scene is editable in place. No inactive scene shares mutable
// entities with it. References use stable IDs, never a vector subscript.
struct Project : Scene {
    static constexpr unsigned entitiesPerScene=4096;
    static constexpr unsigned entitiesPerProject=16384;
    std::string title{"Untitled"};
    int width{960},height{540},entry{1};
    std::vector<Scene> scenes;
    std::vector<Entity> prefabs;
    std::vector<Asset> assets;
    const Scene* scene(int id) const {
        if (id==sceneId) return this;
        for (auto& s:scenes) if(s.sceneId==id) return &s;
        return nullptr;
    }
    bool activate(int id) {
        if (id==sceneId) return true;
        for (auto& s:scenes) if(s.sceneId==id) {
            std::swap(static_cast<Scene&>(*this),s);
            return true;
        }
        return false;
    }
    const Asset* asset(std::string_view key) const {
        for (auto& a:assets) if(a.name==key) return &a;
        return nullptr;
    }
    Entity* find(int id) {
        for(auto& e:entities) if(e.id==id) return &e;
        return nullptr;
    }
};

inline bool screenSpace(const Entity& e) {return e.ui || e.shape==Shape::Button || e.shape==Shape::Panel;}

// Keys use normalized time. Interpolate across the seam unless the author
// specifies the end pose explicitly. Seeking to exactly 1 shows that pose.
inline Keyframe sampleKeys(const std::vector<Keyframe>& keys,float t) {
    if(keys.empty()) return {t};
    if(keys.size()==1){auto k=keys.front();k.t=t;return k;}
    auto after=std::lower_bound(keys.begin(),keys.end(),t,
        [](auto& k,float at){return k.t<at;});
    if(after!=keys.end()&&after->t==t) return *after;
    Keyframe a=after==keys.begin()?keys.back():*(after-1);
    Keyframe b=after==keys.end()?keys.front():*after;
    if(after==keys.begin())a.t-=1;
    if(after==keys.end())b.t+=1;
    const auto f=std::clamp((t-a.t)/std::max(.000001f,b.t-a.t),0.f,1.f);
    return {t,std::lerp(a.dx,b.dx,f),std::lerp(a.dy,b.dy,f),
            std::lerp(a.angle,b.angle,f),std::lerp(a.scale,b.scale,f)};
}

// Animation samples from the base pose, so pausing, seeking, and resuming
// never introduce accumulated offsets. Pulse uses a percent, spin degrees.
struct NodePose {
    float x{}, y{}, w{}, h{}, angle{};
    NodePose() = default;
    explicit NodePose(const Entity& e) : x(e.x),y(e.y),w(e.w),h(e.h),angle(e.angle) {}
    void apply(Entity& e) const {e.x=x;e.y=y;e.w=w;e.h=h;e.angle=angle;}
};

inline NodePose samplePose(const Entity& e,float time) {
    NodePose result(e);
    if(e.motion==Motion::None) return result;
    const float cycle=time/std::max(.1f,e.period);
    const float wave=e.amount*std::sin(6.28318530718f*cycle);
    switch(e.motion) {
    case Motion::Keys: {
        const auto k=sampleKeys(e.keys,cycle==1.f?1.f:cycle-std::floor(cycle));
        result.x+=k.dx;result.y+=k.dy;result.angle+=k.angle;
        result.w*=k.scale;result.h*=k.scale;break;
    }
    case Motion::Bob: result.y+=wave;break;
    case Motion::Spin: result.angle+=std::fmod(e.amount*cycle,360.f);break;
    case Motion::Pulse: {
        const float factor=std::clamp(1+wave*.01f,.05f,10.f);
        result.w*=factor;result.h*=factor;break;
    }
    case Motion::Slide: result.x+=wave;break;
    default: break;
    }
    return result;
}

inline Entity pose(const Entity& e,float time) {
    auto result=e;
    samplePose(e,time).apply(result);
    return result;
}

// Store parent-first edges separately from draw order. Kahn's walk also
// validates disconnected cycles and never recurses on imported documents.
struct ParentLink {std::size_t parent,child;};
inline std::string hierarchyOrder(const std::vector<Entity>& nodes,std::vector<ParentLink>& edges) {
    edges.clear();
    if(std::none_of(nodes.begin(),nodes.end(),[](const auto& e){return e.parent!=0;}))return {};
    std::map<int,std::size_t> indices;
    std::vector<std::vector<std::size_t>> children(nodes.size());
    std::vector<std::size_t> order;
    for(std::size_t i=0;i<nodes.size();++i){
        if(nodes[i].id<=0||!indices.emplace(nodes[i].id,i).second)return "层级中的对象 ID 无效或重复";
        if(!nodes[i].parent)order.push_back(i);
    }
    for(std::size_t i=0;i<nodes.size();++i){
        if(!nodes[i].parent)continue;
        auto it=indices.find(nodes[i].parent);
        if(it==indices.end())return "当前场景找不到父对象 "+std::to_string(nodes[i].parent);
        if(screenSpace(nodes[i])!=screenSpace(nodes[it->second]))return "不能跨屏幕 UI 和世界空间建立父子关系";
        children[it->second].push_back(i);
    }
    for(std::size_t i=0;i<order.size();++i){
        auto p=order[i];
        for(auto c:children[p]){
            edges.push_back({p,c});
            order.push_back(c);
        }
    }
    if(order.size()!=nodes.size())return "父子关系形成了循环";
    return {};
}

// Change basis without an intermediate shear. Extents scale along the
// parent's axes, consistent with the rectangle and circle components.
inline void inheritPose(NodePose& child,const NodePose& from,const NodePose& to) {
    if(from.w<=0||from.h<=0)return;
    if(from.w==to.w&&from.h==to.h&&from.angle==to.angle){
        child.x+=to.x-from.x;child.y+=to.y-from.y;
        return;
    }
    constexpr double rad=std::numbers::pi/180.;
    const double a=from.angle*rad,b=to.angle*rad;
    const double sx=double(to.w)/from.w,sy=double(to.h)/from.h;
    const double dx=double(child.x)-from.x,dy=double(child.y)-from.y;
    const double lx=(dx*std::cos(a)+dy*std::sin(a))*sx;
    const double ly=(dy*std::cos(a)-dx*std::sin(a))*sy;
    child.x=float(to.x+lx*std::cos(b)-ly*std::sin(b));
    child.y=float(to.y+lx*std::sin(b)+ly*std::cos(b));
    child.w=float(child.w*sx);child.h=float(child.h*sy);
    child.angle+=to.angle-from.angle;
}

// Bake a single animated preview into a temporary editor copy. Runtime
// propagation instead uses the previous frame's pose and live body motion.
inline void sampleHierarchy(std::vector<Entity>& nodes,float time) {
    std::vector<ParentLink> edges;
    if(!hierarchyOrder(nodes,edges).empty())return;
    std::vector<NodePose> original;
    original.reserve(nodes.size());
    for(auto& e:nodes)original.emplace_back(e);
    for(auto [p,c]:edges){
        if(nodes[c].rigid==Rigid::Dynamic)continue;
        auto transform=original[c];
        inheritPose(transform,original[p],samplePose(nodes[p],time));
        transform.apply(nodes[c]);
    }
    for(auto& e:nodes){
        samplePose(e,time).apply(e);
        e.motion=Motion::None;
        e.keys.clear();
    }
}

inline Vec2 cameraCenter(const Scene& scene,int width,int height,const std::vector<Entity>& entities) {
    Vec2 c{scene.camX,scene.camY};
    if (scene.follow)
        for(const auto& e:entities) if(e.visible && e.control && !screenSpace(e)) {
            c={e.x,e.y};break;
        }
    const float z=std::max(1.f,scene.zoom);
    const Vec2 half{width*.5f/z,height*.5f/z};
    return {std::clamp(c.x,half.x,width-half.x),std::clamp(c.y,half.y,height-half.y)};
}
inline Vec2 toScreen(Vec2 point,Vec2 center,float zoom,int width,int height) {
    return (point-center)*zoom+Vec2{width*.5f,height*.5f};
}
inline Vec2 toWorld(Vec2 point,Vec2 center,float zoom,int width,int height) {
    return (point-Vec2{width*.5f,height*.5f})/zoom+center;
}

// Editor changes travel on the same input tape as steering and throttle.
struct DriveAdjustment {
    int owner{},field{};
    float value{};
};
struct DriveParameter {const char* key;float fallback,low,high;};
inline constexpr DriveParameter driveParameters[]{
    {"engineTorque",420,0,5000},{"finalDrive",4.1f,.1f,20},{"lowRatio",2.6f,1,10},
    {"grip",1.18f,0,4},{"spring",36000,0,1e6f},{"damping",4400,0,1e5f},
    {"fragility",1,0,10}
};
struct Pad {
    bool left{},right{},up{},down{},action{},click{};
    float mx{}, my{};
    bool attack{}, dodge{}, sprint{}, leftCam{}, rightCam{}, interact{};
    float lookX{},lookY{};
    bool choice{},storm{},ward{},gear{},save{},load{},resume{},atlas{},walk{};
    bool toggleLock{},toggleLow{};
    DriveAdjustment adjustment{};
};
enum class Phase { Playing, Won, Lost };
struct ScriptMessage {
    bool warning{};
    std::string text;
};
struct Actor {
    MotionPlayback matcher;
    int id{},hp{},maxHp{},chain{},target{},nextCorner{};
    float yaw{},hit{},cooldown{},invulnerable{},swing{},stun{},lost{},death{},repath{},dash{},dashDelay{},alert{};
    bool struck{},awake{};
    V3 facing{0,0,1},home{},direction{};
    V3 evidence{},patrolGoal{};
    int branch{-1},waypoint{};
    float think{},turnDelay{},stride{},recentHit{},fadeTime{},previousRate{1};
    bool sees{};
    Task3D task{Task3D::Guard};
    std::vector<V3> route;
};
struct Expedition {
    std::vector<Actor> actors;
    int player{},kills{},enemies{},checkpoint{},rigids{},paths{},shards{};
    bool attackHeld{},dodgeHeld{},interactHeld{},markerHeld{};
    float attackQueue{},comboWindow{},heading{},pitch{},shake{},freeze{},cameraArm{},zoneTime{},hitMarker{};
    int destination{}; // Optional compass target, local to the current journey.
    std::string objective;
};
struct OverlayItem {
    int id{};
    std::string text;
    float x{},y{},w{180},h{32},size{18},radius{},alpha{1};
    unsigned color{0xffffff};
    int align{};
    bool visible{true},bold{true},panel{};
};
struct LogicTrace {
    bool spatial{};
    int owner{},slot{};
    std::vector<int> path;
    std::string signal;
    float at{};
    std::string function;
    std::vector<std::string> stack;
    int node{},peer{};
    float argument{},result{};
};
struct World {
    LogicTrace logicTrace;
    std::map<std::string,double> variables;
    std::vector<OverlayItem> overlay;
    std::vector<Entity> entities;
    int score{}, lives{};
    int sceneId{1},totalScore{},hovered{};
    float totalTime{};
    float time{};
    Phase phase{Phase::Playing};
    std::vector<Particle> particles;
    std::vector<ContactPoint> contacts;
    Vec2 anchor{}, launchVelocity{};
    bool aiming{}, inFlight{};
    int shots{}, detonations{};
    float shake{}, cooldown{}, finishDelay{};
    std::vector<std::string> sounds; // current tick only
    Space space;
    GraphState graph;
    Expedition expedition;
    Journal journal;
    V3 velocity{};
    int ground{}, gems{}, lastGate{};
    float coyote{}, jumpQueue{}, finishClock{}, messageClock{}, roll{};
    std::string hint;
    bool jumpHeld{}, success{},atlas{};
    std::vector<ScriptMessage> console; // active scene only, bounded per tick
};
namespace physics {
// Optional per-step instrumentation. QPC counts are elapsed wall time, not
// nanoseconds. Thread cycles refer to the calling thread only. Do not convert
// cycles to time using a nominal clock. Zero frequency means no valid sample.
struct StepPhase {
    std::uint64_t qpc{},cycles{};
};
struct StepTrace {
    unsigned tid{};
    std::uint64_t qpcBegin{},qpcEnd{},qpcFrequency{},threadCycles{};
    StepPhase sync{},prepare{},warm{},collision{},solve{},finish{};
    // Time inside atomic::wait, nested in warm/solve. A call can complete
    // without an OS context switch. Reclaimed work is never charged as wait.
    std::uint64_t waitQpc{},waitCycles{};
    unsigned waitCalls{};
};
// Per public step. Work counters accumulate across substeps. Occupancy and
// convergence describe the last substep, with the resulting sleep state.
struct SolverStats {
    unsigned bodies{},dynamic{},sleeping{},islands{},substeps{};
    unsigned candidates{},contacts{},warmStarts{},iterations{},sweeps{};
    float maxPenetration{},maxResidual{};
    unsigned workers{1},parallelBatches{},colors{},serialRows{},parallelRows{};
    unsigned reclaimedLanes{},blockingBarriers{},assistedBatches{};
    StepTrace trace{};
};
}

// CPU costs cover the most recent tick (including all fixed substeps).
// Lua memory and instance count describe the currently active scene.
struct RuntimeProfile {
    float scriptMs{}, physicsMs{};
    std::size_t luaBytes{}, scriptCount{}, luaCalls{};
    physics::SolverStats solver{};
    // Subset of physicsMs, excludes controller and camera updates.
    float rpMs{};
    unsigned rpSteps{};
};
struct PhysicsHistory {
    int first{},cursor{},last{};
    bool available{};
    int limit{},pending{-1},processed{};
    bool exhausted{};
};
// World units follow the scene (logical pixels in 2D, metres in 3D).
// Velocity is per second. An impulse has units of mass times velocity.
enum class PhysicsBackend { Component2D,Component3D,Legacy2D,Adventure3D };
struct PhysicsHandle {
    std::uint64_t generation{};
    int scene{},owner{};
    PhysicsBackend backend{};
    bool operator==(const PhysicsHandle&)const=default;
};
struct PhysicsBody {
    PhysicsHandle handle;
    V3 center{},velocity{},angularVelocity{}; // degrees/s for angular motion
    float mass{};
    bool dynamic{},sleeping{},grounded{},canSleep{},canReportGround{};
};
struct PhysicsEvent {
    int a{},b{};
    bool began{};
    float impulse{},fraction{};
    V3 point{},normal{};
};
// Handles are scoped to this live scene generation. Slot numbers in the
// C++ API are zero-based. Lua uses one-based slots like other Lua arrays.
inline constexpr unsigned runtimeApiVersion=1;
struct ComponentHandle {
    std::uint64_t generation{};
    int scene{},owner{};
    std::size_t slot{};
    bool operator==(const ComponentHandle&)const=default;
};
struct ComponentView {
    ComponentHandle handle;
    ComponentKind kind{};
    bool enabled{},switchable{};
};
enum class SubmitResult { Queued, Inactive, StaleHandle, Structural, Invalid, Full };

class Game {
public:
    Game();
    ~Game();
    bool start(const Project& project,std::string& error,bool fromCurrent=false);
    bool reload(const Project& project,std::string& error);
    void tick(float seconds,const Pad& pad);
    void stop();
    // Stop keeps the last frame available for inspection. Unload releases
    // the project, world, native physics and script state as well.
    void unload();
    bool running()const;
    std::vector<ComponentView> components(int owner=0)const;
    SubmitResult setEnabled(ComponentHandle handle,bool enabled);
    SubmitResult postSignal(std::string_view topic,double value=0);
    void debugLogic(bool enabled=true);
    PhysicsHistory history() const;
    std::vector<Pad> driveInputs() const;
    bool seekPhysics(int frame);
    std::vector<PhysicsEvent> physicsEvents() const;
    // Reads the current solver state. Writes enter the fixed-step command
    // queue, in order, with the same generation checks as component edits.
    bool physicsBody(int owner,PhysicsBody& out) const;
    SubmitResult applyImpulse(PhysicsHandle,V3 momentum);
    SubmitResult setVelocity(PhysicsHandle,V3 velocity);
    bool logicPaused() const;
    void resumeLogic(bool singleStep=false);
    void saveFolder(fs::path directory);
    bool saveSlot(const fs::path& file,std::string& error) const;
    bool loadSlot(const fs::path& file,std::string& error);
    const World& world() const;
    bool setLighting(const Lighting3D& lighting);
    RuntimeProfile profile() const;
    std::string error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    fs::path saves_;
    bool fileKey_{},debugEnabled_{};
    void updateSave(bool automatic);
};

#if defined(FUYA_TEST_ROUTES) && FUYA_TEST_ROUTES
// Windowed integration test only. The adventure uses its native RP3D
// simulation. Component contacts below come from an isolated load probe
// driven on the same thread by the same fixed-step clock.
struct RuntimeSample {
    unsigned ticks{},physicsSteps{},contacts{},bodies{},luaCalls{},scriptCount{},barriers{},reclaimed{},rpSteps{};
    std::size_t luaBytes{};
    std::uint64_t luaUpdates{};
    double physicsMs{},scriptMs{},componentMs{},rpMs{};
};
void prepareRuntimeStress(Project&);
class RuntimeStress {
public:
    RuntimeStress();
    ~RuntimeStress();
    void beginRuntimeSample();
    void tick(Game&,float seconds,const Pad&);
    void endRuntimeSample(std::uint64_t frame);
    RuntimeSample runtimeSample() const;
    std::string takeRuntimeRows();
    void finishRuntimeSamples();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif

// Project .fuya document plus editable files under assets/.
bool saveProject(const Project&,const fs::path& document,std::string& error);
bool loadProject(Project&,const fs::path& document,std::string& error);
// Logical leaf after conversion. The chosen source file is never modified.
fs::path importedAssetName(const fs::path& source);
bool importAsset(Project&,const fs::path& source,std::string& error);
bool exportGame(const Project&,const fs::path& player,const fs::path& output,std::string& error);
// Pass true in the player to defer visual assets to SceneStream. Project
// tools keep the eager mode so a loaded document can be edited or re-exported.
bool embeddedProject(Project&,std::string& error,bool streamVisuals=false);
} // namespace fuya::studio
