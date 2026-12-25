#pragma once
#include "fuya/runtime.hpp"
#include <cmath>

namespace lab::paint {
using namespace fuya;
using enum Align;
struct Box {
    float x, y, w, h;
    constexpr bool contains(Vec2 p) const {
        return p.x>=x && p.x<x+w && p.y>=y && p.y<y+h;
    }
};

constexpr Color rgb(unsigned n,float a=1) {
    return {float(n>>16&255)/255.f,float(n>>8&255)/255.f,float(n&255)/255.f,a};
}
constexpr Color mint=rgb(0x63efcd),white=rgb(0xf0f6ff),muted=rgb(0x9caec3);
constexpr Color border=rgb(0x283443),panel=rgb(0x131c28),gold=rgb(0xffc367);
constexpr float tau=6.283185307f;
inline void stroke(Canvas& c,Vec2 a,Vec2 b,Color color,float width=1) {
    c.line(a.x,a.y,b.x,b.y,color,width);
}
inline Vec2 unit(float angle) { return {std::cos(angle),std::sin(angle)}; }
inline void halo(Canvas& c,Vec2 p,float radius,Color color) {
    c.glow(p.x,p.y,radius,color);
}
inline void dot(Canvas& c,Vec2 p,float r,Color color) {
    c.circle(p.x,p.y,r,color);
}
inline void label(Canvas& c,std::wstring_view t,float x,float y,float w,float h,float size,
                  Color color=white,Align align=Left,bool bold=false) {
    c.text(t,x,y,w,h,size,color,align,bold);
}
} // namespace lab::paint
