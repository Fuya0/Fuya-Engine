// Optical depths use an exponential atmosphere with finite optical mass
// at the horizon. The sun and moon have separate radiance palettes.
R"sh(
Texture3D<float2> cloudVolume : register(t10);
float airMass(float elevation,float curve){
    float y=max(elevation,.0);
    return 2./(sqrt(y*y+curve)+y);
}
float miePhase(float mu,float g){
    float r=max(.015,1.+g*g-2.*g*mu);
    return (1.-g*g)*rsqrt(r)/r;
}
float3 clearSky(float3 d,float3 key){
    float mu=clamp(dot(d,key),-1.,1.);
    float ray=.75*(1.+mu*mu);
    float phase=miePhase(mu,.765);
    float3 mol=float3(.049,.114,.248)*airMass(d.y,.008);
    float aero=.0133*weather.x*airMass(d.y,.027);
    float3 absorb=mol+aero;
    float3 light=palette(float3(1.28,1.165,1.134),float3(1.6,.694,.316),float3(.069,.126,.315));
    float3 scatter=(1.-exp(-absorb))*(mol*ray+aero*phase*.38)/absorb;
    float3 ambient=palette(float3(.008,.086,.229),float3(.052,.023,.169),float3(.002,.006,.037));
    float3 sky=light*scatter+ambient;
    sky=sqrt(sky/(.655+sky));
    float3 gradient=palette(float3(.078,.446,.78),float3(.237,.123,.474),float3(.013,.039,.145));
    sky=lerp(sky,gradient,(1.-saturate(mu)*.47)*smoothstep(0.,.52,d.y)*.81);
    return lerp(vapor(),sky,smoothstep(-.11,.056,d.y));
}
float3 aerialPerspective(float3 color,float3 pos,float3 direction,float distance){
    // Closed-form integral of exponential density along the ray. The short
    // series avoids cancellation for nearly horizontal rays.
    float travel=max(.0,distance-rightRay.w);
    float dy=clamp((pos.y-EYE.y)*.042,-4.,4.);
    float H=abs(dy)<.025?1.-.5*dy:(1.-exp(-dy))/dy;
    float local=exp(-clamp(EYE.y*.031,-1.,4.));
    float optical=travel*weather.z*(.0021+.0046*local*H);
    float3 extinction=exp(-optical*(float3(.831,.964,1.162)+weather.x*.047));
    float alignment=dot(direction,keyDirection());
    float3 scatter=vapor()+min(.42,miePhase(alignment,.76)*weather.x*.007)*
        palette(float3(.992,.895,.617),float3(1.,.522,.239),float3(.288,.433,.86));
    return lerp(scatter,color,extinction);
}
float billow(float3 uvw,float h,float cover){
    float2 layer=cloudVolume.SampleLevel(tile,uvw,0);
    float erode=cloudVolume.SampleLevel(tile,uvw*2.11+float3(.13,.29,.87),0).y;
    float shell=smoothstep(.0,.16,h)*(1.-smoothstep(.46,1.03,h));
    float density=layer.x+.239*(layer.y-.5)+.139*(erode-.5)-.859+.638*cover-(1.-shell)*.34;
    return saturate(density*5.)*shell;
}
float3 cloudBanks(float3 sky,float3 d,float3 key,float mu,out float alpha){
    alpha=0;
    if(d.y<-.02||weather.y<.004||EYE.y>=178)return sky;
    float lower=max(0.,98.-EYE.y);
    float height=min(80.,178.-EYE.y);
    float path=max(.098,d.y);
    float stepLength=height/(8.*path);
    float3 uvw=(EYE+d*((lower+height/16.)/path))*float3(.00133,.00215,.00133);
    uvw.xz+=airUV.zw+weather.w*TIME*float2(.00069,-.00047);
    float3 stepUVW=d*stepLength*float3(.00133,.00215,.00133);
    float3 top=palette(float3(1,1,.982),float3(1,.763,.566),float3(.27,.417,.647));
    float3 base=palette(float3(.523,.689,.862),float3(.458,.259,.491),float3(.059,.113,.26));
    float forward=min(1.,miePhase(mu,.632)*.114);
    float3 energy=0;
    float trans=1.;
    // Integrate front-to-back and probe toward the key for self-shadow.
    // The phase is fixed in world space: no temporal dithering on thin crests.
    [loop]for(int i=0;i<8;++i){
        float h=(i+.5)*height/640.+max(.0,EYE.y-98.)/80.;
        float density=billow(uvw,h,weather.y);
        if(density>.003){
            float shadow=billow(uvw+key*float3(.043,.069,.043),saturate(h+key.y*.4),weather.y);
            float direct=exp2(-2.17*shadow);
            float amount=1.-exp(-density*stepLength*.066);
            float3 illumination=lerp(base,top,saturate(.134+.42*h+.64*direct));
            illumination+=top*forward*(.391*direct+.125*(1.-density));
            energy+=illumination*(trans*amount);
            trans*=1.-amount;
            if(trans<.017)break;
        }
        uvw+=stepUVW;
    }
    float horizon=smoothstep(.003,.131,d.y)*smoothstep(.0,.106,weather.y);
    alpha=(1.-trans)*horizon;
    return sky*(1.-alpha)+energy*horizon;
}
)sh"
