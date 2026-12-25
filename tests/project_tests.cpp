#include "fuya/project.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

void test(const fs::path& root) {
    fs::create_directories(root);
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
    check(saveProject(p, doc, error), error);
    Project restored;
    check(loadProject(restored, doc, error), error);
    verify(restored, p.title, lua);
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
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--read-test-project") {
            Project p;
            std::string error;
            check(embeddedProject(p, error), error);
            verify(p, "独立运行", "-- 外部编辑\nreturn {}\n");
            return 0;
        }
        const auto root = fs::absolute(__FILE__).parent_path().parent_path() / ".codex" / "packtests";
        test(root / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64())));
        std::cout << "Fuya project passed: import, round trip, safe writes, standalone game package\n";
    } catch (const std::exception& e) {
        std::cerr << "Fuya project failed: " << e.what() << '\n';
        return 1;
    }
}
