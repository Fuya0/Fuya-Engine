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
    float3 mol=float3(.049,.114,.248)*airMass(d.y,.008);
    float aero=.0133*weather.x*airMass(d.y,.027);
    float3 absorb=mol+aero;
    float3 light=palette(float3(1.28,1.165,1.134),float3(1.41,.916,.524),float3(.069,.126,.315));
    float3 scatter=(1.-exp(-absorb))*(mol*ray+aero*miePhase(mu,.765)*.38)/absorb;
    float3 ambient=palette(float3(.008,.086,.229),float3(.031,.066,.143),float3(.002,.006,.037));
    float3 sky=light*scatter+ambient;
    sky=sqrt(sky/(.655+sky));
    float3 zenith=palette(float3(.059,.385,.733),float3(.089,.261,.467),float3(.013,.039,.145));
    float haze=saturate((weather.x-1.)*.143);
    float altitude=max(d.y,0.);
    float blue=smoothstep(.025,.45+.24*haze,altitude);
    sky=lerp(sky,zenith,blue*(.824-.288*saturate(mu)));
    // Grazing paths gather low warm aerosols. The opposite horizon keeps
    // a colder belt at dusk. Do this before the clouds so their cores can
    // occlude the solar aureole without painting over the foreground.
    float3 belt=palette(float3(.905,.918,.924),float3(1.,.665,.424),float3(.092,.174,.342));
    float glow=saturate(.5+.5*mu);
    float layer=exp2(-abs(altitude-.085)*(11.-4.*haze));
    sky=lerp(sky,belt,layer*(.31+.52*glow*glow));
    return lerp(vapor(),sky,smoothstep(-.054,.059,d.y));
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
// Project onto a curved cloud deck instead of crossing widely separated
// planes at grazing angles. The reciprocal is the sphere intersection in
// units of layer altitude. Its finite horizon keeps small features stable.
float3 cloudBanks(float3 sky,float3 d,float3 key,float mu,out float alpha){
    alpha=0.;
    float cover=weather.y;
    [branch] if(d.y<.001||cover<.004||EYE.y>=178.)return sky;
    float radius=2./(d.y+sqrt(d.y*d.y+.045));
    float lower=max(EYE.y,98.);
    float thickness=178.-lower;
    float depth=(lower+.5*thickness-EYE.y)*radius;
    float2 wind=weather.w*TIME*float2(.00069,-.00047);
    float2 drift=EYE.xz*.00133+airUV.zw;
    float2 plane=(d.xz*(.00133*depth)+drift+wind)*1.25;
    float3 q=float3(plane.x+.84,.51,plane.y+.928);
    float horizon=smoothstep(.002,.127,d.y)*smoothstep(.0,.133,cover)*saturate(thickness*.04);
    float3 light=palette(float3(1.,.986,.943),float3(1.,.814,.63),float3(.251,.386,.591));
    float3 shade=palette(float3(.453,.559,.70),float3(.355,.353,.435),float3(.044,.086,.181));
    float forward=saturate(.086*miePhase(mu,.614));
    // Wind-sheared high ice. Two octaves of the same periodic volume
    // provide streaks and breakup without a second weather texture.
    float3 high=float3(plane.y*5.+.29,.66+wind.x,plane.x*1.52+wind.y);
    float2 ice=cloudVolume.SampleLevel(tile,high,0);
    float cirrus=smoothstep(.46,.826,ice.x+.23*(ice.y-.5)+.266*(cover-.4));
    float veil=cirrus*horizon*(.26+.21*forward);
    sky=lerp(sky,light,veil);
    // The first two sampling scales combine six correlated octaves. Fade
    // micro erosion out towards the horizon to avoid subpixel scintillation.
    float2 bank=cloudVolume.SampleLevel(tile,q,0);
    float2 detail=cloudVolume.SampleLevel(tile,q*4.08+float3(.14,.7,.22),0);
    float threshold=.805-.776*cover;
    float raw=bank.x+.34*(bank.y-.5)+.20*(detail.y-.5)-threshold;
    [branch] if(raw<-.095){alpha=.45*veil;return sky;}
    float micro=cloudVolume.SampleLevel(tile,q*12.+float3(.12,.31,.53),0).y;
    raw+=.10*(micro-.5)*smoothstep(.077,.304,d.y);
    float core=smoothstep(-.043,.196,raw);
    float density=max(0.,raw+.042);
    float optical=density*(6.+1.52*radius);
    float body=horizon*(1.-exp2(-optical))*smoothstep(-.042,.033,raw);
    // Integrate sunlight transmittance through nearby billows. A short
    // probe preserves fine side lighting, the long one shades broad cores.
    float3 toward=key*float3(.039,.092,.039);
    float2 nearHit=cloudVolume.SampleLevel(tile,q+toward,0);
    float nearDepth=max(0.,nearHit.x+.34*(nearHit.y-.5)-threshold+.025);
    float farDepth=max(0.,cloudVolume.SampleLevel(tile,q+toward*3.,0).x-threshold);
    float direct=exp2(-6.4*nearDepth-3.1*farDepth);
    float rim=saturate(.52+3.6*(density-nearDepth)+.95*(detail.x-.5));
    float lit=saturate(.10+.57*direct+.31*rim-.125*core+.113*(bank.y-.5));
    float3 energy=lerp(shade,light,lit);
    energy+=light*((.089+.46*forward)*direct*(1.-.7*core)+.094*forward);
    energy=lerp(energy,vapor(),.31*(1.-smoothstep(.046,.241,d.y)));
    alpha=body+.45*veil*(1.-body);
    return lerp(sky,energy,body);
}
)sh"
