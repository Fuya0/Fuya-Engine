#ifndef FUYA_HLSL_ONLY
// This chain operates on the resolved, display-referred scene. Hardware MSAA
// still precedes it. The 2D HUD is drawn by Direct2D only after this chain.
struct FilmBuffer {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;

    void create(ID3D11Device* device,UINT width,UINT height){
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width;desc.Height=height;
        desc.SampleDesc.Count=desc.MipLevels=desc.ArraySize=1;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        check(device->CreateTexture2D(&desc,nullptr,&image),"Create post-process target");
        check(device->CreateShaderResourceView(image.Get(),nullptr,&view),"Create film view");
        check(device->CreateRenderTargetView(image.Get(),nullptr,&target),"Create film target");
    }
};
struct FilmFrame {
    FilmBuffer bloom,temp,output;
    ComPtr<ID3D11ShaderResourceView> sourceView;
    ComPtr<ID2D1Bitmap1> bitmap;

    void ensure(ID3D11Device* device,ID2D1DeviceContext* painter,ID3D11Texture2D* scene,
                UINT w,UINT h,bool glow){
        if(bitmap){
            auto size=bitmap->GetPixelSize();
            if(size.width!=w||size.height!=h)*this={};
        }
        if(!bitmap){
            check(device->CreateShaderResourceView(scene,nullptr,&sourceView),"Bind post-process input");
            output.create(device,w,h);
            ComPtr<IDXGISurface> surface;
            check(output.image.As(&surface),"Query post-process surface");
            auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96.f,96.f);
            check(painter->CreateBitmapFromDxgiSurface(surface.Get(),&props,&bitmap),"Bind post-process output");
        }
        if(glow&&!temp.target){
            // Spatial target dimensions are rounded up to multiples of 32.
            bloom.create(device,w/4,h/4);
            temp.create(device,w/4,h/4);
        }
    }
};
class FilmChain {
public:
#endif
#ifdef FUYA_HLSL_ONLY
constexpr auto filmCode=
#else
    static constexpr auto hlsl=
#endif
R"film(
cbuffer Film : register(b0){
    float2 stepUV;
    float gain,contrast;
    float saturation,bloom,vignette,aa;
    float focalPlane,aperture;
    float2 reserved;
};
Texture2D frame : register(t0);
Texture2D light : register(t1);
Texture2D<float> linearZBuffer : register(t2);
SamplerState linearEdge : register(s0);

struct Screen {float4 pos:SV_POSITION;float2 uv:TEXCOORD0;};
Screen filmVertex(uint id:SV_VertexID){
    Screen s;
    s.uv=float2(id==2?2:0,id==1?2:0);
    s.pos=float4(s.uv*float2(2,-2)+float2(-1,1),0,1);
    return s;
}
float3 at(float2 uv){return frame.SampleLevel(linearEdge,uv,0).rgb;}
float lum(float3 c){return dot(c,float3(.2126,.7152,.0722));}
float3 isolate(float3 c){
    float high=max(c.x,max(c.y,c.z));
    float b=lerp(lum(c),high,.43);
    return c*smoothstep(.636,.969,b);
}
float4 extract(Screen p):SV_TARGET{
    // Four bilinear samples cover each 4x4 footprint. Threshold before
    // averaging to retain small highlights without glowing dark outlines.
    float3 c=isolate(frame.SampleLevel(linearEdge,p.uv,0,int2(1,1)).rgb)
            +isolate(frame.SampleLevel(linearEdge,p.uv,0,int2(-1,-1)).rgb)
            +isolate(frame.SampleLevel(linearEdge,p.uv,0,int2(1,-1)).rgb)
            +isolate(frame.SampleLevel(linearEdge,p.uv,0,int2(-1,1)).rgb);
    return float4(c*.25,1);
}
float4 blur(float2 uv,float2 d){
    float3 center=at(uv);
    float3 sides=at(uv+1.384615*d)+at(uv-1.384615*d);
    float3 ends=at(uv+3.230769*d)+at(uv-3.230769*d);
    return float4(.227027*center+.316216*sides+.070270*ends,1);
}
float4 horizontal(Screen p):SV_TARGET{return blur(p.uv,float2(4*stepUV.x,0));}
float4 vertical(Screen p):SV_TARGET{return blur(p.uv,float2(0,4*stepUV.y));}

float3 antialias(float2 uv,float3 center){
    // Detect contrast from diagonals, then sample along the local edge.
    // Reject a wider filter if it introduces luminance beyond the footprint.
    float2 d=stepUV*.72;
    float nw=lum(at(uv-d)),se=lum(at(uv+d));
    float ne=lum(at(uv+float2(d.x,-d.y))),sw=lum(at(uv+float2(-d.x,d.y)));
    float lo=min(lum(center),min(min(ne,nw),min(sw,se)));
    float hi=max(lum(center),max(max(ne,nw),max(sw,se)));
    [branch] if(hi-lo<max(.045,.097*hi))return center;
    float2 tangent=float2(-nw-ne+sw+se,nw+sw-ne-se);
    float guard=max((nw+ne+sw+se)*.03125,.0078125);
    tangent=clamp(tangent/(min(abs(tangent.x),abs(tangent.y))+guard),-6.,6.)*stepUV;
    float3 a=.5*(at(uv+tangent/6.)+at(uv-tangent/6.));
    float3 b=.5*a+.25*(at(uv+tangent*.5)+at(uv-tangent*.5));
    float l=lum(b);
    return lerp(center,(l<lo||l>hi)?a:b,aa);
}
// Single-focus disk gather. Compare signed circles of confusion so a
// background sample cannot paint over silhouettes at the focal plane.
float circle(float2 uv){
    float z=linearZBuffer.Load(int3(saturate(uv)*(1./stepUV-1.),0));
    return clamp(1.-focalPlane*max(0.,1.-z)/.075,-1.,1.);
}
float3 lens(float2 uv,float3 center){
    float coc=circle(uv);
    float radius=aperture*smoothstep(.14,.87,abs(coc));
    [branch] if(radius<.55)return center;
    float2 spin=float2(1,0);
    float3 sum=center;
    float weight=1.;
    [unroll] for(int i=0;i<18;++i){
        float2 q=uv+spin*(radius*sqrt((i+.5)/18.))*stepUV;
        float z=circle(q);
        float w=saturate(1.1-2.3*abs(z-coc));
        sum+=at(q)*w;
        weight+=w;
        spin=mul(spin,float2x2(-.73737,.67549,-.67549,-.73737));
    }
    return sum/weight;
}
float4 grade(Screen p):SV_TARGET{
    // The grading target and its reconstructed input are the same size
    // on both backends. Only neighbourhood taps require a linear sampler.
    float3 c=frame.Load(int3(p.pos.xy,0)).rgb;
    [branch] if(aa>0)c=antialias(p.uv,c);
    [branch] if(aperture>0)c=lens(p.uv,c);
    [branch] if(bloom>0){
        float3 glow=light.SampleLevel(linearEdge,p.uv,0).rgb;
        c+=glow*bloom*(1.-.86*c);
    }
    // Treat gain as photographic stops, guarding bright inputs through
    // a soft shoulder. Neutral settings preserve the original pixels.
    [branch] if(gain>1.)c=c*gain/(1.+(gain-1.)*c);
    else c*=gain;
    c=lerp(lum(c).xxx,c,saturation);
    c=(c-.46)*contrast+.46;
    float2 r=p.uv*2.-1.;
    c*=1.-vignette*smoothstep(.27,2.05,dot(r,r));
    return float4(saturate(c),1);
}
)film";
#ifndef FUYA_HLSL_ONLY
private:
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> bright_,horizontal_,vertical_,grade_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> params_;
    void setup(ID3D11Device* d){
        auto compile=[](const char* entry,const char* model){
            ComPtr<ID3DBlob> code,log;
#ifdef FUYA_COMPILED_SCENE
            if(bakedProgram(entry,model,false,code))return code;
#endif
            auto hr=D3DCompile(hlsl,std::strlen(hlsl),"FuyaFilm",nullptr,nullptr,entry,model,
                D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&log);
            if(FAILED(hr))throw std::runtime_error(log?(const char*)log->GetBufferPointer():"Post shader failed");
            return code;
        };
        auto ps=[&](const char* name,ComPtr<ID3D11PixelShader>& shader){
            auto bytes=compile(name,"ps_4_0");
            check(d->CreatePixelShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,&shader),name);
        };
        auto vs=compile("filmVertex","vs_4_0");
        check(d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex_),"Film vertex shader");
        ps("extract",bright_);ps("horizontal",horizontal_);ps("vertical",vertical_);ps("grade",grade_);
        D3D11_SAMPLER_DESC edge{};
        edge.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        edge.AddressU=edge.AddressV=edge.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        edge.MaxLOD=D3D11_FLOAT32_MAX;
        check(d->CreateSamplerState(&edge,&sampler_),"Create film sampler");
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth=48;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&cb,nullptr,&params_),"Create film controls");
    }
public:
    void prepare(ID3D11Device* d,ID2D1DeviceContext* painter,ID3D11Texture2D* scene,
                 FilmFrame& out,UINT w,UINT h,bool glow){
        if(!params_)setup(d);
        out.ensure(d,painter,scene,w,h,glow);
    }
    UINT record(ID3D11DeviceContext* dc,FilmFrame& out,UINT w,UINT h,const studio::PostFX& fx,
               ID3D11ShaderResourceView* depth,float focus,ID3D11ShaderResourceView* reconstructed){
        bool glow=fx.bloom>0;
        auto* filmInput=reconstructed?reconstructed:out.sourceView.Get();
        dc->OMSetBlendState(nullptr,nullptr,0xffffffffu);
        dc->OMSetDepthStencilState(nullptr,0);
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(vertex_.Get(),nullptr,0);
        const float settings[]={1.f/w,1.f/h,std::exp2(.5f*fx.exposure),fx.contrast,
                                fx.saturation,fx.bloom,fx.vignette,fx.antialias,
                                focus,depth?(.0105f*h)*std::clamp((4-focus)*.5f,0.f,1.f):0.f,0,0};
        dc->UpdateSubresource(params_.Get(),0,nullptr,settings,0,0);
        dc->PSSetConstantBuffers(0,1,params_.GetAddressOf());
        dc->PSSetSamplers(0,1,sampler_.GetAddressOf());
        auto pass=[&](ID3D11PixelShader* shader,FilmBuffer& dest,ID3D11ShaderResourceView* input,
                      UINT width,UINT height,ID3D11ShaderResourceView* flare=nullptr){
            D3D11_VIEWPORT view{0,0,float(width),float(height),0,1};
            dc->RSSetViewports(1,&view);
            dc->OMSetRenderTargets(1,dest.target.GetAddressOf(),nullptr);
            ID3D11ShaderResourceView* resources[]={input,flare};
            dc->PSSetShaderResources(0,2,resources);
            dc->PSSetShader(shader,nullptr,0);
            dc->Draw(3,0);
            ID3D11ShaderResourceView* clear[2]{};
            dc->PSSetShaderResources(0,2,clear);
            dc->OMSetRenderTargets(0,nullptr,nullptr);
        };
        if(glow){
            pass(bright_.Get(),out.bloom,filmInput,w/4,h/4);
            pass(horizontal_.Get(),out.temp,out.bloom.view.Get(),w/4,h/4);
            pass(vertical_.Get(),out.bloom,out.temp.view.Get(),w/4,h/4);
        }
        dc->PSSetShaderResources(2,1,&depth);
        pass(grade_.Get(),out.output,filmInput,w,h,glow?out.bloom.view.Get():nullptr);
        depth=nullptr;
        dc->PSSetShaderResources(2,1,&depth);
        return glow?4:1;
    }
};
#endif
