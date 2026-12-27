#pragma once
#include "fuya/surface_graph.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>

namespace studio {
// Keep the swatch independent of the scene renderer's targets, model caches
// and shadow pass. The material evaluator itself is shared with the player.
class SurfacePreview {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> commands;
    Ptr<ID3D11Buffer> program,frame;
    Ptr<ID3D11VertexShader> vs;
    Ptr<ID3D11PixelShader> ps;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<ID3D11ShaderResourceView> view;
    static constexpr UINT side=320;
    static constexpr auto source=R"sh(
cbuffer Swatch : register(b0){ float4 inspect; };
#define TIME inspect.x
struct Pixel{float3 uvPaint,world;};
float3 toLinear(float3 s){
    return lerp(s/12.92,pow(max(0.,(s+.055)/1.055),2.4),step(.04045,s));
}
)sh"
#include "../src/live_material.inl"
R"sh(
float4 previewVS(uint id:SV_VertexID):SV_POSITION{
    return float4(id==1?3:-1,id==2?-3:1,0,1);
}
float4 previewPS(float4 position:SV_POSITION):SV_TARGET{
    const float pi=3.14159265359;
    float2 uv=position.xy/320.;
    float2 q=(uv-.5)*2.34;
    q.y=-q.y;
    uint mode=uint(inspect.z);
    bool ball=mode==0;
    float r2=dot(q,q);
    float3 n=ball?normalize(float3(q,sqrt(max(1e-6,1-r2)))):float3(0,0,1);
    float3 view=float3(0,0,1);
    Pixel p;
    float a=inspect.y;
    float2 turn=float2(n.x*cos(a)+n.z*sin(a),n.z*cos(a)-n.x*sin(a));
    p.world=ball?float3(n.x,n.y,n.z)*1.42:float3(uv,0);
    p.uvPaint=ball?float3(.5+atan2(turn.x,turn.y)/(2*pi),.5-asin(clamp(n.y,-1,1))/pi,0):float3(uv,0);
    float3 base,light;
    float rough,metal,ao;
    liveSurface(p,view,n,base,rough,metal,ao,light);
    if(mode==1)return float4(pow(saturate(base),1/2.2),1);
    if(mode==2)return float4(.5+.5*n,1);
    if(mode==3)return float4(ao,rough,metal,1);
    if(mode==4)return float4(pow(saturate(light),1/2.2),1);
    float3 key=normalize(float3(-.57,.69,.64));
    float3 reflection=reflect(-view,n);
    float3 fill=lerp(float3(.09,.14,.26),float3(.91,.95,1),saturate(n.y*.5+.5));
    float fresnel=pow(saturate(1-dot(n,view)),3);
    float spec=pow(saturate(dot(reflection,key)),lerp(97.,4.,rough));
    float strip=1-smoothstep(.045,.085+rough*.095,abs(reflection.y+.22*reflection.x-.59));
    float3 diffuse=base*(.18+.53*fill+1.16*saturate(dot(n,key)))*(1-.82*metal);
    float3 glossy=lerp(.04,base,metal)*(fill*.54+spec*3.8+1.2*strip)*(1-.65*rough);
    float3 hdr=ao*(diffuse+glossy)+light+float3(.33,.68,1)*fresnel*(.55+.39*n.y);
    float3 col=pow(saturate(1.25*hdr/(1+hdr)),1/2.2);
    if(!ball)return float4(col,1);
    float3 backdrop=lerp(float3(.063,.078,.116),float3(.20,.26,.36),saturate(.58-q.y*.5-r2*.22));
    backdrop*=1-.75*exp(-6*q.x*q.x-125*(q.y+.96)*(q.y+.96));
    return float4(lerp(col,backdrop,smoothstep(.992,1.006,r2)),1);
}
)sh";
    bool create(ID3D11Device* d){
        Ptr<ID3DBlob> vertex,pixel;
        auto compile=[](const char* name,const char* profile,ID3DBlob** blob){
            return SUCCEEDED(D3DCompile(source,std::strlen(source),"FuyaMaterialPreview",nullptr,nullptr,
                name,profile,D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,blob,nullptr));
        };
        if(!compile("previewVS","vs_4_0",&vertex)||!compile("previewPS","ps_4_0",&pixel))return false;
        if(FAILED(d->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs))||
           FAILED(d->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps))||
           FAILED(d->CreateDeferredContext(0,&commands)))return false;
        D3D11_BUFFER_DESC desc{};
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        desc.ByteWidth=sizeof(fuya::studio::LiveShader);
        if(FAILED(d->CreateBuffer(&desc,nullptr,&program)))return false;
        desc.ByteWidth=16;
        if(FAILED(d->CreateBuffer(&desc,nullptr,&frame)))return false;
        D3D11_TEXTURE2D_DESC texture{};
        texture.Width=texture.Height=side;texture.ArraySize=texture.MipLevels=texture.SampleDesc.Count=1;
        texture.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        texture.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        Ptr<ID3D11Texture2D> output;
        return SUCCEEDED(d->CreateTexture2D(&texture,nullptr,&output))&&
            SUCCEEDED(d->CreateRenderTargetView(output.Get(),nullptr,&target))&&
            SUCCEEDED(d->CreateShaderResourceView(output.Get(),nullptr,&view));
    }
public:
    ID3D11ShaderResourceView* draw(ID3D11Device* d,const fuya::studio::SurfaceGraph& graph,
                                   float seconds,float angle,int mode){
        if(!d)return nullptr;
        if(device.Get()!=d){
            *this={};device=d;
            if(!create(d))return nullptr;
        }
        if(!view)return nullptr;
        auto constants=fuya::studio::compileSurface(graph);
        const float inspect[]{seconds,angle,float(mode),0};
        commands->UpdateSubresource(frame.Get(),0,nullptr,inspect,0,0);
        commands->UpdateSubresource(program.Get(),0,nullptr,&constants,0,0);
        commands->PSSetConstantBuffers(0,1,frame.GetAddressOf());
        commands->PSSetConstantBuffers(2,1,program.GetAddressOf());
        D3D11_VIEWPORT viewport{0,0,float(side),float(side),0,1};
        commands->RSSetViewports(1,&viewport);
        commands->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
        commands->VSSetShader(vs.Get(),nullptr,0);
        commands->PSSetShader(ps.Get(),nullptr,0);
        commands->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->Draw(3,0);
        Ptr<ID3D11CommandList> list;
        if(FAILED(commands->FinishCommandList(FALSE,&list)))return nullptr;
        Ptr<ID3D11DeviceContext> immediate;
        d->GetImmediateContext(&immediate);
        immediate->ExecuteCommandList(list.Get(),TRUE);
        return view.Get();
    }
};
} // namespace studio
