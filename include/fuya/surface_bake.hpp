#pragma once
#include "fuya/surface_graph.hpp"

namespace fuya::studio {
struct SurfacePixel {
    SurfaceRGB base;
    float height,rough,metal,ao;
};

// Nodes output RGB. Scalar pins use luminance, scalar sources broadcast to
// all lanes. Evaluation is linear in the active DAG, including shared branches.
class SurfaceProgram {
    SurfaceGraph graph;
    std::vector<unsigned> order;
public:
    explicit SurfaceProgram(const SurfaceGraph& source):graph(source){
        if(!surface_detail::layout(graph,order))throw std::runtime_error("材质节点连接无效");
    }
    SurfacePixel sample(float u,float v)const{
        using O=SurfaceOp;
        auto unit=[](float x){return std::clamp(x,0.f,1.f);};
        auto luma=[](const SurfaceRGB& c){return .2126f*c[0]+.7152f*c[1]+.0722f*c[2];};
        std::array<SurfaceRGB,surfaceNodeLimit> stack;
        for(unsigned i:order){
            const auto& n=graph.nodes[i];
            const float a=n.value;
            const float x=u*n.frequency,y=v*n.frequency;
            constexpr float tau=6.28318530718f;
            auto read=[&](int socket,float d){
                return n.links[socket]?stack[n.links[socket]]:SurfaceRGB{d,d,d};
            };
            float value{};
            switch(n.op){
            case O::Color:stack[i]=n.rgb;continue;
            case O::Value:value=a;break;
            case O::Veins:{
                float warp=.22f*std::sin(tau*(2*x+y))+.12f*std::cos(tau*(x-3*y));
                float line=std::abs(std::sin(tau*(x+warp))+.65f*std::cos(tau*(y+warp)));
                value=.15f*surface_detail::noise(x*8,y*8,n.frequency*8)+.85f*unit(1-line/(.035f+.55f*a));
                break;
            }
            case O::Bricks:{
                const float bx=x+.5f*std::floor(y*2);
                const float grout=std::min(std::abs(std::sin(tau*.5f*bx)),std::abs(std::sin(tau*y)));
                value=unit(grout/(.025f+.60f*a))*(.8f+.2f*surface_detail::noise(7*x,7*y,n.frequency*7));
                break;
            }
            case O::Rings:{
                const float band=std::sin(tau*x+a*(std::sin(tau*v)+.3f*std::cos(tau*(2*v+3*x))));
                value=.5f+.30f*band+.15f*std::sin(12*band+tau*x)+.05f*std::cos(tau*(6*x+2*y));
                break;
            }
            case O::Noise:{
                float fine=surface_detail::noise(3*x,3*y,3*n.frequency);
                value=surface_detail::noise(x,y,n.frequency)*(1-a)+a*fine;
                break;
            }
            default:{
                auto p=read(0,.25f),q=read(1,a);
                float t=luma(read(2,a));
                for(int k=0;k<3;++k){
                    float b=p[k];
                    if(n.op==O::Mix)b+=t*(q[k]-b);
                    if(n.op==O::Multiply)b*=q[k];
                    if(n.op==O::Add)b+=q[k];
                    if(n.op==O::Invert)b=1-b;
                    if(n.op==O::Contrast)b=(b-.5f)*(.25f+7.75f*a)+.5f;
                    stack[i][k]=unit(b);
                }
                continue;
            }}
            stack[i].fill(unit(value));
        }
        const auto& root=graph.nodes.front();
        auto scalar=[&](int socket,float d){return root.links[socket]?unit(luma(stack[root.links[socket]])):d;};
        float h=scalar(1,.5f);
        return {root.links[0]?stack[root.links[0]]:root.rgb,h,std::max(.045f,scalar(2,graph.rough)),
                scalar(3,graph.metal),scalar(4,1-graph.depth*(1-h)*.47f)};
    }

    // Differentiate height with wrapped samples. Reuse the same discrete
    // kernel for the editor preview and the full-resolution PNG bake.
    template<class Emit> void raster(int n,Emit emit)const{
        if(n<2||n>512)throw std::runtime_error("无效的材质分辨率");
        std::vector<SurfacePixel> grid;
        grid.reserve(size_t(n*n));
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)grid.push_back(sample((x+.5f)/n,(y+.5f)/n));
        auto height=[&](int x,int y){return grid[(y+n)%n*n+(x+n)%n].height;};
        for(int y=0;y<n;++y)for(int x=0;x<n;++x){
            const float k=graph.depth*n/64;
            float dx=(height(x-1,y)-height(x+1,y))*k;
            float dy=(height(x,y+1)-height(x,y-1))*k;
            float b=.5f/std::sqrt(1+dx*dx+dy*dy);
            const auto& s=grid[y*n+x];
            emit(x,y,s.base,SurfaceRGB{.5f+dx*b,.5f+dy*b,.5f+b},SurfaceRGB{s.ao,s.rough,s.metal});
        }
    }
};
} // namespace fuya::studio
