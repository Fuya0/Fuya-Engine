#pragma once
#include "surface_tiles.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace studio {
struct ScanMaps {
    // Height / AO / roughness / metallic, all linear red channel.
    std::array<std::string,4> layers;
    UINT edge{1024};
    float millimetres{8},roughness{.65f},metallic{};
    bool repeat{true},invertGreen{},gloss{};
};
namespace scan {
using Microsoft::WRL::ComPtr;
inline void require(HRESULT hr){
    if(FAILED(hr))throw std::runtime_error("WIC cannot decode scan channel");
}
// Preserve 16-bit height samples through the derivative calculation. Read
// one row at a time to avoid a second full-resolution RGBA scratch buffer.
inline std::vector<unsigned short> decode(IWICImagingFactory& wic,const std::string& bytes,UINT n){
    if(bytes.empty()||bytes.size()>32*1024*1024||!n||n>4096)throw std::runtime_error("Invalid scan input");
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> pixels;
    require(wic.CreateStream(&stream));
    require(stream->InitializeFromMemory((BYTE*)bytes.data(),DWORD(bytes.size())));
    require(wic.CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder));
    require(decoder->GetFrame(0,&frame));
    UINT w{},h{};
    require(frame->GetSize(&w,&h));
    if(!w||!h||w>4096||h>4096)throw std::runtime_error("Scan channels require 1–4096 px per axis");
    WICPixelFormatGUID format{};
    require(frame->GetPixelFormat(&format));
    IWICBitmapSource* read=frame.Get();
    unsigned stride=format==GUID_WICPixelFormat16bppGray?1:
        format==GUID_WICPixelFormat48bppRGB?3:
        format==GUID_WICPixelFormat64bppRGBA?4:0;
    if(!stride){
        require(wic.CreateFormatConverter(&pixels));
        require(pixels->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        read=pixels.Get();
    }
    // WIC scalers are allowed to change their output pixel format. Resample
    // the extracted scalar explicitly, without gamma or alpha conversions.
    UINT pitch=w*(stride?stride*2:4);
    std::vector<unsigned short> input(w*h),row(pitch/2);
    auto* raw=reinterpret_cast<BYTE*>(row.data());
    for(UINT y=0;y<h;++y){
        WICRect part{0,INT(y),INT(w),1};
        require(read->CopyPixels(&part,pitch,pitch,raw));
        for(UINT x=0;x<w;++x)
            input[y*w+x]=stride?row[x*stride]:static_cast<unsigned short>(raw[x*4]*257u);
    }
    if(w==n&&h==n)return input;
    std::vector<unsigned short> result(n*n);
    for(UINT y=0;y<n;++y){
        float v=std::clamp((y+.5f)*h/n-.5f,0.f,float(h-1));
        UINT t=UINT(v),b=std::min(h-1,t+1);
        for(UINT x=0;x<n;++x){
            float u=std::clamp((x+.5f)*w/n-.5f,0.f,float(w-1));
            UINT l=UINT(u),r=std::min(w-1,l+1);
            float a=std::lerp(float(input[t*w+l]),float(input[t*w+r]),u-l);
            float d=std::lerp(float(input[b*w+l]),float(input[b*w+r]),u-l);
            result[y*n+x]=static_cast<unsigned short>(std::lerp(a,d,v-t)+.5f);
        }
    }
    return result;
}
inline BYTE unit(float v){return BYTE(std::clamp(v*255.f+.5f,0.f,255.f));}
inline std::array<std::string,2> bake(const ScanMaps& in){
    UINT n=in.edge;
    if(n<64||n>4096||!std::isfinite(in.millimetres)||!std::isfinite(in.roughness)||!std::isfinite(in.metallic))
        throw std::runtime_error("Invalid scan settings");
    ComPtr<IWICImagingFactory> factory;
    require(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    std::array<std::string,2> encoded;
    std::vector<BYTE> pixels(n*n*3);
    if(!in.layers[0].empty()){
        auto height=decode(*factory.Get(),in.layers[0],n);
        const float strength=in.millimetres*.001f*n/(65535.f*8.f);
        const int size=int(n);
        auto edge=[&](int i){return in.repeat?(i<0?size-1:i>=size?0:i):std::clamp(i,0,size-1);};
        for(int y=0;y<size;++y){
            auto* above=&height[edge(y-1)*size];auto* row=&height[y*size];auto* below=&height[edge(y+1)*size];
            for(int x=0;x<size;++x){
                int l=edge(x-1),r=edge(x+1);
                float dx=float(above[l]+2*row[l]+below[l]-above[r]-2*row[r]-below[r])*strength;
                float dy=float(below[l]+2*below[x]+below[r]-above[l]-2*above[x]-above[r])*strength;
                if(in.invertGreen)dy=-dy;
                float gain=.5f/std::sqrt(1+dx*dx+dy*dy);
                auto at=3*(y*size+x);
                pixels[at]=unit(.5f+gain);pixels[at+1]=unit(.5f+dy*gain);pixels[at+2]=unit(.5f+dx*gain);
            }
        }
        encoded[0]=pngTile(*factory.Get(),pixels,n);
    }
    const BYTE fallback[]{255,unit(in.roughness),unit(in.metallic)};
    for(unsigned k=0;k<3;++k){
        const auto& bytes=in.layers[k+1];
        std::vector<unsigned short> channel;
        if(!bytes.empty())channel=decode(*factory.Get(),bytes,n);
        for(UINT i=0;i<n*n;++i){
            BYTE value=channel.empty()?fallback[k]:BYTE((channel[i]+128u)/257u);
            if(!channel.empty()&&k==1&&in.gloss)value=BYTE(255-value);
            pixels[3*i+2-k]=value;
        }
    }
    encoded[1]=pngTile(*factory.Get(),pixels,n);
    for(auto& bytes:encoded)if(bytes.size()>32*1024*1024)
        throw std::runtime_error("单张 PNG 超过 32 MiB，请降低分辨率");
    return encoded;
}
}
}
