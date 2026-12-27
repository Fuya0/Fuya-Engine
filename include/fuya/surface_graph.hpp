#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace fuya::studio {
// Node zero is the unique sink. Other indices are also pin IDs, with zero
// meaning "use the socket default". Graph indices are local to one scene.
enum class SurfaceOp : unsigned { Output, Color, Value, Veins, Bricks, Rings, Noise,
                                  Mix, Multiply, Add, Invert, Contrast, Count };
using SurfaceRGB=std::array<float,3>;
struct SurfaceNode {
    SurfaceOp op{};
    float x{},y{};
    std::array<unsigned,5> links{};
    SurfaceRGB rgb{.4f,.72f,.91f};
    float value{.5f};
    int frequency{2};
    bool operator==(const SurfaceNode&) const=default;
};
struct SurfaceGraph {
    std::vector<SurfaceNode> nodes;
    float depth{.5f},rough{.44f},metal{.27f},repeat{1};
    int resolution{256};
    bool operator==(const SurfaceGraph&) const=default;
};
constexpr unsigned surfaceLimit=32, surfaceNodeLimit=48;
inline int surfaceInputs(SurfaceOp op){
    using O=SurfaceOp;
    switch(op){
        case O::Output:return 5;
        case O::Mix:return 3;
        case O::Multiply:case O::Add:return 2;
        case O::Invert:case O::Contrast:return 1;
        default:return 0;
    }
}

inline SurfaceGraph surfacePreset(int index){
    using O=SurfaceOp;
    SurfaceGraph g;
    g.nodes={{O::Output,495,43,{4,3,5,0,0}},
             {O::Color,0,0},{O::Color,0,85},{O::Veins,0,170},
             {O::Mix,239,30,{1,2,3}},{O::Invert,239,182,{3}}};
    auto& a=g.nodes[1];auto& b=g.nodes[2];auto& mask=g.nodes[3];
    if(index==1){
        a.rgb={.12f,.21f,.22f};b.rgb={.55f,.84f,.79f};
        mask.op=O::Bricks;mask.value=.18f;
        g.nodes[0].links[2]=0;g.nodes[5].op=O::Noise;g.nodes[5].links={};g.nodes[5].frequency=6;
        g.nodes[0].links[4]=5;g.depth=.7f;g.rough=.35f;g.metal=.08f;g.repeat=2;
    }else if(index==2){
        a.rgb={.28f,.1f,.05f};b.rgb={.95f,.65f,.33f};
        mask.op=O::Rings;mask.frequency=4;mask.value=.62f;
        g.depth=.24f;g.metal=.04f;g.repeat=2;
    }else{
        a.rgb={.08f,.24f,.29f};b.rgb={1,.81f,.38f};
        mask.frequency=1;mask.value=.31f;
        g.depth=.36f;g.metal=.68f;
    }
    return g;
}

namespace surface_detail {
inline bool layout(const SurfaceGraph& g,std::vector<unsigned>& order){
    const auto& nodes=g.nodes;
    if(nodes.empty()||nodes.size()>surfaceNodeLimit)return false;
    auto unit=[](float v){return v>=0&&v<=1;};
    if(!unit(g.depth)||!unit(g.rough)||!unit(g.metal)||!(g.repeat>=.1f&&g.repeat<=16)||
       (g.resolution!=128&&g.resolution!=256&&g.resolution!=512))return false;
    std::array<int,surfaceNodeLimit> marks{};
    auto visit=[&](auto&& self,unsigned i)->bool{
        if(i>=nodes.size())return false;
        if(marks[i])return marks[i]==2;
        marks[i]=1;
        const auto& n=nodes[i];
        if((i==0)!=(n.op==SurfaceOp::Output)||n.op>=SurfaceOp::Count||
           !(std::abs(n.x)<=8192&&std::abs(n.y)<=8192)||!unit(n.value)||
           !std::all_of(n.rgb.begin(),n.rgb.end(),unit)||n.frequency<1||n.frequency>32)return false;
        for(int k=0;k<5;++k)if(n.links[k]&&(k>=surfaceInputs(n.op)||!self(self,n.links[k])))return false;
        marks[i]=2;
        order.push_back(i);
        return true;
    };
    if(!visit(visit,0))return false;
    // Inactive branches may later be reconnected. Validate those too, but
    // omit them from the per-texel instruction list.
    const auto active=order.size();
    for(unsigned i=1;i<nodes.size();++i)if(!visit(visit,i))return false;
    order.resize(active-1);
    return true;
}
inline float noise(float x,float y,int period){
    const int ix=int(std::floor(x)),iy=int(std::floor(y));
    auto hash=[&](int a,int b){
        const unsigned h=unsigned((a%period+period)%period)*0x27d4eb2du+unsigned((b%period+period)%period)*0x165667b1u;
        const unsigned t=(h^(h>>16))*0x85ebca6bu;
        return float((t^(t>>15))&65535)/65535;
    };
    auto ease=[](float f){return f*f*(3-2*f);};
    const float u=ease(x-ix),v=ease(y-iy);
    return (1-v)*((1-u)*hash(ix,iy)+u*hash(ix+1,iy))+v*((1-u)*hash(ix,iy+1)+u*hash(ix+1,iy+1));
}
} // namespace surface_detail

inline bool validSurface(const SurfaceGraph& g){
    std::vector<unsigned> order;
    return surface_detail::layout(g,order);
}
inline bool validSurfaces(const std::vector<SurfaceGraph>& graphs){
    return graphs.size()<=surfaceLimit&&std::all_of(graphs.begin(),graphs.end(),validSurface);
}
inline bool linkSurface(SurfaceGraph& g,unsigned source,unsigned target,int socket){
    if(target>=g.nodes.size()||socket<0||socket>=surfaceInputs(g.nodes[target].op))return false;
    auto& link=g.nodes[target].links[socket];
    unsigned old=link;link=source;
    if(validSurface(g))return true;
    link=old;
    return false;
}
inline void eraseSurfaceNode(SurfaceGraph& g,unsigned id){
    if(!id||id>=g.nodes.size())return;
    g.nodes.erase(g.nodes.begin()+id);
    for(auto& node:g.nodes)for(auto& link:node.links){
        if(link==id)link=0;
        else if(link>id)--link;
    }
}

template<class Writer>
inline void writeSurfaces(Writer& out,const std::vector<SurfaceGraph>& graphs){
    out.word(unsigned(graphs.size()));
    for(const auto& g:graphs){
        out.real(g.depth);out.real(g.rough);out.real(g.metal);out.real(g.repeat);
        out.word(g.resolution);out.word(unsigned(g.nodes.size()));
        for(const auto& n:g.nodes){
            out.word(unsigned(n.op));out.real(n.x);out.real(n.y);
            for(auto id:n.links)out.word(id);
            for(auto v:n.rgb)out.real(v);
            out.real(n.value);out.word(n.frequency);
        }
    }
}
template<class Reader>
inline void readSurfaces(Reader& in,std::vector<SurfaceGraph>& graphs){
    graphs.resize(in.count(surfaceLimit));
    for(auto& g:graphs){
        g.depth=in.real();g.rough=in.real();g.metal=in.real();g.repeat=in.real();
        g.resolution=in.integer();g.nodes.resize(in.count(surfaceNodeLimit));
        for(auto& n:g.nodes){
            n.op=SurfaceOp(in.count(unsigned(SurfaceOp::Count)-1));n.x=in.real();n.y=in.real();
            for(auto& id:n.links)id=in.count(surfaceNodeLimit-1);
            for(auto& v:n.rgb)v=in.real();
            n.value=in.real();n.frequency=in.integer();
        }
    }
    if(!validSurfaces(graphs))throw std::runtime_error("材质节点图无效");
}
} // namespace fuya::studio
