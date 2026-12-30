#include "fuya/rigid.hpp"
#include <limits>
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

void testLifecycleRollback(bool spatial){
    Project p;p.space.enabled=p.space.scripted=spatial;
    auto add=[&](int id,const char* script){
        auto behavior=makeComponent(ComponentKind::Script,spatial);
        behavior.script=script;
        if(spatial){
            Object3D o;o.id=id;o.name=script;o.behaviors={behavior};
            p.space.objects.push_back(o);
        }else{
            Entity e;e.id=id;e.name=script;e.behaviors={behavior};
            p.entities.push_back(e);
        }
    };
    add(1,"good.lua");add(2,"bad.lua");
    p.assets.push_back({"good.lua",Kind::Lua,R"lua(
        local state=fuya.state
        function on_attach() print("attach") end
        function on_enable() print("enable") end
        function start() add_score(1) end
        function update()
            state.n=(state.n or 0)+1
            print("tick"..state.n)
        end
        function on_disable() print("disable") end
        function on_destroy() print("destroy") end
    )lua"});
    p.assets.push_back({"bad.lua",Kind::Lua,R"lua(
        function update() if key('action') then error('bad') end end
    )lua"});
    Game game;
    std::string error;
    Pad action;action.action=true;
    auto printed=[&](std::string_view suffix){
        for(const auto& line:game.world().console)if(line.text.ends_with(suffix))return true;
        return false;
    };
    auto toggle=[&](bool on){
        check(game.setEnabled(game.components(1).at(0).handle,on)==SubmitResult::Queued,"queue script toggle");
    };
    check(game.start(p,error),"start lifecycle fault probe");
    game.tick(dt,{});
    check(game.world().score==1&&printed("tick1"),"initial component start");
    game.tick(dt,action);
    check(game.error().find("bad.lua")!=std::string::npos&&game.world().score==1,"isolate failed component");
    game.tick(dt,{});
    check(game.world().score==1&&!printed("attach")&&!printed("enable")&&printed("tick2")&&
          game.profile().scriptCount==1,"healthy component restarted after a peer failed");

    check(game.start(p,error),"start first-tick failure probe");
    game.tick(dt,action);
    check(game.world().score==0&&game.profile().scriptCount==1,"first-tick failure kept trial start");
    game.tick(dt,{});
    check(game.world().score==1&&printed("attach")&&printed("enable")&&printed("tick1"),
          "first committed frame skipped start after rollback");
    check(game.start(p,error),"start disable rollback probe");
    game.tick(dt,{});toggle(false);game.tick(dt,action);
    check(game.profile().scriptCount==1&&game.components(1).front().enabled,"lost active component on rollback");
    game.stop();
    check(printed("disable")&&printed("destroy"),"stop after rollback missed component teardown");

    auto& good=spatial?p.space.find(1)->behaviors:p.entities.front().behaviors;
    good.front().enabled=false;
    check(game.start(p,error),"start lazy component failure probe");
    toggle(true);game.tick(dt,action);
    check(game.profile().scriptCount==0&&!game.components(1).front().enabled&&game.world().score==0,
          "aborted lazy activation retained a live VM");
    toggle(true);game.tick(dt,{});
    check(game.world().score==1&&printed("attach")&&printed("enable")&&printed("tick1"),
          "lazy component did not attach on first committed activation");
}

void testScriptFaultRecovery(){
    auto p=scripted(R"lua(
        local s=fuya.state
        function update(self,dt)
            s.n=(s.n or 0)+1
            self.text=tostring(s.n)
            if key('action') then
                assert(fuya.set_enabled(1,1,false))
                send_signal('leaked',42)
            end
        end
    )lua");
    auto label=makeComponent(ComponentKind::Label,false);
    label.channel="state";
    p.entities.front().behaviors={label};
    Entity peer;
    peer.id=2;peer.name="peer";peer.x=300;peer.y=100;peer.script="peer.lua";
    p.entities.push_back(peer);
    p.assets.push_back({"peer.lua",Kind::Lua,R"lua(
        local s=fuya.state
        function update(self,dt)
            s.n=(s.n or 0)+1
            self.text=tostring(s.n)
            if key('action') then
                add_score(91)
                local t={}
                for i=1,1024 do t[i]=string.rep('a',4096) end
            end
        end
    )lua"});
    Game game;
    std::string error;
    check(game.start(p,error),"start isolated Lua failure probe");
    Pad action;action.action=true;
    game.tick(dt,{});
    const auto elapsed=game.world().time;
    game.tick(dt,action);
    check(game.error().find("peer.lua")!=std::string::npos&&game.profile().scriptCount==1&&
          game.world().time==elapsed&&!game.world().score,"Lua memory quota did not isolate offending VM");
    game.tick(dt,{});
    check(game.world().entities[0].text=="2"&&game.world().entities[1].text=="1"&&
          game.world().entities[0].behaviors[0].enabled&&!game.world().variables.contains("leaked"),
          "failed step leaked state or pending commands into the next tick");
    check(game.reload(p,error),"recompile after Lua memory failure");
    game.tick(dt,{});
    check(game.error().empty()&&game.world().entities[0].text=="3"&&game.world().entities[1].text=="2",
          "repaired script did not resume from last good fuya.state");
    check(game.reload(p,error),"reload before double failure");
    game.tick(dt,action);
    check(game.world().score==0&&game.profile().scriptCount==1,"both script versions failed without rollback");
    game.tick(dt,{});
    check(game.world().entities[0].text=="4"&&game.world().entities[0].behaviors[0].enabled,
          "failed fallback polluted healthy script state");
    game.stop();
    check(!game.running()&&!game.profile().luaBytes&&!game.profile().scriptCount&&
          !game.world().entities.empty(),"stop should release VMs and keep the last world");
    game.unload();
    check(game.world().entities.empty()&&!game.running()&&!game.profile().luaBytes,"unload retained the world");
    check(game.start(scripted(R"lua(
        function update(self,dt)
            fuya.state.transient=function() return 7 end
            self.x=self.x+fuya.state.transient()
        end
    )lua"),error),"transient Lua value rejected");
    game.tick(dt,{});game.tick(dt,{});
    check(game.error().empty()&&game.world().entities.front().x==114,
          "recovery snapshot must not change transient Lua value support");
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
    for(auto code:{
        R"(function update() send_signal('x\0suffix',1) end)",
        R"(function update() shared_value('x\0suffix') end)",
        R"(function update() shared_value(string.rep('x',256)) end)",
        R"(function update() for i=1,5000 do key('left') end end)"
    })check(!game.start(scripted(code),error)&&!error.empty(),"native Lua binding failed to enforce its budget");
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

// Seeking may take several editor frames. No partial world may leak to the
// renderer, the console or the audio mixer while a replay is being prepared.
void seekLua(Game& game,int frame){
    const int prior=game.history().cursor;
    const float time=game.world().time;
    int processed=-1;
    while(!game.seekPhysics(frame)){
        const auto h=game.history();
        if(h.pending!=frame)throw std::runtime_error("script seek failed: "+game.error());
        check(h.cursor==prior&&game.world().time==time&&h.processed>processed&&h.processed<frame,
              "Lua replay stalled or exposed a partial frame");
        processed=h.processed;
    }
    check(game.history().cursor==frame&&game.history().pending==-1&&game.world().console.empty()&&
          game.world().sounds.empty(),"script rewind repeated presentation effects");
}

void testLifecycle(bool spatial){
    Project p;p.space.enabled=p.space.scripted=spatial;
    auto script=makeComponent(ComponentKind::Script,spatial);script.script="life.lua";
    auto body=makeComponent(ComponentKind::Body,spatial);
    auto label=makeComponent(ComponentKind::Label,spatial);label.channel="test";
    if(spatial){
        Object3D o;o.id=7;o.name="Probe";o.behaviors={script,body,label};
        p.space.objects.push_back(o);
    }else{
        Entity e;e.id=7;e.name="Probe";e.behaviors={script,body,label};
        p.entities.push_back(e);
    }
    p.assets.push_back({"life.lua",Kind::Lua,R"lua(
        local starts=0
        function on_attach(self)
            assert(fuya.api_version==1 and self.slot==1 and self.id==7)
            local parts=fuya.components(7)
            assert(parts[1].key=="script" and parts[1].enabled and parts[1].switchable)
            assert(parts[2].key=="body" and not parts[2].switchable)
            assert(fuya.components()[1].key=="body")
            print("@attach")
        end
        function on_enable(self) print("@enable") end
        function start(self) starts=starts+1 print("@start") end
        function update(self,dt)
            assert(starts==1 and fuya.component_enabled(7,1))
            print("@update")
        end
        function post_physics(self,dt) print("@after") end
        function on_signal(self,name,value,sender)
            if name=="disable" then
                assert(sender==0 and value==5 and fuya.set_enabled(7,1,false))
                assert(fuya.component_enabled(7,1) and not fuya.set_enabled(7,2,false))
                print("@queued")
            elseif name=="leave" then goto_scene(2)
            elseif name=="remove" then destroy3d(self.id) end
        end
        function on_disable(self) print("@disable") end
        function on_destroy(self) print("@destroy") end
    )lua"});
    p.scenes.emplace_back().sceneId=2;
    Game g;std::string error;
    if(!g.start(p,error))throw std::runtime_error("lifecycle: "+error);
    auto trace=[&](){
        std::string out;
        for(auto& line:g.world().console){
            auto i=line.text.find('@');
            if(i!=std::string::npos)out+=line.text.substr(i);
        }
        return out;
    };
    auto expect=[&](std::string expected){
        if(trace()!=expected)throw std::runtime_error("expected "+expected+", got "+trace()+" "+g.error());
    };
    using enum SubmitResult;
    check(g.running()&&g.world().console.empty(),"preflight isolation");
    auto all=g.components(7);
    check(all.size()==3&&all[0].switchable&&!all[1].switchable&&all[2].switchable,"component views");
    auto original=all[0].handle;
    Game other;
    check(other.start(p,error)&&other.setEnabled(original,true)==StaleHandle,"cross-runtime handle");
    check(g.setEnabled(all[1].handle,false)==Structural,"structural change escaped");
    check(g.postSignal("")==Invalid&&g.postSignal("x",std::numeric_limits<double>::infinity())==Invalid,"bad signal");
    g.debugLogic();
    check(g.postSignal("disable",5)==Queued,"queue initial event");
    g.tick(dt,{});expect("@attach@enable@start@update@after@queued");
    check(g.components()[0].enabled&&g.world().variables.at("disable")==5,"deferred activation");
    g.tick(dt,{});expect("@disable");
    check(!g.components()[0].enabled&&g.world().overlay.size()==2,"script pause");
    check(g.setEnabled(original,true)==Queued&&g.setEnabled(original,false)==Queued&&
          g.setEnabled(original,true)==Queued&&g.setEnabled(all[2].handle,false)==Queued,"queue/coalesce");
    g.tick(dt,{});expect("@enable@update@after");
    check(g.world().overlay.empty(),"native disable");
    seekLua(g,2);
    check(g.setEnabled(original,false)==StaleHandle&&!g.components()[0].enabled,"rewind generation");
    seekLua(g,3);check(g.components()[0].enabled&&g.world().overlay.empty(),"replay scheduled changes");
    auto active=g.components()[0].handle;
    auto bad=p;bad.assets[0].data="function update() end on_enable=42";
    check(!g.reload(bad,error)&&g.setEnabled(active,true)==Queued,"transactional reload failure");
    g.tick(dt,{});expect("@update@after");
    check(g.reload(p,error)&&g.setEnabled(active,false)==StaleHandle,"reload generation");
    g.tick(dt,{});expect("@attach@enable@start@update@after");
    g.stop();
    check(!g.running()&&g.components().empty()&&g.postSignal("late")==Inactive&&
          g.setEnabled(active,true)==Inactive&&g.profile().scriptCount==0,"stop retained live components");
    expect("@attach@enable@start@update@after@disable@destroy");
    auto old=trace();g.stop();g.tick(dt,{});check(trace()==old,"stop must be idempotent");

    auto dormant=p;
    auto& slots=spatial?dormant.space.find(7)->behaviors:dormant.entities.front().behaviors;
    slots.front().enabled=false;
    check(g.start(dormant,error)&&g.profile().scriptCount==0,"disabled script executed during bind");
    g.tick(dt,{});expect("");
    check(g.setEnabled(g.components()[0].handle,true)==Queued,"enable dormant behavior");
    g.tick(dt,{});expect("@attach@enable@start@update@after");
    check(g.profile().scriptCount==1,"lazy activation");
    check(g.start(p,error),"restart");
    for(int i=0;i<64;++i)check(g.postSignal("flood")==Queued,"host capacity");
    check(g.postSignal("overflow")==Full,"host budget");
    g.tick(dt,{});active=g.components()[0].handle;
    check(g.postSignal("leave")==Queued,"scene exit");
    g.tick(dt,{});
    check(g.world().sceneId==2&&g.setEnabled(active,true)==StaleHandle,"scene generation");
    expect("@update@after@disable@destroy");
    if(spatial){
        check(g.start(p,error),"destruction setup");
        g.tick(dt,{});active=g.components()[0].handle;
        check(g.postSignal("remove")==Queued,"destroy queued");
        g.tick(dt,{});expect("@update@after@disable@destroy");
        check(g.components().empty()&&g.setEnabled(active,true)==StaleHandle&&!g.profile().scriptCount,
              "owner destroyed but behavior still live");
    }
}
void testLuaHistory(bool spatial){
    Project p;
    p.space.enabled=p.space.scripted=spatial;
    auto body=makeComponent(ComponentKind::Body,spatial);
    body.params["mode"]=1;
    auto script=makeComponent(ComponentKind::Script,spatial);
    script.script="replay.lua";
    script.params["space"]=spatial?1:0;
    if(spatial){
        Object3D box;
        box.id=1;box.name="Block";box.pos={100,100,0};
        box.behaviors={body,script};p.space.objects.push_back(box);
    }else{
        Entity box;
        box.id=1;box.name="Block";box.x=100;box.y=100;
        box.behaviors={body,script};p.entities.push_back(box);
    }
    p.assets.push_back({"replay.lua",Kind::Lua,R"(
        local origin=math.random(1,999999)
        local function makeCounter()
            local n=0
            return function() n=n+1; return n end
        end
        local count=makeCounter()
        function start(self)
            self.memo={sum=0}
            self.memo.cycle=self.memo
        end
        function update(self,dt)
            local n=count()
            if n==17 then math.randomseed() end
            if n==61 then math.randomseed(12,19) end
            if n==11 or n==39 then
                if param('space')==1 then
                    if self.bonus then destroy3d(self.bonus) end
                    self.bonus=spawn3d({name='marker',x=n})
                end
            end
            assert(self.memo.cycle==self.memo)
            self.memo.sum=self.memo.sum+math.random(1,999)
            fuya.state.ticks=(fuya.state.ticks or 0)+1
            send_signal('saved',fuya.state.ticks)
            send_signal('pulse',origin+self.memo.sum)
            if key('right') then add_score(1) end
            if key('left') then add_score(7) end
            assert(body_velocity(self.id,key('left') and -24 or 12,0,0))
            print('tick',n)
            play("ping.wav")
        end
        function on_signal(self,topic,value,sender)
            if topic=='pulse' then
                assert(sender==1 and shared_value('pulse')==value)
                send_signal('echo',value+1)
            end
        end
    )"});
    p.assets.push_back({"ping.wav",Kind::Audio,{}});
    Game game;
    std::string error;
    check(game.start(p,error),"scripted body startup");
    game.debugLogic();
    auto pad=[](int tick){Pad input;input.right=tick%3==1;return input;};
    auto x=[&]{return spatial?game.world().space.objects.front().pos.x:game.world().entities[0].x;};
    struct Sample{float x;int score;double echo;};
    std::vector<Sample> samples;
    for(int i=1;i<=90;++i){
        game.tick(dt,pad(i));
        check(game.error().empty()&&game.world().variables.at("saved")==i&&
              !game.world().console.empty()&&game.world().sounds.size()==1,"live scripted body");
        samples.push_back({x(),game.world().score,game.world().variables.at("echo")});
    }
    check(game.history().available&&game.history().last==90&&game.history().limit>=14400,
          "scripted body timeline unavailable");
    auto same=[&](int frame){
        const auto& s=samples.at(frame-1);
        check(game.world().score==s.score&&x()==s.x&&game.world().variables.at("echo")==s.echo&&
              game.world().variables.at("saved")==frame,"Lua replay drift");
    };
    seekLua(game,0);
    check(game.world().time==0&&game.world().variables.empty()&&
          (!spatial||game.world().space.objects.size()==1),"scripted origin");
    for(int frame:{34,35,36,90,12,40}){
        seekLua(game,frame);same(frame);
        if(spatial)check(game.world().space.objects.size()==2&&
            game.world().space.objects.back().id==(frame<39?2:3),"spawned object history");
    }
    for(int i=41;i<=52;++i){game.tick(dt,pad(i));same(i);}
    check(game.history().last==52&&!game.seekPhysics(90),"obsolete script branch survived");
    seekLua(game,23);
    const auto branchX=x();
    game.tick(dt,{.left=true});
    check(game.history().last==24&&game.world().score==samples[22].score+7&&x()<branchX&&
          game.world().variables.at("echo")==samples[23].echo,"changed input lost Lua state");
    const auto branchScore=game.world().score;
    seekLua(game,24);
    check(game.world().score==branchScore,"replay of changed branch");
    auto broken=p;
    broken.assets[0].data="function update(self,dt) error('bad reload') end";
    check(!game.reload(broken,error)&&game.history().last==24,"bad reload discarded history");
    seekLua(game,12);same(12);
    check(game.reload(p,error)&&game.history().last==0,"hot reload retained old input");
    game.tick(dt,{});
    check(game.world().variables.at("saved")==13,"reload lost initial script bank");
    const auto echo=game.world().variables.at("echo");
    seekLua(game,0);seekLua(game,1);seekLua(game,0);seekLua(game,1);
    check(game.world().variables.at("saved")==13&&game.world().variables.at("echo")==echo,
          "repeated seeks lost reload seed or Lua bank");
}

void testPureLuaHistory(){
    auto p=scripted(R"(
        local n=0
        function update(self,dt)
            n=n+1
            if key('action') then add_score(100); error("interrupted") end
            self.angle=n
        end
    )");
    Game game;std::string error;
    check(game.start(p,error),"pure Lua startup");
    game.debugLogic();
    game.tick(dt,{});
    game.tick(dt,{.action=true});
    check(!game.error().empty()&&game.world().score==0&&game.history().last==1,
          "failed Lua frame entered history");
    seekLua(game,1);
    game.tick(dt,{});
    check(game.world().entities[0].angle==2&&game.error().empty()&&game.history().last==2,
          "recovery must rebuild a previously failed VM");
}

void testLuaHistoryLimit(){
    auto p=scripted("local n=0; function update(self,dt) n=n+1; self.angle=n end");
    p.acceleration=0;
    p.entities[0].rigid=Rigid::Dynamic;
    p.entities[0].control=false;
    Game game;std::string error;
    check(game.start(p,error),"legacy body timeline start");
    game.debugLogic();
    game.tick(dt,{});
    const int limit=game.history().limit;
    check(limit==14400,"script timeline budget");
    for(int i=1;i<limit;++i)game.tick(dt,{});
    check(game.history().last==limit&&game.history().available,"script timeline cut short");
    const auto before=game.world().time;
    check(!game.seekPhysics(limit-1)&&game.history().pending==limit-1,"long replay did not yield");
    check(!game.seekPhysics(-1)&&game.history().pending==-1&&game.world().time==before&&
          game.history().cursor==limit,"cancel committed a partial replay");
    game.tick(dt,{});
    check(game.history().exhausted&&!game.history().available&&game.world().time>before,
          "recording limit stopped simulation");
    check(game.start(p,error),"script timeline restart");
    game.tick(dt,{});
    check(game.history().available&&!game.history().exhausted,"restart did not rearm history");
    game.debugLogic(false);
    game.tick(dt,{});
    check(!game.history().available&&!game.seekPhysics(0),"non-debug script replay");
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
void testComponentIntegration(bool spatial){
    using enum LogicOp;
    auto node=[](int id,LogicOp op,int next=0,std::string text="",float value=0,int target=0){
        LogicNode n=makeLogicNode(op,id,0,0);
        n.next=next;n.text=text;n.value=value;n.target=target;return n;
    };
    auto graph=[&](std::initializer_list<LogicNode> nodes){
        auto c=makeComponent(ComponentKind::Logic,spatial);
        c.logic.nodes=nodes;return c;
    };
    Project p;p.space.enabled=p.space.scripted=spatial;
    for(int i=1;i<=3;++i){
        float x=i==1?100.f:i==2?102.5f:140.f;
        if(spatial){
            Object3D o;o.id=i;o.name=std::to_string(i);
            o.pos={x,100,0};o.size={2,2,2};
            p.space.objects.push_back(o);
        }else{
            Entity e;e.id=i;e.name=std::to_string(i);e.x=x;e.y=100;e.w=e.h=2;
            p.entities.push_back(e);
        }
    }
    auto acts=[&](int id)->std::vector<Component>&{
        return spatial?p.space.find(id)->behaviors:p.find(id)->behaviors;
    };
    auto mover=makeComponent(ComponentKind::Body,spatial);
    mover.channel="avatar";mover.params["mode"]=1;mover.params["vx"]=120;
    auto token=makeComponent(ComponentKind::Body,spatial);
    token.channel="token";token.params["mode"]=2;
    auto label=makeComponent(ComponentKind::Label,spatial);label.channel="P{score}";
    acts(1)={mover,graph({
        node(1,OnTouch,2,"token"),node(2,Hide,3,"",0,2),node(3,Send,0,"reward",5),
        node(4,OnTouch,5,"wrong"),node(5,Lose)
    })};
    acts(2)={token};
    acts(3)={label,graph({
        node(1,OnSignal,2,"reward"),node(2,AddScore,0,"",3),
        node(3,OnKey,4,"action"),node(4,AddScore,5,"",1),
        node(5,IfScore,6,"",5),node(6,Win)
    })};
    Game g;std::string error;
    auto start=[&](){if(!g.start(p,error))throw std::runtime_error("component project: "+error);};
    start();g.tick(dt,{});g.tick(dt,{});
    check(g.error().empty()&&g.world().score==3&&g.world().variables.at("reward")==5&&
          !(spatial?g.world().space.find(2)->visible:g.world().entities[1].visible),
          "graph trigger, filter, hide or cross-component signal");
    check(std::any_of(g.world().overlay.begin(),g.world().overlay.end(),
        [](const auto& item){return item.text=="P3";}),"bound score label");
    Pad pressed;pressed.action=true;
    g.tick(dt,pressed);g.tick(dt,pressed);
    check(g.world().score==4&&g.world().phase==Phase::Playing,"key repeated during hold");
    g.tick(dt,{});g.tick(dt,pressed);
    check(g.world().score==5&&g.world().phase==Phase::Won,"second press or win branch");
    acts(1)[1].logic.nodes[0].text="other";
    acts(1)[1].logic.nodes[3].text="token";
    start();g.tick(dt,{});
    check(g.world().score==0&&g.world().phase==Phase::Lost,"contact filter loss branch");

    auto script=makeComponent(ComponentKind::Script,spatial);
    script.script="body.lua";script.params["strength"]=4;script.params["spatial"]=spatial?1:0;
    acts(1)={mover,script};
    acts(3)={graph({node(1,OnSignal,2,"pulse"),node(2,AddScore,3,"",2),node(3,Send,0,"ack",9)})};
    p.assets.push_back({"body.lua",Kind::Lua,R"(
        function start(self)
            assert(param("strength")==4 and shared_value("unset",7)==7)
            assert(raycast(100,100,0,1,0,0,10,self.id)==2)
            local ids=overlap(102.5,100,0,.1,self.id)
            assert(#ids==1 and ids[1]==2)
            assert(body_velocity(self.id,116,0,0) and body_impulse(self.id,4,0,0))
            local x,y,z=body_velocity(self.id)
            assert(x==120 and y==0 and z==0)
        end
        function update(self,dt) end
        function on_contact(self,other,began)
            if began then
                assert(other==2)
                send_signal("pulse",param("strength"))
            end
        end
        function on_signal(self,topic,value,sender)
            if topic=="ack" then
                assert(value==9 and sender==3 and shared_value("pulse")==4)
                if param("spatial")==1 then
                    set3d(self.id,{x=180})
                else self.x=180 end
                add_score(7)
            end
        end
    )"});
    start();g.tick(dt,{});
    check(g.error().empty()&&g.world().score==9&&g.world().variables.at("ack")==9&&
          (spatial?g.world().space.find(1)->pos.x:g.world().entities[0].x)==180,
          "Lua contact -> graph signal -> Lua response or transform");
    acts(1)={mover};
    acts(3)={graph({node(1,OnKey,2,"action"),node(2,Send,0,"loop",1),
                    node(3,OnSignal,2,"loop")})};
    start();g.tick(dt,pressed);
    check(!g.error().empty()&&g.world().phase==Phase::Playing,"unbounded signal loop");
}

void testTerrainMechanics(){
    // Identical four-metre contact paths at 4 m/s, no chassis, motor or
    // scenario logic. Only the selected load, pass count or slip changes.
    auto grid=[](unsigned char mud){
        Terrain t;t.deformable=true;t.n=129;t.span=16;t.softness=1;t.maxRut=.34f;t.flow=0;
        t.heights.assign(t.n*t.n,0);t.paint.assign(t.heights.size(),0);
        t.mud.assign(t.heights.size(),mud);return t;
    };
    auto route=[](physics::SoilSolver& soil,Terrain& t,float load,float slip,int hz=120){
        const float h=1.f/float(hz);
        for(int k=0;k<hz;++k){
            const V3 p{0,0,-2+4*(k+.5f)*h};
            soil.press(p,{0,0,1},.32f,.28f,load,slip,h);
            soil.advance(t,h);
        }
    };
    auto trial=[&](unsigned char mud,float load,float slip,int hz=120){
        auto t=grid(mud);
        physics::SoilSolver soil;
        route(soil,t,load,slip,hz);
        return physics::soilSample(t,{});
    };
    auto track=grid(255);
    physics::SoilSolver soil;
    route(soil,track,3200,0);
    const auto first=physics::soilSample(track,{});
    const auto active=soil.activeCount();
    check(first.hit&&first.sink>.005f&&first.mud>.99f&&first.wet>0&&
          active>0&&active<track.heights.size()/8,"soil active region or normal-load indentation");
    const auto light=trial(255,800,0),spin=trial(255,3200,8),firm=trial(64,3200,0),hard=trial(0,3200,0);
    check(hard.sink==0&&hard.wet==0&&firm.sink<first.sink&&light.sink<first.sink&&
          spin.sink>first.sink&&spin.grip<first.grip&&spin.drag>first.drag,"soil pressure / shear response");
    const auto coarse=trial(255,3200,0,60),fine=trial(255,3200,0,240);
    std::cout<<"Soil test | 3200N 4m/s | rut mm at 60/120/240 Hz = "<<coarse.sink*1000<<" / "
             <<first.sink*1000<<" / "<<fine.sink*1000<<"\n";
    check(std::abs(coarse.sink-fine.sink)<.002f&&std::abs(first.sink-fine.sink)<.002f,
          "wheel track changed excessively with physics step");
    auto saved=track;
    auto savedSolver=soil;
    route(soil,track,3200,0);
    const auto second=physics::soilSample(track,{});
    check(second.sink>first.sink&&second.sink<=track.maxRut&&
          *std::min_element(track.rut.begin(),track.rut.end())<0,"repeat pass or displaced mud shoulders");
    route(savedSolver,saved,3200,0);
    check(saved==track,"terrain replay changed the wheel track");
    for(std::size_t i=0;i<track.rut.size();++i)
        check(std::abs(track.heights[i]+track.rut[i])<1e-5f&&track.wet[i]>=0&&track.wet[i]<=1,
              "visible terrain out of sync with physical rut");
    track.flow=.8f;
    for(int i=0;i<300;++i)soil.advance(track,dt);
    const auto relaxed=physics::soilSample(track,{});
    check(relaxed.sink>0&&relaxed.sink<second.sink&&relaxed.wet<second.wet,
          "disturbed soil did not resettle after traffic stopped");
    std::cout<<"Soil test | 4 m at 4 m/s, 320 x 280 mm patch | rut mm"
             <<" | hard="<<hard.sink*1000<<" | mask64="<<firm.sink*1000
             <<" | 800N="<<light.sink*1000<<" | 3200N="<<first.sink*1000
             <<" | 3200N second="<<second.sink*1000<<" | slip8m/s="<<spin.sink*1000
             <<" | recovered2.5s="<<relaxed.sink*1000
             <<" | active="<<active<<"/"<<track.heights.size()<<"\n";

    auto parked=[&](float slip){
        auto t=grid(255);
        physics::SoilSolver solver;
        for(int i=0;i<90;++i){
            solver.press({},{0,0,1},.32f,.28f,3200,slip,dt);
            solver.advance(t,dt);
        }
        return physics::soilSample(t,{});
    };
    const auto still=parked(0),spinning=parked(8);
    check(spinning.sink>still.sink+.02f&&spinning.sink<=.34f&&spinning.wet>still.wet,
          "stationary wheelspin did not deepen the rut");
    std::cout<<"Soil test | stationary 3200N, 0.75s | rut mm | stopped="<<still.sink*1000
             <<" | spinning="<<spinning.sink*1000<<" | grip multiplier="<<still.grip
             <<" -> "<<spinning.grip<<" | drag m/s^2="<<still.drag<<" -> "<<spinning.drag<<"\n";

    auto hill=grid(255);hill.flow=.8f;hill.offsetX=1.5;hill.offsetZ=-.5;
    for(int z=0;z<hill.n;++z)for(int x=0;x<hill.n;++x)hill.heights[z*hill.n+x]=.2f*hill.localX(x);
    physics::SoilSolver flow;
    const int mid=(hill.n/2)*(hill.n+1);
    hill.wet.assign(hill.heights.size(),0);
    hill.wet[mid]=1;
    flow.advance(hill,.1f);
    const V3 p{.35f,0,.4f};
    const auto sample=physics::soilSample(hill,p);
    check(hill.wet[mid-1]>hill.wet[mid+1]&&hill.wet[mid+1]>0&&sample.normal.x<-.18f&&
          std::abs(sample.height-hill.height(p.x,p.z))<1e-5f&&!physics::soilSample(hill,{40,0,0}).hit,
          "downhill mud transport or floating-origin ground sample");

    // Drop real bodies into a scene containing only terrain. With the flag
    // off the legacy component solver must not invent a ground plane.
    World w;w.space.enabled=w.space.scripted=true;
    w.space.terrain=grid(0);
    for(int id:{1,2}){
        auto body=makeComponent(ComponentKind::Body,true);
        body.params["mode"]=1;body.params["gravity"]=-10;body.params["bounce"]=0;
        body.params["shape"]=id-1;body.params["mass"]=350;
        auto& obj=w.space.objects.emplace_back();
        obj.id=id;obj.pos={float(id-1)*3,2,0};obj.size={1,1,1};obj.behaviors={body};
    }
    auto initial=w;
    physics::Simulation sim;
    sim.reset(w);
    bool impact=false;
    for(int i=0;i<120;++i){
        sim.step(w,{},dt);
        for(const auto& event:sim.events)if(event.began&&event.a==physics::terrainSupport&&event.impulse>0&&
            event.normal.y>.99f)impact=true;
    }
    check(impact&&sim.grounded(1)&&sim.grounded(2)&&std::abs(w.space.objects[0].pos.y-.5f)<.005f&&
          std::abs(w.space.objects[1].pos.y-.5f)<.005f,"cargo box or sphere missed terrain");
    w=initial;w.space.terrain=grid(255);w.space.objects.resize(1);
    w.space.objects.front().pos.y=.5f;
    sim.reset(w);
    for(int i=0;i<30;++i)sim.step(w,{},dt);
    auto replay=w;auto backup=sim;
    for(int i=0;i<60;++i){sim.step(w,{},dt);backup.step(replay,{},dt);}
    check(physics::soilSample(w.space.terrain,{}).sink>.001f&&w.space.terrain==replay.space.terrain&&
          w.space.objects[0].pos==replay.space.objects[0].pos,"loaded cargo indentation or rollback");
    initial.space.terrain.deformable=false;
    sim.reset(initial);
    for(int i=0;i<120;++i)sim.step(initial,{},dt);
    check(initial.space.objects[0].pos.y<0&&initial.space.terrain.rut.empty()&&
          initial.space.terrain.wet.empty(),"legacy world acquired terrain physics");
}

void testWinchMechanics(bool spatial){
    World w;physics::Simulation sim;
    w.space.enabled=w.space.scripted=spatial;
    auto clear=[&](){w.entities.clear();w.space.objects.clear();};
    auto add=[&](int id,V3 at,int mode)->std::vector<Component>&{
        auto c=makeComponent(ComponentKind::Body,spatial);
        c.params["mode"]=mode;c.params["gravity"]=0;c.params["bounce"]=0;
        if(spatial){
            auto& body=w.space.objects.emplace_back();
            body.id=id;body.pos=at;body.size={.1f,.1f,.1f};body.behaviors={c};
            return body.behaviors;
        }
        auto& body=w.entities.emplace_back();
        body.id=id;body.x=at.x;body.y=at.y;body.w=body.h=.1f;body.behaviors={c};
        return body.behaviors;
    };
    auto move=[&](int index,V3 pos){
        if(spatial)w.space.objects[index].pos=pos;
        else {w.entities[index].x=pos.x;w.entities[index].y=pos.y;}
    };
    auto rope=[&](int target,float length,bool winch){
        auto c=makeComponent(ComponentKind::Joint,spatial);
        c.params["target"]=target;c.params["kind"]=5;c.params["wrap"]=1;
        c.params["length"]=length;c.params["stiffness"]=0;c.params["winch"]=winch;
        c.params["minLength"]=2;c.params["maxLength"]=9;c.params["reel"]=2;
        c.params["pull"]=0;c.params["attached"]=1;c.params["auto"]=0;
        return c;
    };
    auto post=[&](){
        auto c=makeComponent(ComponentKind::Collider,spatial);
        c.params["sx"]=2;c.params["sy"]=spatial?6:2;c.params["sz"]=2;
        return c;
    };
    auto run=[&](int count){for(int i=0;i<count;++i)sim.step(w,{},dt);};
    auto read=[&](){
        const auto list=sim.cables();
        check(list.size()==1,"unexpected cable count");
        return list.front();
    };
    auto close=[](float a,float b,float epsilon=.002f){return std::abs(a-b)<epsilon;};
    auto lateral=[&](V3 v){return spatial?v.z:v.y;};
    const V3 side=spatial?V3{0,0,3}:V3{0,3,0};

    // A single obstacle binds two corners. Its pin positions, rather than
    // the original chord, determine the impulses at both moving hooks.
    add(1,{-3,0,0},1).push_back(rope(2,0,false));
    add(2,{3,0,0},1);
    add(3,{},0).push_back(post());
    sim.reset(w);
    auto cable=read();
    check(cable.owner==1&&cable.slot==1&&!cable.winch&&cable.attached&&cable.wrapped&&
          cable.points.size()==4&&close(cable.distance,2+2*std::sqrt(5.f))&&close(cable.length,cable.distance),
          "box routing or default wrapped rest length");
    auto snapshot=sim;
    sim.velocity(1,{-4,0,0});sim.velocity(2,{4,0,0});run(1);
    cable=read();
    check(cable.tension>100&&sim.velocity(1).x>-2&&sim.velocity(2).x<2&&
          lateral(sim.velocity(1))*lateral(sim.velocity(2))>1&&close(cable.length,cable.distance),
          "wrapped strand must pull along each endpoint segment");
    sim.velocity(1,{});sim.velocity(2,{});
    move(0,side+V3{-3,0,0});move(1,side+V3{3,0,0});run(1);
    cable=read();
    check(!cable.wrapped&&cable.points.size()==2&&close(cable.distance,6)&&close(cable.tension,0)&&
          snapshot.cables().front().wrapped,"unwrapping or cable snapshot isolation");
    move(0,{-3,0,0});move(1,{3,0,0});run(1);
    check(read().wrapped,"rope failed to re-wrap on a later crossing");
    move(2,side*2.f);run(1);
    check(!read().wrapped&&!sim.winch(1,1),"stale support or ordinary rope accepted winch input");

    // Cross a wedge, then move the chord into the empty half of its AABB.
    clear();
    add(1,spatial?V3{0,-.25f,-3}:V3{-3,.25f,0},1).push_back(rope(2,10,false));
    add(2,spatial?V3{0,-.25f,3}:V3{3,.25f,0},1);
    auto wedge=post();
    wedge.params["shape"]=2;wedge.params["sx"]=spatial?6:2;wedge.params["sy"]=2;
    wedge.hull=physics::wedgePoints(spatial);
    add(3,{},0).push_back(wedge);
    sim.reset(w);run(1);
    check(read().wrapped&&read().distance>6.05f,"convex support was not routed");
    move(0,spatial?V3{0,.75f,-2}:V3{-2,-.75f,0});
    move(1,spatial?V3{0,.75f,-.2f}:V3{-.2f,-.75f,0});run(1);
    check(!read().wrapped&&close(read().distance,1.8f),"wrapped the bounding box instead of the convex hull");

    clear();
    auto hook=rope(2,2,true);hook.params["attached"]=0;hook.params["maxLength"]=6.2;
    add(1,{-3,0,0},1).push_back(hook);
    add(2,{3,0,0},1);add(3,{},0).push_back(post());sim.reset(w);
    check(!read().attached&&!sim.winch(1,2)&&!read().attached&&close(read().length,2),
          "out-of-reach hook ignored detour length");
    move(2,side*2.f);run(1);
    check(sim.winch(1,2)&&read().attached&&close(read().length,6),"in-range latch did not pay out");
    run(2);check(close(read().distance,6)&&close(sim.velocity(1).x,0),"latch teleported the endpoints");
    check(sim.winch(1,-2)&&!read().attached&&!sim.winch(1,1)&&
          !sim.winch(1,3)&&!sim.winch(1,std::numeric_limits<float>::quiet_NaN()),"invalid winch command");

    clear();
    auto automatic=rope(0,8,true);automatic.params["auto"]=1;
    add(1,{1,0,0},1).push_back(automatic);
    sim.reset(w);run(60);
    check(close(read().length,7)&&sim.winch(1,0),"automatic reel rate");
    run(30);check(close(read().length,7)&&sim.winch(1,-1),"manual brake");
    run(180);check(close(read().length,9)&&sim.winch(1,1),"winch maximum payout");
    run(480);check(close(read().length,2)&&close(read().distance,1),"winch minimum length or slack");

    // Cap is per microstep and shared by all of its solver iterations.
    clear();
    auto motor=rope(0,4,true);motor.params["reel"]=8;motor.params["pull"]=10;
    auto& load=add(1,{4,0,0},1);load[0].params["mass"]=5;load.push_back(motor);
    sim.reset(w);check(sim.winch(1,1),"manual reel command");run(1);
    cable=read();
    check(close(cable.tension,10)&&close(sim.velocity(1).x,-2*dt,.0001f)&&
          close(cable.distance,4-2*dt*dt,.0001f)&&cable.distance>cable.length,
          "motor force limit bypassed by positional correction");
    check(sim.winch(1,-2)&&close(read().tension,0),"detached motor retained tension");
    sim.velocity(1,{});run(12);
    check(close(read().distance,cable.distance)&&close(read().length,cable.length),"detached motor still actuating");
}

void testCompoundMechanics(bool spatial){
    World w;physics::Simulation sim;
    w.space.enabled=w.space.scripted=spatial;
    auto clear=[&](){w.entities.clear();w.space.objects.clear();};
    auto add=[&](int id,V3 at,float size,int mode)->std::vector<Component>&{
        auto body=makeComponent(ComponentKind::Body,spatial);
        body.params["mode"]=mode;body.params["angularDrag"]=0;
        body.params["bounce"]=0;body.params["friction"]=0;
        if(spatial){
            auto& o=w.space.objects.emplace_back();
            o.id=id;o.pos=at;o.size={size,size,size};o.behaviors={body};return o.behaviors;
        }
        auto& e=w.entities.emplace_back();
        e.id=id;e.x=at.x;e.y=at.y;e.w=e.h=size;e.behaviors={body};return e.behaviors;
    };
    auto part=[&](int shape,float x,V3 size){
        auto c=makeComponent(ComponentKind::Collider,spatial);
        c.params["shape"]=shape;c.params["x"]=x;
        c.params["sx"]=size.x;c.params["sy"]=size.y;c.params["sz"]=size.z;
        return c;
    };
    auto joint=[&](int kind,int target,float bx,float length,float stiffness,float damping){
        auto c=makeComponent(ComponentKind::Joint,spatial);
        c.params["kind"]=kind;c.params["target"]=target;c.params["bx"]=bx;
        c.params["length"]=length;c.params["stiffness"]=stiffness;c.params["damping"]=damping;
        return c;
    };
    auto run=[&](int ticks){for(int i=0;i<ticks;++i)sim.step(w,{},dt);};
    auto nearValue=[](float a,float b,float eps=.001f){return std::abs(a-b)<eps;};
    auto pos=[&](int index=0){return spatial?w.space.objects[index].pos:V3{w.entities[index].x,w.entities[index].y,0};};

    // The visual mesh is deliberately much larger than its two child colliders.
    auto& bar=add(1,{},20,1);
    bar[0].params["mass"]=2;
    bar.push_back(part(1,-2,{1,1,1}));bar.push_back(part(1,2,{1,1,1}));
    sim.reset(w);
    check(sim.overlap({},.5f).empty()&&sim.overlap({},3)==std::vector<int>{1}&&
          sim.overlap({-2,0,0},0)==std::vector<int>{1},"compound gap, owner ID or hit deduplication");
    const float inertia=spatial?8.2f:8.25f;
    physics::BodyPose pose;
    check(sim.torqueImpulse(1,{0,0,inertia})&&sim.pose(1,pose)&&pose.dynamic&&nearValue(pose.mass,2)&&
          nearValue(pose.angularVelocity.z,180.f/std::numbers::pi_v<float>)&&
          nearValue(sim.pointVelocity(1,{2,0,0}).y,2)&&
          nearValue(sim.inverseMassAt(1,{2,0,0},{0,1,0}),.5f+4/inertia),
          "compound parallel axis inertia and point speed");
    auto previous=sim;
    bar[1]=part(0,-2,{.4f,2,1});bar[1].params["rz"]=90;
    run(1);
    check(sim.overlap({-2.8f,0,0},.05f).size()==1&&previous.overlap({-2.8f,0,0},.05f).empty(),
          "local collider rotation or snapshot sharing");
    add(2,{},6,2);
    sim.reset(w);run(1);
    check(sim.events.size()==1&&sim.events[0].a==1&&sim.events[0].b==2&&sim.events[0].began,
          "two children reported duplicate trigger events");
    run(1);check(sim.events.empty(),"repeat compound enter");

    clear();
    auto& slope=add(1,{},20,0);
    slope.push_back(part(2,0,{4,2,4}));
    const V3 origin=spatial?V3{0,5,1}:V3{1,-5,0},direction=spatial?V3{0,-2,0}:V3{0,2,0};
    physics::RayHit hit;
    sim.reset(w);
    check(sim.raycastHit(origin,direction,10,hit)&&hit.id==1&&nearValue(hit.distance,4.5f)&&
          nearValue(hit.point.y,spatial?.5f:-.5f)&&nearValue(hit.normal.y,spatial?.894427f:-.894427f)&&
          nearValue(spatial?hit.normal.z:hit.normal.x,-.447214f)&&
          sim.overlap(spatial?V3{0,.5f,-1}:V3{-1,-.5f,0},.1f).empty(),
          "wedge surface distance, normal or empty half");
    auto& points=slope[1].hull;
    points=physics::wedgePoints(spatial);points.push_back({0,0,0});points.push_back(points.front());
    add(2,origin+direction,.5f,2);
    sim.reset(w);
    check(sim.raycast(origin,direction,10)==2&&sim.raycastHit(origin,direction,10,hit)&&
          hit.id==1&&nearValue(hit.distance,4.5f)&&!sim.raycastHit(origin,direction,10,hit,1),
          "explicit hull points or wheel ray sensor filter");
    auto& ball=add(3,spatial?V3{0,1,1}:V3{1,-1,0},.5f,1);
    ball[0].params["shape"]=1;ball[0].params["gravity"]=spatial?-10:10;
    sim.reset(w);run(45);
    check((spatial?sim.velocity(3).z:sim.velocity(3).x)<-.8f&&sim.grounded(3),
          "sphere did not slide down the convex slope");

    // Both lobes of a dumbbell arrive at once. The impulse at the first
    // foot leaves the second foot closing at t=0 in the following cast.
    clear();
    auto& feet=add(1,{0,1,0},1,1);
    feet[0].params["vy"]=-600;
    feet.push_back(part(1,-2,{.5f,.5f,.5f}));feet.push_back(part(1,2,{.5f,.5f,.5f}));
    add(2,{0,-.05f,0},1,0).push_back(part(0,0,{20,.1f,5}));
    sim.reset(w);run(1);
    check(nearValue(pos().y,.25f,.005f)&&std::abs(sim.velocity(1).y)<.02f&&
          std::abs(sim.angularVelocity(1).z)<.2f,"simultaneous compound contacts lost a foot impulse");

    // Neither the bullet's render size nor the wall's render size is used by CCD.
    for(int shape:{0,1,2}){
        auto slab=part(2,0,{.02f,3,3});
        for(float x:{-.5f,.5f})for(float y:{-.5f,.5f}){
            slab.hull.push_back({x,y,spatial?-.5f:0.f});if(spatial)slab.hull.push_back({x,y,.5f});
        }
        clear();
        auto& bullet=add(1,{-3.14f,0,0},1,1);
        bullet[0].params["vx"]=1000;bullet[0].params["bounce"]=1;bullet[0].params["rotate"]=0;
        auto projectile=part(shape,0,{.02f,.02f,.02f});
        if(shape==2)projectile.hull=slab.hull;
        bullet.push_back(projectile);
        add(2,{},5,0).push_back(slab);
        sim.reset(w);run(1);
        check(sim.velocity(1).x<-990&&pos().x<-4&&sim.events.size()>=1&&
              nearValue(sim.events[0].fraction,.3744f,.002f),"compound CCD against thin convex wall");
    }

    clear();
    add(1,{3,0,0},.2f,1).push_back(joint(4,0,0,1,50,14));
    sim.reset(w);run(240);
    check(nearValue(pos().x,1,.005f)&&std::abs(sim.velocity(1).x)<.01f,"damped spring to world");
    clear();
    add(1,{-2,0,0},.2f,1).push_back(joint(4,2,0,2,50,10));
    add(2,{2,0,0},.2f,1);sim.reset(w);run(180);
    check(nearValue(pos(1).x-pos().x,2,.01f)&&nearValue(pos().x+pos(1).x,0),"spring momentum exchange");
    clear();
    auto& carriage=add(1,{.4f,0,0},.2f,1);
    carriage.push_back(joint(4,0,-2,1,25,5));carriage.push_back(joint(4,0,2,1,25,5));
    sim.reset(w);run(240);
    check(nearValue(pos().x,0,.01f)&&sim.releaseJoint(1)&&!sim.releaseJoint(1),"multiple links on one owner");
    sim.velocity(1,{1,0,0});run(120);check(nearValue(pos().x,1,.01f),"joint release left a link");
    clear();
    add(1,{1,0,0},.2f,1).push_back(joint(5,0,0,3,0,0));
    sim.reset(w);run(10);check(nearValue(pos().x,1),"slack rope pulled inward");
    sim.velocity(1,{10,0,0});run(60);
    check(nearValue(pos().x,3,.01f)&&nearValue(sim.velocity(1).x,0,.01f),"hard rope maximum length");
    sim.velocity(1,{-2,0,0});run(24);
    check(nearValue(pos().x,2.6f,.01f),"rope resisted inward motion");
    clear();
    add(1,{1,0,0},.2f,1).push_back(joint(5,0,0,2,30,4));
    sim.reset(w);sim.velocity(1,{4,0,0});run(20);
    check(nearValue(sim.velocity(1).x,4),"elastic rope applied compression");
    run(30);check(pos().x>2&&sim.velocity(1).x<3,"stretched elastic rope generated no tension");
}

void testAngularMechanics(bool spatial){
    constexpr float degrees=180.f/std::numbers::pi_v<float>;
    auto length=[](V3 v){return std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);};
    auto close=[](float a,float b,float eps=.001f){return std::abs(a-b)<eps;};
    World w;physics::Simulation sim;
    auto clear=[&](){
        w.entities.clear();w.space.objects.clear();
        w.space.enabled=w.space.scripted=spatial;
    };
    auto add=[&](int id,V3 pos,V3 size,int mode,bool sphere=false){
        auto c=makeComponent(ComponentKind::Body,spatial);
        c.params["mode"]=mode;c.params["shape"]=sphere?1:0;
        c.params["rotate"]=1;c.params["angularDrag"]=0;c.params["friction"]=0;c.params["bounce"]=0;
        if(spatial){
            Object3D o;o.id=id;o.pos=pos;o.size=size;o.behaviors={c};w.space.objects.push_back(o);
        }else{
            Entity e;e.id=id;e.x=pos.x;e.y=pos.y;e.w=size.x;e.h=size.y;e.behaviors={c};w.entities.push_back(e);
        }
    };
    auto first=[&]()->std::vector<Component>&{
        return spatial?w.space.objects[0].behaviors:w.entities[0].behaviors;
    };
    auto pos=[&](int i=0){
        return spatial?w.space.objects[i].pos:V3{w.entities[i].x,w.entities[i].y,0};
    };
    auto roll=[&](int i=0){return spatial?w.space.objects[i].rotation.z:w.entities[i].angle;};
    auto run=[&](int ticks){for(int i=0;i<ticks;++i)sim.step(w,{},dt);};
    auto link=[&](int kind,int target=0)->Component&{
        auto joint=makeComponent(ComponentKind::Joint,spatial);
        joint.params["target"]=target;joint.params["kind"]=kind;joint.params["axis"]=2;
        return first().emplace_back(joint);
    };

    clear();add(1,{},{2,2,2},1,true);
    first()[0].params["mass"]=2;
    sim.reset(w);
    check(sim.impulseAt(1,{2,0,0},{0,1,0})&&close(sim.velocity(1).x,1),"off-centre momentum");
    const float expected=(spatial?-2.5f:-2.f)*degrees;
    check(close(sim.angularVelocity(1).z,expected),"solid disc/sphere inertia");
    auto backup=sim;
    run(10);
    check(close(roll(),expected*dt*10,.01f)&&close(pos().x,10*dt),"rotation and translation writeback");
    check(sim.torqueImpulse(1,{0,0,2})&&close(sim.angularVelocity(1).z,0)&&
          close(backup.angularVelocity(1).z,expected),"angular momentum or snapshot isolation");
    check(!sim.angularVelocity(1,{0,0,std::numeric_limits<float>::quiet_NaN()})&&
          !sim.impulseAt(999,{},{})&&!sim.motor(1,30,5),"invalid rigid command");
    clear();add(1,{},{2,2,2},1);
    first()[0].params.erase("rotate");
    sim.reset(w);
    check(!sim.angularVelocity(1,{0,0,90})&&sim.impulseAt(1,{1,0,0},{0,1,0})&&
          sim.angularVelocity(1)==V3{},"pre-rotation component compatibility");

    if(spatial){
        clear();add(1,{},{2,4,6},1);
        w.space.objects[0].rotation={0,90,0};first()[0].params["mass"]=3;
        sim.reset(w);
        // At 90 degrees about Y, local Z (moment 5) points along world X.
        check(sim.torqueImpulse(1,{5,0,0})&&close(sim.angularVelocity(1).x,degrees,.01f),
              "rotation of inverse inertia tensor");
        run(60);
        check(close(sim.angularVelocity(1).x,degrees,.025f)&&std::abs(w.space.objects[0].rotation.z)>10,
              "quaternion integration lost principal-axis rotation");
    }

    clear();add(1,{3,0,0},{.5f,.5f,.5f},1,true);
    link(1).params["length"]=0;
    sim.reset(w);
    run(4);
    check(close(pos().x,3)&&sim.gravity(1,-10),"pendulum release command");
    run(75);
    check(pos().y<-1&&close(length(pos()),3,.006f),"distance constraint drift");
    check(sim.releaseJoint(1)&&!sim.releaseJoint(1),"detach once");
    run(24);
    check(length(pos())>3.04f,"released pendulum remained tethered");

    clear();add(1,{},{4,.2f,.6f},1);
    auto& hinge=link(0);
    hinge.params["limit"]=1;hinge.params["min"]=-20;hinge.params["max"]=30;
    sim.reset(w);
    check(sim.motor(1,90,120),"hinge motor missing");
    run(90);
    check(close(roll(),30,.5f)&&length(pos())<.001f,"positive hinge limit");
    check(sim.motor(1,-100,90),"reverse motor command");
    run(100);
    check(close(roll(),-20,.5f),"negative hinge limit");

    clear();add(1,{},{4,.2f,1},1);link(0);
    add(2,{1.4f,2,0},{.34f,.34f,.34f},1,true);
    sim.reset(w);sim.velocity(2,{0,-260,0});run(1);
    check(sim.angularVelocity(1).z<-10&&length(pos())<.005f&&
          sim.velocity(2).y>-259,"collision did not actuate seesaw");

    clear();add(1,{-1,0,0},{1,1,1},1);
    auto& fixed=link(3,2);fixed.params["ax"]=1;fixed.params["bx"]=-1;
    add(2,{1,0,0},{1,1,1},1);
    sim.reset(w);sim.impulse(1,{0,2,0});run(60);
    check(close(length(pos(0)-pos(1)),2,.01f)&&close(roll(0),roll(1),.1f)&&
          close((pos(0).y+pos(1).y)*.5f,.5f,.005f),"two-body fixed joint momentum");

    clear();add(1,{0,-1,0},{.3f,2,.3f},1);
    link(2).params["ay"]=1;
    sim.reset(w);sim.impulse(1,{1,0,0});run(50);
    check(close(length(pos()),1,.01f)&&pos().x>.12f,"ball joint anchor drift");

    // The projectile travels over 400 diameters in a single 120 Hz tick.
    clear();add(1,{-3.14f,0,0},{.02f,.02f,.02f},1,true);
    add(2,{-2,0,0},{.01f,3,3},2);
    add(3,{},{.01f,3,3},0);add(4,{1,0,0},{.01f,3,3},2);
    first()[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{1000,0,0});run(1);
    bool gotSensor=false,gotWall=false;
    for(const auto& e:sim.events)if(e.began){
        check(e.b!=4,"sensor behind a wall received a ghost event");
        if(e.b==2)gotSensor=close(e.fraction,.135f,.0005f);
        if(e.b==3)gotWall=close(e.fraction,.375f,.0005f)&&e.impulse>1900&&e.normal.x>.99f&&close(e.point.x,-.005f);
    }
    check(gotSensor&&gotWall&&sim.velocity(1).x<-999&&pos().x<-5,"continuous sensor and thin wall TOI");
    clear();add(1,{-2,0,0},{.04f,.04f,.04f},1,true);add(2,{2,0,0},{.04f,.04f,.04f},1,true);
    first()[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{900,0,0});sim.velocity(2,{-900,0,0});run(1);
    check(sim.velocity(1).x<-890&&sim.velocity(2).x>890,"relative-motion sphere cast");
    if(spatial){
        clear();add(1,{-1,.059f,.059f},{.02f,.02f,.02f},1,true);
        add(2,{},{.1f,.1f,.1f},0);
        sim.reset(w);sim.velocity(1,{400,0,0});run(1);
        check(sim.events.empty()&&pos().x>2,"expanded slab reported false corner contact");
    }

    // A CCD box must stop at the first solid, after passing a thin box sensor
    // and a round sensor. The old 16-step cap would miss all three contacts.
    clear();add(1,{-3.14f,0,0},{.02f,.02f,.02f},1);
    add(2,{-2,0,0},{.01f,3,3},2);add(3,{-1,0,0},{.04f,.04f,.04f},2,true);
    add(4,{},{.01f,3,3},0);add(5,{1,0,0},{.01f,3,3},2);
    first()[0].params["ccd"]=1;first()[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{1000,0,0});run(1);
    int stage=0;
    for(auto& e:sim.events)if(e.began){
        check(e.b==stage+2,"CCD box sensor order or stale trajectory");
        const float times[]={.135f,.2532f,.375f};
        check(stage<3&&close(e.fraction,times[stage],.0005f),"box sweep contact time");
        ++stage;
    }
    check(stage==3&&sim.velocity(1).x<-998&&pos().x<-5,"CCD box missed thin wall");
    clear();add(1,{-2,0,0},{.04f,.04f,.04f},1);add(2,{2,0,0},{.04f,.04f,.04f},1);
    first()[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{900,0,0});sim.velocity(2,{-900,0,0});run(1);
    check(sim.velocity(1).x<-890&&sim.velocity(2).x>890&&!sim.events.empty()&&
          close(sim.events.front().fraction,.264f,.001f),"two moving box sweep");
    clear();add(1,{-2,0,0},{.04f,.04f,.04f},1);add(2,{},{.08f,.08f,.08f},0,true);
    first()[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{900,0,0});run(1);
    check(sim.velocity(1).x<-890&&!sim.events.empty()&&sim.events.front().normal.x>.999f,
          "moving box versus round solid");
    clear();add(1,{-2,0,0},{.04f,.04f,.04f},1);add(2,{},{.01f,7,1},0);
    first()[0].params["bounce"]=1;first()[0].params["rotate"]=0;
    if(spatial)w.space.objects[1].rotation.z=30;
    else w.entities[1].angle=30;
    sim.reset(w);sim.velocity(1,{1000,0,0});run(1);
    check(close(sim.velocity(1).x,-500,.2f)&&close(sim.velocity(1).y,-866.025f,.2f),
          "oblique box impact normal");

    // The rotor starts and ends clear of the sensor, sweeping through it
    // solely by changing orientation. Use an out-of-plane test for 3D.
    const V3 location=spatial?V3{1.45f,0,-1.04f}:V3{1.45f,1.04f,0};
    const V3 spin=spatial?V3{0,9000,0}:V3{0,0,9000};
    clear();add(1,{},{4,.04f,.04f},1);add(2,location,{.04f,.04f,.04f},2);
    sim.reset(w);sim.angularVelocity(1,spin);run(1);
    check(sim.events.size()==2&&sim.events.front().began&&!sim.events.back().began&&
          sim.events.front().fraction>.4f&&sim.events.front().fraction<.5f&&
          length(sim.events.front().point-location)<.07f,"rotation-only box sensor sweep");
    clear();add(1,location,{.04f,.04f,.04f},1);add(2,{},{4,.04f,.04f},1);
    sim.reset(w);sim.angularVelocity(2,spin);run(1);
    check(!sim.events.empty()&&sim.events.front().impulse>0&&length(sim.velocity(1))>5,
          "rotating target did not transfer momentum");
}

void testUnifiedPhysics(){
    using enum PhysicsBackend;
    using enum SubmitResult;
    for(const auto backend:{Legacy2D,Component2D,Component3D,Adventure3D}){
        const bool spatial=backend==Component3D||backend==Adventure3D;
        Project p;p.acceleration=0;p.space.enabled=spatial;
        p.space.scripted=backend==Component3D;p.space.adventure=backend==Adventure3D;
        for(bool dynamic:{false,true}){
            auto body=makeComponent(ComponentKind::Body,spatial);
            body.params["mode"]=dynamic?1:0;body.params["mass"]=2;
            const int id=dynamic?13:29;
            if(spatial){
                auto& o=p.space.objects.emplace_back();
                o.id=id;o.pos={dynamic?1.f:15.f,5,0};o.size={1,1,1};
                if(backend==Component3D)o.behaviors={body};
                else {o.role=dynamic?Role3D::Crate:Role3D::Wall;o.mass=2;}
            }else{
                auto& e=p.entities.emplace_back();
                e.id=id;e.x=dynamic?100.f:200.f;e.y=100;e.w=e.h=1;
                if(backend==Component2D)e.behaviors={body};
                else {e.rigid=dynamic?Rigid::Dynamic:Rigid::Static;e.mass=2;}
            }
        }
        Game g;std::string error;
        check(g.start(p,error),"unified body scene");
        g.debugLogic(true);
        PhysicsBody moving,fixed;
        check(g.physicsBody(13,moving)&&moving.handle.backend==backend&&moving.dynamic&&
              moving.mass==2&&g.physicsBody(29,fixed)&&!fixed.dynamic,"body ownership");
        const auto h=moving.handle;
        check(g.applyImpulse(fixed.handle,{1,0,0})==Structural&&
              g.setVelocity(h,{std::numeric_limits<float>::infinity(),0,0})==Invalid,"invalid body writes");
        if(!spatial)check(g.setVelocity(h,{0,0,1})==Invalid,"nonplanar command");
        check(g.setVelocity(h,{4,0,0})==Queued&&g.applyImpulse(h,{6,0,0})==Queued,"ordered body writes");
        PhysicsBody after;
        check(g.physicsBody(13,after)&&after.velocity.x==0,"body command escaped tick");
        g.tick(dt,{});
        if(backend==Component2D||backend==Component3D){
            const auto stats=g.profile().solver;
            check(stats.bodies==2&&stats.dynamic==1&&stats.substeps>0,"physics profiler data");
        }
        check(g.physicsBody(13,after)&&after.velocity.x>6.9f&&after.velocity.x<=7.01f&&
              std::abs(after.center.x-moving.center.x-7*dt)<.001f,"single integration with mass");
        if(backend!=Adventure3D){
            check(g.seekPhysics(0)&&g.applyImpulse(h,{})==StaleHandle&&g.seekPhysics(1),"body command rewind");
            PhysicsBody again;
            check(g.physicsBody(13,again)&&again.center==after.center&&again.velocity==after.velocity,
                  "replayed body state");
        }
        check(g.start(p,error)&&g.setVelocity(h,{})==StaleHandle,"stale scene body");
        g.stop();
        check(!g.physicsBody(13,after)&&g.setVelocity(h,{})==Inactive,"inactive body handle");
    }
}

void testSharedPlanarContacts(){
    using enum PhysicsBackend;
    using enum SubmitResult;
    Project p;p.acceleration=0;
    Entity a,b;
    a.id=9;a.rigid=Rigid::Dynamic;a.x=100;a.y=100;a.w=a.h=10;
    a.mass=2;a.friction=0;a.restitution=1;a.shape=Shape::Ball;
    a.collider=b.collider=true;
    a.script="hit.lua";
    p.assets.push_back({a.script,Kind::Lua,R"(
        function update(self,dt) end
        function on_collision(self,other) add_score(1) end
    )"});
    b.id=2;b.x=114;b.y=100;b.w=b.h=10;
    auto c=makeComponent(ComponentKind::Body,false);
    c.params["shape"]=1;c.params["mode"]=1;c.params["mass"]=2;
    c.params["bounce"]=1;c.params["friction"]=0;
    auto logic=makeComponent(ComponentKind::Logic,false);
    auto hit=makeLogicNode(LogicOp::OnTouch,1,0,0);
    hit.text="legacy";hit.next=2;
    auto score=makeLogicNode(LogicOp::AddScore,2,180,0);score.value=10;
    logic.logic.nodes={hit,score};
    b.behaviors={c,logic};p.entities={a,b};
    Game g;std::string error;
    auto start=[&](){if(!g.start(p,error))throw std::runtime_error("shared planar: "+error);};
    start();g.debugLogic(true);
    PhysicsBody left,right;
    auto read=[&](){check(g.physicsBody(9,left)&&g.physicsBody(2,right)&&
        left.handle.backend==Legacy2D&&right.handle.backend==Component2D,"mixed planar handle ownership");};
    read();
    check(g.applyImpulse(left.handle,{240,0,0})==Queued,"mixed initial impulse");
    g.tick(dt,{});read();
    check(std::abs(left.center.x-101)<.001f&&right.center.x==114&&g.profile().solver.bodies==2,
          "mixed body advanced twice or omitted");
    int begins=0,exits=0;
    for(int i=1;i<10;++i){
        g.tick(dt,{});
        for(auto& ev:g.physicsEvents()){
            check(ev.a==2&&ev.b==9,"mixed unordered pair");
            if(ev.began){++begins;check(ev.impulse>200&&ev.normal.x<-.9f,"mixed normal/impulse");}
            else ++exits;
        }
    }
    read();
    check(std::abs(left.velocity.x)<.1f&&std::abs(right.velocity.x-120)<.1f&&
          begins==1&&exits==1&&g.world().score==11,"two-way momentum or duplicate graph/Lua collision");
    const auto before=g.world().entities;
    check(g.seekPhysics(0)&&g.seekPhysics(10)&&g.world().entities==before&&g.world().score==11,
          "mixed physics Lua restore mismatch");
    // Transfer the momentum in the other direction without a scene rebuild.
    read();
    check(g.setVelocity(right.handle,{-120,0,0})==Queued,"mixed return velocity");
    for(int i=0;i<12;++i)g.tick(dt,{});
    read();
    check(left.velocity.x< -119&&std::abs(right.velocity.x)<.1f&&g.world().score==22,
          "component impulse did not reach legacy body");
    // The shared solver handles CCD and forwards the same contact to FX.
    p.entities[0].rigid=Rigid::Static;p.entities[0].shape=Shape::Box;
    p.entities[0].w=1;p.entities[0].explosive=true;p.entities[0].threshold=300;
    p.entities[1].behaviors[0].params["vx"]=-4200;
    start();g.tick(dt,{});
    check(g.world().detonations==1&&g.world().entities[1].vx>4000&&
          !g.world().contacts.empty()&&g.world().contacts.front().impulse>0,"shared thin wall or FX");
    p.entities[0]=a;p.entities[0].script.clear();p.entities[0].gravity=30;
    p.entities[1]=b;p.acceleration=90;
    start();g.tick(dt,{});read();
    check(std::abs(left.velocity.y-1)<.001f&&right.velocity.y==0,"scene acceleration applied twice");
    p.entities[0].launcher=true;
    start();g.tick(dt,{});read();
    check(left.center.y==100&&g.applyImpulse(left.handle,{10,0,0})==Structural&&
          g.profile().solver.bodies==1,"inactive mixed launcher entered solver");
    g.tick(dt,{.click=true,.mx=100,.my=100});g.tick(dt,{.click=true,.mx=60,.my=100});
    g.tick(dt,{.mx=60,.my=100});read();
    check(g.world().inFlight&&left.velocity.x>300&&g.profile().solver.bodies==2,"shared launcher did not activate");
    g.tick(dt,{.action=true});g.tick(dt,{});read();
    check(!g.world().inFlight&&left.center.x==100&&g.profile().solver.bodies==1,"shared launcher recall");
    // A failed rebuild must leave the playable scene untouched.
    p.entities[0].launcher=false;p.entities[0].behaviors={c};
    check(!g.start(p,error)&&!error.empty()&&g.running(),"duplicate mixed ownership accepted");
    p.entities[0].behaviors.clear();
    while(p.entities.size()<=physics::maxBodies){
        Entity e;e.id=100+int(p.entities.size());e.behaviors={c};p.entities.push_back(std::move(e));
    }
    check(!g.start(p,error)&&!error.empty()&&g.running(),"mixed aggregate capacity not enforced");
}

void testSharedAdventureContacts(){
    using enum SubmitResult;
    Project p;p.space.enabled=p.space.adventure=true;
    Object3D box,ball;
    box.id=3;box.role=Role3D::Crate;box.mass=2;box.pos={0,5,0};box.size={1,1,1};
    box.friction=0;box.restitution=1;
    ball.id=11;ball.role=Role3D::Decor;ball.pos={-1.4f,5,0};ball.size={1,1,1};
    auto c=makeComponent(ComponentKind::Body,true);
    c.params["shape"]=1;c.params["mode"]=1;c.params["mass"]=2;
    c.params["gravity"]=-p.space.gravity;c.params["bounce"]=1;c.params["friction"]=0;
    ball.behaviors={c};p.space.objects={ball,box};
    Game g;std::string error;
    auto start=[&](){if(!g.start(p,error))throw std::runtime_error("shared adventure: "+error);};
    start();
    PhysicsBody left,right;
    auto read=[&](){check(g.physicsBody(11,left)&&g.physicsBody(3,right)&&
        left.handle.backend==PhysicsBackend::Component3D&&right.handle.backend==PhysicsBackend::Adventure3D&&
        left.mass==2&&right.mass==2,"adventure body ownership");};
    read();
    check(g.applyImpulse(left.handle,{24,0,0})==Queued,"mixed adventure impulse");
    int starts=0,ends=0;
    for(int i=0;i<14;++i){
        g.tick(dt,{});read();
        if(i==0)check(std::abs(left.center.x+1.3f)<.001f&&
             std::abs(left.velocity.y+p.space.gravity*dt)<.001f,"adventure duplicate integration or gravity");
        for(auto& event:g.physicsEvents()){
            check(event.a==3&&event.b==11&&event.fraction>0&&event.fraction<=1,"unsorted adventure pair");
            if(event.began){++starts;check(event.normal.x<-.9f,"wrong adventure normal");}else ++ends;
        }
    }
    check(right.velocity.x>10&&std::abs(left.velocity.x)<1&&starts==1&&ends==1,
          "component sphere did not transfer momentum to adventure crate");
    check(g.setVelocity(right.handle,{-12,right.velocity.y,0})==Queued,"mixed crate velocity");
    for(int i=0;i<22;++i)g.tick(dt,{});
    read();check(left.velocity.x< -9,"crate did not transfer momentum to component sphere");
    auto previous=left.handle;
    p.space.objects.front().behaviors[0].params["mode"]=2;
    check(!g.start(p,error)&&!error.empty()&&g.physicsBody(11,left)&&previous==left.handle,
          "unsupported adventure trigger accepted or healthy scene lost");
    // A regular player capsule must be able to stand on an authored Body.
    p.space.objects.front().behaviors[0].params["mode"]=0;
    p.space.objects.front().behaviors[0].params["shape"]=0;
    p.space.objects.front().behaviors[0].params["bounce"]=0;
    p.space.objects.front().pos={0,-.5f,0};p.space.objects.front().size={12,1,12};
    p.space.objects.back().role=Role3D::Player;
    p.space.objects.back().pos={0,1.5f,0};p.space.objects.back().size={.8f,2,.8f};
    start();
    for(int i=0;i<180;++i)g.tick(dt,{});
    check(g.physicsBody(3,right)&&right.grounded&&std::abs(right.center.y-1)<.05f,
          "adventure capsule did not land on component platform");
}

void testPhysicsCapacity(bool spatial){
    Project p;
    p.space.enabled=p.space.scripted=spatial;
    auto body=makeComponent(ComponentKind::Body,spatial);
    auto child=makeComponent(ComponentKind::Collider,spatial);
    auto components=std::vector<Component>{body,child,child,child,child};
    for(int i=0;i<int(physics::maxBodies);++i){
        if(spatial){
            auto& o=p.space.objects.emplace_back();
            o.id=i+1;o.pos={float((i%32)*3),2,float((i/32)*3)};o.size={1,1,1};
            o.behaviors=components;
        }else{
            auto& e=p.entities.emplace_back();
            e.id=i+1;e.x=float((i%32)*3);e.y=float((i/32)*3);
            e.w=e.h=1;e.behaviors=components;
        }
    }
    Game g;std::string error;
    check(g.start(p,error),"1024 bodies with 4096 child colliders");
    PhysicsBody tail;
    check(g.physicsBody(int(physics::maxBodies),tail),"capacity tail body missing");
    auto& first=spatial?p.space.objects.front().behaviors:p.entities.front().behaviors;
    first.push_back(child);
    check(!g.start(p,error)&&error.find("4096")!=std::string::npos,"4097th collider accepted");
    first.pop_back();
    if(spatial){auto& o=p.space.objects.emplace_back();o.id=1025;o.behaviors={body};}
    else {auto& e=p.entities.emplace_back();e.id=1025;e.behaviors={body};}
    check(!g.start(p,error)&&error.find("1024")!=std::string::npos,"1025th body accepted");
    PhysicsBody previous;
    check(g.physicsBody(1024,previous)&&tail.handle==previous.handle,"failed scene replaced valid scene");
}

void testComponentPhysics(){
    auto body=[](int mode,bool sphere=false){
        auto c=makeComponent(ComponentKind::Body,true);
        c.params["mode"]=mode;c.params["shape"]=sphere?1:0;c.params["bounce"]=0;
        return c;
    };
    auto object=[&](int id,V3 center,V3 size,int mode,bool sphere=false){
        Object3D o;o.id=id;o.pos=center;o.size=size;o.behaviors.push_back(body(mode,sphere));return o;
    };
    physics::Simulation sim;
    World w;w.space.enabled=w.space.scripted=true;
    auto& objects=w.space.objects;
    objects.push_back(object(10,{0,3,0},{1,1,1},1,true));
    objects.push_back(object(2,{0,-.25f,0},{8,.5f,8},0));
    auto& config=objects[0].behaviors[0].params;
    config["gravity"]=-20;
    config["mass"]=2;
    sim.reset(w);
    check(sim.raycast({0,5,0},{0,-3,0},10)==10&&sim.raycast({0,5,0},{0,-1,0},10,10)==2,
          "3D closest ray, normalisation and exclusion");
    check(!sim.raycast({0,5,0},{0,-1,0},.5f)&&!sim.raycast({0,5,0},{},20),
          "3D ray range and zero direction");
    int enters{};
    for(int i=0;i<180;i++){
        sim.step(w,{},dt);
        for(auto ev:sim.events)if(ev.began&&ev.a==2&&ev.b==10)++enters;
    }
    check(enters==1&&sim.grounded(10)&&std::abs(objects[0].pos.y-.5f)<.001f,
          "3D resting contact failed to settle");
    check(sim.overlap({0,.25f,0},.3f)==std::vector<int>{2,10}&&
          sim.overlap({0,.25f,0},.3f,10)==std::vector<int>{2},"ordered overlap");
    check(sim.impulse(10,{8,0,0})&&sim.velocity(10).x==4&&!sim.impulse(2,{1,0,0})&&
          !sim.velocity(999,{})&&!sim.velocity(10,{std::numeric_limits<float>::infinity(),0,0}),
          "3D mass, impulse, static bodies or invalid velocity");
    auto snapshot=sim;
    std::swap(objects[0],objects[1]);
    sim.step(w,{},dt);
    check(sim.velocity(10).x<4&&sim.velocity(10).x>0&&objects[1].pos.x>0&&
          snapshot.velocity(10).x==4,"friction, stable IDs and rollback copy");
    auto drive=makeComponent(ComponentKind::Drive,true);
    drive.params["jump"]=7;
    objects[1].behaviors.push_back(drive);
    Pad input;input.up=true;input.action=true;
    sim.step(w,input,dt);
    check(sim.velocity(10).z>0&&sim.velocity(10).y>6&&!sim.grounded(10),"3D drive and jump");
    {
        auto trial=w;
        trial.space.objects[1].pos={0,.59f,0};
        physics::Simulation landing;
        landing.reset(trial);landing.velocity(10,{0,-2,0});
        landing.step(trial,input,dt);
        check(landing.velocity(10).y<0,"jump allowed in mid-air");
        for(int i=0;i<12;++i)landing.step(trial,{},dt);
        check(landing.velocity(10).y>3,"lost a jump tapped before landing");
    }
    objects[1].behaviors[0].enabled=false;
    sim.step(w,input,dt);
    const auto still=objects[1].pos;
    sim.step(w,input,dt);
    check(objects[1].pos==still&&!sim.impulse(10,{1,1,1}),"Drive ran without a live body");

    objects={object(4,{0,0,4},{4,1,.3f},0)};
    objects[0].rotation.y=45;
    sim.reset(w);
    check(sim.overlap({1.3f,0,2.7f},.01f)==std::vector<int>{4}&&
          sim.overlap({1.3f,0,5.3f},.01f).empty()&&sim.raycast({1.2f,0,0},{0,0,1},3.f)==4,
          "oriented 3D box queries");
    objects.push_back(object(5,{1.3f,0,2.7f},{.4f,.4f,.4f},2));
    sim.step(w,{},dt);
    check(sim.events.size()==1&&sim.events[0].began,"trigger touching static object");
    sim.step(w,{},dt);
    check(sim.events.empty(),"persistent trigger repeats");
    objects[1].visible=false;
    sim.step(w,{},dt);
    check(sim.events.size()==1&&!sim.events[0].began,"hidden trigger exit");

    objects={object(1,{-.2f,0,0},{.08f,.08f,.08f},1,true),object(2,{},{.04f,2,2},2)};
    sim.reset(w);sim.velocity(1,{60,0,0});
    sim.step(w,{},dt);
    check(sim.events.size()==2&&sim.events[0].began&&!sim.events[1].began&&objects[0].pos.x>.29f,
          "fast trigger enter and leave within one tick");
    objects[0].pos.x=-.2f;
    objects[1].behaviors[0].params["mode"]=0;
    objects[1].behaviors[0].params["bounce"]=1;
    sim.reset(w);sim.velocity(1,{60,0,0});
    sim.step(w,{},dt);
    check(sim.velocity(1).x<-59&&objects[0].pos.x<0,"thin solid or restitution");

    World flat;
    Entity avatar;avatar.id=1;avatar.x=20;avatar.y=40;avatar.w=avatar.h=10;
    avatar.behaviors={body(1),makeComponent(ComponentKind::Drive,false)};
    flat.entities.push_back(avatar);
    sim.reset(flat);input={};input.up=true;
    for(int i=0;i<10;++i)sim.step(flat,input,dt);
    check(flat.entities[0].y<40&&sim.velocity(1).y<0&&sim.velocity(1).z==0,"2D drive points up");
    for(int i=0;i<12;++i)sim.step(flat,{},dt);
    check(std::abs(sim.velocity(1).y)<.01f,"2D drive did not brake");
    avatar.behaviors[0].params["gravity"]=250;avatar.behaviors[1].params["jump"]=140;
    avatar.angle=45;
    Entity ground;ground.id=2;ground.x=20;ground.y=90;ground.w=200;ground.h=20;
    ground.behaviors={body(0)};
    flat.entities={avatar,ground};
    sim.reset(flat);
    for(int i=0;i<130;++i)sim.step(flat,{},dt);
    check(sim.grounded(1)&&std::abs(flat.entities[0].y-(80.f-std::sqrt(50.f)))<.01f,
          "2D oriented body and gravity");
    check(sim.raycast({20,10,0},{0,1,0},200,1)==2&&sim.overlap({20,90,0},3)==std::vector<int>{2},
          "2D ray and overlap");
    input={};input.action=true;sim.step(flat,input,dt);
    check(sim.velocity(1).y<-130&&flat.entities[0].vy==sim.velocity(1).y,"2D jump and velocity sync");
}

void testFreeScene(){
    Project p;
    p.space.enabled=p.space.scripted=true;
    p.space.camera.follow=false;
    Game g;std::string err;
    check(g.start(p,err),"blank scene");
    g.tick(dt,{});
    check(g.world().space.objects.empty()&&g.world().phase==Phase::Playing,"injected game rules");
    Object3D o;o.id=7;o.name="Pivot";o.visible=false;
    o.behaviors={{"a.lua",true,{{"rate",2.5}}},{"b.lua",true,{}},{"unused.lua",false,{}}};
    p.space.objects.push_back(o);
    p.assets.push_back({"a.lua",Kind::Lua,R"(
        local s=fuya.state
        function start(self)
            assert(self.id==7 and param("rate")==2.5 and param("other",8)==8)
            s.n=(s.n or 0)+1
            self.ref=spawn3d{name="Part", shape="crystal",x=0.4,color=0xff8844}
            assert(self.ref>7 and find3d("Part")==self.ref)
            camera3d{x=4,pitch=54,theme=2}
            ui3d(8,{x=25,panel=true,alpha=.8})
        end
        function update(self,dt)
            local o=get3d(self.ref)
            assert(o and o.color==0xff8844 and o.shape=="crystal")
            set3d(o.id,{ry=o.ry+param("rate"),metallic=.5,clip="move",animationSpeed=2})
            ui3d(9,{text=tostring(s.n)})
            if key("action") then
                assert(destroy3d(o.id) and not get3d(o.id))
                ui3d(8,nil)
                win()
            end
            if key("attack") then
                destroy3d(self.ref)
                spawn3d{name="leak"}
                camera3d{x=99}
                add_score(500)
                set3d(self.id,{x=6,sy=-1})
            end
        end
    )"});
    p.assets.push_back({"b.lua",Kind::Lua,R"(
        function update(self,dt)
            assert(not fuya.state.n)
            local id=find3d("Part")
            if id then
                set3d(self.id,{visible=true})
                if touching3d(id,self.id) then add_score(1) end
            end
        end
    )"});
    p.assets.push_back({"unused.lua",Kind::Lua,"function update() error('disabled') end"});
    check(g.start(p,err),"behavior setup");
    g.tick(dt,{});
    auto& w=g.world();
    check(w.score==1&&w.space.find(8)&&w.space.find(8)->rotation.y==2.5f&&
        w.space.find(8)->clip=="move"&&w.space.camera.target.x==4&&w.space.theme==2&&
        w.overlay.size()==2&&w.overlay[1].text=="1"&&g.profile().scriptCount==2,"3D component execution");
    const auto folder=fs::current_path()/".codex"/"qa"/"component";
    auto save=folder/"state.sav";
    check(g.saveSlot(save,err),"3D save");
    check(g.reload(p,err),"3D reload");
    g.tick(dt,{});
    check(g.world().overlay[1].text=="2","3D hot reload state");
    check(g.start(p,err)&&g.loadSlot(save,err),"3D load");
    g.tick(dt,{});
    check(g.world().overlay[1].text=="2","3D loaded component data");
    Pad key;key.action=true;g.tick(dt,key);
    check(g.world().phase==Phase::Won&&g.world().overlay.size()==1&&!g.world().space.find(8),"3D cleanup");
    check(g.start(p,err),"rollback setup");g.tick(dt,{});
    key={};key.attack=true;g.tick(dt,key);
    check(!g.error().empty()&&g.world().score==1&&g.world().space.objects.size()==2&&
        g.world().space.find(8)&&g.world().space.find(7)->pos.x==0&&
        g.world().space.camera.target.x==4,"failed script corrupted scene");
    p.assets[0].data="function update(self,dt) apply_impulse(1,2) end";
    check(!g.start(p,err),"2D operation allowed without body");
    p.assets[0].data="function update(self,dt) spawn3d{shape='model',mesh='missing.glb'} end";
    check(!g.start(p,err),"missing mesh");
}
} // namespace

int main() {
    try {
        testLifecycle(false);
        testLifecycle(true);
        testComponentIntegration(false);
        testComponentIntegration(true);
        testTerrainMechanics();
        testWinchMechanics(false);
        testWinchMechanics(true);
        testCompoundMechanics(false);
        testCompoundMechanics(true);
        testAngularMechanics(false);
        testAngularMechanics(true);
        testUnifiedPhysics();
        testSharedPlanarContacts();
        testSharedAdventureContacts();
        testPhysicsCapacity(false);
        testPhysicsCapacity(true);
        testComponentPhysics();
        testFreeScene();
        testHierarchy();
        testConsole();
        testProfile();
        testMotion();
        testContacts();
        testBindings();
        testReload();
        testLifecycleRollback(false);
        testLifecycleRollback(true);
        testScriptFaultRecovery();
        testSandbox();
        testCampaign();
        testButtons();
        testSceneLua();
        testScreenSpaceAndAnimation();
        testMomentum();
        testTower();
        testLauncher();
        testLuaHistory(false);
        testLuaHistory(true);
        testPureLuaHistory();
        testLuaHistoryLimit();
        testPhysicsLua();
        testScriptSnapshots();
        std::cout << "Gameplay tests passed: physics, animation, UI, campaigns, Lua state, reload and limits\n";
    } catch (const std::exception& error) {
        std::cerr << "Gameplay test failed: " << error.what() << '\n';
        return 1;
    }
}
