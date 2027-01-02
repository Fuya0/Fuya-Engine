#include "fuya/project.hpp"
#include "fuya/rigid.hpp"
#include "fuya/stream.hpp"
#include "fuya/prefab_transfer.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <chrono>
#include <charconv>
#include <iomanip>
#include <bit>
#include <limits>
#include <fstream>
#include <iostream>

namespace {
using namespace fuya::studio;

// One opaque blue pixel and two samples of mono PCM silence.
constexpr unsigned char png[]{
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72,
    68, 82, 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0,
    0, 31, 21, 196, 137, 0, 0, 0, 16, 73, 68, 65, 84, 120,
    1, 1, 5, 0, 250, 255, 0, 112, 170, 255, 255, 6, 192, 3,
    25, 143, 29, 36, 42, 0, 0, 0, 0, 73, 69, 78, 68, 174,
    66, 96, 130
};
constexpr unsigned char wav[]{
    'R','I','F','F', 40,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0,
    1,0,1,0, 192,93,0,0, 128,187,0,0, 2,0,16,0, 'd','a','t','a',4,0,0,0,0,0,0,0
};

template<std::size_t N>
std::string bytes(const unsigned char (&data)[N]) {
    return {reinterpret_cast<const char*>(data), N};
}

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void write(const fs::path& file, const std::string& data) {
    std::ofstream out(file, std::ios::binary);
    out << data;
    out.close();
    check(out.good(), "write test fixture");
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    check(in.is_open(), "open test file");
    return {std::istreambuf_iterator<char>(in), {}};
}

fs::path self() {
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    check(n > 0 && n < path.size(), "locate executable");
    path.resize(n);
    return path;
}

void verify(const Project& p, const std::string& title, const std::string& script) {
    check(p.title == title && p.background == 0x102030 && p.width == 800 && p.height == 440 &&
          p.goal == 31 && p.lives == 2 && p.stars && p.hud, "project metadata round trip");
    check(p.entities.size() == 1 && p.assets.size() == 3, "entity and asset count");
    const auto& e = p.entities.front();
    check(e.id == 7 && e.name == "主角" && e.text == "第一行\n第二行 \"!\"" &&
          e.w == 77 && e.h == 12 && e.x == -1.25f && e.y == 305.25f && e.angle == -10.5f &&
          e.color == 0x3456ef && !e.visible && e.shape == Shape::Sprite &&
          e.body && !e.collider && e.control && e.pickup && !e.hazard && e.bounce &&
          e.vx == 7 && e.vy == -25 && e.gravity == 490 && e.speed == 101, "entity round trip");
    check(p.asset(e.image) && p.asset(e.image)->data == bytes(png) &&
          p.asset(e.sound) && p.asset(e.sound)->data == bytes(wav) &&
          p.asset(e.script) && p.asset(e.script)->data == script, "asset payloads");
}

void launchTestCopy(const fs::path& exe) {
    // The child is a resource-only copy of this test binary. Run from an
    // otherwise empty directory and require it to read every embedded asset.
    std::wstring args = L"\"" + exe.wstring() + L"\" --read-test-project";
    PROCESS_INFORMATION process{};
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    check(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, exe.parent_path().c_str(), &startup, &process), "start exported test");
    const auto wait = WaitForSingleObject(process.hProcess, 15000);
    DWORD code{};
    const bool ok = wait == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &code) && code == 0;
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    check(ok, "standalone embedded project readback");
}

// Construct a v0.3 document independently of today's writer. The centered
// camera must use this old document's non-default dimensions on import.
void legacy(const fs::path& root) {
    std::string doc = "FUYA";
    auto number = [&](unsigned x) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            doc.push_back(static_cast<char>(x >> shift));
    };
    number(1); number(3); doc += "old"; number(0x5080a0);
    number(800); number(600); number(2); number(3); number(1); number(1);
    number(1); number(42); number(3); doc += "gem";
    for (float n : {321.f, 250.f, 48.f, 52.f, -22.f}) number(std::bit_cast<unsigned>(n));
    number(0xff5522); number(1); number(6); // color, visible, Shape::Gem
    for (int i = 0; i < 4; ++i) number(0); // text and asset names
    for (int n : {0,1,0,1,0,0}) number(n);
    for (float n : {0.f, 0.f, 0.f, 340.f}) number(std::bit_cast<unsigned>(n));
    number(0); // assets
    auto path = root / "legacy.fuya";
    write(path, doc);
    Project p;
    std::string error;
    check(loadProject(p, path, error), error);
    check(p.title == "old" && p.entry == p.sceneId && p.scenes.empty() && p.prefabs.empty() &&
          p.width == 800 && p.height == 600 && p.camX == 400 && p.camY == 300 && p.zoom == 1 &&
          p.entities.size() == 1 && p.entities[0].shape == Shape::Gem && p.entities[0].pickup &&
          p.entities[0].angle == -22 && p.entities[0].motion == Motion::None && !p.entities[0].ui,
          "read 0.3 document with sensible defaults");
    check(saveProject(p, path, error) && read(path).at(4) == 20, "upgrade 0.3 on save");
    Project restored;
    check(loadProject(restored, path, error) && restored.find(42) &&
          restored.find(42)->name == "gem" && restored.goal == 2, "reopen upgraded document");

    // An independent hand-written v2 document (0.4, no body or material fields).
    const auto old=doc;
    doc="FUYA";number(2);number(4);doc+="test";
    number(960);number(540);number(4);number(0);number(1);
    number(4);number(4);doc+="menu";
    for(int v:{0x103052,0,3,1,0,0,0})number(v);
    for(float f:{1.f,480.f,270.f})number(std::bit_cast<unsigned>(f));
    number(0);number(1);number(0);number(0);
    const auto v2=root/"legacy04.fuya";
    write(v2,doc);
    check(loadProject(restored,v2,error)&&restored.sceneId==4&&restored.cinematic&&
          !restored.industrial&&restored.acceleration==760&&restored.ammo==0,"read 0.4 scene");
    check(saveProject(restored,v2,error)&&read(v2).at(4) == 20,"upgrade 0.4");
    // Reuse the hand-authored 0.4 header and a 0.3 gem record, then
    // append the enum/float fields added by 0.4 and 0.5.
    doc[4]=3;
    doc.resize(doc.size()-8);
    auto real=[&](float f){number(std::bit_cast<unsigned>(f));};
    number(1);real(810);number(9);number(1);
    doc+=old.substr(47,old.size()-47-4);
    for(int v:{0,0,0,0,0})number(v);
    real(12);real(2);number(2);
    real(1);real(.55f);real(.24f);real(0);
    number(0);number(0);real(10);real(200);real(800);real(100);
    number(2);real(.3f);real(1);number(0);
    number(1);number(76);real(15);real(1);real(300);number(0xff8844);
    number(0);
    const auto v3=root/"legacy05.fuya";
    write(v3,doc);
    check(loadProject(restored,v3,error)&&restored.entities.size()==1&&restored.find(42)&&
          restored.find(42)->parent==0&&restored.find(42)->rigid==Rigid::Dynamic&&
          restored.find(42)->surface==Surface::Plasma&&restored.ammo==9,"read 0.5 physics scene");
    check(saveProject(restored,v3,error)&&read(v3).at(4) == 20,"upgrade 0.5");
    // v4 adds a root parent ID after the entity's emitter record.
    doc[4]=4;number(0);
    const auto v4=root/"legacy06.fuya";write(v4,doc);
    check(loadProject(restored,v4,error)&&restored.find(42)&&!restored.find(42)->parent&&
          !restored.space.enabled&&restored.graph.nodes.empty(),"read 0.6 hierarchy");
    check(saveProject(restored,v4,error)&&read(v4).at(4) == 20&&loadProject(restored,v4,error),"upgrade 0.6");
    doc=old;

    // Exercise replacement of a previous export without running legacy code.
    auto game = root / "legacy.exe";
    fs::copy_file(self(), game);
    std::string pack = "FYPK";
    pack.append(doc, 4, 4);
    for (unsigned shift = 0; shift < 32; shift += 8)
        pack.push_back(static_cast<char>(doc.size() >> shift));
    pack += doc;
    auto handle = BeginUpdateResourceW(game.c_str(), FALSE);
    check(handle != nullptr, "open legacy test template");
    const BOOL added = UpdateResourceW(handle, MAKEINTRESOURCEW(10), L"FUYA_GAME", 0,
                                       pack.data(), static_cast<DWORD>(pack.size()));
    check(EndUpdateResourceW(handle, !added) && added, "write legacy test resource");
    check(exportGame(p, self(), game, error), error);
}


// A schema fixture deliberately independent from encode(). The old wire
// additions are explicit, including the order in which optional fields were
// inserted. Real hierarchy/physics records are covered by legacy()/behaviors().
std::string frozenDocument(unsigned revision) {
    std::string data="FUYA";
    auto u=[&](unsigned value){
        for(int n=0;n<32;n+=8)data.push_back(static_cast<char>(value>>n));
    };
    auto f=[&](float value){u(std::bit_cast<unsigned>(value));};
    auto zeros=[&](int count){while(count-->0)u(0);};
    u(revision);u(5);data+="Codec";u(800);u(600);u(4);u(0);u(1);
    u(4);u(4);data+="Gate";u(0xb1830);u(0);u(3);zeros(4);
    f(1);f(400);f(300);zeros(3);f(760);zeros(2);
    u(8);data+="FVG1";u(0);u(0);
    if(revision>=6){u(0);u(1);} // adventure, clearEnemies
    zeros(3);f(4);f(0);f(37);f(16);f(50);u(1);
    f(-.55f);f(.85f);f(-.38f);f(1.1f);f(25);f(6.8f);f(10.5f);f(-7);
    u(0); // scene objects
    if(revision>=12)u(0); // prototypes
    if(revision>=7){u(0);f(160);zeros(2);} // no terrain
    if(revision>=9){u(0);u(43);u(26);u(2);zeros(2);}
    if(revision>=10){u(0);f(.26f);f(0);f(1.04f);f(1.08f);f(.16f);f(.4f);zeros(2);}
    if(revision>=11){u(0);f(2.6f);f(.52f);f(1);f(1);f(.13f);f(.7f);u(0);u(96);u(0);}
    if(revision>=12){
        u(0);u(1);u(1);u(1);u(3);u(1);u(6);
        f(164);f(.12f);f(1);f(.8f);f(5);f(6);f(24);f(.48f);f(28);f(1);f(25);
        if(revision>=13){u(1);u(0);u(4);f(20);f(.65f);u(0);u(256);zeros(6);}
        if(revision>=14)zeros(4);
        u(0);u(48821);u(4);f(1);f(4);zeros(2);
    }
    if(revision>=8)zeros(3); // quest graph
    if(revision>=15)u(0); // v16-20 append data to populated records only
    u(0); // asset count
    return data;
}

void checkpointVersions(const fs::path& dir){
    // Captured with the 3.15.0 runtime, including a binary state graph.
    // Keep the envelopes literal so an incompatible checksum, level stamp,
    // owner ID or table encoding breaks this test even if both codecs change.
    using namespace std::string_literals;
    const auto state="LUA 1\n4 9 2187784263 21\n1s\5\0\0\0counti\1\0\0\0\0\0\0\0.\n"s;
    const auto scene="4 2584004161 0 0 0.00833333377 0.00833333377 0 37 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n1 100 0\n1 1 3 1 -7 0\n"s;
    const std::string slots[]={
        "FUYA-LUA-1 1782690752\n4 58730827\n"+state,
        "FUYA-SAVE-1 1967521928\n"+scene,
        "FUYA-SAVE-2 2830716373\n"+scene+state,
        "FUYA-SAVE-3 2871311331\n4 86864012 0 0 0.00833333377 0.00833333377 0 37 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n0 0 0\n1 100 0\n1 1 3 1 -7 0\n"+state
    };
    Project p;
    p.title="Codec";p.sceneId=p.entry=4;p.sceneName="Gate";p.width=800;p.height=600;p.camX=400;p.camY=300;
    p.assets={{"t.lua",Kind::Lua,"function update(self,dt) fuya.state.count=(fuya.state.count or 0)+1 self.text=tostring(fuya.state.count) end"}};
    Entity owner;owner.id=9;owner.script="t.lua";owner.name="A";p.entities={owner};
    std::string error;
    for(int i=0;i<4;++i){
        if(i){
            p.space.enabled=p.space.adventure=true;
            Object3D hero,floor;
            hero.id=1;hero.role=Role3D::Player;hero.pos={3,1,-7};hero.size={.8f,2,.8f};
            floor.id=2;floor.role=Role3D::Platform;floor.size={64,1,64};floor.pos={0,-.5f,0};
            p.space.objects={hero,floor};
            p.space.coordinates.enabled=p.space.terrain.endless=i==3;
            p.entities.front().ui=true;
        }
        if(i==2){
            // A valid scene can be authored outside the old ±100 km
            // checkpoint bound, even without floating-origin terrain.
            Project remote=p;
            for(auto& o:remote.space.objects){o.pos.x+=200000;o.pos.z-=200000;}
            Game distantGame;
            auto slot=dir/"distant.sav";
            check(distantGame.start(remote,error),"start distant scene");
            distantGame.tick(1.f/120,{});
            const auto pos=distantGame.world().space.objects.front().pos;
            check(pos.x>100000&&pos.z<-100000,"world-space setup");
            check(distantGame.saveSlot(slot,error),"save distant scene");
            check(distantGame.loadSlot(slot,error)&&distantGame.world().space.objects.front().pos.x==pos.x&&
                  distantGame.world().space.objects.front().pos.z==pos.z,"saved distant scene could not be restored");
        }
        auto target=dir/("slot"+std::to_string(i)+".sav");
        write(target,slots[i]);
        Game g;
        if(!g.start(p,error)||!g.loadSlot(target,error))throw std::runtime_error("checkpoint "+std::to_string(i)+" "+error);
        g.tick(1.f/120,{});
        check(g.world().entities.at(0).text==(i==1?"1":"2")&&read(target)==slots[i],"checkpoint restore mutated input or lost Lua state");
        if(i)check(g.world().expedition.player==1&&g.world().lives==100,"checkpoint actor lost");
        const auto text=g.world().entities.at(0).text;
        const auto time=g.world().time;
        auto bad=dir/"protected.sav";
        auto future=slots[i];future[future.find(' ')-1]='9';
        auto corrupt=slots[i];corrupt.back()='!';
        for(const auto& invalid:{future,corrupt,slots[i].substr(0,20),"unrelated"s,""s}){
            write(bad,invalid);
            check(!g.loadSlot(bad,error)&&!error.empty()&&g.running()&&g.world().time==time&&
                  g.world().entities.at(0).text==text,"invalid checkpoint replaced active state");
            check(!g.saveSlot(bad,error)&&!error.empty()&&read(bad)==invalid,"save overwrote a damaged or unknown checkpoint");
        }
        // A replacement game with the same executable name gets the same
        // save folder. Its first save must not destroy the other game.
        Project foreign=p;
        foreign.title="Another project";
        Game replacement;
        check(replacement.start(foreign,error),error);
        replacement.tick(1.f/120,{});
        check(!replacement.loadSlot(target,error)&&!error.empty(),"foreign progress restored");
        check(!replacement.saveSlot(target,error)&&!error.empty()&&read(target)==slots[i],
              "save overwrote another project's progress");
        check(!fs::exists(dir/".codex/migrations/save-v1"/target.filename()),
              "failed save migrated an unrelated file");
        // In the same project, a player may cross into another level and
        // use the same slot. Resolve the old stamp against its own scene.
        Project travel=p;
        Scene next=p;
        next.sceneId=5;next.sceneName="Next";
        travel.scenes.push_back(next);travel.entry=5;
        Game traveler;
        auto shared=dir/("travel"+std::to_string(i)+".sav");
        write(shared,slots[i]);
        check(traveler.start(travel,error)&&traveler.world().sceneId==5,"start next scene");
        traveler.tick(1.f/120,{});
        check(traveler.saveSlot(shared,error)&&traveler.loadSlot(shared,error)&&traveler.world().sceneId==5,
              "same-project cross-scene save rejected");
        auto priorTemp=target;priorTemp+=L".pending."+std::to_wstring(GetCurrentProcessId());
        write(priorTemp,"unrelated");
        check(g.saveSlot(target,error)&&read(priorTemp)=="unrelated","save clobbered a preexisting staging file");
        check(g.saveSlot(target,error),"repeated manual save");
        if(i==1){
            check(read(target).starts_with("FUYA-SAVE-2 ")&&
                  read(dir/".codex/migrations/save-v1"/target.filename())==slots[i],"save migration lost v1 source");
        }
        Game again;
        check(again.start(p,error)&&again.loadSlot(target,error),"failed to reopen upgraded checkpoint");
        again.tick(1.f/120,{});
        check(again.world().entities.front().text==(i==1?"2":"3"),"resaved state not restored");
        auto folder=dir/("manual"+std::to_string(i));
        again.saveFolder(folder);
        again.tick(1.f/120,{.save=true});
        check(fs::exists(folder/(i?"manual.sav":"scripts.sav")),"manual pad save failed");
        // The player uses F9, the editor F3, other hosts can remap either.
        const auto& notice=again.world().journal.notice;
        check(!notice.empty()&&notice.find("F3")==std::string::npos&&notice.find("F9")==std::string::npos,
              "gameplay hardcoded a host-specific load shortcut");
    }
}

void compatibility(){
    const auto dir=fs::absolute(".codex")/("compat-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    fs::create_directories(dir);
    legacy(dir); // independent v1-v4 records, including an embedded v1 game
    std::string error;
    for(unsigned revision=5;revision<=20;++revision){
        const auto target=dir/("v"+std::to_string(revision)+".fuya");
        const auto bytesBefore=frozenDocument(revision);
        write(target,bytesBefore);
        Project loaded;
        if(!loadProject(loaded,target,error))throw std::runtime_error("decode v"+std::to_string(revision)+" "+error);
        check(loaded.title=="Codec"&&loaded.sceneName=="Gate"&&loaded.entry==4&&loaded.sceneId==4&&
              loaded.camX==400&&loaded.camY==300&&loaded.width==800&&loaded.height==600&&
              read(target)==bytesBefore,"legacy read mutated data");
        if(!saveProject(loaded,target,error))throw std::runtime_error("save v"+std::to_string(revision)+" "+error);
        const auto migrated=read(target);
        check(migrated.at(4)==20,"upgrade did not target v20");
        const auto backup=dir/".codex/migrations"/("project-v"+std::to_string(revision))/target.filename();
        if(revision<20)check(read(backup)==bytesBefore,"legacy manifest not retained");
        else check(!fs::exists(backup),"unneeded migration");
        Project reopened;
        check(loadProject(reopened,target,error)&&static_cast<const Scene&>(reopened)==static_cast<const Scene&>(loaded)&&
              saveProject(reopened,target,error)&&read(target)==migrated,"migration not idempotent");
        if(revision<20)check(read(backup)==bytesBefore,"second save lost original");
        for(const auto& invalid:{bytesBefore.substr(0,7),bytesBefore.substr(0,bytesBefore.size()-1),bytesBefore+"!"}){
            write(target,invalid);
            check(!loadProject(reopened,target,error)&&!error.empty()&&reopened.title=="Codec"&&reopened.sceneId==4&&
                  !saveProject(loaded,target,error)&&read(target)==invalid,"truncated or extended document overwritten");
        }
    }
    const auto other=dir/"newer.fuya";
    for(unsigned revision:{0u,21u,257u,0xffffffffu}){
        auto bad=frozenDocument(revision);write(other,bad);
        Project live;live.title="Preserved";
        check(!loadProject(live,other,error)&&!error.empty()&&live.title=="Preserved"&&
              !saveProject(live,other,error)&&read(other)==bad,"unknown format replaced authored data");
    }
    auto collision=dir/"collision.fuya",backup=dir/".codex/migrations/project-v5"/collision.filename();
    write(collision,frozenDocument(5));write(backup,"older backup");
    Project p;
    check(loadProject(p,collision,error)&&!saveProject(p,collision,error)&&!error.empty()&&
          read(collision)==frozenDocument(5)&&read(backup)=="older backup","migration replaced a different original");
    checkpointVersions(dir);
    std::cout<<"Compatibility passed: project v1-v20, FUYA-LUA-1, FUYA-SAVE-1/2/3, invalid inputs and source retention\n";
}

void addScenes(Project& p) {
    p.sceneId = 42; p.sceneName = "第一关"; p.entry = 2;
    p.onWin = 5; p.onLose = 2; p.zoom = 1.25f; p.camX = 401; p.camY = 219; p.follow = true;
    Entity prefab = p.entities[0];
    prefab.id = 301;
    prefab.motion = Motion::Slide; prefab.amount = -50; prefab.period = 2.75f;
    p.prefabs.push_back(prefab);
    p.industrial=true;p.acceleration=600;p.ammo=7;
    auto& ball=p.entities[0];ball.rigid=Rigid::Dynamic;ball.mass=4;ball.launcher=true;ball.spin=-45;
    ball.surface=Surface::Plasma;ball.shader="color * 0.8";ball.emission=1.45f;
    ball.emitter=Emitter::Sparks;ball.burst=50;ball.spread=288;ball.lifetime=.62f;
    p.entities[0].prefab = prefab.id;
    p.entities[0].motion = Motion::Keys;
    p.entities[0].keys = {{0,0,0,0,1}, {0.25f,25,-70.5f,-30,1.5f}, {1,0,0,360,1}};
    Scene menu;
    menu.sceneId = 2; menu.sceneName = "开始"; menu.cinematic = true;
    Entity button;
    button.id = 7; button.name = "开始键"; button.text = "开始冒险";
    button.shape = Shape::Button; button.target = 42; button.ui = button.resetRun = true;
    button.motion = Motion::Pulse; button.amount = 12.25f; button.period = 1.25f;
    menu.entities.push_back(button);
    Entity caption;caption.id=58;caption.parent=7;caption.shape=Shape::Label;caption.ui=true;
    menu.entities.push_back(caption);
    p.scenes.push_back(menu);
    Scene results;
    results.sceneId = 5; results.sceneName = "结算";
    button.target = 2; button.text = "返回菜单"; button.resetRun = false;
    results.entities.push_back(button);
    p.scenes.push_back(results);
}

void verifyScenes(const Project& p) {
    check(p.sceneId == 42 && p.sceneName == "第一关" && p.entry == 2 && p.onWin == 5 && p.onLose == 2 &&
          p.zoom == 1.25f && p.camX == 401 && p.camY == 219 && p.follow && p.scenes.size() == 2,
          "distinct active scene, entry point, camera and transitions");
    check(p.prefabs.size() == 1 && p.prefabs[0].id == 301 && p.entities[0].prefab == 301 &&
          p.prefabs[0].motion == Motion::Slide && p.prefabs[0].amount == -50 &&
          p.prefabs[0].period == 2.75f && p.prefabs[0].script == "控制.lua", "prefab round trip");
    const auto& ball=p.entities[0];
    check(p.industrial&&p.acceleration==600&&p.ammo==7&&ball.rigid==Rigid::Dynamic&&ball.mass==4&&
          ball.launcher&&ball.spin==-45&&ball.surface==Surface::Plasma&&ball.shader=="color * 0.8"&&
          ball.emission==1.45f&&ball.emitter==Emitter::Sparks&&ball.spread==288&&ball.lifetime==.62f&&
          ball.burst==50,"physics, particles and material data");
    const auto& keys = p.entities[0].keys;
    check(p.entities[0].motion == Motion::Keys && keys.size() == 3 &&
          keys.front().t == 0 && keys[1].t == 0.25f && keys[1].dx == 25 && keys[1].dy == -70.5f &&
          keys[1].angle == -30 && keys[1].scale == 1.5f && keys.back().t == 1, "keyframe round trip");
    auto menu = p.scene(2);
    auto results = p.scene(5);
    check(menu && results && menu->cinematic && menu->entities.size() == 2 && menu->entities[1].parent == 7 && results->entities.size() == 1,
          "menu and results present");
    auto& button = menu->entities[0];
    check(button.shape == Shape::Button && button.target == 42 && button.ui && button.resetRun &&
          button.motion == Motion::Pulse && button.amount == 12.25f && button.period == 1.25f &&
          results->entities[0].target == 2 && !results->entities[0].resetRun, "screen UI and cycle");
}

void checkInvalidScenes(const Project& p, const fs::path& doc) {
    const auto saved = read(doc);
    auto reject = [&](auto change, const char* reason) {
        Project invalid = p;
        change(invalid);
        std::string error;
        check(!saveProject(invalid, doc, error) && !error.empty() && read(doc) == saved, reason);
    };
    reject([](Project& q) { q.entry = 0; }, "missing entry");
    reject([](Project& q){q.scenes[0].entities[0].parent=58;},"scene tree cycle");
    reject([](Project& q){q.scenes[0].entities[1].parent=88;},"broken parent");
    reject([](Project& q){q.scenes[0].entities[1].ui=false;},"mixed UI tree");
    reject([](Project& q){q.prefabs[0].parent=42;},"external parent on prefab template");
    reject([](Project& q){q.entities.front().mass=0;},"invalid mass");
    reject([](Project& q){q.scenes.front().acceleration=std::numeric_limits<float>::infinity();},"gravity");
    reject([](Project& q){q.entities.front().emission=5;},"bad shader parameter");
    reject([](Project& q){q.entities.front().shader.assign(193,'a');},"shader size");
    reject([](Project& q){q.entities.front().burst=513;},"particle cap");
    reject([](Project& q) { q.scenes[1].sceneId = 42; }, "duplicate scene");
    reject([](Project& q) { q.scenes[0].sceneName.clear(); }, "empty scene name");
    reject([](Project& q) { q.scenes[1].onWin = 99; }, "unresolved scene transition");
    reject([](Project& q) { q.scenes[0].entities[0].target = 81; }, "unresolved button target");
    reject([](Project& q) { q.scenes[0].entities[0].script = "missing.lua"; }, "inactive scene resources");
    reject([](Project& q) { q.prefabs[0].image = "missing.png"; }, "prefab resources");
    reject([](Project& q) { q.prefabs[0].prefab = 301; }, "recursive prefab");
    reject([](Project& q) { q.prefabs.clear(); }, "unresolved prefab");
    reject([](Project& q) { q.entities[0].period = 0; }, "zero animation period");
    reject([](Project& q) { q.scenes[0].zoom = 0; }, "zero camera scale");
    reject([](Project& q) { q.camX = std::numeric_limits<float>::infinity(); }, "bad camera");
    reject([](Project& q) { q.prefabs[0].amount = std::numeric_limits<float>::quiet_NaN(); }, "bad motion");
    reject([](Project& q) { q.entities[0].motion = Motion::Slide; }, "keys on preset");
    reject([](Project& q) { q.entities[0].keys.resize(65); }, "too many keys");
    reject([](Project& q) { q.entities[0].keys[1].t = 0; }, "duplicate key time");
    reject([](Project& q) { q.entities[0].keys.back().t = 1.1f; }, "key after end");
    reject([](Project& q) { q.entities[0].keys[1].scale = 0; }, "zero key scale");
    reject([](Project& q) { q.entities[0].keys[1].dx = 65536; }, "key displacement");
    reject([](Project& q) { q.entities[0].keys[1].angle = std::numeric_limits<float>::quiet_NaN(); },
           "non-finite key angle");
    reject([](Project& q) { q.scenes.resize(64); }, "too many scenes");
}

void localGltfImport(const fs::path& root) {
    const auto directory = root / L"本地模型";
    fs::create_directories(directory / "data files");
    constexpr float vertexData[]{
        0,0,0, 1,0,0, 0,1,0,
        0,0,1, 0,0,1, 0,0,1,
        0,0, 1,0, 0,1
    };
    static_assert(sizeof(vertexData) == 96);
    const std::string triangles(reinterpret_cast<const char*>(vertexData), sizeof(vertexData));
    const auto bin = directory / "data files" / "vertices.bin";
    const auto image = directory / "color.png";
    const auto file = directory / "panel.gltf";
    const std::string model = R"({
        "asset":{"version":"2.0"},
        "buffers":[{"uri":"data%20files/vertices.bin","byteLength":96}],
        "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},
                       {"buffer":0,"byteOffset":72,"byteLength":24}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                     {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
                     {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}],
        "images":[{"uri":"color.png"}],"textures":[{"source":0}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":0}]}],
        "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0
    })";
    Project p;
    std::string error;
    write(file, model);
    check(!importAsset(p, file, error) && !error.empty() && p.assets.empty(), "missing glTF buffer");
    write(bin, triangles);
    check(!importAsset(p, file, error) && !error.empty() && p.assets.empty(), "missing glTF texture");
    write(image, bytes(png));
    write(root / "outside.bin", triangles);
    for (auto uri : {"../outside.bin", "%2e%2e%2foutside.bin", "https://example.invalid/asset.bin"}) {
        auto invalid = model;
        constexpr std::string_view relative = "data%20files/vertices.bin";
        invalid.replace(invalid.find(relative), relative.size(), uri);
        write(file, invalid);
        check(!importAsset(p, file, error) && !error.empty() && p.assets.empty(), "non-local glTF dependency");
    }
    write(file, model);
    check(importAsset(p, file, error), error);
    check(p.assets.size() == 1 && p.assets.front().data.find("data:application/octet-stream;base64,") != std::string::npos &&
          p.assets.front().data.find("data:image/png;base64,") != std::string::npos &&
          read(file) == model && read(bin) == triangles && read(image) == bytes(png), "self-contained glTF import");
    const auto doc = root / "packed" / "scene.fuya";
    check(saveProject(p, doc, error), error);
    // The saved project must no longer depend on either source file.
    write(bin, "");
    write(image, "");
    Project restored;
    check(loadProject(restored, doc, error), error);
    check(restored.assets.size() == 1 && restored.assets.front().data == p.assets.front().data,
          "embedded glTF buffer and image round trip");
}

void staticFbx(const fs::path& root) {
    // A single textured quad and a mirrored instance, with a two-unit gap.
    constexpr auto fixture = R"(; FBX 7.4.0 project test
FBXHeaderExtension: {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
GlobalSettings: {
    Properties70: {
        P: "UpAxis","int","Integer","",1
        P: "UpAxisSign","int","Integer","",1
        P: "FrontAxis","int","Integer","",2
        P: "FrontAxisSign","int","Integer","",-1
        P: "CoordAxis","int","Integer","",0
        P: "CoordAxisSign","int","Integer","",1
        P: "UnitScaleFactor","double","Number","",100
    }
}
Objects: {
    Geometry: 101,"Geometry::panel","Mesh" {
        Vertices: *12 { a: 0,0,0, 2,0,0, 2,1,0, 0,1,0 }
        PolygonVertexIndex: *4 { a: 0,1,2,-4 }
        LayerElementUV: 0 {
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            UV: *8 { a: 0.25,0, 1,0, 1,1, 0.25,1 }
        }
        LayerElementNormal: 0 {
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            Normals: *12 { a: 0,0,1, 0,0,1, 0,0,1, 0,0,1 }
        }
    }
    Model: 102,"Model::left","Mesh" {
        Version: 232
    }
    Model: 103,"Model::right","Mesh" {
        Properties70: {
            P: "Lcl Translation","Lcl Translation","","A",6,0,0
            P: "Lcl Scaling","Lcl Scaling","","A",-1,1,1
        }
    }
}
Connections: {
    C: "OO",101,102
    C: "OO",101,103
    C: "OO",102,0
    C: "OO",103,0
}
)";
    Project p;
    std::string error;
    const auto file = root / L"双面板.FBX";
    write(file, fixture);
    check(importAsset(p, file, error), error);
    const auto* model = p.asset("双面板.obj");
    check(model && model->kind == Kind::Mesh && read(file) == fixture, "static FBX source preserved");
    std::vector<Vertex3D> mesh;
    check(parseObj(model->data, mesh, error) && mesh.size() == 12, "triangulated both FBX nodes");
    for (const auto& v : mesh) {
        check(v.authoredUV && (v.u == .25f || v.u == 1.f), "FBX authored UV");
        check(std::abs(std::abs(v.pos.y) - 1.f / 12.f) < 1.e-5f, "FBX instance transform and aspect ratio");
    }
    for (std::size_t i = 0; i < mesh.size(); i += 3) {
        const auto a = mesh[i+1].pos - mesh[i].pos, b = mesh[i+2].pos - mesh[i].pos;
        check((a.x*b.y-a.y*b.x) * mesh[i].normal.z > 0, "mirrored FBX winding agrees with normals");
    }
    write(root / "invalid.fbx", "not an FBX");
    check(!importAsset(p, root / "invalid.fbx", error) && p.assets.size() == 1, "reject invalid FBX");
}

void mediaImport(const fs::path& root) {
    Project p;
    std::string error;
    check(importedAssetName(root/L"图.JpEg") == L"图.png" &&
          importedAssetName(root/L"图.tif") == L"图.png" &&
          importedAssetName(root/L"图.TIFF") == L"图.png" &&
          importedAssetName(root/L"点.MP3") == L"点.wav" &&
          importedAssetName(root/L"mesh.glb") == L"mesh.glb", "normalized asset names");

    // Two 24-bit pixels, one DWORD-padded row.
    constexpr unsigned char bmp[]{
        'B','M',62,0,0,0, 0,0,0,0, 54,0,0,0, 40,0,0,0, 2,0,0,0, 1,0,0,0,
        1,0,24,0, 0,0,0,0, 8,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,255, 0,255,0, 0,0
    };
    const auto picture = root / L"图.BMP";
    write(picture, bytes(bmp));
    check(importAsset(p, picture, error), error);
    const auto* image = p.asset("图.png");
    check(image && image->kind == Kind::Image && image->data.starts_with("\x89PNG") &&
          image->data.at(19) == 2 && image->data.at(23) == 1 && read(picture) == bytes(bmp) &&
          !fs::exists(root/L"图.png"), "PNG dimensions, source preserved");
    write(root / L"图.png", bytes(png));
    check(!importAsset(p, root/L"图.png", error) && p.assets.size() == 1, "collision after conversion");
    write(root / "wrong.jpg", bytes(bmp));
    check(!importAsset(p, root/"wrong.jpg", error), "reject fake JPEG");
    write(root / "wrong.mp3", bytes(wav));
    check(!importAsset(p, root/"wrong.mp3", error), "reject fake MP3");

    // MPEG-1 Layer III at 128 kbps and 44.1 kHz. No spectral data, only silence.
    std::string silence;
    for (int i = 0; i < 20; ++i) {
        silence.append("\xff\xfb\x90\x00", 4);
        silence.append(413, '\0');
    }
    const auto sound = root / L"点.Mp3";
    write(sound, silence);
    check(importAsset(p, sound, error), error);
    const auto* audio = p.asset("点.wav");
    check(p.assets.size() == 2 && audio && audio->kind == Kind::Audio &&
          audio->data.starts_with("RIFF") && audio->data.size() > 44 && read(sound) == silence,
          "PCM data decoded, MP3 source preserved");
    const auto doc = root / "media" / "media.fuya";
    Project loaded;
    check(saveProject(p, doc, error) && loadProject(loaded, doc, error), error);
    check(loaded.assets.size() == 2 && loaded.assets[0].data == p.assets[0].data &&
          loaded.assets[1].data == p.assets[1].data, "normalized media round trip");
}

Project scriptedFixture() {
    Project p;
    p.title = "脚本组件";
    p.space.enabled = p.space.scripted = true;
    p.assets.push_back({"spin.lua", Kind::Lua, "return {}\n"});
    Object3D o;
    o.id = 7;
    o.name = "平台";
    o.behaviors = {
        {"spin.lua", true, {{"rateX", 0.123456789123}, {"rateY", -1e6}, {"_axis2", 1e6}}},
        {"spin.lua", false, {}}
    };
    p.space.objects.push_back(o);
    o.prefab.model = o.prefab.part = o.id;
    o.prefab.label = "样板";
    o.behaviors[0].params["rateX"] = 20;
    p.space.prototypes.push_back(o);
    Scene next;
    next.sceneId = 2;
    next.space.enabled = next.space.scripted = true;
    o.prefab = {};
    o.behaviors.resize(16, o.behaviors.back());
    for (int i = 0; i < 31; ++i) o.behaviors.back().params["p" + std::to_string(i)] = i;
    o.behaviors.back().params[std::string(40, '_')] = 1;
    next.space.objects.push_back(o);
    p.scenes.push_back(next);
    return p;
}

void verifyBehaviors(const Project& p) {
    const Project expected = scriptedFixture();
    check(p.space.scripted && !p.space.adventure && p.space.objects.size() == 1 &&
          p.space.prototypes.size() == 1 && p.scenes.size() == 1 &&
          p.scenes.front().space.scripted && p.scenes.front().space.objects.size() == 1 &&
          p.space.objects.front().behaviors == expected.space.objects.front().behaviors &&
          p.space.prototypes.front().behaviors == expected.space.prototypes.front().behaviors &&
          p.scenes.front().space.objects.front().behaviors == expected.scenes.front().space.objects.front().behaviors &&
          p.asset("spin.lua") && p.asset("spin.lua")->data == "return {}\n", "3D script round trip");
}

void scriptedProjects(const fs::path& root) {
    const auto doc = root / "behaviors" / "scene.fuya";
    std::string error;
    Project empty, loaded;
    empty.space.enabled = empty.space.scripted = true;
    check(saveProject(empty, doc, error) && loadProject(loaded, doc, error), error);
    check(loaded.space.scripted && loaded.space.objects.empty(), "blank script scene without a player or goal");

    auto soil=empty;
    auto& field=soil.space.terrain;
    field.n=17;field.span=22;field.heights.resize(289);field.paint.resize(289);
    field.deformable=true;field.softness=1.4f;field.maxRut=.46f;field.flow=.7f;
    field.mud.resize(289);field.mud[46]=234;field.heights[46]=-.37f;
    auto testFile=doc.parent_path()/"layers.fuya";
    check(saveProject(soil,testFile,error)&&loadProject(loaded,testFile,error)&&loaded.space.terrain==field,
          "soil layer round trip");
    field.mud.pop_back();check(!saveProject(soil,testFile,error),"short mud mask");
    field.mud.push_back(0);field.rut.resize(289);check(!saveProject(soil,testFile,error),"runtime soil cannot overwrite design");
    field.rut.clear();field.maxRut=99;check(!saveProject(soil,testFile,error),"rut depth bounds");
    // One scene with no objects or assets. The only v15 field is the mode before the asset count.
    auto legacy14 = read(doc);
    legacy14.at(4) = 14;
    legacy14.erase(legacy14.size() - 8, 4);
    write(doc, legacy14);
    check(loadProject(loaded, doc, error) && loaded.space.enabled && !loaded.space.scripted, "v14 default mode");

    // The v15 file has a script prefix but no kind, channel or graph tail.
    Project previous = scriptedFixture();
    previous.scenes.clear();
    previous.space.prototypes.clear();
    previous.space.objects.front().behaviors.resize(1);
    const auto legacyDoc = doc.parent_path() / "legacy15.fuya";
    check(saveProject(previous, legacyDoc, error), error);
    auto v15 = read(legacyDoc);
    constexpr std::size_t assetTail = 4 + 4 + 8 + 4; // one spin.lua asset
    v15.at(4) = 15;
    v15.erase(v15.size() - assetTail - 20, 20);
    write(legacyDoc, v15);
    check(loadProject(loaded, legacyDoc, error) &&
          loaded.space.scripted && loaded.space.objects == previous.space.objects,
          "v15 script migration preserves owner, enabled flag and double parameters");

    // Strip just the v17 suffixes from a single-node component. The v16
    // decoder must retain the old node and supply defaults for the new data.
    auto oldGraph = makeComponent(ComponentKind::Logic, true);
    oldGraph.logic.nodes.push_back(makeLogicNode(LogicOp::OnStart, 25, 4, -8));
    previous.assets.clear();
    previous.space.objects[0].behaviors = {oldGraph};
    const auto graphDoc = doc.parent_path() / "legacy16.fuya";
    check(saveProject(previous, graphDoc, error), error);
    auto v17=read(graphDoc);
    v17.at(4)=19;write(graphDoc,v17);
    check(loadProject(loaded,graphDoc,error)&&loaded.space.objects==previous.space.objects,"v19 migration");
    v17.at(4)=18;write(graphDoc,v17);
    check(loadProject(loaded,graphDoc,error)&&loaded.space.objects==previous.space.objects,"v18 migration");
    v17.erase(v17.size()-8,4); // v18 hull point count
    v17.at(4)=17;write(graphDoc,v17);
    check(loadProject(loaded,graphDoc,error)&&loaded.space.objects==previous.space.objects,"v17 migration");
    auto v16=v17;
    v16.at(4) = 16;
    v16.erase(v16.size() - 28, 24); // input, breakpoint, point and subgraph count
    write(graphDoc, v16);
    check(loadProject(loaded, graphDoc, error) && loaded.space.objects == previous.space.objects,
          "v16 logic migration supplies breakpoint and point defaults");
    check(saveProject(loaded, graphDoc, error) && read(graphDoc).at(4) == 20, "upgrade v16");

    const Project p = scriptedFixture();
    check(saveProject(p, doc, error) && loadProject(loaded, doc, error), error);
    verifyBehaviors(loaded);
    const auto game = root / "export" / "scripts.exe";
    check(exportGame(loaded, self(), game, error), error);
    launchTestCopy(game);

    const auto saved = read(doc);
    const auto reject = [&](auto mutate) {
        Project invalid = p;
        mutate(invalid);
        check(!saveProject(invalid, doc, error) && !error.empty() && read(doc) == saved,
              "invalid script data must not overwrite the project");
    };
    reject([](Project& q) { q.space.adventure = true; });
    reject([](Project& q) { q.space.enabled = false; });
    reject([](Project& q) { q.space.prototypes[0].behaviors[1].script = "missing.lua"; });
    reject([](Project& q) { q.scenes[0].space.objects[0].behaviors.push_back({"spin.lua"}); });
    reject([](Project& q) { q.scenes[0].space.objects[0].behaviors.back().params["extra"] = 0; });
    for (const auto& key : {std::string{}, std::string("1x"), std::string("a-b"), std::string(41, 'a')})
        reject([&](Project& q) { q.space.objects[0].behaviors[0].params[key] = 0; });
    for (double value : {std::numeric_limits<double>::quiet_NaN(), -1e6 - 1, 1e6 + 1})
        reject([&](Project& q) { q.space.objects[0].behaviors[0].params["rateX"] = value; });

    auto corrupted = saved;
    corrupted.replace(corrupted.find("rateY"), 5, "rateX");
    const auto bad = doc.parent_path() / "duplicate.fuya";
    write(bad, corrupted);
    check(!loadProject(loaded, bad, error) && !error.empty(), "duplicate parameter on disk");
    verifyBehaviors(loaded);
}

Project componentFixture() {
    Project p;
    p.title = "统一组件";
    p.assets.push_back({"tone.wav", Kind::Audio, bytes(wav)});
    p.assets.push_back({"spin.lua", Kind::Lua, "function update(self,dt) end"});
    Component graph = makeComponent(ComponentKind::Logic, false);
    for (auto op : {LogicOp::OnTouch, LogicOp::IfTag, LogicOp::Sound, LogicOp::MoveTo,
                    LogicOp::Hide, LogicOp::SwitchScene, LogicOp::Show}) {
        int id = static_cast<int>(graph.logic.nodes.size()) + 1;
        graph.logic.nodes.push_back(makeLogicNode(op, id, 25.5f * id, -13.f * id));
    }
    auto& nodes = graph.logic.nodes;
    nodes[0].next = 2;
    nodes[1].next = 3; nodes[1].other = 5; nodes[1].text = "触发器";
    nodes[2].text = "tone.wav"; nodes[2].next = 4;
    nodes[3].a = -2.5f; nodes[3].b = 3; nodes[3].c = 4; nodes[3].target = 22; nodes[3].next = 6;
    nodes[4].target = -1; nodes[4].next = 7;
    nodes[5].value = 1;
    nodes[6].target = 77; nodes[6].next = 8;
    auto call = makeLogicNode(LogicOp::Call, 8, 100, 10);
    call.text = "发力"; call.input = "force"; call.breakpoint = true;
    nodes.push_back(call);
    auto& fn = graph.functions.emplace_back();
    fn.name = call.text;
    for (auto op : {LogicOp::Function, LogicOp::PointImpulse, LogicOp::Sound, LogicOp::Return}) {
        int id = static_cast<int>(fn.graph.nodes.size()) + 1;
        auto& node = fn.graph.nodes.emplace_back(makeLogicNode(op, id, 100.f * id, -9));
        if (op != LogicOp::Return) node.next = id + 1;
    }
    auto& impact = fn.graph.nodes[1];
    impact.target = 22; impact.a = -1.5f; impact.input = "$arg";
    impact.px = 1.25f; impact.py = 2; impact.pz = -3.25f; impact.breakpoint = true;
    fn.graph.nodes[2].text = "tone.wav";
    auto joint = makeComponent(ComponentKind::Joint, true);
    joint.params["target"] = 22; joint.params["kind"] = 2;

    Entity flat;
    flat.id = 22; flat.name = "开关"; flat.script = "spin.lua";
    flat.behaviors = {makeComponent(ComponentKind::Body, false), makeComponent(ComponentKind::Drive, false),
                      makeComponent(ComponentKind::Spin, false), makeComponent(ComponentKind::Label, false),
                      graph, {"spin.lua", false, {{"speed", 0.123456789123}}}};
    flat.behaviors[0].channel = "触发器";
    p.prefabs.push_back(flat);
    flat.prefab = flat.id;
    flat.behaviors[3].params["color"] = 0xfefefe;
    p.entities.push_back(flat);

    auto& scene = p.scenes.emplace_back();
    scene.sceneId = 2;
    auto& space = scene.space;
    space.enabled = space.scripted = true;
    for (int id : {11, 22, 77}) {
        auto& o = space.objects.emplace_back();
        o.id = id; o.name = std::to_string(id); o.pos.x = float(id);
        if (id == 11) o.behaviors = {graph, makeComponent(ComponentKind::Body, true), joint};
        if (id == 22) {
            auto external = joint; external.params["target"] = 77;
            o.behaviors = {makeComponent(ComponentKind::Body, true), external};
        }
    }
    auto child=makeComponent(ComponentKind::Collider,true);
    child.params["shape"]=2;
    child.hull={{-.5f,-.5f,-.5f},{.5f,-.5f,-.5f},{.5f,.5f,.5f},{-.5f,-.5f,.5f}};
    auto& testStack=space.find(77)->behaviors;
    testStack={makeComponent(ComponentKind::Body,true),child,makeComponent(ComponentKind::Collider,true),
               makeComponent(ComponentKind::Vehicle,true),makeComponent(ComponentKind::Joint,true),makeComponent(ComponentKind::Joint,true)};
    testStack[0].params["mode"]=1;testStack[4].params["kind"]=4;testStack[5].params["kind"]=5;
    check(prefab3d::capture(space, {11, 22}, "联动") == 1, "capture logic components");
    return p;
}

void verifyComponents(const Project& p) {
    auto expected = componentFixture();
    check(p.entities == expected.entities && p.prefabs == expected.prefabs &&
          p.scenes.size() == 1 && p.scenes[0].space.objects == expected.scenes[0].space.objects &&
          p.scenes[0].space.prototypes == expected.scenes[0].space.prototypes &&
          p.asset("tone.wav") && p.asset("tone.wav")->data == bytes(wav),
          "component graph and prefab round trip");
}

void unifiedProjects(const fs::path& root) {
    const auto doc = root / "components" / "shared.fuya";
    std::string error;
    auto p = componentFixture();
    Project loaded;
    check(saveProject(p, doc, error) && loadProject(loaded, doc, error), error);
    verifyComponents(loaded);
    const auto game = root / "export" / "logic.exe";
    check(exportGame(loaded, self(), game, error), error);
    launchTestCopy(game);

    const auto saved = read(doc);
    const auto reject = [&](auto mutate) {
        Project invalid = p;
        mutate(invalid);
        check(!saveProject(invalid, doc, error) && !error.empty() && read(doc) == saved,
              "invalid component data must not overwrite the document");
    };
    reject([](Project& q) { q.entities[0].behaviors[0].kind = ComponentKind::Count; });
    reject([](Project& q) { q.prefabs[0].behaviors[0].channel.assign(257, 'x'); });
    reject([](Project& q) { q.entities[0].behaviors[3].params["color"] = 16777216; });
    reject([](Project& q) { q.entities[0].behaviors[4].logic.nodes[2].next = 2; });
    reject([](Project& q) { q.prefabs[0].behaviors[4].logic.nodes[1].other = 999; });
    reject([](Project& q) { q.prefabs[0].behaviors[4].logic.nodes[5].value = 1.5f; });
    reject([](Project& q) { q.scenes[0].space.prototypes[0].behaviors[0].logic.nodes[2].text = "missing.wav"; });
    reject([](Project& q) { q.scenes[0].space.objects[0].behaviors[0].logic.nodes[5].value = 99; });

    reject([](Project& q) { q.entities[0].behaviors[4].functions[0].graph.nodes[2].text = "missing.wav"; });
    reject([](Project& q) { q.prefabs[0].behaviors[4].functions[0].graph.nodes[1].px = std::numeric_limits<float>::infinity(); });
    reject([](Project& q) { q.prefabs[0].behaviors[4].functions[0].name.clear(); });
    reject([](Project& q) { q.scenes[0].space.find(77)->behaviors[1].hull.resize(25); });
    reject([](Project& q) { q.scenes[0].space.find(77)->behaviors[1].hull.resize(3); });
    reject([](Project& q) { q.scenes[0].space.find(77)->behaviors[3].params["travel"]=99; });
    reject([](Project& q) { q.entities[0].behaviors[4].logic.nodes.back().input.assign(256, 'x'); });
    reject([](Project& q) { q.scenes[0].space.objects[0].behaviors[2].params["target"] = 1.5; });
    auto& space = p.scenes[0].space;
    const auto newId = prefab3d::place(space, 1, {});
    check(newId > 0 && space.find(newId), "place linked object pair");
    auto& nodes = space.find(newId)->behaviors[0].logic.nodes;
    check(nodes[3].target == newId + 1 && nodes[4].target == -1 && nodes[6].target == INT_MAX &&
          space.find(11)->behaviors[0].logic.nodes[6].target == 77, "relative and external prefab targets");
    const auto& mounted = space.find(newId)->behaviors;
    check(mounted[2].value("target") == newId + 1 && mounted[2].enabled &&
          mounted[0].functions[0].graph.nodes[1].target == newId + 1 &&
          !space.find(newId + 1)->behaviors[1].enabled &&
          space.find(newId + 1)->behaviors[1].value("target") == 0,
          "remap local joints and subgraphs, disable external joints");
    nodes[3].a = 9;
    check(prefab3d::sync(space, newId, true) &&
          space.find(11)->behaviors[0].logic.nodes[3].target == 22 &&
          space.find(11)->behaviors[0].logic.nodes[3].a == 9, "publish resolves each instance's own member IDs");

    Project dest;
    dest.space.enabled = dest.space.scripted = true;
    dest.assets.push_back({"tone.wav", Kind::Audio, bytes(wav)});
    dest.assets.back().data[44] = 1; // distinct audio content under the same leaf name
    Object3D original;
    original.id = 58; original.name = "原件";
    dest.space.objects.push_back(original);
    check(prefab3d::capture(dest.space, {58}, "原件") == 1, "reserve first template ID");
    int model = prefab3d::copyModel(dest, p, space, 1, "跨项目联动", error);
    check(model > 1, error);
    auto id = prefab3d::place(dest.space, model, {});
    check(id && dest.space.find(id), "instantiate imported logic");
    const auto& local = dest.space.find(id)->behaviors[0].logic.nodes;
    check(local[2].text != "tone.wav" && dest.asset(local[2].text) &&
          dest.asset(local[2].text)->data == bytes(wav) && local[3].target == id + 1 &&
          local[4].target == -1 && local[5].value == 0 && local[6].target == INT_MAX,
          "transfer remaps audio, isolates scene links and reconnects local targets");
    const auto& moved = dest.space.find(id)->behaviors;
    const auto& functionNodes = moved[0].functions.front().graph.nodes;
    check(moved[2].value("target") == id + 1 && functionNodes[1].target == id + 1 &&
          functionNodes[1].breakpoint && functionNodes[2].text == local[2].text,
          "portable subgraph audio and joint targets");
    check(saveProject(dest, root / "imported" / "linked.fuya", error), error);
}

void jointPlacement() {
    auto close=[](double a,double b){return std::abs(a-b)<1e-5;};
    auto joint=makeComponent(ComponentKind::Joint,true);
    joint.params["ax"]=0.5; joint.params["kind"]=1; joint.params["length"]=4;
    joint.params["bx"]=11; joint.params["by"]=5; joint.params["bz"]=5; joint.params["rod"]=0.25;
    Space space;
    for(int id:{10,20}){
        auto& item=space.objects.emplace_back();
        item.id=id; item.pos={id==10?10.f:11.f,2,3};
        if(id==20)joint.params["target"]=10;
        item.behaviors.push_back(joint);
    }
    check(prefab3d::capture(space,{10,20},"连杆")==1,"capture anchored pair");
    check(space.prototypes[0].behaviors[0].value("bx")==1 &&
          space.prototypes[1].behaviors[0].value("bx")==11,"capture rebases only world anchors");
    int id=prefab3d::place(space,1,{20,0,5},90,2);
    check(id && space.find(id) && space.find(id+1),"place rotated pair");
    auto readJoint=[&](int owner)->Component& {return space.find(owner)->behaviors[0];};
    check(close(readJoint(id).value("bx"),24) && close(readJoint(id).value("by"),6) &&
          close(readJoint(id).value("bz"),3) && close(readJoint(id).value("length"),8) &&
          close(readJoint(id).value("ax"),1) && close(readJoint(id).value("rod"),0.5),
          "world anchor follows template, local anchor and rod dimensions scale");
    check(readJoint(id+1).value("target")==id && close(readJoint(id+1).value("bx"),22),
          "peer anchor stays local to remapped partner");
    readJoint(id).params["bx"]=26;
    check(prefab3d::sync(space,id,true) && close(readJoint(10).value("bz"),6) &&
          close(readJoint(10).value("length"),4),"publish transforms anchor back to master space");
    check(prefab3d::reposition(space,id,{10,0,2},0,.5f) && close(readJoint(id).value("bx"),10.5) &&
          close(readJoint(id).value("by"),1.5) && close(readJoint(id).value("bz"),3.5) &&
          close(readJoint(id+1).value("length"),2),"reposition applies relative translation, yaw and scale");
    readJoint(id).params["bx"]=1e6;
    check(!prefab3d::reposition(space,id,{11,0,2},0,.5f) && space.find(id)->pos.x==10 &&
          readJoint(id).value("bx")==1e6,"out-of-range anchor cancels the whole edit");
    Entity flat;
    flat.x=10;flat.y=5;flat.angle=0;
    joint.params["target"]=0;
    flat.behaviors.push_back(joint);
    check(prefab3d::rebaseEntity(flat,30,20,90) && close(flat.behaviors[0].value("bx"),30) &&
          close(flat.behaviors[0].value("by"),21),"2D world anchor follows new position and angle");
}

void mixedPhysicsProject(const fs::path& root){
    Project p,restored;
    p.title="混合物理";
    auto& legacy=p.entities.emplace_back();
    legacy.id=1;legacy.rigid=Rigid::Dynamic;legacy.name="旧体";
    auto& other=p.entities.emplace_back();
    other.id=2;other.name="组件体";
    other.behaviors.push_back(makeComponent(ComponentKind::Body,false));
    auto& level=p.scenes.emplace_back();
    level.sceneId=2;level.sceneName="冒险混合";level.space.enabled=level.space.adventure=true;
    auto& crate=level.space.objects.emplace_back();
    crate.id=1;crate.name="原生箱";crate.role=Role3D::Crate;
    auto& sphere=level.space.objects.emplace_back();
    sphere.id=2;sphere.name="组件球";sphere.shape=Mesh3D::Sphere;
    auto& c=sphere.behaviors.emplace_back(makeComponent(ComponentKind::Body,true));
    c.params["mode"]=1;c.params["shape"]=1;c.params["gravity"]=-level.space.gravity;
    auto path=root/"mixed.fuya";
    std::string error;
    check(saveProject(p,path,error)&&loadProject(restored,path,error),error);
    check(restored.entities==p.entities&&restored.scenes.size()==1&&
          restored.scenes.front().space.objects==level.space.objects&&
          restored.scenes.front().space.adventure&&!restored.scenes.front().space.scripted,
          "mixed body project changed mode or owner");
    auto bytesBefore=read(path);
    c.params["mode"]=2;
    check(!saveProject(p,path,error)&&!error.empty()&&read(path)==bytesBefore,
          "invalid adventure trigger overwrote healthy file");
    c.params["mode"]=1;
    other.rigid=Rigid::Dynamic;
    check(!saveProject(p,path,error)&&!error.empty()&&read(path)==bytesBefore,
          "two owners for one body overwrote healthy file");
}

void test(const fs::path& root) {
    fs::create_directories(root);
    legacy(root);
    mixedPhysicsProject(root);
    scriptedProjects(root);
    unifiedProjects(root);
    jointPlacement();
    mediaImport(root);
    staticFbx(root);
    localGltfImport(root);
    const fs::path doc = root / L"新建项目" / L"关卡.fuya";
    const auto image = root / L"纹理.png", sound = root / L"音效.wav", script = root / L"控制.lua";
    const std::string lua = "-- 控制器\nreturn {}\n", changed = "-- 外部编辑\nreturn {}\n";
    write(image, bytes(png));
    write(sound, bytes(wav));
    write(script, lua);
    std::string error;
    Project p;
    check(!embeddedProject(p, error) && !error.empty(), "no embedded resources on template");
    check(importAsset(p, image, error), error);
    check(importAsset(p, sound, error), error);
    check(importAsset(p, script, error), error);
    check(!importAsset(p, root / L"控制.LUA", error) && !error.empty(), "duplicate name");
    write(root / "bad.lua", "\xff\xf8");
    check(!importAsset(p, root / "bad.lua", error), "malformed UTF8");
    write(root / "bad.png", bytes(png).substr(0, 40));
    check(!importAsset(p, root / "bad.png", error), "PNG truncation");
    auto invalid = bytes(wav);
    invalid[20] = 3;
    write(root / "bad.wav", invalid);
    check(!importAsset(p, root / "bad.wav", error), "non-PCM WAV");
    check(p.assets.size() == 3, "failed imports leave project intact");

    p.title = "测试工程"; p.background = 0x102030; p.width = 800; p.height = 440;
    p.goal = 31; p.lives = 2; p.stars = p.hud = true;
    Entity e;
    e.id = 7; e.name = "主角"; e.text = "第一行\n第二行 \"!\"";
    e.w = 77; e.h = 12; e.x = -1.25f; e.y = 305.25f; e.angle = -10.5f;
    e.color = 0x3456ef; e.visible = false; e.shape = Shape::Sprite;
    e.body = e.control = e.pickup = e.bounce = true;
    e.vx = 7; e.vy = -25; e.gravity = 490; e.speed = 101;
    e.image = "纹理.png"; e.sound = "音效.wav"; e.script = "控制.lua";
    p.entities.push_back(e);
    addScenes(p);
    check(saveProject(p, doc, error), error);
    Project restored;
    check(loadProject(restored, doc, error), error);
    verify(restored, p.title, lua);
    verifyScenes(restored);
    checkInvalidScenes(restored, doc);
    p.title = "二次保存";
    check(saveProject(p, doc, error), error);
    const auto saved = read(doc);
    const auto scriptCopy = doc.parent_path() / "assets" / script.filename();
    write(scriptCopy, changed);
    check(!saveProject(p, doc, error) && read(scriptCopy) == changed &&
          read(doc) == saved, "never clobber external edits");
    check(loadProject(restored, doc, error), error);
    verify(restored, p.title, changed);
    check(saveProject(restored, doc, error), error);

    const auto broken = root / "broken.fuya";
    auto version = saved;
    version[4] = 37;
    write(broken, version);
    check(!loadProject(restored, broken, error) && !error.empty(), "unknown version");
    check(!saveProject(p, broken, error) && read(broken) == version, "protect future documents");
    write(broken, saved.substr(0, saved.size() - 1));
    check(!loadProject(restored, broken, error), "truncated document");
    write(broken, saved + "junk");
    check(!loadProject(restored, broken, error), "reject trailing bytes");
    verify(restored, p.title, changed);

    for (const auto* unsafe : {"../x.lua", "..\\x.lua", "C:x.lua", "file:stream.lua", "CON.lua"}) {
        auto bad = restored;
        bad.assets.back().name = bad.entities[0].script = unsafe;
        check(!saveProject(bad, doc, error) && read(doc) == saved, "reject path escape or device");
    }
    p = restored;
    p.entities[0].script = e.image;
    check(!saveProject(p, doc, error), "asset kind mismatch");
    p.entities[0] = e;
    p.entities.push_back(e);
    check(!saveProject(p, doc, error), "duplicate ID");

    const auto player = self(), game = root / L"独立发布" / L"我的游戏.exe";
    const auto original = read(player);
    check(!exportGame(restored, player, player, error), "reject template overwrite");
    const auto unrelated = root / "unrelated.exe";
    write(unrelated, original);
    check(!exportGame(restored, player, unrelated, error) && read(unrelated) == original,
          "never overwrite an unrelated executable");
    check(exportGame(restored, player, game, error), error);
    const auto first = read(game);
    check(!exportGame(p, player, game, error) && read(game) == first, "invalid project preserves build");
    const auto badBase = root / "invalid.exe";
    write(badBase, "Not a Windows executable");
    check(!exportGame(restored, badBase, game, error) && read(game) == first, "template error preserves build");
    restored.title = "独立运行";
    check(exportGame(restored, player, game, error), error);
    check(read(player) == original && read(game) != first, "only the output changed");
    launchTestCopy(game);
    restored.title="资源边界";
    while(restored.assets.size()<4096)restored.assets.push_back(
        {"extra"+std::to_string(restored.assets.size())+".lua",Kind::Lua,lua});
    check(exportGame(restored,player,game,error),error);
    launchTestCopy(game);
    restored.assets.push_back({"overflow.lua",Kind::Lua,lua});
    check(!exportGame(restored,player,game,error),"asset count overflow");
}

// One process, one shared scheduler and one continuing loaded 3D world.
// Cycle application-owned lifetimes independently of the physics world.
// All generated projects are test fixtures under the CTest working directory.
struct ProcessSample {
    size_t committed{},working{};
    DWORD handles{};
};
ProcessSample sampleProcess(){
    PROCESS_MEMORY_COUNTERS_EX mem{};mem.cb=sizeof(mem);
    DWORD handles{};
    check(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem))&&
          GetProcessHandleCount(GetCurrentProcess(),&handles),"cannot sample process");
    return {mem.PrivateUsage,mem.WorkingSetSize,handles};
}
// Optional companion to steps.csv. Keep the original latency measurement
// and data schema unchanged. Kernel/user accounting is coarse, recorded as
// both deltas and cumulative values for aggregation across many short steps.
struct StepLog {
    struct Times {std::uint64_t kernel{},user{};};
    Times before{};
    LARGE_INTEGER callBegin{},frequency{};
    std::ofstream csv;
    bool enabled{};
    static Times threadTimes(){
        FILETIME created{},exited{},kernel{},user{};
        if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))
            throw std::runtime_error("cannot sample thread time");
        auto read=[](FILETIME stamp){return (std::uint64_t(stamp.dwHighDateTime)<<32)|stamp.dwLowDateTime;};
        return {read(kernel),read(user)};
    }
    explicit StepLog(physics::Simulation& sim){
        wchar_t flag[2]{};
        enabled=GetEnvironmentVariableW(L"FUYA_TRACE_STEPS",flag,2)==1&&flag[0]==L'1';
        if(!enabled)return;
        check(QueryPerformanceFrequency(&frequency)&&frequency.QuadPart>0,"no performance clock");
        sim.setStepTracing(true);
        csv.open("phases.csv");
        csv<<"step,tid,qpc_begin,qpc_end,qpc_freq,thread_cycles,sync_qpc,prepare_qpc,warm_qpc,collision_qpc,solve_qpc,finish_qpc,"
              "sync_cycles,prepare_cycles,warm_cycles,collision_cycles,solve_cycles,finish_cycles,"
              "wait_qpc,wait_cycles,wait_calls,blocked_barriers,pid,thread_kernel_100ns,thread_user_100ns,"
              "kernel_total_100ns,user_total_100ns,call_begin,call_end\n";
        check(csv.good(),"phase CSV open");
    }
    void begin(){
        if(!enabled)return;
        before=threadTimes();
        if(!QueryPerformanceCounter(&callBegin))throw std::runtime_error("no step clock");
    }
    void end(size_t tick,const physics::SolverStats& stats){
        if(!enabled)return;
        LARGE_INTEGER callEnd{};
        if(!QueryPerformanceCounter(&callEnd))throw std::runtime_error("no step clock");
        const auto after=threadTimes();
        const auto& t=stats.trace;
        const physics::StepPhase phases[]={t.sync,t.prepare,t.warm,t.collision,t.solve,t.finish};
        physics::StepPhase total{};
        for(auto p:phases){total.qpc+=p.qpc;total.cycles+=p.cycles;}
        check(t.qpcFrequency==std::uint64_t(frequency.QuadPart)&&t.tid==GetCurrentThreadId()&&
              t.qpcBegin>=std::uint64_t(callBegin.QuadPart)&&t.qpcEnd>=t.qpcBegin&&
              t.qpcEnd<=std::uint64_t(callEnd.QuadPart)&&t.qpcEnd-t.qpcBegin==total.qpc&&
              total.cycles==t.threadCycles&&after.kernel>=before.kernel&&after.user>=before.user&&
              t.waitQpc<=t.warm.qpc+t.solve.qpc&&t.waitCycles<=t.warm.cycles+t.solve.cycles&&
              (!t.waitCalls||stats.blockingBarriers),"invalid step trace");
        csv<<tick<<','<<t.tid<<','<<t.qpcBegin<<','<<t.qpcEnd<<','<<t.qpcFrequency<<','<<t.threadCycles;
        for(auto p:phases)csv<<','<<p.qpc;
        for(auto p:phases)csv<<','<<p.cycles;
        csv<<','<<t.waitQpc<<','<<t.waitCycles<<','<<t.waitCalls<<','<<stats.blockingBarriers
           <<','<<GetCurrentProcessId()<<','<<after.kernel-before.kernel<<','<<after.user-before.user
           <<','<<after.kernel<<','<<after.user<<','<<callBegin.QuadPart<<','<<callEnd.QuadPart<<'\n';
    }
    void flush(bool close=false){
        if(!enabled)return;
        if(close)csv.close();else csv.flush();
        check(csv.good(),"phase CSV write");
    }
};

int stability(int seconds){
    check(seconds>=0&&seconds<=7200,"stability duration");
    using Clock=std::chrono::steady_clock;
    constexpr float dt=1.f/120;
    const auto run=fs::path(".codex")/("cycle-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    const auto doc=run/"check.fuya";
    Project p;
    Entity e;e.id=1;e.name="Owner";e.x=100;e.y=100;e.w=e.h=24;e.control=true;
    e.shape=Shape::Sprite;e.image="a.png";e.script="tick.lua";
    p.entities.push_back(e);
    p.assets={{"a.png",Kind::Image,bytes(png)},{"b.png",Kind::Image,bytes(png)},
              {"tick.lua",Kind::Lua,"function update(self,dt) fuya.state.t=(fuya.state.t or 0)+1 add_score(1) end"}};
    Scene alt;alt.sceneId=2;alt.sceneName="Assets";alt.onWin=1;
    e.image="b.png";e.script.clear();alt.entities={e};
    p.scenes.push_back(alt);
    p.onWin=2;
    std::string error;
    check(saveProject(p,doc,error),error);
    Project source;
    check(loadProject(source,doc,error),error);
    auto bad=source;
    bad.assets[2].data="function update(";
    auto broken=source;
    broken.assets[0].data="invalid image";
    auto patch=source;
    patch.assets[2].data="function update(self,dt) fuya.state.t=(fuya.state.t or 0)+1 add_score(2) end";
    World world;
    auto& space=world.space;
    space.enabled=space.scripted=true;
    space.objects.reserve(1024);
    for(int i=0;i<1024;++i){
        const int column=(i-1)/8;
        auto& o=space.objects.emplace_back();
        o.id=i+1;o.role=i?Role3D::Crate:Role3D::Platform;
        o.pos=i?V3{(column%16)*1.25f,.5f+float((i-1)%8),(column/16)*1.25f}:V3{0,-.5f,0};
        o.size=i?V3{1,1,1}:V3{128,1,128};
        auto b=makeComponent(ComponentKind::Body,true);
        b.params["mode"]=i?1:0;b.params["mass"]=1;b.params["gravity"]=i?-9.81f:0;
        b.params["rotate"]=1;b.params["bounce"]=0;b.params["friction"]=.5;
        b.params["shape"]=0;b.params["ccd"]=0;
        o.behaviors.push_back(std::move(b));
    }
    physics::Simulation sim;sim.setWorkers(4);sim.reset(world);sim.allowSleep(false);
    SceneStream stream;
    Game game;
    auto& pool=fuya::taskPool();
    auto poolStart=pool.stats();
    StepLog phaseLog(sim);
    std::ofstream cycles("cycles.csv"),steps("steps.csv");
    check(cycles&&steps,"stability CSV open");
    cycles<<"cycle,elapsed_s,first_step,last_step,private_bytes,working_bytes,handles,peak_lua_bytes,stream_generation,async_starts,invalid_reloads,rejected_assets,project_reopens,completed_tasks,peak_queue\n";
    steps<<"step,step_ms,contacts,islands,iterations,events,workers,batches,penetration_m,residual_mps,reclaimed_lanes,blocked_barriers,assisted_batches\n";
    cycles<<std::setprecision(12);steps<<std::setprecision(10);
    size_t peakLua=0,maxCommit=0,cycle=0,events=0,tick=0,late=0,burst=0,longest=0,parallel=0;
    size_t reopens=0,rejected=0,async=0,invalid=0;
    double elapsed=0,maxStep=0;

    const auto start=Clock::now();
    do{
        ++cycle;
        if(cycle%16==1){
            Project fresh;
            check(loadProject(fresh,doc,error)&&fresh.assets.size()==3,"project reopen "+error);
            source=std::move(fresh);++reopens;
        }
        const auto first=tick+1;
        const auto generation=stream.profile().generation;
        async+=stream.beginLoad(source,source);
        auto& view=stream.bind(source,source);
        const auto* image=view.asset("a.png");
        check(image&&image->decoded&&image->decoded->rgba.size()==4,"first decode");
        std::weak_ptr<const ImagePixels> released=image->decoded;
        if(!game.start(source,error))throw std::runtime_error("start "+error);
        size_t liveLua=0;
        for(int frame=0;frame<24;++frame){
            if(frame==4){
                const auto score=game.world().score;
                check(!game.reload(bad,error)&&!error.empty()&&game.running()&&game.world().score==score,
                      "invalid reload published");
                ++invalid;
            }
            if(frame==8)check(game.reload(patch,error),"valid reload "+error);
            if(frame==12){
                bool failed=false;
                try{stream.bind(broken,broken);}catch(const std::runtime_error&){failed=true;}
                check(failed&&!released.expired()&&stream.profile().scene==1,"malformed project replaced active view");
                ++rejected;
                const auto& swapped=stream.bind(source,*source.scene(2));
                check(swapped.asset("b.png")&&swapped.asset("b.png")->decoded,"secondary bind");
            }
            game.tick(dt,{});
            const auto profile=game.profile();
            check(game.running()&&profile.scriptCount==1&&profile.luaBytes>0&&
                  game.world().score==frame+1+std::max(0,frame-7),"script or rollback state changed");
            liveLua=std::max(liveLua,profile.luaBytes);
            ++tick;
            for(int c=0;c<128;++c)if((tick+13*c)%97==0)
                check(sim.impulse(std::min(1024,1+(c+1)*8),{0,2.25f,0}),"missing active box");
            phaseLog.begin();
            const auto before=Clock::now();
            sim.step(world,{},dt);
            const double ms=std::chrono::duration<double,std::milli>(Clock::now()-before).count();
            const auto& st=sim.stats();
            phaseLog.end(tick,st);
            check(st.bodies==1024&&st.dynamic==1023&&!st.sleeping&&st.contacts>=850&&st.islands>=128&&
                  st.maxResidual<=.1f&&st.maxPenetration<=.008f&&std::isfinite(ms),"unstable loaded contact set");
            events+=sim.events.size();parallel+=st.parallelBatches>0;
            maxStep=std::max(maxStep,ms);
            if(ms>1000./60){++late;++burst;}else burst=0;
            longest=std::max(longest,burst);
            steps<<tick<<','<<ms<<','<<st.contacts<<','<<st.islands<<','<<st.iterations<<','<<sim.events.size()
                 <<','<<st.workers<<','<<st.parallelBatches<<','<<st.maxPenetration<<','<<st.maxResidual<<','<<st.reclaimedLanes
                 <<','<<st.blockingBarriers<<','<<st.assistedBatches<<'\n';
        }
        for(const auto& o:space.objects)if(o.id!=1){
            const auto i=o.id-2;
            const float diff=o.pos.y-(float(i%8)+.5f);
            check(std::isfinite(diff)&&diff>=-.015f&&diff<=(i%8==7||o.id==1024?.32f:.015f),"stack escaped");
        }
        peakLua=std::max(peakLua,liveLua);
        game.stop();
        check(!game.running()&&!game.profile().luaBytes&&!game.profile().scriptCount,"stop retained VM");
        game.unload();stream.unload();pool.waitIdle();
        const auto st=stream.profile();
        check(game.world().entities.empty()&&!game.profile().solver.bodies&&released.expired()&&
              !st.pending&&!st.pendingBytes&&!st.pendingDecodedBytes&&!st.readyBytes&&!st.readyDecodedBytes&&
              !st.residentBytes&&!st.residentCount&&!st.decodedBytes&&!st.terrainBytes&&!st.streaming&&
              !st.scene&&st.generation>generation,"unload retained resources");
        const auto tasks=pool.stats();
        check(tasks.running==0&&tasks.queued==0&&tasks.submitted==tasks.completed,"outstanding tasks");
        const auto sample=sampleProcess();
        maxCommit=std::max(maxCommit,sample.committed);
        elapsed=std::chrono::duration<double>(Clock::now()-start).count();
        cycles<<cycle<<','<<elapsed<<','<<first<<','<<tick<<','<<sample.committed<<','<<sample.working
              <<','<<sample.handles<<','<<liveLua<<','<<st.generation<<','<<async<<','<<invalid<<','<<rejected
              <<','<<reopens<<','<<(tasks.completed-poolStart.completed)<<','<<tasks.peakQueued<<'\n';
        if(cycle%20==0){phaseLog.flush();cycles.flush();steps.flush();check(cycles&&steps,"stability log write");}
    }while(cycle<16||elapsed<seconds);
    phaseLog.flush(true);
    steps.close();cycles.close();check(cycles&&steps,"incomplete stability trace");
    // Load samples only after measuring memory growth. Keeping one double per
    // tick during a multi-hour run would flag our own recorder as a leak.
    std::vector<ProcessSample> memory;
    std::vector<double> times;
    memory.reserve(cycle);times.reserve(tick);
    auto readTrace=[](const char* path,auto row){
        std::ifstream file(path);
        std::string line;
        check(bool(std::getline(file,line)),"trace header");
        while(std::getline(file,line)){
            std::string_view s(line);
            auto column=[&](auto& out){
                const auto end=s.find(',');
                if(end==s.npos)throw std::runtime_error("short trace row");
                auto result=std::from_chars(s.data(),s.data()+end,out);
                if(result.ec!=std::errc{}||result.ptr!=s.data()+end)throw std::runtime_error("invalid trace field");
                s.remove_prefix(end+1);
            };
            row(column);
        }
        check(file.eof(),"trace read error");
    };
    readTrace("cycles.csv",[&](auto field){
        size_t index,begin,end;double timestamp;
        ProcessSample m;
        field(index);field(timestamp);field(begin);field(end);
        field(m.committed);field(m.working);field(m.handles);
        check(index==memory.size()+1&&end==index*24&&begin+23==end&&timestamp>0,"cycle sequence");
        memory.push_back(m);
    });
    readTrace("steps.csv",[&](auto field){
        size_t index;double ms;
        field(index);field(ms);
        check(index==times.size()+1&&std::isfinite(ms)&&ms>=0,"step sequence");
        times.push_back(ms);
    });
    check(memory.size()==cycle&&times.size()==tick,"incomplete trace");
    const size_t width=std::max<size_t>(2,memory.size()/10);
    auto median=[&](size_t begin,auto member){
        std::vector<long long> values;
        for(auto i=begin;i<begin+width;++i)values.push_back(memory[i].*member);
        std::sort(values.begin(),values.end());return values[width/2];
    };
    auto growth=[&](auto member){return median(memory.size()-width,member)-median(width,member);};
    const auto bytesUp=growth(&ProcessSample::committed),handlesUp=growth(&ProcessSample::handles);
    std::sort(times.begin(),times.end());
    const auto p95=times[(times.size()*95-1)/100],p99=times[(times.size()*99-1)/100];
    std::ofstream summary("stability.csv");
    summary<<"cycles,seconds,ticks,peak_private_bytes,private_delta,handle_delta,peak_lua,async_starts,invalid_reloads,rejected_assets,reopens,events,parallel_steps,p95_ms,p99_ms,max_ms,over_budget,burst\n"
           <<std::setprecision(12)<<cycle<<','<<elapsed<<','<<tick<<','<<maxCommit<<','<<bytesUp<<','<<handlesUp
           <<','<<peakLua<<','<<async<<','<<invalid<<','<<rejected<<','<<reopens<<','<<events<<','<<parallel
           <<','<<p95<<','<<p99<<','<<maxStep<<','<<late<<','<<longest<<'\n';
    summary.close();check(bool(summary),"stability summary write");
    std::cout<<"cycles="<<cycle<<" ticks="<<tick<<" seconds="<<elapsed<<" private_delta="<<bytesUp
             <<" handles_delta="<<handlesUp<<" p95="<<p95<<" p99="<<p99<<" peak="<<maxStep<<'\n';
    check(handlesUp<=4&&invalid==cycle&&rejected==cycle&&events>tick&&
          (!pool.workerCount()||(async&&parallel)),"stability lifetime threshold");
#ifndef FUYA_ASAN
    check(bytesUp<=8*1024*1024,"private memory drift");
    if(seconds>=60){
        check(p95<=1000./120&&p99<=1000./60&&late*1000<=tick*5&&longest<=12,
              "sustained physics latency threshold");
    }
#endif
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if(argc==2&&std::string_view(argv[1])=="--compatibility"){compatibility();return 0;}
        if(argc==3&&std::string_view(argv[1])=="--stability")return stability(std::stoi(argv[2]));
        if (argc == 2 && std::string_view(argv[1]) == "--read-test-project") {
            Project p;
            std::string error;
            check(embeddedProject(p, error), error);
            if (p.title == "统一组件") {
                verifyComponents(p);
                return 0;
            }
            if (p.title == "脚本组件") {
                verifyBehaviors(p);
                return 0;
            }
            if(p.title=="资源边界"){
                check(p.assets.size()==4096&&p.asset("extra4095.lua"),"4096 embedded assets");
                return 0;
            }
            verify(p, "独立运行", "-- 外部编辑\nreturn {}\n");
            verifyScenes(p);
            return 0;
        }
        const auto root = fs::absolute(__FILE__).parent_path().parent_path() / ".codex" / "packtests";
        test(root / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64())));
        std::cout << "Fuya project passed: migration, scene graph, prefabs, import, safe writes, standalone game package\n";
    } catch (const std::exception& e) {
        std::cerr << "Fuya project failed: " << e.what() << '\n';
        return 1;
    }
}
