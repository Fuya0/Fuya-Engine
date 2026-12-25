#include "orbit/orbit.hpp"
#include "sweep/sweep.hpp"
#include "lab.hpp"
#include <cstdio>
#include <stdexcept>

using namespace fuya;
using namespace orbit;

static void check(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
static void click(Input& in, Vec2 p) {
    in.push(Key::Primary,true,p);
    in.push(Key::Primary,false,p);
}
int main() try {
    Vec2 reference{};
    for (int rate:{30,60,144,240}) {
        OrbitScene scene;
        Input in;
        FixedClock timer;
        scene.reset();
        click(in,targets[0]);
        int steps=0;
        for(int frame=0;frame<rate;++frame) {
            steps+=timer.advance(1.0/rate,[&](float dt){
                scene.update(dt,in);
                if (scene.seconds()>.4) in.push(Key::Right,true);
            });
        }
        check(steps==120,"inconsistent number of steps");
        check(scene.hits()==1 && scene.shots()==1,"single shot must reach top gate exactly once");
        if (rate==30) reference=scene.ship();
        check(length(scene.ship()-reference)<.001f,"motion depends on frame rate");
        std::printf("%d fps: %d ticks, ship.x = %.3f, hits = %d\n",rate,steps,scene.ship().x,scene.hits());
    }

    OrbitScene scene;
    Controls ctrl;
    Input in;
    check(scene.ui(Pointer::Down,{1115,521},ctrl),"slider capture");
    scene.ui(Pointer::Drag,{1460,540},ctrl);
    check(scene.gravity()==3,"drag must clamp");
    scene.ui(Pointer::Drag,{1090,540},ctrl);
    scene.ui(Pointer::Up,{},ctrl);
    check(scene.gravity()==0,"zero gravity");
    check(!scene.ui(Pointer::Down,targets[0],ctrl),"stage input must reach simulation");
    click(in,targets[0]);
    click(in,{1000,200});
    click(in,{1400,300});
    scene.update(timeStep,in);
    check(scene.shots()==2 && scene.probes().size()==2,"quick clicks or panel routing");
    for(int i=0;i<120;++i) scene.update(timeStep,in);
    check(scene.hits()==1 && scene.shots()==2,"phantom shot");
    scene.reset();
    check(scene.hits()==0 && scene.shots()==0 && scene.probes().empty(),"reset");
    check(scene.gravity()==0,"preserve experiment settings");
    click(in,center);
    for(int i=0;i<60;++i) scene.update(timeStep,in);
    check(scene.probes().empty() && !scene.hits(),"event horizon must absorb");
    scene.ui(Pointer::Down,{1240,600},ctrl);
    check(ctrl.frameLimit==30,"render cap");
    sweep::SweepScene comparison;
    lab::Laboratory lab(scene,comparison);
    lab.ui(Pointer::Down,{1160,40},ctrl);
    check(ctrl.paused && ctrl.singleStep,"step");
    scene.ui(Pointer::Down,{1380,760},ctrl);
    check(!ctrl.interpolate,"interpolation");
    scene.ui(Pointer::Down,{1280,820},ctrl);
    check(ctrl.hitch && !ctrl.paused,"hitch injection");
    lab.ui(Pointer::Down,{533,38},ctrl);
    check(&lab.active()==&comparison && ctrl.restart,"change scene");
    lab.reset();
    for(int i=0;i<120;++i) lab.update(timeStep,in);
    check(!comparison.sampledHit() && comparison.sweptHit(),"sweep must catch a missed sample");
    check(std::abs(comparison.contact()-624)<.001f,"first contact must include both radii");
    click(in,{600,340});
    for(int i=0;i<120;++i) lab.update(timeStep,in);
    check(comparison.sampledHit() && comparison.sweptHit(),"aligned target must hit in both lanes");
    lab.ui(Pointer::Down,{402,41},ctrl);
    check(&lab.active()==&scene,"switch back");
    std::puts("Two independent scenes passed. Sweep contact x=624, sampled target skipped.");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"Orbit: %s\n",e.what());
    return 1;
}
