// Shared panoramic backdrop for the air and the rippled lake. Everything
// is sampled on world directions so the horizon stays continuous at 360°.
R"sh(
float3 vapor(){
    return palette(float3(.665,.833,.92),float3(.957,.784,.648),float3(.101,.214,.427));
}
float3 keyDirection(){
    float3 axis=float3(SUN.x,0,SUN.z);
    if(dot(axis,axis)<1.e-4)axis=float3(-.4,0,.8);
    axis=normalize(axis);
    return normalize(axis+float3(0,lerp(.335,.232,saturate(THEME)),0));
}
)sh"
#include "atmosphere.inl"
R"sh(
float3 frontierSky(float3 d,bool mirror) {
    float3 light=keyDirection();
    float sun=saturate(dot(d,light)),nearSun=sun*sun;
    nearSun*=nearSun;nearSun*=nearSun;nearSun*=nearSun;
    float3 top=palette(float3(.051,.41,.768),float3(.185,.342,.553),float3(.008,.021,.116));
    float3 tint=palette(float3(1,.922,.675),float3(1,.681,.389),float3(.567,.825,1));
    float3 mist=vapor();
    float3 sky=lerp(top,mist,exp2(-max(0.,d.y)*6.15));
    float night=smoothstep(1.,2.,THEME);
    float2 dir=d.xz*rsqrt(max(.0001,dot(d.xz,d.xz)));
    float body;
    [branch] if(ATMOSPHERE){
        sky=clearSky(d,light);
        sky=cloudBanks(sky,d,light,sun,body);
    }else{
    float2 q=d.xz*(3.15/max(.112,d.y+.12))+EYE.xz*.0078+coarseUV.zw;
    float air=TIME*.011;
    float h=cloud(q*.725+float2(-air,air*.62));
    float wisps=noise(q*1.62+float2(-air*.59,.33)+h*.85);
    float crag=h+.252*(wisps-.53)+.083*(noise(q*5.3-air)-.5);
    float3 ivory=palette(float3(1,1,.971),float3(1,.759,.541),float3(.235,.372,.635));
    float3 undersky=palette(float3(.55,.684,.834),float3(.666,.336,.474),float3(.083,.146,.306));
    body=smoothstep(.499,.557,crag);
    float edge=1.-smoothstep(.0,.046,abs(crag-.546));
    float3 cloudTop=lerp(undersky,ivory,saturate(.07+.61*wisps+.34*nearSun+1.57*(crag-.5)));
    cloudTop+=ivory*edge*(.12+.26*nearSun);
    sky=lerp(sky,cloudTop,body*(1.-night*.57));
    }
    if(night>0.&& !mirror){
        // Stars flicker in clear sky. Narrow aurora pleats drift above the summits.
        float2 uv=(d.xz/(1.+abs(d.y)))*250.;
        float star=hash(floor(uv));
        sky+=night*step(.988,star)*pow(saturate(1.-length(frac(uv)-.5)*2),2)*
             (.79+.21*sin(star*5050+TIME*1.3))*(1.-body);
        float phase=TIME*.047;
        float base=.218+.18*noise(dir*6.1+phase)+.049*noise(dir*24.-phase);
        float band=d.y-base;
        float fade=smoothstep(-.047,.009,band)*exp2(-11*abs(band));
        float rays=.37+.57*noise(dir*134.+phase)+.19*noise(dir*370.-phase);
        sky+=night*lerp(float3(.021,.684,.512),float3(.216,.145,.668),saturate(band*7+.16))*fade*rays;
    }
    if(ATMOSPHERE){
        // Narrow sun disc surrounded by an extended, softer Mie halo.
        // Evaluate chord distance instead of acos for stability at noon.
        float3 chord=d-light;
        float r2=dot(chord,chord);
        float disc=1.-smoothstep(.000212,.000342,r2);
        float halo=.067*nearSun+.181*exp2(-29.*r2)+.322*exp2(-436.*r2);
        sky+=(halo*tint+disc*lerp(float3(1.13,1.07,.98),tint,night))*(1.-.989*body);
    }else{
        float starDisc=smoothstep(.9983,.99858,sun);
        sky+=tint*(.155*nearSun+.396*pow(nearSun,9)+.87*starDisc)*(1.-.61*body);
    }
    // Skip the mountain texture lookups when the ray is entirely above
    // their maximum possible silhouette. Clouds cover most of these rays.
    [branch] if(d.y<(FRONTIER ? .30 : .052)){
    // Low, layered fog. A second domain at a shifted longitude approximates
    // a signed ridge slope, separating sunlit faces from blue rock shadows.
    float3 ice=palette(float3(.934,.987,1),float3(1,.702,.55),float3(.317,.472,.724));
    float3 rock=palette(float3(.104,.296,.412),float3(.204,.247,.337),float3(.018,.042,.133));
    [unroll]for(int j=0;j<3;++j){
        float2 seed=dir*(5.2+j*3.13)+4.91*j+14.;
        float ridge=1.-abs(noise(seed)-.52)*1.81;
        float folds=noise(seed*4.43);
        float flecks=noise(seed*16.29);
        float height=.021-.055*j+(.195-.044*j)*ridge*ridge+.062*folds+.019*flecks;
        // A bounded level supplies its own horizon geometry. Keep distant
        // silhouettes low enough that authored landmarks remain visible.
        if(!FRONTIER)height=height*.32-.045;
        float delta=height-d.y;
        float fade=smoothstep(-.002,.001,delta);
        float side=noise(seed+dir.yx*.143)-noise(seed);
        float face=saturate(.39+side*4.4+.46*(folds-.45));
        float snow=smoothstep(.14,.176,d.y+.038*flecks+.021*folds-.07*delta);
        float3 relief=lerp(rock,ice,saturate(snow*(.37+.47*face)+.16*face));
        float haze=.644-.208*j+.298*saturate(delta*6.22);
        if(ATMOSPHERE){
            haze=saturate(haze+.086*weather.z);
            relief*=1.-.128*(1.-face);
        }
        sky=lerp(sky,lerp(relief,mist,haze),fade);
    }
    }
    sky+=tint*nearSun*(.043+.115*exp2(-19*abs(d.y-.064)))*(1.-.76*body);
    return lerp(sky,mist,smoothstep(.026,.216,-d.y));
}

// Leaves, bark and stones share a cheap wrapped diffuse response. This
// path has no material texture fetches or metallic specular BRDF.
float4 grove(Pixel p,float3 n,float3 v,float dist,int mat){
    float3 base=p.base.rgb;
    float3 pos=p.world;
    float3 q=p.local;
    float3 light=palette(float3(1,.917,.613),float3(1,.627,.343),float3(.172,.351,.657));
    float3 amber=palette(float3(.235,.206,.059),float3(.274,.128,.024),float3(.027,.097,.116));
    float3 ambient=palette(float3(.594,.776,.877),float3(.687,.597,.738),float3(.276,.412,.661));
    float rim=1.-saturate(dot(n,v));
    float nl=saturate(dot(n,SUN));
    float shadows=visibility(pos,n,nl);
    float3 glow=0.;
    if(mat==19){
        // Spruce whorls catch sunlight along the lower edge of each bough.
        float2 uv=q.xz*2.42+q.y*float2(.73,.89);
        float variation=noise(uv*3.73);
        float fringe=noise(uv*8.2);
        float branch=frac(.18+q.y*3.78+variation*.28+fringe*.09);
        float trim=1.-smoothstep(.02,.233,branch);
        float tip=saturate(.53+q.y);
        float fine=1.-smoothstep(22.,61.,dist);
        float shade=(.836+.29*tip+.184*(variation-.5))*(.82+.25*branch);
        base*=shade;
        base.g+=.042*tip;
        float translucency=.19*max(0.,dot(-n,SUN));
        nl=saturate(.132+.84*nl+translucency);
        glow+=amber*(rim*rim*.41+.93*tip*tip+trim*(.26+.27*fringe)*fine);
        glow+=.26*ambient*base*rim;
        ambient*=.714+.274*tip;
    }else if(mat==20){
        float u=q.x+q.z;
        base*=.613+.28*(q.y+.5)+.247*noise(float2(u*13.,q.y*2.6));
    }else{
        float grain=noise(pos.xz*1.67);
        float moss=smoothstep(.472,.822,grain*.624+.423*n.y);
        base=lerp(base,float3(.347,.62,.302),moss*.52);
        glow+=base*p.params.x;
    }
    [branch] if(transport.x>.5)ambient=probeLighting(pos,n,ambient);
    float3 color=base*(ambient+light*sunLight.w*nl*.676*shadows)+glow;
    float3 result=saturate(color);
    if(ATMOSPHERE)result=lerp(aerialPerspective(result,pos,-v,dist),vapor(),.79*p.params.w);
    else{
        float fog=1.-exp2(-max(0.,dist-rightRay.w)*.017);
        result=lerp(result,vapor(),lerp(fog,.86,p.params.w));
    }
    [branch] if(fogGrid.z>0)result=fogLighting(result,pos);
    return float4(result,1);
}
float4 shallows(Pixel p):SV_TARGET {
    float3 v=EYE-p.world;
    float dist=length(v);
    v=normalize(v);
    float2 uv=p.world.xz;
    float depth=max(0.,p.uvPaint.z);
    float2 flow=TIME*float2(.047,-.138);
    float a=noise(uv*float2(.52,1.873)+flow);
    float b=noise(uv*float2(1.53,3.121)-1.7*flow+a*.53);
    float weight=1.-smoothstep(17.,125.,dist);
    float farWave=1.-smoothstep(.11,1.34,max(fwidth(uv.x),fwidth(uv.y)));
    float3 n=normalize(float3((a-.5)*.06,.99,(b-.5)*.096)*float3(weight,1,weight*farWave));
    float3 ray=reflect(-v,n);
    float fresnel=pow(1.-saturate(dot(v,n)),3);
    float3 hue=palette(float3(.025,.376,.486),float3(.152,.236,.458),float3(.008,.117,.257));
    float3 clear=palette(float3(.297,.886,.756),float3(.848,.574,.439),float3(.076,.526,.66));
    float3 water=lerp(clear,hue,smoothstep(0.,.533,depth+.17*(a-.5)));
    float3 color=lerp(water,frontierSky(ray,true),.115+.52*fresnel);
    float sun=saturate(dot(ray,keyDirection()));
    float spec=pow(sun,179.)*(.22+.93*smoothstep(.568,.735,b)*farWave);
    color+=spec*palette(float3(1,.963,.798),float3(1,.581,.253),float3(.542,.744,1));
    float beach=depth+.013*sin(TIME*1.7+uv.x*.41)+.034*(a-.5);
    float foam=1.-smoothstep(.005,.021,abs(beach-.046));
    foam+=.61*(1.-smoothstep(.003,.014,abs(beach-.083)))*smoothstep(.46,.627,b);
    color=lerp(color,float3(.853,1.,.952),saturate(foam*.84)*weight);
    color*=.66+.34*visibility(p.world,n,1.);
    float fog=1.-exp2(-max(0.,dist-rightRay.w)*.0086);
    color=lerp(color,vapor(),fog);
    [branch] if(fogGrid.z>0)color=fogLighting(color,p.world);
    return float4(color,1);
}
)sh"
