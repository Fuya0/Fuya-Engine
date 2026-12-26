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
enum class Shape { Box, Ball, Star, Ship, Label, Sprite, Gem, Spikes, Panel, Button };
enum class Motion { None, Bob, Spin, Pulse, Slide, Keys };
struct Keyframe { float t{},dx{},dy{},angle{},scale{1}; };
enum class Kind { Image, Audio, Lua };

struct Asset {
    std::string name; // UTF-8 leaf filename, unique in this project
    Kind kind{Kind::Image};
    std::string data; // Raw PNG, PCM WAV or UTF-8 Lua text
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
};
struct Scene {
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
};

// The active scene is editable in place. No inactive scene shares mutable
// entities with it. References use stable IDs, never a vector subscript.
struct Project : Scene {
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
inline Entity pose(const Entity& e,float time) {
    Entity result=e;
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

struct Pad {
    bool left{},right{},up{},down{},action{},click{};
    float mx{}, my{};
};
enum class Phase { Playing, Won, Lost };
struct World {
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
};
class Game {
public:
    Game();
    ~Game();
    bool start(const Project& project,std::string& error,bool fromCurrent=false);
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
