#pragma once
#include <bit>
#include <initializer_list>
#include <cmath>
#include <cstdint>

namespace fuya::studio {
// World coordinates (metres, Y up). Store the survey anchor separately from
// the terrain's moving origin. Never cast the absolute value to a GPU float.
struct WorldPoint {
    double x{},y{},z{};
    bool operator==(const WorldPoint&)const=default;
};
struct Coordinates {
    bool enabled{};
    WorldPoint anchor;
    int threshold{256};
    bool operator==(const Coordinates&)const=default;
    bool valid()const{
        return std::abs(anchor.x)<=1e11&&std::abs(anchor.y)<=1e11&&std::abs(anchor.z)<=1e11&&
               threshold>=128&&threshold<=4096&&threshold%128==0;
    }
    // Hysteresis: after a shift the centre lies within 64 m of zero.
    double movement(float value)const{
        return enabled&&std::abs(value)>=threshold?128.*std::round(double(value)/128.):0.;
    }
};
template<class Writer> void writeCoordinates(Writer& out,const Coordinates& c){
    out.word(c.enabled);out.word(c.threshold);
    for(double value:{c.anchor.x,c.anchor.y,c.anchor.z}){
        auto bits=std::bit_cast<std::uint64_t>(value);
        out.word(unsigned(bits));out.word(unsigned(bits>>32));
    }
}
template<class Reader> void readCoordinates(Reader& in,Coordinates& c){
    c.enabled=in.flag();c.threshold=in.integer();
    for(double* p:{&c.anchor.x,&c.anchor.y,&c.anchor.z}){
        auto low=in.word();auto high=in.word();
        *p=std::bit_cast<double>(std::uint64_t(low)|(std::uint64_t(high)<<32));
    }
}
} // namespace fuya::studio
