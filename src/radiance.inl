// Cascaded, reflective directional shadow maps. The atlas has no hardware
// wrap between tiles. We reserve a two-texel guard for bilinear PCF.
R"sh(
Texture2D<float4> radianceMap : register(t14);
Texture2D<float4> probeAtlas : register(t15);
Texture2D<float4> fogAtlas : register(t16);
SamplerState fieldSampler : register(s2);

uint cascadeFor(float z){
    return (z>splits.x&&splits.w>1.?1u:0u)+(z>splits.y&&splits.w>2.?1u:0u);
}
float2 shadowUV(uint index,float2 q){
    float2 tc=clamp(q*float2(.5,-.5)+.5,2.*scene.z,1.-2.*scene.z);
    tc.x=(tc.x+index)/splits.w;
    return tc;
}
float cascadeLookup(float3 p,uint index,float3 normal,float nl,bool soft){
    float size=texelSpan[index];
    float3 biased=p+normal*size*(.65+1.15*(1.-nl));
    float3 q=mul(float4(biased,1),atlasVP[index]).xyz;
    float border=saturate((1.-max(abs(q.x),abs(q.y)))*48.);
    float lit=1.;
    [branch] if(border>0&&q.z>0&&q.z<1){
        float2 tc=shadowUV(index,q.xy);
        float depth=q.z-(.00004+(.34+.53*(1.-nl))*size*invDepth[index]);
        if(soft){
            float2 h=.69*scene.z/float2(splits.w,1.);
            lit=.25*(occlusion.SampleCmpLevelZero(shadowFilter,tc+h,depth)
                   +occlusion.SampleCmpLevelZero(shadowFilter,tc-h,depth)
                   +occlusion.SampleCmpLevelZero(shadowFilter,tc+float2(-h.x,h.y),depth)
                   +occlusion.SampleCmpLevelZero(shadowFilter,tc+float2(h.x,-h.y),depth));
        }else lit=occlusion.SampleCmpLevelZero(shadowFilter,tc,depth);
    }
    return lerp(1.,lit,border);
}
float sceneShadow(float3 p,float3 n,float nl,bool soft){
    float z=dot(p-EYE,fwdTheme.xyz);
    uint i=cascadeFor(z);
    float f=smoothstep(splits[i]*(1.-texelSpan.w),splits[i],z);
    float lit=1.;
    [branch] if(z<splits.z){
        lit=cascadeLookup(p,i,n,nl,soft);
        [branch] if(f>0.){
            float other=1.;
            [branch] if(i+1<splits.w)other=cascadeLookup(p,i+1,n,nl,soft);
            lit=lerp(lit,other,f);
        }
    }
    return lit;
}
// Encode the source normal in the alpha channel. Four bits per octahedral
// axis are sufficient for the low-frequency diffuse term.
float packFace(float3 n){
    float2 uv=n.xz/max(.00001,dot(abs(n),1.));
    if(n.y<0)uv=(1.-abs(uv.yx))*lerp(-1.,1.,step(0.,uv));
    float2 p=round(saturate(uv*.5+.5)*15.);
    return (p.x+16.*p.y)/255.;
}
float3 unpackFace(float value){
    float q=round(value*255.);
    float2 v=float2(q-16.*floor(q/16.),floor(q/16.))/7.5-1.;
    float3 n=float3(v.x,1.-abs(v.x)-abs(v.y),v.y);
    n.xz-=lerp(-1.,1.,step(0.,v))*saturate(-n.y);
    return normalize(n);
}
)sh"
#include "ray_transport.inl"
R"sh(
float4 fluxPS(Depth p):SV_TARGET {
    float3 base=p.diffuse;
    [branch] if(flags&1){
        float4 map=albedoTex.Sample(tile,p.uv*repeatUV);
        clip(map.a-alphaCutoff);base*=map.rgb;
    }
    float3 n=p.face*rsqrt(max(dot(p.face,p.face),.0000001));
    return float4(base*saturate(dot(n,SUN)),packFace(n));
}
// A camera-centred lattice of 24 x 12 x 24 irradiance probes. Each probe
// samples virtual point lights on a golden-angle disk in light space.
// Both the albedo and the depth come from actual sun-visible geometry.
float4 probePS(SkyVertex v):SV_TARGET {
    float2 cell=floor(v.pos.xy);
    float layer=floor(cell.y/24.);
    float3 p=gridOrigin.xyz+float3(cell.x,layer,cell.y-layer*24.)*gridOrigin.w;
    uint i=cascadeFor(dot(p-EYE,fwdTheme.xyz));
    float3 q=mul(float4(p,1),atlasVP[i]).xyz;
    [branch] if(any(abs(q.xy)>.72)&&i+1<splits.w){++i;q=mul(float4(p,1),atlasVP[i]).xyz;}
    float3 sum=0;
    float blocked=0.;
    int taps=splits.w==1.?8:16;
    float2 dir=float2(1,0);
    [loop] for(int j=0;j<taps;++j){
        float r=(j+.5)/taps;
        float radius=.67+10.5*r*r;
        float2 xy=q.xy+dir*(2.*radius*scene.z/texelSpan[i]);
        dir=mul(float2x2(-.737369,-.67549,.67549,-.737369),dir);
        if(any(abs(xy)>.992))continue;
        int2 address=int2(shadowUV(i,xy)*float2(splits.w,1.)/scene.z);
        float d=occlusion.Load(int3(address,0));
        if(d>=1.)continue;
        float3 delta=mul(float4(xy-q.xy,d-q.z,0.),fromLight[i]).xyz;
        float r2=dot(delta,delta);
        float3 incidence=delta*rsqrt(max(.01,r2));
        float attenuation=saturate(1.-r2/380.);
        float4 flux=radianceMap.Load(int3(address,0));
        float nl=saturate(dot(unpackFace(flux.a),-incidence));
        float area=radius*21.*r;
        sum+=flux.rgb*(attenuation*area*nl/(r2+.82));
        blocked+=saturate(incidence.y*1.63+.18)*attenuation;
    }
    float3 energy=palette(float3(1,.85,.64),float3(1,.645,.372),float3(.092,.163,.39));
    float4 initial=float4(min(1.8,sum*(1.64/taps)*energy*sunLight.w),saturate(1.-blocked*(1.8/taps)));
    [branch] if(rayConfig.x>0)initial=gatherHits(int2(cell),p,initial);
    return initial;
}
float3 probeLighting(float3 p,float3 n,float3 ambient){
    float3 uv=(p+n*.78-gridOrigin.xyz)/gridOrigin.w;
    float3 borders=min(uv,float3(23,11,23)-uv);
    float weight=saturate(min(min(borders.x,borders.y),borders.z)*.5);
    float3 result=ambient;
    [branch] if(weight>0){
        float2 at=(uv.xz+.5)/24.;
        at.y=(at.y+floor(uv.y))/12.;
        float4 a=probeAtlas.SampleLevel(fieldSampler,at,0);
        float4 b=probeAtlas.SampleLevel(fieldSampler,at+float2(0,1./12.),0);
        float4 light=lerp(a,b,frac(uv.y));
        float3 bounce=light.rgb*(.86-.5*n.y)*transport.y;
        float sky=1.-(1.-light.a)*transport.z*.83;
        result=lerp(ambient,ambient*sky+bounce,weight);
    }
    return result;
}
// The fog buffer stores prefix integrals of in-scattered radiance (RGB)
// and transmittance (A) at 12 distances, with more slices near the viewer.
// Each integral marches in world space and tests the directional shadow.
float4 volumePS(SkyVertex v):SV_TARGET {
    float slice=floor(v.pos.y/fogGrid.y);
    float2 xy=float2(v.pos.x,v.pos.y-slice*fogGrid.y)/fogGrid.xy;
    float3 ray=fwdTheme.xyz+rightRay.xyz*(xy.x*2.-1.)+upRay.xyz*(1.-xy.y*2.);
    float speed=length(ray);
    float reach=splits.z*((slice+1.)*(slice+1.)/144.);
    float stepLength=reach/fogGrid.z;
    float cosine=dot(ray/speed,SUN),g=medium.w;
    float phase=(1.-g*g)*pow(max(.04,1.+g*g-2.*g*cosine),-1.5);
    float3 tint=palette(float3(1,.838,.596),float3(1.,.66,.397),float3(.119,.237,.493));
    float3 sky=haze()*.48;
    // Surfaces already receive long-range atmospheric scattering.
    // Only the local, shadowed aerosol layer goes into this integral.
    float3 sun=tint*(.235+.17*min(phase,5.5))*sunLight.w;
    float3 integral=0;float trans=1.;
    float jitter=(hash(floor(v.pos.xy))-.5)*.68;
    [loop] for(int k=0;k<int(fogGrid.z);++k){
        float3 p=EYE+ray*((k+.5+jitter)*stepLength);
        float visibility=sceneShadow(p,0.,1.,false);
        float drift=noise(p.xz*.042+airUV.xy+p.y*.024-TIME*.054*windData.xy);
        float density=medium.x*exp(-clamp((p.y-medium.y)*medium.z,-1.4,7.))*(.74+.52*drift);
        float after=trans*exp(-density*speed*stepLength);
        integral+=(trans-after)*(sky+sun*visibility);
        trans=after;
    }
    return float4(integral,trans);
}
float3 fogLighting(float3 color,float3 p){
    float3 delta=p-EYE;
    float z=max(.01,dot(delta,fwdTheme.xyz));
    float2 uv=.5+float2(.5,-.5)*float2(dot(delta,rightRay.xyz),dot(delta,upRay.xyz))/
              (z*float2(dot(rightRay.xyz,rightRay.xyz),dot(upRay.xyz,upRay.xyz)));
    uv=clamp(uv,.5/fogGrid.xy,1.-.5/fogGrid.xy);
    float slice=12.*sqrt(saturate(z/splits.z));
    float upper=clamp(ceil(slice),1.,12.);
    float t=saturate((slice*slice-(upper-1.)*(upper-1.))/(2.*upper-1.));
    float2 at=float2(uv.x,(uv.y+upper-1.)/12.);
    float4 b=fogAtlas.SampleLevel(fieldSampler,at,0);
    float4 a=upper<=1.?float4(0,0,0,1):fogAtlas.SampleLevel(fieldSampler,at-float2(0,1./12.),0);
    float4 fog=lerp(a,b,t);
    return color*fog.a+fog.rgb;
}
)sh"
