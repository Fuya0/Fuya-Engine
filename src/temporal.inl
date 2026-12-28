// One color/depth history for each viewport. Camera transforms are formed
// around the eye, so crossing a floating origin does not invalidate history.
struct TemporalHistory {
    struct alignas(16) Params {XMFLOAT4X4 reprojection{};XMFLOAT4 settings{};};
    struct Frame {
        FilmBuffer color;
        ComPtr<ID3D11ShaderResourceView> depth;
        ComPtr<ID3D11RenderTargetView> writeDepth;
    } frames[2];
    Params params;
    XMFLOAT4X4 previous{};
    studio::WorldPoint eye{};
    V3 direction{};
    float fov{},stamp{};
    unsigned age{},next{};
    ComPtr<ID3D11ShaderResourceView> scene,depth;
    void prepare(Camera& c,const studio::Space& m,float aspect,UINT width,UINT height){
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
        auto vp=view*proj*jitter;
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
        if(scene)return;
        check(d->CreateShaderResourceView(input,nullptr,&scene),"Temporal input");
        ComPtr<ID3D11Resource> z;
        dsv->GetResource(&z);
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32_FLOAT;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
        check(d->CreateShaderResourceView(z.Get(),&srv,&depth),"Temporal depth");
        for(auto& frame:frames){
            frame.color.create(d,w,h);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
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
    static constexpr auto code=R"taa(
cbuffer Reproject : register(b0){row_major float4x4 previous;float2 stepUV;float weight,zBias;};
Texture2D now :register(t0);
Texture2D<float> depth :register(t1);
Texture2D prior :register(t2);
Texture2D<float> backZ :register(t3);
SamplerState edges:register(s0);
struct Screen {float4 pos:SV_Position;float2 uv:TEXCOORD0;};
Screen vertex(uint id:SV_VertexID){
    Screen s;
    s.uv=float2(id==2?2:0,id==1?2:0);
    s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);
    return s;
}
struct Resolve {float4 color:SV_Target0;float z:SV_Target1;};
Resolve temporal(Screen p){
    int3 pixel=int3(p.pos.xy,0);
    float3 c=now.Load(pixel).xyz;
    Resolve r;r.z=depth.Load(pixel);r.color=float4(c,1);
    [branch] if(weight>0 && r.z<.9999999){
        float4 prev=mul(float4(p.uv*float2(2,-2)+float2(-1,1),r.z,1),previous);
        float3 ndc=prev.xyz/max(.00001,prev.w);
        float2 uv=ndc.xy*float2(.5,-.5)+.5;
        // Reject invalid UVs and disoccluded surfaces. Depth is non-linear.
        [branch] if(prev.w>0&&all(uv>0)&&all(uv<1)&&ndc.z>0&&ndc.z<1){
            float z=backZ.Load(int3(uv/stepUV,0));
            float confidence=1.-smoothstep(.007,.042,abs(z-ndc.z)/max(.00001,1.-ndc.z+zBias));
            float3 history=prior.SampleLevel(edges,uv,0).rgb;
            float3 a=now.SampleLevel(edges,p.uv+float2(stepUV.x,0),0).rgb;
            float3 b=now.SampleLevel(edges,p.uv-float2(stepUV.x,0),0).rgb;
            float3 d=now.SampleLevel(edges,p.uv+float2(0,stepUV.y),0).rgb;
            float3 e=now.SampleLevel(edges,p.uv-float2(0,stepUV.y),0).rgb;
            float3 lo=min(c,min(min(a,b),min(d,e)));
            float3 hi=max(c,max(max(a,b),max(d,e)));
            // Animated objects lack per-vertex velocities. Clamp to the
            // current neighborhood and suppress rapidly changing highlights.
            float3 limit=clamp(history,lo,hi);
            float mismatch=dot(abs(c-history),float3(.27,.58,.15));
            float speed=length((uv-p.uv)/stepUV);
            confidence*=1.-.86*smoothstep(.065,.30,mismatch);
            confidence*=1.-.58*smoothstep(2.,23.,speed);
            float3 resolved=lerp(c,limit,weight*confidence);
            r.color.rgb=clamp(resolved+.075*(c-.25*(a+b+d+e)),lo,hi);
        }
    }
    return r;
}
)taa";
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> uniforms;
    void init(ID3D11Device* d){
        if(uniforms)return;
        auto compile=[](const char* entry,const char* target){
            ComPtr<ID3DBlob> bytes,err;
            if(FAILED(D3DCompile(code,std::strlen(code),"Temporal",nullptr,nullptr,entry,target,
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytes,&err)))
                throw std::runtime_error(err?static_cast<const char*>(err->GetBufferPointer()):"TAA compile failed");
            return bytes;
        };
        auto v=compile("vertex","vs_4_0"),p=compile("temporal","ps_4_0");
        check(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"Temporal VS");
        check(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"Temporal PS");
        D3D11_SAMPLER_DESC s{};
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;
        s.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;s.MaxLOD=D3D11_FLOAT32_MAX;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        check(d->CreateSamplerState(&s,&sampler),"Temporal sampler");
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(TemporalHistory::Params);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&b,nullptr,&uniforms),"Temporal parameters");
    }
    void resolve(ID3D11Device* d,ID3D11DeviceContext* dc,TemporalHistory& h,ID3D11Texture2D* input,
                 ID3D11DepthStencilView* depth,UINT w,UINT height){
        init(d);h.allocate(d,input,depth,w,height);
        auto& back=h.frames[1-h.next];auto& dest=h.frames[h.next];
        dc->OMSetBlendState(nullptr,nullptr,0xffffffff);
        dc->OMSetDepthStencilState(nullptr,0);
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        dc->UpdateSubresource(uniforms.Get(),0,nullptr,&h.params,0,0);
        dc->PSSetConstantBuffers(0,1,uniforms.GetAddressOf());
        ID3D11ShaderResourceView* in[]{h.scene.Get(),h.depth.Get(),back.color.view.Get(),back.depth.Get()};
        dc->PSSetShaderResources(0,4,in);
        ID3D11RenderTargetView* out[]{dest.color.target.Get(),dest.writeDepth.Get()};
        dc->OMSetRenderTargets(2,out,nullptr);dc->Draw(3,0);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* none[4]{};dc->PSSetShaderResources(0,4,none);
        dc->CopyResource(input,dest.color.image.Get());
        h.next=1-h.next;
    }
};
