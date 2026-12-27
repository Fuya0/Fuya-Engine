#pragma once
#include <string>

namespace fuya::studio {
// model = master root ID, part = stable ID within prototypes, instance =
// root object ID within the scene. Prototypes themselves have instance 0.
// The root carries placement yaw and scale. Translation is its position.
struct PrefabLink {
    int model{},part{},instance{};
    unsigned locks{};
    float yaw{},scale{1.f};
    std::string label;
    bool operator==(const PrefabLink&) const=default;
};
template<class Writer>
void writePrefabLink(Writer& out,const PrefabLink& p){
    out.word(p.model);
    if(!p.model)return;
    out.word(p.part);out.word(p.instance);out.word(p.locks);
    out.real(p.yaw);out.real(p.scale);out.blob(p.label);
}
template<class Reader>
void readPrefabLink(Reader& in,PrefabLink& p){
    p={};p.model=in.integer();
    if(!p.model)return;
    p.part=in.integer();p.instance=in.integer();p.locks=in.count(15);
    p.yaw=in.real();p.scale=in.real();p.label=in.blob(96);
}
}
