#pragma once
#include <array>
namespace fuya::studio {
// Scene-node indices in glTF order. -1 requests the automatic mapping.
// Distances are expressed in world metres, angular limits in degrees.
struct FootRig {
    bool enabled{};
    float strength{1},step{.35f},pelvis{.18f},offset{.004f},tilt{42};
    std::array<int,6> joints{-1,-1,-1,-1,-1,-1}; // L thigh, knee, ankle, then R
    bool operator==(const FootRig&) const=default;
};
inline bool validFootRig(const FootRig& f){
    if(!(f.strength>=0&&f.strength<=1&&f.step>=.01f&&f.step<=2&&
         f.pelvis>=0&&f.pelvis<=1&&f.offset>=-.3f&&f.offset<=.3f&&f.tilt>=0&&f.tilt<=75))return false;
    for(int id:f.joints)if(id < -1||id>=2048)return false;
    return true;
}
template<class Writer>
void writeFootRig(Writer& out,const FootRig& f){
    // Sparse extension. A scene's static props pay only one tag.
    const bool custom=f!=FootRig{};
    out.word(custom);if(!custom)return;
    out.word(f.enabled);out.real(f.strength);out.real(f.step);
    out.real(f.pelvis);out.real(f.offset);out.real(f.tilt);
    for(int j:f.joints)out.word(j+1);
}
template<class Reader>
void readFootRig(Reader& in,FootRig& f){
    f={};if(!in.flag())return;
    f.enabled=in.flag();f.strength=in.real();f.step=in.real();
    f.pelvis=in.real();f.offset=in.real();f.tilt=in.real();
    for(int& j:f.joints)j=int(in.count(2048))-1;
}
} // namespace fuya::studio
