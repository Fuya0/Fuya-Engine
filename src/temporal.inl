#ifndef FUYA_HLSL_ONLY
// One color/depth history for each viewport. Camera transforms are formed
// around the eye, so crossing a floating origin does not invalidate history.
struct TemporalHistory {
    struct alignas(16) Params {
        XMFLOAT4X4 reprojection{};
        XMFLOAT4 settings{},grid{},rays{};
        unsigned phase{},samples{};
        float intensity{},stationary{};
    };
    struct Frame {
        FilmBuffer color;
        ComPtr<ID3D11ShaderResourceView> depth;
        ComPtr<ID3D11RenderTargetView> writeDepth;
    } frames[2];
    Params params;
    ComPtr<ID3D11ShaderResourceView> ao;
    ComPtr<ID3D11RenderTargetView> writeAO;
    unsigned outW{},outH{};
    XMFLOAT4X4 previous{};
    studio::WorldPoint eye{};
    V3 direction{};
    float fov{},stamp{};
    unsigned age{},next{};
    ComPtr<ID3D11ShaderResourceView> scene,depth;
    void prepare(Camera& c,const studio::Space& m,float aspect,UINT width,UINT height,UINT outputWidth,UINT outputHeight){
        if(outW!=outputWidth||outH!=outputHeight){
            *this={};outW=outputWidth;outH=outputHeight;
        }
        const bool fast=m.lighting.quality==0;
        float aoScale=m.post.enabled&&m.lighting.enabled?std::clamp(m.lighting.occlusion,0.f,1.f):0.f;
        if(std::abs(aoScale-params.intensity)>.05f)age=0;
        const auto& lens=m.camera;
        auto dot=[](V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        auto pos=m.absolute({c.eyeTime.x,c.eyeTime.y,c.eyeTime.z});
        auto forward=studio::viewForward(lens);
        V3 delta{float(pos.x-eye.x),float(pos.y-eye.y),float(pos.z-eye.z)};
        if(std::abs(c.eyeTime.w-stamp)>.35f||c.eyeTime.w<stamp||std::abs(fov-lens.fov)>4||
           dot(direction,forward)<.92f||dot(delta,delta)>9)age=0;
        // Scrambled, centred Halton(2,3) sample locations, in pixel units.
        constexpr float taps[8][2]={{0,-.16667f},{-.25f,.16667f},{.25f,-.38889f},{-.375f,-.05556f},
                                     {.125f,.27778f},{-.125f,-.27778f},{.375f,.05556f},{-.4375f,.38889f}};
        unsigned i=age&7u;
        float jx=2.f*(taps[i][0]+.0546875f)/width,jy=-2.f*taps[i][1]/height;
        auto jitter=XMMatrixIdentity();
        jitter.r[3]=XMVectorSet(jx,jy,0,1);
        XMStoreFloat4x4(&c.viewProj,XMLoadFloat4x4(&c.viewProj)*jitter);
        float farPlane=m.terrain.valid()?880.f:260.f;
        if(m.frontier.enabled)farPlane=std::max(farPlane,m.terrain.span*1.5f+lens.distance);
        auto proj=XMMatrixPerspectiveFovLH(XMConvertToRadians(std::clamp(lens.fov,10.f,140.f)),aspect,.075f,farPlane);
        auto view=XMMatrixLookToLH(XMVectorZero(),XMVectorSet(forward.x,forward.y,forward.z,0),
            XMVectorSet(c.upRay.x,c.upRay.y,c.upRay.z,0));
        // History pixels are on an unjittered display lattice. Only geometry
        // projection receives jitter; compensate in the current reconstruction.
        auto vp=view*proj;
        float cone=2.f*std::tan(XMConvertToRadians(std::clamp(lens.fov,10.f,140.f))*.5f);
        params.grid={float(width),float(height),float(outW),float(outH)};
        params.rays={.5f*jx,-.5f*jy,cone*aspect/width,-cone/height};
        params.phase=i;params.samples=fast?8u:16u;params.intensity=aoScale;
        params.stationary=age&&dot(delta,delta)<.000001f&&dot(direction,forward)>.999999f&&std::abs(fov-lens.fov)<.002f?1.f:0.f;
        auto transform=XMMatrixIdentity();
        if(age)transform=XMMatrixInverse(nullptr,vp)*XMMatrixTranslation(delta.x,delta.y,delta.z)*XMLoadFloat4x4(&previous);
        XMStoreFloat4x4(&params.reprojection,transform);
        params.settings={1.f/width,1.f/height,age?std::min(.89f,float(age)/(age+1.f)):0.f,
                         std::clamp(.075f/farPlane,.000001f,.01f)};
        XMStoreFloat4x4(&previous,vp);
        direction=forward;fov=lens.fov;eye=pos;stamp=c.eyeTime.w;
        ++age;
    }
    void allocate(ID3D11Device* d,ID3D11Texture2D* input,ID3D11DepthStencilView* dsv,UINT w,UINT h){
        if(params.intensity>0&&!ao){
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=w/2;desc.Height=h/2;desc.Format=DXGI_FORMAT_R16G16_FLOAT;
            desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> tex;
            check(d->CreateTexture2D(&desc,nullptr,&tex),"Ambient occlusion layer");
            check(d->CreateShaderResourceView(tex.Get(),nullptr,&ao),"Ambient occlusion source");
            check(d->CreateRenderTargetView(tex.Get(),nullptr,&writeAO),"Ambient occlusion target");
        }
        if(scene)return;
        check(d->CreateShaderResourceView(input,nullptr,&scene),"Temporal input");
        ComPtr<ID3D11Resource> z;
        dsv->GetResource(&z);
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32_FLOAT;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
        check(d->CreateShaderResourceView(z.Get(),&srv,&depth),"Temporal depth");
        for(auto& frame:frames){
            frame.color.create(d,outW,outH);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=outW;desc.Height=outH;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            desc.Format=DXGI_FORMAT_R32_FLOAT;
            ComPtr<ID3D11Texture2D> tex;
            check(d->CreateTexture2D(&desc,nullptr,&tex),"Temporal Z buffer");
            check(d->CreateShaderResourceView(tex.Get(),nullptr,&frame.depth),"Temporal history Z");
            check(d->CreateRenderTargetView(tex.Get(),nullptr,&frame.writeDepth),"Temporal Z target");
        }
    }
};
struct TemporalPass {
#endif
#ifdef FUYA_HLSL_ONLY
constexpr auto temporalCode=
#else
    static constexpr auto code=
#endif
R"taa(
cbuffer Reproject : register(b0){row_major float4x4 previous;float2 stepUV;float weight,zBias;
    float4 grid;float2 jitter,pixelRay;
    uint phase,samples;float intensity,stationary;
};
Texture2D now :register(t0);
Texture2D<float> depth :register(t1);
Texture2D prior :register(t2);
Texture2D<float> backZ :register(t3);
Texture2D<float2> aoLayer :register(t4);
SamplerState edges:register(s0);
struct Screen {float4 pos:SV_Position;float2 uv:TEXCOORD0;};
Screen temporalVertex(uint id:SV_VertexID){
    Screen s;
    s.uv=float2(id==2?2:0,id==1?2:0);
    s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);
    return s;
}
// Reconstruct view-space positions from hardware depth. Working at half
// resolution limits bandwidth. Rotate the sampling spokes across jitter phases.
float viewZ(int2 pixel){
    float z=depth.Load(int3(clamp(pixel,int2(0,0),int2(grid.xy)-1),0));
    return .075/max(.000001,1.-z*(1.-zBias));
}
float3 localDelta(int2 base,int2 offset,float3 ray,float z){
    float v=viewZ(base+offset);
    return ray*(v-z)+float3(offset*pixelRay*v,0);
}
float2 ambient(Screen p):SV_Target{
    int2 origin=int2(p.pos.xy)*2+int2(phase&1u,(phase>>1u)&1u);
    float z=viewZ(origin);
    if(z>55.)return float2(1.,z);
    float3 ray=float3((origin+.5-grid.xy*.5-jitter*grid.xy)*pixelRay,1.);
    float3 r=localDelta(origin,int2(1,0),ray,z), l=localDelta(origin,int2(-1,0),ray,z);
    float3 b=localDelta(origin,int2(0,1),ray,z), t=localDelta(origin,int2(0,-1),ray,z);
    float3 dx=abs(r.z)<abs(l.z)?r:-l,dy=abs(b.z)<abs(t.z)?b:-t;
    float3 n=cross(dx,dy);
    n*=rsqrt(max(1.e-18,dot(n,n)));
    float spin=frac(52.982*frac(dot(origin,float2(.06711,.00584)))+phase*.381966);
    float2 axis; sincos(spin*6.2831853,axis.x,axis.y);
    float radius=clamp(.62/(z*abs(pixelRay.y)),3.,64.);
    float sum=0;
    // Both supported tap counts are powers of two. Use their exact
    // reciprocal once, outside the variable-length spiral.
    float invSamples=1./float(samples);
    // Spiral pairs probe both the contact band and the surrounding volume.
    [loop] for(uint i=0;i<samples;++i){
        float u=(float(i)+.8)*invSamples;
        int2 offset=int2(round(axis*(1.5+radius*u*u)));
        float3 v=localDelta(origin,offset,ray,z);
        float d2=max(dot(v,v),.00001);
        float horizon=saturate((dot(n,v)-.0025)*rsqrt(d2)-.085);
        sum+=horizon*saturate(1.-d2*1.38);
        axis=float2(-.73737*axis.x-.67549*axis.y,.67549*axis.x-.73737*axis.y);
    }
    float fade=1.-smoothstep(24.,55.,z);
    return float2(1.-min(.48,sum*(1.9*invSamples))*intensity*fade,z);
}
// Bilateral reconstruction keeps a foreground contact from leaking across
// the silhouette. On steep depth changes, prefer the unoccluded surface.
float occlusionAt(float2 uv,float z){
    float linearDepth=.075/max(.000001,1.-z*(1.-zBias));
    float2 a=aoLayer.SampleLevel(edges,uv,0);
    float support=1.-smoothstep(.035,.15,abs(a.y-linearDepth)/max(linearDepth,.1));
    return lerp(1.,a.x,support);
}
struct Resolve {float4 color:SV_Target0;float z:SV_Target1;};
Resolve temporal(Screen p){
    // The current jittered lattice is distinct from the output history grid.
    float2 uv=clamp(p.uv+jitter,stepUV*.5,1.-stepUV*.5);
    float2 source=uv*grid.xy;
    int2 nearest=int2(source); // uv is already clamped to outer texel centres.
    float3 c=now.SampleLevel(edges,uv,0).rgb;
    Resolve r;r.z=depth.Load(int3(nearest,0));r.color=float4(c,1);
    if(r.z>=.9999999){
        // Sky rays are analytic, not rasterised with the geometry jitter.
        // At rest integrate sub-pixel silhouette coverage on both sides.
        float3 clear=now.SampleLevel(edges,p.uv,0).rgb;
        [branch] if(stationary>0){
            float3 skyPrev=prior.Load(int3(p.pos.xy,0)).rgb;
            r.color.rgb=lerp(clear,clamp(skyPrev,clear-.32,clear+.32),min(weight,.63));
        }else r.color.rgb=clear;
        return r;
    }
    float ao=1.;
    [branch] if(intensity>0)ao=occlusionAt(uv,r.z);
    // Encode integer offsets in the texture instruction. All taps use
    // the same bilinear weights on the jittered input lattice.
    float3 left=now.SampleLevel(edges,uv,0,int2(-1,0)).rgb;
    float3 right=now.SampleLevel(edges,uv,0,int2(1,0)).rgb;
    float3 up=now.SampleLevel(edges,uv,0,int2(0,-1)).rgb;
    float3 down=now.SampleLevel(edges,uv,0,int2(0,1)).rgb;
    float3 lo=min(c,min(min(left,right),min(up,down)));
    float3 hi=max(c,max(max(left,right),max(up,down)));
    float3 sharp=c-.25*(left+right+up+down);
    float3 center=now.Load(int3(nearest,0)).rgb;
    float2 offset=frac(source)-.5;
    float reliability=saturate(1.-dot(offset,offset)*2.);
    float3 detail=lerp(c,center,.68*reliability)+sharp*.35;
    float shade=lerp(ao,1.,smoothstep(.6,1.,max(c.r,max(c.g,c.b))));
    float3 result=clamp(detail,lo,hi)*shade;
    [branch] if(weight>0){
        float4 prev=mul(float4(p.uv*float2(2,-2)+float2(-1,1),r.z,1),previous);
        float3 ndc=prev.xyz/max(.00001,prev.w);
        float2 back=ndc.xy*float2(.5,-.5)+.5;
        [branch] if(prev.w>0&&all(back>0)&&all(back<1)&&ndc.z>0&&ndc.z<1){
            float z=backZ.Load(int3(back*grid.zw,0));
            float confidence=1.-smoothstep(.008,.07,abs(z-ndc.z)/max(.00001,1.-ndc.z+zBias));
            float3 history=prior.SampleLevel(edges,back,0).rgb;
            float3 margin=.012+.045*(hi-lo);
            float3 limit=clamp(history,lo*shade-margin,hi*shade+margin);
            float mismatch=dot(abs(result-history),float3(.27,.58,.15));
            float speed=length((back-p.uv)*grid.zw);
            confidence*=1.-.85*smoothstep(.09,.34,mismatch);
            confidence*=1.-.57*smoothstep(1.,19.,speed);
            float mix=confidence*min(weight,.92-.19*reliability);
            // Wind-blown leaves may alternately cover a sky pixel at rest.
            if(stationary>0&&z>=.9999999)mix=max(mix,min(weight,.54));
            result=lerp(result,limit,mix);
        }
    }
    r.color.rgb=saturate(result);
    return r;
}
)taa";
#ifndef FUYA_HLSL_ONLY
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps,ambient;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> uniforms;
    void init(ID3D11Device* d){
        if(uniforms)return;
        auto compile=[](const char* entry,const char* target){
            ComPtr<ID3DBlob> bytes,err;
#ifdef FUYA_COMPILED_SCENE
            if(bakedProgram(entry,target,false,bytes))return bytes;
#endif
            if(FAILED(D3DCompile(code,std::strlen(code),"Temporal",nullptr,nullptr,entry,target,
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytes,&err)))
                throw std::runtime_error(err?static_cast<const char*>(err->GetBufferPointer()):"TAA compile failed");
            return bytes;
        };
        auto v=compile("temporalVertex","vs_4_0"),p=compile("temporal","ps_4_0");
        check(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"Temporal VS");
        check(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"Temporal PS");
        auto a=compile("ambient","ps_4_0");
        check(d->CreatePixelShader(a->GetBufferPointer(),a->GetBufferSize(),nullptr,&ambient),"Ambient visibility PS");
        D3D11_SAMPLER_DESC s{};
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;
        s.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;s.MaxLOD=D3D11_FLOAT32_MAX;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        check(d->CreateSamplerState(&s,&sampler),"Temporal sampler");
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(TemporalHistory::Params);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&b,nullptr,&uniforms),"Temporal parameters");
    }
    TemporalHistory::Frame& record(ID3D11DeviceContext* dc,TemporalHistory& h,UINT w,UINT height){
        auto& back=h.frames[1-h.next];auto& dest=h.frames[h.next];
        dc->OMSetBlendState(nullptr,nullptr,0xffffffff);
        dc->OMSetDepthStencilState(nullptr,0);
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        dc->UpdateSubresource(uniforms.Get(),0,nullptr,&h.params,0,0);
        dc->PSSetConstantBuffers(0,1,uniforms.GetAddressOf());
        if(h.params.intensity>0){
            D3D11_VIEWPORT v{0,0,w*.5f,height*.5f,0,1};
            dc->RSSetViewports(1,&v);
            dc->PSSetShader(ambient.Get(),nullptr,0);
            dc->PSSetShaderResources(1,1,h.depth.GetAddressOf());
            dc->OMSetRenderTargets(1,h.writeAO.GetAddressOf(),nullptr);
            dc->Draw(3,0);
            dc->OMSetRenderTargets(0,nullptr,nullptr);
            dc->PSSetShader(ps.Get(),nullptr,0);
        }
        D3D11_VIEWPORT v{0,0,float(h.outW),float(h.outH),0,1};
        dc->RSSetViewports(1,&v);
        ID3D11ShaderResourceView* in[]{h.scene.Get(),h.depth.Get(),back.color.view.Get(),back.depth.Get(),h.ao.Get()};
        dc->PSSetShaderResources(0,5,in);
        ID3D11RenderTargetView* out[]{dest.color.target.Get(),dest.writeDepth.Get()};
        dc->OMSetRenderTargets(2,out,nullptr);dc->Draw(3,0);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* none[5]{};dc->PSSetShaderResources(0,5,none);
        h.next=1-h.next;
        return dest;
    }
};
#endif
