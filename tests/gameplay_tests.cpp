#include "fuya/project.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
using namespace fuya::studio;

constexpr float dt = 1.f / 120;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Project basic() {
    Project p;
    Entity e;
    e.id = 1;
    e.name = "pilot";
    e.control = e.collider = true;
    e.x = e.y = 100;
    e.w = e.h = 20;
    e.speed = 120;
    p.entities.push_back(e);
    return p;
}

Project scripted(const std::string& source) {
    auto p = basic();
    p.entities[0].script = "pilot.lua";
    p.assets.push_back({"pilot.lua", Kind::Lua, source});
    return p;
}

void testMotion() {
    auto p = basic();
    auto ball = p.entities.front();
    ball.id = 2;
    ball.x = 949;
    ball.body = ball.bounce = true;
    ball.collider = ball.control = false;
    ball.vx = 240;
    ball.gravity = 120;
    p.entities.push_back(ball);
    Game game;
    std::string error;
    check(game.start(p, error), "motion start");
    Pad input;
    input.right = input.up = true;
    game.tick(dt, input);
    const auto& e = game.world().entities;
    check(std::abs(std::hypot(e[0].x - 100, e[0].y - 100) - 1) < .001f, "diagonal normalized");
    check(e[1].x == 950 && e[1].vx == -240 && std::abs(e[1].vy - 1) < .001f, "gravity and bounce");
    input = {};
    input.left = true;
    game.tick(1.f, input);
    check(e[0].x == 10, "control stays inside world");
}

void testContacts() {
    auto p = scripted(R"(
        function update(self, dt) end
        function on_collision(self, other)
            assert(other.name == 'gem' and other.pickup)
            self.text = other.name
            other.x = 0
            add_score(2)
        end
    )");
    p.goal = 3;
    auto gem = p.entities.front();
    gem.id = 2;
    gem.name = "gem";
    gem.script.clear();
    gem.sound = "coin.wav";
    gem.control = false;
    gem.pickup = true;
    p.assets.push_back({gem.sound, Kind::Audio, {}});
    p.entities.push_back(gem);
    Game game;
    std::string error;
    check(game.start(p, error), "collision start");
    const auto& w = game.world();
    check(w.entities[1].visible && w.score == 0 && w.sounds.empty(), "probe side effects");
    game.tick(dt, {});
    check(!w.entities[1].visible && w.entities[1].x == 100 && w.entities[0].text == "gem",
          "pickup and read-only contact snapshot");
    check(w.score == 3 && w.phase == Phase::Won && w.sounds.size() == 1 && w.sounds[0] == gem.sound,
          "pickup points and audio");
    game.tick(dt, {});
    check(w.sounds.empty() && w.score == 3, "terminal sounds repeated");

    p.entities[1].hazard = true;
    p.entities[1].pickup = false;
    p.goal = 0;
    p.lives = 2;
    p.assets[0].data = "function update(self, dt) end function on_collision(self, other) add_score(1) end";
    check(game.start(p, error), "hazard start");
    game.tick(dt, {});
    check(game.world().lives == 1 && game.world().sounds.size() == 1, "first damage");
    for (int i = 0; i < 119; ++i) game.tick(dt, {});
    check(game.world().lives == 1 && game.world().score == 1 && game.world().sounds.empty(),
          "brief immunity and collision entry");
    game.tick(dt, {});
    check(game.world().lives == 0 && game.world().phase == Phase::Lost, "hazard defeat");
}

void testBindings() {
    auto p = scripted(R"(
        local count = 0
        function update(self, dt)
            assert(width == 960 and height == 540 and time > 0 and lives == 3)
            assert(self.control and self.name == 'pilot' and not self.body)
            count = count + 1
            self.turn = (self.turn or 0) + 1
            self.text = string.format("%d/%d", count, self.turn)
            self.speed, self.vx, self.vy, self.gravity = 80, 10, 20, 40
            self.w, self.h, self.color, self.angle = 22, 28, 0x123abc, 90
            if key('action') and key('click') then
                self.x, self.y = mouse_x, mouse_y
                add_score(5)
                assert(score == 5)
                play("action.wav")
                win()
            end
        end
    )");
    p.assets.push_back({"action.wav", Kind::Audio, {}});
    auto second = p.entities.front();
    second.id = 2;
    second.x = 300;
    second.collider = false;
    p.entities.push_back(second);
    std::string error;
    Game game;
    check(game.start(p, error), "script bindings start");
    game.tick(dt, {});
    const auto& first = game.world().entities.front();
    check(first.text == "1/1" && game.world().entities[1].text == "1/1", "per-entity state and probe");
    game.tick(dt, {});
    check(first.text == "2/2" && first.speed == 80 && first.vx == 10 && first.vy == 20 &&
          first.gravity == 40 && first.w == 22 && first.h == 28 && first.angle == 90 &&
          first.color == 0x123abc, "Lua field writeback");
    p.entities.pop_back();
    check(game.start(p, error), "single instance");
    Pad pad;
    pad.action = pad.click = true;
    pad.mx = 318;
    pad.my = 194;
    game.tick(dt, pad);
    check(game.world().entities.front().x == 318 && game.world().entities.front().y == 194 &&
          game.world().score == 5 && game.world().phase == Phase::Won &&
          game.world().sounds.size() == 1, "Lua input, audio and win");
    check(game.start(scripted("function update(self, dt) lose() end"), error), "lose callback");
    game.tick(dt, {});
    check(game.world().phase == Phase::Lost, "Lua lose");
}

void testReload() {
    Game game;
    std::string error;
    check(game.start(scripted("function update(self, dt) self.x=self.x+1 add_score(2) end"), error),
          "initial script");
    game.tick(dt, {});
    const auto elapsed = game.world().time;
    check(game.reload(scripted("function update(self, dt) self.x=self.x+3 add_score(4) end"), error),
          "reload successful");
    check(game.world().time == elapsed && game.world().entities[0].x == 101 && game.world().score == 2,
          "reload preserved position, time and score");
    game.tick(dt, {});
    check(game.world().entities[0].x == 104 && game.world().score == 6, "new code active");
    const auto start = std::chrono::steady_clock::now();
    for (const auto* source : {
        "function update(",
        "function update(self, dt) error('bad update') end",
        "function update(self, dt) self.x=0/0 end",
        "while true do end",
        "function update(self, dt) while true do end end",
        "function update(self, dt) self.text = string.rep('x', 8000000) end",
        "function update(self, dt) self.text = string.rep('', 3000000) end",
        "function update(self, dt) local t={} for i=1,999999 do t[i]=string.rep('x',4096) end end",
        "function update(self, dt) assert(os ~= nil) end"
    }) {
        const auto x = game.world().entities[0].x;
        const auto score = game.world().score;
        check(!game.reload(scripted(source), error) && !error.empty(), "bad reload accepted");
        check(game.world().entities[0].x == x && game.world().score == score, "bad reload mutated scene");
        game.tick(dt, {});
        check(game.world().entities[0].x == x + 3 && game.world().score == score + 4,
              "bad reload discarded last good code");
    }
    check(std::chrono::steady_clock::now() - start < std::chrono::seconds(5), "runaway script timeout");

    const auto score = game.world().score;
    check(game.reload(scripted(R"(
        function update(self, dt)
            if key("click") then add_score(100) self.x=42 error('late failure') end
            self.x = self.x + 8
        end
    )"), error), "conditional reload");
    game.tick(dt, {});
    const auto x = game.world().entities[0].x;
    Pad pad;
    pad.click = true;
    game.tick(dt, pad);
    check(!game.error().empty() && game.world().score == score + 4 && game.world().entities[0].x == x + 3,
          "input-dependent failure must roll back once and retry previous script");
}

void testSandbox() {
    Game game;
    std::string error;
    check(game.start(scripted(R"(
        function update(self,dt)
            assert(os==nil and io==nil and package==nil and debug==nil and require==nil)
            assert(dofile==nil and load==nil and loadfile==nil and pcall==nil and xpcall==nil)
            assert(getmetatable==nil and setmetatable==nil and coroutine==nil and string.dump==nil)
            assert(math.sqrt(9)==3 and string.rep('a', 3, '-')=='a-a-a')
        end
    )"), error), "restricted libraries");
    const std::string bom = "\xEF\xBB\xBF";
    auto marked = scripted(bom + "function update(self,dt) self.angle=42 end");
    marked.assets.push_back({"unused.lua", Kind::Lua, bom + "return 1"});
    check(game.start(marked, error), "UTF-8 BOM on attached and unattached Lua");
    game.tick(dt, {});
    check(game.world().entities[0].angle == 42 && marked.assets[0].data.starts_with(bom) &&
          marked.assets[1].data.starts_with(bom), "BOM compile preserves source bytes");
    auto p = basic();
    p.assets.push_back({"broken.lua", Kind::Lua, "function broken("});
    check(!game.start(p, error) && error.find("broken.lua") != std::string::npos,
          "unattached asset syntax validation");
    p.assets[0].data = "error('unattached scripts must not be executed')";
    check(game.start(p, error), "unattached code executed");
    p.entities[0].script = "not-present.lua";
    check(!game.start(p, error), "missing script accepted");
    check(!game.start(scripted("function update(self,dt) while true do end end"), error),
          "infinite update accepted");
}
Entity button(int id, int target) {
    Entity e;
    e.id = id;
    e.shape = Shape::Button;
    e.target = target;
    e.w = 200;
    e.h = 40;
    return e;
}

void testCampaign() {
    auto p = basic();
    p.sceneId = 2;
    p.goal = 1;
    p.onWin = 3;
    p.onLose = 5;
    auto item = p.entities[0];
    item.id = 2;
    item.control = false;
    item.pickup = true;
    item.sound = "ping.wav";
    p.assets.push_back({item.sound, Kind::Audio, {}});
    p.entities.push_back(item);
    Scene menu, second = p, results, loss;
    menu.entities.push_back(button(1, 2));
    menu.entities[0].resetRun = true;
    second.sceneId = 3;
    second.onWin = 4;
    results.sceneId = 4;
    results.entities.push_back(button(1, 1));
    loss.sceneId = 5;
    loss.entities.push_back(button(1, 2));
    loss.entities[0].resetRun = true;
    p.scenes = {menu, second, results, loss};

    Game game;
    std::string error;
    check(game.start(p, error) && game.world().sceneId == 1, "entry independent of edited scene");
    Pad enter;
    enter.action = true;
    game.tick(.2f, {});
    check(game.world().totalTime == 0, "menu included in playtime");
    game.tick(dt, enter);
    check(game.world().sceneId == 2 && game.world().time == 0, "start button");
    game.tick(dt, {});
    check(game.world().sceneId == 3 && game.world().score == 0 && game.world().totalScore == 1 &&
          game.world().lives == 3 && game.world().sounds.size() == 1 &&
          game.world().entities[1].visible, "win transfers, new level state and pickup sound");
    check(game.reload(p, error) && game.world().sceneId == 3 && game.world().totalScore == 1,
          "reload reset active level or cumulative score");
    game.tick(dt, {});
    check(game.world().sceneId == 4 && game.world().totalScore == 2 &&
          game.world().totalTime == 2 * dt, "second win enters result scene");
    game.tick(.3f, {});
    check(game.world().totalTime == 2 * dt && game.world().sounds.empty(),
          "result screen changed elapsed time or replayed sound");
    game.tick(dt, enter);
    check(game.world().sceneId == 1 && game.world().totalScore == 2, "preserve run on jump");
    game.tick(dt, enter);
    check(game.world().sceneId == 1, "held action activated next menu");
    game.tick(dt, {});
    game.tick(dt, enter);
    check(game.world().sceneId == 2 && game.world().totalScore == 0 &&
          game.world().totalTime == 0, "new run button must reset totals");

    p.entities[1].pickup = false;
    p.entities[1].hazard = true;
    p.lives = 1;
    check(game.start(p, error, true) && game.world().sceneId == 2, "preview from active scene");
    game.tick(dt, {});
    check(game.world().sceneId == 5 && game.world().totalTime == dt, "defeat transition");
    game.tick(dt, enter);
    check(game.world().sceneId == 2 && game.world().lives == 1 && game.world().totalTime == 0,
          "retry reinitializes defeated level");
}

void testButtons() {
    Project p;
    p.zoom = 2;
    p.camX = 280;
    auto b = button(1, 2);
    b.x = 80;
    b.y = 100;
    b.angle = 90;
    b.sound = "start.wav";
    p.assets.push_back({b.sound, Kind::Audio, {}});
    p.entities.push_back(b);
    b.id = 2;
    b.target = 3;
    p.entities.push_back(b);
    b.id = 3;
    b.target = 2;
    b.visible = false;
    p.entities.push_back(b);
    Scene first, top;
    first.sceneId = 2;
    top.sceneId = 3;
    b.visible = true;
    top.entities.push_back(b);
    p.scenes = {first, top};
    Game game;
    std::string error;
    check(game.start(p, error), "button test start");
    Pad pointer;
    pointer.mx = 80;
    pointer.my = 178;
    game.tick(dt, pointer);
    check(game.world().hovered == 2, "rotated button hit should ignore world zoom");
    pointer.click = true;
    game.tick(.1f, pointer);
    check(game.world().sceneId == 3 && game.world().sounds.size() == 1, "topmost enabled button");
    game.tick(.2f, pointer);
    check(game.world().sceneId == 3, "held pointer clicked through scene transition");
    pointer.click = false;
    game.tick(dt, pointer);
    pointer.click = true;
    game.tick(dt, pointer);
    check(game.world().sceneId == 2, "released pointer can click again");
    check(game.start(p, error), "keyboard buttons");
    pointer.click = false;
    pointer.action = true;
    game.tick(dt, pointer);
    check(game.world().sceneId == 2, "keyboard must activate first button");
}

void testSceneLua() {
    auto p = scripted(R"(
        function update(self, dt)
            assert(scene_id == 1)
            if key('click') then
                assert(mouse_x == 480 and mouse_y == 270 and world_x == 240 and world_y == 135)
                add_score(7)
                assert(total_score == 7)
                goto_scene(2)
                goto_scene(1)
            end
        end
    )");
    p.zoom = 2;
    p.follow = true;
    Scene second;
    second.sceneId = 2;
    second.entities = p.entities;
    second.entities[0].script = "second.lua";
    second.onLose = 1;
    p.scenes.push_back(second);
    p.assets.push_back({"second.lua", Kind::Lua, R"(
        function update(self, dt)
            assert(scene_id == 2)
            if key('click') then lose() end
            if key('action') then goto_scene(1, true) end
        end
    )"});
    Game game;
    std::string error;
    check(game.start(p, error), "scene scripts start");
    auto bad = p;
    bad.assets[1].data = "function update(self,dt) goto_scene(42) end";
    check(!game.reload(bad, error) && error.find("second.lua") != error.npos,
          "bad script on inactive scene passed preflight");
    bad.assets[1].data = "function update(self,dt) error('broken') end";
    check(!game.start(bad, error), "inactive script skipped in preflight");
    bad = p;
    bad.scenes[0].onWin = 100;
    check(!game.start(bad, error), "dangling transfer accepted");
    bad = p;
    bad.scenes[0].sceneId = 1;
    check(!game.start(bad, error), "duplicate scene accepted");
    p.assets.clear();
    p.scenes.clear();
    Pad input;
    input.mx = 480;
    input.my = 270;
    input.click = true;
    game.tick(dt, input);
    check(game.world().sceneId == 2 && game.world().totalScore == 7,
          "deferred transfer or ownership of source assets");
    game.tick(dt, input);
    check(game.world().sceneId == 2, "held click leaked into next script");
    input.click = false;
    input.action = true;
    game.tick(dt, input);
    check(game.world().sceneId == 1 && game.world().totalScore == 0 &&
          game.world().totalTime == 0, "script run reset");
}

void testScreenSpaceAndAnimation() {
    auto p = basic();
    auto gem = p.entities[0];
    gem.id = 2;
    gem.control = false;
    gem.pickup = true;
    gem.ui = true;
    p.entities.push_back(gem);
    gem.id = 3;
    gem.shape = Shape::Panel;
    gem.ui = false;
    p.entities.push_back(gem);
    gem.id = 4;
    gem.shape = Shape::Gem;
    gem.motion = Motion::Slide;
    gem.amount = -40;
    gem.period = 1;
    gem.x = 140;
    p.entities.push_back(gem);
    Game game;
    std::string error;
    check(game.start(p, error), "animated contact test start");
    game.tick(dt, {});
    check(game.world().score == 0, "UI entered gameplay collision");
    game.tick(.15f, {});
    check(game.world().score == 1 && !game.world().entities.back().visible &&
          game.world().entities.back().x == 140, "animated bounds or base pose changed");
}
} // namespace

int main() {
    try {
        testMotion();
        testContacts();
        testBindings();
        testReload();
        testSandbox();
        testCampaign();
        testButtons();
        testSceneLua();
        testScreenSpaceAndAnimation();
        std::cout << "Gameplay tests passed: physics, animation, UI, campaigns, Lua, reload and limits\n";
    } catch (const std::exception& error) {
        std::cerr << "Gameplay test failed: " << error.what() << '\n';
        return 1;
    }
}
