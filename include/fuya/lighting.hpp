#pragma once

namespace fuya::studio {
// All distances are metres. Fog density is an extinction coefficient in 1/km.
struct Lighting3D {
    bool enabled{},bounce{true},shafts{true},windField{true};
    int cascades{3},quality{1},samples{6};
    float reach{164},transition{.12f},indirect{1},occlusion{.8f};
    float extinction{5},baseHeight{6},falloff{24},scatter{.48f};
    float azimuth{28},gust{1},wavelength{25};
    bool operator==(const Lighting3D&) const=default;
};
inline Lighting3D lightingPreset(int level){
    Lighting3D l;l.enabled=true;
    if(level==0){l.cascades=2;l.quality=0;l.samples=4;l.reach=96;}
    if(level==2){l.quality=2;l.samples=12;l.reach=228;}
    return l;
}
inline bool validLighting(const Lighting3D& l){
    auto in=[](float v,float lo,float hi){return v>=lo&&v<=hi;};
    return l.cascades>=1&&l.cascades<=3&&l.quality>=0&&l.quality<=2&&l.samples>=2&&l.samples<=16&&
        in(l.reach,32,320)&&in(l.transition,.02f,.3f)&&in(l.indirect,0,3)&&in(l.occlusion,0,1)&&
        in(l.extinction,0,35)&&in(l.baseHeight,-100,200)&&in(l.falloff,2,120)&&in(l.scatter,0,.85f)&&
        in(l.azimuth,-180,180)&&in(l.gust,0,3)&&in(l.wavelength,4,120);
}
template<class Writer>
void writeLighting(Writer& out,const Lighting3D& l){
    out.word(l.enabled);out.word(l.bounce);out.word(l.shafts);out.word(l.windField);
    out.word(l.cascades);out.word(l.quality);out.word(l.samples);
    out.real(l.reach);out.real(l.transition);out.real(l.indirect);out.real(l.occlusion);
    out.real(l.extinction);out.real(l.baseHeight);out.real(l.falloff);out.real(l.scatter);
    out.real(l.azimuth);out.real(l.gust);out.real(l.wavelength);
}
template<class Reader>
void readLighting(Reader& in,Lighting3D& l){
    l.enabled=in.flag();l.bounce=in.flag();l.shafts=in.flag();l.windField=in.flag();
    l.cascades=in.integer();l.quality=in.integer();l.samples=in.integer();
    l.reach=in.real();l.transition=in.real();l.indirect=in.real();l.occlusion=in.real();
    l.extinction=in.real();l.baseHeight=in.real();l.falloff=in.real();l.scatter=in.real();
    l.azimuth=in.real();l.gust=in.real();l.wavelength=in.real();
}
} // namespace fuya::studio
