#pragma once
#include "session.hpp"
#include "fuya/stage.hpp"
#include <windows.h>
#include <functional>
#include <optional>

namespace studio {
using fuya::Color;
using fuya::Canvas;
using fuya::Align;
using fuya::Viewport;
inline constexpr float W=1520,H=940;
struct Box {
    float x,y,w,h;
    bool hit(Vec2 v) const {return v.x>=x && v.y>=y && v.x<x+w && v.y<y+h;}
};
enum class Op {
    New,Open,Save,Play,Pause,Stop,Export,BuildFolder,Folder,Help,Example,
    Select,Visible,Up,Down,Duplicate,Delete,Create,Grid,Import,PickAsset,Bind,NewScript,EditScript,
    RemoveAsset,Unbind,Edit,Color,Toggle,Choose,Music,Reload,Undo,Redo,Fit,Prev,Next,
    Tab,SceneSelect,AddScene,SceneRename,SceneCopy,Entry,SceneRemove,Destination,PlayHere,Camera,
    MakePrefab,PlacePrefab,SyncPrefab,RevertPrefab,Detach,RemovePrefab,MotionType,Preview,Rewind,Seek,Classic,KeyValue,Reactor,
    Inspector,Device,Tool,Center,OverlayPhysics,OneFrame,Slow,Parameter,BodyMode,Role,Paint,PresetFx,Program,Menu,SetupWorld,Replay
};
enum Field {Name, X, Y, Width, Height, Angle, Speed, Gravity, VX, VY, Text, Tint, Amount, Period, Title, Goal, Lives, Back, Zoom, CenterX, CenterY};
enum Switch {Show, Body, Collider, Control, Pickup, Hazard, Bounce, Overlay, ResetScore, Stars, Hud, Follow, Cinematic};
enum Dock { Scenes, Prefabs, Resources, Timeline, Materials, Monitor };
enum Setting { Mass, DragFriction, Elasticity, Angular, Power, Radius, Impulse, Threshold, Roughness, Emission,
               Frequency, Life, Spread, WorldGravity, Ammo, Burst, ParticleTint };
struct Hit {Box box;Op op;int arg;};
struct ScriptWindow;
struct App {
    Session s;
    Stage stage;
    Canvas c;
    fs::path home,projects;
    HWND window{};
    Viewport view;
    std::vector<Hit> hot;
    Vec2 mouse{-10,-10},start{},base{},clickAt{};
    int layerScroll{},assetScroll{},assetIndex{-1},fps{},frames{};
    unsigned loaded{~0u};
    bool grid{},drag{},resize{},moved{},quit{},automated{},stale{true};
    double watchTime{},frameTime{};
    int tab{Scenes},sceneScroll{},prefabScroll{};
    bool keyDrag{},cameraTab{},preview{},scrub{},clickPending{},actionPending{},playHere{};
    float previewAt{};
    Pad pad;
    int inspectorPage{},tool{},axis{},adjust{-1};
    bool debugPhysics{},slow{},panning{};
    Vec2 pan{},panBase{},scrubOrigin{};
    float viewZoom{1},initialValue{},initialAngle{},artClock{};
    std::array<float,160> particleLog{},contactLog{};
    unsigned sampleIndex{};
    std::wstring feedback;
    bool shaderError{};
    void panelTabs();
    void mixer();
    void palette();
    void metrics();
    void gizmo(const Entity& e,Box box,float scale);
    void setView(float z,Vec2 at);
    void sceneTools();
    void chooseAction(int list);
    void instrument(Op,int);
    void beginAdjust(int field);
    void param(int field,float value);
    void finishAdjust();
    void clearPointer();
    void plot();
    bool applyShader(std::string code);
    bool validatePrograms();
    void defaults();
    bool hasLauncher() const;

    std::unique_ptr<ScriptWindow> script;
    App();
    ~App();
    void refresh();
    bool canLeave();
    void go(Op,int arg=0);
    void play(bool restart=false);
    void edit(int field);
    void changeSwitch(int field);
    void click(Vec2,bool twice);
    void move(Vec2);
    void wheel(int);
    void key(unsigned v,bool down,bool repeat);
    void tick();
    void paint(const fs::path& shot={});
    void header();
    void hierarchy();
    void inspector();
    void resources();
    void dock();
    void jumpList(int field);
    void stopPreview();
    void seek(float x);
    void sceneChanged();
    void viewport();
    void status();
    Box surface() const;
    Vec2 logical(Vec2 p) const;
    void button(Box,std::wstring_view,Op,int arg=0,bool strong=false,bool active=false,float size=15);
    void text(std::wstring_view,Box,float,Color,Align a=Align::Left,bool bold=false);
    void zone(Box box,Op op,int arg=0) { hot.push_back({box,op,arg}); }
    void openScript(int i);
    bool closeScript();
    bool scriptKeys(MSG&);
    void smoke(const fs::path& dir);
    bool testEdit(std::wstring_view code);
};

std::optional<std::wstring> prompt(HWND,std::wstring_view title,std::wstring value);
fs::path choose(HWND,bool project,const fs::path& start);
void reveal(HWND,const fs::path&);
void help(HWND);
} // namespace studio
