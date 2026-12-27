#pragma once
#include "fuya/project.hpp"
#include "fuya/surface_bake.hpp"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace studio {
using namespace fuya::studio;

// WIC encodes in memory. The regular project save path writes new images
// transactionally and includes them in both reimport and single-EXE builds.
inline std::string pngTile(IWICImagingFactory& factory,std::vector<BYTE>& pixels,UINT n){
    using Microsoft::WRL::ComPtr;
    auto check=[](HRESULT hr){if(FAILED(hr))throw std::runtime_error("PNG encoder failed");};
    ComPtr<IWICStream> stream;
    check(factory.CreateStream(&stream));
    std::string out(4u*n*n+16384,0);
    check(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(out.data()),DWORD(out.size())));
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory.CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame,nullptr));check(frame->Initialize(nullptr));
    check(frame->SetSize(n,n));
    WICPixelFormatGUID format=GUID_WICPixelFormat24bppBGR;
    check(frame->SetPixelFormat(&format));
    if(format!=GUID_WICPixelFormat24bppBGR)throw std::runtime_error("Unsupported PNG format");
    check(frame->WritePixels(n,3*n,UINT(pixels.size()),pixels.data()));
    check(frame->Commit());check(encoder->Commit());
    ULARGE_INTEGER pos{};
    check(stream->Seek({},STREAM_SEEK_CUR,&pos));
    frame.Reset();encoder.Reset();stream.Reset();
    if(!pos.QuadPart||pos.QuadPart>out.size())throw std::runtime_error("Invalid PNG size");
    out.resize(size_t(pos.QuadPart));
    return out;
}

inline std::vector<Asset> bakeSurface(const SurfaceGraph& graph,const std::string& id){
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        throw std::runtime_error("WIC unavailable");
    const int n=graph.resolution;
    SurfaceProgram program(graph);
    const int count=graph.nodes.front().links[5]?4:3;
    std::array<std::vector<BYTE>,4> buffers;
    for(auto& pixels:buffers)pixels.reserve(size_t(n*n*3));
    program.raster(n,[&](int,int,SurfaceRGB color,SurfaceRGB normal,SurfaceRGB orm,SurfaceRGB emissive){
        const SurfaceRGB maps[]{color,normal,orm,emissive};
        for(int i=0;i<count;++i)for(int k=2;k>=0;--k)
            buffers[i].push_back(BYTE(std::clamp(maps[i][k]*255+.5f,0.f,255.f)));
    });
    std::vector<Asset> result(count);
    const char* suffix[]{"-base.png","-normal.png","-orm.png","-emission.png"};
    for(int i=0;i<count;++i)result[i]={id+suffix[i],Kind::Image,pngTile(*factory.Get(),buffers[i],UINT(n))};
    return result;
}

inline void bindSurface(Object3D& target,const SurfaceGraph& graph,const std::vector<Asset>& maps){
    target.liveSurface=0;target.authoredMaterial=false;target.color=0xffffff;
    target.metallic=1;target.roughness=1;target.uvScale=graph.repeat;
    target.albedoMap=maps[0].name;target.normalMap=maps[1].name;
    target.metalRoughMap=target.aoMap=maps[2].name;
    if(maps.size()>3){target.emissiveMap=maps[3].name;target.glow=graph.emission;}
}

// Called only while constructing a fresh example. The editor bakes to new,
// non-overlapping filenames and never rewrites the user's existing assets.
inline void seedSurface(Project& p,Object3D& target,int index=0){
    const auto& graph=p.space.surfaces.at(index);
    const auto id="surface-"+std::to_string(index+1);
    for(size_t i=0;i+2<p.assets.size();++i)if(p.assets[i].name==id+"-base.png"){
        target.liveSurface=0;target.authoredMaterial=false;target.color=0xffffff;
        target.metallic=1;target.roughness=1;target.uvScale=graph.repeat;
        target.albedoMap=p.assets[i].name;target.normalMap=p.assets[i+1].name;
        target.metalRoughMap=target.aoMap=p.assets[i+2].name;
        if(graph.nodes[0].links[5]){target.emissiveMap=p.assets.at(i+3).name;target.glow=graph.emission;}
        return;
    }
    auto maps=bakeSurface(graph,id);
    bindSurface(target,graph,maps);
    for(auto& map:maps)p.assets.push_back(std::move(map));
}
} // namespace studio
