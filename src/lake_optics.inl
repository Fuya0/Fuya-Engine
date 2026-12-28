// The water pass reads the completed opaque colour and depth. Rays missing
// the viewport fall back to an analytic environment above the horizon.
R"sh(
Texture2D<float4> shoreColor : register(t11);
Texture2D<float> shoreDepth : register(t12);
Texture2DMS<float,2> shoreDepthMS : register(t13);
float waterDepth(float2 uv){
    int2 xy=int2(uv/lake.zw);
    [branch] if(waterInfo.y>1.)return shoreDepthMS.Load(xy,0);
    return shoreDepth.Load(int3(xy,0));
}
float3 reflection(float3 origin,float3 ray,float3 background,float skip){
    [branch] if(ray.y<=.009||skip<=0.)return background;
    float4 q=mul(float4(origin,1.),viewProj);
    float4 slope=mul(float4(ray,0),viewProj);
    float last=0.;
    [loop]for(int i=1;i<=13;++i){
        float t=.176*i*i+.174*i;
        float4 p=q+t*slope;
        if(p.w<.115)break;
        float2 uv=p.xy/p.w*float2(.5,-.5)+.5;
        float boundary=max(abs(uv.x-.5),abs(uv.y-.5));
        if(boundary>.496)break;
        float separation=(p.z-waterDepth(uv)*p.w)*p.w/.075;
        if(separation>0.){
            // Only accept a thin crossing. Two bisections narrow the ray
            // segment and reject silhouettes against empty sky.
            if(separation>max(.4,t*.415))break;
            float2 hit=uv;
            [unroll]for(int j=0;j<2;++j){
                float mid=(last+t)*.5;
                float4 r=q+mid*slope;
                float2 refined=r.xy/r.w*float2(.5,-.5)+.5;
                if(waterDepth(refined)*r.w<r.z){t=mid;hit=refined;}else last=mid;
            }
            float confidence=skip*(1.-smoothstep(.38,.493,boundary))*(1.-smoothstep(19.,31.,t));
            float3 sampleColor=shoreColor.SampleLevel(tile,hit,0).rgb;
            return lerp(background,sampleColor,confidence*.91);
        }
        last=t;
    }
    return background;
}
float4 livingWater(Pixel p):SV_TARGET{
    float3 v=EYE-p.world;
    float dist=max(.001,length(v));
    v/=dist;
    float2 xz=p.world.xz;
    float depth=max(0.,p.uvPaint.z+p.world.y);
    float2 uv=p.pos.xy*lake.zw;
    float2 scale=max(fwidth(xz),.001);
    float footprint=max(scale.x,scale.y);
    float farFade=1.-smoothstep(.084,.82,footprint);
    float amplitude=saturate(lake.x*7.);
    float phase=TIME*weather.w;
    float2 flow=phase*float2(.071,-.128);
    float chop=noise(xz*float2(.57,1.72)+rippleUV.xy+flow);
    float ripples=noise(xz*float2(1.13,3.47)+rippleUV.zw-1.317*flow+chop*.457);
    float3 wave=waveSurface(xz);
    float2 gradient=wave.yz*farFade;
    gradient+=float2((chop-.5)*.049,(ripples-.5)*.078)*farFade*amplitude;
    float crest=0.;
    // Concentric disturbances decay in distance and time; each centre
    // remains at the world location of the triggering footfall.
    [loop]for(int i=0;i<int(waterInfo.x);++i){
        float4 source=wakes[i];
        float2 rel=xz-source.xy;
        float r2=dot(rel,rel);
        if(r2>16.)continue;
        float r=sqrt(max(.001,r2));
        float front=r-.191-source.z*2.33;
        float env=exp2(-14.*front*front)*source.w*(1.-smoothstep(.014,1.27,source.z));
        float edge=cos(23*front);
        gradient+=.165*rel/r*edge*env;
        crest=max(crest,smoothstep(.35,1.,edge)*env);
    }
    float3 n=normalize(float3(-gradient.x,1,-gradient.y));
    float fresnel=.033+.967*pow(1.-saturate(dot(n,v)),5.);
    float3 reflected=reflect(-v,n);
    float3 key=keyDirection();
    float sun=saturate(dot(reflected,key));
    float3 tint=palette(float3(1,.934,.685),float3(1,.516,.238),float3(.511,.767,1.));
    float3 sky=clearSky(reflected,key);
    sky=lerp(sky,vapor(),.51*(1.-smoothstep(.05,.276,reflected.y)));
    sky+=.19*tint*pow(sun,24);
    float3 env=reflection(p.world+.027*n,reflected,sky,(1.-smoothstep(19.,49.,dist))*smoothstep(.015,.185,reflected.y));
    float2 bent=clamp(uv+gradient*float2(.119,-.142)*saturate(depth*3.4),lake.zw,1.-lake.zw);
    if(waterDepth(bent)<p.pos.z)bent=uv;
    float3 bottom=shoreColor.SampleLevel(tile,bent,0).rgb;
    float path=min(6.,depth/max(.221,v.y));
    float3 transmission=exp(-path*float3(2.42,.954,.641)*lerp(2.65,.59,lake.y));
    float3 deep=palette(float3(.017,.286,.373),float3(.106,.212,.368),float3(.008,.081,.176));
    float3 pale=palette(float3(.127,.796,.692),float3(.763,.467,.343),float3(.045,.38,.552));
    float3 medium=lerp(pale,deep,smoothstep(.064,1.76,path));
    float caustic=1.-smoothstep(.01,.057,abs(chop-ripples));
    bottom*=.94+.277*caustic*farFade*amplitude;
    float3 scatter=lerp(medium,bottom,transmission*float3(.54,.683,.72)*(.427+.484*lake.y));
    float3 water=lerp(scatter,env,saturate(.134+.816*fresnel));
    float spark=pow(sun,475.)*(.33+1.686*smoothstep(.33,.785,ripples));
    float strand=depth+.026*(chop-.5)+.011*sin(phase*2.1+xz.x*.85);
    float foam=1.-smoothstep(.009,.047,abs(strand-.044));
    foam+=.68*(1.-smoothstep(.002,.021,abs(strand-.108)))*smoothstep(.41,.746,ripples);
    foam=saturate(foam*.82*farFade+crest*.93);
    float shadow=visibility(p.world,n,1.);
    water*=.758+.242*shadow;
    water+=tint*shadow*spark;
    water=lerp(water,palette(float3(.846,1,.97),float3(1,.857,.696),float3(.352,.766,.937)),foam);
    water=aerialPerspective(saturate(water),p.world,-v,dist);
    [branch] if(fogGrid.z>0)water=fogLighting(water,p.world);
    return float4(water,1);
}
)sh"
