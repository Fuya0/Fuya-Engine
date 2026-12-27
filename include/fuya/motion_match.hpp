#pragma once
#include <array>
#include <memory>
namespace fuya::studio {
// Authored locomotion profile. Idle, Run and Sprint use the state machine's
// regular clip mappings. Optional clips are indices into this actor's GLB.
struct MotionMatcher {
    bool enabled{};
    float trajectory{1.f},pose{1.f},velocity{1.f},continuity{.17f};
    float transition{.12f},cadence{12.f},walkSpeed{.38f};
    std::array<int,3> extra{-1,-1,-1}; // walk, bank left, bank right. -1 auto, -2 disabled
    bool operator==(const MotionMatcher&) const=default;
};
inline bool validMatcher(const MotionMatcher& m){
    for(float w:{m.trajectory,m.pose,m.velocity,m.continuity})if(!(w>=0&&w<=4))return false;
    for(int i:m.extra)if(i< -2||i>=2048)return false;
    return m.transition>=.02f&&m.transition<=.5f&&m.cadence>=3&&m.cadence<=30&&
           m.walkSpeed>=.1f&&m.walkSpeed<=.9f;
}
template<class Writer>
void writeMatcher(Writer& out,const MotionMatcher& m){
    bool custom=m!=MotionMatcher{};
    out.word(custom);if(!custom)return;
    out.word(m.enabled);
    for(float w:{m.trajectory,m.pose,m.velocity,m.continuity,m.transition,m.cadence,m.walkSpeed})out.real(w);
    for(int i:m.extra)out.word(i+2);
}
template<class Reader>
void readMatcher(Reader& in,MotionMatcher& m){
    m={};if(!in.flag())return;
    m.enabled=in.flag();
    m.trajectory=in.real();m.pose=in.real();m.velocity=in.real();m.continuity=in.real();
    m.transition=in.real();m.cadence=in.real();m.walkSpeed=in.real();
    for(int& i:m.extra)i=int(in.count(2049))-2;
}
struct MotionBank;
struct MotionPlayback {
    // A bank is immutable. Search and transition state belong to one actor.
    std::shared_ptr<const MotionBank> bank;
    float vx{},vz{},yaw{},turn{},speed{},baseSpeed{1},queryClock{},rate{1};
    int current{-1};
    unsigned searches{},switches{};
    std::array<float,6> costs{};
    std::array<int,6> winners{};
};
} // namespace fuya::studio
