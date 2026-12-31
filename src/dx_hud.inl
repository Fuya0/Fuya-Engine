// Native 2D batch for full-size DX12 views. This pass does not acquire a
// wrapped texture. Keep submission order even for overlapping translucent UI.
// Only DirectWrite coverage is rasterized on the CPU, on cache misses.
class NativeHud {
    struct V4 { float x{}, y{}, z{}, w{}; };
    struct Item {
        V4 box, geometry, style, color, first, second;
    };
    static_assert(sizeof(Item)==96);
    static constexpr unsigned maxItems=4096, maskBudget=1u<<20;
    static constexpr auto program=R"(
struct Primitive {
    float4 box, geometry, style, color, first, second;
};
StructuredBuffer<Primitive> primitives : register(t0);
ByteAddressBuffer masks : register(t1);
cbuffer View : register(b0) { float2 pixelScale; };
struct Varying {
    float4 position : SV_POSITION;
    nointerpolation float4 geo : TEXCOORD0;
    nointerpolation float4 style : TEXCOORD1;
    nointerpolation float4 tint : TEXCOORD2;
    nointerpolation float4 first : TEXCOORD3;
    nointerpolation float4 second : TEXCOORD4;
};
Varying VS(uint vertex : SV_VertexID,uint index : SV_InstanceID){
    Primitive p=primitives[index];
    float2 pixel=lerp(p.box.xy,p.box.zw,float2(vertex&1u,vertex>>1u));
    Varying v;
    v.position=float4(pixel*pixelScale+float2(-1,1),0,1);
    v.geo=p.geometry; v.style=p.style; v.tint=p.color;
    v.first=p.first; v.second=p.second;
    return v;
}
float edgeDistance(float2 a,float2 b,float2 p){
    float2 e=b-a;
    return dot(float2(e.y,-e.x),p-a)*rsqrt(max(dot(e,e),1.e-10));
}
float4 PS(Varying v) : SV_TARGET {
    float2 p=v.position.xy;
    float2 d=p-v.geo.xy;
    float amount;
    uint kind=(uint)v.style.x;
    [branch] if(kind==5u){
        uint address=(uint)v.style.y+(uint)d.x+(uint)d.y*(uint)v.geo.z;
        uint packed=masks.Load(address&~3u);
        amount=((packed>>((address&3u)*8u))&255u)*(1./255.);
    }else if(kind==4u){
        float t=saturate(length(d)*v.geo.z);
        amount=t<.25?1.-1.28*t:t<.6?.68-1.4*(t-.25):.475*(1.-t);
    }else{
        float sd;
        if(kind==3u){
            float2 a=v.first.xy,b=v.first.zw,c=v.second.xy,e=v.second.zw;
            float ab=edgeDistance(a,b,p),bc=edgeDistance(b,c,p);
            if(v.style.y==3.)sd=max(max(ab,bc),edgeDistance(c,a,p));
            else{
                float ce=edgeDistance(c,e,p),ea=edgeDistance(e,a,p);
                sd=max(max(ab,ea),v.style.y==5.?min(bc,ce):max(bc,ce));
            }
        }else if(kind==1u){
            sd=length(d)-v.geo.z;
        }else{
            if(kind==2u) d=float2(dot(d,v.first.xy),dot(d,v.first.zw));
            float2 q=abs(d)-v.geo.zw+v.style.y;
            sd=length(max(q,0.))+min(max(q.x,q.y),0.)-v.style.y;
        }
        float thickness=v.style.z;
        amount=thickness>0. ? saturate(.5+thickness-abs(sd))-saturate(.5-thickness-abs(sd))
                            : saturate(.5-sd);
    }
    float a=saturate(v.tint.w)*amount;
    return float4(v.tint.xyz*a,a);
}
)";
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pipeline_;
    std::vector<Item> items_;
    std::vector<BYTE> coverage_;
    D2D1_RECT_F clip_{};
    float scale_{},dx_{},dy_{},xx_{},xy_{};
    bool disabled_{DxBridge::setting(L"FUYA_NATIVE_HUD",L"0")};
    unsigned labels_{};
    void initialize(DxBridge& dx){
        if(pipeline_)return;
        D3D12_ROOT_PARAMETER args[3]{};
        args[0].ParameterType=args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        args[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        args[1].Descriptor.ShaderRegister=1;
        args[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        args[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        args[2].Constants.Num32BitValues=2;
        args[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        D3D12_ROOT_SIGNATURE_DESC desc{3,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> bytes;
        check(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr),"HUD signature");
        check(dx.device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),
              IID_PPV_ARGS(&root_)),"HUD root signature");
        auto vs=cachedShader(program,"VS","vs_5_0");
        auto ps=cachedShader(program,"PS","ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
        state.pRootSignature=root_.Get();
        state.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
        state.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        state.SampleMask=UINT_MAX;
        auto& blend=state.BlendState.RenderTarget[0];
        blend.BlendEnable=TRUE;
        blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;
        blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.LogicOp=D3D12_LOGIC_OP_NOOP;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        state.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        state.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        state.RasterizerState.DepthClipEnable=TRUE;
        state.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        state.NumRenderTargets=1;
        state.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;
        state.SampleDesc.Count=1;
        pipeline_=dx.cache.graphics(dx.device.Get(),state,bytes.Get());
    }
    Vec2 pixel(float x,float y) const {return {dx_+xx_*x-xy_*y,dy_+xy_*x+xx_*y};}
    static V4 tint(Color c){return {c.r,c.g,c.b,c.a};}
    bool submit(Item item){
        auto& b=item.box;
        b={std::max(b.x,clip_.left),std::max(b.y,clip_.top),std::min(b.z,clip_.right),std::min(b.w,clip_.bottom)};
        if(b.x<b.z&&b.y<b.w)items_.push_back(item);
        return true;
    }
    // A mask keeps its immutable layout alive. A reused COM address can never
    // select stale text after Labels rotates an entry or a new scene is loaded.
    struct Mask {
        ComPtr<IDWriteTextLayout> layout;
        float scale{},subX{},subY{};
        int x{},y{};
        UINT w{},h{};
        std::vector<BYTE> bytes;
    };
    std::array<Mask,128> masks_{};
    unsigned next_{},cacheBytes_{};
    ComPtr<ID2D1Factory> software_;
    Mask* mask(IWICImagingFactory* wic,IDWriteTextLayout* layout,float subX,float subY){
        for(auto& m:masks_)if(m.layout.Get()==layout&&m.scale==scale_&&m.subX==subX&&m.subY==subY)return &m;
        DWRITE_TEXT_METRICS metrics{};
        DWRITE_OVERHANG_METRICS extra{};
        check(layout->GetMetrics(&metrics),"Read HUD text metrics");
        check(layout->GetOverhangMetrics(&extra),"Read HUD text extents");
        float l=std::floor(std::min(metrics.left,-extra.left)*scale_)-2;
        float t=std::floor(std::min(metrics.top,-extra.top)*scale_)-2;
        float r=std::ceil(std::max(metrics.left+metrics.width,metrics.layoutWidth+extra.right)*scale_)+3;
        float b=std::ceil(std::max(metrics.top+metrics.height,metrics.layoutHeight+extra.bottom)*scale_)+3;
        if(!(l>=-16384&&t>=-16384&&r<=16384&&b<=16384&&r>l&&b>t))return nullptr;
        Mask m;
        m.layout=layout;m.scale=scale_;m.subX=subX;m.subY=subY;
        m.x=int(l);m.y=int(t);m.w=UINT(r-l);m.h=UINT(b-t);
        const UINT count=(m.w*m.h+3)&~3u;
        if(count>maskBudget/2)return nullptr;
        if(!software_)check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,software_.GetAddressOf()),"HUD mask factory");
        ComPtr<IWICBitmap> bitmap;
        check(wic->CreateBitmap(m.w,m.h,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&bitmap),"HUD mask");
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        ComPtr<ID2D1RenderTarget> dc;
        check(software_->CreateWicBitmapRenderTarget(bitmap.Get(),props,&dc),"HUD text rasterizer");
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ComPtr<ID2D1SolidColorBrush> brush;
        check(dc->CreateSolidColorBrush(D2D1::ColorF(1.f,1.f,1.f),&brush),"HUD mask brush");
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0.f,0.f,0.f,0.f));
        dc->SetTransform(D2D1::Matrix3x2F(scale_,0,0,scale_,subX-l,subY-t));
        dc->DrawTextLayout({0,0},layout,brush.Get());
        check(dc->EndDraw(),"Rasterize HUD mask");
        dc.Reset();
        ComPtr<IWICBitmapLock> lock;
        WICRect region{0,0,int(m.w),int(m.h)};
        check(bitmap->Lock(&region,WICBitmapLockRead,&lock),"Lock HUD coverage");
        UINT stride{},length{};BYTE* data{};
        check(lock->GetStride(&stride),"HUD coverage stride");
        check(lock->GetDataPointer(&length,&data),"HUD coverage bytes");
        if(stride<m.w*4||length<UINT64(stride)*(m.h-1)+m.w*4)return nullptr;
        m.bytes.resize(count);
        for(UINT y=0;y<m.h;++y)for(UINT x=0;x<m.w;++x)m.bytes[y*m.w+x]=data[y*stride+x*4+3];
        while(cacheBytes_+count>4*maskBudget){
            auto& old=masks_[next_++%masks_.size()];
            cacheBytes_-=unsigned(old.bytes.size());old={};
        }
        auto& entry=masks_[next_++%masks_.size()];
        cacheBytes_=cacheBytes_-unsigned(entry.bytes.size())+count;
        entry=std::move(m);
        return &entry;
    }
public:
    void trim(){
        masks_={};next_=cacheBytes_=0;
        std::vector<BYTE>().swap(coverage_);
        std::vector<Item>().swap(items_);
    }
    template<class Clips>
    bool prepare(DxBridge& dx,ID2D1DeviceContext* transform,const Clips& clips){
        if(disabled_||items_.size()>=maxItems)return false;
        D2D1_MATRIX_3X2_F tr;
        transform->GetTransform(&tr);
        // A uniform similarity transform preserves distances and stroke widths.
        // Rotated geometry is still clipped in device space before submission.
        if(tr._11!=tr._22||tr._12!=-tr._21)return false;
        xx_=tr._11;xy_=tr._12;dx_=tr._31;dy_=tr._32;
        scale_=xy_==0?std::abs(xx_):std::hypot(xx_,xy_);
        if(!(scale_>0&&std::isfinite(scale_)))return false;
        clip_={0,0,float(dx.width),float(dx.height)};
        for(auto& clip:clips){
            auto& m=clip.transform;
            if(!(m._11>0&&m._22>0&&m._12==0&&m._21==0))return false;
            auto b=clip.box;
            clip_={std::max(clip_.left,std::round(b.left*m._11+m._31)),
                   std::max(clip_.top,std::round(b.top*m._22+m._32)),
                   std::min(clip_.right,std::round(b.right*m._11+m._31)),
                   std::min(clip_.bottom,std::round(b.bottom*m._22+m._32))};
        }
        if(!pipeline_)try{initialize(dx);}
        catch(const GraphicsError& e){
            if(deviceLost(e.code)||FAILED(dx.device->GetDeviceRemovedReason()))throw;
            disabled_=true;OutputDebugStringA(e.what());return false;
        }
        return true;
    }
    bool text(IWICImagingFactory* factory,IDWriteTextLayout* layout,float x,float y,Color c){
        if(xy_!=0||xx_<=0)return false; // Glyph masks are upright.
        auto p=pixel(x,y);
        float ax=std::floor(p.x),ay=std::floor(p.y);
        Mask* m=nullptr;
        try{m=mask(factory,layout,p.x-ax,p.y-ay);}
        catch(const GraphicsError& e){OutputDebugStringA(e.what());return false;}
        if(!m||coverage_.size()+m->bytes.size()>maskBudget)return false;
        ax+=m->x;ay+=m->y;
        if(ax>=clip_.right||ay>=clip_.bottom||ax+m->w<=clip_.left||ay+m->h<=clip_.top)return true;
        float start=float(coverage_.size());
        coverage_.insert(coverage_.end(),m->bytes.begin(),m->bytes.end());
        ++labels_;
        return submit({{ax,ay,ax+m->w,ay+m->h},{ax,ay,float(m->w),float(m->h)},{5,start},tint(c)});
    }
    bool rect(float x,float y,float w,float h,Color c,float radius,float weight=0){
        if(xy_!=0||xx_<0){
            auto center=pixel(x+.5f*w,y+.5f*h);
            const float u=xx_/scale_,v=xy_/scale_;
            const float hw=.5f*w*scale_,hh=.5f*h*scale_,stroke=.5f*weight*scale_;
            // Transform the stroked box, including the miter corners. One
            // extra pixel on all sides conservatively covers anti-aliasing.
            const float mx=std::abs(u)*(hw+stroke)+std::abs(v)*(hh+stroke)+1;
            const float my=std::abs(v)*(hw+stroke)+std::abs(u)*(hh+stroke)+1;
            const float r=std::clamp(radius*scale_,0.f,std::min(hw,hh));
            return submit({{center.x-mx,center.y-my,center.x+mx,center.y+my},{center.x,center.y,hw,hh},
                           {2,r,stroke},tint(c),{u,v,-v,u}});
        }
        auto a=pixel(x,y);
        w*=scale_;h*=scale_;
        float stroke=weight*scale_*.5f;
        float r=std::clamp(radius*scale_,0.f,.5f*std::min(w,h)),m=stroke+1;
        return submit({{a.x-m,a.y-m,a.x+w+m,a.y+h+m},{a.x+w*.5f,a.y+h*.5f,w*.5f,h*.5f},
                       {0,r,stroke},tint(c)});
    }
    bool circle(float x,float y,float radius,Color c,float weight=0,bool glow=false){
        auto a=pixel(x,y);
        float r=radius*scale_,stroke=weight*scale_*.5f;
        float m=r+stroke+1;
        return submit({{a.x-m,a.y-m,a.x+m,a.y+m},{a.x,a.y,glow?1.f/r:r},
                       {glow?4.f:1.f,0,stroke},tint(c)});
    }
    bool line(float x1,float y1,float x2,float y2,Color c,float weight){
        auto a=pixel(x1,y1),b=pixel(x2,y2);
        auto ab=b-a;
        float len=length(ab),t=weight*scale_*.5f,m=t+1;
        if(len<=0)return true;
        auto dir=ab/len;
        return submit({{std::min(a.x,b.x)-m,std::min(a.y,b.y)-m,std::max(a.x,b.x)+m,std::max(a.y,b.y)+m},
                      {(a.x+b.x)*.5f,(a.y+b.y)*.5f,len*.5f,t},{2},tint(c),{dir.x,dir.y,-dir.y,dir.x}});
    }
    bool polygon(std::span<const Vec2> points,Color c){
        if(points.size()<3||points.size()>4)return false;
        Vec2 v[4]{};
        V4 b{FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX};
        const auto n=points.size();
        for(size_t i=0;i<n;++i){
            auto a=v[i]=pixel(points[i].x,points[i].y);
            b={std::min(b.x,a.x-1),std::min(b.y,a.y-1),std::max(b.z,a.x+1),std::max(b.w,a.y+1)};
        }
        // A simple concave quad has exactly one reflex corner. Put it
        // at vertex C, where the pixel shader unions its two half planes.
        auto turn=[&](size_t i){
            auto a=v[i]-v[(i+n-1)%n],d=v[(i+1)%n]-v[i];
            return a.x*d.y-a.y*d.x;
        };
        int winding=0;
        for(size_t i=0;i<n;++i){
            auto z=turn(i);
            if(z==0)return false;
            winding+=z>0?1:-1;
        }
        if(!winding)return false;
        if(winding<0)std::swap(v[1],v[n-1]);
        float shape=float(n);
        if(n==4&&std::abs(winding)==2){
            for(size_t i=0;i<n;++i)if(turn(i)<0){
                std::rotate(v,v+(i+2)%4,v+4);break;
            }
            shape=5;
        }
        return submit({b,{},{3,shape},tint(c),{v[0].x,v[0].y,v[1].x,v[1].y},{v[2].x,v[2].y,v[3].x,v[3].y}});
    }
    bool pending()const{return !items_.empty();}
    void record(DxBridge& dx,ID3D12GraphicsCommandList* list){
        // Reuse the stream only after slot retirement or a synchronous
        // screenshot fence. Falling back to the editor ends native batching.
        auto& slot=*dx.slot;
        UINT bytes=UINT(items_.size()*sizeof(Item));
        UINT total=bytes+std::max(UINT(coverage_.size()),4u);
        if(slot.hudSize<total){
            UINT size=(total+65535u)&~65535u;
            auto data=DxBridge::buffer(dx.device.Get(),size,true);
            D3D12_RANGE noRead{};
            BYTE* mapped{};
            check(data->Map(0,&noRead,reinterpret_cast<void**>(&mapped)),"Map native HUD stream");
            slot.hudUpload=std::move(data);slot.hudData=mapped;slot.hudSize=size;
        }
        std::memcpy(slot.hudData,items_.data(),bytes);
        if(!coverage_.empty())std::memcpy(slot.hudData+bytes,coverage_.data(),coverage_.size());
        else std::memset(slot.hudData+bytes,0,4);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition={dx.active->target12.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                            D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET};
        list->ResourceBarrier(1,&barrier);
        D3D12_VIEWPORT view{0,0,float(dx.width),float(dx.height),0,1};
        D3D12_RECT clip{0,0,LONG(dx.width),LONG(dx.height)};
        list->RSSetViewports(1,&view);
        list->RSSetScissorRects(1,&clip);
        list->OMSetRenderTargets(1,&dx.active->rtv,FALSE,nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        list->SetPipelineState(pipeline_.Get());
        list->SetGraphicsRootSignature(root_.Get());
        auto addr=slot.hudUpload->GetGPUVirtualAddress();
        list->SetGraphicsRootShaderResourceView(0,addr);
        list->SetGraphicsRootShaderResourceView(1,addr+bytes);
        const float inv[]{2.f/dx.width,-2.f/dx.height};
        list->SetGraphicsRoot32BitConstants(2,2,inv,0);
        list->DrawInstanced(4,UINT(items_.size()),0,0);
        std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
        list->ResourceBarrier(1,&barrier);
        ++dx.pacing.nativeHudDraws;
        dx.pacing.nativeHudItems+=UINT(items_.size());
        dx.pacing.nativeHudBytes+=total;
        dx.pacing.nativeHudLabels+=labels_;
        items_.clear();coverage_.clear();labels_=0;
    }
};
