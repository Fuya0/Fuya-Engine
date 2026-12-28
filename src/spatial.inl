// The pass records on a deferred context so it never depends on the current
// Direct2D / ImGui pipeline. A resolved BGRA texture is its only public output.
#ifndef FUYA_HLSL_ONLY
namespace spatial {
using namespace DirectX;
using studio::Mesh3D;
using studio::Object3D;
using studio::Role3D;
using studio::V3;
using studio::Vertex3D;
using studio::GltfVertex;
#endif
constexpr auto source=R"sh(
struct PointLight {float4 centrePower,axisCone,rgbInvRange2;};
cbuffer Camera : register(b0) {
    row_major float4x4 viewProj, shadowVP;
    float4 eyeTime, sunLight, rightRay, upRay, fwdTheme;
    float4 scene; // local light count, terrain mode, inverse shadow map size
    PointLight lights[16];
    float4 contactOrigin;
    float4 weather; // turbidity, cloud cover, mist density, wind multiplier
    float4 lake;    // wave amplitude, clarity and screen pixel size
    float4 waterInfo,wakes[10];
    row_major float4x4 atlasVP[3],fromLight[3];
    float4 splits,texelSpan,invDepth; // split depths, world texel widths, reciprocal light depth
    float4 transport,gridOrigin,medium,fogGrid,windData;
    float4 rayConfig,traceMode;
    float4 windPhase,waterPhase,rippleUV,groundUV,detailUV,fieldUV,airUV,coarseUV;
};
cbuffer Surface : register(b1){
    uint flags;
    float normalScale,occlusionStrength,alphaCutoff;
    float repeatUV;
    uint vtLevels,vtID,reserved;
};
Texture2D<float> occlusion : register(t0);
Texture2D<float> contactAO : register(t7);
Texture2D<uint4> lightTiles : register(t8);
Texture2D<float> noiseField : register(t9);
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
#define FRONTIER (scene.w > .5)
#define ATMOSPHERE (weather.x > 0.)

struct Vertex {
    float3 p: POSITION;
    float3 n: NORMAL;
    float4 tint: COLOR;
    float3 pbr: MATERIAL;
    float2 uv: TEXCOORD0;
    float4 x: INST0; float4 y: INST1; float4 z: INST2;
    float4 base: INST3;
    float4 params: INST4;
    float3 surface: INST5;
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
            uint a=(uint(v.surface.z)+v.joints[j])*8;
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
    float3 pos=float3(dot(q,v.x),dot(q,v.y),dot(q,v.z));
    // Bend only the tips. The same world displacement is used in the sun
    // and colour passes. No per-frame CPU matrix updates for an entire grove.
    uint leafTag=uint(round(v.base.w*255.));
    if((FRONTIER||splits.w>.5)&&(leafTag&64u)!=0u){
        bool tree=(leafTag&63u)!=15u;
        float tip=max(0.,pos.y-v.y.w+(tree?.48*length(v.y.xyz):0.));
        float gust=dot(float2(v.x.w,v.z.w),tree?float2(.243,.177):float2(.73,.414))+(tree?windPhase.z:windPhase.w);
        float bend=sin(gust+TIME*(ATMOSPHERE?weather.w:1.)*(tree?1.41:2.257))*tip*(tree?.0142:.146);
        [branch] if(windData.z>0){
            // A travelling gust front excites a faster, transverse flutter.
            // The shared root coordinates keep each stem anchored.
            float2 forward=windData.xy,across=float2(-forward.y,forward.x);
            float2 world=float2(v.x.w,v.z.w);
            float t=TIME*transport.w;
            float front=dot(world,forward)*windData.w+windPhase.x-t*1.78;
            float eddy=dot(world,across)*windData.w+windPhase.y+t*.83;
            float gustStrength=.43+.57*smoothstep(-.77,.9,sin(front+.67*sin(eddy)));
            float flutter=sin(2.36*front-.46*eddy+traceMode.y)*sin(4.82*t+gust);
            float amount=min(1.7,windData.z*sqrt(transport.w))*gustStrength*tip;
            pos.xz+=amount*(tree?.033:.234)*(forward*(.81+.2*flutter)+across*.32*cos(eddy));
        }else if(splits.w<.5)pos.xz+=float2(bend,.51*bend);
    }
    return pos;
}
struct Depth {float4 pos:SV_POSITION;float2 uv:TEXCOORD0;float3 face:NORMAL;float3 diffuse:COLOR;};
Depth shadowVS(Vertex v){
    deform(v);
    Depth d;
    d.pos=mul(float4(worldPos(v),1),shadowVP);
    d.uv=v.uv;
    float3x3 m=float3x3(v.x.xyz,v.y.xyz,v.z.xyz);
    float3x3 transposed=transpose(m);
    float3 sq=float3(dot(transposed[0],transposed[0]),dot(transposed[1],transposed[1]),dot(transposed[2],transposed[2]));
    d.face=mul(m,v.n/max(sq,.000001));
    float3 tint=v.base.bgr*v.tint.bgr;
    d.diffuse=tint*tint*(1.-saturate(v.surface.x));
    if((uint(round(v.base.w*255.))&63u)==18u)d.diffuse=lerp(float3(.121,.292,.058),float3(.62,.48,.31),v.pbr.z);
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
    uint tag=uint(round(v.base.w*255.));
    p.base=float4(v.base.bgr*v.tint.bgr,float(tag&63));
    if((tag&63u)==13u)p.uvPaint.z=(tag&128u)?round(v.tint.a*255.):0.;
    p.params=v.params;
    p.material=v.surface.xy;
    if((tag&128)!=0){
        // glTF material factors stay with the primitive through every pose.
        p.material.x=v.pbr.x;
        p.params.y=v.pbr.y;
        p.params.x+=v.pbr.z;
    }
    p.world=worldPos(v);
    p.pos=mul(float4(p.world,1),viewProj);
    return p;
}
)sh"
#include "virtual_color_shader.inl"
R"sh(
// The water and terrain passes address the very same immutable buffer.
// Directional waves use deep-water dispersion (angular speed sqrt(g*k)).
// The value and both partial derivatives share one phase calculation.
float3 waveSurface(float2 p){
    float4 phase=p.x*float4(.527,-.938,.213,1.325)+p.y*float4(.374,.328,-1.266,-.891);
    phase+=waterPhase;
    phase-=TIME*weather.w*float4(2.518,3.122,3.549,3.958);
    float4 weights=lake.x*float4(.51,.266,.137,.087);
    float4 slope=cos(phase)*weights;
    return float3(dot(sin(phase),weights),dot(slope,float4(.527,-.938,.213,1.325)),
                  dot(slope,float4(.374,.328,-1.266,-.891)));
}
float crestHeight(float3 p){
    if(!ATMOSPHERE)return 0.;
    float damp=smoothstep(.0,.31,-p.y)*(1.-smoothstep(48.,134.,length(p.xz-EYE.xz)));
    return waveSurface(p.xz).x*damp;
}
Pixel lakeVS(Vertex v){
    v.pbr.z=-v.p.y;
    v.p.y=crestHeight(v.p);
    return worldVS(v);
}
struct PageVertex { float3 pos:POSITION;float3 normal:NORMAL;float weight:MATERIAL; };
Depth pageShadowVS(PageVertex v){
    Depth d;
    d.pos=mul(float4(v.pos,1.),shadowVP);
    d.uv=0.;d.face=v.normal;
    d.diffuse=lerp(float3(.121,.292,.058),float3(.62,.48,.31),v.weight);
    return d;
}
Pixel pageVS(PageVertex v){
    Pixel p=(Pixel)0;
    p.pos=mul(float4(v.pos,1.),viewProj);
    p.world=v.pos;
    p.norm=v.normal;
    p.uvPaint.z=v.weight;
    return p;
}
Pixel pageWaterVS(PageVertex v){
    v.weight=-v.pos.y;
    v.pos.y=crestHeight(v.pos);
    return pageVS(v);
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
    // Cubic weights on the original lattice, one bilinear fetch instead of
    // four polynomial hashes at every octave. No implicit derivatives.
    return noiseField.SampleLevel(tile,(i+f+.5)*(1./512.),0);
}
float cloud(float2 p){
    float v=.53*noise(p);
    p=mul(float2x2(1.68,1.25,-1.25,1.68),p);
    v+=.27*noise(p);
    p=mul(float2x2(1.68,1.25,-1.25,1.68),p);
    return v+.14*noise(p)+.06*noise(p*2.05);
}
float3 palette(float3 day,float3 dusk,float3 night) {
    if(FRONTIER)return lerp(lerp(day,dusk,saturate(THEME)),night,saturate(THEME-1.));
    return THEME<.5?day:THEME<1.5?dusk:night;
}
float3 haze(){
    if(VALLEY)return palette(float3(.65,.835,.914),float3(1,.621,.444),float3(.155,.289,.534));
    return palette(float3(.633,.851,.991),float3(1,.678,.56),float3(.228,.32,.56));
}
float3 frontierSky(float3 d,bool mirror);
float4 skyPS(SkyVertex v):SV_TARGET{
    float3 d=normalize(v.ray);
    [branch] if(FRONTIER)return float4(frontierSky(d,false)+(hash(v.pos.xy)-.5)/255.,1);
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
        float2 curve=d.zx*rsqrt(max(1e-8,dot(d.zx,d.zx)));
        if(VALLEY&&THEME>1.5){
            // Polar ribbons follow the world azimuth. Bending the phase rather
            // than the screen UV keeps the aurora stable as the camera turns.
            float2 dir=d.xz*rsqrt(max(.07,dot(d.xz,d.xz)));
            float phase=TIME*.097;
            float fold=noise(dir*7+phase)+.21*noise(dir*24-phase);
            float h=d.y-.071-.147*fold;
            float band=smoothstep(-.021,.008,h)*exp2(-12*abs(h));
            float rays=.36+.57*noise(dir*134+phase)+.2*noise(dir*370-phase);
            c*=float3(.55,.677,.79);
            c+=lerp(float3(.017,.63,.489),float3(.18,.119,.612),saturate(h*9+.125))*band*rays;
            float2 lunar=float2(dot(d,float3(.94868,0,-.31623)),d.y-.173);
            float radius=length(lunar);
            float disc=1.-smoothstep(.054,.057,radius);
            float glow=exp2(-radius*15);
            c+=float3(.478,.884,1.0)*(glow*.617+disc*(.918+.117*noise(lunar*76)))*saturate(d.z*2);
        }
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
        if(VALLEY&&THEME>.5&&THEME<1.5)
            c+=float3(1,.605,.227)*(.61*pow(sunset,85)+.47*smoothstep(.996,.9966,sunset));
        c=lerp(c,float3(.75,.898,.937),.09*edgeFade*(THEME>1.5?0:1));
    }
    c+=(hash(v.pos.xy)-.5)/255;
    return float4(c,1);
}
)sh"
#include "radiance.inl"
R"sh(
float visibility(float3 p,float3 n,float NoL){
    [branch] if(splits.w>.5)return sceneShadow(p,n,NoL,true);
    float3 q=mul(float4(p+.016*n,1),shadowVP).xyz;
    float2 uv=q.xy*float2(.5,-.5)+.5;
    if(any(abs(q.xy)>.99)||q.z<=0||q.z>=1)return 1;
    float z=q.z-.00029-.00025*(1.-NoL);
    float s=.75*scene.z;
    float shadow=.25*(occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(-s,s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(s,s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(-s,-s),z)
               +occlusion.SampleCmpLevelZero(shadowFilter,uv+float2(s,-s),z));
    return lerp(shadow,1.,smoothstep(.835,.99,max(abs(q.x),abs(q.y))));
}
)sh"
#include "frontier_sky.inl"
#include "lake_optics.inl"
#include "pbr.inl"
R"sh(
float4 landscapePS(Pixel p):SV_TARGET{
    float3 v=EYE-p.world;
    return pbrShade(p,normalize(p.norm),normalize(v),length(v),1.,0.,18,0.,.88,false);
}
float4 shadeWorld(Pixel p,bool alphaTest){
    float3 n=normalize(p.norm);
    float3 V=normalize(EYE-p.world);
    float dist=length(EYE-p.world);
    float3 base=p.base.rgb;
    float3 q=p.local;
    int mat=(int)p.base.a;
    float emission=p.params.x,rough=p.params.y;
    float4 result=0;
    [branch] if(mat>=19)result=grove(p,n,V,dist,mat);
    else if(flags!=0||scene.x>0||ADVENTURE||mat>=10||p.material.x>.0001||p.material.y>.0001)
        result=pbrShade(p,n,V,dist,base,q,mat,emission,rough,alphaTest);
    else{
    float nl=saturate(dot(n,SUN)),nv=saturate(dot(n,V));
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
    result=float4(c,1);
    }
    return result;
}
float4 worldPS(Pixel p):SV_TARGET{return shadeWorld(p,true);}
float4 solidPS(Pixel p):SV_TARGET{return shadeWorld(p,false);}
float4 auraPS(Pixel p):SV_TARGET{
    float2 q=p.local.xy;
    float t=saturate(1-4*dot(q,q));
    float a=t*t*t*p.params.x;
    return float4(p.base.rgb*a,0);
}
)sh";
#ifndef FUYA_HLSL_ONLY
#ifdef FUYA_COMPILED_SCENE
#include "fuya_scene_codes.inc"
#endif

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
constexpr int aura=7, rock=8, wing=10, trunk=11;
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
    }else if(id==wing){
        V3 a{0,0,.12f},b{0,0,-.09f},c{.44f,.117f,.11f},d{.43f,.133f,-.154f};
        facet(result,b,a,c);facet(result,c,d,b);
        facet(result,c,{1,.076f,-.24f},d);
        facet(result,d,{.88f,.052f,-.318f},{.72f,.087f,-.14f});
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
                float r=id==rock?.338f:id==trunk?1.25f:1.f;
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
    XMFLOAT4 contactOrigin{},weather{},lake{},waterInfo{};
    std::array<XMFLOAT4,10> wakes{};
    std::array<XMFLOAT4X4,3> atlasVP{},fromLight{};
    XMFLOAT4 splits{},texelSpan{},invDepth{};
    XMFLOAT4 transport{},gridOrigin{},medium{},fogGrid{},windData{};
    XMFLOAT4 rayConfig{},traceMode{};
    XMFLOAT4 windPhase{},waterPhase{},rippleUV{},groundUV{},detailUV{},fieldUV{},airUV{},coarseUV{};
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
    data.scene={float(count),space.terrain.valid()?1.f:0.f,1.f/shadowSize,space.frontier.enabled?1.f:0.f};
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
    float theme=float(space.theme);
    if(space.theme==3){
        // The simulation clock is serialized, so reloading also restores the sky.
        float angle=time*.03141592654f;
        theme=space.frontier.enabled?1.f-std::cos(angle):0.f;
        if(space.frontier.enabled){
            float phase=angle*2,vertical=1-.55f*std::sin(angle)*std::sin(angle);
            sun=normal({sun.x*std::cos(phase)+sun.z*std::sin(phase),sun.y*vertical,
                sun.z*std::cos(phase)-sun.x*std::sin(phase)});
        }
    }
    auto view=XMMatrixLookToLH(point(eye),dir(d),dir(up));
    float farPlane=space.terrain.valid()?880.f:260.f;
    if(space.frontier.enabled)farPlane=std::max(farPlane,space.terrain.span*1.5f+cam.distance);
    auto proj=XMMatrixPerspectiveFovLH(fov,aspect,.075f,farPlane);
    auto lightUp=std::abs(sun.y)>.985f?V3{1,0,0}:V3{0,1,0};
    auto light=XMMatrixLookAtLH(point(cam.target+sun*74),point(cam.target),dir(lightUp));
    float extent=std::clamp(1.8f*cam.distance,26.f,99.f);
    Camera data;
    XMStoreFloat4x4(&data.viewProj,view*proj);
    auto orthographic=light*XMMatrixOrthographicLH(extent,extent,1.f,151.f);
    // Lock a fixed point in world space to the shadow texel grid while moving.
    auto origin=XMVectorScale(orthographic.r[3],shadowSize*.5f);
    auto shift=XMVectorScale(XMVectorSubtract(XMVectorRound(origin),origin),2.f/shadowSize);
    orthographic.r[3]=XMVectorAdd(orthographic.r[3],XMVectorSet(XMVectorGetX(shift),XMVectorGetY(shift),0,0));
    XMStoreFloat4x4(&data.shadowVP,orthographic);
    data.eyeTime={eye.x,eye.y,eye.z,time};
    data.sunLight={sun.x,sun.y,sun.z,space.light};
    data.rightRay={right.x*cot*aspect,right.y*cot*aspect,right.z*cot*aspect,cam.distance+6};
    data.upRay={up.x*cot,up.y*cot,up.z*cot,space.adventure?1.f:0.f};
    data.forward={d.x,d.y,d.z,theme};
    gatherLights(data,space,time);
    const auto& l=space.lighting;
    double ox=space.terrain.offsetX,oz=space.terrain.offsetZ;
    // Preserve texture and wave phases when the camera crosses a render
    // origin. Reduce the offset in doubles *before* adding it to each shader.
    auto phase=[&](double x,double z){return float(std::remainder(ox*x+oz*z,6.283185307179586));};
    auto uv=[](double coordinate,double rate,double period=512.){return float(std::remainder(coordinate*rate,period));};
    if(ox||oz){
        data.waterPhase={phase(.527,.374),phase(-.938,.328),phase(.213,-1.266),phase(1.325,-.891)};
        data.windPhase.z=phase(.243,.177);data.windPhase.w=phase(.73,.414);
        data.rippleUV={uv(ox,.57),uv(oz,1.72),uv(ox,1.13),uv(oz,3.47)};
        data.groundUV={uv(ox,.246,1),uv(oz,.246,1),uv(ox,.246*1.28,1),uv(oz,.246*1.28,1)};
        data.detailUV={uv(ox,14.7),uv(oz,14.7),uv(ox,1.953),uv(oz,1.953)};
        data.fieldUV={uv(ox,.061),uv(oz,.061),uv(ox,.047),uv(oz,.047)};
        data.airUV={uv(ox,.042),uv(oz,.042),uv(ox,.00133,100),uv(oz,.00133,100)};
        data.coarseUV={uv(ox,.317),uv(oz,.317),uv(ox,.0078,512),uv(oz,.0078,512)};
    }
    if(l.enabled){
        float pixels=float(768+256*l.quality);
        data.scene.z=1.f/pixels;
        float nearEnd=l.cascades==1?l.reach:l.cascades==2?.24f*l.reach:.09f*l.reach;
        float midEnd=l.cascades==3?.33f*l.reach:l.reach;
        data.splits={nearEnd,midEnd,l.reach,float(l.cascades)};
        float texel[3]{},inverse[3]{},ends[3]{nearEnd,midEnd,l.reach};
        // A rotation-invariant sphere around the frustum section keeps
        // scale stable under yaw. Each orthographic tile snaps separately.
        for(int i=0;i<l.cascades;++i){
            float split=ends[i],half=split*.5f;
            float radius=std::ceil(1.04f*std::sqrt(half*half+split*split*cot*cot*(1+aspect*aspect)));
            float depth=radius*2+145;
            V3 centre=eye+d*half;
            auto basis=XMMatrixLookAtLH(point(centre+sun*(radius+144)),point(centre),dir(lightUp));
            auto clip=basis*XMMatrixOrthographicLH(radius*2,radius*2,.1f,depth);
            auto anchor=XMVectorScale(clip.r[3],pixels*.5f);
            if(ox||oz){
                XMFLOAT4X4 viewLight;
                XMStoreFloat4x4(&viewLight,clip);
                double u=(viewLight._11*ox+viewLight._31*oz)*pixels*.5;
                double v=(viewLight._12*ox+viewLight._32*oz)*pixels*.5;
                anchor=XMVectorSubtract(anchor,XMVectorSet(float(std::remainder(u,1.)),float(std::remainder(v,1.)),0,0));
            }
            auto snap=XMVectorScale(XMVectorSubtract(XMVectorRound(anchor),anchor),2.f/pixels);
            clip.r[3]=XMVectorAdd(clip.r[3],XMVectorSet(XMVectorGetX(snap),XMVectorGetY(snap),0,0));
            XMStoreFloat4x4(&data.atlasVP[i],clip);
            XMStoreFloat4x4(&data.fromLight[i],XMMatrixInverse(nullptr,clip));
            texel[i]=radius*2/pixels;inverse[i]=1.f/(depth-.1f);
        }
        data.shadowVP=data.atlasVP[l.cascades-1];
        data.texelSpan={texel[0],texel[1],texel[2],l.transition};
        data.invDepth={inverse[0],inverse[1],inverse[2],0};
        data.transport={l.bounce?1.f:0.f,l.indirect,l.occlusion,space.weather.wind};
        if(l.bounce){
            data.rayConfig={0,l.trace?float(l.rays):l.bounces>1?8.f:0.f,l.rayRange,l.trace?l.reflection:0};
            data.traceMode.x=float(l.bounces);
        }
        auto originCell=[](float v,float r){return std::floor(v*.4f)*2.5f-r;};
        data.gridOrigin={originCell(cam.target.x,27.5f),originCell(cam.target.y,10.f),originCell(cam.target.z,27.5f),2.5f};
        if(ox||oz){
            data.gridOrigin.x=float(std::floor((ox+cam.target.x)/2.5)*2.5-27.5-ox);
            data.gridOrigin.z=float(std::floor((oz+cam.target.z)/2.5)*2.5-27.5-oz);
        }
        data.medium={l.extinction*.001f,l.baseHeight,1.f/l.falloff,l.scatter};
        float width=float(80+32*l.quality);
        data.fogGrid={width,width*.5625f,l.shafts&&l.extinction>0?float(l.samples):0.f,0};
        float radians=XMConvertToRadians(l.azimuth);
        data.windData={std::cos(radians),std::sin(radians),l.windField?l.gust:0.f,XM_2PI/l.wavelength};
        if(ox||oz){
            double a=double(data.windData.x)*data.windData.w,b=double(data.windData.y)*data.windData.w;
            data.windPhase.x=phase(a,b);data.windPhase.y=phase(-b,a);
            data.traceMode.y=phase(2.36*a+.46*b,2.36*b-.46*a)-2.36f*data.windPhase.x+.46f*data.windPhase.y;
        }
    }
    data.billboard=XMMATRIX(dir(right),dir(up),dir(d),XMVectorSet(0,0,0,1));
    return data;
}
struct Instance {
    XMFLOAT4 x,y,z;
    unsigned base{}; // BGRA8, A carries the surface kind and two flags
    XMFLOAT4 params;
    XMFLOAT3 surface;
};
// Linear and sRGB variants cannot share an SRV or a mip chain. Entries stay
// alive for both editor views, with content comparison once per view.
#include "virtual_color.inl"
struct MapPool {
    ColorCache colors;
    struct Texture {
        std::string bytes;
        ComPtr<ID3D11ShaderResourceView> view;
        unsigned seen{};
        std::shared_ptr<ColorSource> virtualMap;
        size_t accounted{};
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
            used-=t.accounted;
            return true;
        });
    }
    ID3D11ShaderResourceView* get(std::string key,const std::string& bytes,bool srgb,const studio::ImagePixels* prepared=nullptr,bool baseColor=false){
        if(bytes.empty())return nullptr;
        bool pageable=baseColor&&colors.enabled;
        key.insert(key.begin(),pageable?'v':srgb?'s':'l');
        auto& t=textures[key];
        if(t.seen==serial)return t.view.Get();
        t.seen=serial;
        if(t.bytes==bytes)return t.view.Get();
        used-=t.accounted;
        t.view.Reset();t.virtualMap.reset();t.accounted=0;t.bytes=bytes;
        UINT w=0,h=0;
        std::vector<BYTE> scratch;
        const BYTE* pixels=nullptr;
        if(prepared&&prepared->width&&prepared->height&&prepared->width<=4096&&prepared->height<=4096&&
           prepared->rgba.size()==size_t(prepared->width)*prepared->height*4){
            w=prepared->width;h=prepared->height;
            pixels=prepared->rgba.data();
        }else{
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
            if(FAILED(bitmap->GetSize(&w,&h))||!w||!h||w>4096||h>4096)return nullptr;
            check(wic->CreateFormatConverter(&rgb),"Create material converter");
            if(FAILED(rgb->Initialize(bitmap.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                      nullptr,0,WICBitmapPaletteTypeCustom)))return nullptr;
            scratch.resize(w*h*4);
            if(FAILED(rgb->CopyPixels(nullptr,w*4,UINT(scratch.size()),scratch.data())))return nullptr;
            pixels=scratch.data();
        }
        const size_t bytesNeeded=(size_t(w)*h*16+2)/3;
        if(used+bytesNeeded>size_t(384)*1024*1024){
            // May be a transient overlap between two projects.
            t.bytes.clear();return nullptr;
        }
        // Charge the whole decoded chain to the asset budget, even when
        // virtualized. Only the tail and demanded tiles occupy GPU memory.
        if(pageable&&w==h&&(w==1024||w==2048||w==4096)){
            t.virtualMap=std::make_shared<ColorSource>();
            t.virtualMap->create(device,colors.id(),pixels,w,scratch);
            w=h=256;pixels=scratch.data();
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> tex;
        check(device->CreateTexture2D(&desc,nullptr,&tex),"Create material texture");
        check(device->CreateShaderResourceView(tex.Get(),nullptr,&t.view),"Create material view");
        commands->UpdateSubresource(tex.Get(),0,nullptr,pixels,w*4,0);
        commands->GenerateMips(t.view.Get());
        used+=bytesNeeded;t.accounted=bytesNeeded;
        if(t.virtualMap)colors.add(t.view.Get(),t.virtualMap);
        return t.view.Get();
    }
    ID3D11ShaderResourceView* projectMap(const studio::Project& p,const std::string& key,bool srgb,bool baseColor=false){
        auto* a=key.empty()?nullptr:p.asset(key);
        return a&&a->kind==studio::Kind::Image?get(key,a->data,srgb,a->decoded.get(),baseColor):nullptr;
    }
};
struct Surface {
    UINT flags{};
    float normalScale{1},occlusion{1},alphaCutoff{};
    float uvScale{1};
    UINT vtLevels{},vtID{},reserved{};
    bool operator==(const Surface&) const=default;
};
struct Section {
    UINT first{},count{},liveSurface{};
    Surface surface;
    std::array<ID3D11ShaderResourceView*,5> maps{};
    void bind(UINT i,ID3D11ShaderResourceView* srv){
        if(srv){surface.flags|=1u<<i;maps[i]=srv;}
    }
    void overrides(MapPool& cache,const studio::Project& p,const Object3D& o){
        liveSurface=o.liveSurface;
        surface.uvScale=o.uvScale;
        bind(0,cache.projectMap(p,o.albedoMap,true,true));
        bind(1,cache.projectMap(p,o.normalMap,false));
        bind(2,cache.projectMap(p,o.metalRoughMap,false));
        bind(3,cache.projectMap(p,o.aoMap,false));
        bind(4,cache.projectMap(p,o.emissiveMap,true));
    }
};
bool painted(const Object3D& o){
    return o.liveSurface||!o.albedoMap.empty()||!o.normalMap.empty()||!o.metalRoughMap.empty()||
           !o.aoMap.empty()||!o.emissiveMap.empty();
}
// Conservative world-space boxes and Direct3D frusta. The perspective and
// light cameras need independent culling: unseen objects can still cast shadows.
struct Bounds {
    V3 lo{1e30f,1e30f,1e30f},hi{-1e30f,-1e30f,-1e30f};
    void include(V3 v){
        lo={std::min(lo.x,v.x),std::min(lo.y,v.y),std::min(lo.z,v.z)};
        hi={std::max(hi.x,v.x),std::max(hi.y,v.y),std::max(hi.z,v.z)};
    }
    Bounds atWater(float amplitude) const{
        return {{lo.x,-amplitude,lo.z},{hi.x,amplitude,hi.z}};
    }
    Bounds transformed(FXMMATRIX m) const{
        auto c=(lo+hi)*.5f,h=(hi-lo)*.5f;
        auto centre=XMVector3Transform(XMVectorSet(c.x,c.y,c.z,1),m);
        auto radius=XMVectorAdd(XMVectorScale(XMVectorAbs(m.r[0]),h.x),
                    XMVectorAdd(XMVectorScale(XMVectorAbs(m.r[1]),h.y),XMVectorScale(XMVectorAbs(m.r[2]),h.z)));
        XMFLOAT3 a,b;
        XMStoreFloat3(&a,XMVectorSubtract(centre,radius));XMStoreFloat3(&b,XMVectorAdd(centre,radius));
        return {{a.x,a.y,a.z},{b.x,b.y,b.z}};
    }
};
struct Frustum {
    XMFLOAT4 planes[6];
    void set(const XMFLOAT4X4& m){
        auto v=XMMatrixTranspose(XMLoadFloat4x4(&m));
        for(int i=0;i<3;++i){
            XMStoreFloat4(&planes[i*2],i==2?v.r[i]:XMVectorAdd(v.r[3],v.r[i]));
            XMStoreFloat4(&planes[i*2+1],XMVectorSubtract(v.r[3],v.r[i]));
        }
    }
    bool sees(const Bounds& box) const{
        for(auto& q:planes){
            float distance=q.w+q.x*(q.x<0?box.lo.x:box.hi.x)+q.y*(q.y<0?box.lo.y:box.hi.y)
                              +q.z*(q.z<0?box.lo.z:box.hi.z);
            if(distance<-.0001f)return false;
        }
        return true;
    }
};
#include "virtual_clusters.inl"
struct RayVertex {V3 p;unsigned rgb;};
struct Mesh {
    // Stable subobjects of a map-owned Model. The proxy keeps the same
    // material ranges, but reuses the original instance and cascade spans.
    Mesh* coarse{};
    std::vector<Bounds> influences;
    std::shared_ptr<ClusterMesh> clusters;
    std::vector<ClusterDraw> runs;
    std::shared_ptr<const std::vector<RayVertex>> traceVertices;
    ComPtr<ID3D11Buffer> geometry,indexBuffer;
    unsigned vertices{},start{},page{};
    bool skin{};
    Bounds bounds;
    // One stream per mesh. The overlap is shared between the two draw ranges.
    std::vector<Instance> shadows,batch,colors;
    struct Ring {std::vector<Instance> shadows,batch;};
    std::array<Ring,2> outer;
    UINT skip[3]{},casters[3]{};
    bool queued{};
    void clear(){
        shadows.clear();batch.clear();colors.clear();runs.clear();queued=false;
        for(auto& ring:outer){ring.shadows.clear();ring.batch.clear();}
    }
    bool empty() const{return !queued;}
    // Pack far-only → near on the shadow side, near → far on the shared side.
    // Each cascade draws one contiguous subrange, with no duplicate GPU uploads.
    void pack(unsigned nested){
        for(unsigned i=0;;++i){
            skip[i]=UINT(shadows.size());
            casters[i]=UINT(shadows.size()+batch.size());
            if(i==nested)break;
            auto& ring=outer[i];
            shadows.insert(shadows.begin(),ring.shadows.begin(),ring.shadows.end());
            batch.insert(batch.end(),ring.batch.begin(),ring.batch.end());
        }
        for(unsigned i=0;i<=nested;++i)skip[i]=UINT(shadows.size())-skip[i];
    }
    std::vector<Section> sections;
    void upload(ID3D11Device* device,const Triangles& sourceData){
        upload(device,studio::detailVertices(sourceData));
    }
    template<typename Vertex>
    void upload(ID3D11Device* device,const std::vector<Vertex>& sourceData,bool triangleList=true){
        if(sourceData.empty())return;
        // A bounded direct-mapped cache recovers locality after glTF/OBJ
        // expansion. Compare every attribute, including UV seams and skin
        // weights. A hash collision is just a miss. Keep section offsets in
        // original index units for the main pass and every shadow cascade.
        const auto* data=&sourceData;
        std::vector<Vertex> packed;
        if(triangleList&&sourceData.size()>=72){
            std::array<UINT,4096> recent{};
            std::vector<UINT> indices;
            indices.reserve(sourceData.size());packed.reserve(sourceData.size()/2);
            for(auto& v:sourceData){
                auto bytes=std::string_view(reinterpret_cast<const char*>(&v),sizeof(v));
                auto& slot=recent[std::hash<std::string_view>{}(bytes)&(recent.size()-1)];
                if(!slot||std::memcmp(&packed[slot-1],&v,sizeof(v))!=0){
                    packed.push_back(v);slot=UINT(packed.size());
                }
                indices.push_back(slot-1);
            }
            if(packed.size()*10<sourceData.size()*9){
                D3D11_BUFFER_DESC ib{};
                ib.Usage=D3D11_USAGE_IMMUTABLE;ib.BindFlags=D3D11_BIND_INDEX_BUFFER;
                ib.ByteWidth=UINT(indices.size()*sizeof(UINT));
                D3D11_SUBRESOURCE_DATA initial{indices.data(),0,0};
                check(device->CreateBuffer(&ib,&initial,&indexBuffer),"Upload triangle indices");
                data=&packed;
            }
        }
        D3D11_BUFFER_DESC desc{};
        desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.ByteWidth=UINT(data->size()*sizeof(Vertex));
        desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{data->data(),0,0};
        check(device->CreateBuffer(&desc,&init,&geometry),"Upload 3D mesh");
        if constexpr(std::is_same_v<Vertex,GltfVertex>){
            bounds={};
            for(auto& v:sourceData)bounds.include(v.pos);
            if(sourceData.size()<=6144&&sourceData.size()%3==0){
                auto rays=std::make_shared<std::vector<RayVertex>>();
                rays->reserve(sourceData.size());
                for(auto& v:sourceData)rays->push_back({v.pos,v.color});
                traceVertices=std::move(rays);
            }
        }
        if constexpr(std::is_same_v<Vertex,studio::GltfSkinVertex>){
            for(auto& v:sourceData)for(int j=0;j<4;++j)if(v.weights[j]>0){
                auto id=v.joints[j];
                if(id>=influences.size())influences.resize(size_t(id)+1);
                influences[id].include(v.vertex.pos);
            }
        }
        vertices=unsigned(sourceData.size());
        skin=sizeof(Vertex)==sizeof(studio::GltfSkinVertex);
    }
};
struct Model {
    std::string bytes;
    std::weak_ptr<const void> prepared;
    bool streamed{};
    bool refreshSource(const studio::Asset& asset){
        // Streamed geometry is immutable. A reload obtains a fresh shared
        // object, even if its size and filename match the previous model.
        if(asset.parsedGltf||asset.parsedObj){
            std::shared_ptr<const void> handle=asset.parsedGltf;
            if(!handle)handle=asset.parsedObj;
            if(streamed&&prepared.lock()==handle)return false;
            prepared=handle;streamed=true;
            std::string{}.swap(bytes);
            return true;
        }
        if(!streamed&&bytes==asset.data)return false;
        prepared.reset();streamed=false;bytes=asset.data;
        return true;
    }
    Mesh mesh;
    studio::GltfModel imported;
    bool used{},paged{};
    struct Proxy {
        Mesh mesh;
        std::vector<std::pair<unsigned,unsigned>> sections;
    };
    std::array<Proxy,3> levels;
    void build(ID3D11Device* device,const std::vector<GltfVertex>& vertices){
        if(paged&&vertices.size()>=8192*3){
            auto cluster=std::make_shared<ClusterMesh>();
            std::vector<GltfVertex> low;
            cluster->build(vertices,imported.parts,low);
            if(low.size()<vertices.size()){
                mesh.clusters=std::move(cluster);
                mesh.upload(device,low,false);
                for(auto& c:mesh.clusters->clusters){
                    mesh.bounds.include(c.bounds.lo);mesh.bounds.include(c.bounds.hi);
                }
            }
        }
        if(!mesh.geometry)mesh.upload(device,vertices);
        for(int i=0;i<((paged&&vertices.size()>=8192*3)?3:2);++i){
            auto reduced=studio::makeDetailMesh(vertices,imported.parts,i+1);
            if(reduced.vertices.empty())continue;
            auto& proxy=levels[i];
            proxy.mesh.upload(device,reduced.vertices);
            if(proxy.mesh.traceVertices&&(!mesh.traceVertices||mesh.traceVertices->size()>1536))
                mesh.traceVertices=proxy.mesh.traceVertices;
            proxy.sections=std::move(reduced.sections);
        }
        if(paged&&vertices.size()>=8192*3){
            auto& low=levels[2].mesh.geometry?levels[2].mesh:levels[1].mesh.geometry?levels[1].mesh:levels[0].mesh;
            if(low.geometry&&low.vertices<levels[1].mesh.vertices)levels[1].mesh.coarse=&low;
            if(low.geometry&&low.vertices<mesh.vertices)mesh.coarse=&low;
            if(low.geometry&&low.vertices<levels[0].mesh.vertices)levels[0].mesh.coarse=&low;
        }
    }
    Mesh& choose(const Object3D& o,const XMFLOAT4& eye){
        if(!o.detail.enabled||mesh.skin||(!levels[0].mesh.geometry&&!levels[1].mesh.geometry))return mesh;
        float extent=imported.pose?o.size.y*std::max({1.f,imported.extent.x,imported.extent.z}):
            std::max({o.size.x,o.size.y,o.size.z});
        V3 delta=o.pos-V3{eye.x,eye.y,eye.z};
        auto level=studio::detailIndex(o.detail,delta.x*delta.x+delta.y*delta.y+delta.z*delta.z,extent);
        for(int i=level-1;i>=0;--i)if(levels[i].mesh.geometry)return levels[i].mesh;
        return mesh;
    }
    void ranges(MapPool& cache,const std::string& name){
        mesh.sections.clear();
        if(imported.images.empty())return;
        for(auto& proxy:levels)proxy.mesh.sections.clear();
        unsigned sectionIndex=0;
        for(auto& p:imported.parts){
            Section s;
            s.first=p.first;s.count=p.count;
            if(mesh.clusters){
                auto& span=mesh.clusters->ranges.at(sectionIndex);
                s.first=span.first;s.count=span.second;
            }
            s.surface.normalScale=p.normalScale;s.surface.occlusion=p.occlusion;
            s.surface.alphaCutoff=p.alphaCutoff;
            for(unsigned i=0;i<p.maps.size();++i){
                auto id=p.maps[i];
                if(id<0||id>=int(imported.images.size()))continue;
                s.bind(i,cache.get(name+"/"+std::to_string(id),imported.images[id],i==0||i==4,nullptr,i==0));
            }
            for(auto& proxy:levels)if(sectionIndex<proxy.sections.size()){
                auto [offset,count]=proxy.sections[sectionIndex];
                if(count){
                    auto part=s;part.first=offset;part.count=count;
                    proxy.mesh.sections.push_back(std::move(part));
                }
            }
            ++sectionIndex;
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
    std::array<Mesh,12> primitives;
    std::map<std::string,Model> models;
    std::vector<Mesh*> batches;
    MapPool images;
    bool virtualGeometry{};
    // Shared grid vertices, 16x16-cell blocks. Contiguous blocks are merged
    // into draw ranges separately for the sun and view, with no frame uploads.
    struct Range { unsigned offset{},count{}; };
    struct Block {
        Bounds bounds,wetBounds;
        int x{},z{};
        bool refine{};
        std::array<Range,3> ranges{};
        Range wet;
        Range choose(const XMFLOAT4& eye,bool simplify) const{
            if(!simplify||refine||!ranges[1].count)return ranges[0];
            float dx=eye.x-std::clamp(eye.x,bounds.lo.x,bounds.hi.x);
            float dz=eye.z-std::clamp(eye.z,bounds.lo.z,bounds.hi.z);
            float d2=dx*dx+dz*dz;
            // Preserve every terrain sample near the player, around props,
            // in shadow maps and anywhere a shoreline crosses the block.
            return ranges[d2<70*70?0:d2<145*145?1:2];
        }
    };
    ComPtr<ID3D11Buffer> fieldIndices;
    std::vector<Block> blocks;
    Mesh ground,lake;
    bool lakeEnabled{};
    Frustum eyeFrustum,lightFrustum;
    Frustum inner[2];
    unsigned nested{};
    bool wideWind{};
    XMFLOAT4 detailEye{};
    studio::Terrain cached;
    std::vector<studio::GltfBone> stream,palette;
    // Repeated scenery with identical map bindings shares a single draw.
    using MaterialKey=std::tuple<std::uintptr_t,float,unsigned,std::array<std::string,5>>;
    std::map<MaterialKey,Mesh> overrides;
    unsigned instances{},paletteBase{},skinned{};
    void begin(ID3D11Device* device,ID3D11DeviceContext* commands,const Camera& camera){
        detailEye=camera.eyeTime;
        wideWind=camera.windData.z>0;
        eyeFrustum.set(camera.viewProj);
        lightFrustum.set(camera.shadowVP);
        nested=unsigned(std::max(0,int(camera.splits.w)-1));
        for(unsigned i=0;i<nested;++i)inner[i].set(camera.atlasVP[i]);
        images.begin(device,commands);
        for(int i=0;i<int(primitives.size());i++){
            auto& m=primitives[i];
            if(!m.geometry&&i!=int(Mesh3D::Model))m.upload(device,shape(i));
            m.clear();
        }
        std::erase_if(models,[](const auto& pair){return !pair.second.used;});
        for(auto& [_,m]:models){m.mesh.clear();for(auto& proxy:m.levels)proxy.mesh.clear();m.used=false;}
        batches.clear();stream.clear();overrides.clear();ground.clear();lake.clear();
        instances=skinned=paletteBase=0;
    }
    Mesh& lookup(ID3D11Device* device,const studio::Project& project,const Object3D& item,float time,
                 const studio::Space* scene=nullptr){
        if(item.shape==Mesh3D::Pilot)return primitives[unsigned(Mesh3D::Sphere)];
        if(item.shape!=Mesh3D::Model){
            auto index=unsigned(item.shape);
            return primitives[index<=unsigned(Mesh3D::Pyramid)?index:0];
        }
        if(auto* asset=project.asset(item.mesh)){
            auto& m=models[item.mesh];
            if(!m.used&&(m.refreshSource(*asset)||m.paged!=virtualGeometry)){
                m.paged=virtualGeometry;
                m.mesh={};m.imported={};m.levels={};
                std::string error;
                if(studio::gltfName(item.mesh)){
                    if(asset->parsedGltf?(m.imported=*asset->parsedGltf,true):studio::parseGltf(m.bytes,m.imported,error)){
                        if(!m.imported.clips.empty()||m.imported.joints){
                            std::vector<studio::GltfSkinVertex> bind;
                            studio::gltfSkin(m.imported,bind);
                            m.mesh.upload(device,bind);
                        }else{
                            std::vector<GltfVertex> vertices;
                            studio::sampleGltf(m.imported,{},0,vertices);
                            m.build(device,vertices);
                        }
                    }
                }else{
                    Triangles vertices;
                    if(asset->parsedObj)m.build(device,studio::detailVertices(*asset->parsedObj));
                    else if(studio::parseObj(m.bytes,vertices,error))m.build(device,studio::detailVertices(vertices));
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
                studio::bindTracks(state,item);
                if(scene)studio::bindFooting(state,item,*scene);
                studio::bindRetarget(state,item,project);
                if(!studio::gltfPalette(m.imported,state,palette)||palette.empty()||
                   stream.size()+palette.size()>524288)return primitives[0];
                paletteBase=UINT(stream.size());
                stream.insert(stream.end(),palette.begin(),palette.end());
            }
            if(m.mesh.geometry)return m.choose(item,detailEye);
        }
        return primitives[0];
    }
    Mesh& surface(Mesh& sourceMesh,const studio::Project& p,const Object3D& item){
        if(!painted(item)&&(item.uvScale==1||sourceMesh.sections.empty()))return sourceMesh;
        auto [it,added]=overrides.try_emplace(MaterialKey{
            reinterpret_cast<std::uintptr_t>(sourceMesh.geometry.Get()),item.uvScale,item.liveSurface,
            {item.albedoMap,item.normalMap,item.metalRoughMap,item.aoMap,item.emissiveMap}});
        auto& result=it->second;
        if(!added)return result;
        result.geometry=sourceMesh.geometry;result.vertices=sourceMesh.vertices;
        result.indexBuffer=sourceMesh.indexBuffer;result.clusters=sourceMesh.clusters;
        result.bounds=sourceMesh.bounds;result.traceVertices=sourceMesh.traceVertices;
        result.skin=sourceMesh.skin;result.sections=sourceMesh.sections;
        result.influences=sourceMesh.influences;
        if(result.sections.empty())result.sections.emplace_back().count=result.vertices;
        for(auto& sec:result.sections)sec.overrides(images,p,item);
        return result;
    }
    void terrain(ID3D11Device* d,const studio::Project& project,const studio::Terrain& t,bool ocean,float amplitude){
        if(!t.valid())return;
        if(!ground.geometry||lakeEnabled!=ocean||cached!=t){
            cached=t;ground={};lake={};lakeEnabled=ocean;
            std::vector<GltfVertex> grid(t.heights.size());
            for(int z=0;z<t.n;++z)for(int x=0;x<t.n;++x){
                auto i=z*t.n+x;
                auto& vert=grid[i];
                auto dx=t.point(std::min(t.n-1,x+1),z)-t.point(std::max(0,x-1),z);
                auto dz=t.point(x,std::min(t.n-1,z+1))-t.point(x,std::max(0,z-1));
                vert.pos=t.point(x,z);vert.normal=normal(cross(dz,dx));
                vert.emission=t.paint[i]*(1.f/255); // custom terrain varying, never glow
            }
            ground.upload(d,grid,false);
            blocks.clear();
            std::vector<unsigned> indices;
            indices.reserve(6*(t.n-1)*(t.n-1));
            constexpr int tile=16;
            // The 16-cell boundary is never decimated. On coarser rings use
            // a fan only in the cells touching it, so any two LODs share an
            // identical edge, including corner cells and steep silhouettes.
            for(int z=0;z<t.n-1;z+=tile)for(int x=0;x<t.n-1;x+=tile){
                Block b;
                b.x=x;b.z=z;
                int endX=std::min(t.n-1,x+tile),endZ=std::min(t.n-1,z+tile);
                for(int v=z;v<=endZ;++v)for(int u=x;u<=endX;++u)
                    b.bounds.include(grid[v*t.n+u].pos);
                b.refine=endX-x<tile||endZ-z<tile||
                         (lakeEnabled&&b.bounds.lo.y<0&&b.bounds.hi.y>=0);
                blocks.push_back(b);
            }
            bool lod=t.n>=65;
            for(int level=0;level<(lod?3:1);++level)for(auto& b:blocks){
                if(level&&b.refine)continue;
                int size=1<<level;
                auto& range=b.ranges[level];
                range.offset=UINT(indices.size());
                int lastZ=std::min(t.n-1,b.z+tile),lastX=std::min(t.n-1,b.x+tile);
                for(int v=b.z;v<lastZ;v+=size)for(int u=b.x;u<lastX;u+=size){
                    int i=v*t.n+u,down=size*t.n;
                    if(size==1||(u>b.x&&u+size<lastX&&v>b.z&&v+size<lastZ)){
                        for(int k:{i,i+down,i+size,i+size,i+down,i+down+size})
                            indices.push_back(k);
                        continue;
                    }
                    int center=i+(down+size)/2;
                    auto edge=[&](int first,int step,bool seam){
                        for(int k=0;k<size;){
                            indices.push_back(center);
                            indices.push_back(first+k*step);
                            k+=seam?1:size;
                            indices.push_back(first+k*step);
                        }
                    };
                    edge(i,t.n,u==b.x);
                    edge(i+down,1,v+size==lastZ);
                    edge(i+down+size,-t.n,u+size==lastX);
                    edge(i+size,-1,v==b.z);
                }
                range.count=UINT(indices.size())-range.offset;
            }
            // Mesh water only where at least one corner is submerged.
            // A second index range and a vertex projection avoid duplicating
            // up to 393,216 packed vertices for a fully flooded height field.
            if(lakeEnabled){
                bool wet=false;
                for(auto& b:blocks)if(b.bounds.lo.y<0){
                    b.wet.offset=UINT(indices.size());
                    int endX=std::min(t.n-1,b.x+tile),endZ=std::min(t.n-1,b.z+tile);
                    for(int z=b.z;z<endZ;++z)for(int x=b.x;x<endX;++x){
                        int i=z*t.n+x;
                        if(std::min({t.heights[i],t.heights[i+1],t.heights[i+t.n],t.heights[i+t.n+1]})>=0)continue;
                        for(int k:{i,i+t.n,i+1,i+1,i+t.n,i+t.n+1}){
                            indices.push_back(k);
                            b.wetBounds.include(grid[k].pos);
                        }
                    }
                    b.wet.count=UINT(indices.size())-b.wet.offset;
                    wet|=b.wet.count>0;
                }
                if(wet){
                    lake.geometry=ground.geometry;
                    lake.vertices=ground.vertices;
                }
            }
            D3D11_BUFFER_DESC desc{};
            desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
            desc.Usage=D3D11_USAGE_IMMUTABLE;
            desc.ByteWidth=UINT(indices.size()*sizeof(unsigned));
            D3D11_SUBRESOURCE_DATA init{indices.data(),0,0};
            check(d->CreateBuffer(&desc,&init,fieldIndices.ReleaseAndGetAddressOf()),"Upload terrain indices");
        }
        Section material;
        material.count=ground.vertices;
        material.bind(0,images.projectMap(project,t.grass,true));
        material.bind(1,images.projectMap(project,t.rock,true));
        ground.sections={material};
        add(ground,XMMatrixIdentity(),0xffffff,18,0,.88f,0);
        if(ocean&&lake.vertices){
            for(const auto& b:blocks)if(b.wet.count&&eyeFrustum.sees(b.wetBounds.atWater(amplitude))){
                lake.bounds=ground.bounds.atWater(amplitude);
                add(lake,XMMatrixIdentity(),0xffffff,21,0,.22f,0);
                break;
            }
        }
    }
    void add(Mesh& mesh,FXMMATRIX world,unsigned rgb,float kind,float glow,float rough,float sel,float seed=0,float metallic=0,float flash=0,bool authored=false,bool canopy=false){
        if(!mesh.vertices||instances>=49152)return;
        // Linear blend skinning is a convex combination of joint positions.
        // The union of the transformed influence boxes encloses every vertex.
        Bounds posed;
        if(mesh.skin&&mesh.influences.size()<=palette.size()){
            for(size_t i=0;i<mesh.influences.size();++i){
                const auto& box=mesh.influences[i];
                if(box.lo.x>box.hi.x)continue;
                XMFLOAT4X4 pose(palette[i].position);
                auto joint=box.transformed(XMLoadFloat4x4(&pose));
                posed.include(joint.lo);posed.include(joint.hi);
            }
        }
        bool eye=true,light=true;
        bool crown=kind==19||canopy;
        bool moving=(&mesh==&primitives[9]||crown);
        unsigned region=0;
        if(!mesh.skin||posed.lo.x<=posed.hi.x){
            Bounds bounds=(mesh.skin?posed:mesh.bounds).transformed(world);
            if(moving){
                float wind=(wideWind?.48f:.18f)*(bounds.hi.y-bounds.lo.y);
                if(crown)wind*=.15f;
                bounds.lo.x-=wind;bounds.hi.x+=wind;
                bounds.lo.z-=wind;bounds.hi.z+=wind;
            }
            eye=eyeFrustum.sees(bounds);
            light=(&mesh!=&primitives[aura] && &mesh!=&lake && lightFrustum.sees(bounds));
            if(!eye&&!light)return;
            while(light&&region<nested&&!inner[region].sees(bounds))++region;
        }
        if(mesh.empty()){batches.push_back(&mesh);mesh.queued=true;}
        Instance a;
        auto t=XMMatrixTranspose(world);
        XMStoreFloat4(&a.x,t.r[0]);XMStoreFloat4(&a.y,t.r[1]);XMStoreFloat4(&a.z,t.r[2]);
        unsigned wind=moving?64u:0u;
        unsigned tag=unsigned(kind)|wind|(authored?128u:0u);
        a.base=(rgb&0x00ffffffu)|(tag<<24);
        a.params={glow,rough,sel,seed};
        a.surface={metallic,flash,mesh.skin?float(paletteBase):0.f};
        if(mesh.skin)++skinned;
        if(!region)(!light?mesh.colors:!eye?mesh.shadows:mesh.batch).push_back(a);
        else {
            auto& ring=mesh.outer[region-1];
            (eye?ring.batch:ring.shadows).push_back(a);
        }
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
        if(mesh==9&&space.frontier.enabled)rot.x=0;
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
    void flock(){
        // Independent world-space orbits. Groups fade in beyond the near
        // canopy and bank during their glide, never tracking a camera turn.
        selected=0;
        auto eye=space.camera.target;
        constexpr float extent=97;
        double ax=space.terrain.offsetX,az=space.terrain.offsetZ;
        int gx=int(std::floor((eye.x+ax)/extent)),gz=int(std::floor((eye.z+az)/extent));
        for(int j=gz-2;j<=gz+2;++j)for(int i=gx-2;i<=gx+2;++i){
            unsigned seed=unsigned(i)*2654435761u^unsigned(j)*2246822519u^unsigned(space.frontier.seed)*47677u;
            float phase=time*.16f+random(seed)*XM_2PI;
            float s=std::sin(phase),c=std::cos(phase);
            float x=float(double(i)*extent-ax)+(.39f+random(seed)*.19f)*extent+25*s;
            float z=float(double(j)*extent-az)+(.21f+random(seed)*.33f)*extent+25*c;
            float distance=std::hypot(eye.x-x,eye.z-z);
            if(distance<28||distance>141)continue;
            if((x-eye.x)*data.forward.x+(z-eye.z)*data.forward.z < -26)continue;
            float h=std::max(0.f,space.terrain.height(x,z))+11+random(seed)*5;
            float k=std::min({1.f,(distance-28)*.06f,(141-distance)*.049f});
            for(int b=0;b<5;++b){
                float flight=phase+.62f*b;
                float beat=.28f+.72f*std::max(0.f,std::sin(flight*2));
                float spread=9+28*beat*std::sin(time*5.68f+2.267f*b);
                float bank=12*std::sin(flight*.91f);
                float side=((b&1)?1.f:-1.f)*b*1.33f;
                V3 at{x+c*1.42f*b-s*side,h+1.22f*std::sin(flight*2),z-s*1.42f*b-c*side};
                root=transform({k,k,k},{0,90+XMConvertToDegrees(phase),bank},at);
                part(gem,{},{.156f,.125f,.56f},0x283551,0,.66f);
                for(float flip:{1.f,-1.f})
                    part(wing,{},{flip*.92f,.92f,.92f},0x233551,0,.74f,0,{0,0,flip*spread});
            }
        }
    }
    void object(ID3D11Device* device,const studio::Project& project,const Object3D& o,int focused){
        if(!o.visible)return;
        selected=(focused>0&&o.id==focused)?1.f:0.f;
        if(!selected&&o.role==Role3D::Wall&&!o.lightMarker)return;
        // Preserve off-screen casters in the local shadow volume. The asset
        // height alone is insufficient to bound arbitrary glTF, so do not
        // apply this coarse test to imported geometry.
        if(space.terrain.valid()&&!selected&&o.shape!=Mesh3D::Model){
            V3 delta=o.pos-space.camera.target;
            float r=1.12f*std::max({o.size.x,o.size.y,o.size.z})+2;
            float shadowRadius=space.lighting.enabled?space.lighting.reach*3:std::clamp(space.camera.distance*1.8f,26.f,99.f);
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
        if(space.frontier.enabled&&o.id<0&&o.role==Role3D::Decor&&!painted(o)){
            // Negative IDs are procedural, authored objects retain their
            // original transforms, materials and view distance.
            auto p=o.pos;
            auto delta=p-space.camera.target;
            float radius=32.f*float(space.frontier.radius);
            float distance=std::sqrt(delta.x*delta.x+delta.z*delta.z);
            if(distance>=radius)return;
            float fade=std::clamp((radius-distance)/std::min(16.f,radius*.36f),0.f,1.f);
            fade=fade*fade*(3-2*fade);
            if(fade<.005f)return;
            auto scale=o.size;
            if(fade<1){
                auto ground=space.terrain.height(p.x,p.z);
                p.y=ground+(p.y-ground)*fade;
                scale.y*=fade;
                scale.z*=.33f+.67f*fade;
                scale.x*=.33f+.67f*fade;
            }
            auto turns=o.rotation;
            bool crown=o.shape==Mesh3D::Model||o.shape==Mesh3D::Pyramid;
            bool wood=o.shape==Mesh3D::Cylinder;
            auto& mesh=wood?list.primitives[trunk]:list.lookup(device,project,o,time);
            list.add(mesh,transform(scale,turns,p),o.color,crown?19.f:wood?20.f:22.f,
                     o.glow,o.roughness,0,1-fade,o.metallic);
            return;
        }
        root=transform({1,1,1},o.rotation,o.pos);
        if(o.role==Role3D::Light){
            if(!o.lightMarker)return;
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
        auto& mesh=list.surface(list.lookup(device,project,o,time,&space),project,o);
        auto size=gltf?V3{o.size.y,o.size.y,o.size.y}:o.size;
        bool canopy=space.lighting.enabled&&o.shape==Mesh3D::Model&&o.role==Role3D::Decor&&
                    !mesh.skin&&!o.mesh.empty()&&o.mesh==space.frontier.canopy;
        list.add(mesh,XMMatrixScaling(size.x,size.y,size.z)*root,o.color,gltf?13.f:float(kind),o.glow,
            o.roughness,selected,0,o.metallic,o.flash,gltf&&o.authoredMaterial,canopy);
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
        list.virtualGeometry=space.virtualGeometry;
        list.images.colors.begin(space.virtualTextures);
        list.begin(device,dc,data);
        for(const auto& o:space.objects)object(device,project,o,focused);
        if(space.scenery)for(const auto& o:*space.scenery)object(device,project,o,focused);
        if(!space.pages||space.pages->empty())
            list.terrain(device,project,space.terrain,space.frontier.enabled&&space.frontier.lake,space.weather.waveHeight);
        selected=0;
        root=XMMatrixIdentity();
        for(const auto& s:space.sparks){
            float r=std::max(.015f,s.radius);
            part(gem,s.pos,{r,r*1.51f,r},s.color,.74f,.35f,0,{time*75,time*55,time*129});
            auraAt(s.pos,{r*4,r*4,1},s.color,.45f);
        }
        if(space.terrain.valid()){
            valley();
            if(space.frontier.enabled)flock();
        }else if(space.adventure)citadels();else ruins();
    }
};

#include "terrain_gpu.inl"
#include "weather_gpu.inl"
#include "lighting_gpu.inl"
#include "ray_scene.inl"
#include "instance_cache.inl"
#include "virtual_geometry.inl"
#include "postprocess.inl"
#include "temporal.inl"
struct Target {
    InstanceCache instances;
    SunAtlas sun;
    RayScene rays;
    LakeView water;
    FilmFrame film;
    TemporalHistory history;
    unsigned width{},height{},sampleCount{};
    ComPtr<ID3D11Texture2D> color,resolved;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID2D1Bitmap1> bitmap;
    void create(ID3D11Device* device,ID2D1DeviceContext* painter,UINT w,UINT h,UINT samples){
        if(width==w&&height==h&&samples==sampleCount)return;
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
        desc.Format=DXGI_FORMAT_R32_TYPELESS;
        desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> z;
        check(device->CreateTexture2D(&desc,nullptr,&z),"Create depth buffer");
        D3D11_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_D32_FLOAT;
        view.ViewDimension=samples>1?D3D11_DSV_DIMENSION_TEXTURE2DMS:D3D11_DSV_DIMENSION_TEXTURE2D;
        check(device->CreateDepthStencilView(z.Get(),&view,&depth),"Create depth view");
        width=w;height=h;sampleCount=samples;
    }
};
class Renderer {
    DrawList list_;
    ClusterCache clusters_;
    ComPtr<ID3D11PixelShader> demandPS_;
    TerrainGPU terrain_;
    CloudField clouds_;
    FilmChain film_;
    TemporalPass temporal_;
    std::array<Target,2> targets_{};
    ComPtr<ID3D11DeviceContext> deferred_;
    ComPtr<ID3D11VertexShader> worldVS_,depthVS_,skyVS_,skinVS_,skinDepthVS_,lakeVS_;
    ComPtr<ID3D11PixelShader> worldPS_,skyPS_,auraPS_,cutoutPS_,landscapePS_,solidPS_,waterPS_,graphPS_,livingWaterPS_;
    ComPtr<ID3D11ShaderResourceView> noiseField_;
    ComPtr<ID3D11InputLayout> layout_,skinLayout_,pageLayout_;
    ComPtr<ID3D11VertexShader> pageVS_,pageShadowVS_,pageWaterVS_;
    ComPtr<ID3D11Buffer> constants_,bones_,surface_,liveBuffer_;
    ComPtr<ID3D11ShaderResourceView> palette_;
    ComPtr<ID3D11SamplerState> tile_;
    ComPtr<ID3D11RasterizerState> state_;
    ComPtr<ID3D11PixelShader> fluxPS_,probePS_,volumePS_,hitPS_,reboundPS_;
    ComPtr<ID3D11SamplerState> fieldSampler_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11BlendState> addLight_;
    ComPtr<ID3D11DepthStencilState> noWrite_;
    UINT samples_{1},boneCapacity_{};
    static ComPtr<ID3DBlob> compile(const char* entry,const char* profile,bool skin=false){
        ComPtr<ID3DBlob> blob,log;
#ifdef FUYA_COMPILED_SCENE
        if(bakedProgram(entry,profile,skin,blob))return blob;
#endif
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
        auto page=vs("pageVS",pageVS_);
        vs("pageShadowVS",pageShadowVS_);
        vs("pageWaterVS",pageWaterVS_);
        constexpr auto vector3=DXGI_FORMAT_R32G32B32_FLOAT;
        const D3D11_INPUT_ELEMENT_DESC landLayout[]={
            {"POSITION",0,vector3,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,vector3,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"MATERIAL",0,DXGI_FORMAT_R32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0}
        };
        check(d->CreateInputLayout(landLayout,3,page->GetBufferPointer(),page->GetBufferSize(),&pageLayout_),"Create page layout");
        auto world=vs("worldVS",worldVS_);
        auto skin=vs("worldVS",skinVS_,true);
        vs("shadowVS",skinDepthVS_,true);
        ps("cutoutPS",cutoutPS_);ps("demandPS",demandPS_);
        ps("fluxPS",fluxPS_);ps("probePS",probePS_);ps("volumePS",volumePS_);
        ps("hitPS",hitPS_);ps("reboundPS",reboundPS_);
        vs("shadowVS",depthVS_);vs("skyVS",skyVS_);vs("lakeVS",lakeVS_);
        ps("worldPS",worldPS_);ps("skyPS",skyPS_);ps("auraPS",auraPS_);
        ps("landscapePS",landscapePS_);ps("solidPS",solidPS_);ps("shallows",waterPS_);
        ps("graphPS",graphPS_);ps("livingWater",livingWaterPS_);
        static_assert(sizeof(studio::GltfSkinVertex)==80&&sizeof(studio::GltfBone)==128);
        static_assert(sizeof(Surface)==32);
        static_assert(sizeof(GltfVertex)==48&&offsetof(GltfVertex,color)==24&&offsetof(GltfVertex,metallic)==28);
        static_assert(sizeof(Instance)==80&&offsetof(Instance,params)==52&&offsetof(Instance,surface)==68);
        constexpr auto data=DXGI_FORMAT_R32G32B32A32_FLOAT;
        constexpr auto per=D3D11_INPUT_PER_INSTANCE_DATA;
        const D3D11_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"MATERIAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"INST",0,data,1,0,per,1},{"INST",1,data,1,16,per,1},{"INST",2,data,1,32,per,1},
            {"INST",3,DXGI_FORMAT_R8G8B8A8_UNORM,1,48,per,1},{"INST",4,data,1,52,per,1},
            {"INST",5,DXGI_FORMAT_R32G32B32_FLOAT,1,68,per,1},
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
        uniform.ByteWidth=sizeof(studio::LiveShader);
        check(d->CreateBuffer(&uniform,nullptr,&liveBuffer_),"Create shader graph parameters");

        D3D11_SAMPLER_DESC sampler{};
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        sampler.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;
        sampler.MaxAnisotropy=1;sampler.MaxLOD=D3D11_FLOAT32_MAX;
        check(d->CreateSamplerState(&sampler,&sampler_),"Create comparison sampler");
        sampler.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        check(d->CreateSamplerState(&sampler,&fieldSampler_),"Create radiance sampler");
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.Filter=D3D11_FILTER_ANISOTROPIC;
        sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        sampler.MaxAnisotropy=4;
        check(d->CreateSamplerState(&sampler,&tile_),"Create material sampler");

        // A periodic scalar lattice shared by weathering, moving clouds,
        // foliage and the sky. Centre the non-repeating domain on the origin.
        constexpr int n=512;
        std::vector<BYTE> lattice(n*n);
        auto frac=[](float value){return value-std::floor(value);};
        for(int v=-n/2;v<n/2;++v)for(int u=-n/2;u<n/2;++u){
            float x=frac(u*.1031f),y=frac(v*.103f),z=frac(u*.0973f);
            float add=x*(y+33.33f)+y*(z+33.33f)+z*(x+33.33f);
            float value=frac((x+add+y+add)*(z+add));
            lattice[((v+n)%n)*n+(u+n)%n]=BYTE(value*255+.5f);
        }
        D3D11_TEXTURE2D_DESC noise{};
        noise.Width=noise.Height=n;
        noise.MipLevels=noise.ArraySize=noise.SampleDesc.Count=1;
        noise.Format=DXGI_FORMAT_R8_UNORM;
        noise.Usage=D3D11_USAGE_IMMUTABLE;
        noise.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA noiseData{lattice.data(),n,0};
        ComPtr<ID3D11Texture2D> scalar;
        check(d->CreateTexture2D(&noise,&noiseData,&scalar),"Create noise lattice");
        check(d->CreateShaderResourceView(scalar.Get(),nullptr,&noiseField_),"Create noise view");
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
    // A 256 m square in XZ, packed as 16 four-bit indices and a count.
    // Conservative sphere-to-cell overlap preserves vertical light shafts.
    ComPtr<ID3D11Texture2D> lightGrid_;
    ComPtr<ID3D11ShaderResourceView> lightGridView_;
    void binLights(ID3D11Device* device,const Camera& c){
        if(c.scene.x<4||c.scene.y<.5f)return;
        constexpr int side=64;
        if(!lightGrid_){
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=side;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R32G32B32A32_UINT;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&d,nullptr,&lightGrid_),"Create light grid");
            check(device->CreateShaderResourceView(lightGrid_.Get(),nullptr,&lightGridView_),"Create light grid view");
        }
        using Cell=std::array<unsigned,4>;
        std::array<Cell,side*side> grid{};
        float x0=c.contactOrigin.x-104,z0=c.contactOrigin.y-104;
        for(unsigned i=0;i<unsigned(c.scene.x);++i){
            const auto& lamp=c.lights[i];
            float x=(lamp.centrePower.x-x0)*.25f,z=(lamp.centrePower.z-z0)*.25f;
            float r=.25f/std::sqrt(lamp.rgbInvRange2.w)+.001f;
            for(int v=std::max(0,int(z-r));v<std::min(side,int(z+r)+1);++v)
            for(int u=std::max(0,int(x-r));u<std::min(side,int(x+r)+1);++u){
                float dx=std::max(0.f,std::abs(u+.5f-x)-.5f),dz=std::max(0.f,std::abs(v+.5f-z)-.5f);
                if(dx*dx+dz*dz>r*r)continue;
                auto& cell=grid[v*side+u];
                unsigned k=cell[2]++;
                cell[k/8]|=i<<(4*(k%8));
            }
        }
        deferred_->UpdateSubresource(lightGrid_.Get(),0,nullptr,grid.data(),sizeof(Cell)*side,0);
        deferred_->PSSetShaderResources(8,1,lightGridView_.GetAddressOf());
    }
    // Small, camera-local ambient contact field for the ground. Rasterizing
    // the footprints here keeps per-pixel cost independent of the object count.
    ComPtr<ID3D11Texture2D> contacts_;
    ComPtr<ID3D11ShaderResourceView> contactView_;
    void updateContacts(ID3D11Device* device,const studio::Space& space,Camera& camera){
        if(!space.terrain.valid())return;
        constexpr int side=192;
        constexpr float density=4;
        if(!contacts_){
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=side;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R8_UNORM;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&d,nullptr,&contacts_),"Create contact field");
            check(device->CreateShaderResourceView(contacts_.Get(),nullptr,&contactView_),"Create contact view");
        }
        auto origin=[=](float p){return (std::floor(p*density)-side/2)/density;};
        float x0=origin(space.camera.target.x),z0=origin(space.camera.target.z);
        camera.contactOrigin={x0,z0,density/side,0};
        std::array<unsigned char,side*side> pixels{};
        auto footprint=[&](const Object3D& o){
            if(!o.visible)return;
            bool actor=o.role==Role3D::Player||o.role==Role3D::Enemy;
            bool generated=space.frontier.enabled&&o.id<0&&o.role==Role3D::Decor;
            bool tree=o.shape==Mesh3D::Cylinder&&(generated||(o.role==Role3D::Wall&&o.color==0x805136));
            if(generated&&o.shape==Mesh3D::Model)return;
            if(!actor&&!generated&&o.role!=Role3D::Wall&&o.role!=Role3D::Crate&&o.role!=Role3D::Beacon)return;
            float x=(o.pos.x-x0)*density,z=(o.pos.z-z0)*density;
            float rx=std::clamp(o.size.x*.583f+(tree?1.6f:.418f),.42f,4.4f)*density;
            float rz=std::clamp(o.size.z*.583f+(tree?1.6f:.418f),.42f,4.4f)*density;
            float bound=std::max(rx,rz);
            if(x+bound<0||x-bound>side||z+bound<0||z-bound>side)return;
            float dy=o.pos.y-o.size.y*.5f-space.terrain.height(o.pos.x,o.pos.z);
            float weight=(actor?202.f:tree?125.f:164.f)*std::clamp(1.04f-dy*.77f,0.f,1.f);
            if(weight<1)return;
            float a=XMConvertToRadians(o.rotation.y),c=std::cos(a),s=std::sin(a);
            for(int j=std::max(0,int(z-bound));j<std::min(side,int(z+bound)+1);++j)
            for(int i=std::max(0,int(x-bound));i<std::min(side,int(x+bound)+1);++i){
                float dx=i+.5f-x,dz=j+.5f-z;
                float u=(dx*c-dz*s)/rx,v=(dx*s+dz*c)/rz;
                float f=std::max(0.f,1.f-u*u-v*v);
                auto& sample=pixels[j*side+i];
                sample=std::max(sample,static_cast<unsigned char>(weight*f*f));
            }
        };
        for(const auto& o:space.objects)footprint(o);
        if(space.scenery)for(const auto& o:*space.scenery)footprint(o);
        deferred_->UpdateSubresource(contacts_.Get(),0,nullptr,pixels.data(),side,0);
        deferred_->PSSetShaderResources(7,1,contactView_.GetAddressOf());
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
        bool economy=space.lighting.enabled&&space.lighting.quality==0;
        bool useTaa=space.temporal&&!economy;
        UINT samples=economy||useTaa?1u:samples_;
        float limit=(software?768.f:economy?864.f:space.adventure?1440.f:2048.f)/std::max(w,h);
        float scale=std::clamp(std::hypot(tr._11,tr._12)*(space.adventure?1.f:1.075f),.225f*limit,limit);
        auto roundUp=[](float x){return (UINT(x)+31u)&~31u;};
        image.create(device,painter,roundUp(w*scale),roundUp(h*scale),samples);
        auto camera=cameraFor(space,time,w/h);
        if(useTaa)image.history.prepare(camera,space,w/h,image.width,image.height);
        else image.history.age=0;
        World{list_,camera,space,time}.build(device,deferred_.Get(),project,selected);
        terrain_.sync(device,pass,timer.current().frame,space.pages);
        bool paged=space.pages&&!space.pages->empty();
        Section earth;
        if(paged){
            earth.bind(0,list_.images.projectMap(project,space.terrain.grass,true));
            earth.bind(1,list_.images.projectMap(project,space.terrain.rock,true));
        }
        skinCount=list_.skinned;textureCount=0;lightCount=unsigned(camera.scene.x);
        updateContacts(device,space,camera);
        binLights(device,camera);
        const auto& weather=space.weather;
        bool atmosphere=space.frontier.enabled&&weather.enabled;
        bool lakeVisible=space.frontier.enabled&&space.frontier.lake&&
            (paged?terrain_.waterVisible(list_.eyeFrustum,weather.waveHeight):!list_.lake.empty());
        bool optics=atmosphere&&lakeVisible;
        if(atmosphere){
            camera.weather={weather.turbidity,weather.cloudCover,weather.mist,weather.wind};
            camera.lake={weather.waveHeight,weather.clarity,1.f/image.width,1.f/image.height};
            camera.waterInfo.y=float(samples);
            clouds_.bind(device,deferred_.Get());
        }
        image.water.update(space,camera,time);
        for(auto* mesh:list_.batches)mesh->pack(list_.nested);
        image.rays.update(device,deferred_.Get(),camera,space,list_);
        upload(device,camera);
        image.instances.stage(device,list_.batches);
        clusters_.stage(device,gpu,list_,camera,image.height,space.virtualGeometry);
        auto& colors=list_.images.colors;
        std::vector<Mesh*> feedback;
        if(space.virtualTextures){
            for(auto* mesh:list_.batches)if(!mesh->batch.empty()||!mesh->colors.empty()){
                for(auto& s:mesh->sections)if(colors.find(s.maps[0])&&!s.liveSurface){
                    feedback.push_back(mesh);break;
                }
            }
            if(!feedback.empty())colors.prepare(device,image.width,image.height);
            if(colors.atlas)colors.resolve(gpu);
        }
        auto* dc=deferred_.Get();
        dc->RSSetState(state_.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->VSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(1,1,surface_.GetAddressOf());
        dc->PSSetConstantBuffers(2,1,liveBuffer_.GetAddressOf());
        unsigned activeGraph=0;
        dc->PSSetSamplers(1,1,tile_.GetAddressOf());
        dc->PSSetShaderResources(9,1,noiseField_.GetAddressOf());
        UINT draws=0,triangles=0;
        auto* glow=&list_.primitives[aura];
        auto* waterProgram=optics?livingWaterPS_.Get():waterPS_.Get();
        auto& sun=image.sun;
        sun.ensure(device,camera);
        bool depthPass=true,demandPass=false;
        UINT ring=0;
        auto draw=[&](Mesh* m){
            UINT instances=depthPass?m->casters[ring]:UINT(m->batch.size()+m->colors.size());
            if(!instances)return;
            UINT first=m->start+(depthPass?m->skip[ring]:UINT(m->shadows.size()));
            if(m->coarse&&(depthPass||demandPass))m=m->coarse;
            dc->IASetInputLayout(m->skin?skinLayout_.Get():layout_.Get());
            auto vs=m->skin?(depthPass?skinDepthVS_.Get():skinVS_.Get()):
                            (depthPass?depthVS_.Get():worldVS_.Get());
            if(m==&list_.lake)vs=lakeVS_.Get();
            dc->VSSetShader(vs,nullptr,0);
            ID3D11Buffer* streams[]={m->geometry.Get(),image.instances.pages[m->page].buffer.Get()};
            const UINT stride[]={m->skin?UINT(sizeof(studio::GltfSkinVertex)):UINT(sizeof(GltfVertex)),sizeof(Instance)};
            constexpr UINT offsets[]={0,0};
            dc->IASetVertexBuffers(0,2,streams,stride,offsets);
            auto section=[&](const Section& s){
                auto* vt=depthPass||s.liveSurface?nullptr:colors.find(s.maps[0]);
                if(!vt&&demandPass)return;
                bool mask=(s.surface.flags&1)&&s.surface.alphaCutoff>0;
                bool live=s.liveSurface&&s.liveSurface<=space.surfaces.size();
                if(!depthPass&&live&&s.liveSurface!=activeGraph){
                    auto packet=studio::compileSurface(space.surfaces[s.liveSurface-1]);
                    dc->UpdateSubresource(liveBuffer_.Get(),0,nullptr,&packet,0,0);
                    activeGraph=s.liveSurface;
                }
                if(depthPass)dc->PSSetShader(sun.flux.view?fluxPS_.Get():mask?cutoutPS_.Get():nullptr,nullptr,0);
                else if(demandPass)dc->PSSetShader(demandPS_.Get(),nullptr,0);
                else dc->PSSetShader(live?graphPS_.Get():m==&list_.ground?landscapePS_.Get():m==&list_.lake?waterProgram:
                                    mask?worldPS_.Get():
                                    m==glow?auraPS_.Get():solidPS_.Get(),nullptr,0);
                if(!depthPass||mask||sun.flux.view){
                    auto material=s.surface;
                    if(vt){
                        material.vtID=vt->id;material.vtLevels=vt->levels;
                        if(!demandPass){
                            ID3D11ShaderResourceView* pages[]{vt->view.Get(),colors.view.Get()};
                            dc->PSSetShaderResources(24,2,pages);
                        }
                    }
                    dc->UpdateSubresource(surface_.Get(),0,nullptr,&material,0,0);
                    dc->PSSetShaderResources(1,UINT(s.maps.size()),s.maps.data());
                }
                if(!depthPass&&!demandPass&&s.surface.flags)++textureCount;
                if(m->clusters&&!depthPass&&!demandPass){
                    clusters_.draw(dc,*m,s,draws,triangles);
                    return;
                }
                if(m==&list_.ground||m==&list_.lake){
                    dc->IASetIndexBuffer(list_.fieldIndices.Get(),DXGI_FORMAT_R32_UINT,0);
                    auto& frustum=depthPass?list_.lightFrustum:list_.eyeFrustum;
                    UINT start=0,span=0;
                    auto emit=[&](){
                        if(!span)return;
                        dc->DrawIndexedInstanced(span,1,start,0,first);
                        triangles+=span/3;++draws;span=0;
                    };
                    for(auto& b:list_.blocks){
                        auto bounds=b.bounds;
                        auto range=b.wet;
                        if(m==&list_.lake){
                            if(!range.count)continue;
                            bounds=b.wetBounds.atWater(weather.waveHeight);
                        }else range=b.choose(camera.eyeTime,space.frontier.enabled&&!depthPass);
                        if(!frustum.sees(bounds)){emit();continue;}
                        if(span&&start+span!=range.offset)emit();
                        if(!span)start=range.offset;
                        span+=range.count;
                    }
                    emit();
                    return;
                }
                UINT count=s.count?s.count:m->vertices;
                if(m->indexBuffer){
                    dc->IASetIndexBuffer(m->indexBuffer.Get(),DXGI_FORMAT_R32_UINT,0);
                    dc->DrawIndexedInstanced(count,instances,s.first,0,first);
                }else dc->DrawInstanced(count,instances,s.first,first);
                triangles+=(count/3)*instances;
                ++draws;
            };
            if(m->sections.empty())section(Section{});
            else for(auto& s:m->sections)section(s);
        };
        auto land=[&](bool water){
            dc->IASetInputLayout(pageLayout_.Get());
            dc->VSSetShader(depthPass?pageShadowVS_.Get():water?pageWaterVS_.Get():pageVS_.Get(),nullptr,0);
            dc->PSSetShader(depthPass?(sun.flux.view?fluxPS_.Get():nullptr):water?waterProgram:landscapePS_.Get(),nullptr,0);
            if(depthPass&&sun.flux.view){
                Surface neutral{};dc->UpdateSubresource(surface_.Get(),0,nullptr,&neutral,0,0);
            }
            if(!depthPass&&!water){
                dc->UpdateSubresource(surface_.Get(),0,nullptr,&earth.surface,0,0);
                dc->PSSetShaderResources(1,UINT(earth.maps.size()),earth.maps.data());
                if(earth.surface.flags)++textureCount;
            }
            terrain_.draw(dc,depthPass?list_.lightFrustum:list_.eyeFrustum,water,space.weather.waveHeight,draws,triangles);
        };
        dc->ClearDepthStencilView(sun.target.Get(),D3D11_CLEAR_DEPTH,1,0);
        if(sun.flux.view)dc->OMSetRenderTargets(1,sun.flux.target.GetAddressOf(),sun.target.Get());
        else dc->OMSetRenderTargets(0,nullptr,sun.target.Get());
        for(UINT tile=0;tile<sun.count;++tile){
            ring=tile;
            float pixels=float(sun.tileSize);
            D3D11_VIEWPORT shadowPort{pixels*tile,0,pixels,pixels,0,1};
            dc->RSSetViewports(1,&shadowPort);
            if(camera.splits.w>0){
                camera.shadowVP=camera.atlasVP[tile];
                list_.lightFrustum.set(camera.shadowVP);
                dc->UpdateSubresource(constants_.Get(),0,nullptr,&camera,0,0);
            }
            // All passes read the same packed stream and joint palette.
            for(auto* m:list_.batches)if(m!=glow)draw(m);
            if(paged)land(false);
        }
        timer.illumination(sun.count,draws,sun.probes.view?24*24*12:0,UINT(camera.fogGrid.z));
        depthPass=false;
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(!feedback.empty()&&colors.start(dc)){
            demandPass=true;
            for(auto* m:feedback)draw(m);
            demandPass=false;
            colors.finish(device,dc);
        }
        dc->PSSetSamplers(0,1,sampler_.GetAddressOf());
        dc->PSSetSamplers(2,1,fieldSampler_.GetAddressOf());
        dc->PSSetShaderResources(0,1,sun.shadow.GetAddressOf());
        auto buildField=[&](FieldTexture& field,ID3D11PixelShader* ps,float x,float y,UINT slot){
            D3D11_VIEWPORT viewport{0,0,x,y,0,1};
            dc->RSSetViewports(1,&viewport);
            dc->OMSetRenderTargets(1,field.target.GetAddressOf(),nullptr);
            dc->IASetInputLayout(nullptr);
            dc->VSSetShader(skyVS_.Get(),nullptr,0);
            dc->PSSetShader(ps,nullptr,0);
            dc->Draw(3,0);++draws;++triangles;
            dc->OMSetRenderTargets(0,nullptr,nullptr);
            dc->PSSetShaderResources(slot,1,field.view.GetAddressOf());
        };
        if(sun.flux.view){
            dc->PSSetShaderResources(14,1,sun.flux.view.GetAddressOf());
            if(sun.taps&&!bindDxrHits(device,dc,camera,image.rays))
                buildField(sun.hits,hitPS_.Get(),24.f*sun.taps,24*12,18);
            buildField(sun.probes,probePS_.Get(),24,24*12,15);
            if(sun.multiple){
                dc->PSSetShaderResources(19,1,sun.probes.view.GetAddressOf());
                for(int i=1;i<int(camera.traceMode.x);++i)
                    buildField(sun.secondary[i&1],reboundPS_.Get(),24,24*12,15);
            }
            bool tracing=camera.rayConfig.x>0;
            timer.pathLighting(UINT(camera.traceMode.x),tracing?24*24*12*sun.taps:0,
                               tracing?UINT(image.rays.last.size()):0,UINT(camera.rayConfig.x));
        }
        if(sun.volume.view)buildField(sun.volume,volumePS_.Get(),camera.fogGrid.x,camera.fogGrid.y*12,16);
        D3D11_VIEWPORT port{0,0,float(image.width),float(image.height),0,1};
        dc->RSSetViewports(1,&port);
        dc->ClearDepthStencilView(image.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
        dc->OMSetRenderTargets(1,image.target.GetAddressOf(),image.depth.Get());
        dc->VSSetShader(worldVS_.Get(),nullptr,0);
        for(auto* m:list_.batches)if(m!=glow&&(!optics||m!=&list_.lake))draw(m);
        if(paged){
            land(false);
            if(lakeVisible&&!optics)land(true);
        }
        dc->OMSetDepthStencilState(noWrite_.Get(),0);
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(skyVS_.Get(),nullptr,0);
        dc->PSSetShader(skyPS_.Get(),nullptr,0);
        dc->Draw(3,0);++draws;++triangles;
        if(optics){
            image.water.begin(device,dc,samples,image.color.Get(),image.target.Get(),image.depth.Get());
            if(paged)land(true);
            else draw(&list_.lake);
            image.water.end(dc,image.target.Get(),image.depth.Get());
        }
        dc->IASetInputLayout(layout_.Get());
        dc->VSSetShader(worldVS_.Get(),nullptr,0);
        dc->OMSetBlendState(addLight_.Get(),nullptr,0xffffffffu);
        draw(glow);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(samples>1)dc->ResolveSubresource(image.resolved.Get(),0,image.color.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
        if(useTaa){
            temporal_.resolve(device,dc,image.history,image.resolved.Get(),image.depth.Get(),image.width,image.height);
            ++draws;++triangles;timer.temporal(image.history.age);
        }
        UINT postPasses=0;
        if(space.post.enabled){
            auto grade=space.post;
            if(useTaa)grade.antialias=0;
            float focus=useTaa&&space.closeFocus?space.camera.distance:0;
            postPasses=film_.apply(device,dc,painter,image.resolved.Get(),image.film,image.width,image.height,
                                   grade,focus>0&&focus<4?image.history.depth.Get():nullptr,focus);
            triangles+=postPasses;draws+=postPasses;
        }
        ComPtr<ID3D11CommandList> commands;
        check(dc->FinishCommandList(FALSE,&commands),"Finish 3D pass");
        UINT updates=image.instances.updated;
        timer.geometry(list_.instances,list_.instances-updates,updates*UINT(sizeof(Instance)),postPasses+UINT(useTaa));
        timer.virtualStats(clusters_.visible,clusters_.culled,clusters_.resident,clusters_.uploads,
                           clusters_.fallbacks,clusters_.bytes,colors.resident,colors.uploads,colors.misses,colors.bytes);
        terrain_.report(timer);
        timer.beginSpatial(gpu,draws,triangles);
        image.instances.submit(gpu);
        gpu->ExecuteCommandList(commands.Get(),TRUE);
        timer.endSpatial(gpu);
        return postPasses?image.film.bitmap.Get():image.bitmap.Get();
    }
};
} // namespace spatial
using SpatialPass=spatial::Renderer;
#endif
