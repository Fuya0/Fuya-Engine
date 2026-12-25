#include "orbit.hpp"
#include <algorithm>
#include <cmath>

namespace orbit {
using namespace fuya;

void Particle::move(float dt, float gravity) {
    // Softened inverse-square force. Semi-implicit Euler with a fixed step.
    const Vec2 delta=center-pos;
    const float r2=delta.x*delta.x+delta.y*delta.y+2500.f;
    velocity+=delta*((22000000.f*gravity*dt)/(r2*std::sqrt(r2)));
    prev=pos;
    pos+=velocity*dt;
    age+=dt;
}

void OrbitScene::reset() {
    const float strength=gravity_;
    *this=OrbitScene{};
    gravity_=strength;
}

void OrbitScene::update(float dt, Input& input) {
    lastDt_=dt;
    seconds_+=dt;
    lastShip_=ship_;
    const Vec2 axis{float(input.held(Key::Right))-float(input.held(Key::Left)),
                    float(input.held(Key::Down))-float(input.held(Key::Up))};
    ship_+=axis*(285.f*dt/std::max(1.f,length(axis)));
    ship_.x=std::clamp(ship_.x,field.x+35,field.x+field.w-35);
    ship_.y=std::clamp(ship_.y,field.y+64,field.y+field.h-36);
    const Vec2 separation=ship_-center;
    if (length(separation)<horizon+35)
        ship_=center+separation*((horizon+35)/std::max(.01f,length(separation)));

    for (float& remaining:cooldown_) remaining=std::max(0.f,remaining-dt);
    flash_=std::max(0.f,flash_-dt);
    for (auto& b:bursts_) b.age+=dt;
    std::erase_if(bursts_,[](const Burst& b){return b.age>=.56f;});
    for (const Edge& e:input.consume()) {
        if (!e.down || e.key!=Key::Primary || !field.contains(e.pos)) continue;
        const Vec2 aim=e.pos-ship_;
        if (length(aim)<1.f || probes_.size()>=512) continue;
        forward_=aim/length(aim);
        const Vec2 muzzle=ship_+forward_*22;
        probes_.push_back({muzzle,muzzle,forward_*900});
        ++fired_;
        flash_=.085f;
    }

    // Resolve the earliest contact, even if a probe crosses an entire gate in one tick.
    for (auto& probe:probes_) {
        probe.move(dt,gravity_);
        float first=2;
        int target=-1;
        if (auto t=sweepCircle(probe.prev,probe.pos,center,horizon)) first=*t;
        for (int i=0;i<int(targets.size());++i) {
            if (cooldown_[i]>0) continue;
            const auto t=sweepCircle(probe.prev,probe.pos,targets[i],gate);
            if (t && *t<first) { first=*t; target=i; }
        }
        if (first>1) continue;
        if (target>=0) { ++hits_; cooldown_[target]=.85f; }
        bursts_.push_back({target>=0 ? targets[target] : lerp(probe.prev,probe.pos,first),0,target>=0});
        probe.age=10;
    }
    std::erase_if(probes_,[](const Particle& p){return p.age>=5.f || !field.contains(p.pos);});
}
} // namespace orbit
