// Per-probe visibility is traced once. Reuse each first-hit form factor in
// subsequent diffuse transport iterations. All positions are local-world
// metres (BVH) or relative to the probe grid (cached hits).
R"sh(
Buffer<float4> rayScene: register(t17);
Texture2D<float4> hitAtlas: register(t18);
Texture2D<float4> incidentField: register(t19);
struct RayHit {float3 colour,face;float distance;};
RayHit nearest(float3 origin,float3 direction,float limit){
    RayHit hit;hit.colour=0.;hit.face=0.;hit.distance=limit;
    float3 inv=lerp(-1.,1.,step(0.,direction))/max(abs(direction),.0000001);
    uint count=uint(rayConfig.x),at=0,visited=0;
    // A short traversal cap protects integrated GPUs even on degenerate meshes.
    [loop]while(at<count&&visited<128u){
        ++visited;
        float4 lo=rayScene.Load(2*at);
        float4 hi=rayScene.Load(2*at+1);
        float3 a=(lo.xyz-origin)*inv,b=(hi.xyz-origin)*inv;
        float3 mn=min(a,b),mx=max(a,b);
        float enter=max(0.,max(mn.x,max(mn.y,mn.z)));
        float leave=min(hit.distance,min(mx.x,min(mx.y,mx.z)));
        if(enter>leave){at=uint(lo.w);continue;}
        ++at;
        uint leaf=uint(hi.w);
        uint first=count*2u+3u*(leaf>>3);
        [loop]for(uint j=0;j<(leaf&7u);++j){
            uint address=first+3u*j;
            float4 v0=rayScene.Load(address);
            float4 e1=rayScene.Load(address+1),e2=rayScene.Load(address+2);
            float3 h=cross(direction,e2.xyz);
            float det=dot(e1.xyz,h);
            if(abs(det)<.0000001)continue;
            float3 s=origin-v0.xyz;
            float u=dot(s,h)/det;
            if(u<0||u>1)continue;
            float3 q=cross(s,e1.xyz);
            float v=dot(q,direction)/det;
            float t=dot(q,e2.xyz)/det;
            if(v<0||u+v>1||t<.009||t>=hit.distance)continue;
            hit.distance=t;
            hit.colour=float3(v0.w,e1.w,e2.w);
            hit.face=cross(e1.xyz,e2.xyz)*(det<0.?-1.:1.);
        }
    }
    hit.face*=rsqrt(max(dot(hit.face,hit.face),1.e-18));
    return hit;
}
float3 reflectedScene(float3 p,float3 n,float3 r,float3 env,float rough,float metal,float distance){
    float weight=rayConfig.w*smoothstep(.12,.48,metal)*(1.-smoothstep(.18,.51,rough))*
                 (1.-smoothstep(.58,1.,distance/max(.1,rayConfig.z)));
    [branch] if(weight>.004&&rayConfig.x>0){
        RayHit h=nearest(p+n*.025,r,rayConfig.z);
        [branch] if(h.distance<rayConfig.z){
            float3 hitPosition=p+r*h.distance;
            float nl=saturate(dot(h.face,SUN));
            float light=sceneShadow(hitPosition,h.face,nl,false);
            float3 tint=palette(float3(1,.9,.71),float3(1,.49,.24),float3(.1,.2,.55));
            float3 value=h.colour*(.27+.11*h.face.y+tint*(nl*sunLight.w*light));
            env=lerp(env,value,weight*(1.-smoothstep(.55,1.,h.distance/rayConfig.z)));
        }
    }
    return env;
}
float4 encodeHit(float3 hitPosition,float3 n,float3 albedo){
    // A float32 stores these 23 integer bits exactly (RGB555 + oct8).
    uint3 rgb=(uint3)round(saturate(albedo)*31.);
    uint word=rgb.r+(rgb.g<<5)+(rgb.b<<10)+(uint(round(packFace(n)*255.))<<15);
    return float4((hitPosition-gridOrigin.xyz)/gridOrigin.w,float(1u+word));
}
float3 hitAlbedo(float code){
    uint word=uint(code)-1;
    return float3(word&31u,(word>>5)&31u,(word>>10)&31u)/31.;
}
float3 probeCell(float2 texel){
    float layer=floor(texel.y/24.);
    return float3(texel.x,layer,texel.y-layer*24.);
}
float4 hitPS(SkyVertex pixel):SV_TARGET{
    float2 texel=floor(pixel.pos.xy);
    float k=floor(texel.x/24.);
    texel.x-=24.*k;
    float3 index=probeCell(texel);
    float3 pos=gridOrigin.xyz+index*gridOrigin.w;
    float h=(k+.5)/rayConfig.y;
    float angle=k*2.3999632+dot(index,float3(.342,4.788,.934));
    float2 dir=float2(cos(angle),sin(angle));
    [branch] if(rayConfig.x>0){
        float y=1.-2.*h;
        float3 ray=float3(dir.x,0,dir.y)*sqrt(max(0.,1.-y*y))+float3(0,y,0);
        RayHit hit=nearest(pos,ray,rayConfig.z);
        if(hit.distance>=rayConfig.z)return 0.;
        return encodeHit(pos+hit.distance*ray,hit.face,hit.colour);
    }
    // Affordable alternative when the tracing switch is off: sample a
    // visible sunlit surface reconstructed from the reflective shadow map.
    uint i=cascadeFor(dot(pos-EYE,fwdTheme.xyz));
    float3 q=mul(float4(pos,1),atlasVP[i]).xyz;
    if(any(abs(q.xy)>.72)&&i+1u<splits.w){++i;q=mul(float4(pos,1),atlasVP[i]).xyz;}
    float2 xy=q.xy+dir*((.87+8.*h*h)*2.*scene.z/texelSpan[i]);
    if(any(abs(xy)>.992))return 0.;
    int2 address=int2(shadowUV(i,xy)*float2(splits.w,1.)/scene.z);
    float depth=occlusion.Load(int3(address,0));
    if(depth>=1.)return 0.;
    float3 hitPosition=mul(float4(xy,depth,1.),fromLight[i]).xyz;
    float4 flux=radianceMap.Load(int3(address,0));
    float3 normal=unpackFace(flux.w);
    if(dot(normal,pos-hitPosition)<=0.)return 0.;
    return encodeHit(hitPosition,normal,flux.rgb/max(.2,dot(normal,SUN)));
}
float4 gatherHits(int2 at,float3 p,float4 base){
    float3 sum=0;
    float occluded=0.;
    float3 tint=palette(float3(1,.85,.64),float3(1,.42,.19),float3(.092,.163,.39));
    [loop]for(int k=0;k<int(rayConfig.y);++k){
        float4 transfer=hitAtlas.Load(int3(at.x+24*k,at.y,0));
        if(transfer.w==0.)continue;
        float3 n=unpackFace(((uint(transfer.w)-1u)>>15)/255.);
        float3 pos=gridOrigin.xyz+transfer.xyz*gridOrigin.w;
        float3 delta=pos-p;
        float d2=dot(delta,delta);
        float falloff=saturate(1.-d2/(rayConfig.z*rayConfig.z));
        occluded+=saturate(.26+1.54*delta.y*rsqrt(max(.01,d2)))*falloff;
        float nl=saturate(dot(n,SUN));
        sum+=hitAlbedo(transfer.w)*nl*sceneShadow(pos,n,nl,false)*falloff;
    }
    base.a*=saturate(1.-occluded*.87/rayConfig.y);
    base.rgb=lerp(base.rgb,sum*(2./rayConfig.y)*sunLight.w*tint,.36);
    return base;
}
// Jacobi solution of L = L_direct + K L. K maps receiver probes to
// reflecting surfaces via the hit cache. Sample the previous bounce at the
// surface, not at a neighbouring probe in empty space.
float4 reboundPS(SkyVertex pixel):SV_TARGET{
    int2 at=int2(pixel.pos.xy);
    float4 base=incidentField.Load(int3(at,0));
    float3 receiver=probeCell(float2(at));
    float3 energy=0.;
    [loop]for(int k=0;k<int(rayConfig.y);++k){
        float4 t=hitAtlas.Load(int3(at.x+24*k,at.y,0));
        if(t.w==0.)continue;
        float3 uv=t.xyz;
        float3 margins=min(uv,float3(23,11,23)-uv);
        if(any(margins<=0.))continue;
        float2 tc=(uv.xz+.5)/24.;tc.y=(tc.y+floor(uv.y))/12.;
        float3 a=probeAtlas.SampleLevel(fieldSampler,tc,0).rgb;
        float3 b=probeAtlas.SampleLevel(fieldSampler,tc+float2(0,1./12.),0).rgb;
        float3 delta=receiver-uv;
        float d2=dot(delta,delta);
        float3 n=unpackFace(((uint(t.w)-1u)>>15)/255.);
        float cosine=saturate(dot(delta,n)*rsqrt(.001+d2));
        float weight=(.42+.58*cosine)/(1.+.016*d2);
        energy+=lerp(a,b,frac(uv.y))*hitAlbedo(t.w)*weight;
    }
    return float4(base.rgb+energy*(.91/rayConfig.y),base.w);
}
)sh"
