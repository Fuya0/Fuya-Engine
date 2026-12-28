// Feedback records one request per 8x8 screen area. The tail is a regular
// mipmapped sRGB texture, so a cold page, an exhausted budget or a delayed
// readback can never turn a surface black.
R"sh(
Texture2D<uint> colorPageTable : register(t24);
Texture2DArray<float4> colorStorage : register(t25);
float colorLod(float2 uv){
    float2 x=ddx(uv),y=ddy(uv);
    return .5*log2(max(1.e-18,max(dot(x,x),dot(y,y))))+8.+float(vtLevels);
}
float4 readVirtual(float2 uv,uint mip){
    [unroll] for(uint n=0;n<4;++n){
        if(mip>=vtLevels)break;
        uint count=(2u<<vtLevels)>>mip;
        float2 xy=frac(uv)*float(count);
        uint2 page=min(uint2(xy),count-1u);
        uint slot=colorPageTable.Load(int3(page.x,page.y+64u-2u*count,0));
        if(slot!=0u){
            float2 lookup=(float2(1.,1.)+(xy-float2(page))*128.)/130.;
            return colorStorage.SampleLevel(tile,float3(lookup,slot-1u),0.);
        }
        ++mip;
    }
    return albedoTex.SampleLevel(tile,uv,0);
}
float4 modelBase(float2 uv){
    [branch] if(vtLevels==0u)return albedoTex.Sample(tile,uv);
    float lod=max(0.,colorLod(uv));
    [branch] if(lod>=float(vtLevels))return albedoTex.SampleLevel(tile,uv,lod-float(vtLevels));
    uint mip=uint(lod);
    float4 a=readVirtual(uv,mip);
    return frac(lod)<.001?a:lerp(a,readVirtual(uv,mip+1u),frac(lod));
}
uint demandPS(Pixel p):SV_Target{
    float2 uv=p.uvPaint.xy*repeatUV;
    float lod=max(colorLod(uv)-3.,0.);
    if(lod>=float(vtLevels))return 0;
    uint mip=uint(lod);
    uint count=(2u<<vtLevels)>>mip;
    uint2 page=min(uint2(frac(uv)*float(count)),count-1u);
    return (vtID<<12u)|(mip<<10u)|(page.y<<5u)|page.x;
}
)sh"
