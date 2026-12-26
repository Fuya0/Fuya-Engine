#include "editor.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstring>
#include <stdexcept>
#include <cmath>
#include <format>

namespace studio {
// Exercise both command routing and actual Dear ImGui hit testing using the
// same render backend and frame lifecycle as an interactive project.
void App::smoke(const fs::path& dir) {
    fs::create_directories(dir);
    const auto sandbox=dir/(L"studio-"+std::to_wstring(GetTickCount64()));
    auto require=[&](bool ok,const char* action){
        if(!ok)throw std::runtime_error(std::string(action)+" / "+utf8(s.message));
    };
    auto frame=[&](int n=1){for(int i=0;i<n;++i)paint();};
    auto pos=[](Box b){return Vec2{b.x+b.w/2,b.y+b.h/2};};
    auto send=[&](Vec2 at,int state=-1) {
        ImGui::GetIO().AddMousePosEvent(at.x,at.y);
        if(state>=0)ImGui::GetIO().AddMouseButtonEvent(0,state!=0);
        paint();
    };
    auto mouseDrag=[&](Vec2 from,Vec2 to){
        send(from);send(from,1);send(to);send(to);send(to,0);
    };
    auto press=[&](Op op,int arg=0) {
        if(op==Op::Seek){preview=false;previewAt=s.selected()->period*.5f;record=s.selected()->motion==Motion::Keys;return;}
        go(op,arg);
    };
    auto travel=[&](Vec2 from,Vec2 to) {
        revealPanel(s.running?GameView:SceneView);frame(3);
        auto b=s.running?gameArea:surface();
        auto convert=[&](Vec2 pt){return Vec2{b.x,b.y}+pt*(b.w/s.project.width);};
        mouseDrag(convert(from),convert(to));
    };
    projects=sandbox;
    const auto physics=sandbox/L"裂核行动"/L"裂核行动.fuya";
    require(s.demolition(physics)&&s.open(physics),"create studio sample");
    defaults();
    s.say(L"拖动标签可停靠面板    ·    F5 运行    ·    Ctrl+K 搜索命令");
    frame(5);samples.clear();frame(46);paint(dir/L"studio.png");
    require(treeRows.contains(3)&&treeRows.contains(4),"docked hierarchy");
    require(sceneArea.w>300&&playButton.w>20,"scene and transport");
    auto panel=[](int id){return ImGui::FindWindowByName(panels[id]);};
    auto tabCenter=[&](int id){
        const auto& r=panel(id)->DC.DockTabItemRect;
        return Vec2{r.Min.x+20,(r.Min.y+r.Max.y)/2};
    };
    const auto gameTab=tabCenter(GameView);
    require(gameTab.y>51&&gameTab.y<87,"unobstructed Scene and Game tabs");
    mouseDrag(gameTab,gameTab);frame(2);
    require(gameVisible,"switch to Game by clicking its dock tab");
    auto sceneTab=tabCenter(SceneView);mouseDrag(sceneTab,sceneTab);frame(2);
    require(!gameVisible,"switch back to Scene");
    // Drag the first WAV asset from the project browser onto a reactor.
    Vec2 firstTile{};
    for(auto* win:ImGui::GetCurrentContext()->Windows)
        if(win->WasActive&&std::strstr(win->Name,"##tiles")){
            firstTile={win->InnerRect.Min.x+33,win->InnerRect.Min.y+35};break;
        }
    require(firstTile.x>0&&firstTile.y>0,"asset browser tiles");
    mouseDrag(firstTile,pos(treeRows.at(3)));
    require(s.project.find(3)->sound=="launch.wav","Project drag/drop to Hierarchy");
    press(Op::Undo);frame(2);
    require(s.project.find(3)->sound=="blast.wav","asset assignment undo");
    // Exercise save, tear-off and restore with real mouse events.
    auto csv=panel(Monitor);
    const auto csvAt=Vec2{csv->InnerRect.Min.x+167,csv->InnerRect.Min.y+21};
    mouseDrag(csvAt,csvAt);
    bool exportedCSV=false;
    for(auto& file:fs::directory_iterator(workspace))
        if(file.path().extension()==".csv"&&file.file_size()>200)exportedCSV=true;
    require(exportedCSV,"profile capture and CSV export");
    saveLayout(workspace/"test.ini");
    auto gameLabel=tabCenter(GameView);
    send(gameLabel);send(gameLabel,1);send({gameLabel.x+12,gameLabel.y+55});send({gameLabel.x+25,gameLabel.y+118});send({gameLabel.x+42,gameLabel.y+156});
    send({gameLabel.x+42,gameLabel.y+156},0);frame(3);
    require(!panel(GameView)->DockIsActive||panel(GameView)->DockId!=panel(SceneView)->DockId,"detach Game by dragging its tab");
    require(loadLayout(workspace/"test.ini"),"load serialized custom layout");frame(5);
    require(panel(GameView)->DockId==panel(SceneView)->DockId,"restore merged tabs");
    setup=1;frame(5);
    require(gameVisible&&gameArea.w>190&&sceneArea.w>190&&gameArea.x>=sceneArea.x+sceneArea.w-4,"dual view");
    paint(dir/L"dual.png");
    require(loadLayout(workspace/"test.ini"),"restore saved dock layout");frame(5);
    require(selectedLayout==0&&sceneArea.w>500,"restored layout");
    require(!loadLayout(workspace/"missing.ini"),"missing layout");
    auto child=pos(treeRows.at(4)),parent=pos(treeRows.at(3));
    mouseDrag(child,parent);
    require(s.project.find(4)->parent==3,"drop node onto parent");
    press(Op::Select,3);
    float oldX=s.project.find(4)->x;
    travel({656,368},{633,358});
    require(s.project.find(4)->x<oldX-15,"descendant moves via scene tool");
    press(Op::Undo);require(s.project.find(4)->x==oldX,"undo parent transform");
    require(s.save()&&s.open(physics)&&s.project.find(4)->parent==3,"hierarchy round trip");
    defaults();frame(2);paint(dir/L"tree.png");
    require(s.reparent(4,0)&&s.save(),"detach node");
    mouseDrag(pos(playButton),pos(playButton));
    require(s.running,"play toolbar");
    press(Op::Stop);frame(3);
    press(Op::New);
    const auto blank=s.document;
    require(!blank.empty() && s.project.entities.empty() && fs::exists(blank),"new");
    paint();
    go(Op::Create,int(Shape::Ship));
    travel({480,270},{150,268});
    require(s.selected() && s.selected()->x<155,"drag ship");
    go(Op::Create,int(Shape::Gem));
    travel({480,270},{420,268});
    press(Op::Toggle,Hud);
    press(Op::Toggle,Stars);
    s.project.goal=1;
    press(Op::Save);
    require(!s.dirty && s.open(blank) && s.project.entities.size()==2,"save and open");
    press(Op::Play);frame(3);
    pad.right=true;
    for(int i=0;i<116;++i)tick();
    require(s.game.world().phase==Phase::Won,"collect and win");
    frame(3);paint(dir/L"studio-win.png");
    press(Op::Stop);
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export blank game");
    fs::copy_file(s.exported,dir/L"FromBlank.exe",fs::copy_options::overwrite_existing);
    // Build a second scene through the actual scene strip, create a
    // template, instantiate it across scenes and exercise the timeline.
    press(Op::Select,2);
    press(Op::Tab,Prefabs);press(Op::MakePrefab);
    require(s.project.prefabs.size()==1,"save template");
    press(Op::Tab,Scenes);press(Op::AddScene);
    require(s.project.sceneId==2&&s.project.entities.empty(),"create scene");
    press(Op::Tab,Prefabs);press(Op::PlacePrefab,1);
    require(s.selected()&&s.selected()->prefab==1,"place template");
    press(Op::Tab,Timeline);press(Op::MotionType,int(Motion::Bob));press(Op::Seek);
    require(previewAt>.8f && previewAt<1.2f,"scrub timeline");
    press(Op::MotionType,int(Motion::Keys));press(Op::Seek);
    travel({480,270},{572,338});
    require(s.selected()->keys.size()==3&&std::abs(pose(*s.selected(),1).x-572)<2,"record motion");
    press(Op::KeyValue,5);
    require(s.selected()->keys.size()==2,"delete key");
    press(Op::Undo);
    require(s.selected()->keys.size()==3,"undo key removal");
    press(Op::MotionType,int(Motion::Bob));
    press(Op::Rewind);press(Op::Tab,Prefabs);press(Op::SyncPrefab);
    require(s.project.scene(1)->entities[1].motion==Motion::Bob,"cross-scene update");
    go(Op::Create,int(Shape::Button));
    press(Op::Tab,Scenes);press(Op::AddScene);
    go(Op::Create,int(Shape::Label));
    press(Op::SceneSelect,2);press(Op::Select,2);
    press(Op::Destination,2);press(Op::Toggle,ResetScore);
    press(Op::Camera,1);press(Op::Toggle,Follow);
    press(Op::Save);
    require(s.open(blank)&&s.project.sceneId==2&&s.project.follow&&s.project.entities[1].target==3,"restore links");
    press(Op::PlayHere);
    require(s.game.world().sceneId==2,"preview just this scene");
    travel({480,270},{480,270});tick();
    require(s.game.world().sceneId==3,"dispatch a brief button click");
    press(Op::Stop);press(Op::Camera,0);
    const auto sample=sandbox/L"星海拾光"/L"星海拾光.fuya";
    require(s.fresh(sample,true),"create sample");
    refresh();
    press(Op::Play);
    for(int i=0;i<12;++i)tick();
    const auto time=s.game.world().time;
    press(Op::Tab,Resources);
    press(Op::PickAsset,1);
    press(Op::EditScript,-2);
    require(testEdit(L"function update(self,dt) self.angle=121 end"),"reload in script window");
    tick();
    require(s.game.world().entities.back().angle==121 && s.game.world().time>time,"live state");
    require(!testEdit(L"function update("),"reject syntax");
    tick();
    require(s.game.world().entities.back().angle==121,"preserve previous script");
    require(testEdit(L"function update(self,dt) self.angle=141 end") && closeScript(),"repair Lua in place");
    tick();
    require(s.game.world().entities.back().angle==141,"applied repaired version");
    revealPanel(Console);frame(3);paint(dir/L"console.png");
    require(std::any_of(messages.begin(),messages.end(),[](auto& msg){return msg.level==2;}),"console error record");
    press(Op::Stop);
    // Start fresh again, leaving the distributed sample untouched by the negative test.
    require(s.fresh(sandbox/L"demo"/L"星海拾光.fuya",true),"new playable sample");
    refresh();
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"standalone sample");
    fs::copy_file(s.exported,dir/L"StarRun.exe",fs::copy_options::overwrite_existing);
    const auto game=sandbox/L"星潮信使"/L"星潮信使.fuya";
    require(s.adventure(game)&&s.open(game),"reopen campaign");
    tab=Scenes;assetIndex=-1;refresh();
    press(Op::SceneSelect,2);
    press(Op::Camera,1);press(Op::Select,2);press(Op::Tab,Timeline);
    frame(3);paint(dir/L"animation.png");press(Op::Tab,Prefabs);frame(3);paint(dir/L"prefabs.png");
    press(Op::Tab,Scenes);press(Op::Camera,0);
    press(Op::Play);
    require(s.game.world().sceneId==1,"entry differs from currently edited scene");
    travel({184,348},{104,195});tick();
    require(s.game.world().sceneId==2,"menu start");
    pad.right=true;
    for(int i=0;i<405&&s.game.world().sceneId==2;++i)tick();
    require(s.game.world().sceneId==3,"first goal");
    pad={};pad.left=true;
    for(int i=0;i<120;++i)tick();
    pad={};pad.up=true;
    for(int i=0;i<156;++i)tick();
    pad={};pad.right=true;
    for(int i=0;i<322&&s.game.world().sceneId==3;++i)tick();
    require(s.game.world().sceneId==4&&s.game.world().totalScore==6,"results");
    frame(3);paint(dir/L"campaign-win.png");
    press(Op::Stop);
    require(s.project.sceneId==2,"restore edited scene");
    frame(3);press(Op::SceneSelect,1);press(Op::Select,2);press(Op::Tab,Timeline);
    press(Op::Seek);frame(3);paint(dir/L"keyframes.png");
    press(Op::Tab,Scenes);press(Op::SceneSelect,1);press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export full campaign");
    fs::copy_file(s.exported,dir/L"Startide.exe",fs::copy_options::overwrite_existing);
    mouse={-1,-1};assetIndex=-1;s.exported.clear();s.say(L"F5 从菜单试玩   ·   F6 直接进入当前场景   ·   在下方选择场景、预制体、资源和动画");
    frame(3);paint(dir/L"startide-studio.png");
    require(s.open(physics),"reopen physics project");
    defaults();refresh();setup=0;frame(5);
    require(s.selected()&&s.selected()->explosive,"select reactor");
    press(Op::Tab,Materials);frame(4);paint(dir/L"materials.png");
    press(Op::Paint,4);
    require(s.selected()->surface==Surface::Glass,"choose glass shader");
    press(Op::Paint,3);press(Op::Program,2);
    const auto good=s.selected()->shader;
    require(!good.empty()&&!applyShader("color + (")&&s.selected()->shader==good,"shader rollback");
    press(Op::Program,1);
    auto m=s.selected()->mass;
    s.mark();param(Mass,m+.5f);require(s.selected()->mass>m,"set mass");
    press(Op::Undo);require(s.selected()&&s.selected()->mass==m,"restore mass");
    press(Op::Save);require(s.open(physics),"reload material");
    defaults();refresh();setup=1;frame(4);
    press(Op::Play);frame(4);press(Op::Pause);
    auto time0=s.game.world().time;
    press(Op::OneFrame);require(s.paused&&s.game.world().time>time0,"step physics");
    press(Op::Pause);press(Op::OverlayPhysics);
    for(int i=0;i<30;++i)tick();
    require(!s.game.world().contacts.empty(),"rigid contacts");
    paint(dir/L"rigid.png");
    press(Op::OverlayPhysics);
    auto at=[&](Vec2 pt){auto b=gameArea;return Vec2{b.x,b.y}+pt*(b.w/s.project.width);};
    send(at({165,372}));send(at({165,372}),1);tick();
    send(at({73,403}));tick();
    require(s.game.world().aiming,"preview shot");
    paint(dir/L"trajectory.png");
    send(at({73,403}),0);tick();
    require(s.game.world().inFlight,"release");
    int since=0;
    for(int i=0;i<390&&s.game.world().sceneId==1;++i){
        tick();if(i%5==0)paint();
        if(s.game.world().detonations&&++since==18)paint(dir/L"impact.png");
    }
    require(since>18&&s.game.world().sceneId==2&&s.game.world().totalScore==2,"chain detonation");
    for(int i=0;i<40;++i)tick();
    setup=2;frame(5);revealPanel(Console);frame(3);paint(dir/L"profiler.png");
    require(!samples.empty()&&samples.back().resident>0,"collect working set");
    press(Op::Stop);press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export reactor");
    fs::copy_file(s.exported,dir/L"Reactor.exe",fs::copy_options::overwrite_existing);
    smoke3D(dir);
}
} // namespace studio
