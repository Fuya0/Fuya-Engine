// The pass isolates its draw state from Direct2D / ImGui. A resolved BGRA
// texture is its only public output.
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
    float4 temporalInfo; // active, jitter phase, input width and height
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
#ifdef FUYA_INDEXED_MAPS
// All lanes of one indirect draw read the same root CBV. The descriptor
// index is uniform and references this submission's bounded SRV range.
Texture2D<float4> materialViews[96] : register(t0,space1);
#define albedoTex materialViews[reserved]
#define normalTex materialViews[reserved+1]
#define metalRoughTex materialViews[reserved+2]
#define aoTex materialViews[reserved+3]
#define emissiveTex materialViews[reserved+4]
#else
Texture2D<float4> albedoTex : register(t1);
Texture2D<float4> normalTex : register(t2);
Texture2D<float4> metalRoughTex : register(t3);
Texture2D<float4> aoTex : register(t4);
Texture2D<float4> emissiveTex : register(t5);
#endif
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
// The prime pass has no shading attributes. Keep deformation, the
// instance transform and homogeneous projection identical to worldVS.
float4 primeVS(Vertex v):SV_POSITION{
    deform(v);
    return mul(float4(worldPos(v),1),viewProj);
}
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
    // One pair of uniform weights is shared by every palette lookup.
    // Authored themes step at 0.5 and 1.5; open worlds crossfade.
    float t=FRONTIER?THEME:floor(THEME+.5);
    return lerp(lerp(day,dusk,saturate(t)),night,saturate(t-1.));
}
float3 haze(){
    if(VALLEY)return palette(float3(.65,.835,.914),float3(.955,.763,.611),float3(.155,.289,.534));
    return palette(float3(.633,.851,.991),float3(1,.678,.56),float3(.228,.32,.56));
}
float3 frontierSky(float3 d,bool mirror);
float4 skyPS(SkyVertex v):SV_TARGET{
    float3 d=normalize(v.ray);
    if(scene.y<-.5){
        float3 dark=palette(float3(.108,.131,.173),float3(.158,.11,.11),float3(.037,.055,.092));
        float3 light=palette(float3(.31,.355,.416),float3(.435,.30,.274),float3(.14,.213,.294));
        float halo=exp2(-dot(float2(dot(d,rightRay.xyz),d.y+.12),float2(dot(d,rightRay.xyz),d.y+.12))*4.);
        return float4(lerp(dark,light,.78*halo+.22*saturate(.8-.8*d.y)),1);
    }
    [branch] if(FRONTIER||ATMOSPHERE)return float4(frontierSky(d,false)+(hash(v.pos.xy)-.5)/255.,1);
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
    [branch] if(splits.w>.5)return sceneShadow(p,n,NoL,splits.w>1.5);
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
    // Narrow grass blades are diffuse on both sides. Modulate their root
    // and tip separately instead of running a metallic BRDF on a flat card.
    [branch] if(mat==15&&VALLEY&&p.params.z<.5&&(flags&31u)==0u){
        float3 bent=normalize(n+float3(0,.71,0));
        float sun=abs(dot(bent,SUN));
        float light=visibility(p.world,float3(0,1,0),sun);
        float lift=saturate(q.y);
        float3 grass=base*(.48+.28*lift+.43*sun*light)*lerp(float3(.68,.74,.60),float3(1.03,1.,.8),lift);
        float fog=1.-exp2(-max(0.,dist-7.)*.009);
        return float4(lerp(grass,haze(),fog),1.);
    }
    [branch] if(mat>=19)result=grove(p,n,V,dist,mat);
    else if((flags&31u)!=0u||scene.x>0||ADVENTURE||mat>=10||p.material.x>.0001||p.material.y>.0001)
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
#ifdef FUYA_EARLY
[earlydepthstencil]
#endif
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
constexpr int sphereColumns=32,ringColumns=48;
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
        tessellate(result,sphereColumns,20,[](int i,int j)->Vertex3D{
            float a=float(i)*XM_2PI/sphereColumns,b=float(j)*XM_PI/20-XM_PIDIV2;
            V3 n{std::sin(a)*std::cos(b),std::sin(b),std::cos(a)*std::cos(b)};
            return {n*.5f,n};
        });
    }else if(id==int(Mesh3D::Ring)){
        tessellate(result,ringColumns,10,[](int i,int j)->Vertex3D{
            float a=float(i)*XM_2PI/ringColumns,b=float(j)*XM_2PI/10;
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
    XMFLOAT4 temporalInfo{};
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
    data.scene={float(count),space.studioBackdrop?-1.f:space.terrain.valid()?1.f:0.f,1.f/shadowSize,space.frontier.enabled?1.f:0.f};
}
Camera cameraFor(const studio::Space& space,float time,float aspect,unsigned shadowEdge=0){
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
        float pixels=shadowEdge?float(shadowEdge):l.quality==0?640.f:float(768+256*l.quality);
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
        float width=l.quality==0?64.f:float(80+32*l.quality);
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
    // The backing resource can be typeless. Preserve the view's typed
    // format (including sRGB) and mip range rather than inferring either.
    static void descriptor(ID3D12Device* device,ID3D11ShaderResourceView* sourceView,
                           ID3D12Resource* texture,D3D12_CPU_DESCRIPTOR_HANDLE handle){
        D3D11_SHADER_RESOURCE_VIEW_DESC input{};
        sourceView->GetDesc(&input);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=input.Format;
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(input.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D){
            srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Texture2D.MostDetailedMip=input.Texture2D.MostDetailedMip;
            srv.Texture2D.MipLevels=input.Texture2D.MipLevels;
        }else if(input.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE3D){
            srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE3D;
            srv.Texture3D.MostDetailedMip=input.Texture3D.MostDetailedMip;
            srv.Texture3D.MipLevels=input.Texture3D.MipLevels;
        }else throw GraphicsError("Unsupported native material dimension",E_NOTIMPL);
        device->CreateShaderResourceView(texture,&srv,handle);
    }
    // A native material owns its SRV and texture directly. Only imported
    // editor textures have a bridge owner and need the last direct fence
    // returned to D3D11 on eviction or renderer changes.
    struct Resident {
        ComPtr<ID3D11On12Device2> bridge;
        ComPtr<ID3D12Fence> fence;
        ComPtr<ID3D11Resource> owner;
        ComPtr<ID3D12Resource> texture;
        ComPtr<ID3D12DescriptorHeap> table;
        UINT64 lastRead{};
        void checkout(DxBridge& dx,ID3D11ShaderResourceView* view){
            bridge=dx.sharing;fence=dx.fence;
            view->GetResource(&owner);
            D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
            check(dx.device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&table)),"Native material descriptor");
            check(bridge->UnwrapUnderlyingResource(owner.Get(),dx.queue.Get(),IID_PPV_ARGS(&texture)),"Check out material");
            MapPool::descriptor(dx.device.Get(),view,texture.Get(),table->GetCPUDescriptorHandleForHeapStart());
        }
        HRESULT release() noexcept{
            if(!texture)return S_OK;
            if(!owner){texture.Reset();return S_OK;}
            auto* signal=fence.Get();
            auto hr=bridge->ReturnUnderlyingResource(owner.Get(),lastRead?1u:0u,&lastRead,&signal);
            if(SUCCEEDED(hr))texture.Reset();
            return hr;
        }
        ~Resident(){release();}
    };
    struct Binding {
        std::unique_ptr<Resident> resident;
        void giveBack(){
            if(!resident)return;
            check(resident->release(),"Return texture to compatibility renderer");
            resident.reset();
        }
    };
    struct Texture:Binding {
        std::vector<BYTE> staging;
        UINT width{},height{};
        DXGI_FORMAT format{};
        float cutoff{};
        bool present() const{return view||resident||!staging.empty();}
        std::string bytes;
        ComPtr<ID3D11ShaderResourceView> view;
        unsigned seen{};
        std::shared_ptr<ColorSource> virtualMap;
        size_t accounted{},gpuBytes{};
        std::weak_ptr<const void> owner;
    };
    std::map<std::string,Texture> textures;
    void realize(Texture& t){
        if(t.view||!t.present())return;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=t.width;desc.Height=t.height;desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=t.format;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> tex;
        check(device->CreateTexture2D(&desc,nullptr,&tex),"Create preview texture");
        ComPtr<ID3D11ShaderResourceView> legacy;
        check(device->CreateShaderResourceView(tex.Get(),nullptr,&legacy),"Create preview SRV");
        auto& dx=*currentBridge;
        dx.uploads=true;
        if(t.resident){
            // Late transition to an editor view. Copy the completed mip
            // chain on the same direct queue without CPU readback.
            D3D11_RESOURCE_FLAGS flags{};flags.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Resource> src;
            check(dx.bridge->CreateWrappedResource(t.resident->texture.Get(),&flags,
                D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COMMON,
                IID_PPV_ARGS(&src)),"Wrap preview texture");
            dx.immediate->CopyResource(tex.Get(),src.Get());
            dx.bridge->ReleaseWrappedResources(src.GetAddressOf(),1);
        }else{
            auto* upload=dx.immediate.Get();
            upload->UpdateSubresource(tex.Get(),0,nullptr,t.staging.data(),t.width*4,0);
            if(t.cutoff>0&&t.cutoff<=1)ColorSource::maskMips(upload,tex.Get(),t.staging.data(),t.width,t.height,t.cutoff);
            else upload->GenerateMips(legacy.Get());
        }
        t.view=std::move(legacy);
        std::vector<BYTE>{}.swap(t.staging);
    }
    void returnMaterials(){
        for(auto& [_,t]:textures){realize(t);t.giveBack();}
    }
    ComPtr<IWICImagingFactory> wic;
    ID3D11Device* device{};
    ID3D11DeviceContext* commands{};
    RenderCacheStats stats;
    size_t used{},budget{};
    unsigned serial{};

    // Count actual mip dimensions. A 1xN chain can cost almost 2x its base.
    static size_t chain(UINT w,UINT h){
        size_t bytes=0;
        for(;;){
            bytes+=size_t(w)*h*4;
            if(w==1&&h==1)return bytes;
            w=std::max(1u,w/2);h=std::max(1u,h/2);
        }
    }
    // References in this draw list are borrowed. Only evict textures from
    // previous passes, after their command lists have been submitted.
    bool admit(size_t needed){
        if(needed<=budget){
            while(used>budget-needed){
                auto oldest=textures.end();
                for(auto it=textures.begin();it!=textures.end();++it){
                    const auto& t=it->second;
                    if(!t.accounted||t.seen==serial)continue;
                    if(oldest==textures.end()||serial-t.seen>serial-oldest->second.seen)oldest=it;
                }
                if(oldest==textures.end())break;
                used-=oldest->second.accounted;
                textures.erase(oldest);++stats.evictions;
            }
            if(used<=budget-needed)return true;
        }
        ++stats.denied;
        return false;
    }
    void begin(ID3D11Device* d,ID3D11DeviceContext* dc){
        device=d;commands=dc;++serial;
        std::erase_if(textures,[&](const auto& pair){
            auto& t=pair.second;
            if(t.present()&&serial-t.seen<=2)return false;
            used-=t.accounted;
            if(t.present())++stats.evictions;
            return true;
        });
        admit(0); // Reconcile a newly reduced budget before pinning this view.
    }
    Texture* get(std::string key,std::string_view bytes,bool srgb,const studio::ImagePixels* prepared=nullptr,bool baseColor=false,std::shared_ptr<const void> owner={},float cutoff=0){
        if(bytes.empty())return nullptr;
        bool pageable=baseColor&&colors.enabled;
        if(cutoff>0)key="mask:"+std::to_string(cutoff)+":"+key;
        key.insert(key.begin(),pageable?'v':srgb?'s':'l');
        auto& t=textures[key];
        if(t.seen==serial)return t.present()?&t:nullptr;
        // No compressed copy for immutable stream assets or model-owned
        // images. A weak identity cannot keep the stream alive. Editable
        // standalone images still compare content, including same-size edits.
        if(t.present()&&(owner?t.owner.lock()==owner:t.bytes==bytes)){
            t.seen=serial;++stats.textureHits;
            return t.present()?&t:nullptr;
        }
        used-=t.accounted;
        if(t.present())++stats.evictions;
        t={};t.seen=serial;
        UINT w=0,h=0;
        size_t bytesNeeded=0;
        std::vector<BYTE> scratch;
        const BYTE* pixels=nullptr;
        if(prepared&&prepared->width&&prepared->height&&prepared->width<=4096&&prepared->height<=4096&&
           prepared->rgba.size()==size_t(prepared->width)*prepared->height*4){
            w=prepared->width;h=prepared->height;
            bytesNeeded=chain(w,h);
            if(!admit(bytesNeeded))return nullptr;
            pixels=prepared->rgba.data();
        }else{
            if(!wic)check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                   IID_PPV_ARGS(&wic)),"Create material image decoder");
            ComPtr<IWICStream> stream;
            ComPtr<IWICBitmapDecoder> decoder;
            ComPtr<IWICBitmapFrameDecode> bitmap;
            ComPtr<IWICFormatConverter> rgb;
            check(wic->CreateStream(&stream),"Create material stream");
            if(FAILED(stream->InitializeFromMemory((BYTE*)bytes.data(),DWORD(bytes.size())))||
               FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))||
               FAILED(decoder->GetFrame(0,&bitmap)))return nullptr;
            if(FAILED(bitmap->GetSize(&w,&h))||!w||!h||w>4096||h>4096)return nullptr;
            bytesNeeded=chain(w,h);
            if(!admit(bytesNeeded))return nullptr;
            check(wic->CreateFormatConverter(&rgb),"Create material converter");
            if(FAILED(rgb->Initialize(bitmap.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                      nullptr,0,WICBitmapPaletteTypeCustom)))return nullptr;
            scratch.resize(w*h*4);
            if(FAILED(rgb->CopyPixels(nullptr,w*4,UINT(scratch.size()),scratch.data())))return nullptr;
            pixels=scratch.data();
        }
        // Charge the whole decoded chain to the asset budget, even when
        // virtualized. Only the tail and demanded tiles occupy GPU memory.
        if(pageable&&w==h&&(w==1024||w==2048||w==4096)){
            t.virtualMap=std::make_shared<ColorSource>();
            t.virtualMap->create(device,colors.id(),pixels,w,scratch,cutoff);
            w=h=256;pixels=scratch.data();
        }
        if(currentBridge&&currentBridge->persistent&&currentBridge->directOutput&&
           !currentBridge->blocked&&!pageable&&!colors.enabled){
            t.width=w;t.height=h;t.cutoff=cutoff;
            t.format=srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
            if(pixels==scratch.data())t.staging=std::move(scratch);
            else t.staging.assign(pixels,pixels+size_t(w)*h*4);
        }else{
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=w;desc.Height=h;desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            ComPtr<ID3D11Texture2D> tex;
            check(device->CreateTexture2D(&desc,nullptr,&tex),"Create material texture");
            check(device->CreateShaderResourceView(tex.Get(),nullptr,&t.view),"Create material view");
            // Texture preparation is on the owning render thread. Feeding the
            // immediate uploader avoids a second full mip chain in a deferred list.
            if(currentBridge)currentBridge->uploads=true;
            auto* upload=currentBridge?currentBridge->immediate.Get():commands;
            upload->UpdateSubresource(tex.Get(),0,nullptr,pixels,w*4,0);
            if(cutoff>0&&cutoff<=1)ColorSource::maskMips(upload,tex.Get(),pixels,w,h,cutoff);
            else upload->GenerateMips(t.view.Get());
        }
        used+=bytesNeeded;t.accounted=bytesNeeded;t.owner=owner;
        if(!owner)t.bytes=bytes;
        t.gpuBytes=chain(w,h);
        ++stats.textureUploads;
        if(t.virtualMap){
            t.gpuBytes+=sizeof(t.virtualMap->slots);
            colors.add(t.view.Get(),t.virtualMap);
        }
        return t.present()?&t:nullptr;
    }
    Texture* projectMap(const studio::Project& p,const std::string& key,bool srgb,bool baseColor=false){
        auto* a=key.empty()?nullptr:p.asset(key);
        if(!a||a->kind!=studio::Kind::Image)return nullptr;
        std::shared_ptr<const void> owner=a->mappedRevision;
        if(!owner)owner=a->decoded;
        return get(key,a->payload(),srgb,a->decoded.get(),baseColor,owner);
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
    std::array<MapPool::Texture*,5> maps{};
    std::array<ID3D11ShaderResourceView*,5> legacyViews() const{
        std::array<ID3D11ShaderResourceView*,5> result{};
        for(size_t i=0;i<maps.size();++i)if(maps[i])result[i]=maps[i]->view.Get();
        return result;
    }
    void bind(UINT i,MapPool::Texture* srv){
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
struct Frustum : ClipVolume {
    void set(const XMFLOAT4X4& m){
        auto v=XMMatrixTranspose(XMLoadFloat4x4(&m));
        auto store=[&](int i,FXMVECTOR p){
            XMFLOAT4 q;XMStoreFloat4(&q,p);
            planes[i]={q.x,q.y,q.z,q.w};
        };
        for(int i=0;i<3;++i){
            store(i*2,i==2?v.r[i]:XMVectorAdd(v.r[3],v.r[i]));
            store(i*2+1,XMVectorSubtract(v.r[3],v.r[i]));
        }
    }
};
#include "virtual_clusters.inl"
struct RayVertex {V3 p;unsigned rgb;};
// The editor may already own an uploaded mesh. Copy its immutable streams
// on the GPU only when the native backend actually selects that LOD. No
// readback, second CPU mesh or permanent CPU-visible vertex heap is needed.
struct NativeMesh {
    ComPtr<ID3D12Resource> resource;
    UINT vertices{},indexStart{},indices{};
    // Immutable streams are packed once. The native path owns just one
    // GPU buffer; a compatibility view only materializes D3D11 bindings
    // if it actually draws the same geometry.
    std::vector<BYTE> source;
    ComPtr<ID3D11Buffer> legacyVertex,legacyIndex;
    void materialize(DxBridge& dx,ID3D11Device* device){
        if(legacyVertex)return;
        auto make=[&](UINT bind,UINT bytes,UINT offset){
            ComPtr<ID3D11Buffer> result;
            D3D11_BUFFER_DESC desc{};
            desc.Usage=resource?D3D11_USAGE_DEFAULT:D3D11_USAGE_IMMUTABLE;
            desc.BindFlags=bind;desc.ByteWidth=bytes;
            D3D11_SUBRESOURCE_DATA input{};
            if(!resource)input.pSysMem=source.data()+offset;
            check(device->CreateBuffer(&desc,resource?nullptr:&input,&result),"Create preview geometry");
            return result;
        };
        auto vb=make(D3D11_BIND_VERTEX_BUFFER,vertices,0);
        ComPtr<ID3D11Buffer> ib;
        if(indices)ib=make(D3D11_BIND_INDEX_BUFFER,indices,indexStart);
        if(resource){
            D3D11_RESOURCE_FLAGS flags{};
            flags.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER;
            ComPtr<ID3D11Resource> wrapper;
            check(dx.bridge->CreateWrappedResource(resource.Get(),&flags,D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_COMMON,IID_PPV_ARGS(&wrapper)),"Wrap preview geometry");
            D3D11_BOX range{0,0,0,vertices,1,1};
            dx.immediate->CopySubresourceRegion(vb.Get(),0,0,0,0,wrapper.Get(),0,&range);
            if(indices){
                range.left=indexStart;range.right=indexStart+indices;
                dx.immediate->CopySubresourceRegion(ib.Get(),0,0,0,0,wrapper.Get(),0,&range);
            }
            dx.bridge->ReleaseWrappedResources(wrapper.GetAddressOf(),1);
        }
        dx.uploads=true;
        legacyVertex=std::move(vb);legacyIndex=std::move(ib);
        std::vector<BYTE>().swap(source);
    }
    void prepare(DxBridge& dx,ID3D11Buffer* vb,ID3D11Buffer* ib){
        if(resource)return;
        D3D11_BUFFER_DESC desc{};
        vb->GetDesc(&desc);
        vertices=desc.ByteWidth;indexStart=(vertices+3u)&~3u;
        if(ib){ib->GetDesc(&desc);indices=desc.ByteWidth;}
        auto target=DxBridge::buffer(dx.device.Get(),indexStart+indices,false,D3D12_RESOURCE_FLAG_NONE,
                                     D3D12_RESOURCE_STATE_COPY_DEST);
        D3D11_RESOURCE_FLAGS flags{};
        flags.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER;
        ComPtr<ID3D11Resource> wrapped;
        check(dx.bridge->CreateWrappedResource(target.Get(),&flags,D3D12_RESOURCE_STATE_COPY_DEST,
              D3D12_RESOURCE_STATE_GENERIC_READ,IID_PPV_ARGS(&wrapped)),"Import native geometry");
        dx.bridge->AcquireWrappedResources(wrapped.GetAddressOf(),1);
        dx.uploads=true;
        dx.immediate->CopySubresourceRegion(wrapped.Get(),0,0,0,0,vb,0,nullptr);
        if(ib)dx.immediate->CopySubresourceRegion(wrapped.Get(),0,indexStart,0,0,ib,0,nullptr);
        dx.bridge->ReleaseWrappedResources(wrapped.GetAddressOf(),1);
        resource=std::move(target);
    }
};
struct MeshBuffer {
    ComPtr<ID3D11Buffer> buffer;
    std::shared_ptr<NativeMesh> storage;
    bool indexed{};
    explicit operator bool()const{return buffer||storage;}
    ID3D11Buffer* Get()const{
        if(storage)return indexed?storage->legacyIndex.Get():storage->legacyVertex.Get();
        return buffer.Get();
    }
    std::uintptr_t key()const{
        return storage?reinterpret_cast<std::uintptr_t>(storage.get()):reinterpret_cast<std::uintptr_t>(buffer.Get());
    }
};
struct Mesh {
    std::shared_ptr<NativeMesh> native;
    // Stable subobjects of a map-owned Model. The proxy keeps the same
    // material ranges, but reuses the original instance and cascade spans.
    Mesh* coarse{};
    Mesh* eyeProxy{};
    std::array<Mesh*,3> lower{};
    float lodError{};
    bool allowLod{true};
    std::array<Mesh*,2> lowDetail{};
    std::vector<Bounds> influences;
    std::shared_ptr<ClusterMesh> clusters;
    std::vector<ClusterDraw> runs;
    std::shared_ptr<const std::vector<RayVertex>> traceVertices;
    MeshBuffer geometry,indexBuffer;
    DXGI_FORMAT indexFormat{DXGI_FORMAT_R32_UINT};
    size_t gpuBytes{},savedBytes{};
    unsigned vertices{},start{},page{};
    bool skin{};
    Bounds bounds;
    // One stream per mesh. The overlap is shared between the two draw ranges.
    std::vector<Instance> shadows,batch,colors;
    struct Ring {std::vector<Instance> shadows,batch;};
    std::array<Ring,2> outer;
    UINT skip[3]{},casters[3]{};
    bool queued{},onlyImported{true},plain{};
    void clear(){
        shadows.clear();batch.clear();colors.clear();runs.clear();queued=false;onlyImported=true;
        allowLod=true;eyeProxy=nullptr;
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
    // Replace only the main pass. Instance offsets, shadow proxies,
    // material boundaries, feedback and cluster residency stay unchanged.
    void selectLod(const Camera& camera,size_t viewport,RenderWork& work){
        if(!lower[0])return;
        auto& history=lowDetail[viewport];
        const Mesh* previous=history;
        history=nullptr;
        if(!allowLod||clusters||skin||!(lodError>=0)||(batch.empty()&&colors.empty()))return;
        auto compatible=[&](Mesh* next){
            if(!next||!next->vertices||next->vertices>=vertices||!(next->lodError>0)||
               sections.size()!=next->sections.size())return false;
            for(size_t i=0;i<sections.size();++i){
                const auto& a=sections[i];const auto& b=next->sections[i];
                if(!a.count||!b.count||a.liveSurface||a.surface.alphaCutoff>0||
                   a.surface!=b.surface||a.maps!=b.maps)return false;
            }
            return true;
        };
        std::array<Mesh*,3> choices{};
        unsigned available=0;
        for(auto* next:lower)if(compatible(next))choices[available++]=next;
        if(!available)return;
        auto focal=[](const XMFLOAT4& ray,float pixels){
            return .5f*pixels/std::sqrt(ray.x*ray.x+ray.y*ray.y+ray.z*ray.z);
        };
        const float pixels=std::max(focal(camera.rightRay,camera.temporalInfo.z),
                                    focal(camera.upRay,camera.temporalInfo.w));
        // A local origin may be at a joint, foot or corner. Anchor the
        // projection at the bounds centre to avoid inflating its radius.
        const auto center=(bounds.lo+bounds.hi)*.5f;
        const auto half=(bounds.hi-bounds.lo)*.5f;
        const float radius=std::sqrt(half.x*half.x+half.y*half.y+half.z*half.z);
        auto fits=[&](const Instance& a){
            ++work.lodTests;
            auto coordinate=[&](const XMFLOAT4& row,float eye){
                return (row.w-eye)+row.x*center.x+row.y*center.y+row.z*center.z;
            };
            float dx=coordinate(a.x,camera.eyeTime.x),dy=coordinate(a.y,camera.eyeTime.y),dz=coordinate(a.z,camera.eyeTime.z);
            float depth=dx*camera.forward.x+dy*camera.forward.y+dz*camera.forward.z;
            float radial=std::sqrt(std::max(0.f,dx*dx+dy*dy+dz*dz-depth*depth));
            float scale=ScreenLod::stretch(a),r=radius*scale;
            const float entry=ScreenLod::budget(pixels,depth-r,radial+r,scale,false);
            const float stay=previous?ScreenLod::budget(pixels,depth-r,radial+r,scale,true):entry;
            // All proxies were generated from the bind mesh. Moving from
            // one proxy to another must account for BOTH displacements.
            unsigned kept=0;
            for(unsigned i=0;i<available;++i){
                auto* next=choices[i];
                if(next->lodError+lodError<=(next==previous?stay:entry))choices[kept++]=next;
            }
            available=kept;
            return kept!=0;
        };
        if(!std::all_of(batch.begin(),batch.end(),fits)||!std::all_of(colors.begin(),colors.end(),fits))return;
        // The shadow proxy is not necessarily the lowest vertex count.
        eyeProxy=choices[0];
        for(unsigned i=1;i<available;++i)
            if(choices[i]->vertices<eyeProxy->vertices)eyeProxy=choices[i];
        history=eyeProxy;
        const auto n=unsigned(batch.size()+colors.size());
        work.lodReduced+=n;
        work.lodTrianglesSaved+=((vertices-eyeProxy->vertices)/3)*n;
    }
    void upload(ID3D11Device* device,const Triangles& sourceData){
        upload(device,studio::detailVertices(sourceData));
    }
    template<typename Vertex>
    void upload(ID3D11Device* device,const std::vector<Vertex>& sourceData,bool triangleList=true,bool mutableGrid=false){
        if(sourceData.empty())return;
        // A bounded direct-mapped cache recovers locality after glTF/OBJ
        // expansion. Compare every attribute, including UV seams and skin
        // weights. A hash collision is just a miss. Keep section offsets in
        // original index units for the main pass and every shadow cascade.
        const auto* data=&sourceData;
        native=mutableGrid?nullptr:std::make_shared<NativeMesh>();
        auto* staged=native&&currentBridge&&currentBridge->slot&&!currentBridge->blocked&&currentBridge->directOutput?
            &native->source:nullptr;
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
                // Offsets and section counts are measured in indices. Preserve
                // triangle order and all seams; only narrow representable ranges.
                std::vector<std::uint16_t> compact;
                if(packed.size()<=65535){
                    compact.reserve(indices.size());
                    for(auto index:indices)compact.push_back(static_cast<std::uint16_t>(index));
                    indexFormat=DXGI_FORMAT_R16_UINT;
                    ib.ByteWidth=UINT(compact.size()*sizeof(std::uint16_t));
                    savedBytes=ib.ByteWidth;
                    initial.pSysMem=compact.data();
                }
                if(!staged){
                    check(device->CreateBuffer(&ib,&initial,&indexBuffer.buffer),"Upload triangle indices");
                    gpuBytes=ib.ByteWidth;
                }else{
                    indexBuffer.storage=native;indexBuffer.indexed=true;
                    native->indices=ib.ByteWidth;
                    native->indexStart=(UINT(packed.size()*sizeof(Vertex))+3u)&~3u;
                    staged->resize(size_t(native->indexStart)+native->indices);
                    std::memcpy(staged->data()+native->indexStart,initial.pSysMem,ib.ByteWidth);
                }
                data=&packed;
            }
        }
        D3D11_BUFFER_DESC desc{};
        desc.Usage=mutableGrid?D3D11_USAGE_DEFAULT:D3D11_USAGE_IMMUTABLE;
        desc.ByteWidth=UINT(data->size()*sizeof(Vertex));
        desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{data->data(),0,0};
        if(!staged){
            check(device->CreateBuffer(&desc,&init,&geometry.buffer),"Upload 3D mesh");
            gpuBytes+=desc.ByteWidth;
        }else{
            geometry.storage=native;
            native->vertices=desc.ByteWidth;
            if(!native->indices)staged->resize(desc.ByteWidth);
            std::memcpy(staged->data(),init.pSysMem,desc.ByteWidth);
        }
        if constexpr(std::is_same_v<Vertex,GltfVertex>){
            bounds={};
            plain=!clusters;
            for(auto& v:sourceData){
                bounds.include(v.pos);
                if(v.color&0xff000000u)plain=false;
            }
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
    // A revision identity for editable embedded images. The model already
    // stores the source used for invalidation, so MapPool needs no second copy.
    std::shared_ptr<const void> revision;
    unsigned seen{};
    bool streamed{},normalized{};
    bool refreshSource(const studio::Asset& asset){
        // A new view of the same embedded source gets new CPU objects.
        // Share the GPU revision only while that original EXE token lives;
        // mutable imports retain their per-decode invalidation behavior.
        if(asset.parsedGltf||asset.parsedObj){
            std::shared_ptr<const void> handle=asset.mappedRevision;
            if(!handle)handle=asset.parsedGltf;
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
    void build(ID3D11Device* device,const std::vector<GltfVertex>& vertices,const studio::GltfModel& assetModel){
        if(paged&&vertices.size()>=8192*3){
            auto cluster=std::make_shared<ClusterMesh>();
            std::vector<GltfVertex> low;
            cluster->build(vertices,assetModel.parts,low);
            if(low.size()<vertices.size()){
                mesh.clusters=std::move(cluster);
                mesh.upload(device,low,false);
                for(auto& c:mesh.clusters->clusters){
                    mesh.bounds.include(c.bounds.lo);mesh.bounds.include(c.bounds.hi);
                }
            }
        }
        if(!mesh.geometry)mesh.upload(device,vertices);
        // A shadow proxy is useful for ordinary meshes as well as clusters.
        // For smaller meshes reuse an existing LOD rather than adding another buffer.
        const bool proxyNeeded=vertices.size()>=4096*3;
        for(int i=0;i<(proxyNeeded?3:2);++i){
            auto reduced=studio::makeDetailMesh(vertices,assetModel.parts,i+1);
            if(reduced.vertices.empty())continue;
            auto& proxy=levels[i];
            proxy.mesh.upload(device,reduced.vertices);
            proxy.mesh.lodError=reduced.maxDisplacement;
            if(proxy.mesh.traceVertices&&(!mesh.traceVertices||mesh.traceVertices->size()>1536))
                mesh.traceVertices=proxy.mesh.traceVertices;
            proxy.sections=std::move(reduced.sections);
        }
        if(proxyNeeded||vertices.size()>=1800*3){
            auto& low=levels[2].mesh.geometry?levels[2].mesh:levels[1].mesh.geometry?levels[1].mesh:levels[0].mesh;
            if(low.geometry&&low.vertices<levels[1].mesh.vertices)levels[1].mesh.coarse=&low;
            if(low.geometry&&low.vertices<mesh.vertices)mesh.coarse=&low;
            if(low.geometry&&low.vertices<levels[0].mesh.vertices)levels[0].mesh.coarse=&low;
        }
        if(!mesh.clusters){
            mesh.lower={&levels[0].mesh,&levels[1].mesh,&levels[2].mesh};
            for(auto& proxy:levels)proxy.mesh.lower=mesh.lower;
        }
    }
    Mesh& choose(const Object3D& o,const XMFLOAT4& eye,float ratio,const studio::GltfModel& assetModel){
        if(!o.detail.enabled||mesh.skin||(!levels[0].mesh.geometry&&!levels[1].mesh.geometry))return mesh;
        float extent=normalized?o.size.y*std::max({1.f,assetModel.extent.x,assetModel.extent.z}):
            std::max({o.size.x,o.size.y,o.size.z});
        V3 delta=o.pos-V3{eye.x,eye.y,eye.z};
        auto level=studio::detailIndex(o.detail,delta.x*delta.x+delta.y*delta.y+delta.z*delta.z,extent*ratio);
        for(int i=level-1;i>=0;--i)if(levels[i].mesh.geometry)return levels[i].mesh;
        return mesh;
    }
    void ranges(MapPool& cache,const std::string& name,const studio::GltfModel& assetModel){
        mesh.sections.clear();
        if(assetModel.images.empty())return;
        auto identity=streamed?prepared.lock():revision;
        for(auto& proxy:levels)proxy.mesh.sections.clear();
        unsigned sectionIndex=0;
        for(auto& p:assetModel.parts){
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
                if(id<0||id>=int(assetModel.images.size()))continue;
                s.bind(i,cache.get(name+"/"+std::to_string(id),assetModel.images[id],i==0||i==4,nullptr,i==0,identity,i==0?p.alphaCutoff:0));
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
    std::array<Mesh,4> curved;
    // Join each pair of adjacent cells on the sphere and torus. Both
    // triangulations are piecewise linear; the maximum position difference
    // occurs at a vertex of their common refinement. Only the middle two
    // vertices and the diagonal / vertical edge crossing differ.
    void curvedLod(ID3D11Device* device,Mesh& full,unsigned slot,const Triangles& patches,unsigned columns){
        if(!columns||columns%2||patches.empty()||patches.size()%(12*columns))return;
        auto& proxy=curved[slot];
        Triangles reduced;
        reduced.reserve(patches.size()/2);
        float worst=0;
        auto measure=[&](V3 d){worst=std::max(worst,d.x*d.x+d.y*d.y+d.z*d.z);};
        for(size_t k=0;k<patches.size();k+=12){
            const auto* p=patches.data()+k;
            reduced.insert(reduced.end(),{p[0],p[7],p[8],p[0],p[8],p[5]});
            measure(p[1].pos-(p[0].pos+p[7].pos)*.5f);
            measure(p[2].pos-(p[5].pos+p[8].pos)*.5f);
            measure((p[1].pos+p[2].pos-p[0].pos-p[8].pos)*.5f);
        }
        proxy.upload(device,reduced);
        proxy.lodError=std::sqrt(worst)+.000001f;
        // Group 2x2 cells directly from the original lattice. The new
        // diagonal is two old diagonals, so all error extrema are at the
        // five non-corner vertices of each patch (including the centre).
        reduced.clear();worst=0;
        const size_t row=6*columns;
        for(size_t top=0;top<patches.size();top+=2*row){
            for(size_t k=top;k<top+row;k+=12){
                const auto* p=patches.data()+k;
                const auto* q=p+row;
                reduced.insert(reduced.end(),{p[0],p[7],q[8],p[0],q[8],q[5]});
                measure(p[1].pos-(p[0].pos+p[7].pos)*.5f);
                measure(p[5].pos-(p[0].pos+q[5].pos)*.5f);
                measure(p[2].pos-(p[0].pos+q[8].pos)*.5f);
                measure(p[8].pos-(p[7].pos+q[8].pos)*.5f);
                measure(q[2].pos-(q[5].pos+q[8].pos)*.5f);
            }
        }
        auto& distant=curved[slot+2];
        distant.upload(device,reduced);
        distant.lodError=std::sqrt(worst)+.000001f;
        full.lower={&proxy,&distant,nullptr};
    }
    std::map<std::string,Model> models;
    std::vector<Mesh*> batches;
    MapPool images;
    bool virtualGeometry{};
    // Shared grid vertices, 16x16-cell blocks. Contiguous blocks are merged
    // into draw ranges separately for the sun and view, with no frame uploads.
    using Range=IndexRun;
    std::vector<unsigned> retainedIndices;
    unsigned fieldRevision{};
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
    unsigned fieldSeen{};
    Mesh ground,lake;
    bool lakeEnabled{};
    Frustum eyeFrustum,lightFrustum;
    Frustum inner[2];
    unsigned nested{};
    bool wideWind{};
    float detailScale{1.f},smallShadow{};
    XMFLOAT4 detailEye{};
    studio::Terrain cached;
    std::vector<GltfVertex> soilVertices;
    std::vector<studio::GltfBone> stream,palette;
    // Repeated scenery with identical map bindings shares a single draw.
    using MaterialKey=std::tuple<std::uintptr_t,float,unsigned,std::array<std::string,5>>;
    std::map<MaterialKey,Mesh> overrides;
    unsigned instances{},paletteBase{},skinned{};
    RenderWork work;
    // Only the submitting thread resolves materials, skins and native handles.
    // Workers own disjoint chunks and may write only visibility bits.
    struct Candidate {
        Mesh* mesh{};
        Instance record;
        Bounds box;
        bool unbounded{},caster{},eye{},light{};
        unsigned region{};
    };
    std::vector<Candidate> pending;
    void preparePreview(DxBridge& dx,ID3D11Device* device){
        auto restore=[&](Mesh* m){
            if(m&&m->geometry.storage)m->geometry.storage->materialize(dx,device);
        };
        for(auto* m:batches){
            restore(m);restore(m->coarse);restore(m->eyeProxy);
        }
        if(ground.geometry.storage&&!fieldIndices&&!retainedIndices.empty()){
            D3D11_BUFFER_DESC desc{};
            desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
            desc.Usage=D3D11_USAGE_IMMUTABLE;
            desc.ByteWidth=UINT(retainedIndices.size()*sizeof(unsigned));
            D3D11_SUBRESOURCE_DATA initial{retainedIndices.data(),0,0};
            check(device->CreateBuffer(&desc,&initial,&fieldIndices),"Create preview terrain indices");
            ground.gpuBytes+=desc.ByteWidth;
            dx.uploads=true;
        }
    }
    void begin(ID3D11Device* device,ID3D11DeviceContext* commands,const Camera& camera){
        detailEye=camera.eyeTime;
        wideWind=camera.windData.z>0;
        eyeFrustum.set(camera.viewProj);
        lightFrustum.set(camera.shadowVP);
        nested=unsigned(std::max(0,int(camera.splits.w)-1));
        for(unsigned i=0;i<nested;++i)inner[i].set(camera.atlasVP[i]);
        images.begin(device,commands);
        if(ground.geometry&&images.serial-fieldSeen>2){
            fieldIndices.Reset();ground={};lake={};cached={};
            std::vector<unsigned>().swap(retainedIndices);
            std::vector<Block>().swap(blocks);
            std::vector<GltfVertex>().swap(soilVertices);
            ++images.stats.evictions;
        }
        for(int i=0;i<int(primitives.size());i++){
            auto& m=primitives[i];
            if(!m.geometry&&i!=int(Mesh3D::Model)){
                auto original=shape(i);
                m.upload(device,original);
                if(i==int(Mesh3D::Sphere)||i==int(Mesh3D::Ring))
                    curvedLod(device,m,i==int(Mesh3D::Ring)?1:0,original,i==int(Mesh3D::Ring)?ringColumns:sphereColumns);
            }
            m.clear();
        }
        // Scene and Game may alternate with disjoint assets. Give a mesh
        // the same two-view grace period as its texture bindings.
        std::erase_if(models,[&](const auto& pair){
            if(images.serial-pair.second.seen<=2)return false;
            if(pair.second.mesh.geometry)++images.stats.evictions;
            return true;
        });
        for(auto& [_,m]:models){m.mesh.clear();for(auto& proxy:m.levels)proxy.mesh.clear();m.used=false;}
        batches.clear();stream.clear();overrides.clear();ground.clear();lake.clear();
        instances=skinned=paletteBase=0;
        pending.clear();work={};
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
            // Borrow the stream's immutable metadata for this call only.
            // Neither the pose nor the embedded image payload is duplicated.
            const auto& assetModel=asset->parsedGltf?*asset->parsedGltf:m.imported;
            m.seen=images.serial;
            if(!m.used&&(m.refreshSource(*asset)||m.paged!=virtualGeometry)){
                if(m.mesh.geometry)++images.stats.evictions;
                m.revision.reset();m.normalized=false;
                m.paged=virtualGeometry;
                m.mesh={};m.imported={};m.levels={};
                std::string error;
                if(studio::gltfName(item.mesh)){
                    if(asset->parsedGltf||studio::parseGltf(m.bytes,m.imported,error)){
                        if(!m.streamed&&!assetModel.images.empty())m.revision=std::make_shared<char>();
                        m.normalized=bool(assetModel.pose);
                        if(!assetModel.clips.empty()||assetModel.joints){
                            std::vector<studio::GltfSkinVertex> bind;
                            studio::gltfSkin(assetModel,bind);
                            m.mesh.upload(device,bind);
                        }else{
                            std::vector<GltfVertex> vertices;
                            studio::sampleGltf(assetModel,{},0,vertices);
                            m.build(device,vertices,assetModel);
                            // Static geometry only needs bounds and ranges after upload.
                            m.imported.pose.reset();
                        }
                    }
                }else{
                    Triangles vertices;
                    if(asset->parsedObj)m.build(device,studio::detailVertices(*asset->parsedObj),assetModel);
                    else if(studio::parseObj(m.bytes,vertices,error))m.build(device,studio::detailVertices(vertices),assetModel);
                }
                if(m.mesh.geometry)++images.stats.modelUploads;
            }else if(!m.used&&m.mesh.geometry)++images.stats.modelHits;
            if(!m.used)m.ranges(images,item.mesh,assetModel);
            m.used=true;
            if(m.mesh.geometry&&m.mesh.skin){
                using M=decltype(item.motion);
                studio::GltfBlend state;
                state.clip=item.clip;
                if(state.clip.empty()&&!assetModel.clips.empty())state.clip=assetModel.clips.front().name;
                state.time=(item.animTime<0?time:item.animTime)*item.animationSpeed;
                state.loop=item.animTime<0||(item.motion!=M::Death&&item.motion!=M::Hit&&item.motion!=M::Attack);
                state.previous=item.previousClip;
                state.previousTime=item.previousTime*item.animationSpeed;
                state.previousLoop=state.previous!="death"&&state.previous!="hit"&&state.previous!="attack";
                state.blend=item.blend;
                studio::bindTracks(state,item);
                if(scene)studio::bindFooting(state,item,*scene);
                studio::bindRetarget(state,item,project);
                if(!studio::gltfPalette(assetModel,state,palette)||palette.empty()||
                   stream.size()+palette.size()>524288)return primitives[0];
                paletteBase=UINT(stream.size());
                stream.insert(stream.end(),palette.begin(),palette.end());
            }
            if(m.mesh.geometry)return m.choose(item,detailEye,detailScale,assetModel);
        }
        return primitives[0];
    }
    Mesh& surface(Mesh& sourceMesh,const studio::Project& p,const Object3D& item){
        if(!painted(item)&&(item.uvScale==1||sourceMesh.sections.empty()))return sourceMesh;
        auto [it,added]=overrides.try_emplace(MaterialKey{
            sourceMesh.geometry.key(),item.uvScale,item.liveSurface,
            {item.albedoMap,item.normalMap,item.metalRoughMap,item.aoMap,item.emissiveMap}});
        auto& result=it->second;
        if(!added)return result;
        result.native=sourceMesh.native;
        result.geometry=sourceMesh.geometry;result.vertices=sourceMesh.vertices;
        result.indexBuffer=sourceMesh.indexBuffer;result.indexFormat=sourceMesh.indexFormat;
        result.clusters=sourceMesh.clusters;
        result.bounds=sourceMesh.bounds;result.traceVertices=sourceMesh.traceVertices;
        result.skin=sourceMesh.skin;result.sections=sourceMesh.sections;result.plain=sourceMesh.plain;
        result.influences=sourceMesh.influences;
        if(result.sections.empty())result.sections.emplace_back().count=result.vertices;
        for(auto& sec:result.sections)sec.overrides(images,p,item);
        return result;
    }
    void terrain(ID3D11Device* d,ID3D11DeviceContext* dc,const studio::Project& project,const studio::Terrain& t,bool ocean,float amplitude){
        if(!t.valid())return;
        fieldSeen=images.serial;
        auto& grid=soilVertices;
        auto refresh=[&](int begin,int end){
            for(int z=begin;z<end;++z)for(int x=0;x<t.n;++x){
                auto i=size_t(z*t.n+x);
                auto& vert=grid[i];
                auto dx=t.point(std::min(t.n-1,x+1),z)-t.point(std::max(0,x-1),z);
                auto dz=t.point(x,std::min(t.n-1,z+1))-t.point(x,std::max(0,z-1));
                vert.pos=t.point(x,z);vert.normal=normal(cross(dz,dx));
                vert.emission=t.paint[i]*(1.f/255);
                vert.u=t.deformable&&i<t.mud.size()?-float(t.mud[i])/255.f:0;
                float wet=i<t.wet.size()?t.wet[i]:0;
                float rut=i<t.rut.size()?std::max(0.f,t.rut[i]):0;
                vert.v=t.deformable?std::clamp(wet*.72f+rut*4.f,0.f,1.f):0;
            }
        };
        if(ground.geometry&&!ocean&&!lakeEnabled&&t.deformable&&cached.deformable&&
           cached.n==t.n&&cached.span==t.span&&cached.offsetX==t.offsetX&&cached.offsetZ==t.offsetZ&&cached!=t){
            // The index topology is immutable. Include a one-row halo for normals.
            int first=t.n,last=0;
            auto compare=[&](const auto& a,const auto& b){
                if(a.size()!=b.size()){first=0;last=t.n;return;}
                if(a.empty())return;
                for(int z=0;z<t.n;++z){
                    if(z>=first&&z<last)continue;
                    if(!std::equal(a.begin()+z*t.n,a.begin()+(z+1)*t.n,b.begin()+z*t.n)){
                        first=std::min(first,z);last=std::max(last,z+1);
                    }
                }
            };
            compare(t.heights,cached.heights);compare(t.paint,cached.paint);
            compare(t.mud,cached.mud);compare(t.rut,cached.rut);compare(t.wet,cached.wet);
            if(first<last){
                first=std::max(0,first-1);last=std::min(t.n,last+1);
                refresh(first,last);
                D3D11_BOX patch{UINT(first*t.n*sizeof(GltfVertex)),0,0,UINT(last*t.n*sizeof(GltfVertex)),1,1};
                dc->UpdateSubresource(ground.geometry.Get(),0,&patch,grid.data()+first*t.n,0,0);
                ground.bounds={};
                for(auto& b:blocks){
                    if(b.z+16>=first&&b.z<last){
                        b.bounds={};
                        for(int z=b.z;z<=std::min(t.n-1,b.z+16);++z)
                            for(int x=b.x;x<=std::min(t.n-1,b.x+16);++x)b.bounds.include(grid[z*t.n+x].pos);
                    }
                    ground.bounds.include(b.bounds.lo);ground.bounds.include(b.bounds.hi);
                }
            }
            cached=t;
        }
        if(!ground.geometry||lakeEnabled!=ocean||cached!=t){
            cached=t;ground={};lake={};lakeEnabled=ocean;
            grid.resize(t.heights.size());
            refresh(0,t.n);
            ground.upload(d,grid,false,t.deformable);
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
            fieldIndices.Reset();
            if(!ground.geometry.storage||indices.size()>1024*1024){
                check(d->CreateBuffer(&desc,&init,&fieldIndices),"Upload terrain indices");
                ground.gpuBytes+=desc.ByteWidth;
            }
            ++fieldRevision;
            // Keep a bounded CPU source for sparse terrain draws. Giant
            // maps use streamed pages or the immutable range fallback.
            if(indices.size()<=1024*1024)retainedIndices=std::move(indices);
            else std::vector<unsigned>().swap(retainedIndices);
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
    void add(Mesh& mesh,FXMMATRIX world,unsigned rgb,float kind,float glow,float rough,float sel,float seed=0,float metallic=0,float flash=0,bool authored=false,bool canopy=false,bool automatic=true){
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
        auto& item=pending.emplace_back();
        item.mesh=&mesh;
        item.caster=&mesh!=&primitives[aura] && &mesh!=&lake;
        bool crown=kind==19||canopy;
        bool moving=(&mesh==&primitives[9]||crown);
        if(sel>0||moving||!automatic)mesh.allowLod=false;
        item.unbounded=mesh.skin&&posed.lo.x>posed.hi.x;
        if(!item.unbounded){
            Bounds bounds=(mesh.skin?posed:mesh.bounds).transformed(world);
            if(moving){
                float wind=(wideWind?.48f:.18f)*(bounds.hi.y-bounds.lo.y);
                if(crown)wind*=.15f;
                bounds.lo.x-=wind;bounds.hi.x+=wind;
                bounds.lo.z-=wind;bounds.hi.z+=wind;
            }
            item.box=bounds;
        }
        auto& a=item.record;
        auto t=XMMatrixTranspose(world);
        XMStoreFloat4(&a.x,t.r[0]);XMStoreFloat4(&a.y,t.r[1]);XMStoreFloat4(&a.z,t.r[2]);
        unsigned wind=moving?64u:0u;
        unsigned tag=unsigned(kind)|wind|(authored?128u:0u);
        a.base=(rgb&0x00ffffffu)|(tag<<24);
        a.params={glow,rough,sel,seed};
        a.surface={metallic,flash,mesh.skin?float(paletteBase):0.f};
        if(pending.size()==8192)flush();
    }

    void flush(){
        if(pending.empty())return;
        constexpr size_t groupSize=16,grain=64;
        auto cull=[&](size_t begin,size_t end){
            for(auto first=begin;first<end;first+=groupSize){
                auto last=std::min(first+groupSize,end);
                Bounds box;
                for(auto i=first;i<last;++i)if(!pending[i].unbounded){
                    box.include(pending[i].box.lo);box.include(pending[i].box.hi);
                }
                // An entire block can be outside the eye and inside the
                // sun. Never discard it based on camera visibility alone.
                unsigned view=eyeFrustum.classify(box),sun=lightFrustum.classify(box);
                for(auto i=first;i<last;++i){
                    auto& item=pending[i];
                    if(item.unbounded){item.eye=item.light=true;continue;}
                    const auto& b=item.box;
                    item.eye=eyeFrustum.sees(b,view);
                    item.light=item.caster&&lightFrustum.sees(b,sun);
                    if(item.light&&smallShadow>0&&!item.mesh->skin&&item.record.params.z==0){
                        auto span=b.hi-b.lo;
                        float size=std::max({span.x,span.y,span.z});
                        float x=.5f*(b.hi.x+b.lo.x)-detailEye.x;
                        float z=.5f*(b.hi.z+b.lo.z)-detailEye.z;
                        if(size<smallShadow&&(size<smallShadow*.38f||x*x+z*z>72.f))item.light=false;
                    }
                    while(item.light&&item.region<nested&&!inner[item.region].sees(b))++item.region;
                }
            }
        };
        work.candidates+=unsigned(pending.size());
        work.groups+=unsigned((pending.size()+groupSize-1)/groupSize);
        if(pending.size()>=grain*2){
            taskPool().parallelForShared(pending.size(),grain,cull);
            work.jobs+=unsigned((pending.size()+grain-1)/grain);
        }else cull(0,pending.size());
        // Commit in submission order, even if the last worker finished first.
        // Preserve the shared palette indices and transparent tie ordering.
        for(auto& item:pending){
            if(!item.eye&&!item.light){++work.rejected;continue;}
            if(instances>=49152)break;
            auto& mesh=*item.mesh;
            if(mesh.empty()){batches.push_back(&mesh);mesh.queued=true;}
            const auto& a=item.record;
            if(item.eye&&((a.base>>24)&63u)!=13u)mesh.onlyImported=false;
            if(mesh.skin)++skinned;
            if(!item.region)(!item.light?mesh.colors:!item.eye?mesh.shadows:mesh.batch).push_back(a);
            else {
                auto& ring=mesh.outer[item.region-1];
                (item.eye?ring.batch:ring.shadows).push_back(a);
            }
            ++instances;
        }
        pending.clear();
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
    void strut(V3 start,V3 end,float width,unsigned tint,float glow=0){
        auto d=end-start;
        float span=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
        if(span<.0001f)return;
        V3 axis{XMConvertToDegrees(std::acos(std::clamp(d.y/span,-1.f,1.f))),
                XMConvertToDegrees(std::atan2(d.x,d.z)),0};
        part(cylinder,(start+end)*.5f,{width,span,width},tint,glow,.28f,0,axis,0,.54f);
    }
    void suspension(const Object3D& o,const studio::Component& vehicle){
        const auto chassis=root;
        const float radius=float(vehicle.value("radius",.39));
        const float width=float(vehicle.value("wheelWidth",.32));
        const float track=float(vehicle.value("track",1.78))*.5f;
        const float base=float(vehicle.value("wheelbase",2.56))*.5f;
        constexpr unsigned ink=0x142136,rubber=0x151925,aluminum=0xb9cad6,amber=0xff9b3a;
        for(int i=0;i<4;++i){
            const auto& tire=o.wheels[i];
            float side=(i%2)?1.f:-1.f;
            auto pos=tire.local;
            if(pos==V3{})pos={side*track,-float(vehicle.value("rest",.53))*.72f,i<2?base:-base};
            auto hub=pos+V3{-side*width*.48f,0,0};
            strut({side*track*.44f,.04f,pos.z},hub,.09f,aluminum);
            strut({side*track*.74f,.18f,pos.z},hub,.105f,amber);
            root=XMMatrixRotationX(XMConvertToRadians(tire.spin))*XMMatrixRotationY(XMConvertToRadians(tire.steer))*
                 XMMatrixTranslation(pos.x,pos.y,pos.z)*chassis;
            auto disk=[&](float outward,float d,float length,unsigned color,float glow=0){
                part(cylinder,{side*outward*width,0,0},{radius*d,width*length,radius*d},color,glow,.38f,0,{0,0,90},0,.3f);
            };
            disk(0,1.94f,1,rubber);disk(.51f,1.28f,.09f,aluminum);
            disk(.56f,1.09f,.065f,ink);disk(.61f,.48f,.15f,amber,.14f);
            for(int k=0;k<14;k++){
                const float angle=XM_2PI*k/14;
                part(box,{0,radius*.964f*std::cos(angle),radius*.964f*std::sin(angle)},
                     {width*1.045f,radius*.103f,radius*.182f},0x252b33,0,.71f,0,{XMConvertToDegrees(angle),0,0});
            }
            for(int k=0;k<3;k++)part(box,{side*.603f*width,0,0},{width*.08f,radius*.124f,radius*1.09f},
                                     aluminum,.015f,.29f,0,{float(k*60),0,0});
            root=chassis;
            // Evaluate splash arcs from the same wheel motion and scene clock during replay.
            const bool water=tire.surface==2;
            if(tire.support&&(water||tire.surface==1)){
                const auto speed=std::abs(tire.rpm)*radius*.10472f;
                float energy=std::min(1.f,(speed+tire.slip*.65f)/8.f);
                if(energy>.12f){
                    float dir=tire.rpm<0?-1.f:1.f;
                    unsigned tint=water?0xaaf4ff:0x743e24;
                    for(int k=0;k<15;++k){
                        float t=std::fmod(time*2.45f+i*.072f+k*.381966f,1.f);
                        float spread=.65f+.3f*std::sin(float(53*k+i));
                        float lift=t*(1-t)*energy*spread*(water?4.7f:3.2f);
                        float r=(1.f-t*.74f)*(.08f+.07f*spread)*energy;
                        V3 drop=pos+V3{side*(width*.36f+(.2f+energy)*spread*t),lift-radius*.5f,
                            -dir*(.1f+t*(radius+speed*.14f)*spread)};
                        part(box,drop,{r,r*.88f,r*1.7f},tint,water?.23f:0,.58f,0,{t*232.f,side*t*90,0});
                    }
                }
            }
        }
        if(!vehicle.value("shell",1))return;
        // Optional coachwork, sized from the authored body; custom meshes can keep just the running gear.
        root=XMMatrixScaling(o.size.x*.5f,o.size.y/.7f,o.size.z/3.6f)*chassis;
        auto panel=[&](V3 p,V3 size,unsigned color,float glow=0,float pitch=0.f){
            part(box,p,size,color,glow,.28f,0,{pitch,0,0},0,.46f);
        };
        auto paint=o.color;
        if(vehicle.value("fullWheel")){
            // Expedition carrier, rear canisters, winch drum and protective hoops.
            for(float side:{-1.f,1.f}){
                for(float z:{-.83f,.64f})panel({side*.68f,1.17f,z},{.083f,.24f,.081f},ink);
                panel({side*.68f,1.29f,-.09f},{.08f,.075f,1.59f},ink);
                panel({side*.58f,.614f,-1.54f},{.29f,.56f,.32f},side>0?0xd34721:0x56795b);
                panel({side*.58f,.795f,-1.54f},{.345f,.078f,.35f},ink);
                panel({side*.58f,.934f,-1.54f},{.16f,.08f,.1f},aluminum);
                panel({side*.75f,.212f,1.918f},{.065f,.58f,.086f},ink);
                panel({side*.94f,.78f,.26f},{.23f,.18f,.13f},ink);
            }
            for(float z:{-.83f,-.13f,.64f})panel({0,1.294f,z},{1.39f,.08f,.067f},ink);
            panel({0,1.174f,-.09f},{1.22f,.2f,1.23f},0x566456);
            for(float x:{-.4f,.4f})panel({x,1.187f,-.09f},{.063f,.214f,1.26f},amber);
            panel({0,.5f,1.914f},{1.58f,.073f,.081f},ink);
            part(cylinder,{0,.07f,1.87f},{.32f,.72f,.32f},aluminum,.02f,.48f,0,{0,0,90});
        }
        panel({0,-.11f,0},{1.49f,.38f,3.56f},ink);
        panel({0,.125f,0},{1.93f,.42f,3.53f},paint,.06f);
        panel({0,.56f,-.08f},{1.69f,.68f,1.9f},0x14263c,.035f);
        panel({0,.56f,.89f},{1.65f,.74f,.08f},0x345372,.06f,-28);
        panel({0,.94f,-.11f},{1.86f,.12f,2.12f},paint,.08f);
        panel({0,1.028f,-.16f},{1.47f,.06f,1.57f},ink);
        panel({0,.38f,1.36f},{1.55f,.12f,.77f},paint,.1f);
        panel({0,.6f,-1.045f},{1.54f,.41f,.05f},0x254861,.09f);
        panel({0,.19f,-1.79f},{1.8f,.33f,.11f},ink);
        panel({0,.18f,-1.86f},{.54f,.155f,.028f},0xffcb64,.23f);
        panel({0,-.095f,-1.836f},{2.02f,.155f,.2f},aluminum);
        for(float side:{-1.f,1.f}){
            panel({side*.865f,.578f,-.17f},{.07f,.7f,.102f},paint);
            panel({side*.864f,.54f,-.983f},{.12f,.74f,.14f},paint);
            panel({side*.93f,.41f,-1.47f},{.14f,.24f,.7f},paint);
            panel({side*.66f,.204f,-1.861f},{.402f,.128f,.05f},0xff3823,.91f);
            panel({side*.721f,.196f,1.78f},{.36f,.186f,.05f},0xe4fbff,.79f);
            panel({side*.714f,1.085f,-.09f},{.068f,.06f,1.76f},aluminum);
            panel({side*.928f,-.118f,-.02f},{.16f,.113f,1.72f},ink);
            for(float end:{-1.f,1.f})panel({side*.941f,.114f,end*1.27f},{.312f,.153f,.9f},ink);
        }
        for(int k=-2;k<=2;k++)panel({float(k)*.257f,1.083f,.755f},{.213f,.112f,.126f},0xffdf87,.51f);
        part(cylinder,{0,.44f,-1.504f},{.86f,.25f,.86f},rubber,0,.7f,0,{90,0,0});
        part(cylinder,{0,.44f,-1.657f},{.54f,.09f,.54f},aluminum,0,.23f,0,{90,0,0});
        part(cylinder,{0,.44f,-1.713f},{.37f,.08f,.37f},ink,.05f,.34f,0,{90,0,0});
        root=chassis;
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
                     o.glow,o.roughness,0,1-fade,o.metallic,0,false,false,
                     o.detail.enabled&&o.detail.preview<0);
            return;
        }
        root=transform({1,1,1},o.rotation,o.pos);
        if(space.scripted)for(const auto& component:o.behaviors)
            if(component.enabled&&component.kind==studio::ComponentKind::Vehicle){
                suspension(o,component);
                if(component.value("shell",1))return;
            }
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
            o.roughness,selected,0,o.metallic,o.flash,gltf&&o.authoredMaterial,canopy,
            o.detail.enabled&&o.detail.preview<0);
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
        if(space.scripted){
            // A visible distance constraint shares the simulation's two local anchors.
            selected=0;root=XMMatrixIdentity();
            for(auto& o:space.objects)if(o.visible)for(auto& j:o.behaviors){
                if(!j.enabled||j.kind!=studio::ComponentKind::Joint)continue;
                int type=int(j.value("kind"));if(type!=1&&type!=4&&type!=5)continue;
                float diameter=std::clamp(float(j.value("rod")),0.f,5.f);
                if(!diameter)continue;
                auto endpoint=[](const Object3D& obj,V3 offset){
                    auto m=transform({1,1,1},obj.rotation,obj.pos);
                    auto v=XMVector3TransformCoord(XMVectorSet(offset.x,offset.y,offset.z,1),m);
                    return V3{XMVectorGetX(v),XMVectorGetY(v),XMVectorGetZ(v)};
                };
                auto a=endpoint(o,{float(j.value("ax")),float(j.value("ay")),float(j.value("az"))});
                V3 b{float(j.value("bx")),float(j.value("by")),float(j.value("bz"))};
                if(int id=int(j.value("target"))){
                    auto* peer=space.find(id);if(!peer||!peer->visible)continue;
                    b=endpoint(*peer,b);
                }
                auto d=b-a;
                float span=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
                if(span<.001f)continue;
                if(type==1){strut(a,b,diameter,0xe3b36d,.13f);continue;}
                const float rest=float(j.value("length"));
                if(type==5){
                    auto index=int(&j-o.behaviors.data());
                    auto cable=std::find_if(space.cables.begin(),space.cables.end(),[&](const auto& c){
                        return c.owner==o.id&&c.slot==index;
                    });
                    if(cable!=space.cables.end()&&(cable->winch||j.value("wrap"))){
                        if(!cable->attached)continue;
                        const auto& path=cable->points;
                        float slack=std::clamp((cable->length-cable->distance)/std::max(.01f,cable->distance),0.f,1.f);
                        for(size_t i=1;i<path.size();++i){
                            auto from=path[i-1],to=path[i],v=to-from;
                            float drop=std::min(.57f,std::sqrt(slack*(v.x*v.x+v.z*v.z))*.34f);
                            const int steps=drop>.012f?8:1;
                            auto prev=from;
                            for(int k=1;k<=steps;k++){
                                float t=float(k)/steps;
                                auto next=from+v*t-V3{0,drop*4*t*(1-t),0};
                                strut(prev,next,diameter,cable->tension>250?0xffab27:0xffda7c,.29f);
                                prev=next;
                            }
                            const float r=diameter*(i+1==path.size()?3.4f:2.1f);
                            part(cylinder,to,{r,r,r},0xff762f,.35f);
                        }
                        continue;
                    }
                    if(j.value("winch")&&!j.value("attached",1))continue;
                    float sag=std::sqrt(std::max(0.f,rest*rest-span*span))*.39f;
                    V3 last=a;const int pieces=sag>.005f?10:1;
                    for(int i=1;i<=pieces;++i){
                        float t=float(i)/float(pieces);
                        auto q=a+d*t-V3{0,sag*4*t*(1-t),0};
                        strut(last,q,diameter,0xe9b366,.09f);
                        last=q;
                    }
                }else{
                    auto axis=XMVector3Normalize(XMVectorSet(d.x,d.y,d.z,0));
                    auto u=XMVector3Normalize(XMVector3Cross(axis,std::abs(d.y/span)>.95f?
                        XMVectorSet(1,0,0,0):XMVectorSet(0,1,0,0)));
                    auto v=XMVector3Cross(axis,u);
                    V3 last=a;
                    for(int i=1;i<=42;++i){
                        float t=i/42.f,angle=t*XM_2PI*6.f;
                        auto r=XMVectorAdd(XMVectorScale(u,std::sin(angle)),XMVectorScale(v,std::cos(angle)));
                        V3 radial{XMVectorGetX(r),XMVectorGetY(r),XMVectorGetZ(r)};
                        auto q=a+d*t+radial*(i==42?0.f:diameter*1.63f);
                        strut(last,q,diameter*.67f,0xf17c3c,.2f);last=q;
                    }
                }
            }
        }
        if(!space.pages||space.pages->empty())
            list.terrain(device,dc,project,space.terrain,space.frontier.enabled&&space.frontier.lake,space.weather.waveHeight);
        selected=0;
        root=XMMatrixIdentity();
        for(const auto& s:space.sparks){
            float r=std::max(.015f,s.radius);
            part(gem,s.pos,{r,r*1.51f,r},s.color,.74f,.35f,0,{time*75,time*55,time*129});
            auraAt(s.pos,{r*4,r*4,1},s.color,.45f);
        }
        if(space.studioBackdrop)return;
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
// One compact stream per viewport and pass. A hit reuses the index buffer
// across frames without touching vertices or re-uploading indices.
struct TerrainBatch {
    ComPtr<ID3D11Buffer> buffer;
    UINT capacity{},revision{},count{};
    std::vector<IndexRun> spans,last;
    bool compact(ID3D11Device* device,ID3D11DeviceContext* dc,const DrawList& list,
                 std::vector<unsigned>& scratch){
        if(spans.size()<2||list.retainedIndices.empty())return false;
        if(revision==list.fieldRevision&&spans==last&&buffer)return true;
        gatherIndices(list.retainedIndices,spans,scratch);
        auto required=UINT(scratch.size());
        if(!required||required>262144)return false;
        if(capacity<required){
            D3D11_BUFFER_DESC desc{};
            desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
            desc.Usage=D3D11_USAGE_DYNAMIC;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            desc.ByteWidth=((required+4095u)&~4095u)*UINT(sizeof(UINT));
            ComPtr<ID3D11Buffer> next;
            check(device->CreateBuffer(&desc,nullptr,&next),"Allocate terrain batch");
            buffer=std::move(next);capacity=desc.ByteWidth/UINT(sizeof(UINT));last.clear();
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(dc->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Map terrain batch");
        std::memcpy(mapped.pData,scratch.data(),required*sizeof(UINT));
        dc->Unmap(buffer.Get(),0);
        revision=list.fieldRevision;count=required;last=spans;
        return true;
    }
};
struct Target {
    std::array<TerrainBatch,5> terrainBatches;
    std::uint64_t lastFrame{};
    InstanceCache instances;
    IndirectQueue indirect;
    SunAtlas sun;
    RayScene rays;
    LakeView water;
    FilmFrame film;
    TemporalHistory history;
    SpatialOptions lastOptions{};
    float fogWidth{};
    unsigned width{},height{},sampleCount{};
    ComPtr<ID3D11Texture2D> color,resolved;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID2D1Bitmap1> bitmap;
    void resize(UINT w,UINT h,UINT samples){
        if(width==w&&height==h&&samples==sampleCount)return;
        // Changing render scale invalidates only size-dependent views. Keep
        // packed instances, ray meshes and the light atlas on the GPU.
        width=height=sampleCount=0;
        water={};film={};history={};
        indirect.depth.Reset();indirect.depthOwner.Reset();indirect.resetAtlas();
        bitmap.Reset();target.Reset();depth.Reset();resolved.Reset();color.Reset();
        width=w;height=h;sampleCount=samples;
    }
    // A native-only view has its own attachments. Materialize the legacy
    // depth/color pair lazily if this view ever takes the other path.
    void create(ID3D11Device* device,ID2D1DeviceContext* painter){
        if(depth)return;
        const auto w=width,h=height,samples=sampleCount;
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
// Graph edges are logical versions, not extra textures. Track scene depth
// separately: the compute pass must finish reading the opaque depth SRV
// before the foliage pass resumes writing the DSV.
enum class Step { Shadows, Lighting, Opaque, Occlusion, Foliage, Overlays, Resolve, Temporal, Film };
using ViewGraph=PassGraph<Step>;
static ViewGraph::Plan scheduleView(bool foliage,bool gpuCull,bool msaa,bool temporal,bool post){
    using Mask=ViewGraph::Mask;
    constexpr Mask scene=1,atlas=2,lighting=4,opaque=8,depth=16,args=32,covered=64,
                   shaded=128,resolved=256,history=512,display=1024;
    ViewGraph graph;
    graph.add(Step::Shadows,scene,atlas);
    graph.add(Step::Lighting,scene|atlas,lighting);
    graph.add(Step::Opaque,scene|lighting,opaque|depth);
    graph.add(Step::Occlusion,depth|scene,args);
    graph.add(Step::Foliage,opaque|depth|(gpuCull?args:0),covered);
    graph.add(Step::Overlays,foliage?covered:opaque,shaded);
    graph.add(Step::Resolve,shaded,resolved);
    const Mask input=msaa?resolved:shaded;
    graph.add(Step::Temporal,input|depth,history);
    graph.add(Step::Film,temporal?history:input,display);
    return graph.compile(post?display:temporal?history:input,scene);
}

// A worker borrows this view only until completion. Drain on exceptional
// exits as well, before the render thread can discard its captured state.
struct RecordingFence {
    std::optional<std::future<void>> task;
    ~RecordingFence(){if(task&&task->valid())task->wait();}
    void join(){if(task)task->get();}
};

// Native raster backend. The scene compiler and the material sources are
// shared with the compatibility renderer. No D3D11 draw or compute commands
// are emitted on this path. D3D11On12 still owns imported textures and the HUD.
namespace native {
using Resource=ID3D12Resource;
using List=ID3D12GraphicsCommandList;
using State=D3D12_RESOURCE_STATES;
constexpr auto common=D3D12_RESOURCE_STATE_COMMON,rt=D3D12_RESOURCE_STATE_RENDER_TARGET,
    depthWrite=D3D12_RESOURCE_STATE_DEPTH_WRITE,read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
    csRead=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto bgra=DXGI_FORMAT_B8G8R8A8_UNORM,linearZ=DXGI_FORMAT_R32_FLOAT,
    zFormat=DXGI_FORMAT_D32_FLOAT,half4=DXGI_FORMAT_R16G16B16A16_FLOAT;
static void barrier(List* l,Resource* r,State before,State after){
    if(before==after)return;
    D3D12_RESOURCE_BARRIER b{};
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    l->ResourceBarrier(1,&b);
}
struct Heap {
    ComPtr<ID3D12DescriptorHeap> heap;
    UINT step{};
    void init(ID3D12Device* device,D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count){
        D3D12_DESCRIPTOR_HEAP_DESC d{type,count,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
        check(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&heap)),"Native targets");
        step=device->GetDescriptorHandleIncrementSize(type);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE at(UINT i)const{
        return {heap->GetCPUDescriptorHandleForHeapStart().ptr+SIZE_T(step)*i};
    }
};
#include "dx_upload.inl"
enum Image:UINT { Color, Sun, Z, Flux, Probes, Fog, AO, Past0, Past1, Depth0, Depth1, Light, Temp, Final, HiZ, Contacts, LightBins, Count };
struct View {
    std::array<ComPtr<Resource>,Count> textures;
    std::array<State,Count> states{};
    Heap targets,depths,views;
    ComPtr<ID3D11Resource> shared;
    ComPtr<ID2D1Bitmap1> bitmap;
    ComPtr<Resource> compact,args,rates;
    UINT64 bytes(ID3D12Device* d)const{
        UINT64 result=0;
        auto add=[&](const ComPtr<Resource>& res){
            if(!res)return;
            auto desc=res->GetDesc();
            result+=d->GetResourceAllocationInfo(0,1,&desc).SizeInBytes;
        };
        for(auto& res:textures)add(res);
        add(compact);add(args);add(rates);
        return result;
    }
    UINT capacity{};
    struct Size {
        UINT w,h,fw,fh,sun,fx,fy;
        bool flux,glow,ao;
        HiZPlan hz;
        bool same(const Size& r)const{
            return w==r.w&&h==r.h&&fw==r.fw&&fh==r.fh&&sun==r.sun&&fx==r.fx&&fy==r.fy&&
                   flux==r.flux&&glow==r.glow&&ao==r.ao;
        }
    } size{};
    void to(List* cmd,UINT i,State state){
        barrier(cmd,textures[i].Get(),states[i],state);states[i]=state;
    }
    void init(DxBridge& dx,Size s){
        size=s;
        auto* d=dx.device.Get();
        targets.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,Count);
        depths.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_DSV,Count+1);
        views.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,Count+1);
        auto create=[&](UINT i,UINT w,UINT h,DXGI_FORMAT format){
            bool depth=format==zFormat;
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width=w;desc.Height=h;desc.DepthOrArraySize=desc.MipLevels=1;desc.SampleDesc.Count=1;
            desc.Format=depth?DXGI_FORMAT_R32_TYPELESS:format;
            desc.Flags=depth?D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL:
                i==HiZ?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{zFormat};clear.DepthStencil.Depth=1.f;
            auto& tex=textures[i];
            check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,depth?&clear:nullptr,
                IID_PPV_ARGS(&tex)),"Native view texture");
            if(depth){
                D3D12_DEPTH_STENCIL_VIEW_DESC v{};v.Format=zFormat;v.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
                d->CreateDepthStencilView(tex.Get(),&v,depths.at(i));
                if(i==Z){
                    v.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
                    d->CreateDepthStencilView(tex.Get(),&v,depths.at(Count));
                }
            }else if(i!=HiZ)d->CreateRenderTargetView(tex.Get(),nullptr,targets.at(i));
            else d->CreateUnorderedAccessView(tex.Get(),nullptr,nullptr,views.at(Count));
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=depth?linearZ:format;
            view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
            view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            d->CreateShaderResourceView(tex.Get(),&view,views.at(i));
        };
        create(Color,s.w,s.h,bgra);create(Z,s.w,s.h,zFormat);create(Sun,s.sun,s.sun,zFormat);
        if(s.flux){create(Flux,s.sun,s.sun,DXGI_FORMAT_R8G8B8A8_UNORM);create(Probes,24,288,half4);}
        if(s.fx)create(Fog,s.fx,s.fy,half4);
        if(s.ao)create(AO,s.w/2,s.h/2,DXGI_FORMAT_R16G16_FLOAT);
        if(s.hz.rows)create(HiZ,s.hz.width,s.hz.height(),linearZ);
        for(UINT i=0;i<2;++i){create(Past0+i,s.fw,s.fh,bgra);create(Depth0+i,s.fw,s.fh,linearZ);}
        if(s.glow){create(Light,s.fw/4,s.fh/4,bgra);create(Temp,s.fw/4,s.fh/4,bgra);}
        create(Final,s.fw,s.fh,bgra);
    }
    // Only offscreen, transformed and clipped views ever expose Final to 11.
    void forOverlay(DxBridge& dx,ID2D1DeviceContext* painter){
        if(bitmap)return;
        D3D11_RESOURCE_FLAGS flags{};flags.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        check(dx.bridge->CreateWrappedResource(textures[Final].Get(),&flags,read,common,IID_PPV_ARGS(&shared)),"Wrap display");
        // A newly created wrapped resource is acquired. Release it before native use.
        dx.bridge->ReleaseWrappedResources(shared.GetAddressOf(),1);
        dx.uploads=true;
        ComPtr<IDXGISurface> surface;
        check(shared.As(&surface),"Native viewport surface");
        auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(bgra,D2D1_ALPHA_MODE_PREMULTIPLIED),96.f,96.f);
        check(painter->CreateBitmapFromDxgiSurface(surface.Get(),&props,&bitmap),"Native viewport bitmap");
    }
};
struct Programs {
    struct Root {ComPtr<ID3D12RootSignature> handle;ComPtr<ID3DBlob> bytes;};
    enum Layout:UINT {World,Aniso,Screen,Cull};
    enum PrimeMode {Off,Automatic,Force};
    const PrimeMode prepass=DxBridge::setting(L"FUYA_PREPASS",L"0")?Off:
        DxBridge::setting(L"FUYA_PREPASS",L"1")?Force:Automatic;
    static bool early(std::string_view entry){
        return entry=="modelSolidPS"||entry=="propSolidPS"||entry=="terrainSinglePS"||entry=="solidPS";
    }
    Root roots[4];
    ComPtr<ID3D12CommandSignature> indirect[2];
    UINT commandStride{20};
    bool materialCommands{};
    static constexpr UINT mapCount=96;
    std::unordered_map<std::string,ComPtr<ID3DBlob>> shaders;
    std::map<std::tuple<std::string_view,std::string_view,unsigned>,ComPtr<ID3D12PipelineState>> programs;
    ComPtr<ID3D12PipelineState> pyramid,visibility;
    Heap blanks;
    bool ready{};
    static D3D12_SHADER_BYTECODE bytecode(ID3DBlob* b){return {b->GetBufferPointer(),b->GetBufferSize()};}
    D3D12_SHADER_BYTECODE shader(const char* entry,bool vs,bool skin=false,bool indexed=false){
        std::string key=entry;if(skin)key+="_skin";if(indexed)key+="_table";
        auto& code=shaders[key];
        if(!code){
            std::string_view n=entry;
            // A standard clamp/linear presentation pass preserves the
            // composed BGRA8 image when reconstruction and output differ.
            static constexpr char present[]=R"fuya(
                Texture2D image:register(t0);
                SamplerState edge:register(s0);
                float4 finalDisplay(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target {
                    return image.SampleLevel(edge,uv,0);
                }
            )fuya";
            const char* src=n=="finalDisplay"?present:
                (n=="ambient"||n=="temporal"||n=="temporalVertex")?TemporalPass::code:
                (n=="horizontal"||n=="vertical"||n=="extract"||n=="grade")?FilmChain::hlsl:source;
            D3D_SHADER_MACRO defs[4]{};
            unsigned macros=0;
            if(skin)defs[macros++]={"SKIN","1"};
            if(early(n))defs[macros++]={"FUYA_EARLY","1"};
            if(indexed)defs[macros++]={"FUYA_INDEXED_MAPS","1"};
            code=cachedShader(src,entry,vs?"vs_5_0":indexed?"ps_5_1":"ps_5_0",macros?defs:nullptr);
        }
        return bytecode(code.Get());
    }
    void init(DxBridge& dx){
        if(ready)return;
        auto* d=dx.device.Get();
        D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_5_1};
        materialCommands=dx.gpuBinding&&SUCCEEDED(d->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,&sm,sizeof(sm)))&&
                         sm.HighestShaderModel>=D3D_SHADER_MODEL_5_1;
        commandStride=materialCommands?32u:20u;
        // The scene table mixes several SRV types. Give the indexed map
        // range its own contiguous array of null Texture2D descriptors.
        const UINT count=26+(materialCommands?mapCount:0);
        blanks.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,count);
        for(UINT i=0;i<count;++i){
            D3D12_SHADER_RESOURCE_VIEW_DESC s{};
            s.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            s.Format=i==8?DXGI_FORMAT_R32G32B32A32_UINT:i==24?DXGI_FORMAT_R32_UINT:DXGI_FORMAT_R32G32B32A32_FLOAT;
            s.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;s.Texture2D.MipLevels=1;
            if(i==6){s.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;s.Buffer.NumElements=1;}
            if(i==10)s.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE3D;
            if(i==25){s.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;s.Texture2DArray.ArraySize=1;}
            d->CreateShaderResourceView(nullptr,&s,blanks.at(i));
        }
        for(unsigned mode=0;mode<4;++mode){
            D3D12_DESCRIPTOR_RANGE ranges[2]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,mode==Cull?3u:26u,0,0,0},
                                             {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,3,0,0,3}};
            D3D12_ROOT_PARAMETER params[5]{};
            D3D12_DESCRIPTOR_RANGE textures{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,mapCount,0,1,0};
            params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[4].DescriptorTable={1,&textures};
            params[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[0].DescriptorTable={mode==Cull?2u:1u,ranges};
            for(UINT i=1;i<4;++i){params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[i].Descriptor={i-1,0};}
            D3D12_STATIC_SAMPLER_DESC samplers[3]{};
            for(UINT i=0;i<3;++i){
                auto& s=samplers[i];s.ShaderRegister=i;s.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
                s.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;s.MaxLOD=D3D12_FLOAT32_MAX;s.MaxAnisotropy=1;
                s.AddressU=s.AddressV=s.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                if(mode==Cull)s.Filter=D3D12_FILTER_MIN_MAG_MIP_POINT;
                else if(mode!=Screen&&i==0){
                    s.Filter=D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;s.ComparisonFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
                }else if(i==1){
                    s.Filter=mode==Aniso?D3D12_FILTER_ANISOTROPIC:D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                    s.AddressU=s.AddressV=s.AddressW=D3D12_TEXTURE_ADDRESS_MODE_WRAP;s.MaxAnisotropy=4;
                }
            }
            D3D12_ROOT_SIGNATURE_DESC r{mode==Cull?2u:mode==World&&materialCommands?5u:4u,params,mode==Cull?1u:3u,samplers,D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
            auto& root=roots[mode];
            check(D3D12SerializeRootSignature(&r,D3D_ROOT_SIGNATURE_VERSION_1,&root.bytes,nullptr),"Serialize native layout");
            check(d->CreateRootSignature(0,root.bytes->GetBufferPointer(),root.bytes->GetBufferSize(),IID_PPV_ARGS(&root.handle)),"Native layout");
        }
        for(UINT i=0;i<2;++i){
            D3D12_INDIRECT_ARGUMENT_DESC args[2]{};
            args[0].Type=D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW;
            args[0].ConstantBufferView.RootParameterIndex=2;
            args[1].Type=i?D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED:D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            D3D12_COMMAND_SIGNATURE_DESC desc{commandStride,materialCommands?2u:1u,args+(materialCommands?0:1),0};
            check(d->CreateCommandSignature(&desc,materialCommands?roots[World].handle.Get():nullptr,
                IID_PPV_ARGS(&indirect[i])),"ExecuteIndirect signature");
        }
        auto kernel=[&](const char* name){
            const D3D_SHADER_MACRO defs[]={{"FUYA_MATERIAL_COMMAND","1"},{nullptr,nullptr}};
            const auto blob=cachedShader(indirectSource,name,"cs_5_0",materialCommands?defs:nullptr);
            D3D12_COMPUTE_PIPELINE_STATE_DESC p{};p.pRootSignature=roots[Cull].handle.Get();p.CS=bytecode(blob.Get());
            return dx.cache.compute(d,p,roots[Cull].bytes.Get());
        };
        pyramid=kernel("buildHiZ");visibility=kernel("cullInstances");
        ready=true;
    }
    ID3D12PipelineState* pipeline(DxBridge& dx,const char* vs,const char* ps,Layout mode,bool skin=false,bool indexed=false,
                                  DXGI_FORMAT colorFormat=bgra){
        auto& state=programs[{vs,ps,UINT(mode)+(skin?4u:0u)+(indexed?8u:0u)+(UINT(colorFormat)<<4)}];
        if(state)return state.Get();
        // Programs::init only creates compute pipelines. Measure lazy
        // graphics shader/PSO creation too, without timing steady-state hits.
        const auto pipelineStart=std::chrono::steady_clock::now();
        const auto hits=shaderCounters.hits.load(),misses=shaderCounters.misses.load();
        constexpr auto data=DXGI_FORMAT_R32G32B32A32_FLOAT;
        constexpr auto per=D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
        const D3D12_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,24,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"MATERIAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,40,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"INST",0,data,1,0,per,1},{"INST",1,data,1,16,per,1},{"INST",2,data,1,32,per,1},
            {"INST",3,DXGI_FORMAT_R8G8B8A8_UNORM,1,48,per,1},{"INST",4,data,1,52,per,1},
            {"INST",5,DXGI_FORMAT_R32G32B32_FLOAT,1,68,per,1},
            {"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_UINT,0,48,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"BLENDWEIGHT",0,data,0,64,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}
        };


        const std::string_view vertex=vs,pixel=ps;
        const bool shadow=vertex=="shadowVS",sky=pixel=="skyPS",additive=pixel=="auraPS";
        const bool mesh=vertex=="worldVS"||vertex=="primeVS"||shadow,field=pixel=="probePS"||pixel=="volumePS";
        const bool prime=vertex=="primeVS";
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=roots[mode].handle.Get();
        p.VS=shader(vs,true,skin);
        if(*ps)p.PS=shader(ps,false,false,indexed);
        if(mesh)p.InputLayout={layout,skin?13u:11u};
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable=TRUE;
        // A positive D32 bias admits the winner in the original LESS colour
        // pass, including ties where re-shading with EQUAL would choose the
        // last coplanar material instead of the first. Far-plane LESS is kept.
        if(prime)p.RasterizerState.DepthBias=8;
        if(mesh||sky){
            p.DepthStencilState.DepthEnable=TRUE;p.DSVFormat=zFormat;
            p.DepthStencilState.DepthWriteMask=sky||additive?D3D12_DEPTH_WRITE_MASK_ZERO:D3D12_DEPTH_WRITE_MASK_ALL;
            p.DepthStencilState.DepthFunc=sky||additive?D3D12_COMPARISON_FUNC_LESS_EQUAL:D3D12_COMPARISON_FUNC_LESS;
        }
        auto& b=p.BlendState.RenderTarget[0];
        b.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        b.BlendOp=b.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        b.SrcBlend=b.SrcBlendAlpha=D3D12_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=additive?D3D12_BLEND_ONE:D3D12_BLEND_ZERO;
        b.BlendEnable=additive;
        p.SampleDesc.Count=1;p.SampleMask=UINT_MAX;
        if(!prime&&(!shadow||pixel=="fluxPS")){
            p.NumRenderTargets=1;
            p.RTVFormats[0]=shadow?DXGI_FORMAT_R8G8B8A8_UNORM:field?half4:pixel=="ambient"?DXGI_FORMAT_R16G16_FLOAT:colorFormat;
            if(pixel=="temporal"){p.NumRenderTargets=2;p.RTVFormats[1]=linearZ;}
        }
        state=dx.cache.graphics(dx.device.Get(),p,roots[mode].bytes.Get());
        dx.pacing.pipelineInitMs+=std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now()-pipelineStart).count();
        dx.pacing.shaderHits+=shaderCounters.hits.load()-hits;
        dx.pacing.shaderMisses+=shaderCounters.misses.load()-misses;
        return state.Get();
    }
};
// Imported textures may still be owned by the editor. The lease returns
// them in COMMON and registers a producer fence, never a CPU-side wait.
struct Lease {
    DxBridge& dx;
    struct Item {
        ComPtr<ID3D11Resource> owner;
        ComPtr<Resource> texture;
        MapPool::Resident* resident{};
        UINT id{};
    };
    std::unordered_map<ID3D11ShaderResourceView*,Item> all;
    UINT64 retireAt{};
    bool submitted{};
    HRESULT release() noexcept {
        // Failures are local to one lease. Return the others and retry a
        // rejected lease with the same dependency, never an unsignalled zero.
        if(submitted&&!retireAt)return DXGI_ERROR_DEVICE_REMOVED;
        HRESULT failure=S_OK;
        for(auto& [_,entry]:all)if(entry.texture){
            if(entry.resident){
                if(retireAt)entry.resident->lastRead=retireAt;
                entry.texture.Reset();
                continue;
            }
            auto* fence=dx.fence.Get();
            auto value=retireAt;
            auto result=dx.sharing->ReturnUnderlyingResource(entry.owner.Get(),value?1u:0u,&value,&fence);
            if(FAILED(result))failure=result;
            else entry.texture.Reset();
        }
        return failure;
    }
    ~Lease(){release();}
};
struct Recorder {
    DxBridge& dx;
    Programs& programs;
    View& target;
    DxBridge::Slot& slot;
    List* cmd{};
    Lease lease;
    ID3D12Device* d;
    UINT stride{};
    D3D12_GPU_VIRTUAL_ADDRESS camera{},material{},empty{};
    UINT draws{},triangles{},shadowDraws{},textured{},merged{},mergedShadow{};
    ID3D12PipelineState* last{};
    Programs::Layout root{Programs::Cull};
    UINT boundTable{},boundMaps{};
    D3D12_GPU_VIRTUAL_ADDRESS boundCamera{},boundMaterial{};
    bool mapsValid{};
    D3D12_CPU_DESCRIPTOR_HANDLE cpuBase{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuBase{};
    D3D12_GPU_VIRTUAL_ADDRESS uploadBase{};
    Recorder(DxBridge& bridge,Programs& p,View& v):
        dx(bridge),programs(p),target(v),slot(*dx.slot),lease{bridge,{}},d(dx.device.Get()){
        stride=d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        slot.resources(d);
        cpuBase=slot.tables->GetCPUDescriptorHandleForHeapStart();
        gpuBase=slot.tables->GetGPUDescriptorHandleForHeapStart();
        uploadBase=slot.upload->GetGPUVirtualAddress();
        begin(0);
        Surface clear{};empty=material=constant(clear);
    }
    void begin(UINT i){
        cmd=slot.record(d,i);
        cmd->SetDescriptorHeaps(1,slot.tables.GetAddressOf());
        if(i!=1)cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        last=nullptr;root=Programs::Cull;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT i)const{return {cpuBase.ptr+SIZE_T(i)*stride};}
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT i)const{return {gpuBase.ptr+UINT64(i)*stride};}
    UINT reserve(UINT count){
        UINT start=slot.descriptors;
        if(count>slot.entries-start)throw GraphicsError("Scene descriptor budget",E_OUTOFMEMORY);
        slot.descriptors+=count;return start;
    }
    static constexpr auto type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    // Descriptor copies must originate in a non shader-visible heap.
    Heap scratch;
    UINT table(){
        const UINT base=reserve(26);
        d->CopyDescriptorsSimple(26,cpu(base),programs.blanks.at(0),type);
        return base;
    }
    template<typename T>D3D12_GPU_VIRTUAL_ADDRESS constant(const T& value){
        return uploadBase+slot.write(&value,sizeof(value));
    }
    std::unordered_map<ID3D11ShaderResourceView*,MapPool::Binding*> sources;
    void materialSources(MapPool& pool,UploadBatch& uploads){
        if(!dx.persistent)return;
        for(auto& [_,t]:pool.textures)if(t.seen==pool.serial){
            if(t.view&&!t.virtualMap)sources.emplace(t.view.Get(),&t);
            else if(!t.staging.empty()){
                uploads.image(t);
                buildMips(t);
            }else if(t.resident){
                slot.retained.emplace_back(t.resident->texture);
                ++dx.pacing.textureReuse;
            }
        }
    }
    void buildMips(MapPool::Texture& t){
        auto* image=t.resident->texture.Get();
        const UINT count=image->GetDesc().MipLevels;
        if(count<=1||(t.cutoff>0&&t.cutoff<=1))return;
        // A single-mip SRV prevents read/write aliasing. Hardware sRGB
        // decode and encode keep filtering in linear light.
        Heap targets;
        targets.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,count-1);
        slot.retained.emplace_back(targets.heap);
        UINT base=reserve(count-1+25);
        d->CopyDescriptorsSimple(25,cpu(base+count-1),programs.blanks.at(1),type);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition.pResource=image;
        auto transition=[&](UINT i,State from,State to){
            barrier.Transition.Subresource=i;
            barrier.Transition.StateBefore=from;barrier.Transition.StateAfter=to;
            cmd->ResourceBarrier(1,&barrier);
        };
        transition(0,common,read);
        for(UINT i=1;i<count;++i){
            // The screen root exposes 26 SRVs. Grow the table backwards so
            // unused slots contain only null views or earlier read-only
            // levels, never the mip currently bound as an RTV.
            const auto src=base+count-1-i;
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=t.format;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Texture2D.MipLevels=1;srv.Texture2D.MostDetailedMip=i-1;
            d->CreateShaderResourceView(image,&srv,cpu(src));
            D3D12_RENDER_TARGET_VIEW_DESC out{};
            out.Format=t.format;out.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
            out.Texture2D.MipSlice=i;
            auto rtv=targets.at(i-1);
            d->CreateRenderTargetView(image,&out,rtv);
            transition(i,common,rt);
            cmd->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
            viewport(std::max(t.width>>i,1u),std::max(t.height>>i,1u));
            program("temporalVertex","finalDisplay",Programs::Screen,src,false,false,t.format);
            cmd->DrawInstanced(3,1,0,0);
            transition(i,rt,read);
            ++dx.pacing.mipDraws;
        }
        cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
        transition(D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,read,common);
    }
    void texture(UINT dst,MapPool::Texture* map){
        if(!map)return;
        if(map->view)return texture(dst,map->view.Get());
        if(!map->resident)throw GraphicsError("Unprepared native texture",E_FAIL);
        d->CopyDescriptorsSimple(1,cpu(dst),map->resident->table->GetCPUDescriptorHandleForHeapStart(),type);
    }
    void texture(UINT dst,ID3D11ShaderResourceView* view){
        if(!view)return;
        auto [it,created]=lease.all.try_emplace(view);
        auto& item=it->second;
        if(created){
            if(auto found=sources.find(view);found!=sources.end()){
                auto& t=*found->second;
                if(!t.resident){
                    auto state=std::make_unique<MapPool::Resident>();
                    state->checkout(dx,view);
                    t.resident=std::move(state);
                    ++dx.pacing.textureImports;
                }else ++dx.pacing.textureReuse;
                item.resident=t.resident.get();
                item.texture=t.resident->texture;
                // Implicit COMMON -> shader read on the direct queue. Read-only
                // promotions decay on completion of ExecuteCommandLists.
                slot.retained.emplace_back(item.texture);
            }else{
                if(!scratch.heap){
                    if(!slot.scratch){scratch.init(d,type,1024);slot.scratch=scratch.heap;}
                    else {scratch.heap=slot.scratch;scratch.step=stride;}
                }
                if(lease.all.size()>1024)throw GraphicsError("Scene view budget",E_OUTOFMEMORY);
                ++dx.pacing.temporaryTextures;
                item.id=UINT(lease.all.size()-1);
                view->GetResource(&item.owner);
                check(dx.sharing->UnwrapUnderlyingResource(item.owner.Get(),dx.queue.Get(),IID_PPV_ARGS(&item.texture)),"Import scene texture");
                barrier(cmd,item.texture.Get(),common,read);
                MapPool::descriptor(d,view,item.texture.Get(),scratch.at(item.id));
                slot.retained.emplace_back(item.texture);
            }
        }
        auto descriptor=item.resident?item.resident->table->GetCPUDescriptorHandleForHeapStart():scratch.at(item.id);
        d->CopyDescriptorsSimple(1,cpu(dst),descriptor,type);
    }
    void field(UploadBatch& transfers,UINT image,DXGI_FORMAT format,UINT side,const void* data,UINT rowBytes){
        auto* texture=transfers.field(cmd,image-Contacts,format,side,data,rowBytes);
        d->CreateShaderResourceView(texture,nullptr,target.views.at(image));
    }
    void view(UINT dst,UINT src){
        if(src==Contacts||src==LightBins||target.textures[src])
            d->CopyDescriptorsSimple(1,cpu(dst),target.views.at(src),type);
    }
    void viewport(UINT w,UINT h,float minDepth=0.f){
        D3D12_VIEWPORT vp{0,0,float(w),float(h),minDepth,1};D3D12_RECT sc{0,0,LONG(w),LONG(h)};
        cmd->RSSetViewports(1,&vp);cmd->RSSetScissorRects(1,&sc);
    }
    void drawSky(){
        // No rate change for silhouettes, cutouts, post processing or UI.
        const UINT mode=SkyRate::mode(dx.rateTier,dx.rateMode,dx.load.saturated);
        ComPtr<ID3D12GraphicsCommandList5> rate;
        if(mode&&SUCCEEDED(cmd->QueryInterface(IID_PPV_ARGS(&rate)))){
            if(mode==2&&dx.rateTile){
                if(!target.rates){
                    auto s=target.size;
                    const UINT t=dx.rateTile,w=(s.w+t-1)/t,h=(s.h+t-1)/t;
                    D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
                    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                    desc.Width=w;desc.Height=h;desc.DepthOrArraySize=desc.MipLevels=1;
                    desc.Format=DXGI_FORMAT_R8_UINT;desc.SampleDesc.Count=1;
                    check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&target.rates)),"Sky rate image");
                    const UINT pitch=(w+255u)&~255u;
                    std::vector<BYTE> pixels(size_t(pitch)*h,BYTE(D3D12_SHADING_RATE_1X1));
                    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x)
                        if(SkyRate::coarse(x,y,t,s.w,s.h))pixels[y*pitch+x]=BYTE(D3D12_SHADING_RATE_2X2);
                    D3D12_TEXTURE_COPY_LOCATION dst{},src{};
                    dst.pResource=target.rates.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    src.pResource=slot.upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    src.PlacedFootprint={slot.write(pixels.data(),pixels.size(),512),{desc.Format,w,h,1,pitch}};
                    cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
                    barrier(cmd,target.rates.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE);
                }
                D3D12_SHADING_RATE_COMBINER combine[]={D3D12_SHADING_RATE_COMBINER_PASSTHROUGH,
                                                       D3D12_SHADING_RATE_COMBINER_OVERRIDE};
                rate->RSSetShadingRateImage(target.rates.Get());
                rate->RSSetShadingRate(D3D12_SHADING_RATE_1X1,combine);
            }else rate->RSSetShadingRate(D3D12_SHADING_RATE_2X2,nullptr);
            ++dx.pacing.vrsDraws;
        }
        cmd->DrawInstanced(3,1,0,0);++triangles;++draws;
        if(rate){
            if(mode==2)rate->RSSetShadingRateImage(nullptr);
            rate->RSSetShadingRate(D3D12_SHADING_RATE_1X1,nullptr);
        }
    }
    struct MaterialPacket {
        IndirectQueue::Packet cull;
        struct Entry {UINT lo,hi,pad[2];} address[IndirectQueue::maxDraws];
    } bindings{};
    static_assert(offsetof(MaterialPacket,address)==sizeof(IndirectQueue::Packet));
    UINT materialBase{};
    bool indexedMaps{};
    void program(const char* vs,const char* ps,Programs::Layout mode,UINT descriptors,bool skin=false,bool indirect=false,
                 DXGI_FORMAT colorFormat=bgra){
        // A new command list or root layout invalidates every binding.
        // A PSO change alone does not invalidate root parameters.
        const bool changed=root!=mode;
        if(changed){
            cmd->SetGraphicsRootSignature(programs.roots[mode].handle.Get());
            root=mode;cmd->SetGraphicsRootConstantBufferView(3,empty);
            mapsValid=false;
        }
        const bool indexed=indirect&&indexedMaps;
        auto* pipeline=programs.pipeline(dx,vs,ps,mode,skin,indexed,colorFormat);
        if(last!=pipeline){cmd->SetPipelineState(pipeline);last=pipeline;}
        if(changed||boundTable!=descriptors){
            cmd->SetGraphicsRootDescriptorTable(0,gpu(descriptors));
            boundTable=descriptors;
        }
        if(changed||boundCamera!=camera){
            cmd->SetGraphicsRootConstantBufferView(1,camera);
            boundCamera=camera;
        }
        if(indexed&&(!mapsValid||boundMaps!=materialBase)){
            cmd->SetGraphicsRootDescriptorTable(4,gpu(materialBase));
            mapsValid=true;boundMaps=materialBase;
        }
        // ExecuteIndirect resets the CBV written by the material signature
        // to null. A subsequent direct draw must rebind even the same CBV.
        if(indirect&&programs.materialCommands)boundMaterial=0;
        else if(changed||boundMaterial!=material){
            cmd->SetGraphicsRootConstantBufferView(2,material);
            boundMaterial=material;
        }
    }
    void visible(IndirectQueue& indirect,IndirectQueue::Packet& packet,HiZPlan hz,UINT instanceAt,UINT size){
        const UINT n=indirect.candidates;
        auto& v=target;
        if(!v.args)v.args=DxBridge::buffer(d,indirect.maxDraws*programs.commandStride,false,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if(v.capacity<n){
            if(v.compact)slot.retained.emplace_back(v.compact);
            v.capacity=std::max(n+n/2,256u);
            v.compact=DxBridge::buffer(d,v.capacity*sizeof(Instance),false,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        packet.hizRows=hz.rows;indirect.hiZTexels=hz.texels();
        const UINT base=reserve(6);
        view(base,Z);
        D3D12_SHADER_RESOURCE_VIEW_DESC r{};r.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        r.Format=DXGI_FORMAT_R32_TYPELESS;r.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
        r.Buffer.FirstElement=instanceAt/4;r.Buffer.NumElements=size*UINT(sizeof(Instance)/4);
        r.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW;
        d->CreateShaderResourceView(slot.upload.Get(),&r,cpu(base+1));
        auto write=[&](UINT offset,Resource* res){
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_TYPELESS;
            u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=UINT(res->GetDesc().Width/4);
            u.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
            d->CreateUnorderedAccessView(res,nullptr,&u,cpu(base+offset));
        };
        write(3,v.compact.Get());write(4,v.args.Get());
        if(hz.rows){
            view(base+2,HiZ);viewAtlas(base+5);
        }else{
            d->CopyDescriptorsSimple(1,cpu(base+2),programs.blanks.at(0),type);
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=linearZ;u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
            d->CreateUnorderedAccessView(nullptr,nullptr,&u,cpu(base+5));
        }
        cmd->SetComputeRootSignature(programs.roots[Programs::Cull].handle.Get());
        bindings.cull=packet;
        cmd->SetComputeRootConstantBufferView(1,programs.materialCommands?constant(bindings):constant(packet));
        cmd->SetComputeRootDescriptorTable(0,gpu(base));
        if(hz.rows){
            v.to(cmd,HiZ,uav);
            cmd->SetPipelineState(programs.pyramid.Get());
            cmd->Dispatch((packet.width+31)/32,(packet.height+31)/32,1);
            v.to(cmd,HiZ,csRead);
        }
        barrier(cmd,v.compact.Get(),common,uav);barrier(cmd,v.args.Get(),common,uav);
        cmd->SetPipelineState(programs.visibility.Get());
        cmd->Dispatch(indirect.used,1,1);
        barrier(cmd,v.compact.Get(),uav,common);barrier(cmd,v.args.Get(),uav,common);
        if(hz.rows)v.to(cmd,HiZ,common);
        last=nullptr;
    }
    void viewAtlas(UINT dst){d->CopyDescriptorsSimple(1,cpu(dst),target.views.at(Count),type);}
    void effects(TemporalHistory& history,const studio::PostFX& fx,float focus){
        const auto& s=target.size;
        auto screen=[&](const char* ps,UINT out,UINT w,UINT h,std::initializer_list<UINT> inputs,bool z=false){
            const bool swap=out==Count;
            // All these transitions precede the same fullscreen draw. Keep
            // their order while handing the driver one contiguous packet.
            D3D12_RESOURCE_BARRIER batch[8]{};
            UINT used=0;
            auto transition=[&](Resource* image,State prior,State next){
                if(prior==next)return;
                if(used==std::size(batch)){
                    cmd->ResourceBarrier(used,batch);
                    used=0;
                }
                batch[used++].Transition={image,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,prior,next};
            };
            auto move=[&](UINT index,State next){
                transition(target.textures[index].Get(),target.states[index],next);
                target.states[index]=next;
            };
            UINT tableBase=table(),idx=0;
            for(auto i:inputs){
                if(i!=Count){move(i,read);view(tableBase+idx,i);}
                ++idx;
            }
            if(swap)transition(dx.active->target12.Get(),common,rt);
            else move(out,rt);
            D3D12_CPU_DESCRIPTOR_HANDLE color[]{swap?dx.active->rtv:target.targets.at(out),target.targets.at(Depth0+history.next)};
            if(z)move(Depth0+history.next,rt);
            if(used)cmd->ResourceBarrier(used,batch);
            cmd->OMSetRenderTargets(z?2:1,color,FALSE,nullptr);
            viewport(w,h);program("temporalVertex",ps,Programs::Screen,tableBase);
            cmd->DrawInstanced(3,1,0,0);++draws;++triangles;
            if(swap)barrier(cmd,dx.active->target12.Get(),rt,common);
        };
        camera=constant(history.params);
        if(s.ao)screen("ambient",AO,s.w/2,s.h/2,{Count,Z});
        UINT index=history.next,now=Past0+index;
        screen("temporal",now,s.fw,s.fh,{Color,Z,Past0+1-index,Depth0+1-index,s.ao?AO:Count},true);
        const bool lens=focus>0&&focus<4;
        const float settings[]={1.f/s.fw,1.f/s.fh,std::exp2(.5f*fx.exposure),fx.contrast,fx.saturation,
            fx.bloom,fx.vignette,fx.antialias,focus,lens?.0105f*s.fh*std::clamp((4-focus)*.5f,0.f,1.f):0.f,0,0};
        camera=constant(settings);
        if(s.glow){
            screen("extract",Light,s.fw/4,s.fh/4,{now});
            screen("horizontal",Temp,s.fw/4,s.fh/4,{Light});
            screen("vertical",Light,s.fw/4,s.fh/4,{Temp});
        }
        // Grade directly into a same-size swap image. A scaled window
        // instead samples the exact same graded result as the 2D path.
        const bool exact=dx.directOutput&&s.fw==dx.width&&s.fh==dx.height;
        screen("grade",exact?Count:Final,s.fw,s.fh,{now,s.glow?Light:Count,lens?Depth0+index:Count});
        if(!dx.directOutput)target.to(cmd,Final,read);
        else if(!exact){
            screen("finalDisplay",Count,dx.width,dx.height,{Final});
            target.to(cmd,Final,common);
        }
    }
};
} // namespace native

class Renderer {
    DrawList list_;
    ClusterCache clusters_;
    ComPtr<ID3D11PixelShader> demandPS_;
    TerrainGPU terrain_;
    CloudField clouds_;
    FilmChain film_;
    TemporalPass temporal_;
    std::array<Target,2> targets_{};
    std::vector<Mesh*> solidQueue_,maskQueue_;
    std::vector<unsigned> compactIndices_;
    ComPtr<ID3D11DeviceContext> sceneContext_,effectsContext_;
    ComPtr<ID3D11VertexShader> worldVS_,depthVS_,skyVS_,skinVS_,skinDepthVS_,lakeVS_;
    ComPtr<ID3D11PixelShader> modelSolidPS_,modelMaskPS_,terrainSinglePS_,propSolidPS_,propMaskPS_;
    ComPtr<ID3D11PixelShader> worldPS_,skyPS_,auraPS_,cutoutPS_,landscapePS_,solidPS_,waterPS_,graphPS_,livingWaterPS_;
    ComPtr<ID3D11ShaderResourceView> noiseField_;
    static constexpr UINT noiseExtent=512;
    static std::vector<BYTE> noiseLattice(){
        // A periodic scalar lattice shared by weathering, moving clouds,
        // foliage and the sky. Centre the non-repeating domain on the origin.
        constexpr int n=noiseExtent;
        std::vector<BYTE> lattice(n*n);
        auto frac=[](float value){return value-std::floor(value);};
        for(int v=-n/2;v<n/2;++v)for(int u=-n/2;u<n/2;++u){
            float x=frac(u*.1031f),y=frac(v*.103f),z=frac(u*.0973f);
            float add=x*(y+33.33f)+y*(z+33.33f)+z*(x+33.33f);
            float value=frac((x+add+y+add)*(z+add));
            lattice[((v+n)%n)*n+(u+n)%n]=BYTE(value*255+.5f);
        }
        return lattice;
    }
    void prepareNoise(ID3D11Device* d){
        if(noiseField_)return;
        constexpr int n=noiseExtent;
        const auto lattice=noiseLattice();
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
    }
    ComPtr<ID3D11InputLayout> layout_,skinLayout_,pageLayout_;
    ComPtr<ID3D11VertexShader> pageVS_,pageShadowVS_,pageWaterVS_;
    ComPtr<ID3D11Buffer> constants_,bones_,surface_,liveBuffer_;
    ComPtr<ID3D11ShaderResourceView> palette_;
    ComPtr<ID3D11SamplerState> tile_,trilinear_;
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
    std::shared_ptr<native::Programs> pipelines_;
    std::shared_ptr<native::View> view_;
    std::shared_ptr<native::TransferQueue> transfers_;
    struct CachedView {
        std::shared_ptr<native::View> item;
        UINT64 bytes,stamp;
    };
    std::vector<CachedView> cachedViews_;
    UINT64 viewFrame_{};
    void useView(DxBridge& dx,const native::View::Size& size){
        // Outstanding slots also own their views until their fence completes.
        // Never wait for a cache hit and never reuse prior temporal history.
        ++viewFrame_;
        std::erase_if(cachedViews_,[&](const CachedView& v){return viewFrame_-v.stamp>600;});
        if(!view_||!view_->size.same(size)){
            std::shared_ptr<native::View> next;
            for(auto it=cachedViews_.begin();it!=cachedViews_.end();++it){
                if(it->item.use_count()!=1||!it->item->size.same(size))continue;
                next=std::move(it->item);
                cachedViews_.erase(it);
                ++dx.pacing.poolHits;
                break;
            }
            if(view_){
                const auto bytes=view_->bytes(dx.device.Get());
                constexpr UINT64 limit=96ull*1024*1024;
                if(bytes<=limit){
                    while(!cachedViews_.empty()&&(cachedViews_.size()>=2||cachedViews_.back().bytes>limit-bytes))
                        cachedViews_.erase(cachedViews_.begin());
                    cachedViews_.push_back({view_,bytes,viewFrame_});
                }
                view_.reset();
            }
            if(!next){
                next=std::make_shared<native::View>();
                next->init(dx,size);
            }
            view_=std::move(next);
            nativeLast_=false;
        }
        for(auto& v:cachedViews_)dx.pacing.poolBytes+=v.bytes;
    }
    bool nativeLast_{};
    // One pass owns the imported texture leases and D2D output until end().
    // Other views and unsupported scene features use the existing graph.
    ID2D1Bitmap1* nativeView(DxBridge& dx,ID2D1DeviceContext* painter,GpuQueries& timer,
                            Target& image,const RenderPlan& plan,Camera camera,
                            const studio::Space& space,const studio::PostFX& grade,float focus,
                            bool canCull,bool atmosphere){
        using namespace native;
        if(!pipelines_)pipelines_=std::make_shared<Programs>();
        auto& p=*pipelines_;
        if(!p.ready){
            const auto start=std::chrono::steady_clock::now();
            const auto hits=shaderCounters.hits.load(),misses=shaderCounters.misses.load();
            p.init(dx);
            dx.pacing.pipelineInitMs+=std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count();
            dx.pacing.shaderHits+=shaderCounters.hits.load()-hits;
            dx.pacing.shaderMisses+=shaderCounters.misses.load()-misses;
        }
        auto& slot=*dx.slot;
        dx.load.update(timer.results());
        dx.pacing.sharedGpu=dx.load.competition.shared;
        dx.pacing.externalGpuPct=dx.load.competition.foreignPct;
        slot.owners.emplace_back(pipelines_);
        auto& history=image.history;
        auto& cache=image.instances;
        auto& indirect=image.indirect;
        IndirectQueue::Packet packet{};
        indirect.candidates=indirect.draws=indirect.used=indirect.hiZTexels=0;
        UINT n=canCull?indirect.makePacket(packet,plan.width,plan.height,camera,cache,maskQueue_):0;
        const auto hz=HiZPlan::choose(plan.width,plan.height,n);
        const UINT tileEdge=UINT(std::round(1.f/camera.scene.z));
        const bool fog=camera.fogGrid.z>0;
        // Allocate a potential hierarchy once per resolution. Camera movement
        // across its profitability threshold must not recreate the view.
        View::Size size{plan.width,plan.height,plan.outputWidth,plan.outputHeight,tileEdge,
            fog?UINT(camera.fogGrid.x):0u,fog?UINT(camera.fogGrid.y)*12:0u,camera.transport.x>0,
            grade.bloom>0,history.params.intensity>0,HiZPlan::choose(plan.width,plan.height,UINT_MAX)};
        useView(dx,size);
        if(!dx.directOutput)view_->forOverlay(dx,painter);
        if(!nativeLast_){history.params.settings.z=history.params.stationary=0;history.next=0;}
        slot.owners.emplace_back(view_);
        auto& v=*view_;
        if(!transfers_)transfers_=std::make_shared<TransferQueue>();
        slot.owners.emplace_back(transfers_);
        UploadBatch transfers(dx,*transfers_);
        auto prepare=[&](Mesh* m){
            if(!m->native||!m->geometry)throw GraphicsError("Non-static mesh",E_NOTIMPL);
            transfers.mesh(*m->native,m->geometry.Get(),m->indexBuffer.Get());
        };
        for(auto* m:list_.batches){
            if(m->casters[0]&&m!=&list_.primitives[aura])prepare(m->coarse?m->coarse:m);
            if(!m->colors.empty()||!m->batch.empty())prepare(m->eyeProxy?m->eyeProxy:m);
        }
        image.instances.onNative();
        // Only editor-originated assets need a compatibility handoff.
        if(dx.uploads||!dx.persistent)dx.flush();
        Recorder r(dx,p,v);
        transfers.constantImage(0,DXGI_FORMAT_R8_UNORM,noiseExtent,1,noiseExtent,noiseLattice);
        if(atmosphere)transfers.constantImage(1,DXGI_FORMAT_R8G8_UNORM,CloudField::extent,
            CloudField::extent,CloudField::extent*2,CloudField::density);
        const bool tracing=timer.current().status==GpuStatus::Pending&&
            timer.native.start(dx.device.Get(),dx.queue.Get(),timer.current().frame);
        auto mark=[&](UINT i){if(tracing)timer.native.mark(r.cmd,i);};
        mark(0);
        std::vector<UINT> offsets(cache.pages.size());
        for(UINT i=0;i<offsets.size();++i){
            const auto& page=cache.pages[i];
            if(page.used)offsets[i]=slot.write(page.records.data(),page.used*sizeof(Instance));
        }
        const UINT pose=list_.stream.empty()?0u:slot.write(list_.stream.data(),list_.stream.size()*sizeof(studio::GltfBone));
        const auto upload=r.uploadBase;
        const bool hasLights=camera.scene.x>=4&&camera.scene.y>=.5f;
        if(space.terrain.valid())r.field(transfers,Contacts,DXGI_FORMAT_R8_UNORM,contactSide,footprints_.data(),contactSide);
        if(hasLights)r.field(transfers,LightBins,DXGI_FORMAT_R32G32B32A32_UINT,gridSide,lights_.data(),gridSide*sizeof(Cell));
        if(camera.splits.w>0)camera.shadowVP=camera.atlasVP[0];
        r.camera=r.constant(camera);
        r.materialSources(list_.images,transfers);
        // Coalesce already decoded geometry with the first bulk transfer.
        // Warm full-detail meshes before optional LODs. No asset reads,
        // editor imports, new queue dependencies or mid-play warmup.
        if(slot.frame==1&&dx.directOutput&&dx.memoryAdapter&&transfers.list&&
           dx.pacing.copyBytes>=FramePacing::bulkBytes){
            DXGI_QUERY_VIDEO_MEMORY_INFO local{};
            if(SUCCEEDED(dx.memoryAdapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local))){
                auto remaining=dx.pacing.warmBytes(local.Budget,local.CurrentUsage);
                unsigned slots=64;
                auto warm=[&](Mesh& mesh){
                    auto& shape=mesh.native;
                    if(!remaining||!slots||!shape||shape->resource||shape->source.empty()||
                       mesh.geometry.storage!=shape)return;
                    const auto bytes=shape->source.size();
                    if(bytes>remaining)return;
                    try{
                        prepare(&mesh);
                        remaining-=bytes;
                        --slots;
                    }catch(const GraphicsError& failure){
                        if(failure.code!=E_OUTOFMEMORY)throw;
                        remaining=0;
                    }
                };
                for(auto& [_,model]:list_.models)if(model.used)warm(model.mesh);
                for(auto& [_,model]:list_.models)if(model.used)
                    for(auto& proxy:model.levels)warm(proxy.mesh);
            }
        }
        auto surface=[](const Section& sec){
            auto value=sec.surface;
            if(sec.maps[2]&&sec.maps[2]==sec.maps[3])value.flags|=32u;
            value.flags|=128u;
            return value;
        };
        // Immutable for this frame slot. Compute emits a CBV address alongside
        // every indirect draw. Oversized tables retain individual texture binds.
        if(n&&p.materialCommands){
            const auto& tail=packet.batches[indirect.used-1];
            r.indexedMaps=tail.firstDraw+tail.drawCount<=Programs::mapCount/5;
            if(r.indexedMaps){
                r.materialBase=r.reserve(Programs::mapCount);
                r.d->CopyDescriptorsSimple(Programs::mapCount,r.cpu(r.materialBase),p.blanks.at(26),Recorder::type);
            }
            const Section fallback{};
            for(UINT k=0;k<indirect.used;++k){
                const auto& parts=indirect.runs[k].mesh->sections;
                for(UINT j=0;j<packet.batches[k].drawCount;++j){
                    const UINT id=indirect.runs[k].first+j;
                    const auto& sec=parts.empty()?fallback:parts[j];
                    auto mat=surface(sec);
                    if(r.indexedMaps){
                        mat.reserved=id*5;
                        for(UINT t=0;t<5;++t)r.texture(r.materialBase+mat.reserved+t,sec.maps[t]);
                    }
                    const auto ptr=r.constant(mat);
                    r.bindings.address[id]={UINT(ptr),UINT(ptr>>32),{}};
                }
            }
        }
        bool lighting=false;
        using Maps=decltype(Section::maps);
        struct Table {Maps maps;bool shadow,skin,lit;UINT base;};
        std::vector<Table> tables;
        tables.reserve(32);
        // Consecutive sections often differ only in texture handles. Keep
        // constants immutable for the list lifetime and reuse identical bytes.
        Surface previousSurface{};
        D3D12_GPU_VIRTUAL_ADDRESS previousAddress{};
        auto descriptors=[&](const Section* section,bool shadow,bool skin,bool gpuDraw=false){
            if(section){
                if(!gpuDraw||!p.materialCommands){
                    auto value=surface(*section);
                    if(!previousAddress||std::memcmp(&previousSurface,&value,sizeof(value))!=0){
                        previousAddress=r.constant(value);
                        previousSurface=value;
                    }
                    r.material=previousAddress;
                }
                if(!shadow&&section->surface.flags)++r.textured;
            }else r.material=r.empty;
            const auto maps=section&&!(gpuDraw&&r.indexedMaps)?section->maps:Maps{};
            for(const auto& t:tables)if(t.shadow==shadow&&t.skin==skin&&t.lit==lighting&&t.maps==maps){
                ++dx.pacing.tableReuse;
                return t.base;
            }
            const UINT base=r.table();
            tables.push_back({maps,shadow,skin,lighting,base});
            ++dx.pacing.materialTables;
            if(skin){
                D3D12_SHADER_RESOURCE_VIEW_DESC b{};b.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                b.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;b.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                b.Buffer.FirstElement=pose/16;b.Buffer.NumElements=UINT(list_.stream.size())*8;
                r.d->CreateShaderResourceView(slot.upload.Get(),&b,r.cpu(base+6));
            }
            for(UINT k=0;k<5;++k)r.texture(base+k+1,maps[k]);
            if(!shadow){
                r.view(base,Sun);
                if(space.terrain.valid())r.view(base+7,Contacts);
                if(hasLights)r.view(base+8,LightBins);
                r.d->CopyDescriptorsSimple(atmosphere?2u:1u,r.cpu(base+9),
                    transfers_->staticViews.at(0),Recorder::type);
                if(size.flux){
                    r.view(base+14,Flux);
                    if(lighting)r.view(base+15,Probes);
                }
                if(lighting&&fog)r.view(base+16,Fog);
            }
            return base;
        };
        const auto* glow=&list_.primitives[aura];
        auto draw=[&](Mesh* batch,bool shadow,bool late=false,bool prime=false){
            const UINT amount=shadow?batch->casters[0]:UINT(batch->colors.size()+batch->batch.size());
            if(!amount)return;
            UINT first=batch->start+(shadow?batch->skip[0]:UINT(batch->shadows.size()));
            Mesh* m=shadow&&batch->coarse?batch->coarse:(!shadow&&batch->eyeProxy?batch->eyeProxy:batch);
            auto* asset=m->native.get();
            if(!asset||!asset->resource)throw GraphicsError("No immutable geometry",E_NOTIMPL);
            slot.owners.emplace_back(m->native);
            auto vb=asset->resource->GetGPUVirtualAddress();
            UINT indirectBase=UINT_MAX;
            if(late)for(UINT k=0;k<indirect.used;++k)if(indirect.runs[k].mesh==m)indirectBase=indirect.runs[k].first;
            const bool gpuDraw=indirectBase!=UINT_MAX;
            const auto page=batch->page;
            D3D12_VERTEX_BUFFER_VIEW buffers[]={{vb,asset->vertices,m->skin?80u:48u},
               {gpuDraw?v.compact->GetGPUVirtualAddress():upload+offsets[page],
                (gpuDraw?v.capacity:cache.pages[page].used)*UINT(sizeof(Instance)),UINT(sizeof(Instance))}};
            r.cmd->IASetVertexBuffers(0,2,buffers);
            if(asset->indices){
                D3D12_INDEX_BUFFER_VIEW indices{vb+asset->indexStart,asset->indices,m->indexFormat};
                r.cmd->IASetIndexBuffer(&indices);
            }
            const bool ground=m==&list_.ground;
            auto emit=[&](const Section& sec,UINT part){
                if(prime){
                    // No pixel work, material tables or logical draw counters.
                    const UINT count=sec.count?sec.count:m->vertices;
                    if(asset->indices)r.cmd->DrawIndexedInstanced(count,amount,sec.first,0,first);
                    else r.cmd->DrawInstanced(count,amount,sec.first,first);
                    ++dx.pacing.prepassDraws;
                    dx.pacing.prepassTriangles+=(count/3)*amount;
                    return;
                }
                bool mask=(sec.surface.flags&1)&&sec.surface.alphaCutoff>0;
                const char* pixel=shadow?(size.flux?"fluxPS":mask?"cutoutPS":""):
                    ground?"terrainSinglePS":batch->onlyImported?
                    (m->plain?(mask?"propMaskPS":"propSolidPS"):(mask?"modelMaskPS":"modelSolidPS")):
                    mask?"worldPS":m==glow?"auraPS":"solidPS";
                // shadowVS deforms positions using only instance data and
                // bones. Only flux and cutout pixel shaders need the maps.
                const bool maps=RenderLoad::needsMaps(shadow,mask,size.flux);
                const UINT table=descriptors(maps?&sec:nullptr,shadow,m->skin,gpuDraw);
                r.program(shadow?"shadowVS":"worldVS",pixel,
                    ground&&!shadow&&plan.taa?Programs::Aniso:Programs::World,table,m->skin,gpuDraw);
                auto count=sec.count?sec.count:m->vertices;
                if(ground){
                    auto& spans=image.terrainBatches[shadow?0:3].spans;spans.clear();
                    const auto& frustum=shadow?list_.lightFrustum:list_.eyeFrustum;
                    for(auto& block:list_.blocks)if(frustum.sees(block.bounds))
                        appendIndexRun(spans,block.choose(camera.eyeTime,space.frontier.enabled&&!shadow));
                    if(spans.empty())return;
                    UINT start=0;
                    count=streamIndices(list_.retainedIndices,spans,[&](UINT bytes){
                        start=slot.reserveUpload(bytes,256);
                        return slot.cpu+start;
                    });
                    D3D12_INDEX_BUFFER_VIEW indices{upload+start,count*4,DXGI_FORMAT_R32_UINT};
                    r.cmd->IASetIndexBuffer(&indices);r.cmd->DrawIndexedInstanced(count,1,0,0,first);
                    r.merged+=UINT(spans.size()-1);
                    if(shadow)r.mergedShadow+=UINT(spans.size()-1);
                }else if(gpuDraw){
                    r.cmd->ExecuteIndirect(p.indirect[asset->indices?1:0].Get(),1,v.args.Get(),
                                           (indirectBase+part)*p.commandStride,nullptr,0);
                    if(p.materialCommands)++dx.pacing.gpuMaterials;
                    ++indirect.draws;
                }else if(asset->indices)r.cmd->DrawIndexedInstanced(count,amount,sec.first,0,first);
                else r.cmd->DrawInstanced(count,amount,sec.first,first);
                if(Programs::early(pixel))++dx.pacing.earlyDraws;
                r.triangles+=count/3*(ground?1:amount);++r.draws;
            };
            if(m->sections.empty())emit({},0);
            else for(UINT k=0;k<m->sections.size();++k)emit(m->sections[k],k);
        };
        auto depth=[&](UINT index){
            v.to(r.cmd,index,depthWrite);
            const auto handle=v.depths.at(index);
            r.cmd->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
            return handle;
        };
        auto paint=[&](UINT i){
            v.to(r.cmd,i,rt);
            return v.targets.at(i);
        };
        mark(1);
        auto sun=depth(Sun);
        auto flux=size.flux?paint(Flux):D3D12_CPU_DESCRIPTOR_HANDLE{};
        r.viewport(tileEdge,tileEdge);
        r.cmd->OMSetRenderTargets(size.flux?1:0,size.flux?&flux:nullptr,FALSE,&sun);
        for(auto* m:list_.batches)if(m!=glow)draw(m,true);
        r.shadowDraws=r.draws;
        mark(2);
        auto* shadows=r.cmd;
        check(shadows->Close(),"Close shadow segment");
        r.begin(7);
        v.to(r.cmd,Sun,read);
        auto field=[&](const char* ps,UINT index,UINT w,UINT h){
            auto out=paint(index);
            r.cmd->OMSetRenderTargets(1,&out,FALSE,nullptr);
            r.viewport(w,h);
            r.program("skyVS",ps,Programs::World,descriptors(nullptr,false,false));
            r.cmd->DrawInstanced(3,1,0,0);++r.triangles;++r.draws;
            v.to(r.cmd,index,read);
        };
        if(size.flux){v.to(r.cmd,Flux,read);field("probePS",Probes,24,288);}
        if(fog)field("volumePS",Fog,size.fx,size.fy);
        lighting=true;
        auto z=depth(Z),color=paint(native::Color);
        // Prime D32 only with actual camera-visible opaque geometry. The
        // camera constants, instance span, position math, triangle order and eye LOD
        // are identical to those used for the following colour draws.
        if(p.prepass!=Programs::Off&&!solidQueue_.empty()){
            const bool force=p.prepass==Programs::Force;
            const auto startDraws=dx.pacing.prepassDraws;
            const auto pixels=std::uint64_t(size.w)*size.h;
            // Scale the occluder budget only after sustained opaque pressure.
            // Keep the vertex cost low on frames dominated by other passes.
            const bool paid=dx.load.heavyOpaque;
            auto remaining=pixels/(paid?10:20);
            const float focal2=.25f*size.h*size.h/std::max(1.e-8f,
                camera.upRay.x*camera.upRay.x+camera.upRay.y*camera.upRay.y+camera.upRay.z*camera.upRay.z);
            for(auto* batch:solidQueue_){
                const auto draws=dx.pacing.prepassDraws-startDraws;
                if(!force&&(draws>=24||!remaining))break;
                Mesh* mesh=batch->eyeProxy?batch->eyeProxy:batch;
                if(mesh->skin||mesh->clusters||mesh==glow||mesh==&list_.ground||mesh==&list_.lake)continue;
                if(std::any_of(mesh->sections.begin(),mesh->sections.end(),[](const Section& section){
                    return section.liveSurface!=0||section.surface.alphaCutoff>0;
                }))continue;
                const auto amount=UINT(batch->colors.size()+batch->batch.size());
                if(!amount||!mesh->vertices)continue;
                const auto page=batch->page;
                const UINT first=batch->start+UINT(batch->shadows.size());
                if(!force){
                    // Bounded work, even for large scenes. Prefer large cheap
                    // occluders over dense geometry or distant instanced props.
                    const auto cost=std::uint64_t(mesh->vertices/3)*amount;
                    if(cost>remaining||amount>64||draws+std::max<size_t>(1,mesh->sections.size())>24)continue;
                    const auto c=(mesh->bounds.hi+mesh->bounds.lo)*.5f;
                    const auto e=(mesh->bounds.hi-mesh->bounds.lo)*.5f;
                    if(!(e.x>=0&&e.y>=0&&e.z>=0))continue;
                    const float radius2=e.x*e.x+e.y*e.y+e.z*e.z;
                    float projected=0;
                    for(unsigned i=0;i<amount;++i){
                        const auto& a=cache.pages[page].records[first+i];
                        auto coord=[&](const XMFLOAT4& row,float eye){
                            return row.x*c.x+row.y*c.y+row.z*c.z+(row.w-eye);
                        };
                        const float zc=coord(a.x,camera.eyeTime.x)*camera.forward.x+
                            coord(a.y,camera.eyeTime.y)*camera.forward.y+coord(a.z,camera.eyeTime.z)*camera.forward.z;
                        if(!(zc>0))continue;
                        const float scale=ScreenLod::stretch(a);
                        projected+=std::min(float(pixels),4*focal2*radius2*scale*scale/(zc*zc));
                    }
                    if(projected<std::max(float(pixels)/48,float(cost)*(paid?8:12)))continue;
                    remaining-=cost;
                }
                if(!draws){
                    // At z == 0 the D32 bias can flush to zero. A binary-exact
                    // viewport offset keeps the prepass conservative there too.
                    // bindScene restores [0,1] before any colour draws.
                    r.viewport(size.w,size.h,1.f/32768.f);
                    r.cmd->OMSetRenderTargets(0,nullptr,FALSE,&z);
                    r.material=r.empty;
                    r.program("primeVS","",Programs::World,r.table());
                }
                draw(batch,false,false,true);
            }
        }
        auto bindScene=[&]{
            r.viewport(size.w,size.h);
            r.cmd->OMSetRenderTargets(1,&color,FALSE,&z);
        };
        bindScene();
        if(!plan.taa&&list_.ground.queued)draw(&list_.ground,false);
        for(auto* m:solidQueue_)draw(m,false);
        if(plan.taa&&list_.ground.queued)draw(&list_.ground,false);
        mark(3);
        // Sky writes only untouched pixels at depth 1. During visibility
        // compute it can read the same opaque depth via a read-only DSV.
        auto sky=[&]{
            r.program("skyVS","skyPS",Programs::World,descriptors(nullptr,false,false));
            r.drawSky();
        };
        const bool asynchronous=hz.rows&&dx.separate(n);
        List *head=r.cmd,*compute=nullptr,*skyList=nullptr;
        if(!asynchronous){
            check(head->Close(),"Close opaque segment");
            r.begin(8);
            if(!n)bindScene();
        }
        if(n){
            r.cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
            v.to(r.cmd,Z,asynchronous?csRead|D3D12_RESOURCE_STATE_DEPTH_READ:csRead);
            if(asynchronous){
                check(head->Close(),"Close opaque list");
                r.begin(1);compute=r.cmd;
            }
            const auto page=cache.sharedPage;
            r.visible(indirect,packet,hz,offsets[page],cache.pages[page].used);
            if(asynchronous){
                check(compute->Close(),"Close visibility list");
                r.begin(3);skyList=r.cmd;
                auto readonly=v.depths.at(Count);
                r.cmd->OMSetRenderTargets(1,&color,FALSE,&readonly);
                r.viewport(size.w,size.h);sky();
                check(skyList->Close(),"Close parallel sky");
                r.begin(2);
            }
            v.to(r.cmd,Z,depthWrite);bindScene();
        }
        mark(4);
        for(auto* m:maskQueue_)draw(m,false,true);
        mark(5);
        if(!asynchronous)sky();
        draw(&list_.primitives[aura],false);
        mark(6);
        const UINT geometry=r.draws;
        auto* foliage=r.cmd;
        check(foliage->Close(),"Close visibility and foliage segment");
        r.begin(9);
        r.effects(history,grade,focus);
        for(auto& [_,entry]:r.lease.all)if(!entry.resident)barrier(r.cmd,entry.texture.Get(),read,common);
        mark(7);
        check(r.cmd->Close(),"Close composition segment");
        transfers.finish();
        // All recording and allocation finished. Failure from here on is fatal
        // for the current frame, never replay an already submitted scene.
        auto work=list_.work;
        work.mergedDraws+=r.merged;work.mergedShadows+=r.mergedShadow;
        dx.pacing.gpuSegments=asynchronous?6u:4u;
        work.commandLists=dx.pacing.gpuSegments+UINT(transfers.list!=nullptr);
        const bool directTicks=dx.directOutput&&tracing&&timer.direct();
        if(directTicks)++work.commandLists;
        work.hiZLevels=hz.rows?2u:0u;work.hiZTexels=hz.texels();
        work.indirectDraws=indirect.draws;work.occlusionCandidates=n;
        timer.schedule(work);
        timer.illumination(1,r.shadowDraws,size.flux?24*24*12:0,UINT(camera.fogGrid.z));
        if(size.flux)timer.pathLighting(1,0,0,0);
        timer.temporal(history.age,displayEdge,size.ao?history.params.samples:0u);
        timer.geometry(list_.instances,0,list_.instances*UINT(sizeof(Instance)),r.draws-geometry);
        timer.beginSpatial(dx.immediate.Get());
        // Hand back imported textures only after their native reads. The
        // steady-state direct path has no compatibility commands to publish.
        if(!dx.directOutput||dx.pacing.temporaryTextures||dx.pacing.textureImports||
           (!directTicks&&timer.current().status==GpuStatus::Pending))dx.flush();
        dx.pacing.nativeTiming=directTicks;
        dx.pacing.nativeDraws=r.draws;
        for(auto& [_,t]:list_.images.textures)if(t.resident)dx.pacing.nativeResidentBytes+=t.gpuBytes;
        // A frame that owns all its resources only needs the slot fence
        // signalled by release(). Interop leases still need an earlier
        // signal to transfer ownership before the HUD and presentation.
        r.lease.submitted=!r.lease.all.empty();
        const auto submitStart=std::chrono::steady_clock::now();
        transfers.submit();
        // The isolated shadow segment can overlap camera-field copies. A
        // geometry upload, however, must complete before the shadow draw.
        // Submit adjacent, dependency-free lists together so the driver can
        // pipeline them instead of forcing one hard boundary per pass.
        ID3D12CommandList* lists[]{shadows,head,foliage,r.cmd};
        const bool overlap=transfers.list&&transfers.staged.empty()&&transfers.images.empty();
        if(overlap)dx.submitScene(shadows);
        transfers.join();
        const UINT first=overlap?1u:0u;
        dx.submitScene((asynchronous?2u:4u)-first,lists+first);
        if(asynchronous){
            dx.dispatch(compute,skyList);
            dx.submitScene(2,lists+2);
        }
        if(r.lease.submitted){
            check(dx.queue->Signal(dx.fence.Get(),++dx.sequence),"Return graphics resources");
            r.lease.retireAt=dx.sequence;
            check(r.lease.release(),"Return native textures");
        }
        dx.pacing.queueSubmitMs+=std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now()-submitStart).count();
        transfers.publishFields();
        if(dx.directOutput)dx.pacing.nativePresent=1;
        else{
            dx.display=v.shared;
            dx.bridge->AcquireWrappedResources(dx.display.GetAddressOf(),1);
            v.states[Final]=common;
        }
        timer.endSpatial(dx.immediate.Get(),r.draws,r.triangles);
        history.next=1-history.next;
        nativeLast_=true;textureCount=r.textured;
        timer.cache(cacheSnapshot());
        return dx.directOutput?nullptr:v.bitmap.Get();
    }
    void init(ID3D11Device* d,bool software,DrawStream& stream){
        if(sceneContext_)return;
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
        ps("terrainSinglePS",terrainSinglePS_);
        ps("propSolidPS",propSolidPS_);ps("propMaskPS",propMaskPS_);
        ps("modelSolidPS",modelSolidPS_);ps("modelMaskPS",modelMaskPS_);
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
        sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        check(d->CreateSamplerState(&sampler,&trilinear_),"Create trilinear sampler");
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
        if(stream.bridge){
            // The immediate context stays exclusively on the render thread.
            // Compatibility effects are appended inline on this path.
            sceneContext_=stream.gpu;
            return;
        }
        check(d->CreateDeferredContext(0,&sceneContext_),"Create 3D command context");
        if(!software&&taskPool().workerCount()&&FAILED(d->CreateDeferredContext(0,&effectsContext_)))
            effectsContext_.Reset();
    }
    // A 256 m square in XZ, packed as 16 four-bit indices and a count.
    // Conservative sphere-to-cell overlap preserves vertical light shafts.
    static constexpr UINT gridSide=64,contactSide=192;
    using Cell=std::array<unsigned,4>;
    std::array<Cell,gridSide*gridSide> lights_{};
    std::array<unsigned char,contactSide*contactSide> footprints_{};
    ComPtr<ID3D11Texture2D> lightGrid_;
    ComPtr<ID3D11ShaderResourceView> lightGridView_;
    void binLights(const Camera& c){
        if(c.scene.x<4||c.scene.y<.5f)return;
        constexpr int side=gridSide;
        auto& grid=lights_;grid.fill({});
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
    }
    // Small, camera-local ambient contact field for the ground. Rasterizing
    // the footprints here keeps per-pixel cost independent of the object count.
    ComPtr<ID3D11Texture2D> contacts_;
    ComPtr<ID3D11ShaderResourceView> contactView_;
    void updateContacts(const studio::Space& space,Camera& camera){
        if(!space.terrain.valid())return;
        constexpr int side=contactSide;
        constexpr float density=4;
        auto origin=[=](float p){return (std::floor(p*density)-side/2)/density;};
        float x0=origin(space.camera.target.x),z0=origin(space.camera.target.z);
        camera.contactOrigin={x0,z0,density/side,0};
        auto& pixels=footprints_;pixels.fill(0);
        auto footprint=[&](const Object3D& o){
            if(!o.visible||(o.role==Role3D::Wall&&!o.lightMarker))return;
            bool prop=o.role==Role3D::Decor&&o.shape==Mesh3D::Model&&o.id>0&&
                      o.size.y<=4.5f&&o.size.x<=5.f&&o.size.z<=5.f;
            bool actor=o.role==Role3D::Player||o.role==Role3D::Enemy;
            bool generated=space.frontier.enabled&&o.id<0&&o.role==Role3D::Decor;
            bool tree=o.shape==Mesh3D::Cylinder&&(generated||(o.role==Role3D::Wall&&o.color==0x805136));
            if(generated&&o.shape==Mesh3D::Model)return;
            if(!actor&&!generated&&!prop&&o.role!=Role3D::Wall&&o.role!=Role3D::Crate&&o.role!=Role3D::Beacon)return;
            float x=(o.pos.x-x0)*density,z=(o.pos.z-z0)*density;
            float rx=std::clamp(o.size.x*.583f+(tree?1.6f:.418f),.42f,4.4f)*density;
            float rz=std::clamp(o.size.z*.583f+(tree?1.6f:.418f),.42f,4.4f)*density;
            if(prop){
                rx=std::clamp(o.size.x*.54f+.12f,.31f,1.36f)*density;
                rz=std::clamp(o.size.z*.54f+.12f,.31f,1.36f)*density;
            }
            float bound=std::max(rx,rz);
            if(x+bound<0||x-bound>side||z+bound<0||z-bound>side)return;
            float dy=o.pos.y-o.size.y*.5f-space.terrain.height(o.pos.x,o.pos.z);
            float weight=(actor?215.f:tree?125.f:prop?145.f:164.f)*std::clamp(1.04f-dy*.77f,0.f,1.f);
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
    }
    void bindLights(ID3D11Device* device){
        constexpr UINT side=gridSide;
        if(!lightGrid_){
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=side;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R32G32B32A32_UINT;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&d,nullptr,&lightGrid_),"Create light grid");
            check(device->CreateShaderResourceView(lightGrid_.Get(),nullptr,&lightGridView_),"Create light grid view");
        }
        sceneContext_->UpdateSubresource(lightGrid_.Get(),0,nullptr,lights_.data(),sizeof(Cell)*side,0);
        sceneContext_->PSSetShaderResources(8,1,lightGridView_.GetAddressOf());
    }
    void bindContacts(ID3D11Device* device){
        constexpr UINT side=contactSide;
        if(!contacts_){
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=side;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R8_UNORM;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&d,nullptr,&contacts_),"Create contact field");
            check(device->CreateShaderResourceView(contacts_.Get(),nullptr,&contactView_),"Create contact view");
        }
        sceneContext_->UpdateSubresource(contacts_.Get(),0,nullptr,footprints_.data(),side,0);
        sceneContext_->PSSetShaderResources(7,1,contactView_.GetAddressOf());
    }
    void upload(ID3D11Device* d,const Camera& camera){
        auto* dc=sceneContext_.Get();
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
    RenderCacheStats cacheSnapshot() const{
        auto& pool=list_.images;
        auto snapshot=pool.stats; // retain event counters across views only
        snapshot.materialBytes=pool.used;
        snapshot.materialBudgetBytes=pool.budget;
        snapshot.textureGpuBytes=snapshot.sourceCopyBytes=0;
        snapshot.textures=snapshot.models=0;
        for(auto& entry:pool.textures){
            auto& t=entry.second;
            if(!t.present())continue;
            ++snapshot.textures;
            snapshot.textureGpuBytes+=t.gpuBytes;
            snapshot.sourceCopyBytes+=t.bytes.size();
        }
        if(pool.colors.atlas)
            snapshot.textureGpuBytes+=ColorCache::slots*ColorCache::guttered*ColorCache::guttered*4;
        snapshot.meshGpuBytes=snapshot.indexBytesSaved=0;
        auto count=[&](const Mesh& mesh){
            snapshot.meshGpuBytes+=mesh.gpuBytes;
            if(mesh.geometry.storage){
                auto& asset=*mesh.geometry.storage;
                if(asset.legacyVertex)snapshot.meshGpuBytes+=asset.vertices+asset.indices;
                snapshot.sourceCopyBytes+=asset.source.size();
            }
            if(mesh.native&&mesh.native->resource)snapshot.meshGpuBytes+=mesh.native->resource->GetDesc().Width;
            snapshot.indexBytesSaved+=mesh.savedBytes;
        };
        // Overrides and the lake share buffers. Count only owning geometry.
        count(list_.ground);
        for(auto& mesh:list_.primitives)count(mesh);
        for(auto& mesh:list_.curved)count(mesh);
        for(auto& entry:list_.models){
            auto& m=entry.second;
            if(m.mesh.geometry)++snapshot.models;
            snapshot.sourceCopyBytes+=m.bytes.size();
            for(auto& bytes:m.imported.images)snapshot.sourceCopyBytes+=bytes.size();
            count(m.mesh);
            for(auto& proxy:m.levels)count(proxy.mesh);
        }
        if(clusters_.buffer)snapshot.meshGpuBytes+=ClusterCache::slots*ClusterCache::extent*ClusterCache::stride;
        if(clusters_.order)snapshot.meshGpuBytes+=clusters_.allocation*sizeof(UINT);
        // Native view buffers are charged once. The frame upload arena
        // also carries constants and bone matrices, so include only the
        // payload used by the active native instance stream.
        snapshot.instanceGpuBytes=0;
        if(view_){
            if(view_->compact)snapshot.instanceGpuBytes+=view_->compact->GetDesc().Width;
            if(view_->args)snapshot.instanceGpuBytes+=view_->args->GetDesc().Width;
            if(nativeLast_)for(auto& page:targets_[0].instances.pages)
                snapshot.instanceGpuBytes+=page.used*sizeof(Instance);
        }
        for(auto& view:targets_){
            snapshot.instanceGpuBytes+=view.instances.gpuBytes()+view.indirect.gpuBytes();
            for(auto& batch:view.terrainBatches)snapshot.meshGpuBytes+=batch.capacity*sizeof(UINT);
        }
        return snapshot;
    }
public:
    unsigned skinCount{},textureCount{},lightCount{},resolution{},displayEdge{};
    void trim(){
        transfers_.reset();view_.reset();cachedViews_.clear();nativeLast_=false;
        list_={};clusters_={};terrain_={};
        solidQueue_.clear();maskQueue_.clear();
        std::vector<unsigned>().swap(compactIndices_);
        for(auto& view:targets_)view={};
        palette_.Reset();bones_.Reset();boneCapacity_=0;
        skinCount=textureCount=lightCount=resolution=displayEdge=0;
    }
    ID2D1Bitmap1* render(ID3D11Device* device,DrawStream& stream,ID2D1DeviceContext* painter,
                         GpuQueries& timer,const studio::Project& project,const studio::Space& space,
                         float time,int selected,bool software,unsigned edgeLimit,const SpatialOptions& graphics){
        init(device,software,stream);
        auto* gpu=stream.gpu;
        auto pass=timer.current().passes;
        if(pass>=targets_.size())check(painter->Flush(),"Flush 3D previews");
        auto& image=targets_[pass%targets_.size()];
        image.lastFrame=timer.current().frame;
        // Reclaim closed editor viewports, with a grace period for docking.
        for(auto& view:targets_)if(view.width&&image.lastFrame>view.lastFrame+60)view={};
        const float w=float(project.width),h=float(project.height);
        D2D1::Matrix3x2F tr;
        painter->GetTransform(&tr);
        const bool economy=space.lighting.enabled&&space.lighting.quality==0;
        using AA=SpatialOptions::AA;
        using AO=SpatialOptions::AO;
        const auto plan=planView({unsigned(project.width),unsigned(project.height),std::hypot(tr._11,tr._12),
            samples_,edgeLimit,software,economy,space.adventure,space.temporal,space.post.enabled,
            space.post.bloom>0,space.post.enabled&&space.lighting.enabled&&space.lighting.occlusion>0},graphics);
        timer.targets(plan);
        const bool useTaa=plan.taa,resolve=plan.resolve,post=plan.post;
        const UINT samples=plan.samples,fw=plan.outputWidth,fh=plan.outputHeight;
        image.resize(plan.width,plan.height,samples);
        if(image.lastOptions!=graphics){image.history.age=0;image.lastOptions=graphics;}
        if(!resolve&&image.history.scene)image.history={};
        if(!plan.ao&&image.history.ao){image.history.ao.Reset();image.history.writeAO.Reset();}
        if(!post&&image.film.bitmap)image.film={};
        if(!plan.glow&&image.film.temp.target){image.film.bloom={};image.film.temp={};}
        resolution=std::max(plan.width,plan.height);
        displayEdge=std::max(fw,fh);
        auto camera=cameraFor(space,time,w/h,graphics.shadowEdge);
        if(resolve){
            auto& history=image.history;
            // prepare() compares the authored intensity with its last value.
            // Runtime overrides are tracked separately in lastOptions.
            if(graphics.ao!=AO::Scene)history.params.intensity=space.post.enabled&&space.lighting.enabled?
                std::clamp(space.lighting.occlusion,0.f,1.f):0.f;
            auto unjittered=camera.viewProj;
            history.prepare(camera,space,w/h,image.width,image.height,fw,fh);
            if(!useTaa){
                // AO can run without temporal accumulation or camera jitter.
                camera.viewProj=unjittered;
                history.params.rays.x=history.params.rays.y=history.params.settings.z=0;
                history.params.stationary=0;
                history.params.phase=0;
                history.age=0;
            }
            if(graphics.ao!=AO::Scene){
                history.params.intensity=graphics.ao==AO::Off?0.f:graphics.ao==AO::Medium?.65f:1.f;
                history.params.samples=graphics.ao==AO::High?16u:8u;
            }
        }else image.history.age=0;
        if(graphics.ao!=AO::Scene)camera.transport.z=graphics.ao==AO::Off?0.f:graphics.ao==AO::Medium?.65f:1.f;
        camera.temporalInfo={useTaa?1.f:0.f,float(image.history.params.phase),float(image.width),float(image.height)};
        // Match static LOD to the projected pixel footprint on lower-resolution
        // targets. A pinned editor preview still wins in detailIndex().
        list_.detailScale=economy?std::clamp(float(resolution)/1320.f,.55f,.93f):1.f;
        list_.smallShadow=economy&&space.lighting.cascades==1?std::min(.97f,camera.texelSpan.x*8.f):0.f;
        auto& pool=list_.images;
        pool.stats=timer.current().cache;
        pool.budget=size_t(graphics.materialBudgetMiB?graphics.materialBudgetMiB:384u)*1024*1024;
        World{list_,camera,space,time}.build(device,sceneContext_.Get(),project,selected);
        list_.flush();
        terrain_.sync(device,pass,timer.current().frame,space.pages);
        bool paged=space.pages&&!space.pages->empty();
        Section earth;
        if(paged){
            earth.bind(0,list_.images.projectMap(project,space.terrain.grass,true));
            earth.bind(1,list_.images.projectMap(project,space.terrain.rock,true));
        }
        skinCount=list_.skinned;textureCount=0;lightCount=unsigned(camera.scene.x);
        updateContacts(space,camera);
        binLights(camera);
        const auto& weather=space.weather;
        bool atmosphere=(space.frontier.enabled||space.terrain.valid())&&weather.enabled;
        bool lakeVisible=space.frontier.enabled&&space.frontier.lake&&
            (paged?terrain_.waterVisible(list_.eyeFrustum,weather.waveHeight):!list_.lake.empty());
        bool optics=atmosphere&&lakeVisible;
        if(atmosphere){
            camera.weather={weather.turbidity,weather.cloudCover,weather.mist,weather.wind};
            camera.lake={weather.waveHeight,weather.clarity,1.f/image.width,1.f/image.height};
            camera.waterInfo.y=float(samples);
        }
        image.water.update(space,camera,time);
        for(auto* mesh:list_.batches){
            mesh->pack(list_.nested);
            if(!space.virtualTextures)mesh->selectLod(camera,pass%targets_.size(),list_.work);
        }
        image.instances.stage(device,list_.batches);
        clusters_.stage(device,gpu,list_,camera,image.height,space.virtualGeometry);
        auto& colors=list_.images.colors;
        std::vector<Mesh*> feedback;
        if(space.virtualTextures){
            for(auto* mesh:list_.batches)if(!mesh->batch.empty()||!mesh->colors.empty()){
                for(auto& s:mesh->sections)if(colors.find(s.maps[0]?s.maps[0]->view.Get():nullptr)&&!s.liveSurface){
                    feedback.push_back(mesh);break;
                }
            }
            if(!feedback.empty())colors.prepare(device,image.width,image.height);
            if(colors.atlas)colors.resolve(gpu);
        }
        solidQueue_.clear();maskQueue_.clear();
        for(auto* mesh:list_.batches){
            if(mesh==&list_.primitives[aura]||mesh==&list_.ground||mesh==&list_.lake||
               (mesh->batch.empty()&&mesh->colors.empty()))continue;
            bool mask=std::any_of(mesh->sections.begin(),mesh->sections.end(),
                [](const Section& s){return (s.surface.flags&1)&&s.surface.alphaCutoff>0;});
            if(!mask&&samples==1&&!software&&device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0)
                mask=IndirectQueue::late(*mesh);
            (mask?maskQueue_:solidQueue_).push_back(mesh);
        }
        const bool singleSlice=economy&&camera.splits.w==1.f&&camera.rayConfig.w==0;
        bool canCull=samples==1&&!software&&!image.indirect.unavailable&&
            image.instances.sharedPage<image.instances.pages.size()&&
            std::any_of(maskQueue_.begin(),maskQueue_.end(),[](Mesh* m){return InstanceCache::candidate(*m);});
        if(!canCull)image.indirect.idle();
        auto planSteps=scheduleView(!maskQueue_.empty(),canCull,samples>1,resolve,post);
        list_.work.graphPasses=unsigned(planSteps.count);
        // Direct2D is single-threaded. Prepare output bitmaps here, then let
        // the worker record D3D commands only. It never touches the painter,
        // immediate context, timestamps, camera updates or scene containers.
        auto grade=space.post;
        if(!grade.enabled)grade={true,0,0,1,1,0,0};
        if(useTaa||graphics.aa==AA::Off)grade.antialias=0;
        else if(graphics.aa==AA::FXAA)grade.antialias=1;
        const float focus=useTaa&&space.closeFocus?space.camera.distance:0;
        auto* dx=currentBridge;
        if(dx&&!dx->blocked&&!dx->display&&pass==0&&samples==1&&singleSlice&&resolve&&post&&
            !paged&&!list_.lake.queued&&!optics&&camera.rayConfig.y==0&&!space.terrain.deformable&&
            !space.virtualGeometry&&!space.virtualTextures&&space.surfaces.empty()&&
            (!list_.ground.queued||!list_.retainedIndices.empty())){
            try{
                return nativeView(*dx,painter,timer,image,plan,camera,space,grade,focus,canCull,atmosphere);
            }catch(const GraphicsError& failure){
                if(deviceLost(failure.code)||dx->pacing.nativeDraws)throw;
                timer.native.cancel();dx->blocked=true;
                OutputDebugStringA(failure.what());
                if(DxBridge::setting(L"FUYA_NATIVE",L"strict"))throw;
                image.history.age=0;image.history.params.settings.z=0;image.history.params.stationary=0;
                for(auto& list:dx->slot->lists)list.Reset();
                view_.reset();cachedViews_.clear();
            }
        }
        // A successful native view never binds a D3D11 pipeline. Even an
        // empty isolation scope calls ClearState on exit, which can grow
        // D3D11On12 command storage while all work is submitted via D3D12.
        // Isolate the compatibility path before its first shader binding,
        // including the fallback after a failed native preparation.
        DrawStream::Scope isolate(stream);
        image.rays.update(device,sceneContext_.Get(),camera,space,list_);
        // A second editor view or an unsupported pass must hand resources
        // back before any compatibility commands can reference them.
        if(dx)list_.preparePreview(*dx,device);
        pool.returnMaterials();
        prepareNoise(device);
        if(atmosphere)clouds_.prepare(device);
        if(space.terrain.valid())bindContacts(device);
        if(camera.scene.x>=4&&camera.scene.y>=.5f)bindLights(device);
        image.create(device,painter);
        image.instances.prepareCompatibility(device);
        auto startPass=[&]{
            timer.beginSpatial(gpu);
            image.instances.submit(gpu);
        };
        if(stream.bridge)startPass();
        if(canCull&&!image.instances.pages[image.instances.sharedPage].input){
            canCull=false;
            image.indirect.idle();
            planSteps=scheduleView(!maskQueue_.empty(),false,samples>1,resolve,post);
            list_.work.graphPasses=unsigned(planSteps.count);
        }
        upload(device,camera);
        if(!pass&&nativeLast_){
            view_.reset();cachedViews_.clear();
            nativeLast_=false;image.history.age=0;
            image.history.params.settings.z=0;image.history.params.stationary=0;
        }
        if(resolve){
            temporal_.init(device);
            image.history.allocate(device,image.resolved.Get(),image.depth.Get(),image.width,image.height);
        }
        if(post)film_.prepare(device,painter,image.resolved.Get(),image.film,fw,fh,grade.bloom>0);
        ComPtr<ID3D11CommandList> effects;
        unsigned temporalPasses=0,postPasses=0;
        auto recordEffects=[&](ID3D11DeviceContext* context){
            ID3D11ShaderResourceView* reconstructed=nullptr;
            ID3D11ShaderResourceView* focusDepth=nullptr;
            for(auto step:planSteps.passes())switch(step){
            case Step::Resolve:
                context->ResolveSubresource(image.resolved.Get(),0,image.color.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
                break;
            case Step::Temporal:{
                auto& frame=temporal_.record(context,image.history,image.width,image.height);
                if(post){
                    reconstructed=frame.color.view.Get();focusDepth=frame.depth.Get();
                }else context->CopyResource(image.resolved.Get(),frame.color.image.Get());
                temporalPasses=1u+unsigned(image.history.params.intensity>0);
                break;
            }
            case Step::Film:
                postPasses=film_.record(context,image.film,fw,fh,grade,
                    focus>0&&focus<4?focusDepth:nullptr,focus,reconstructed);
                break;
            default:break;
            }
        };
        RecordingFence recordings;
        // With no worker or under pressure, append effects to the main list.
        // Small previews do not warrant a second context or queue submission.
        if(effectsContext_&&resolution>=640&&(resolve||post)){
            recordings.task=taskPool().tryAssist([&]{
                auto* context=effectsContext_.Get();
                context->RSSetState(state_.Get());
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                recordEffects(context);
                stream.finish(context,&effects,"Finish reconstruction commands");
            },TaskPriority::Render);
        }
        auto* dc=sceneContext_.Get();
        dc->RSSetState(state_.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->VSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
        dc->PSSetConstantBuffers(1,1,surface_.GetAddressOf());
        dc->PSSetConstantBuffers(2,1,liveBuffer_.GetAddressOf());
        unsigned activeGraph=0;
        dc->PSSetSamplers(1,1,trilinear_.GetAddressOf());
        dc->PSSetShaderResources(9,1,noiseField_.GetAddressOf());
        if(atmosphere)dc->PSSetShaderResources(10,1,clouds_.texture.GetAddressOf());
        UINT draws=0,triangles=0;
        auto* glow=&list_.primitives[aura];
        auto* waterProgram=optics?livingWaterPS_.Get():waterPS_.Get();
        auto& sun=image.sun;
        // A pinned shadow size can now survive changes to the fog quality.
        if(image.fogWidth!=camera.fogGrid.x){
            sun={};
            image.fogWidth=camera.fogGrid.x;
        }
        sun.ensure(device,camera);
        bool depthPass=true,demandPass=false,maskPhase=false,indirectReady=false;
        UINT ring=0;
        // State cache belongs to this command list, not to the device.
        // Invalidate at pass boundaries that also bind non-mesh shaders.
        struct Bindings {
            ID3D11PixelShader* ps{};
            Surface material;
            std::array<MapPool::Texture*,5> textures{};
            bool validPS{},validMaterial{},validTextures{};
        } bindings;
        auto draw=[&](Mesh* m){
            UINT instances=depthPass?m->casters[ring]:UINT(m->batch.size()+m->colors.size());
            if(!instances)return;
            UINT first=m->start+(depthPass?m->skip[ring]:UINT(m->shadows.size()));
            // Geometry may be substituted; instance data belongs to the source batch.
            const auto instancePage=m->page;
            const bool importedOnly=m->onlyImported;
            if(m->coarse&&(depthPass||demandPass))m=m->coarse;
            else if(m->eyeProxy&&!depthPass&&!demandPass)m=m->eyeProxy;
            dc->IASetInputLayout(m->skin?skinLayout_.Get():layout_.Get());
            auto vs=m->skin?(depthPass?skinDepthVS_.Get():skinVS_.Get()):
                            (depthPass?depthVS_.Get():worldVS_.Get());
            if(m==&list_.lake)vs=lakeVS_.Get();
            dc->VSSetShader(vs,nullptr,0);
            ID3D11Buffer* streams[]={m->geometry.Get(),image.instances.pages[instancePage].buffer.Get()};
            const UINT stride[]={m->skin?UINT(sizeof(studio::GltfSkinVertex)):UINT(sizeof(GltfVertex)),sizeof(Instance)};
            constexpr UINT offsets[]={0,0};
            dc->IASetVertexBuffers(0,2,streams,stride,offsets);
            auto section=[&](const Section& s){
                auto* vt=depthPass||s.liveSurface?nullptr:colors.find(s.maps[0]?s.maps[0]->view.Get():nullptr);
                if(!vt&&demandPass)return;
                bool mask=(s.surface.flags&1)&&s.surface.alphaCutoff>0;
                bool live=s.liveSurface&&s.liveSurface<=space.surfaces.size();
                if(!depthPass&&live&&s.liveSurface!=activeGraph){
                    auto packet=studio::compileSurface(space.surfaces[s.liveSurface-1]);
                    dc->UpdateSubresource(liveBuffer_.Get(),0,nullptr,&packet,0,0);
                    activeGraph=s.liveSurface;
                }
                ID3D11PixelShader* ps;
                if(depthPass)ps=sun.flux.view?fluxPS_.Get():mask?cutoutPS_.Get():nullptr;
                else if(demandPass)ps=demandPS_.Get();
                else if(singleSlice&&!live&&!vt&&m==&list_.ground)ps=terrainSinglePS_.Get();
                else if(!live&&!vt&&singleSlice&&importedOnly)
                    ps=m->plain?(mask?propMaskPS_.Get():propSolidPS_.Get()):
                                (mask?modelMaskPS_.Get():modelSolidPS_.Get());
                else ps=live?graphPS_.Get():m==&list_.ground?landscapePS_.Get():m==&list_.lake?waterProgram:
                         mask?worldPS_.Get():m==glow?auraPS_.Get():solidPS_.Get();
                if(!bindings.validPS||bindings.ps!=ps){
                    dc->PSSetShader(ps,nullptr,0);bindings.ps=ps;bindings.validPS=true;
                }else ++list_.work.bindsSkipped;
                if(!depthPass||mask||sun.flux.view){
                    auto material=s.surface;
                    if(s.maps[2]&&s.maps[2]==s.maps[3])material.flags|=32u;
                    if(economy)material.flags|=128u;
                    if(vt){
                        material.vtID=vt->id;material.vtLevels=vt->levels;
                        if(!demandPass){
                            ID3D11ShaderResourceView* pages[]{vt->view.Get(),colors.view.Get()};
                            dc->PSSetShaderResources(24,2,pages);
                        }
                    }
                    if(!bindings.validMaterial||!(bindings.material==material)){
                        dc->UpdateSubresource(surface_.Get(),0,nullptr,&material,0,0);
                        bindings.material=material;bindings.validMaterial=true;
                    }else ++list_.work.bindsSkipped;
                    if(!bindings.validTextures||bindings.textures!=s.maps){
                        dc->PSSetShaderResources(1,UINT(s.maps.size()),s.legacyViews().data());
                        bindings.textures=s.maps;bindings.validTextures=true;
                    }else ++list_.work.bindsSkipped;
                }
                if(!depthPass&&!demandPass&&s.surface.flags)++textureCount;
                if(m->clusters&&!depthPass&&!demandPass){
                    clusters_.draw(dc,*m,s,draws,triangles);
                    return;
                }
                if(m==&list_.ground||m==&list_.lake){
                    auto& frustum=depthPass?list_.lightFrustum:list_.eyeFrustum;
                    auto& batch=image.terrainBatches[depthPass?ring:m==&list_.lake?4u:3u];
                    auto& spans=batch.spans;
                    spans.clear();
                    for(auto& b:list_.blocks){
                        auto bounds=b.bounds;
                        auto range=b.wet;
                        if(m==&list_.lake){
                            if(!range.count)continue;
                            bounds=b.wetBounds.atWater(weather.waveHeight);
                        }else range=b.choose(camera.eyeTime,space.frontier.enabled&&!depthPass);
                        if(frustum.sees(bounds))appendIndexRun(spans,range);
                    }
                    if(batch.compact(device,dc,list_,compactIndices_)){
                        dc->IASetIndexBuffer(batch.buffer.Get(),DXGI_FORMAT_R32_UINT,0);
                        dc->DrawIndexedInstanced(batch.count,1,0,0,first);
                        triangles+=batch.count/3;++draws;
                        const auto saved=unsigned(spans.size()-1);
                        list_.work.mergedDraws+=saved;
                        if(depthPass)list_.work.mergedShadows+=saved;
                    }else{
                        dc->IASetIndexBuffer(list_.fieldIndices.Get(),DXGI_FORMAT_R32_UINT,0);
                        for(auto span:spans){
                            dc->DrawIndexedInstanced(span.count,1,span.offset,0,first);
                            triangles+=span.count/3;++draws;
                        }
                    }
                    return;
                }
                UINT count=s.count?s.count:m->vertices;
                if(maskPhase&&indirectReady&&image.indirect.draw(dc,*m,s)){
                    // Retain the input primitive count for A/B validation.
                    triangles+=(count/3)*instances;++draws;return;
                }
                if(m->indexBuffer){
                    dc->IASetIndexBuffer(m->indexBuffer.Get(),m->indexFormat,0);
                    dc->DrawIndexedInstanced(count,instances,s.first,0,first);
                }else dc->DrawInstanced(count,instances,s.first,first);
                triangles+=(count/3)*instances;
                ++draws;
            };
            if(m->sections.empty())section(Section{});
            else if(depthPass&&!sun.flux.view&&m->sections.size()>1){
                // Merge depth-only solids, split at gaps or alpha cutouts.
                Section combined;
                auto emit=[&](){if(combined.count){section(combined);combined={};}};
                for(const auto& s:m->sections){
                    if(!s.count||((s.surface.flags&1)&&s.surface.alphaCutoff>0)){
                        emit();section(s);continue;
                    }
                    if(combined.count&&combined.first+combined.count==s.first){
                        combined.count+=s.count;
                        ++list_.work.mergedDraws;++list_.work.mergedShadows;
                    }else{
                        emit();combined.first=s.first;combined.count=s.count;
                    }
                }
                emit();
            }else for(auto& s:m->sections)section(s);
        };
        auto land=[&](bool water){
            bindings={};
            dc->IASetInputLayout(pageLayout_.Get());
            dc->VSSetShader(depthPass?pageShadowVS_.Get():water?pageWaterVS_.Get():pageVS_.Get(),nullptr,0);
            dc->PSSetShader(depthPass?(sun.flux.view?fluxPS_.Get():nullptr):water?waterProgram:landscapePS_.Get(),nullptr,0);
            if(depthPass&&sun.flux.view){
                Surface neutral{};dc->UpdateSubresource(surface_.Get(),0,nullptr,&neutral,0,0);
            }
            if(!depthPass&&!water){
                dc->UpdateSubresource(surface_.Get(),0,nullptr,&earth.surface,0,0);
                dc->PSSetShaderResources(1,UINT(earth.maps.size()),earth.legacyViews().data());
                if(earth.surface.flags)++textureCount;
            }
            terrain_.draw(dc,depthPass?list_.lightFrustum:list_.eyeFrustum,water,space.weather.waveHeight,draws,triangles);
        };
        timer.mark(dc,0);
        for(auto step:planSteps.passes())switch(step){
        case Step::Shadows:{
            dc->ClearDepthStencilView(sun.target.Get(),D3D11_CLEAR_DEPTH,1,0);
            if(sun.flux.view)dc->OMSetRenderTargets(1,sun.flux.target.GetAddressOf(),sun.target.Get());
            else dc->OMSetRenderTargets(0,nullptr,sun.target.Get());
            for(UINT tile=0;tile<sun.count;++tile){
                ring=tile;
                const float tilePixels=float(sun.tileSize);
                D3D11_VIEWPORT shadowPort{tilePixels*tile,0,tilePixels,tilePixels,0,1};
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
            timer.mark(dc,1);
            timer.illumination(sun.count,draws,sun.probes.view?24*24*12:0,UINT(camera.fogGrid.z));
            bindings={};
            depthPass=false;
            dc->OMSetRenderTargets(0,nullptr,nullptr);
            break;
        }
        case Step::Lighting:{
            if(!feedback.empty()&&colors.start(dc)){
                demandPass=true;
                for(auto* m:feedback)draw(m);
                demandPass=false;
                colors.finish(device,dc);
            }
            dc->PSSetSamplers(0,1,sampler_.GetAddressOf());
            if(!economy)dc->PSSetSamplers(1,1,tile_.GetAddressOf());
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
            break;
        }
        case Step::Opaque:{
            D3D11_VIEWPORT port{0,0,float(image.width),float(image.height),0,1};
            dc->RSSetViewports(1,&port);
            dc->ClearDepthStencilView(image.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
            dc->OMSetRenderTargets(1,image.target.GetAddressOf(),image.depth.Get());
            dc->VSSetShader(worldVS_.Get(),nullptr,0);
            bindings={};
            // Submit opaque occluders first so depth testing can reject expensive
            // ground fragments. The coverage-tested batches still follow solids.
            auto groundPass=[&]{
                if(paged||!list_.ground.queued)return;
                if(economy&&useTaa)dc->PSSetSamplers(1,1,tile_.GetAddressOf());
                draw(&list_.ground);
                if(economy&&useTaa)dc->PSSetSamplers(1,1,trilinear_.GetAddressOf());
            };
            const bool groundLast=economy&&useTaa&&!optics;
            if(!groundLast)groundPass();
            for(auto* m:solidQueue_)draw(m);
            if(groundLast)groundPass();
            timer.mark(dc,2);
            if(!canCull)timer.mark(dc,3);
            if(maskQueue_.empty())timer.mark(dc,4);
            break;
        }
        case Step::Occlusion:
            image.indirect.record(device,dc,image.depth.Get(),image.target.Get(),image.width,image.height,
                                  samples,camera,image.instances,maskQueue_);
            indirectReady=true;
            timer.mark(dc,3);
            break;
        case Step::Foliage:
            maskPhase=true;
            for(auto* m:maskQueue_)draw(m);
            maskPhase=false;
            timer.mark(dc,4);
            break;
        case Step::Overlays:{
            if(!paged&&!optics&&list_.lake.queued)draw(&list_.lake);
            if(paged){
                land(false);
                if(lakeVisible&&!optics)land(true);
            }
            dc->OMSetDepthStencilState(noWrite_.Get(),0);
            dc->IASetInputLayout(nullptr);
            dc->VSSetShader(skyVS_.Get(),nullptr,0);
            dc->PSSetShader(skyPS_.Get(),nullptr,0);
            dc->Draw(3,0);++draws;++triangles;
            bindings={};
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
            break;
        }
        default:break; // image-space passes are recorded separately below
        }
        timer.mark(dc,5);
        if(!recordings.task)recordEffects(dc);
        ComPtr<ID3D11CommandList> commands;
        if(!stream.bridge)stream.finish(dc,&commands,"Finish 3D pass");
        recordings.join();
        if(resolve)timer.temporal(image.history.age,displayEdge,
            image.history.params.intensity>0?image.history.params.samples:0u);
        draws+=temporalPasses+postPasses;triangles+=temporalPasses+postPasses;
        list_.work.workerLists=effects?1:0;
        list_.work.commandLists=unsigned(commands!=nullptr)+list_.work.workerLists;
        if(indirectReady){
            list_.work.occlusionCandidates=image.indirect.candidates;
            list_.work.hiZLevels=image.indirect.hiZTexels?2u:0u;
            list_.work.hiZTexels=image.indirect.hiZTexels;
            list_.work.indirectDraws=image.indirect.draws;
        }
        UINT updates=image.instances.updated;
        timer.geometry(list_.instances,list_.instances-updates,updates*UINT(sizeof(Instance)),postPasses+temporalPasses);
        timer.virtualStats(clusters_.visible,clusters_.culled,clusters_.resident,clusters_.uploads,
                           clusters_.fallbacks,clusters_.bytes,colors.resident,colors.uploads,colors.misses,colors.bytes);
        terrain_.report(timer);
        timer.schedule(list_.work);
        timer.cache(cacheSnapshot());
        if(commands){
            startPass();
            gpu->ExecuteCommandList(commands.Get(),TRUE);
            if(effects)gpu->ExecuteCommandList(effects.Get(),TRUE);
        }
        timer.endSpatial(gpu,draws,triangles);
        return postPasses?image.film.bitmap.Get():image.bitmap.Get();
    }
};
} // namespace spatial
using SpatialPass=spatial::Renderer;
#endif
