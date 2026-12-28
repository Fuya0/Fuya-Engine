// First-hit irradiance cache shared by DXR and the D3D12 compute traversal.
// One 24x288 slab per direction. Each float4 records a grid-relative position,
// 15 bits of albedo and an 8-bit octahedral normal. Zero denotes a sky miss.
cbuffer Grid : register(b0) { float4 origin, settings; }
StructuredBuffer<float4> scene : register(t0);
RWTexture2D<float4> atlas : register(u0);

float4 result(float3 p,float3 ray,float3 face,float3 albedo){
    float3 n=face*rsqrt(max(dot(face,face),1.e-18));
    if(dot(n,ray)>0)n=-n;
    float2 uv=n.xz/max(.00001,dot(abs(n),1.));
    if(n.y<0)uv=(1.-abs(uv.yx))*lerp(-1.,1.,step(0.,uv));
    uint2 oct=(uint2)round(saturate(uv*.5+.5)*15.);
    uint3 rgb=(uint3)round(saturate(albedo)*31.);
    uint word=rgb.r+(rgb.g<<5)+(rgb.b<<10)+((oct.x+16*oct.y)<<15);
    return float4((p-origin.xyz)/origin.w,float(1u+word));
}
void sampleRay(uint2 pixel,out float3 start,out float3 direction){
    uint k=pixel.x/24u;
    float3 index=float3(pixel.x%24u,pixel.y/24u,pixel.y%24u);
    start=origin.xyz+index*origin.w;
    float y=1.-2.*(float(k)+.5)/settings.y;
    float angle=float(k)*2.3999632+dot(index,float3(.342,4.788,.934));
    direction=float3(cos(angle),0,sin(angle))*sqrt(max(0.,1.-y*y))+float3(0,y,0);
}
#ifdef HARDWARE
RaytracingAccelerationStructure world : register(t1);
struct Payload {float4 data;};
[shader("raygeneration")]
void GenerateProbe(){
    uint2 pixel=DispatchRaysIndex().xy;
    RayDesc ray;
    sampleRay(pixel,ray.Origin,ray.Direction);
    ray.TMin=.009;ray.TMax=settings.z;
    Payload p;p.data=0;
    TraceRay(world,RAY_FLAG_FORCE_OPAQUE,255,0,0,0,ray,p);
    atlas[pixel]=p.data;
}
[shader("miss")]
void SkyMiss(inout Payload p){p.data=0;}
[shader("closesthit")]
void HitProbe(inout Payload p,in BuiltInTriangleIntersectionAttributes attributes){
    uint i=PrimitiveIndex()*3;
    float4 a=scene[i],b=scene[i+1],c=scene[i+2];
    float3 pos=WorldRayOrigin()+WorldRayDirection()*RayTCurrent();
    p.data=result(pos,WorldRayDirection(),cross(b.xyz-a.xyz,c.xyz-a.xyz),float3(a.w,b.w,c.w));
}
#else
// Escape indices let a wave traverse the linear tree without stack spills.
[numthreads(8,8,1)]
void ComputeProbe(uint3 id:SV_DispatchThreadID){
    float3 p,ray;
    sampleRay(id.xy,p,ray);
    float3 inv=lerp(-1.,1.,step(0.,ray))/max(abs(ray),.0000001);
    uint nodes=uint(settings.x),at=0,visited=0;
    float nearest=settings.z;
    float4 value=0;
    [loop]while(at<nodes&&visited<128u){
        ++visited;
        float4 lo=scene[2*at],hi=scene[2*at+1];
        float3 a=(lo.xyz-p)*inv,b=(hi.xyz-p)*inv;
        float3 mn=min(a,b),mx=max(a,b);
        float enter=max(0.,max(mn.x,max(mn.y,mn.z)));
        float leave=min(nearest,min(mx.x,min(mx.y,mx.z)));
        if(enter>leave){at=uint(lo.w);continue;}
        ++at;
        uint leaf=uint(hi.w);
        uint first=nodes*2u+3u*(leaf>>3);
        [loop]for(uint j=0;j<(leaf&7u);++j){
            uint index=first+3u*j;
            float4 v0=scene[index],e1=scene[index+1],e2=scene[index+2];
            float3 h=cross(ray,e2.xyz);
            float det=dot(e1.xyz,h);
            if(abs(det)<.0000001)continue;
            float3 s=p-v0.xyz;
            float u=dot(s,h)/det;
            if(u<0||u>1)continue;
            float3 q=cross(s,e1.xyz);
            float v=dot(ray,q)/det;
            float t=dot(q,e2.xyz)/det;
            if(v<0||u+v>1||t<.009||t>=nearest)continue;
            nearest=t;
            value=result(p+t*ray,ray,cross(e1.xyz,e2.xyz),float3(v0.w,e1.w,e2.w));
        }
    }
    atlas[id.xy]=value;
}
#endif
