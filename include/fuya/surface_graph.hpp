#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace fuya::studio {
// Node zero is the unique sink. Other indices are also pin IDs, with zero
// meaning "use the socket default". Graph indices are local to one scene.
enum class SurfaceOp : unsigned { Output, Color, Value, Veins, Bricks, Rings, Noise,
                                  Mix, Multiply, Add, Invert, Contrast, Time, UV, World, Wave, Corona, Rim, Count };
using SurfaceRGB=std::array<float,3>;
struct SurfaceNode {
    SurfaceOp op{};
    float x{},y{};
    std::array<unsigned,6> links{};
    SurfaceRGB rgb{.4f,.72f,.91f};
    float value{.5f};
    int frequency{2};
    bool operator==(const SurfaceNode&) const=default;
};
struct SurfaceGraph {
    std::vector<SurfaceNode> nodes;
    float depth{.5f},rough{.44f},metal{.27f},repeat{1};
    int resolution{256};
    float emission{1};
    std::string name{"材质"};
    bool operator==(const SurfaceGraph&) const=default;
};
constexpr unsigned surfaceLimit=32, surfaceNodeLimit=48;
inline int surfaceInputs(SurfaceOp op){
    using O=SurfaceOp;
    switch(op){
        case O::Output:return 6;
        case O::Wave:case O::Corona:case O::Mix:return 3;
        case O::Multiply:case O::Add:return 2;
        case O::Invert:case O::Contrast:return 1;
        default:return 0;
    }
}

inline constexpr const char* surfaceNames[]{"星金岩脉","青瓷地砖","霜叶年轮","极光潮汐","熔金星核"};
inline SurfaceGraph surfacePreset(int index){
    using O=SurfaceOp;
    SurfaceGraph g;
    g.name=surfaceNames[(index>=0&&index<5)?index:0];
    if(index==3||index==4){
        const bool hot=index==4;
        g.nodes={{O::Output,741,104,{6,5,0,0,0,7}},
                 {O::Color,245,0},{O::Color,245,88},
                 {hot?O::UV:O::World,0,155},{O::Time,0,245},
                 {hot?O::Corona:O::Wave,245,179,{3,4}},
                 {O::Mix,491,26,{1,2,5}},{O::Multiply,491,201,{2,5}}};
        g.nodes[1].rgb=hot?SurfaceRGB{.28f,.026f,.07f}:SurfaceRGB{.022f,.094f,.32f};
        g.nodes[2].rgb=hot?SurfaceRGB{1,.64f,.112f}:SurfaceRGB{.08f,.964f,.87f};
        g.nodes[3].value=hot?.5f:.39f;
        g.nodes[4].value=hot?.46f:.29f;
        g.nodes[5].frequency=hot?4:2;
        g.nodes[5].value=hot?.52f:.69f;
        g.depth=hot?.37f:.21f;g.rough=hot?.36f:.18f;g.metal=hot?.58f:.27f;
        g.emission=hot?3.6f:2.75f;
        return g;
    }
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
    if(g.name.empty()||g.name.size()>96||g.name.find("##")!=std::string::npos||
       std::any_of(g.name.begin(),g.name.end(),[](unsigned char c){return c<32;}))return false;
    if(nodes.empty()||nodes.size()>surfaceNodeLimit)return false;
    auto unit=[](float v){return v>=0&&v<=1;};
    if(!(g.emission>=0&&g.emission<=8)||!unit(g.depth)||!unit(g.rough)||!unit(g.metal)||!(g.repeat>=.1f&&g.repeat<=16)||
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
        for(int k=0;k<6;++k)if(n.links[k]&&(k>=surfaceInputs(n.op)||!self(self,n.links[k])))return false;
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

// Compact active nodes to a straight-line pixel program. Register 0 is
// reserved for socket defaults. Operands always point to earlier results.
// The layout matches LiveMaterial in live_material.inl, without ABI padding.
struct LiveShader {
    using U=std::array<unsigned,4>;
    using F=std::array<float,4>;
    U channels{},extra{};
    F factors{},fallback{};
    std::array<U,surfaceNodeLimit> instructions{};
    std::array<F,surfaceNodeLimit> values{};
    bool operator==(const LiveShader&) const=default;
};
static_assert(sizeof(LiveShader)==1600&&int(SurfaceOp::Rim)==17);
inline LiveShader compileSurface(const SurfaceGraph& graph){
    std::vector<unsigned> order;
    if(!surface_detail::layout(graph,order))throw std::runtime_error("材质节点连接无效");
    LiveShader result;
    std::array<unsigned,surfaceNodeLimit> reg{};
    unsigned pc=0;
    for(auto id:order){
        const auto& n=graph.nodes[id];
        const auto& input=n.links;
        result.instructions[pc]={unsigned(n.op)|(unsigned(n.frequency)<<8),
                                 reg[input[0]],reg[input[1]],reg[input[2]]};
        result.values[pc]={n.rgb[0],n.rgb[1],n.rgb[2],n.value};
        reg[id]=++pc;
    }
    const auto& root=graph.nodes.front();
    for(int i=0;i<4;++i)result.channels[i]=reg[root.links[i]];
    result.extra={reg[root.links[4]],reg[root.links[5]],pc,0};
    result.factors={graph.depth,graph.rough,graph.metal,graph.repeat};
    result.fallback={root.rgb[0],root.rgb[1],root.rgb[2],graph.emission};
    return result;
}

template<class Writer>
inline void writeSurfaces(Writer& out,const std::vector<SurfaceGraph>& graphs){
    out.word(unsigned(graphs.size()));
    for(const auto& g:graphs){
        out.real(g.depth);out.real(g.rough);out.real(g.metal);out.real(g.repeat);
        out.word(g.resolution);out.real(g.emission);out.blob(g.name);out.word(unsigned(g.nodes.size()));
        for(const auto& n:g.nodes){
            out.word(unsigned(n.op));out.real(n.x);out.real(n.y);
            for(auto id:n.links)out.word(id);
            for(auto v:n.rgb)out.real(v);
            out.real(n.value);out.word(n.frequency);
        }
    }
}
template<class Reader>
inline void readSurfaces(Reader& in,std::vector<SurfaceGraph>& graphs,unsigned format=11){
    graphs.resize(in.count(surfaceLimit));
    unsigned serial=0;
    for(auto& g:graphs){
        ++serial;
        g.depth=in.real();g.rough=in.real();g.metal=in.real();g.repeat=in.real();
        g.resolution=in.integer();g.emission=format>=11?in.real():1.f;
        g.name=format>=11?std::string(in.blob(96)):std::string(serial<10?"材质 0":"材质 ")+std::to_string(serial);
        g.nodes.resize(in.count(surfaceNodeLimit));
        for(auto& n:g.nodes){
            n.op=SurfaceOp(in.count(format>=11?unsigned(SurfaceOp::Count)-1:unsigned(SurfaceOp::Contrast)));n.x=in.real();n.y=in.real();
            n.links={};
            for(int i=0;i<(format>=11?6:5);++i)n.links[i]=in.count(surfaceNodeLimit-1);
            for(auto& v:n.rgb)v=in.real();
            n.value=in.real();n.frequency=in.integer();
        }
    }
    if(!validSurfaces(graphs))throw std::runtime_error("材质节点图无效");
}
} // namespace fuya::studio
