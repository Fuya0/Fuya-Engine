#pragma once
#include "session.hpp"
#include "library.hpp"
#include "extensions.hpp"
#include <array>
#include <chrono>
#include <set>
#include "fuya/stage.hpp"
#include <windows.h>
#include <functional>
#include <optional>
#include <future>

struct ImFont;
namespace studio {
using fuya::Color;
using fuya::Canvas;
using fuya::Align;
using fuya::Viewport;
inline constexpr float W=1680,H=1000;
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
    Inspector,Device,Tool,Center,OverlayPhysics,OneFrame,Slow,Parameter,BodyMode,Role,Paint,PresetFx,Program,Menu,SetupWorld,Replay,NewSpace,Island,Ruins,EmptyQuest,Highlands,Dawn,FrontierGame,HorizonGame,TidesGame,WildsGame,FrostGame,SummitGame,Gallery
};
enum Field {Name, X, Y, Width, Height, Angle, Speed, Gravity, VX, VY, Text, Tint, Amount, Period, Title, Goal, Lives, Back, Zoom, CenterX, CenterY};
enum Switch {Show, Body, Collider, Control, Pickup, Hazard, Bounce, Overlay, ResetScore, Stars, Hud, Follow, Cinematic};
enum Dock { Scenes, Prefabs, Resources, Timeline, Materials, Monitor, Tree, Properties, SceneView, GameView, Console, GraphView, Catalog, Plugins, Guide, History, PanelCount };
inline constexpr const char* panels[PanelCount]{
    "关卡", "预制体", "项目", "动画", "材质", "性能", "层级树", "检查器",
    "场景", "游戏", "控制台", "逻辑图", "资源库", "插件", "新手引导", "历史"
};
// FUYA8 layouts use the original bilingual titles as window identifiers.
inline constexpr const char* savedPanels[PanelCount]{
    "关卡", "预制体   Prefabs", "项目   Project", "动画   Timeline",
    "材质   Materials", "性能   Profiler", "层级树", "检查器   Inspector",
    "场景   Scene", "游戏   Game", "控制台   Console", "逻辑图   Graph", "资源库   Assets", "插件   Plugins", "新手引导", "历史"
};
struct LogEntry { std::string time,text;int level{},count{1}; };
struct Sample {
    float frame{},logic{},views{},render{},resident{-1},privateMiB{-1},contacts{},particles{};
    int steps{},triangles{};
    fuya::GpuTiming gpu{};
    fuya::FramePacing pacing{};
    fuya::studio::physics::SolverStats solver{};
    float script{},physics{};
    int calls{},scripts{};
    std::size_t luaBytes{};
};
using Clock=std::chrono::steady_clock;
inline float ms(Clock::time_point start){return std::chrono::duration<float,std::milli>(Clock::now()-start).count();}
enum Setting { Mass, DragFriction, Elasticity, Angular, Power, Radius, Impulse, Threshold, Roughness, Emission,
               Frequency, Life, Spread, WorldGravity, Ammo, Burst, ParticleTint };

struct ProjectHub {
    bool visible{},guide{true},editName{},requestFocus{};
    Op kind{Op::New};
    std::string name,folder,filter,error;
    std::vector<fs::path> recent;
    std::set<fs::path> guided;
    std::vector<recovery::Entry> rescues;
    std::array<Box,8> buttons{};
};
struct Protection {
    fs::path owner;
    uint64_t observed{},written{},pending{};
    Clock::time_point changed{},lastWrite{};
    std::future<std::string> job;
    bool trouble{},owned{};
};
struct ScriptWindow;
struct App {
    bool storyGraph{true};
    Session s;
    ProjectHub hub;
    Protection protection;
    bool guideDone{},guidePlayed{},guideWanted{},beginnerTest{};
    int guideFocus{},testPhase{};
    std::array<Box,8> guideButtons{};
    void starterGuide();
    void historyPanel();
    void showHub(Op kind=Op::New);
    void hubView();
    void chooseTemplate(Op);
    void enterProject(bool guide=false);
    bool openProject(const fs::path&);
    bool createProject(Op,const fs::path&,bool guide);
    bool restoreProject(size_t);
    void rememberProject();
    void storeRecent();
    void protect(bool force=false);
    void finishProtection(bool clear);
    void smokeGallery(const fs::path& dir);
    bool galleryTest{};
    void smokeBeginner(const fs::path& dir);
    Stage stage,editStage;
    Canvas c;
    fs::path home,projects;
    HWND window{};
    LibraryState library;
    ToolsState tools;
    bool graphFocused{};
    int object3D{},drag3D{},axis3D{},lastScene3D{-1};
    Camera3D orbit;
    V3 origin3D{},map3D{};
    float orbitYaw{},orbitPitch{},range3D{};
    std::string asset3D;
    void graphPanel();
    // Per-component logic is independent of the legacy scene event graph.
    struct LogicEditorState;
    std::shared_ptr<LogicEditorState> logicUi;
    bool logicVisible{};
    bool logicFitNext{};
    bool componentOpen{};
    Box componentTile[int(ComponentKind::Count)]{},componentDrop{},componentButton{};
    bool componentSpatial{};
    int componentOwner{};
    void componentEditor();
    void componentEntry(bool spatial,int id);
    void composeProject(const fs::path&);
    fs::path composeFile;
    Box logicCanvas{};
    void openLogic(bool spatial,int object,int slot);
    void logicEditor();
    bool addLogicFunction(const std::string& name);
    bool selectLogicFunction(const std::string& name);
    LogicGraph* currentLogicGraph();
    void showLogicBreak();
    void revealLogicOp(int op);
    Box logicPalette(int op) const;
    Box logicNodeBox(int id) const;
    Vec2 logicPin(int id,int socket) const;
    void pluginsPanel();
    void catalogPanel();
    void refreshTools();
    void spaceView();
    // Scene-space joint manipulator. The slot refers to the authored object.
    void editConstraint(int object,int slot);
    int jointSlot{-1},jointObject{},jointScene{},jointDrag{};
    Box jointAnchor{},jointTarget{};
    Vec2 jointPress{};
    V3 jointInitial{},jointPartner{};
    bool jointMoved{},jointBoth{},showColliders{true};
    void spaceTree();
    void spaceInspector();
    void spaceAdd(int index);
    void spaceOp(Op op);
    void select3D(int id);
    void resetOrbit();
    void spaceTools();
    bool navDebug{},sculpt{},sculptStroke{},snapSurface{true};
    int brush{},newResolution{129};
    float brushSize{4},brushRate{3},plane{},newSpan{160};
    bool brushTerrain(V3 point,float dt,bool reverse=false);
    // Brush modes 0..8 retain their existing meanings. A stamp uses world X/Z.
    enum TerrainTool { MudPaint=9, MudErase, RiverCut, Slope, Bollard, Boulder, Cargo, Truck };
    float mudPressure{1},riverLevel{-.08f},riverDepth{.64f},propSize{1},propYaw{};
    bool riverWater{true},trackPrevious{};
    V3 lastTrackPoint{};
    bool makeTestTerrain(float span=64,int n=257);
    bool focusTerrainBrush(int mode,float x,float z,float radius=2);
    int terrainStamp(int mode,float x,float z,float radius,float value=1,float yaw=0);
    void smokeHighlands(const fs::path& dir);
    void previewChoreography(Space&);
    std::shared_ptr<const std::vector<Object3D>> cachedFoliage;
    Frontier foliageConfig;
    Terrain foliageField;
    int foliageX{},foliageZ{};
    float previewPose8{-1};
    bool showFootIK{},showBodyIK{},showMatch{};
    bool openPrefab3D{};
    int prefabFocus{};
    float wildGoto[2]{};
    void prefabWorkshop();
    TerrainView editPages;
    bool openSet{},marquee{},pathMode{},ringMode{},editPaging{};
    int editRange{};
    float groupX{},groupY{};
    std::set<int> group3D;
    struct StartPose {int id;V3 pos,rotation,size;};
    std::vector<StartPose> poses;
    void planWorld();
    void chooseProp(int id,bool extend);
    bool scatterPath(int count,float spread,bool tangent,bool circle=false);
    bool moveSet(V3 delta,float yaw,float factor,bool ground);
    bool storeView(const std::string& name);
    bool recallView(int index);
    std::vector<V3> routeNodes;
    int floraKind{},floraPressure{11};
    void smokeQuest(const fs::path& dir);
    void smoke3D(const fs::path& dir);
    fs::path workspace;
    void* graphics{};
    bool uiReady{},first{true},openPanel[PanelCount]{};
    int setup{-1},focusPanel{-1},layoutTask{},selectedLayout{},focusFrames{};
    unsigned dockRoot{};
    float scale{1};
    ImFont* bold{};
    Box sceneArea{},gameArea{},playButton{},exportButton{},lastDrop{};
    Vec2 mouse{-10,-10},start{},base{},clickAt{},grab{},sizeBase{};
    int draggingId{},activeView{};
    bool gameHeld{},gameInput{},focusLost{},cameraFrame{},gameVisible{},showGrid{},wantCommand{};
    bool record{},collect{true},pinLog{true},wrapLog{true},showLog[3]{true,true,true};
    int logChoice{-1},logSerial{},logLast{},sampleSel{-1};
    std::string logQuery,treeQuery,commands;
    std::deque<LogEntry> messages;
    std::deque<Sample> samples;
    Sample current{};
    bool autoGameBudget{};
    int budgetScene{-1};
    fuya::ResolutionController gameBudget;
    Clock::time_point sampleTime{Clock::now()};
    bool mergeLog{true};
    std::map<int,Box> treeRows;
    std::set<int> collapsed,extras;
    unsigned previewRev{~0u};
    std::array<void*,4096> thumbs{};
    std::array<void*,5> balls{};
    std::string cachedLayout;
    struct PreviewCache {
        Scene design;
        unsigned revision{};
        void* device{};
        void* texture{};
        int w{},h{};
        unsigned tw{},th{};
        float zoom{},x{},y{};
        bool debug{};
    };
    std::array<PreviewCache,2> cachedViews;
    float sceneFit{1};
    void initUI();
    void shutdownUI();
    void syncDevice();
    void shortcuts();
    void revealPanel(int panel);
    void mainMenu();
    void workspaceUI();
    void dockLayout(int preset);
    void saveLayout(const fs::path&);
    bool loadLayout(const fs::path&);
    void views(bool game);
    void createMenu();
    void sceneList();
    void animation();
    void profiler();
    void console();
    void log(std::string text,int level=0);
    void sample();
    void* thumbnail(int index);
    void* swatch(int index);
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
    struct TimelineHit { int frame;PhysicsEvent hit; };
    std::vector<TimelineHit> timelineHits;
    Box scrubPhysics{},timelineBack{};
    void physicsPanel();
    void seekPhysics(int frame);
    Vec2 pan{},panBase{},scrubOrigin{};
    float viewZoom{1},initialValue{},initialAngle{},artClock{};
    std::array<float,160> particleLog{},contactLog{};
    unsigned sampleIndex{};
    std::wstring feedback;
    bool shaderError{};
    void setView(float z,Vec2 at);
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
    void tick();
    void paint(const fs::path& shot={});
    void hierarchy();
    void jumpList(int field);
    void stopPreview();
    void seek(float x);
    void sceneChanged();
    Box surface() const;
    Vec2 logical(Vec2 p) const;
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
