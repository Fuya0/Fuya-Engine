#include "session.hpp"
#include "fuya/prefab_transfer.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace studio;

void check(bool ok, const char* name) {
    if (!ok) throw std::runtime_error(name);
}

// CTest sets the working directory to the build tree. Never reuse another
// invocation's directory or demo assets, even when tests run concurrently.
struct Workspace {
    fs::path root = fs::current_path() / ("session-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path blank = root / L"空白项目" / L"航行测试.fuya";
    fs::path sample = root / "sample" / "sample.fuya";

    fs::path multi=root/"multi"/"multi.fuya";
    fs::path campaign=root/"campaign"/"start.fuya";
    fs::path range=root/"range"/"range.fuya";
    fs::path tree=root/"tree"/"tree.fuya";
    Workspace() { check(fs::create_directory(root), "workspace collision"); }
    ~Workspace() {
        std::error_code ec;
        for (const auto& file : {blank, sample, multi, campaign, range, tree}) {
            const auto assets = file.parent_path() / "assets";
            for (const auto* name : {"motion.lua", "pickup.wav", "orbit.lua", "fly.lua"}) fs::remove(assets / name, ec);
            fs::remove(assets, ec);
            fs::remove(file, ec);
            fs::remove(file.parent_path(), ec);
        }
        fs::remove(root, ec);
    }
};

void testPrefabAssembly(const fs::path& root) {
    namespace pref=prefab3d;
    Project world;auto& m=world.space;
    m.enabled=true;m.adventure=true;
    m.surfaces={surfacePreset(0),surfacePreset(3)};
    Object3D base;base.id=11;base.name="灯座";base.pos={14,2,10};base.size={1,4,1};
    Object3D gem;gem.id=17;gem.name="晶体";gem.pos={16,5,10};gem.liveSurface=2;gem.shape=Mesh3D::Crystal;
    m.objects={base,gem};
    check(!pref::capture(m,{11,13},"错误引用")&&!pref::capture(m,{11,17},"##bad")&&m.prototypes.empty(),"prefab input guard");
    int model=pref::capture(m,{11,17},"引航灯");
    check(model&&validPrefabs(m)&&m.prototypes.size()==2,"extract model");
    check(!pref::capture(m,{17},"嵌套"),"no nested parts");
    int copy=pref::place(m,model,{100,4,-60},90,2);
    check(copy&&pref::members(m,copy).size()==2&&validPrefabs(m),"place assembly");
    auto* light=m.find(copy+1);
    check(light&&std::abs(light->pos.x-100)<.001f&&std::abs(light->pos.z+64)<.001f&&light->pos.y==10,"placed orientation");
    light->prefab.locks=pref::Material;light->color=0xab2526;light->liveSurface=0;
    m.find(17)->pos.x+=1;m.find(17)->name="更新的晶体";m.find(17)->color=0x33eeaa;
    check(pref::sync(m,17,true)&&light->color==0xab2526&&!light->liveSurface&&
          light->name=="更新的晶体"&&std::abs(light->pos.z+66)<.001f,"preserve protected material and pivot");
    check(pref::sync(m,copy,true)&&m.find(17)->color==0x33eeaa,"locks do not leak back to master");
    check(pref::sync(m,copy,false)&&light->liveSurface==2&&light->color==0x33eeaa&&!light->prefab.locks,"revert");
    check(pref::reposition(m,copy,{0,3,0},0,1)&&std::abs(light->pos.x-3)<.001f,"repose");
    check(!pref::place(m,model,{},0,200)&&m.objects.size()==4,"scale bound");
    int invalid=m.find(17)->prefab.instance;m.find(17)->prefab.instance=538;
    check(!validPrefabs(m),"orphan member");m.find(17)->prefab.instance=invalid;
    auto temp=m;temp.objects.pop_back();check(!validPrefabs(temp),"incomplete assembly");
    temp=m;temp.prototypes[0].role=Role3D::Enemy;check(!validPrefabs(temp),"invalid gameplay master");
    temp=m;temp.objects.back().prefab.part=1;check(!validPrefabs(temp),"duplicate mapping");
    temp=m;temp.objects.back().prefab.locks=16;check(!validPrefabs(temp),"unknown overrides");
    temp=m;temp.prototypes.front().pos.y=8;check(!validPrefabs(temp),"shifted root");
    temp=m;std::reverse(temp.objects.begin(),temp.objects.end());
    check(validPrefabs(temp)&&pref::sync(temp,17,false),"stable part lookup");
    temp=m;check(pref::unlinkInstance(temp,17)&&!temp.find(11)->prefab.model&&validPrefabs(temp),"unpack");
    check(pref::remove(temp,model)&&temp.prototypes.empty()&&temp.objects.size()==4&&!temp.find(copy)->prefab.model,"remove master");
    temp=m;temp.find(17)->role=Role3D::Mover;temp.find(17)->travel={1,1,3};
    check(pref::sync(temp,17,true)&&pref::reposition(temp,copy,{0,0,0},90,2),"reposition moving platform");
    auto travel=temp.find(copy+1)->travel;
    check(std::abs(travel.x-6)<.001f&&std::abs(travel.z+2)<.001f&&travel.y==2,"local motion in scaled assembly");
    temp.find(17)->size.y=999;auto oversized=temp;
    check(!pref::sync(temp,17,true)&&temp==oversized,"overflow on distant sibling must be atomic");
    temp=m;auto* lock=temp.find(copy+1);
    lock->pos={7,8,9};lock->visible=false;lock->shape=Mesh3D::Cylinder;lock->color=123;
    lock->prefab.locks=pref::Transform|pref::Identity|pref::Component;
    check(pref::sync(temp,17,true)&&lock->pos==V3{7,8,9}&&!lock->visible&&lock->shape==Mesh3D::Cylinder&&lock->color!=123,"member lock channels");
    std::string err;
    auto file=root/"assembly.fuya";
    check(saveProject(world,file,err),"save linked scene");
    Project restored;check(loadProject(restored,file,err)&&restored.space==m,"linked scene roundtrip");
    restored.space.objects.pop_back();
    check(!saveProject(restored,file,err),"invalid scene rejected");
    check(loadProject(restored,file,err)&&restored.space==m,"invalid scene did not overwrite");
    auto portable=root/"kit"/"assembly.fuya";
    check(pref::exportModel(world,model,portable,err),"export master");
    check(!pref::exportModel(world,model,portable,err),"protect previous export");
    Project kit;check(loadProject(kit,portable,err)&&kit.space.surfaces.size()==1&&kit.space.objects.size()==2,"load minimal master");
    Project destination;destination.space.enabled=true;destination.space.surfaces={surfacePreset(1)};
    int imported=pref::copyModel(destination,kit,kit.space,kit.space.prototypes.front().id,"旅灯",err);
    check(imported&&destination.space.prototypes.back().liveSurface==2&&destination.space.surfaces[1]==m.surfaces[1],"cross-project graph remap");
    check(!pref::copyModel(destination,kit,kit.space,imported,"旅灯",err),"duplicate name");
    Project textured;
    textured.space.enabled=true;gem.liveSurface=0;gem.albedoMap="gem.png";textured.space.objects={gem};
    int source=pref::capture(textured.space,{17},"贴图");
    auto old=destination.space;
    check(!pref::copyModel(destination,textured,textured.space,source,"贴图",err)&&destination.space==old,"missing dependency must be atomic");
    textured.assets.push_back({"gem.png",Kind::Image,"new"});
    destination.assets.push_back({"Gem.PNG",Kind::Image,"old"});
    auto withTexture=pref::copyModel(destination,textured,textured.space,source,"贴图",err);
    check(withTexture&&destination.assets.size()==2&&destination.assets[0].data=="old"&&
          destination.asset(destination.space.prototypes.back().albedoMap)->data=="new","case-insensitive asset collision");
    check(pref::copyModel(destination,textured,textured.space,source,"副本",err)&&destination.assets.size()==2,"reuse matching dependency");
    std::error_code ec;
    fs::remove(portable,ec);fs::remove(portable.parent_path(),ec);fs::remove(file,ec);
}

void testPrefabHistory(){
    Session editor;
    auto& m=editor.project.space;m.enabled=true;
    Object3D a;a.id=7;a.name="墙";a.role=Role3D::Wall;
    Object3D b;b.id=11;b.name="檐";b.pos={1,0,0};
    m.objects={a,b};
    editor.mark();
    int model=prefab3d::capture(m,{7,11},"街角");
    check(model&&m.prototypes.size()==2,"history capture");
    editor.undo();check(m.prototypes.empty()&&!m.find(7)->prefab.model,"undo capture");
    editor.undo(true);check(validPrefabs(m)&&m.prototypes.size()==2,"redo capture");
    editor.mark();
    int id=prefab3d::place(m,model,{30,2,10},60,2);
    check(id&&m.objects.size()==4,"history place");
    auto before=m;editor.mark();m.find(11)->size.y=77;
    check(prefab3d::sync(m,11,true)&&m.find(id+1)->size.y==154,"history sync");
    editor.undo();check(m==before,"whole instance edit undo");
    editor.undo();check(validPrefabs(m)&&m.objects.size()==2,"undo placement");
}
void testEditing(const fs::path& file) {
    Session s;
    check(s.fresh(file) && s.project.entities.empty() && !s.dirty && s.document == file,
          "create blank document");
    check(!s.fresh(file), "fresh overwrote existing file");
    s.create(Shape::Ship);
    check(s.selected() && s.selected()->control && s.selected()->collider && s.dirty, "ship defaults");
    const int ship = s.selection;
    const auto x = s.selected()->x;
    s.mark();
    s.move({20, -5});
    s.project.title = "航行测试 · 甲";
    s.undo();
    check(s.selected()->x == x && s.project.title == "航行测试", "undo grouped edit");
    s.undo(true);
    check(s.selected()->x == x + 20 && s.project.title == "航行测试 · 甲", "redo grouped edit");
    s.duplicate();
    const auto copy = s.selection;
    check(copy != ship && s.project.entities.size() == 2 && s.selected()->x == x + 44, "duplicate");
    s.order(-1);
    check(s.project.entities.front().id == copy && s.selection == copy, "reorder selection");
    s.remove();
    check(s.selection == ship && s.project.entities.size() == 1, "remove duplicate");
    s.undo();
    check(s.selected() && s.selection == copy && s.project.entities.size() == 2, "undo removal");
    s.undo(true);
    check(s.newScript() && s.selected()->script == "motion.lua" && s.project.assets.size() == 1,
          "create attached script");
    s.create(Shape::Label);
    s.bind("motion.lua");
    check(s.selected()->script == "motion.lua" && !s.removeResource(0), "bound resource protection");
    s.undo();
    check(s.selected()->script.empty(), "undo binding");
    s.undo(true);
    check(s.selected()->script == "motion.lua", "redo binding");
    check(s.save() && !s.dirty && fs::exists(file.parent_path() / "assets" / "motion.lua"), "save");
}

void replaceScript(const fs::path& path, const std::string& source) {
    // Different file sizes make the change observable on coarse timestamp filesystems.
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << source;
    out.close();
    check(out.good(), "external script write");
}

void testPreview(const fs::path& file) {
    const auto script = file.parent_path() / "assets" / "motion.lua";
    Session s;
    check(s.open(file) && s.project.title == "航行测试 · 甲" && s.project.entities.size() == 2 &&
          s.project.entities[0].script == "motion.lua" && s.project.entities[1].script == "motion.lua",
          "reopen scene and bindings");
    check(s.play() && s.running && !s.paused, "enter play mode");
    const auto& edit = s.project.entities.front();
    const auto worldX = [&] { return s.game.world().entities.front().x; };
    const auto angle = [&] { return s.game.world().entities.front().angle; };
    const float initialX = edit.x;
    Pad right;
    right.right = true;
    check(s.step(right) && angle() > 0 && worldX() > initialX && edit.x == initialX, "preview isolation");
    s.create(Shape::Box);
    s.remove();
    s.move({20, 20});
    check(s.project.entities.size() == 2 && edit.x == initialX, "editing while running");
    s.paused = true;
    const auto pausedTime = s.game.world().time;
    check(!s.step(right) && s.game.world().time == pausedTime, "pause");
    s.paused = false;

    const std::string first = "function update(self,dt) self.angle=self.angle+2 end";
    auto prior = angle();
    const auto moved = worldX();
    check(s.editScript("motion.lua", first) && s.reloads == 1 && angle() == prior &&
          worldX() == moved && readScript(script) == first, "hot reload without reset");
    check(s.step({}) && angle() == prior + 2, "internal edit live");
    prior = angle();
    check(!s.editScript("motion.lua", "function update(") && s.failed && s.reloads == 1 &&
          readScript(script) == first && s.project.asset("motion.lua")->data == first,
          "invalid script rollback");
    check(s.step({}) && angle() == prior + 2, "old version after internal error");

    const std::string external = "function update(self,dt) self.angle=self.angle+13 end\n-- external\n";
    replaceScript(script, external);
    prior = angle();
    s.watch();
    check(s.reloads == 2 && !s.failed && angle() == prior && s.project.asset("motion.lua")->data == external,
          "watch accepted external version");
    s.watch();
    check(s.reloads == 2 && s.step({}) && angle() == prior + 13, "watch duplicated update");
    const std::string broken = "function update(self,dt) error('bad first frame') end";
    replaceScript(script, broken);
    prior = angle();
    s.watch();
    check(s.failed && s.reloads == 2 && readScript(script) == broken &&
          s.project.asset("motion.lua")->data == external && s.step({}) && angle() == prior + 13,
          "watch preserved external file and last working VM");

    const std::string fixed = "function update(self,dt) self.angle=self.angle+21 end\n-- fixed\n";
    replaceScript(script, fixed);
    prior = angle();
    s.watch();
    check(!s.failed && s.reloads == 3 && s.step({}) && angle() == prior + 21, "watch recovery");
    s.stop();
    check(!s.running && !s.step(right) && s.project.entities.front().x == initialX &&
          s.project.entities.front().angle == 0, "stop restores editor state");
    check(s.save(), "save external revision");
    Session reopened;
    check(reopened.open(file) && reopened.play() && reopened.step({}) &&
          reopened.game.world().entities.front().angle == 21, "edited script after relaunch");
}

void testSample(const fs::path& file) {
    Session sample;
    check(sample.fresh(file, true) && sample.project.goal == 5 && sample.project.lives == 3 &&
          sample.project.asset("orbit.lua") && sample.project.asset("pickup.wav"), "sample assets");
    check(sample.play(), "sample startup");
    int sounds = 0;
    const auto move = [&](int x, int y, int frames) {
        Pad input;
        input.left = x < 0;
        input.right = x > 0;
        input.up = y < 0;
        input.down = y > 0;
        for (int i = 0; i < frames; ++i) {
            check(sample.step(input) && !sample.failed, "sample simulation");
            for (const auto& sound : sample.game.world().sounds)
                if (sound == "pickup.wav") ++sounds;
        }
    };
    // Start at the ship, collect the central gem, sweep the left side and
    // cross the safe corridor above the lower patrol to the two eastern gems.
    move(0, -1, 70);
    move(-1, 0, 132);
    move(1, 0, 69);
    move(0, -1, 42);
    move(0, 1, 25);
    move(1, 0, 159);
    move(0, -1, 26);
    move(1, 0, 44);
    move(0, 1, 85);
    const auto& world = sample.game.world();
    check(world.phase == Phase::Won && world.score == 5 && world.lives == 3 && sounds == 5,
          "sample victory with five pickups and no damage");
    check(world.entities.back().angle != 0, "sample Lua patrol");
    sample.stop();
    check(sample.play() && sample.game.world().score == 0 && sample.game.world().time == 0,
          "clean replay");
}
void testAuthoring(const fs::path& file) {
    Session s;
    check(s.fresh(file), "new 0.4 project");
    s.create(Shape::Button);
    const int button=s.selection;
    check(s.addScene("板块二") && s.project.sceneId==2, "add scene");
    s.create(Shape::Star);
    s.selected()->motion=Motion::Bob;
    check(s.makePrefab("金币"),"make prefab");
    check(s.addScene("板块三"),"third");
    check(s.placePrefab(1),"place in another scene");
    s.move({34,0});
    s.selected()->amount=22;
    check(s.syncPrefab() && s.project.scene(2)->entities.front().amount==22,"propagate");
    s.selected()->amount=17;
    check(s.syncPrefab(true) && s.selected()->amount==22 && s.selected()->x==514, "revert, preserving placement");
    check(s.removePrefab(1)&&s.selected()->prefab==0,"detach all");
    s.undo();
    check(s.selected()->prefab==1&&s.project.prefabs.size()==1,"undo library removal");
    check(s.selectScene(1),"menu");
    s.project.find(button)->target=2;
    check(s.selectScene(2)&&!s.removeScene(),"prevent dangling link");
    s.project.zoom=1.85f;s.project.follow=true;s.project.onWin=3;
    s.selection=s.project.entities.front().id;
    s.selected()->motion=Motion::Keys;
    check(s.keyframe({0}) && s.keyframe({1,60,70,360,1.5f}) && s.keyframe({.5f,20,40,120,1.25f}),"record keys");
    check(s.save()&&s.open(file),"restore all scenes");
    auto k=pose(*s.selected(),1.5f);
    check(k.x==520&&k.y==325&&k.angle==240&&k.w==41*1.375f,"interpolate keys after reopen");
    check(!s.keyframe({.25f,0,0,0,-.5f}),"reject invalid scale");
    check(s.project.sceneId==2 && s.project.zoom==1.85f && s.project.onWin==3,"editor state");
    check(s.play() && s.game.world().sceneId==1,"entry");
    Pad p;p.click=true;p.mx=480;p.my=270;
    check(s.step(p)&&s.game.world().sceneId==2,"menu click");
    s.stop();
    check(s.selectScene(3)&&s.play(true)&&s.game.world().sceneId==3,"play here");
    s.stop();
    Entity actor;actor.control=true;actor.x=800;actor.y=80;
    auto center=cameraCenter(*s.project.scene(2),960,540,{actor});
    const Vec2 a{242,89};
    check(center.x>680&&center.y>140&&length(toWorld(toScreen(a,center,1.85f,960,540),center,1.85f,960,540)-a)<.01f,"camera mapping");
    check(pose(s.project.entities.front(),.5f).y==292,"pose sampling");
}

void testHierarchy(const fs::path& file) {
    Session s;
    int notices=0,errors=0;
    s.logSink=[&](const std::wstring& msg,bool error){if(!msg.empty())++notices;if(error)++errors;};
    check(s.fresh(file),"create hierarchy");
    s.create(Shape::Box);
    const int child=s.selection;
    s.transform(child,150,100,12,8,0);
    s.create(Shape::Ball);
    const int leaf=s.selection;
    s.transform(leaf,200,100,16,16,0);
    s.create(Shape::Box);
    const int root=s.selection;
    s.transform(root,100,100,40,40,0);
    check(s.reparent(child,root)&&s.reparent(leaf,child)&&s.project.find(leaf)->x==200,
          "reparent keeps world placement");
    check(!s.reparent(root,leaf)&&!s.reparent(child,9999)&&!s.reparent(root,root),"reject invalid tree");
    s.create(Shape::Panel);
    check(!s.reparent(root,s.selection)&&errors==4&&notices>errors,"cross-layer cycle and log sink");
    s.selection=root;s.mark();
    s.transform(root,250,260,80,80,90);
    auto* result=s.project.find(leaf);
    check(result->x==250&&result->y==460&&result->angle==90&&result->w==32,"rotate scale descendants");
    s.undo();
    check(s.project.find(leaf)->x==200&&s.project.find(child)->w==12,"tree undo");
    s.undo(true);
    s.move({15,3});
    check(s.project.find(child)->x==265&&s.project.find(leaf)->y==463,"move non-contiguous descendants");
    s.selection=child;
    check(s.makePrefab("支架")&&!s.project.prefabs.front().parent&&s.syncPrefab()&&
          !s.project.prefabs.front().parent&&s.syncPrefab(true)&&s.selected()->parent==root,
          "prefab must preserve scene relationships");
    s.selection=root;
    s.duplicate();
    const int copied=s.selection;
    check(copied!=root&&s.project.entities.size()==7,"duplicate subtree");
    const int copiedChild=s.project.entities[4].id;
    check(s.project.entities[4].parent==copied&&s.project.entities[5].parent==copiedChild&&
          s.project.entities[5].x==289,"duplicate rewires child references");
    check(s.save()&&s.open(file)&&s.project.find(copiedChild)->parent==copied,"reload tree");
    s.selection=root;s.remove();
    check(s.project.entities.size()==4&&!s.project.find(leaf)&&s.project.find(copiedChild),"delete subtree");
    s.undo();
    check(s.selection==root&&s.project.find(leaf)->parent==child,"restore subtree");
    check(s.reparent(child,0)&&s.project.find(child)->x==265,"detach preserving pose");
}

void testConsole() {
    Session s;
    s.create(Shape::Box);
    s.project.assets.push_back({"log.lua",Kind::Lua,
        "function update(self,dt) print('hello') warn('warning') end"});
    s.selected()->script="log.lua";
    int logs=0,warnings=0;
    s.logSink=[&](const std::wstring& msg,bool error){
        check(!error,"console warnings are nonfatal");
        if(msg.starts_with(L"[Lua] log.lua"))++logs;
        if(msg.starts_with(L"[警告] [Lua] log.lua"))++warnings;
    };
    check(s.play(),"console start");
    for(int i=0;i<120;++i)s.step({});
    check(logs==32&&warnings==32&&!s.failed,"session console rate limit");
    s.step({});
    check(logs==33&&warnings==33,"console rate reset");
}

void testCampaign(const fs::path& file) {
    Session s;
    check(s.adventure(file)&&s.open(file)&&s.play(),"start five-scene game");
    auto scene=[&](){return s.game.world().sceneId;};
    auto input=[&](Pad key,int steps,int expected) {
        for(int i=0;i<steps&&scene()!=expected;++i) check(s.step(key)&&!s.failed,"step campaign");
        check(scene()==expected,"level transition");
    };
    input({.action=true},5,2);
    input({.right=true},400,3);
    for(int i=0;i<120;++i) s.step({.left=true});
    for(int i=0;i<156;++i) s.step({.up=true});
    input({.right=true},315,4);
    check(s.game.world().totalScore==6&&s.game.world().totalTime>2.9f,"final tally");
    const float time=s.game.world().totalTime;
    s.step({});
    check(s.game.world().totalTime==time,"frozen time");
    input({.click=true,.mx=377,.my=399},3,1);
    s.step({});
    input({.action=true},3,2);
    check(s.game.world().totalScore==0,"reset score");
    for(int i=0;i<80;++i)s.step({.up=true});
    input({},200,5);
    s.step({});
    input({.action=true},3,2);
    check(s.game.world().lives==2&&s.game.world().totalScore==0,"retry after loss");
}
void testBuildRange(const fs::path& file) {
    Session s;
    check(s.fresh(file) && s.device(0) && s.device(2),"blank scene with floor and launcher");
    check(!s.device(2),"prevent second launcher");
    s.duplicate();
    check(s.project.entities.size()==2,"prevent launcher duplication");
    check(s.device(3),"add a reactor");
    s.project.goal=1;
    check(s.save() && s.open(file) && s.play(),"reload range");
    for(int i=0;i<300;i++)s.step({});
    check(s.game.world().score==0&&s.game.world().detonations==0,"stable tower before launch");
    auto a=s.game.world().anchor;
    Pad pad;pad.mx=a.x;pad.my=a.y;pad.click=true;
    s.step(pad);pad.mx-=85;pad.my+=8;s.step(pad);
    check(s.game.world().aiming,"drag preview");
    pad.click=false;s.step(pad);
    for(int i=0;i<340&&s.game.world().phase==Phase::Playing;++i)s.step({});
    check(s.game.world().phase==Phase::Won&&s.game.world().score==1,"one shot goal");
}
} // namespace

int main() {
    try {
        Workspace files;
        testPrefabAssembly(files.root);
        testPrefabHistory();
        testEditing(files.blank);
        testPreview(files.blank);
        testSample(files.sample);
        testAuthoring(files.multi);
        testHierarchy(files.tree);
        testConsole();
        testCampaign(files.campaign);
        testBuildRange(files.range);
        std::cout << "Session tests passed: editing, persistence, live Lua and sample victory\n";
    } catch (const std::exception& error) {
        std::cerr << "Session test failed: " << error.what() << '\n';
        return 1;
    }
}
