#include "fuya/project.hpp"

#include <chrono>
#include <fstream>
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

void testHierarchy() {
    auto p=scripted("function update(self,dt) self.angle=self.angle+90 end");
    Entity child;
    child.id=2;child.parent=1;child.x=150;child.y=100;
    Entity leaf=child;leaf.id=3;leaf.parent=2;leaf.x=200;
    p.entities.insert(p.entities.begin(),{leaf,child});
    Game game;
    std::string error;
    check(game.start(p,error),"runtime hierarchy");
    game.tick(dt,{.right=true});
    const auto& nodes=game.world().entities;
    check(nodes[0].x==101&&nodes[0].y==200&&nodes[1].x==101&&nodes[1].y==150&&nodes[0].angle==90,
          "follow a scripted ancestor before drawing");
    check(game.reload(p,error),"reload hierarchy");
    game.tick(dt,{});
    check(game.world().entities[0].x==1&&game.world().entities[0].y==100,
          "hot reload retains complete world pose");
    p.entities[2].parent=3;
    check(!game.start(p,error)&&!error.empty(),"reject runtime hierarchy cycle");
    p.entities[2].parent=0;
    p.entities[2].script.clear();
    p.entities[2].motion=Motion::Spin;p.entities[2].period=1;p.entities[2].amount=360;
    auto visual=p.entities;
    sampleHierarchy(visual,.25f);
    check(visual[0].x==100&&visual[0].y==200&&visual[2].angle==90&&visual[2].motion==Motion::None,
          "editor animation hierarchy");
    check(game.start(p,error),"animated parent");
    game.tick(.25f,{});
    check(std::abs(game.world().entities[0].x-100)<.01f&&std::abs(game.world().entities[0].y-200)<.01f,
          "runtime animation hierarchy");
    p.entities[2].motion=Motion::None;
    p.entities[1].rigid=Rigid::Dynamic;p.entities[1].vx=120;
    p.acceleration=0;
    check(game.start(p,error),"dynamic child setup");
    game.tick(dt,{.left=true});
    const auto& moved=game.world().entities;
    check(moved[2].x==99&&std::abs(moved[1].x-151)<.01f&&std::abs(moved[0].x-201)<.01f,
          "dynamic child independent, its children follow simulation");
}

void testConsole(){
    Game game;std::string error;
    auto project=scripted(R"(
        print("scene start")
        function update(self,dt)
            print("position",self.x,self.parent,nil,true)
            warn("danger",self.name)
            for n=1,50 do print(string.rep("火",400)) end
        end
    )");
    check(game.start(project,error)&&game.world().console.size()==1,"preflight log isolation");
    game.tick(dt,{});
    const auto& lines=game.world().console;
    check(lines.size()==16&&!lines[0].warning&&lines[1].warning&&lines[2].text.size()<=768&&
          lines[0].text.find("pilot.lua")!=std::string::npos&&
          lines[0].text.find("position")!=std::string::npos&&
          lines[1].text.find("danger")!=std::string::npos,"bounded console");
    project.assets.front().data="function update(self,dt) end";
    check(game.reload(project,error),"console reload");
    game.tick(dt,{});
    check(game.world().console.empty(),"log event repeated across ticks");
}

void testProfile() {
    Game game;
    std::string error;
    check(game.start(basic(),error),"empty profile start");
    game.tick(dt,{});
    const auto empty=game.profile();
    check(empty.luaCalls==0&&empty.luaBytes==0&&empty.scriptCount==0&&
          empty.scriptMs==0&&empty.physicsMs==0,"idle scene costs");
    auto p=scripted("function update(self,dt) self.angle=self.angle+1 end");
    p.entities.front().rigid=Rigid::Dynamic;
    check(game.start(p,error),"profile start");
    check(!game.profile().luaCalls,"preflight calls in profiler");
    game.tick(dt*8,{});
    const auto totals=game.profile();
    check(totals.scriptCount==1&&totals.luaCalls==8&&totals.luaBytes>0&&
          totals.scriptMs>0&&totals.physicsMs>0,"sample real script and solver CPU costs");
    game.tick(dt,{});
    check(game.profile().luaCalls==1,"profile should reset on each tick");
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

Entity block(int id,float x,float y,float w=40,float h=40,bool moving=true){
    Entity e;
    e.id=id;e.x=x;e.y=y;e.w=w;e.h=h;
    e.rigid=moving?Rigid::Dynamic:Rigid::Static;
    return e;
}
Project range(){
    Project p;
    auto ball=block(1,165,372,38,38);
    ball.shape=Shape::Ball;ball.launcher=true;
    auto charge=block(2,656,368,45,45,false);
    charge.explosive=true;
    auto adjacent=charge;adjacent.id=3;adjacent.x=740;
    auto support=block(4,660,455,32,62);
    p.entities={ball,charge,adjacent,support,block(5,480,498,960,24,false)};
    p.goal=2;p.ammo=2;
    return p;
}
void sling(Game& g,float x,float y){
    g.tick(dt,{.click=true,.mx=165,.my=372});
    g.tick(dt,{.click=true,.mx=x,.my=y});
    g.tick(dt,{.mx=x,.my=y});
}

void testMomentum() {
    Project p;
    p.acceleration=0;
    Entity a=block(1,100,100,20,20), b=block(2,180,100,20,20);
    a.shape=b.shape=Shape::Ball;
    a.mass=2;a.vx=240;a.restitution=b.restitution=1;
    p.entities={a,b};
    Game game;std::string error;
    check(game.start(p,error),"elastic sphere setup");
    game.tick(.3f,{});
    auto& pair=game.world().entities;
    check(std::abs(pair[0].vx-80)<.05f && std::abs(pair[1].vx-320)<.05f,
          "elastic two-body momentum and kinetic energy");
    a.x=90;a.y=88;a.vx=780;a.mass=1;a.restitution=.24f;
    p.entities={a,block(2,200,100)};
    check(game.start(p,error),"angular impact setup");game.tick(.2f,{});
    check(game.world().entities[1].spin>30&&game.world().entities[1].vx>100,
          "off-center impact lacked angular impulse");
    p.entities[1]=block(2,200,100,20,240,false);
    p.entities[1].angle=35;
    check(game.start(p,error),"oriented ramp setup");game.tick(.2f,{});
    check(game.world().entities[0].vy< -100 &&game.world().entities[1].angle==35,
          "bank shot did not follow ramp normal");
    a.vx=3000;a.w=a.h=8;a.y=100;
    p.entities={a,block(2,102,100,2,70,false)};
    check(game.start(p,error),"thin obstacle");game.tick(dt,{});
    check(game.world().entities[0].vx<0 && !game.world().contacts.empty() &&
          game.world().contacts.front().impulse>0,"fast sphere tunneled through thin wall");
}

void testTower(){
    Project p;
    p.entities.push_back(block(1,480,498,960,24,false));
    for(int i=0;i<5;++i)p.entities.push_back(block(i+2,620,466-40.f*i));
    Game game;std::string error;
    check(game.start(p,error),"stack setup");
    for(int i=0;i<1200;++i)game.tick(dt,{});
    auto& stack=game.world().entities;
    check(std::abs(stack.back().y-306)<2 && std::abs(stack.back().x-620)<2 &&
          std::abs(stack.back().angle)<1 && std::abs(stack.back().vy)<2,"static stack stability");
    auto slide=block(2,200,466);
    slide.vx=180;
    p.entities.resize(1);p.entities.push_back(slide);
    check(game.start(p,error),"friction setup");game.tick(.8f,{});
    check(std::abs(game.world().entities[1].vx)<1,"friction failed to arrest sliding");
    p.entities[1].friction=0;
    check(game.start(p,error),"low friction setup");game.tick(.8f,{});
    check(std::abs(game.world().entities[1].vx-180)<.1f,"frictionless slide decelerated");
}

void testLauncher(){
    Project p=range();
    Game game;std::string error;
    check(game.start(p,error),"launcher setup");
    game.tick(.3f,{});
    check(game.world().entities[0].y==372&&!game.world().shots,"launcher drifted");
    game.tick(dt,{.click=true,.mx=165,.my=372});game.tick(dt,{.click=true,.mx=165,.my=210});
    check(game.world().aiming&&std::abs(game.world().launchVelocity.y-960)<.01f,"launch clamp");
    game.tick(dt,{.mx=165,.my=372});
    check(!game.world().shots&&!game.world().aiming,"tiny click consumed ammo");
    sling(game,73,403);
    check(game.world().shots==1&&game.world().inFlight,"release failed to launch");
    bool first=false, chain=false, recoil=false;
    for(int i=0;i<155;++i) {
        game.tick(dt,{});
        if(game.world().score==1)first=true;
        if(game.world().score==2&&first)chain=true;
        if(game.world().score>0&&std::abs(game.world().entities[3].vx)>15)recoil=true;
    }
    check(first&&chain&&recoil&&game.world().detonations==2&&
          game.world().phase==Phase::Playing&& !game.world().particles.empty() &&
          game.world().finishDelay>0,"chain, blast recoil and transition delay");
    game.tick(1,{});
    check(game.world().phase==Phase::Won&&game.world().totalScore==2,"delayed result");
    p.ammo=1;
    check(game.start(p,error),"ammo setup");
    sling(game,236,400);
    game.tick(dt,{.action=true});
    check(!game.world().inFlight&&game.world().entities[0].x==165,"manual recall");
    game.tick(.5f,{});
    check(game.world().phase==Phase::Lost,"missed last shot did not finish");
}

void testScriptSnapshots() {
    auto project = scripted(R"(
        local s = fuya.state
        if s.visits then
            assert(s.links[1] == s and s.links == s.alias)
            assert(s.links[true] == "旅\0程\n" and s[false] == false and s[1.25] == -7.125)
            assert(math.type(s.large) == "integer" and s.large == 9007199254740993)
        end
        function update(self,dt)
            assert(player_x == 3 and player_z == -7 and player_y > 0 and quest_id == 0 and checkpoint_id == 0)
            if s.owner then assert(self.id == s.owner and s.scene == scene_id) end
            s.owner, s.scene = self.id, scene_id
            s.links = { s, [true] = "旅\0程\n" }
            s.alias, s[false], s[1.25], s.large = s.links, false, -7.125, 9007199254740993
            s.visits = (s.visits or 0) + 1
            self.text = tostring(s.visits)
            if key("click") then goto_scene(3 - scene_id) end
            if key("action") then goto_scene(1, true) end
        end
    )");
    project.entities[0].ui = true;
    auto twin = project.entities.front();
    twin.id = 2;
    project.entities.push_back(twin);
    project.space.enabled = project.space.adventure = true;
    Object3D hero, floor;
    hero.id = 1; hero.role = Role3D::Player; hero.pos = {3, 1, -7}; hero.size = {.8f, 2, .8f};
    floor.id = 2; floor.role = Role3D::Platform; floor.size = {64, 1, 64}; floor.pos = {0, -.5f, 0};
    project.space.objects = {hero, floor};
    Scene other = project;
    other.sceneId = 2;
    project.scenes.push_back(other);
    auto folder = fs::current_path()/".codex"/"lua11"/std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    auto file = folder/"journey.sav";
    Game original;
    std::string error;
    if (!original.start(project, error)) throw std::runtime_error(error);
    original.tick(dt, {});
    std::swap(project.entities[0], project.entities[1]);
    if (!original.reload(project, error)) throw std::runtime_error(error);
    original.tick(dt, {});
    check(original.world().entities[0].text == "2" && original.error().empty(), "state hot reload by ID");
    auto broken = project;
    broken.assets[0].data = "if fuya.state.visits then error('reject') end\n" + project.assets[0].data;
    check(!original.reload(broken, error), "failed migration accepted");
    original.tick(dt, {.click=true});
    original.tick(dt, {});
    check(original.world().sceneId == 2 && original.world().entities[0].text == "1", "scene isolation");
    if (!original.saveSlot(file, error)) throw std::runtime_error(error);
    Game fresh;
    if (!fresh.start(project, error) || !fresh.loadSlot(file, error)) throw std::runtime_error(error);
    fresh.tick(dt, {});
    check(fresh.world().sceneId == 2 && fresh.world().entities[0].text == "2", "active state after restart");
    fresh.tick(dt, {.click=true});
    fresh.tick(dt, {});
    check(fresh.world().sceneId == 1 && fresh.world().entities[1].text == "4" && fresh.error().empty(),
          "dormant scene state after restart");
    fresh.tick(dt, {.action=true});
    fresh.tick(dt, {});
    check(fresh.world().entities[0].text == "1", "new run resets persistent state");
    check(fresh.start(broken, error) && !fresh.loadSlot(file, error) && fresh.world().sceneId == 1,
          "migration failure replaced live game");

    auto read = [&] {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto bytes = read();
    const auto body = bytes.substr(bytes.find('\n') + 1);
    const auto bank = body.find("LUA 4\n");
    check(bank != std::string::npos, "missing active and dormant records");
    Project menu = project;
    Scene home;
    home.sceneId = 3;
    home.entities.push_back(project.entities[0]);
    menu.scenes.push_back(home);
    menu.entry = home.sceneId;
    menu.assets[0].data = "function update(self,dt) fuya.state.clicks=1 end";
    check(fresh.start(menu,error), "title start");
    fresh.tick(dt,{});
    check(!fresh.saveSlot(file,error) && read()==bytes, "title overwrote adventure slot");
    check(fresh.loadSlot(file,error) && fresh.world().sceneId==2, "title can restore adventure");
    auto frontier = project;
    frontier.space.frontier.enabled=true;
    frontier.space.terrain.n=3;
    frontier.space.terrain.span=64;
    frontier.space.terrain.heights.resize(9);
    frontier.space.terrain.paint.resize(9);
    const auto key = folder/"world.sav";
    check(fresh.start(frontier,error), "frontier start");
    fresh.tick(dt,{});
    check(fresh.saveSlot(key,error) && fresh.loadSlot(key,error), "frontier checkpoint");
    frontier.space.frontier.seed++;
    check(fresh.start(frontier,error) && !fresh.loadSlot(key,error), "wrong frontier seed accepted");
    auto fixture = [&](int version, std::string data) {
        auto path = folder/"fixture.sav";
        unsigned hash = 2166136261u;
        for (unsigned char c : data) hash = (hash ^ c) * 16777619u;
        std::ofstream(path, std::ios::binary) << "FUYA-SAVE-" << version << ' ' << hash << '\n' << data;
        return path;
    };
    check(fresh.start(project,error) && fresh.loadSlot(fixture(1, body.substr(0, bank)), error),
          "legacy save compatibility");
    fresh.tick(dt,{});
    check(fresh.world().entities[0].text == "1", "legacy scripts start with fresh table");
    auto malformed = body;
    auto dormant = malformed.find('\n', bank + 6) + 1;
    malformed[dormant + 1] = '!'; // re-sign a corrupt dormant record to exercise the decoder
    check(!fresh.loadSlot(fixture(2, malformed),error) && fresh.world().entities[0].text == "1",
          "corrupt dormant table accepted");
    for (const auto* assignment : {"fuya.state.fn = update", "fuya.state.bad = 0/0",
                                  "fuya.state[{}] = true", "fuya.state = 1", "fuya.state = {}",
                                  "fuya.state.big = string.rep('x',65536)",
                                  "for i=1,4100 do fuya.state[i]=true end"}) {
        auto invalid = project;
        invalid.assets[0].data = std::string("function update(self,dt) ") + assignment + " end";
        if (!fresh.start(invalid, error)) throw std::runtime_error(error);
        fresh.tick(dt,{});
        check(!fresh.saveSlot(file,error) && error.find("fuya.state") != std::string::npos && read() == bytes,
              "invalid script data overwrote the prior save");
    }

    auto flat = scripted(R"(
        local s = fuya.state
        function update(self,dt)
            s.clicks = (s.clicks or 0) + 1
            self.text = tostring(s.clicks)
        end
    )");
    check(fresh.start(flat,error), "2D script-only start");
    fresh.saveFolder(folder);
    fresh.tick(dt,{});
    fresh.tick(dt,{.save=true});
    check(fs::is_regular_file(folder/"scripts.sav") && !fs::exists(folder/"manual.sav"),
          "script-only slot separate from adventure");
    Game restarted;
    check(restarted.start(flat,error), "2D restart");
    restarted.saveFolder(folder);
    restarted.tick(dt,{.load=true});
    restarted.tick(dt,{});
    check(restarted.world().entities.front().text=="2", "F2/F3 script-only restore");
    flat.assets[0].data = "fuya.state={} function update(self,dt) end";
    check(!restarted.reload(flat,error), "root overwrite at initialization accepted");
    flat.assets[0].data = "function update(self,dt) fuya.state.val=string.rep('x',61000) end";
    for(int i=2;i<=9;i++){
        Entity extra=flat.entities.front();extra.id=i;flat.entities.push_back(extra);
    }
    check(restarted.start(flat,error), "large Lua scene");
    restarted.tick(dt,{});
    check(!restarted.saveSlot(file,error) && error.find("512 KiB")!=std::string::npos && read()==bytes,
          "combined script budget");
}

void testPhysicsLua(){
    auto p=scripted(
        "function update(self, dt)\n"
        " if not self.did then self.did = true; apply_impulse(80,-12); emit(7) end\n"
        " if key('action') then explode() end\n"
        "end\n");
    p.acceleration=0;
    auto& pilot=p.entities[0];
    pilot.rigid=Rigid::Dynamic;pilot.control=false;pilot.explosive=true;
    pilot.mass=2;
    Game game;std::string error;
    check(game.start(p,error),"physics Lua start");
    game.tick(dt,{});
    check(game.world().particles.size()==7&&game.world().entities[0].vx==40&&
          game.world().entities[0].vy==-6,"Lua emission or impulse failed");
    game.tick(dt,{.action=true});
    check(game.world().score==1&&game.world().shake>0&&!game.world().entities[0].visible,
          "Lua explosion");
    p.assets[0].data="function update(self,dt) emit(512) end";
    check(game.start(p,error),"particle load start");
    game.tick(.15f,{});
    check(game.world().particles.size()<=2048,"particle pool overflow");

    p.assets[0].data="function update(self,dt) end";
    check(game.start(p,error),"effect rollback start");
    p.assets[0].data="function update(self,dt) if key('left') then explode(); emit(90); error('abort') end end";
    check(game.reload(p,error),"effect rollback stage");
    game.tick(dt,{.left=true});
    game.tick(dt,{});
    check(game.world().particles.empty() && game.world().detonations==0 &&
          game.world().entities.front().visible,"failed Lua leaked effect");

    p.assets[0].data="function update(self,dt) end\n"
                     "function on_collision(self,other) add_score(1) end";
    pilot.explosive=false;
    auto floor=block(2,100,120,300,20,false);
    p.entities.push_back(floor);
    p.acceleration=760;
    check(game.start(p,error),"rigid callback setup");
    game.tick(.5f,{});
    check(game.world().score==1,"rigid contact callback fired multiple times");
}
} // namespace

int main() {
    try {
        testHierarchy();
        testConsole();
        testProfile();
        testMotion();
        testContacts();
        testBindings();
        testReload();
        testSandbox();
        testCampaign();
        testButtons();
        testSceneLua();
        testScreenSpaceAndAnimation();
        testMomentum();
        testTower();
        testLauncher();
        testPhysicsLua();
        testScriptSnapshots();
        std::cout << "Gameplay tests passed: physics, animation, UI, campaigns, Lua state, reload and limits\n";
    } catch (const std::exception& error) {
        std::cerr << "Gameplay test failed: " << error.what() << '\n';
        return 1;
    }
}
