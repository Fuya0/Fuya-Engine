#include "fuya/project.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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
    check(saveProject(p, path, error) && read(path).at(4)==10, "upgrade 0.3 on save");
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
    check(saveProject(restored,v2,error)&&read(v2).at(4)==10,"upgrade 0.4");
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
    check(saveProject(restored,v3,error)&&read(v3).at(4)==10,"upgrade 0.5");
    // v4 adds a root parent ID after the entity's emitter record.
    doc[4]=4;number(0);
    const auto v4=root/"legacy06.fuya";write(v4,doc);
    check(loadProject(restored,v4,error)&&restored.find(42)&&!restored.find(42)->parent&&
          !restored.space.enabled&&restored.graph.nodes.empty(),"read 0.6 hierarchy");
    check(saveProject(restored,v4,error)&&read(v4).at(4)==10&&loadProject(restored,v4,error),"upgrade 0.6");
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

void test(const fs::path& root) {
    fs::create_directories(root);
    legacy(root);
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

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--read-test-project") {
            Project p;
            std::string error;
            check(embeddedProject(p, error), error);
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
