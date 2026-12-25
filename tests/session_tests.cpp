#include "session.hpp"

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

    Workspace() { check(fs::create_directory(root), "workspace collision"); }
    ~Workspace() {
        std::error_code ec;
        for (const auto& file : {blank, sample}) {
            const auto assets = file.parent_path() / "assets";
            for (const auto* name : {"motion.lua", "pickup.wav", "orbit.lua"}) fs::remove(assets / name, ec);
            fs::remove(assets, ec);
            fs::remove(file, ec);
            fs::remove(file.parent_path(), ec);
        }
        fs::remove(root, ec);
    }
};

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
} // namespace

int main() {
    try {
        Workspace files;
        testEditing(files.blank);
        testPreview(files.blank);
        testSample(files.sample);
        std::cout << "Session tests passed: editing, persistence, live Lua and sample victory\n";
    } catch (const std::exception& error) {
        std::cerr << "Session test failed: " << error.what() << '\n';
        return 1;
    }
}
