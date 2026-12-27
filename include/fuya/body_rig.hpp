#pragma once
#include <array>
#include <string>
namespace fuya::studio {
// Character-local goal coordinates. The origin is the object's centre and one
// unit equals its height, so presets survive resizing and glTF normalization.
struct RigGoal {
    float x{},y{},z{},weight{};
    bool operator==(const RigGoal&) const=default;
};
using JointMap=std::array<int,15>;
inline constexpr JointMap inferJoints{-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
struct BodyRig {
    bool enabled{};
    int state{}; // 0..7 match Motion3D. Action overrides never leak into other states.
    float strength{1},reach{.35f},mix{1};
    std::array<RigGoal,5> goals{{
        {.05f,.30f,.76f,0}, // look target
        {-.19f,-.04f,.16f,0},{.19f,-.04f,.16f,0}, // wrists
        {-.07f,-.418f,.01f,0},{.07f,-.418f,.01f,0} // ankles
    }};
    std::string source,clip;
    // Hips, spine, head, L/R arm-elbow-hand, L/R thigh-knee-ankle
    JointMap targetMap{inferJoints},sourceMap{inferJoints};
    bool operator==(const BodyRig&) const=default;
};
inline bool validBodyRig(const BodyRig& r){
    auto weight=[](float v){return v>=0&&v<=1;};
    if(unsigned(r.state)>7||!weight(r.strength)||!weight(r.reach)||!weight(r.mix)||
       r.source.size()>1024||r.clip.size()>1024)return false;
    for(auto& t:r.goals)if(!weight(t.weight)||!(t.x>=-2&&t.x<=2&&t.y>=-2&&t.y<=2&&t.z>=-2&&t.z<=2))return false;
    for(auto* map:{&r.targetMap,&r.sourceMap})for(auto i:*map)if(i < -1||i>=2048)return false;
    return true;
}
template<class Writer>
void writeBodyRig(Writer& out,const BodyRig& r){
    bool custom=r!=BodyRig{};
    out.word(custom);if(!custom)return;
    out.word(r.enabled);out.word(r.state);out.real(r.strength);out.real(r.reach);out.real(r.mix);
    for(auto& g:r.goals){out.real(g.x);out.real(g.y);out.real(g.z);out.real(g.weight);}
    out.blob(r.source);out.blob(r.clip);
    for(auto* map:{&r.targetMap,&r.sourceMap})for(int i:*map)out.word(i+1);
}
template<class Reader>
void readBodyRig(Reader& in,BodyRig& r){
    r={};if(!in.flag())return;
    r.enabled=in.flag();r.state=int(in.count(7));r.strength=in.real();r.reach=in.real();r.mix=in.real();
    for(auto& g:r.goals){g.x=in.real();g.y=in.real();g.z=in.real();g.weight=in.real();}
    r.source=in.blob(1024);r.clip=in.blob(1024);
    for(auto* map:{&r.targetMap,&r.sourceMap})for(auto& i:*map)i=int(in.count(2048))-1;
}
inline void applyBodyPreset(BodyRig& r){
    r={};r.enabled=true;r.source="mentor.glb";r.clip="Watch";r.mix=.82f;
    r.goals[0]={.24f,.29f,.87f,.43f};
    r.goals[1]={-.21f,-.016f,.15f,.28f};
    r.goals[2]={.21f,-.058f,.08f,.14f};
}
} // namespace fuya::studio
