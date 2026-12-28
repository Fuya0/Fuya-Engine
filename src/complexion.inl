// Optional material profiles carried by glTF primitives. The unscaled UVs
// travel with the skin, so the grain stays attached even during a transition.
// Pixel footprints suppress the high-frequency part of each finish in motion.
R"sh(
void surfaceDetail(int finish,float2 uv,float3 pos,float dist,
                   inout float3 n,inout float3 albedo,inout float rough,inout float ao){
    if(dist>5.5)return;
    float2 span=fwidth(uv);
    float pixel=max(span.x,span.y);
    float focus=1.-smoothstep(2.2,5.5,dist);
    float pores=(1.-smoothstep(.00035,.0018,pixel))*focus;
    float grain=noise(uv*326.)-.5;
    float fine=noise(uv*942.+11.)-.5;
    float bump=0.;
    if(finish==1){
        // Mottling, pores and a broken oil film. Mask with vertex colour
        // so the sharpest pore relief is confined to the face, not lips.
        float tone=noise(uv*67.+.31)-.5;
        float speckle=smoothstep(.79,.93,noise(uv*689.+.21));
        float relief=(grain*.4+fine*.73-.25*speckle)*pores;
        albedo*=1.+float3(.055,.119,.13)*tone*focus+.158*relief;
        rough+=.06*tone*focus+.17*relief;
        bump=.000136*relief;
    }else if(finish==2){
        // Fine brushed scratches sit above a coarser oxidised steel layer.
        float worn=noise(uv*37.+.19);
        float scratch=noise((uv+grain*.00045)*float2(89.,1450.))-.5;
        float cut=smoothstep(.285,.44,scratch)*pores;
        float patina=smoothstep(.5,.94,worn)*focus;
        albedo*=1.-float3(.18,.23,.28)*patina+.1*cut+.078*fine*pores;
        rough+=.164*patina+.125*grain*focus+.209*scratch*pores;
        bump=.00024*(.62*grain+.3*fine-.65*cut)*pores;
        ao*=1.-.126*patina;
    }else if(finish==3){
        // Interleaved warp and weft with a staggered diagonal twill.
        float a=sin(uv.x*5131.);
        float b=sin(uv.y*4609.);
        float thread=lerp(a,b,.5+.49*sin((uv.x-uv.y)*2363.));
        float weaving=(.18*thread+.55*fine+.47*grain)*pores;
        albedo*=1.+.33*weaving+.068*grain*focus;
        bump=.00036*weaving;
    }else if(finish==5){
        float strand=noise(uv*float2(1271.,92.))-.5;
        albedo*=1.+.58*strand*pores;
        rough+=.21*strand*pores;
        bump=.00013*strand*pores;
    }
    float3 x=ddx(pos),y=ddy(pos);
    float3 r=cross(y,n),s=cross(n,x);
    float det=dot(x,r);
    float3 grad=ddx(bump)*r+ddy(bump)*s;
    float3 delta=grad*sign(det)/max(abs(det),1e-10);
    n=normalize(n-clamp(delta,-.22,.22));
}
float3 fibreLight(int finish,float3 n,float3 v,float3 albedo,float3 color,
                  float intensity,float visibilityTerm,float nl,float nv){
    float3 illumination=color*intensity*visibilityTerm;
    if(finish==1){
        // A local approximation to short-range skin scattering: broad
        // red response at the terminator plus a warm backlit transmission.
        float wrap=saturate((dot(n,SUN)+.43)/1.43);
        float through=pow(saturate(dot(-v,SUN)),3.)*saturate(.85-nv);
        return albedo*illumination*(float3(.69,.33,.19)*(wrap-nl)+
                                    float3(.86,.19,.055)*through);
    }
    if(finish==4){
        // Clear cornea above the diffuse iris.
        float glint=pow(saturate(dot(reflect(-v,n),SUN)),320.);
        return illumination*.77*glint;
    }
    if(finish==3||finish==5){
        float sheen=pow(1.-nv,3.)*(.16+.84*nl);
        return (.15+.64*sqrt(max(.0,albedo)))*illumination*sheen*.19;
    }
    return 0.;
}
)sh"
