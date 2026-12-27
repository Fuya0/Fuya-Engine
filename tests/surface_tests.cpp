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
    std::cout<<"Surface graph presets, periodic texture bake, serialization, links and bounds passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
