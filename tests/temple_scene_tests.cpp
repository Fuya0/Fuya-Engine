#include "scene.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace temple;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// Never use the executable's usual assets or player directory. A pre-existing
// directory is a collision, not a test fixture that can be overwritten.
struct Workspace {
    fs::path root = fs::current_path() / ("temple-scene-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Opening config{0, false, false, root / "assets", root / "data"};
    fs::path slot = config.data / "route-1.fcurve";

    Workspace() {
        check(fs::create_directory(root), "test directory already exists");
        check(fs::create_directory(config.assets) && fs::create_directory(config.data), "test directories");
    }

    ~Workspace() {
        std::error_code ec;
        fs::remove(slot, ec);
        fs::remove(config.data / "player.txt", ec);
        fs::remove(config.data, ec);
        fs::remove(config.assets, ec);
        fs::remove(root, ec);
    }

    std::string contents() const {
        std::ifstream file(slot, std::ios::binary);
        check(file.good(), "read route file");
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }
};

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool same(const Curve& a, const Curve& b) {
    if (!same(a.start, b.start) || !same(a.marker, b.marker) ||
        a.speed != b.speed || a.turns.size() != b.turns.size()) return false;
    for (std::size_t i = 0; i < a.turns.size(); ++i)
        for (int j = 0; j < 3; ++j)
            if (!same(a.turns[i][j], b.turns[i][j])) return false;
    return true;
}

Curve curve(const Level& level) {
    return {level.entry, level.launcher, level.speed, level.turns};
}

Vec2 center(Box b) { return {b.x + b.w * .5f, b.y + b.h * .5f}; }

struct Player {
    Temple scene;
    Controls controls;
    Input input;

    explicit Player(const Workspace& files) : scene(files.config) { scene.reset(); }

    void tick(int count = 1) {
        for (int i = 0; i < count; ++i) scene.update(static_cast<float>(STEP_TIME), input);
    }

    void key(Button button) {
        check(scene.shortcut(button, true, controls), "shortcut not handled");
        scene.shortcut(button, false, controls);
    }

    void tap(Key button, Vec2 p) {
        input.push(button, true, p);
        input.push(button, false, p);
    }

    // Mirror the host's UI capture contract. An uncaptured left press and its
    // release may both arrive before the next 120 Hz update.
    bool click(Vec2 p) {
        const bool captured = scene.ui(Pointer::Down, p, controls);
        if (captured) scene.ui(Pointer::Up, p, controls);
        else tap(Key::Primary, p);
        return captured;
    }

    void button(Box b) { check(click(center(b)), "UI click reached game"); }

    void drag(Vec2 from, Vec2 to) {
        check(scene.ui(Pointer::Down, offset + from, controls), "grab handle");
        check(scene.ui(Pointer::Drag, offset + (from + to) * .5f, controls), "drag midpoint");
        check(scene.ui(Pointer::Drag, offset + to, controls), "drag endpoint");
        check(scene.ui(Pointer::Up, offset + to, controls), "release handle");
    }

    void expectDraft(const Curve& expected) const {
        const auto* preview = scene.preview();
        check(preview && same(curve(preview->level), expected), "draft geometry or speed");
    }

    void expectBoard(const Curve& expected) const {
        check(!scene.preview() && same(curve(scene.game().level), expected), "active board");
    }
};

Curve editAndSave(const Workspace& files) {
    Player player(files);
    const auto initial = curve(levels()[0]);
    player.expectBoard(initial);
    player.key(Button::E);
    player.expectDraft(initial);

    auto moved = initial;
    moved.marker += {19, -11};
    player.drag(initial.marker, moved.marker);
    player.expectDraft(moved);

    auto edited = moved;
    const Vec2 delta{13, 8};
    edited.turns[0][2] += delta;
    edited.turns[0][1] += delta;
    edited.turns[1][0] += delta;
    player.drag(moved.turns[0][2], edited.turns[0][2]);
    player.expectDraft(edited);
    player.key(Button::Z);
    player.expectDraft(moved);
    player.button(undoBox);
    player.expectDraft(initial);
    player.key(Button::Y);
    player.expectDraft(moved);
    player.button(redoBox);
    player.expectDraft(edited);
    player.button(faster);
    player.button(faster);
    player.button(slower);
    edited.speed += 3;
    player.expectDraft(edited);

    const int ammo = player.scene.game().current;
    player.tap(Key::Secondary, offset + moved.marker);
    player.tick();
    check(player.scene.game().current == ammo && player.scene.game().state == State::Ready,
          "right click changed gameplay during editing");
    check(!fs::exists(files.slot), "draft saved before confirmation");
    player.button(useRoute);
    player.expectBoard(edited);
    const auto saved = Curve::load(files.slot);
    check(saved && same(*saved, edited), "saved route differs from preview");
    check(!player.click(offset + Vec2{721, 105}), "playtest click captured");
    player.tick();
    const auto& game = player.scene.game();
    check(game.state == State::Playing && game.shots.size() == 1 && same(game.launcher, moved.marker),
          "saved draft not playable");
    check(std::abs(game.balls.front().s - (19 + edited.speed * STEP_TIME)) < 1e-6, "edited speed ignored");
    return edited;
}

void testRestore(const Workspace& files, const Curve& saved) {
    const auto bytes = files.contents();
    Player player(files);
    player.expectBoard(saved);
    player.button(tools);
    player.button(slower);
    player.key(Button::Escape);
    player.expectBoard(saved);
    player.key(Button::E);
    player.expectDraft(saved);
    player.button(original);
    player.expectDraft(curve(levels()[0]));
    player.button(reloadBox);
    player.expectDraft(saved);

    // A geometrically valid but unsafe marker cannot replace the playable route.
    player.drag(saved.marker, {16, 20});
    player.key(Button::Enter);
    check(player.scene.preview() && files.contents() == bytes, "unsafe draft replaced save");
    player.button(leave);
    player.expectBoard(saved);
    check(files.contents() == bytes, "cancel changed saved route");
    player.button(maps);
    player.button(choice(1));
    player.expectBoard(curve(levels()[1]));
    player.key(Button::Tab);
    player.button(choice(0));
    player.expectBoard(saved);
    player.key(Button::E);
    player.button(original);
    player.key(Button::S);
    player.expectBoard(curve(levels()[0]));
    const auto restored = Curve::load(files.slot);
    check(restored && same(*restored, curve(levels()[0])), "restore original");
}

void testInput(const Workspace& files) {
    Player player(files);
    const auto& game = player.scene.game();
    const int loaded = game.current, reserve = game.next;
    check(loaded != reserve, "opening needs distinct colors");
    player.button(swapBox);
    check(game.current == reserve && game.next == loaded, "swap button");
    player.key(Button::Space);
    check(game.current == loaded, "swap keyboard");
    player.tap(Key::Secondary, center(swapBox));
    player.tick();
    check(game.current == loaded && game.shots.empty(), "right click on UI leaked");
    player.tap(Key::Secondary, offset + Vec2{721, 105});
    player.tick();
    check(game.current == reserve && game.state == State::Ready, "right click on board");
    check(!player.click(offset + game.launcher), "launcher press captured");
    player.tick();
    check(game.current == loaded && game.shots.empty(), "launcher press should swap");
    check(!player.click(offset + Vec2{721, 105}), "field press captured");
    player.tick();
    check(game.shots.size() == 1 && game.shots.front().color == loaded, "primary did not fire once");

    const auto before = game.balls.front().s;
    const auto cooldown = game.cooldown;
    const auto ammo = game.current;
    player.button(pauseBox);
    check(player.click(offset + Vec2{721, 105}), "paused click escaped modal");
    player.tap(Key::Secondary, offset + Vec2{721, 105});
    player.tick(90);
    check(game.balls.front().s == before && game.cooldown == cooldown && game.current == ammo,
          "paused input moved board or swapped");
    player.key(Button::P);
    player.tick();
    check(game.balls.front().s > before && game.current == ammo, "resume replayed paused input");
    const auto resumed = game.balls.front().s;
    player.scene.focus(false);
    player.tick(10);
    player.scene.focus(true);
    player.tick(10);
    check(game.balls.front().s == resumed, "lost focus did not preserve pause");
    player.button(proceed);
    player.tick(90);
    check(player.scene.verified() && game.score == 1800, "uninterrupted opening cascade");
    std::ifstream score(files.config.data / "player.txt");
    int best{};
    check((score >> best) && best == 1800, "score not in isolated player file");
}

void testBadFiles(const Workspace& files) {
    const auto fallback = [&] {
        const auto contents = files.contents();
        Player player(files);
        player.expectBoard(curve(levels()[0]));
        check(files.contents() == contents, "invalid route was overwritten");
    };
    {
        std::ofstream file(files.slot);
        check(bool(file << "FUYA_CURVE 1\nstart 10 40\nmarker 320"), "malformed fixture");
    }
    fallback();
    auto bad = curve(levels()[0]);
    bad.speed = 100;
    check(bad.save(files.slot), "bad speed fixture");
    fallback();
    bad = curve(levels()[0]);
    bad.marker = bad.turns[0][2];
    check(bad.save(files.slot), "unsafe marker fixture");
    fallback();
    bad = curve(levels()[0]);
    bad.turns.resize(1);
    check(bad.save(files.slot), "short track fixture");
    fallback();
}
} // namespace

int main() {
    try {
        Workspace files;
        const auto saved = editAndSave(files);
        testRestore(files, saved);
        testInput(files);
        testBadFiles(files);
        std::cout << "Temple scene tests passed: editing, persistence, input and recovery\n";
    } catch (const std::exception& error) {
        std::cerr << "Temple scene test failed: " << error.what() << '\n';
        return 1;
    }
}
