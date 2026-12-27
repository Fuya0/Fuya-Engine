#include "fuya/surface_bake.hpp"
#include <bit>
#include <iostream>
#include <limits>
#include <source_location>
#include <string>
using namespace fuya::studio;

namespace {
struct Packet {
    std::vector<unsigned> data;
    size_t cursor{};
    void word(unsigned x){data.push_back(x);}
    void blob(const std::string& s){word(unsigned(s.size()));for(unsigned char c:s)word(c);}
    std::string blob(unsigned limit){std::string s(count(limit),' ');for(auto& c:s)c=char(count(255));return s;}
    void real(float x){word(std::bit_cast<unsigned>(x));}
    unsigned count(unsigned max){
        unsigned x=data.at(cursor++);
        if(x>max)throw std::runtime_error("limit");
        return x;
    }
    int integer(){return int(count(0x7fffffff));}
    float real(){return std::bit_cast<float>(data.at(cursor++));}
};
void check(bool ok,const std::source_location& location=std::source_location::current()){
    if(!ok)throw std::runtime_error("surface graph invariant failed on line "+std::to_string(location.line()));
}
}
int main()try{
    std::vector<SurfaceGraph> graphs;
    for(int i=0;i<3;++i){
        auto& g=graphs.emplace_back(surfacePreset(i));check(validSurface(g));
        SurfaceProgram program(g);
        float low=1,high=0;
        for(int k=0;k<20;++k){
            const float t=float(k)/20;
            auto a=program.sample(t,0),b=program.sample(t,1);
            check(std::abs(a.height-b.height)<.0001f);
            check(std::abs(program.sample(0,t).height-program.sample(1,t).height)<.0001f);
        }
        int count{};
        program.raster(128,[&](int,int,SurfaceRGB c,SurfaceRGB n,SurfaceRGB orm){
            for(auto rgb:{c,n,orm})for(float v:rgb)check(v>=0&&v<=1);
            const float x=n[0]*2-1,y=n[1]*2-1,z=n[2]*2-1;
            check(std::abs(x*x+y*y+z*z-1)<.0001f);
            low=std::min(low,c[0]);high=std::max(high,c[0]);
            ++count;
        });
        check(count==128*128&&high-low>.18f);
    }
    // Format 10 contained five input pins per node and no emission factor.
    Packet legacy;
    legacy.word(unsigned(graphs.size()));
    for(const auto& old:graphs){
        legacy.real(old.depth);legacy.real(old.rough);legacy.real(old.metal);legacy.real(old.repeat);
        legacy.word(old.resolution);legacy.word(unsigned(old.nodes.size()));
        for(const auto& n:old.nodes){
            legacy.word(unsigned(n.op));legacy.real(n.x);legacy.real(n.y);
            for(int i=0;i<5;++i)legacy.word(n.links[i]);
            for(auto v:n.rgb)legacy.real(v);
            legacy.real(n.value);legacy.word(n.frequency);
        }
    }
    std::vector<SurfaceGraph> migrated;
    readSurfaces(legacy,migrated,10);
    check(migrated.size()==graphs.size()&&legacy.cursor==legacy.data.size());
    check(migrated[0].name=="材质 01"&&migrated[2].name=="材质 03");
    for(unsigned i=0;i<migrated.size();++i){
        migrated[i].name=graphs[i].name;
        check(migrated[i]==graphs[i]);
    }
    for(int i=3;i<=4;++i){
        auto& live=graphs.emplace_back(surfacePreset(i));check(validSurface(live));
        auto program=compileSurface(live);
        check(program.extra[2]==7&&program.extra[1]&&program.fallback[3]>1);
        for(unsigned pc=0;pc<program.extra[2];++pc){
            const auto& ins=program.instructions[pc];
            check((ins[0]&255)<unsigned(SurfaceOp::Count)&&ins[1]<=pc&&ins[2]<=pc&&ins[3]<=pc);
        }
        SurfaceProgram cpu(live);
        const auto a=cpu.sample(.161f,.591f,0),b=cpu.sample(.161f,.591f,1.5f);
        check(a.base!=b.base&&a.emissive!=b.emissive);
        const auto shifted=cpu.evaluate(.161f,.591f,0,{1.4f,2.7f,-5},.2f);
        check((shifted.base==a.base)==(i==4));
        auto variant=live;
        variant.nodes[5].x+=10;variant.nodes.push_back({SurfaceOp::Rim});
        check(compileSurface(variant)==program); // layout and disconnected nodes are editor-only
        check(linkSurface(variant,8,0,5)&&compileSurface(variant)!=program);
        check(!linkSurface(variant,6,5,2)); // reject a cycle through the warp input
        check(linkSurface(variant,0,5,1));
        SurfaceProgram frozen(variant);
        check(frozen.sample(.26f,.73f,0).base==frozen.sample(.26f,.73f,11).base);
        variant.emission=8.1f;check(!validSurface(variant));
    }
    SurfaceGraph full;
    full.nodes.resize(surfaceNodeLimit);
    full.nodes[0].links[5]=surfaceNodeLimit-1;
    for(unsigned id=1;id<surfaceNodeLimit;++id){
        full.nodes[id].op=SurfaceOp::Invert;full.nodes[id].links[0]=id-1;
    }
    check(compileSurface(full).extra[2]==surfaceNodeLimit-1);
    graphs[3].name="水镜神殿 · 北门";
    auto invalid=graphs[4];invalid.name=std::string(97,'x');check(!validSurface(invalid));
    Packet pack;
    writeSurfaces(pack,graphs);
    std::vector<SurfaceGraph> read;
    readSurfaces(pack,read);check(read==graphs&&pack.cursor==pack.data.size());
    SurfaceGraph g=graphs[0];
    check(!linkSurface(g,4,4,0)&&g==graphs[0]);
    check(linkSurface(g,5,4,2));
    check(!linkSurface(g,4,5,0)&&g.nodes[5].links[0]==3);
    check(!linkSurface(g,99,4,2)&&!linkSurface(g,1,3,0));
    check(linkSurface(g,1,0,0));
    check(SurfaceProgram(g).sample(.2f,.6f).base==g.nodes[1].rgb);
    eraseSurfaceNode(g,2);
    check(g.nodes[3].links[1]==0&&g.nodes[3].links[2]==4&&validSurface(g));
    g.nodes[3].links[0]=3;check(!validSurface(g)); // cycle outside active branch
    g=graphs[0];g.nodes[0].x=std::numeric_limits<float>::quiet_NaN();check(!validSurface(g));
    g=graphs[1];g.resolution=1024;check(!validSurface(g));
    g=graphs[2];g.nodes.resize(surfaceNodeLimit+1);check(!validSurface(g));
    pack.data[0]=surfaceLimit+1;pack.cursor=0;
    bool rejected=false;
    try{readSurfaces(pack,read);}catch(const std::runtime_error&){rejected=true;}
    check(rejected);
    std::cout<<"Surface graph v10 migration, GPU packet, time, coordinates, bake, links and bounds passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
