// The pass records on a deferred context so it never depends on the current
// Direct2D / ImGui pipeline. A resolved BGRA texture is its only public output.
namespace spatial {
using namespace DirectX;
using studio::Mesh3D;
using studio::Object3D;
using studio::Role3D;
using studio::V3;
using studio::Vertex3D;
using studio::GltfVertex;
constexpr auto source=R"sh(
struct PointLight {float4 centrePower,axisCone,rgbInvRange2;};
cbuffer Camera : register(b0) {
    row_major float4x4 viewProj, shadowVP;
    float4 eyeTime, sunLight, rightRay, upRay, fwdTheme;
    float4 scene; // local light count, terrain mode, inverse shadow map size
    PointLight lights[16];
};
cbuffer Surface : register(b1){
    uint flags;
    float normalScale,occlusionStrength,alphaCutoff;
    float repeatUV;
    float3 reserve;
};
Texture2D<float> occlusion : register(t0);
Texture2D<float4> albedoTex : register(t1);
Texture2D<float4> normalTex : register(t2);
Texture2D<float4> metalRoughTex : register(t3);
Texture2D<float4> aoTex : register(t4);
Texture2D<float4> emissiveTex : register(t5);
SamplerState tile : register(s1);
SamplerComparisonState shadowFilter : register(s0);
#define THEME fwdTheme.w
#define TIME eyeTime.w
#define EYE eyeTime.xyz
#define SUN sunLight.xyz
#define ADVENTURE (upRay.w > .5)
#define VALLEY (scene.y > .5)

struct Vertex {
    float3 p: POSITION;
    float3 n: NORMAL;
    float4 tint: COLOR;
    float3 pbr: MATERIAL;
    float2 uv: TEXCOORD0;
    float4 x: INST0; float4 y: INST1; float4 z: INST2;
    float4 base: INST3;
    float4 params: INST4;
    float4 surface: INST5;
#ifdef SKIN
    uint4 joints: BLENDINDICES0;
    float4 weights: BLENDWEIGHT0;
#endif
};
struct Pixel {
    float4 pos: SV_POSITION;
    float3 world: POSITION;
    float3 norm: NORMAL;
    float3 local: TEXCOORD0;
    float4 base: TEXCOORD1;
    nointerpolation float4 params: TEXCOORD2;
    nointerpolation float2 material: TEXCOORD3;
    float3 uvPaint: TEXCOORD4;
};
#ifdef SKIN
Buffer<float4> bones : register(t6);
#endif
// Bind geometry is immutable. Each instance selects its own contiguous
// palette of affine transforms and inverse-transpose normal transforms.
void deform(inout Vertex v){
#ifdef SKIN
    float3 p=0, n=0;
    [unroll] for(int j=0;j<4;++j){
        float w=v.weights[j];
        if(w>0){
            uint a=(uint(v.surface.w)+v.joints[j])*8;
            p+=w*(v.p.x*bones[a].xyz + v.p.y*bones[a+1].xyz + v.p.z*bones[a+2].xyz + bones[a+3].xyz);
            n+=w*(v.n.x*bones[a+4].xyz + v.n.y*bones[a+5].xyz + v.n.z*bones[a+6].xyz);
        }
    }
    v.p=p;
    v.n=n;
#endif
}
float3 worldPos(Vertex v){
    float4 q=float4(v.p,1);
    return float3(dot(q,v.x),dot(q,v.y),dot(q,v.z));
}
struct Depth {float4 pos:SV_POSITION;float2 uv:TEXCOORD0;};
Depth shadowVS(Vertex v){
    deform(v);
    Depth d;
    d.pos=mul(float4(worldPos(v),1),shadowVP);
    d.uv=v.uv;
    return d;
}
void cutoutPS(Depth p){clip(albedoTex.Sample(tile,p.uv*repeatUV).a-alphaCutoff);}
Pixel worldVS(Vertex v){
    deform(v);
    Pixel p;
    p.uvPaint=float3(v.uv,v.pbr.z);
    float3x3 m=float3x3(v.x.xyz,v.y.xyz,v.z.xyz);
    float3x3 t=transpose(m);
    float3 sq=float3(dot(t[0],t[0]),dot(t[1],t[1]),dot(t[2],t[2]));
    p.norm=normalize(mul(m,v.n/max(sq,.000001)));
    p.local=v.p;
    p.base=float4(v.base.rgb*v.tint.bgr,v.base.w);
    p.params=v.params;
    p.material=v.surface.xy;
    if(v.surface.z>.5){
        // glTF material factors stay with the primitive through every pose.
        p.material.x=v.pbr.x;
        p.params.y=v.pbr.y;
        p.params.x+=v.pbr.z;
    }
    p.world=worldPos(v);
    p.pos=mul(float4(p.world,1),viewProj);
    return p;
}
struct SkyVertex{float4 pos: SV_POSITION; float3 ray: TEXCOORD0;};
SkyVertex skyVS(uint id: SV_VertexID){
    SkyVertex v;
    float2 p=float2(id==2?3:-1,id==1?3:-1);
    v.pos=float4(p,1,1);
    v.ray=fwdTheme.xyz+rightRay.xyz*p.x+upRay.xyz*p.y;
    return v;
}
float hash(float2 p) {
    float3 q=frac(float3(p.xyx)*float3(.1031,.103,.0973));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float noise(float2 p) {
    float2 i=floor(p), f=frac(p);
    f=f*f*(3.-2.*f);
    return lerp(lerp(hash(i),hash(i+float2(1,0)),f.x),
                lerp(hash(i+float2(0,1)),hash(i+1),f.x),f.y);
}
float cloud(float2 p){
    float v=.53*noise(p);
    p=mul(float2x2(1.68,1.25,-1.25,1.68),p);
    v+=.27*noise(p);
    p=mul(float2x2(1.68,1.25,-1.25,1.68),p);
    return v+.14*noise(p)+.06*noise(p*2.05);
}
float3 palette(float3 day,float3 dusk,float3 night) {
    return THEME<.5?day:THEME<1.5?dusk:night;
}
float3 haze(){
    return palette(float3(.633,.851,.991),float3(1,.678,.56),float3(.228,.32,.56));
}
float4 skyPS(SkyVertex v):SV_TARGET{
    float3 d=normalize(v.ray);
    float3 sky=palette(float3(.125,.52,.823),float3(.343,.219,.561),float3(.024,.044,.161));
    float3 lower=palette(float3(.11,.418,.69),float3(.323,.193,.48),float3(.038,.065,.179));
    float3 white=palette(float3(1,1,.965),float3(1,.787,.583),float3(.299,.486,.7));
    float horizon=exp2(-abs(d.y)*4.2);
    float3 c=lerp(d.y<0?lower:sky,haze(),horizon);
    float3 sunDir=ADVENTURE?SUN:normalize(float3(-.43,.12,.82));
    float alignment=max(dot(d,sunDir),0.);
    c+=white*(.3*pow(alignment,14)+.45*pow(alignment,140)+smoothstep(.9975,.9985,alignment));
    // Cloud banks under the ruins, scrolling more slowly with increasing depth.
    float2 q=(d.xz/max(.16,abs(d.y)+.16))*3.55+EYE.xz*.04;
    q.x+=TIME*.021;
    float h=cloud(q+float2(.7,3.72));
    float mist=cloud(q*1.87-float2(TIME*.034,1.8)+h*1.25);
    float edge=smoothstep(.29,.69,h);
    float crest=smoothstep(.48,.81,mist*.66+h*.45);
    float cold=THEME>1.5?.53:1.;
    c=lerp(c,haze(),cold*edge*.58);
    c=lerp(c,white,cold*crest*.78);
    if(THEME>1.5){
        float2 sp=(d.xz/max(.17,1.+abs(d.y)))*250;
        float star=hash(floor(sp));
        c+=step(.989,star)*pow(saturate(1.-length(frac(sp)-.5)*2),2)*(.64+.36*sin(star*5050+TIME*1.3));
    }
    if(ADVENTURE){
        float x=atan2(d.x,d.z);
        float2 curve=float2(cos(x),sin(x));
        float3 mistColor=palette(float3(.97,.94,.807),float3(1,.63,.401),float3(.27,.445,.772));
        float edgeFade=exp(-5*abs(d.y));
        c=lerp(c,mistColor,.55*edgeFade);
        // Three layers of mountains. Sample a circular domain for a seamless panorama.
        [unroll]for(int j=0;j<3;++j){
            float2 seed=curve*(5.7+j*2.2)+7.31*j+14;
            float ridge=1.-abs(noise(seed)-.52)*1.8;
            float altitude=(VALLEY?.089:.084)-.083*j+(VALLEY?.233:.183)*ridge*ridge+.053*noise(seed*5.23)+.032*noise(seed*10.4)-.116;
            float snow=smoothstep(.006,.08,altitude-.095+.055*j+noise(seed*17)*.057);
            float back=smoothstep(.003,.009,altitude-d.y);
            float fog=saturate(.18+max(.0,altitude-d.y)*4.85);
            float3 rock=palette(float3(.214,.407,.554),float3(.343,.26,.44),float3(.044,.09,.205));
            rock=lerp(rock,white,snow*(VALLEY?.56:.35));
            c=lerp(c,lerp(rock,mistColor,.7-.19*j),back*(1-fog));
        }
        float sunset=max(0.,dot(d,normalize(float3(-.53,.185,.87))));
        c+=white*pow(sunset,15.5)*.224;
        c=lerp(c,float3(.75,.898,.937),.09*edgeFade*(THEME>1.5?0:1));
    }
    c+=(hash(v.pos.xy)-.5)/255;
    return float4(c,1);
}
float visibility(float3 p,float3 n,float NoL){
    float3 q=mul(float4(p+.016*n,1),shadowVP).xyz;
    float2 uv=q.xy*float2(.5,-.5)+.5;
    if(any(abs(q.xy)>.99)||q.z<=0||q.z>=1)return 1;
    float z=q.z-.00029-.00025*(1.-NoL);
    float s=.75*scene.z;
    return .25*(occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(-s,s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(s,s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(-s,-s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(s,-s),z));
}
)sh"
#include "pbr.inl"
R"sh(
float4 worldPS(Pixel p):SV_TARGET{
    float3 n=normalize(p.norm);
    float3 V=normalize(EYE-p.world);
    float dist=length(EYE-p.world);
    float3 base=p.base.rgb;
    float3 q=p.local;
    int mat=(int)p.base.a;
    float emission=p.params.x,rough=p.params.y;
    float nl=saturate(dot(n,SUN)),nv=saturate(dot(n,V));
    if(flags!=0||scene.x>0||ADVENTURE||mat>=10||p.material.x>.0001||p.material.y>.0001)
        return pbrShade(p,n,V,dist,base,q,mat,emission,rough);
    float lit=mat==5?1:visibility(p.world,n,nl);
    float fresnel=pow(1-nv,3);
    float3 extra=0;
    float2 uv=p.world.xz;
    if(mat==1){ // weathered tile, fine grout and a lighter chamfer on its sun-facing edge
        float2 scale=max(float2(1,1),float2(floor(p.params.w/1000),fmod(p.params.w,1000)));
        float2 t=(q.xz+.5)*scale;
        float2 f=frac(t);
        float2 aa=clamp(fwidth(t),.002,.22);
        float2 gap=1.-smoothstep(.002,.009+aa,min(f,1-f));
        float seam=max(gap.x,gap.y);
        float random=hash(floor(t));
        base*=.788+.152*random+.083*noise(uv*2.2);
        base*=1.-.29*seam;
        base+=.081*max(1.-smoothstep(.009,.045+aa.x,f.x),1.-smoothstep(.009,.045+aa.y,1.-f.y));
        float edge=max(abs(q.x),abs(q.z));
        base+=float3(.22,.22,.134)*smoothstep(.476,.5,edge);
        float2 border=(.5-abs(q.xz))*scale;
        float trim=1.-smoothstep(.008,.037,abs(min(border.x,border.y)-.111));
        float corner=abs(border.x+border.y-.615);
        float inlay=(1.-smoothstep(.004,.032,corner))*step(.111,min(border.x,border.y));
        base=lerp(base,float3(.85,.979,.8),max(inlay*.615,trim*.58));
        base*=.81+.19*saturate(n.y);
    }else if(mat==2){
        float2 w=float2(uv.x+uv.y,p.world.y);
        base*=.84+.25*noise(w*2);
        base*=.89+.135*noise(w*13);
        base+=.06*smoothstep(.44,.5,abs(q.y));
    }else if(mat==3){ // glazed shell with wraparound visor and two emissive eyes
        float lat=q.y-.07;
        float belt=1-smoothstep(.166,.178,abs(lat));
        float rim=1-smoothstep(.006,.022,abs(abs(lat)-.186));
        float2 e=float2(abs(q.x)-.127,lat);
        float blink=1.+3.*smoothstep(.967,1.,cos(TIME*1.734));
        float eyes=1-smoothstep(.033,.054,length(float2(e.x,e.y*.55*blink)));
        base=lerp(base*float3(.812,.874,.937),float3(.019,.063,.124),belt);
        rough=.125;
        extra=float3(.051,.82,1)*(rim*.86+eyes*1.6*step(q.z,0)+fresnel*.52);
        extra+=float3(.05,.24,.42)*belt;
    }else if(mat==4){
        base*=.57+.56*frac(n.x*.47+n.z*.23+.31);
        extra=base*(.32*fresnel+.2*max(q.y+.36,0));
    }else if(mat==6){
        float beam=smoothstep(.4,.49,abs(q.x)) + smoothstep(.4,.49,abs(q.z));
        float stripe=smoothstep(.42,.54,frac((uv.x+uv.y)*.9));
        base=lerp(base,float3(1,.591,.181),stripe*.75*saturate(beam));
    }else if(mat==9){
        float d=abs(abs(q.z+.04)+abs(q.x)*.75-.271);
        extra+=float3(.61,.95,1)*(1-smoothstep(.018,.038,d))*saturate(n.y);
    }
    float3 ambient=lerp(float3(.315,.353,.488),float3(.584,.678,.799),saturate(n.y*.56+.55));
    ambient*=palette(float3(.91,.967,1),float3(.867,.701,.898),float3(.526,.626,.81));
    float3 sunColor=palette(float3(1,.882,.713),float3(1,.614,.342),float3(.476,.624,.875));
    float3 light=sunColor*sunLight.w*lit;
    float3 h=SUN+V;
    float spec=pow(saturate(dot(h,n)*rsqrt(max(dot(h,h),.000001))),lerp(118.,8.,rough));
    float3 c=base*(ambient+light*.552*nl);
    c+=spec*light*(1-rough)*.71+fresnel*.163*float3(.64,.84,1);
    c+=base*emission+extra;
    // Compress specular highlights without flattening albedo variations.
    float3 shoulder=max(c-.802,0.);
    c=min(c,.802)+shoulder/(1+shoulder*4.5);
    if(p.params.z>.5)c=lerp(c,float3(1,.684,.181),.245+fresnel*.734);
    float fog=mat==5?min(.9,.352+dist*.0083):1-exp2(-max(0.,dist-rightRay.w)*.022);
    c=lerp(c,haze(),fog);
    return float4(c,1);
}
float4 auraPS(Pixel p):SV_TARGET{
    float2 q=p.local.xy;
    float t=saturate(1-4*dot(q,q));
    float a=t*t*t*p.params.x;
    return float4(p.base.rgb*a,0);
}
)sh";

using Triangles=std::vector<Vertex3D>;
V3 normal(V3 v){
    float f=std::hypot(v.x,v.y,v.z);
    return f>1e-7f?v*(1.f/f):V3{0,1,0};
}
V3 cross(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
void facet(Triangles& result,V3 a,V3 b,V3 c){
    V3 n=normal(cross(b-a,c-a));
    for(V3 p:{a,b,c})result.push_back({p,n});
}
template<typename Sample>
void tessellate(Triangles& result,int columns,int rows,Sample at){
    for(int y=0;y<rows;y++)for(int x=0;x<columns;x++){
        auto a=at(x,y),b=at(x+1,y),c=at(x+1,y+1),d=at(x,y+1);
        result.insert(result.end(),{a,b,c,a,c,d});
    }
}
constexpr int aura=7, rock=8;
Triangles shape(int id){
    Triangles result;
    if(id==int(Mesh3D::Box)){
        for(V3 n:std::array<V3,6>{{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}}){
            V3 u=n.x?V3{0,0,1}:V3{1,0,0};
            V3 v=cross(n,u);
            tessellate(result,3,3,[&](int i,int j)->Vertex3D{
                constexpr float t[4]={-.5f,-.475f,.475f,.5f};
                V3 p=n*.5f+u*t[i]+v*t[j];
                auto cap=[](float x){return std::clamp(x,-.475f,.475f);};
                V3 inset{cap(p.x),cap(p.y),cap(p.z)};
                V3 edge=normal(p-inset);
                return {inset+edge*.025f,edge};
            });
        }
    }else if(id==int(Mesh3D::Sphere)){
        tessellate(result,32,20,[](int i,int j)->Vertex3D{
            float a=float(i)*XM_2PI/32,b=float(j)*XM_PI/20-XM_PIDIV2;
            V3 n{std::sin(a)*std::cos(b),std::sin(b),std::cos(a)*std::cos(b)};
            return {n*.5f,n};
        });
    }else if(id==int(Mesh3D::Ring)){
        tessellate(result,48,10,[](int i,int j)->Vertex3D{
            float a=float(i)*XM_2PI/48,b=float(j)*XM_2PI/10;
            V3 r{std::cos(a),std::sin(a),0};
            V3 n=r*std::cos(b)+V3{0,0,std::sin(b)};
            return {r*.438f+n*.062f,n};
        });
    }else if(id==9){
        for(int i=0;i<6;i++){
            float a=float(i)*XM_2PI/6;
            V3 d{std::cos(a),0,std::sin(a)},v{d.z*.073f,0,-d.x*.073f};
            facet(result,d*.102f-v,d*.102f+v,d*.396f+V3{0,.564f+.082f*i,0});
        }
    }else if(id==aura){
        tessellate(result,1,1,[](int x,int y)->Vertex3D{
            return {{float(x)-.5f,float(y)-.5f,0},{0,0,1}};
        });
    }else{
        int edges=id==int(Mesh3D::Cylinder)?24:id==int(Mesh3D::Pyramid)?4:6;
        for(int i=0;i<edges;i++){
            float a=float(i)*XM_2PI/edges,b=float(i+1)*XM_2PI/edges;
            V3 p{std::sin(a)*.5f,0,std::cos(a)*.5f},q{std::sin(b)*.5f,0,std::cos(b)*.5f};
            const V3 hi{0,.5f,0},lo{0,-.5f,0};
            if(id==int(Mesh3D::Crystal)){
                V3 l{0,-.115f,0},h{0,.168f,0};
                facet(result,p+l,q+l,q*.88f+h);facet(result,q*.88f+h,p*.88f+h,p+l);
                facet(result,p*.88f+h,q*.88f+h,hi);facet(result,q+l,p+l,lo);
            }else if(id==int(Mesh3D::Pyramid)){
                facet(result,p+lo,q+lo,hi);facet(result,q+lo,p+lo,lo);
            }else{
                float r=id==rock?.338f:1.f;
                facet(result,p*r+lo,q*r+lo,q+hi);facet(result,q+hi,p+hi,p*r+lo);
                facet(result,q*r+lo,p*r+lo,lo);facet(result,p+hi,q+hi,hi);
            }
        }
    }
    return result;
}
struct Lamp {
    XMFLOAT4 centrePower,axisCone,rgbInvRange2;
};
constexpr unsigned shadowSize=1280;
struct Camera {
    XMFLOAT4X4 viewProj{},shadowVP{};
    XMFLOAT4 eyeTime{},sunLight{},rightRay{},upRay{},forward{};
    XMFLOAT4 scene{};
    std::array<Lamp,16> lights{};
    XMMATRIX billboard{XMMatrixIdentity()};
};
constexpr unsigned cameraBytes=offsetof(Camera,billboard);
float pulse(const Object3D& o,float time){
    return o.pulse>0?1.f+.25f*std::sin(time*o.pulse*XM_2PI+o.id*2.31f):1.f;
}
void gatherLights(Camera& data,const studio::Space& space,float time){
    std::vector<std::pair<float,const Object3D*>> visible;
    for(auto& o:space.objects)if(o.visible&&o.role==Role3D::Light&&o.intensity>0&&o.radius>0){
        auto delta=o.pos-space.camera.target;
        float sq=delta.x*delta.x+delta.z*delta.z+delta.y*delta.y;
        visible.emplace_back(sq,&o);
    }
    size_t count=std::min(visible.size(),data.lights.size());
    std::partial_sort(visible.begin(),visible.begin()+count,visible.end(),
       [](auto& a,auto& b){return a.first<b.first;});
    for(size_t i=0;i<count;++i){
        auto& o=*visible[i].second;
        auto& lamp=data.lights[i];
        studio::Camera3D axis;
        axis.yaw=o.rotation.y;axis.pitch=o.rotation.x;
        auto d=studio::viewForward(axis);
        lamp.centrePower={o.pos.x,o.pos.y,o.pos.z,o.intensity*4.3f*pulse(o,time)};
        lamp.axisCone={d.x,d.y,d.z,o.cone>0?std::cos(XMConvertToRadians(o.cone)):-1.f};
        auto linear=[&](int n){return std::pow(float((o.color>>n)&255u)/255.f,2.2f);};
        lamp.rgbInvRange2={linear(16),linear(8),linear(0),1.f/(o.radius*o.radius)};
    }
    data.scene={float(count),space.terrain.valid()?1.f:0.f,1.f/shadowSize,0};
}
Camera cameraFor(const studio::Space& space,float time,float aspect){
    const auto& cam=space.camera;
    V3 eye=studio::eyePoint(cam),d=studio::viewForward(cam);
    auto point=[](V3 p){return XMVectorSet(p.x,p.y,p.z,1);};
    auto dir=[](V3 v){return XMVectorSet(v.x,v.y,v.z,0);};
    // Build right from yaw so an overhead editor camera stays well-defined.
    float yaw=XMConvertToRadians(cam.yaw);
    V3 right{std::cos(yaw),0,-std::sin(yaw)},up=cross(d,right);
    float fov=XMConvertToRadians(std::clamp(cam.fov,10.f,140.f));
    float cot=std::tan(fov*.5f);
    V3 sun=normal(space.sun); // Zero-length input falls back to vertical light.
    auto view=XMMatrixLookToLH(point(eye),dir(d),dir(up));
    auto proj=XMMatrixPerspectiveFovLH(fov,aspect,.075f,space.terrain.valid()?880.f:260.f);
    auto lightUp=std::abs(sun.y)>.985f?V3{1,0,0}:V3{0,1,0};
    auto light=XMMatrixLookAtLH(point(cam.target+sun*74),point(cam.target),dir(lightUp));
    float extent=std::clamp(1.8f*cam.distance,26.f,99.f);
    Camera data;
    XMStoreFloat4x4(&data.viewProj,view*proj);
    XMStoreFloat4x4(&data.shadowVP,light*XMMatrixOrthographicLH(extent,extent,1.f,151.f));
    data.eyeTime={eye.x,eye.y,eye.z,time};
    data.sunLight={sun.x,sun.y,sun.z,space.light};
    data.rightRay={right.x*cot*aspect,right.y*cot*aspect,right.z*cot*aspect,cam.distance+6};
    data.upRay={up.x*cot,up.y*cot,up.z*cot,space.adventure?1.f:0.f};
    data.forward={d.x,d.y,d.z,float(space.theme)};
    gatherLights(data,space,time);
    data.billboard=XMMATRIX(dir(right),dir(up),dir(d),XMVectorSet(0,0,0,1));
    return data;
}
struct Instance {
    XMFLOAT4 x,y,z,base,params,surface;
};
// Linear and sRGB variants cannot share an SRV or a mip chain. Entries stay
// alive for both editor views, with content comparison once per view.
struct MapPool {
    struct Texture {
        std::string bytes;
        ComPtr<ID3D11ShaderResourceView> view;
        unsigned seen{};
        size_t bytesOnGpu{};
    };
    std::map<std::string,Texture> textures;
    ComPtr<IWICImagingFactory> wic;
    ID3D11Device* device{};
    ID3D11DeviceContext* commands{};
    size_t used{};
    unsigned serial{};
    void begin(ID3D11Device* d,ID3D11DeviceContext* dc){
        device=d;commands=dc;++serial;
        std::erase_if(textures,[&](const auto& pair){
            auto& t=pair.second;
            if(serial-t.seen<=2)return false;
            used-=t.bytesOnGpu;
            return true;
        });
    }
    ID3D11ShaderResourceView* get(std::string key,const std::string& bytes,bool srgb){
        if(bytes.empty())return nullptr;
        key.insert(key.begin(),srgb?'s':'l');
        auto& t=textures[key];
        if(t.seen==serial)return t.view.Get();
        t.seen=serial;
        if(t.bytes==bytes)return t.view.Get();
        used-=t.bytesOnGpu;
        t.view.Reset();t.bytesOnGpu=0;t.bytes=bytes;
        if(!wic)check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
               IID_PPV_ARGS(&wic)),"Create material image decoder");
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> bitmap;
        ComPtr<IWICFormatConverter> rgb;
        check(wic->CreateStream(&stream),"Create material stream");
        if(FAILED(stream->InitializeFromMemory((BYTE*)t.bytes.data(),DWORD(bytes.size())))||
           FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))||
           FAILED(decoder->GetFrame(0,&bitmap)))return nullptr;
        UINT w=0,h=0;
        if(FAILED(bitmap->GetSize(&w,&h))||!w||!h||w>4096||h>4096)return nullptr;
        const size_t bytesNeeded=(size_t(w)*h*16+2)/3;
        if(used+bytesNeeded>size_t(384)*1024*1024){
            // May be a transient overlap between two projects.
            t.bytes.clear();return nullptr;
        }
        check(wic->CreateFormatConverter(&rgb),"Create material converter");
        if(FAILED(rgb->Initialize(bitmap.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                  nullptr,0,WICBitmapPaletteTypeCustom)))return nullptr;
        std::vector<BYTE> rgba(w*h*4);
        if(FAILED(rgb->CopyPixels(nullptr,w*4,UINT(rgba.size()),rgba.data())))return nullptr;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> tex;
        check(device->CreateTexture2D(&desc,nullptr,&tex),"Create material texture");
        check(device->CreateShaderResourceView(tex.Get(),nullptr,&t.view),"Create material view");
        commands->UpdateSubresource(tex.Get(),0,nullptr,rgba.data(),w*4,0);
        commands->GenerateMips(t.view.Get());
        used+=bytesNeeded;t.bytesOnGpu=bytesNeeded;
        return t.view.Get();
    }
    ID3D11ShaderResourceView* projectMap(const studio::Project& p,const std::string& key,bool srgb){
        auto* a=key.empty()?nullptr:p.asset(key);
        return a&&a->kind==studio::Kind::Image?get(key,a->data,srgb):nullptr;
    }
};
struct Surface {
    UINT flags{};
    float normalScale{1},occlusion{1},alphaCutoff{};
    float uvScale{1},pad[3]{};
    bool operator==(const Surface&) const=default;
};
struct Section {
    UINT first{},count{};
    Surface surface;
    std::array<ID3D11ShaderResourceView*,5> maps{};
    void bind(UINT i,ID3D11ShaderResourceView* srv){
        if(srv){surface.flags|=1u<<i;maps[i]=srv;}
    }
    void overrides(MapPool& cache,const studio::Project& p,const Object3D& o){
        surface.uvScale=o.uvScale;
        bind(0,cache.projectMap(p,o.albedoMap,true));
        bind(1,cache.projectMap(p,o.normalMap,false));
        bind(2,cache.projectMap(p,o.metalRoughMap,false));
        bind(3,cache.projectMap(p,o.aoMap,false));
        bind(4,cache.projectMap(p,o.emissiveMap,true));
    }
};
bool painted(const Object3D& o){
    return !o.albedoMap.empty()||!o.normalMap.empty()||!o.metalRoughMap.empty()||
           !o.aoMap.empty()||!o.emissiveMap.empty();
}
struct Mesh {
    ComPtr<ID3D11Buffer> geometry;
    unsigned vertices{},start{};
    bool skin{};
    std::vector<Instance> batch;
    std::vector<Section> sections;
    void upload(ID3D11Device* device,const Triangles& sourceData){
        std::vector<GltfVertex> packed;
        packed.reserve(sourceData.size());
        for(auto& v:sourceData){
            auto n=v.normal,p=v.pos;
            // Primitive and OBJ meshes use a dominant-face projection.
            float u=std::abs(n.x)>.707f?-p.z:p.x;
            float w=std::abs(n.y)>.707f?p.z:-p.y;
            GltfVertex vertex{p,n};vertex.u=u+.5f;vertex.v=w+.5f;
            packed.push_back(vertex);
        }
        upload(device,packed);
    }
    template<typename Vertex>
    void upload(ID3D11Device* device,const std::vector<Vertex>& sourceData){
        if(sourceData.empty())return;
        D3D11_BUFFER_DESC desc{};
        desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.ByteWidth=UINT(sourceData.size()*sizeof(Vertex));
        desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{sourceData.data(),0,0};
        check(device->CreateBuffer(&desc,&init,&geometry),"Upload 3D mesh");
        vertices=unsigned(sourceData.size());
        skin=sizeof(Vertex)==sizeof(studio::GltfSkinVertex);
    }
};
struct Model {
    std::string bytes;
    Mesh mesh;
    studio::GltfModel imported;
    bool used{};
    void ranges(MapPool& cache,const std::string& name){
        mesh.sections.clear();
        if(imported.images.empty())return;
        for(auto& p:imported.parts){
            Section s;
            s.first=p.first;s.count=p.count;
            s.surface.normalScale=p.normalScale;s.surface.occlusion=p.occlusion;
            s.surface.alphaCutoff=p.alphaCutoff;
            for(unsigned i=0;i<p.maps.size();++i){
                auto id=p.maps[i];
                if(id<0||id>=int(imported.images.size()))continue;
                s.bind(i,cache.get(name+"/"+std::to_string(id),imported.images[id],i==0||i==4));
            }
            // Concatenate adjacent ranges that differ only in vertex factors.
            if(!mesh.sections.empty()){
                auto& last=mesh.sections.back();
                if(last.surface==s.surface&&last.maps==s.maps&&last.first+last.count==s.first){
                    last.count+=s.count;continue;
                }
            }
            mesh.sections.push_back(s);
        }
    }
};
struct DrawList{
    std::array<Mesh,10> primitives;
    std::map<std::string,Model> models;
    std::vector<Mesh*> batches;
    MapPool images;
    Mesh ground;
    studio::Terrain cached;
    std::vector<studio::GltfBone> stream,palette;
    // Repeated scenery with identical map bindings shares a single draw.
    using MaterialKey=std::tuple<std::uintptr_t,float,std::array<std::string,5>>;
    std::map<MaterialKey,Mesh> overrides;
    unsigned instances{},paletteBase{},skinned{};
    void begin(ID3D11Device* device,ID3D11DeviceContext* commands){
        images.begin(device,commands);
        for(int i=0;i<int(primitives.size());i++){
            auto& m=primitives[i];
            if(!m.geometry&&i!=int(Mesh3D::Model))m.upload(device,shape(i));
            m.batch.clear();
        }
        std::erase_if(models,[](const auto& pair){return !pair.second.used;});
        for(auto& [_,m]:models){m.mesh.batch.clear();m.used=false;}
        batches.clear();stream.clear();overrides.clear();ground.batch.clear();
        instances=skinned=paletteBase=0;
    }
    Mesh& lookup(ID3D11Device* device,const studio::Project& project,const Object3D& item,float time){
        if(item.shape==Mesh3D::Pilot)return primitives[unsigned(Mesh3D::Sphere)];
        if(item.shape!=Mesh3D::Model){
            auto index=unsigned(item.shape);
            return primitives[index<=unsigned(Mesh3D::Pyramid)?index:0];
        }
        if(auto* asset=project.asset(item.mesh)){
            auto& m=models[item.mesh];
            if(!m.used&&m.bytes!=asset->data){
                m.mesh={};m.imported={};
                m.bytes=asset->data;
                std::string error;
                if(studio::gltfName(item.mesh)){
                    if(studio::parseGltf(m.bytes,m.imported,error)){
                        if(!m.imported.clips.empty()||m.imported.joints){
                            std::vector<studio::GltfSkinVertex> bind;
                            studio::gltfSkin(m.imported,bind);
                            m.mesh.upload(device,bind);
                        }else{
                            std::vector<GltfVertex> vertices;
                            studio::sampleGltf(m.imported,{},0,vertices);
                            m.mesh.upload(device,vertices);
                        }
                    }
                }else{
                    Triangles vertices;
                    if(studio::parseObj(m.bytes,vertices,error))m.mesh.upload(device,vertices);
                }
            }
            if(!m.used)m.ranges(images,item.mesh);
            m.used=true;
            if(m.mesh.geometry&&m.mesh.skin){
                using M=decltype(item.motion);
                studio::GltfBlend state;
                state.clip=item.clip;
                if(state.clip.empty()&&!m.imported.clips.empty())state.clip=m.imported.clips.front().name;
                state.time=(item.animTime<0?time:item.animTime)*item.animationSpeed;
                state.loop=item.animTime<0||(item.motion!=M::Death&&item.motion!=M::Hit&&item.motion!=M::Attack);
                state.previous=item.previousClip;
                state.previousTime=item.previousTime*item.animationSpeed;
                state.previousLoop=state.previous!="death"&&state.previous!="hit"&&state.previous!="attack";
                state.blend=item.blend;
                if(!studio::gltfPalette(m.imported,state,palette)||palette.empty()||
                   stream.size()+palette.size()>524288)return primitives[0];
                paletteBase=UINT(stream.size());
                stream.insert(stream.end(),palette.begin(),palette.end());
            }
            if(m.mesh.geometry)return m.mesh;
        }
        return primitives[0];
    }
    Mesh& surface(Mesh& sourceMesh,const studio::Project& p,const Object3D& item){
        if(!painted(item)&&(item.uvScale==1||sourceMesh.sections.empty()))return sourceMesh;
        auto [it,added]=overrides.try_emplace(MaterialKey{
            reinterpret_cast<std::uintptr_t>(sourceMesh.geometry.Get()),item.uvScale,
            {item.albedoMap,item.normalMap,item.metalRoughMap,item.aoMap,item.emissiveMap}});
        auto& result=it->second;
        if(!added)return result;
        result.geometry=sourceMesh.geometry;result.vertices=sourceMesh.vertices;
        result.skin=sourceMesh.skin;result.sections=sourceMesh.sections;
        if(result.sections.empty())result.sections.emplace_back().count=result.vertices;
        for(auto& sec:result.sections)sec.overrides(images,p,item);
        return result;
    }
    void terrain(ID3D11Device* d,const studio::Project& project,const studio::Terrain& t){
        if(!t.valid())return;
        if(!ground.geometry||cached!=t){
            cached=t;ground={};
            std::vector<GltfVertex> grid(t.heights.size());
            for(int z=0;z<t.n;++z)for(int x=0;x<t.n;++x){
                auto i=z*t.n+x;
                auto& vert=grid[i];
                auto dx=t.point(std::min(t.n-1,x+1),z)-t.point(std::max(0,x-1),z);
                auto dz=t.point(x,std::min(t.n-1,z+1))-t.point(x,std::max(0,z-1));
                vert.pos=t.point(x,z);vert.normal=normal(cross(dz,dx));
                vert.emission=t.paint[i]*(1.f/255); // custom terrain varying, never glow
            }
            std::vector<GltfVertex> result;
            result.reserve(6*(t.n-1)*(t.n-1));
            for(int z=0;z<t.n-1;++z)for(int x=0;x<t.n-1;++x){
                int i=z*t.n+x;
                for(int k:{i,i+t.n,i+1,i+1,i+t.n,i+t.n+1})result.push_back(grid[k]);
            }
            ground.upload(d,result);
        }
        Section material;
        material.count=ground.vertices;
        material.bind(0,images.projectMap(project,t.grass,true));
        material.bind(1,images.projectMap(project,t.rock,true));
        ground.sections={material};
        add(ground,XMMatrixIdentity(),0xffffff,18,0,.88f,0);
    }
    void add(Mesh& mesh,FXMMATRIX world,unsigned rgb,float kind,float glow,float rough,float sel,float seed=0,float metallic=0,float flash=0,bool authored=false){
        if(!mesh.vertices||instances>=49152)return;
        if(mesh.batch.empty())batches.push_back(&mesh);
        Instance a;
        auto t=XMMatrixTranspose(world);
        XMStoreFloat4(&a.x,t.r[0]);XMStoreFloat4(&a.y,t.r[1]);XMStoreFloat4(&a.z,t.r[2]);
        a.base={float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255,kind};
        a.params={glow,rough,sel,seed};
        a.surface={metallic,flash,authored?1.f:0.f,mesh.skin?float(paletteBase):0.f};
        if(mesh.skin)++skinned;
        mesh.batch.push_back(a);
        ++instances;
    }
};
XMMATRIX transform(V3 size,V3 degrees,V3 pos){
    auto rotation=XMMatrixRotationRollPitchYaw(XMConvertToRadians(degrees.x),XMConvertToRadians(degrees.y),XMConvertToRadians(degrees.z));
    return XMMatrixScaling(size.x,size.y,size.z)*rotation*XMMatrixTranslation(pos.x,pos.y,pos.z);
}
unsigned tint(unsigned rgb,float brightness){
    auto ch=[&](int n){return unsigned(std::clamp(float((rgb>>n)&255u)*brightness,0.f,255.f));};
    return (ch(16)<<16)|(ch(8)<<8)|ch(0);
}

struct World {
    DrawList& list;
    const Camera& data;
    const studio::Space& space;
    float time;
    XMMATRIX root{XMMatrixIdentity()};
    float selected{};
    void part(int mesh,V3 pos,V3 size,unsigned rgb,float glow=0,float rough=.5f,float kind=0,V3 rot={},float seed=0,float metallic=0){
        list.add(list.primitives[mesh],transform(size,rot,pos)*root,rgb,kind,glow,rough,selected,seed,metallic);
    }
    void auraAt(V3 pos,V3 size,unsigned rgb,float intensity){
        auto center=XMVector3TransformCoord(XMVectorSet(pos.x,pos.y,pos.z,1),root);
        auto matrix=XMMatrixScaling(size.x,size.y,1)*data.billboard*XMMatrixTranslationFromVector(center);
        list.add(list.primitives[aura],matrix,rgb,7,intensity,.5f,0);
    }
    static constexpr int box=int(Mesh3D::Box),cylinder=int(Mesh3D::Cylinder),
        gem=int(Mesh3D::Crystal),ring=int(Mesh3D::Ring),spike=int(Mesh3D::Pyramid);

#include "sanctuary.inl"
    void ruins() {
        // Stable world-space clusters, never generated at a playable height.
        constexpr unsigned stone=0x516486,moss=0x53bba4,marble=0xb6c4bc;
        for(int i=-4;i<=6;i++)for(int j=-3;j<=3;j++){
            unsigned r=unsigned((i+4)*7+(j+3))*2654435761u+4133;
            if(r%3==0||r%5==1)continue;
            float x=float(j)*18+float(r%19)-8;
            float z=float(i)*16+float(r%13)-6;
            float y=-12.5f-float(r%14)-.58f*std::cos(float(r%30)+time*.4f);
            float scale=.517f+.098f*float(r%11);
            V3 p{x,y,z};
            if(std::abs(x)<10&&std::abs(z)<23)continue;
            V3 delta=p-space.camera.target;
            if(delta.x*delta.x+delta.z*delta.z>9700)continue;
            root=transform({scale,scale,scale},{0,float(r%311),0},p);
            part(rock,{0,-2.7f,0},{6.1f,5,5},stone,0,.8f,5);
            part(rock,{0,-.1f,0},{6.3f,.42f,5.12f},moss,0,.9f,5);
            for(int k=0;k<4;k++){
                float dx=float(k)-1.52f,dz=k%2?-1.5f:1.4f;
                float h=1.76f+.5f*float((r+k)%5);
                part(rock,{dx,-h,dz},{1.77f,h*1.64f,1.5f},k%2?0x4c537e:0x637c97,0,.88f,5);
            }
            if(r%2){
                for(float u:{-1.3f,1.3f}){
                    part(cylinder,{u,1.62f,0},{.81f,3.4f,.81f},marble,0,.66f,5);
                    part(box,{u,3.34f,0},{1.2f,.49f,1.2f},0x8d9fac,0,.66f,5);
                }
                if(r%4==1)part(box,{0,3.88f,0},{4,.62f,1.1f},marble,0,.66f,5);
            }else{
                for(int tree=0;tree<3;tree++){
                    float height=1.7f+float((r+tree)%4)*.6f;
                    part(spike,{float(tree)-1,height*.45f,0},{1.8f,height,1.8f},0x458e87,0,.76f,5);
                }
            }
            part(rock,{4.5f,-3,1},{1.3f,1.87f,1.57f},stone,0,.86f,5,{0,0,20});
        }
        root=XMMatrixIdentity();
    }
    void deck(const Object3D& o){
        const bool spring=o.role==Role3D::Spring,moving=o.role==Role3D::Mover;
        float x=o.size.x,y=o.size.y,z=o.size.z;
        const float t=std::min(.24f,.29f*y),edge=.5f*y;
        float seed=std::clamp(std::round(x*.885f),1.f,256.f)*1000+std::clamp(std::round(z*.885f),1.f,256.f);
        part(box,{0,edge-t*.5f,0},{x,t,z},o.color,o.glow,o.roughness,spring?9.f:1.f,{},seed);
        part(box,{0,edge-t-y*.034f,0},{.988f*x,y*.073f,.988f*z},
             moving?0x77efff:spring?0xfdbcff:0xe5b76e,moving||spring?.86f:.07f,.31f);
        part(box,{0,-t*.60f,0},{.962f*x,y-1.19f*t,.962f*z},0x42617b,0,.76f,2);
        part(box,{0,-.42f*y,0},{.91f*x,.16f*y,.91f*z},0x223b5a,0,.75f,2);
        part(box,{0,-.347f*y,0},{.973f*x,.045f*y,.973f*z},0x9c886d,0,.68f);
        if(x<1||z<1)return;
        for(float face:{-1.f,1.f}){
            auto center=V3{0,-.102f*y,face*.48f*z};
            float k=.333f*std::min(y,.83f);
            part(box,center,{k,k,.093f},0xdeaa6a,.086f,.466f,0,{0,0,45});
            part(box,center+V3{0,0,.046f*face},{k*.59f,k*.59f,.081f},o.color,.43f,.24f,0,{0,0,45});
        }
        for(float a:{-1.f,1.f})for(float b:{-1.f,1.f}){
            V3 pin{a*.441f*x,edge+.012f,b*.441f*z};
            const unsigned metal=spring?0xff8aff:moving?0xa7feff:0xf4d28c;
            part(cylinder,pin,{.188f,.04f,.188f},metal,.025f,.28f);
            part(box,{a*x*.437f,-.13f*t,b*z*.471f},{.128f,y*.80f,.15f},0xa7824a,.04f,.39f);
            if(x<2.8f||z<2.8f||spring||moving||b<0)continue;
            for(int k=-1;k<=1;k++){
                auto leaf=pin+V3{-.078f*a+float(k)*.047f, .133f,-.14f+float(k)*.063f};
                float angle=float(k)*36+std::sin(time*1.5f+float(o.id))*.07f*36.f;
                part(gem,leaf,{.11f,k==0?.449f:.386f,.129f},k?0x269a78:0x80e484,0,.94f,0,{16,0,angle});
            }
        }
        if(moving||spring){
            auto light=spring?0xe7a3ff:0x54ebff;
            auraAt({0,edge+.18f,0},{x*1.14f,1.17f,0},light,.28f);
            return;
        }
        if(y<.51f)return;
        int count=std::clamp(int(x*1.025f),2,8);
        for(int k=0;k<count;k++){
            float w=.91f*x/count,h=.81f+.36f*std::sin(float(k+o.id)*3.41f);
            part(rock,{w*(float(k)+.5f-.5f*count),-.641f*y,0},{1.32f*w,h*y,.854f*z},
                 k%2?0x405573:0x46617b,0,.92f,2);
        }
    }
    void gate(const Object3D& o){
        auto s=o.size;
        const unsigned light=space.unlocked?0x28fc81:0xff9616;
        const float pulse=.52f+.185f*std::sin(time*2.75f);
        part(ring,{0,0,.12f*s.z},{1.025f*s.x,1.025f*s.y,1.4f*s.z},0x243752,0,.34f);
        part(ring,{0,0,-.065f*s.z},{.956f*s.x,.956f*s.y,.91f*s.z},0xc79344,.07f,.23f);
        part(ring,{0,0,-.147f*s.z},{.907f*s.x,.907f*s.y,.45f*s.z},light,pulse,.31f);
        for(int i=0;i<12;i++){
            float a=i*XM_2PI/12;
            V3 u{std::cos(a)*s.x,std::sin(a)*s.y,0};
            float f=i%3?.084f:.116f;
            if(i%3==0){
                part(box,u*.467f,{f*s.x,.102f*s.y,.425f*s.z},0x344b64,0,.31f,0,{0,0,float(i*30)});
                part(gem,u*.479f+V3{0,0,-.257f*s.z},{.212f,.281f,.199f},light,.8f,.17f);
            }
            float b=a+.48f*time;
            V3 pt{std::cos(b)*s.x*.296f,std::sin(b)*s.y*.296f,-.087f};
            part(gem,pt,{.053f,.07f,.047f},light,1,.15f);
        }
        auraAt({0,0,-.183f*s.z},{s.x*1.64f,s.y*1.64f,1},light,space.unlocked?.33f:.21f);
    }
    void object(ID3D11Device* device,const studio::Project& project,const Object3D& o,int focused){
        if(!o.visible)return;
        selected=(focused>0&&o.id==focused)?1.f:0.f;
        // Preserve off-screen casters in the local shadow volume. The asset
        // height alone is insufficient to bound arbitrary glTF, so do not
        // apply this coarse test to imported geometry.
        if(space.terrain.valid()&&!selected&&o.shape!=Mesh3D::Model){
            V3 delta=o.pos-space.camera.target;
            float r=1.12f*std::max({o.size.x,o.size.y,o.size.z})+2;
            float shadowRadius=std::clamp(space.camera.distance*1.8f,26.f,99.f);
            if(delta.x*delta.x+delta.y*delta.y+delta.z*delta.z>(shadowRadius+r)*(shadowRadius+r)){
                auto proj=[&](const XMFLOAT4& axis){return delta.x*axis.x+delta.y*axis.y+delta.z*axis.z;};
                float z=proj(data.forward)+space.camera.distance;
                if(z< -r)return;
                auto outside=[&](const XMFLOAT4& axis){
                    float tan2=axis.x*axis.x+axis.y*axis.y+axis.z*axis.z;
                    return std::abs(proj(axis))>z*tan2+r*std::sqrt(tan2*(1+tan2));
                };
                if(outside(data.upRay)||outside(data.rightRay))return;
            }
        }
        root=transform({1,1,1},o.rotation,o.pos);
        if(o.role==Role3D::Light){
            float k=pulse(o,time)*std::clamp(o.intensity*.17f,0.f,2.f);
            part(gem,{},{.145f,.224f,.145f},o.color,k*2.14f,.12f,17);
            auraAt({},{1.66f,1.66f,1},o.color,.33f*k);
            auraAt({},{.66f,.66f,1},0xfff4d8,.54f*k);
            return;
        }
        if(space.adventure&&!painted(o)&&sanctuary(o))return;
        if(!painted(o)&&o.shape==Mesh3D::Box&&(o.role==Role3D::Platform||o.role==Role3D::Mover||o.role==Role3D::Spring)){
            deck(o);
            return;
        }
        if(o.role==Role3D::Exit&&o.shape==Mesh3D::Ring&&!painted(o)){gate(o);return;}
        bool bot=o.shape==Mesh3D::Pilot||(o.role==Role3D::Player&&o.shape==Mesh3D::Sphere);
        bool jewel=o.role==Role3D::Pickup;
        bool danger=o.role==Role3D::Hazard;
        int kind=bot?3:jewel?4:danger?6:0;
        if(jewel&&o.shape==Mesh3D::Crystal)
            root=XMMatrixRotationY(.95f*time+float(o.id)) * root;
        bool gltf=o.shape==Mesh3D::Model&&studio::gltfName(o.mesh);
        auto& mesh=list.surface(list.lookup(device,project,o,time),project,o);
        auto size=gltf?V3{o.size.y,o.size.y,o.size.y}:o.size;
        list.add(mesh,XMMatrixScaling(size.x,size.y,size.z)*root,o.color,gltf?13.f:float(kind),o.glow,
            o.roughness,selected,0,o.metallic,o.flash,gltf&&o.authoredMaterial);
        if(o.swing>0)slash(o);
        float width=o.size.x;
        if(jewel){
            float phase=2*time+float(o.id);
            for(int i=0;i<3;i++){
                float a=phase+float(i)*XM_2PI/3;
                V3 p{.68f*width*std::cos(a),.39f*width*std::sin(a*.5f+phase),.68f*width*std::sin(a)};
                part(gem,p,{.06f,.12f,.06f},0xffe381,.87f,.3f);
            }
            auraAt({0,0,-.04f},{2.89f*width,2.96f*width,1},o.color,.45f+.115f*std::sin(phase));
            auraAt({0,o.size.y*.416f,0},{.63f*width,.677f*width,1},0xffefb9,.76f);
        }else if(bot){
            for(float side:{-1.f,1.f}){
                V3 p{side*.46f*width,.052f*o.size.y,0};
                part(cylinder,p,{.29f*o.size.y,.099f*width,.29f*o.size.z},0xc2e5ff,.08f,.16f,0,{0,0,90});
                part(cylinder,p+V3{side*.051f*width,0,0},{.201f*o.size.y,.038f*width,.201f*o.size.z},0x19eaff,.65f,.2f,0,{0,0,90});
            }
            auraAt({}, {2.12f*width,1.99f*o.size.y,1},0x2bc8ff,.25f);
        }else if(danger){
            auraAt({0,o.size.y*.37f,0},{width*1.53f,1.25f,1},0xff462f,.32f);
        }else if(o.glow>.01f){
            auraAt({}, {width*1.78f,o.size.y*1.82f,1},o.color,.22f*o.glow);
        }
    }
    void build(ID3D11Device* device,ID3D11DeviceContext* dc,const studio::Project& project,int focused){
        list.begin(device,dc);
        for(const auto& o:space.objects)object(device,project,o,focused);
        list.terrain(device,project,space.terrain);
        selected=0;
        root=XMMatrixIdentity();
        for(const auto& s:space.sparks){
            float r=std::max(.015f,s.radius);
            part(gem,s.pos,{r,r*1.51f,r},s.color,.74f,.35f,0,{time*75,time*55,time*129});
            auraAt(s.pos,{r*4,r*4,1},s.color,.45f);
        }
        if(space.terrain.valid())valley();else if(space.adventure)citadels();else ruins();
    }
};

struct Target {
    unsigned width{},height{};
    ComPtr<ID3D11Texture2D> color,resolved;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID2D1Bitmap1> bitmap;
    void create(ID3D11Device* device,ID2D1DeviceContext* painter,UINT w,UINT h,UINT samples){
        if(width==w&&height==h)return;
        *this={};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&desc,nullptr,&resolved),"Create resolved 3D texture");
        ComPtr<IDXGISurface> surface;
        check(resolved.As(&surface),"Query 3D surface");
        auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(desc.Format,D2D1_ALPHA_MODE_PREMULTIPLIED),96.f,96.f);
        check(painter->CreateBitmapFromDxgiSurface(surface.Get(),&props,&bitmap),"Bind 3D surface");
        desc.SampleDesc.Count=samples;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(samples>1)check(device->CreateTexture2D(&desc,nullptr,&color),"Create 3D color buffer");
        else color=resolved;
        check(device->CreateRenderTargetView(color.Get(),nullptr,&target),"Create 3D render view");
        desc.Format=DXGI_FORMAT_D32_FLOAT;
        desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z;
        check(device->CreateTexture2D(&desc,nullptr,&z),"Create depth buffer");
        check(device->CreateDepthStencilView(z.Get(),nullptr,&depth),"Create depth view");
        width=w;height=h;
    }
};
class Renderer {
    DrawList list_;
    std::array<Target,2> targets_{};
    ComPtr<ID3D11DeviceContext> deferred_;
    ComPtr<ID3D11VertexShader> worldVS_,depthVS_,skyVS_,skinVS_,skinDepthVS_;
    ComPtr<ID3D11PixelShader> worldPS_,skyPS_,auraPS_,cutoutPS_;
    ComPtr<ID3D11InputLayout> layout_,skinLayout_;
    ComPtr<ID3D11Buffer> constants_,instances_,bones_,surface_;
    ComPtr<ID3D11ShaderResourceView> palette_;
    ComPtr<ID3D11SamplerState> tile_;
    ComPtr<ID3D11RasterizerState> state_;
    ComPtr<ID3D11DepthStencilView> shadow_;
    ComPtr<ID3D11ShaderResourceView> shadowView_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11BlendState> addLight_;
    ComPtr<ID3D11DepthStencilState> noWrite_;
    UINT samples_{1},capacity_{},boneCapacity_{};
    static constexpr UINT mapSize=shadowSize;
    static ComPtr<ID3DBlob> compile(const char* entry,const char* profile,bool skin=false){
        ComPtr<ID3DBlob> blob,log;
        D3D_SHADER_MACRO defs[]={{"SKIN","1"},{nullptr,nullptr}};
        auto hr=D3DCompile(source,std::strlen(source),"FuyaSpatial",skin?defs:nullptr,nullptr,entry,profile,
                           D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&log);
        if(FAILED(hr))throw std::runtime_error(log?(const char*)log->GetBufferPointer():"3D shader compilation failed");
        return blob;
    }
    void init(ID3D11Device* d,bool software){
        if(deferred_)return;
        if(!software)for(UINT n:{2u}){
            UINT colors=0,depths=0;
            if(SUCCEEDED(d->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM,n,&colors))&&colors&&
               SUCCEEDED(d->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT,n,&depths))&&depths){samples_=n;break;}
        }
        auto vs=[&](const char* entry,ComPtr<ID3D11VertexShader>& shader,bool skin=false){
            auto blob=compile(entry,"vs_4_0",skin);
            check(d->CreateVertexShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader),entry);
            return blob;
        };
        auto ps=[&](const char* entry,ComPtr<ID3D11PixelShader>& shader){
            auto blob=compile(entry,"ps_4_0");
            check(d->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader),entry);
        };
        auto world=vs("worldVS",worldVS_);
        auto skin=vs("worldVS",skinVS_,true);
        vs("shadowVS",skinDepthVS_,true);
        ps("cutoutPS",cutoutPS_);
        vs("shadowVS",depthVS_);vs("skyVS",skyVS_);
        ps("worldPS",worldPS_);ps("skyPS",skyPS_);ps("auraPS",auraPS_);
        static_assert(sizeof(studio::GltfSkinVertex)==80&&sizeof(studio::GltfBone)==128);
        static_assert(sizeof(Surface)==32);
        static_assert(sizeof(GltfVertex)==48&&offsetof(GltfVertex,color)==24&&offsetof(GltfVertex,metallic)==28);
        static_assert(sizeof(Instance)==96);
        constexpr auto data=DXGI_FORMAT_R32G32B32A32_FLOAT;
        constexpr auto per=D3D11_INPUT_PER_INSTANCE_DATA;
        const D3D11_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"MATERIAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"INST",0,data,1,0,per,1},{"INST",1,data,1,16,per,1},{"INST",2,data,1,32,per,1},
            {"INST",3,data,1,48,per,1},{"INST",4,data,1,64,per,1},{"INST",5,data,1,80,per,1},
            {"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_UINT,0,48,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"BLENDWEIGHT",0,data,0,64,D3D11_INPUT_PER_VERTEX_DATA,0}
        };
        check(d->CreateInputLayout(layout,UINT(std::size(layout))-2,world->GetBufferPointer(),
              world->GetBufferSize(),&layout_),"Create instanced 3D layout");
        check(d->CreateInputLayout(layout,UINT(std::size(layout)),skin->GetBufferPointer(),
              skin->GetBufferSize(),&skinLayout_),"Create skinned 3D layout");
        D3D11_BUFFER_DESC uniform{};
        uniform.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        uniform.ByteWidth=cameraBytes;
        check(d->CreateBuffer(&uniform,nullptr,&constants_),"Create camera buffer");
        uniform.ByteWidth=sizeof(Surface);
        check(d->CreateBuffer(&uniform,nullptr,&surface_),"Create material parameters");

        D3D11_TEXTURE2D_DESC depth{};
        depth.Width=depth.Height=mapSize;
        depth.MipLevels=depth.ArraySize=depth.SampleDesc.Count=1;
        depth.Format=DXGI_FORMAT_R32_TYPELESS;
        depth.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> depthMap;
        check(d->CreateTexture2D(&depth,nullptr,&depthMap),"Create shadow depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format=DXGI_FORMAT_D32_FLOAT;
        dsv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        check(d->CreateDepthStencilView(depthMap.Get(),&dsv,&shadow_),"Create shadow depth view");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
        check(d->CreateShaderResourceView(depthMap.Get(),&srv,&shadowView_),"Create shadow sampler view");
        D3D11_SAMPLER_DESC sampler{};
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        sampler.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;
        sampler.MaxAnisotropy=1;sampler.MaxLOD=D3D11_FLOAT32_MAX;
        check(d->CreateSamplerState(&sampler,&sampler_),"Create comparison sampler");
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.Filter=D3D11_FILTER_ANISOTROPIC;
        sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        sampler.MaxAnisotropy=4;
        check(d->CreateSamplerState(&sampler,&tile_),"Create material sampler");

        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode=D3D11_FILL_SOLID;
        raster.CullMode=D3D11_CULL_NONE;
        raster.DepthClipEnable=TRUE;
        raster.MultisampleEnable=samples_>1;
        check(d->CreateRasterizerState(&raster,&state_),"Create 3D rasterizer");
        D3D11_DEPTH_STENCIL_DESC blendDepth{};
        blendDepth.DepthEnable=TRUE;
        blendDepth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        blendDepth.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        check(d->CreateDepthStencilState(&blendDepth,&noWrite_),"Create translucent depth state");
        D3D11_BLEND_DESC blend{};
        auto& target=blend.RenderTarget[0];
        target.BlendEnable=TRUE;
        target.BlendOp=target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        target.SrcBlend=target.SrcBlendAlpha=target.DestBlend=target.DestBlendAlpha=D3D11_BLEND_ONE;
        target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        check(d->CreateBlendState(&blend,&addLight_),"Create aura blending");
        check(d->CreateDeferredContext(0,&deferred_),"Create 3D command context");
    }
    void upload(ID3D11Device* d,const Camera& camera){
        auto* dc=deferred_.Get();
        dc->UpdateSubresource(constants_.Get(),0,nullptr,&camera,0,0);
        if(!list_.instances)return;
        if(!list_.stream.empty()){
            UINT count=UINT(list_.stream.size());
            if(boneCapacity_<count){
                palette_.Reset();bones_.Reset();
                D3D11_BUFFER_DESC desc{};
                boneCapacity_=std::max(256u,std::min(524288u,count+count/2));
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                desc.Usage=D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
                desc.ByteWidth=UINT(sizeof(studio::GltfBone))*boneCapacity_;
                check(d->CreateBuffer(&desc,nullptr,&bones_),"Create palette stream");
                D3D11_SHADER_RESOURCE_VIEW_DESC view{};
                view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                view.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
                view.Buffer.NumElements=8*boneCapacity_;
                check(d->CreateShaderResourceView(bones_.Get(),&view,&palette_),"Create palette view");
            }
            D3D11_MAPPED_SUBRESOURCE pose{};
            check(dc->Map(bones_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&pose),"Stream bone matrices");
            std::memcpy(pose.pData,list_.stream.data(),list_.stream.size()*sizeof(studio::GltfBone));
            dc->Unmap(bones_.Get(),0);
            dc->VSSetShaderResources(6,1,palette_.GetAddressOf());
        }
        if(capacity_<list_.instances){
            D3D11_BUFFER_DESC desc{};
            desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
            desc.Usage=D3D11_USAGE_DYNAMIC;
            desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            unsigned growth=std::max(1024u,2*list_.instances);
            desc.ByteWidth=UINT(sizeof(Instance))*growth;
            check(d->CreateBuffer(&desc,nullptr,&instances_),"Create instance stream");
            capacity_=growth;
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        check(dc->Map(instances_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map),"Stream 3D instances");
        UINT offset=0;
        for(auto* m:list_.batches){
            std::memcpy(static_cast<Instance*>(map.pData)+offset,m->batch.data(),m->batch.size()*sizeof(Instance));
            m->start=offset;
            offset+=UINT(m->batch.size());
        }
        dc->Unmap(instances_.Get(),0);
    }
public:
    unsigned skinCount{},textureCount{},lightCount{};
    ID2D1Bitmap1* render(ID3D11Device* device,ID3D11DeviceContext* gpu,ID2D1DeviceContext* painter,
                         GpuQueries& timer,const studio::Project& project,const studio::Space& space,
                         float time,int selected,bool software){
        init(device,software);
        auto pass=timer.current().passes;
        if(pass>=targets_.size())check(painter->Flush(),"Flush 3D previews");
        auto& image=targets_[pass%targets_.size()];
        float w=float(project.width),h=float(project.height);
        D2D1::Matrix3x2F tr;
        painter->GetTransform(&tr);
        float limit=(software?768.f:space.adventure?1440.f:2048.f)/std::max(w,h);
        float scale=std::clamp(std::hypot(tr._11,tr._12)*(space.adventure?1.f:1.075f),.225f*limit,limit);
        auto roundUp=[](float x){return (UINT(x)+31u)&~31u;};
        image.create(device,painter,roundUp(w*scale),roundUp(h*scale),samples_);
        auto camera=cameraFor(space,time,w/h);
        World{list_,camera,space,time}.build(device,deferred_.Get(),project,selected);
        skinCount=list_.skinned;textureCount=0;lightCount=unsigned(camera.scene.x);
        upload(device,camera);
        auto* dc=deferred_.Get();
        dc->RSSetState(state_.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->VSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(1,1,surface_.GetAddressOf());
        dc->PSSetSamplers(1,1,tile_.GetAddressOf());
        UINT draws=0,triangles=0;
        auto* glow=&list_.primitives[aura];
        bool depthPass=true;
        auto draw=[&](Mesh* m){
            if(m->batch.empty())return;
            dc->IASetInputLayout(m->skin?skinLayout_.Get():layout_.Get());
            auto vs=m->skin?(depthPass?skinDepthVS_.Get():skinVS_.Get()):
                            (depthPass?depthVS_.Get():worldVS_.Get());
            dc->VSSetShader(vs,nullptr,0);
            ID3D11Buffer* streams[]={m->geometry.Get(),instances_.Get()};
            const UINT stride[]={m->skin?UINT(sizeof(studio::GltfSkinVertex)):UINT(sizeof(GltfVertex)),sizeof(Instance)};
            constexpr UINT offsets[]={0,0};
            dc->IASetVertexBuffers(0,2,streams,stride,offsets);
            auto section=[&](const Section& s){
                bool mask=(s.surface.flags&1)&&s.surface.alphaCutoff>0;
                if(depthPass)dc->PSSetShader(mask?cutoutPS_.Get():nullptr,nullptr,0);
                if(!depthPass||mask){
                    dc->UpdateSubresource(surface_.Get(),0,nullptr,&s.surface,0,0);
                    dc->PSSetShaderResources(1,UINT(s.maps.size()),s.maps.data());
                }
                if(!depthPass&&s.surface.flags)++textureCount;
                UINT count=s.count?s.count:m->vertices;
                dc->DrawInstanced(count,UINT(m->batch.size()),s.first,m->start);
                triangles+=(count/3)*UINT(m->batch.size());
                ++draws;
            };
            if(m->sections.empty())section(Section{});
            else for(auto& s:m->sections)section(s);
        };
        D3D11_VIEWPORT shadowPort{0,0,float(mapSize),float(mapSize),0,1};
        dc->RSSetViewports(1,&shadowPort);
        dc->ClearDepthStencilView(shadow_.Get(),D3D11_CLEAR_DEPTH,1,0);
        dc->OMSetRenderTargets(0,nullptr,shadow_.Get());
        // Emit the same instance and palette streams in both passes.
        for(auto* m:list_.batches)if(m!=glow)draw(m);

        depthPass=false;
        D3D11_VIEWPORT port{0,0,float(image.width),float(image.height),0,1};
        dc->RSSetViewports(1,&port);
        dc->ClearDepthStencilView(image.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
        dc->OMSetRenderTargets(1,image.target.GetAddressOf(),image.depth.Get());
        dc->VSSetShader(worldVS_.Get(),nullptr,0);
        dc->PSSetShader(worldPS_.Get(),nullptr,0);
        dc->PSSetSamplers(0,1,sampler_.GetAddressOf());
        dc->PSSetShaderResources(0,1,shadowView_.GetAddressOf());
        for(auto* m:list_.batches)if(m!=glow)draw(m);
        dc->OMSetDepthStencilState(noWrite_.Get(),0);
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(skyVS_.Get(),nullptr,0);
        dc->PSSetShader(skyPS_.Get(),nullptr,0);
        dc->Draw(3,0);++draws;++triangles;
        dc->IASetInputLayout(layout_.Get());
        dc->VSSetShader(worldVS_.Get(),nullptr,0);
        dc->PSSetShader(auraPS_.Get(),nullptr,0);
        dc->OMSetBlendState(addLight_.Get(),nullptr,0xffffffffu);
        draw(glow);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(samples_>1)dc->ResolveSubresource(image.resolved.Get(),0,image.color.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
        ComPtr<ID3D11CommandList> commands;
        check(dc->FinishCommandList(FALSE,&commands),"Finish 3D pass");
        timer.beginSpatial(gpu,draws,triangles);
        gpu->ExecuteCommandList(commands.Get(),TRUE);
        timer.endSpatial(gpu);
        return image.bitmap.Get();
    }
};
} // namespace spatial
using SpatialPass=spatial::Renderer;
