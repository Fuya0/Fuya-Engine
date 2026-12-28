// This literal is concatenated into the common D3D11 shader program.
R"sh(
float3 film(float3 x){
    // Smooth highlight roll-off followed by linear-to-sRGB conversion.
    float3 t=max(0.,x-.002);
    t=saturate((t*(1.94*t+.12))/(t*(1.71*t+.56)+.155));
    return lerp(12.92*t,1.055*pow(max(t,.000001),1./2.4)-.055,step(.0031308,t));
}
float3 toLinear(float3 s){
    return lerp(s/12.92,pow(max(0.,(s+.055)/1.055),2.4),step(.04045,s));
}
)sh"
#include "live_material.inl"
#include "complexion.inl"
R"sh(
float3 schlick(float3 f0,float cosine){
    float r=saturate(1-cosine);
    return f0+(1-f0)*(r*r*r*r*r);
}
float masking(float cosine,float k){
    return cosine/max(.0001,cosine*(1-k)+k);
}
float3 specEnv(float3 reflection,float rough){
    // A blurred, analytical sky probe, including the brighter horizontal band.
    float3 high=palette(float3(.26,.53,.95),float3(.32,.22,.64),float3(.047,.112,.246));
    float3 low=palette(float3(.285,.234,.153),float3(.216,.11,.098),float3(.079,.067,.105));
    float3 env=lerp(low,high,smoothstep(-.2-rough,.43+rough,reflection.y));
    float stripe=1-smoothstep(.12,.23+rough,abs(reflection.y-.17));
    env+=toLinear(haze())*stripe*(1.38-.68*rough);
    float bank=dot(reflection,normalize(float3(.63,.48,.67)));
    env+=float3(1,.941,.771)*pow(saturate(bank),lerp(42.,2.,rough))*(2.-rough);
    return env;
}
// Data maps are linear, albedo and emissive maps use hardware sRGB decoding.
// Build the tangent frame from the actual (possibly skinned) surface, preserving
// the orientation of mirrored UV islands and guarding degenerate triangles.
float3 tangentNormal(float3 p,float2 uv,float3 n,float3 t){
    float3 u=ddx(p),v=ddy(p);
    float2 a=ddx(uv),b=ddy(uv);
    float det=a.x*b.y-a.y*b.x;
    float3 tangent=(u*b.y-v*a.y)*sign(det);
    float3 bitangent=(-u*b.x+v*a.x)*sign(det);
    tangent-=dot(tangent,n)*n;
    if(dot(tangent,tangent)<1e-20)return n;
    tangent=normalize(tangent);
    float3 ortho=cross(n,tangent);
    ortho*=sign(dot(ortho,bitangent));
    return normalize(n*max(.001,t.z)+normalScale*(tangent*t.x+ortho*t.y));
}
float3 lightSum(float3 p,float3 n,float3 v,float3 albedo,float metal,float nv,float3 f0,float a2,float k){
    float3 total=0;
    // Outside the grid and for small scenes use the original full list.
    uint4 indices=uint4(0x76543210u,0xfedcba98u,uint(scene.x),0);
    float2 cell=(p.xz-contactOrigin.xy+104.)*.25;
    [branch] if(VALLEY&&scene.x>=4&&all(cell>=0)&&all(cell<64))
        indices=lightTiles.Load(int3(cell,0));
    [loop] for(uint j=0;j<indices.z;++j){
        uint i=((j<8?indices.x:indices.y)>>(4*(j%8)))&15;
        PointLight lamp=lights[i];
        float3 delta=lamp.centrePower.xyz-p;
        float d2=dot(delta,delta),x=d2*lamp.rgbInvRange2.w;
        if(x>=1.)continue;
        float3 l=delta*rsqrt(max(.001,d2));
        float cosA=lamp.axisCone.w;
        float cone=cosA<0.?1.:smoothstep(cosA,lerp(cosA,1.,.38),-dot(l,lamp.axisCone.xyz));
        float nl=saturate(dot(n,l));
        if(nl*cone<.0001)continue;
        float weight=saturate(1.-x*x);
        float irradiance=lamp.centrePower.w*cone*weight*weight/(.584+d2);
        float3 h=l+v;
        h*=rsqrt(max(.00001,dot(h,h)));
        float nh=saturate(dot(n,h)),vh=saturate(dot(v,h));
        float3 F=schlick(f0,vh);
        float den=nh*nh*(a2-1)+1;
        float D=a2/max(.00000005,3.14159265*den*den);
        float3 spec=D*masking(nl,k)*masking(nv,k)*F/max(.00001,4*nl*nv);
        total+=(spec+(1.-F)*(1.-metal)*albedo*.318309886)*nl*lamp.rgbInvRange2.rgb*irradiance;
    }
    return total;
}
float4 shadeMaterial(Pixel p,float3 n,float3 v,float dist,float3 base,float3 q,int mat,float emission,float rough,bool alphaTest,bool live){
    float3 pos=p.world;
    if(mat==13&&dot(n,v)<0)n=-n; // two-sided cloth and imported open surfaces
    float metal=mat==18?0.:saturate(p.material.x);
    float ao=1;
    float3 edgeLight=0;
    float contact=0;
    float3 accent=palette(float3(.403,.774,1),float3(.898,.65,.99),float3(.35,.82,1));
    float3 sunColor=palette(float3(1,.885,.672),float3(1,.532,.245),float3(.675,.778,1.16));
    [branch] if(mat==10||mat==11||mat==12){
        // Triplanar dominant-axis mapping for cut flagstones, masonry and wood.
        float3 an=abs(n);
        float2 uv=an.y>.65?pos.xz:float2(an.x>an.z?pos.z:pos.x,pos.y);
        float grain=noise(uv*29.1)-.5;
        float flecks=noise(uv*6.1)-.5;
        float wash=noise(uv*.79+flecks*.087);
        if(mat!=12){
            float2 cell=mat==10?uv*float2(.775,.777):uv*float2(.857,1.59);
            if(mat==11&&an.y<.65)cell.x+=.5*fmod(abs(floor(cell.y)),2.);
            cell+=float2(flecks,grain)*.015;
            float variant=hash(floor(cell));
            float2 f=frac(cell);
            float2 aa=min(.24,max(.002,fwidth(uv)));
            float2 seam=min(f,1.-f);
            float2 cut=smoothstep(.001,.011+aa*.48,seam);
            float joint=1.-min(cut.x,cut.y);
            float2 bevel=1.-smoothstep(.004,.042+aa*.76,f);
            float2 indent=1.-smoothstep(.004,.049+aa*.76,1.-f);
            float shade=1.+.16*(max(bevel.x,bevel.y)-max(indent.x,indent.y))-.25*joint;
            float2 rim=.5-abs(q.xz);
            float outside=1.-smoothstep(.013,.158,min(rim.x,rim.y));
            float damp=mat==10?.475*outside+.27*smoothstep(2.15,4.39,abs(pos.x)): .33*smoothstep(.25,.5,q.y)+.239*smoothstep(.35,.5,-q.y);
            float moss=smoothstep(.705,.867,wash*.68+damp+.19*flecks+.128*grain+.16*joint);
            float3 leaf=lerp(float3(.112,.252,.114),float3(.443,.629,.199),wash);
            base=base*(.818+.168*variant+.093*wash+.112*flecks+.074*grain);
            base=lerp(base,leaf,moss*.934)*shade;
            if(mat==10&&n.y>.6){
                // Bronze insets mark the runway down the centre.
                float w=abs(pos.x);
                float rail=1-smoothstep(.008,.025+aa.x,abs(w-1.9));
                float notch=abs(abs(frac(pos.y+pos.z*.385)-.5)+w*.385-.327);
                float ornament=1.-smoothstep(.009,.021+aa.y*.3,notch);
                float engrave=max(rail*.92,ornament*.39)*(1-moss);
                base=lerp(base,float3(.825,.58,.253),engrave);
                metal=max(metal,.8*engrave);
            }
            ao=1-.25*joint;
            // Screen-space bump gradient of pores and weathered cuts.
            float height=(.24*grain+.46*flecks+.4*wash-.85*joint)*.006;
            float3 a=ddx(pos),b=ddy(pos),d1=cross(b,n),d2=cross(n,a);
            float det=dot(a,d1);
            float3 slope=ddx(height)*d1+ddy(height)*d2;
            n=normalize(n-slope*sign(det)/max(.00001,abs(det)));
            rough=saturate(rough+.129*flecks+.14*moss);
        }else{
            float2 plank=float2(uv.x*3.4,uv.y*1.78);
            float streak=noise(float2(plank.x*7+flecks*.65,plank.y));
            float groove=1.-smoothstep(.009,.042,abs(frac(plank.x)-.5));
            base*=.846+.19*streak+.14*hash(floor(plank.x).xx)+.07*grain-.27*groove;
        }
    }else if(mat==4){
        edgeLight=base*(.26+.5*saturate(q.y));
        metal=.51;
        rough=.15;
    }else if(mat==6){
        base=lerp(base,float3(1,.62,.166),smoothstep(.44,.54,frac((pos.x+pos.z)*.86))*.75);
    }else if(mat==15){
        // Lit grass and leaves.
        n=normalize(n+float3(0,.83,0));
        base*=.87+.27*q.y;
        edgeLight=base*(.06+.12*max(0.,dot(-n,SUN)))*lerp(1.,.32,smoothstep(1.,2.,THEME));
    }
    float3 albedo=toLinear(saturate(base));
    float3 emissive=(albedo+base*.211)*max(0.,emission);
    float2 uv=p.uvPaint.xy*repeatUV;
    [branch] if(live){
        if(alphaTest&&(flags&1))clip(albedoTex.Sample(tile,uv).a-alphaCutoff);
        liveSurface(p,v,n,albedo,rough,metal,ao,emissive);
        edgeLight=0;
    }else if(mat==18){
        // Hand-painted rock weight plus automatic steep-face coverage. The
        // irregular stone edge breaks up the grid at the width of a footstep.
        float2 atlas=pos.xz*.246;
        // Fade sub-pixel gravel to the mean. Noise otherwise shimmers as
        // the camera follows the hero on a shallow slope.
        float fidelity=1.-smoothstep(.048,.21,max(fwidth(pos.x),fwidth(pos.z)));
        float fine=lerp(.5,noise(pos.xz*14.7+detailUV.xy),fidelity);
        float low=noise(pos.xz*.317+coarseUV.xy);
        float wash=noise(pos.xz*1.953+detailUV.zw);
        float ramp=smoothstep(.62,.965,n.y);
        float mask=smoothstep(.12,.89,p.uvPaint.z+(wash-.5)*.32+(fine-.5)*.16);
        float rockWeight=1.-ramp*(1.-mask);
        float3 grass=lerp(float3(.071,.168,.046),float3(.285,.464,.088),wash*.34+low*.66);
        float3 rock=float3(.475,.336,.209);
        if(flags&1)grass=albedoTex.Sample(tile,atlas+groundUV.xy).rgb;
        if(flags&2)rock=normalTex.Sample(tile,atlas*1.28+groundUV.zw).rgb;
        float meadow=smoothstep(.18,.794,.77*low+.23*wash);
        grass*=lerp(float3(.31,.617,.811),float3(1.39,1.053,.533),meadow);
        float detail=.789+.25*fine+.14*wash;
        float crack=smoothstep(.83,.958,fine*.69+wash*.31);
        albedo=lerp(grass,rock*(.928+.128*low-.19*crack),rockWeight)*detail;
        rough=.89-.15*rockWeight;
        ao=1.-.11*rockWeight-.12*(1-ramp);
        float2 uvGround=(pos.xz-contactOrigin.xy)*contactOrigin.z;
        float2 border=abs(uvGround-.5);
        contact=contactAO.SampleLevel(tile,uvGround,0).r*(1.-smoothstep(.39,.492,max(border.x,border.y)));
        if(FRONTIER){
            // Cohesive meadow patches across cell boundaries. Sparse sunlit
            // tips break up the transition from actual blades to the slope.
            float field=noise(pos.xz*.061+fieldUV.xy+float2(19,13));
            float fleck=smoothstep(.692,.854,fine)*meadow*fidelity;
            float3 grade=lerp(float3(.623,.93,1.238),float3(1.26,1.157,.777),field);
            albedo*=lerp(grade+fleck*float3(.64,.29,.076),1.,rockWeight);
            float lichen=smoothstep(.36,.83,wash+.18*(fine-.5));
            albedo*=1.-.27*lichen*rockWeight*(1.-mask);
        }
        float bump=.008*(fine-.5)+.042*(wash-.5);
        float3 x=ddx(pos),y=ddy(pos),d1=cross(y,n),d2=cross(n,x);
        float det=dot(x,d1);
        n=normalize(n-sign(det)*(ddx(bump)*d1+ddy(bump)*d2)/max(.00001,abs(det)));
    }else if(flags!=0){
        if(flags&1){
            float4 texel=modelBase(uv);
            if(alphaTest)clip(texel.a-alphaCutoff);
            albedo*=texel.rgb;
        }
        if(flags&2)n=tangentNormal(pos,uv,n,normalTex.Sample(tile,uv).xyz*2.-1.);
        if(flags&4){
            float2 mr=metalRoughTex.Sample(tile,uv).bg;
            metal*=mr.x;rough*=mr.y;
        }
        if(flags&8)ao*=lerp(1.,aoTex.Sample(tile,uv).r,occlusionStrength);
        if(flags&16)emissive=emissiveTex.Sample(tile,uv).rgb*max(0.,emission);
    }
    int finish=mat==13&&!live?int(round(p.uvPaint.z)):0;
    [branch] if(finish>0)surfaceDetail(finish,p.uvPaint.xy,pos,dist,n,albedo,rough,ao);
    rough=clamp(rough,.065,1.);
    float nl=saturate(dot(n,SUN)),nv=clamp(dot(n,v),.001,1.);
    float3 halfDir=SUN+v;
    halfDir*=rsqrt(max(.00001,dot(halfDir,halfDir)));
    float nh=saturate(dot(n,halfDir)),vh=saturate(dot(v,halfDir));
    float shadow=mat==14?1:visibility(pos,n,nl);
    // Cook-Torrance direct response: Trowbridge-Reitz GGX distribution,
    // Schlick Fresnel and Smith masking/shadowing in linear RGB.
    float3 f0=lerp(.04,albedo,metal);
    float3 F=schlick(f0,vh);
    float a=rough*rough;
    float a2=a*a;
    float denom=nh*nh*(a2-1)+1;
    float D=a2/max(.00000005,3.14159265*denom*denom);
    float k=(rough+1)*(rough+1)*.125;
    float G=masking(nl,k)*masking(nv,k);
    float3 spec=D*G*F/max(.00001,4*nl*nv);
    float3 diffuse=(1.-F)*(1.-metal)*albedo*.318309886;
    float3 direct=(diffuse+spec)*nl*shadow*sunColor*sunLight.w*2.44;
    [branch] if(finish>0)direct+=fibreLight(finish,n,v,albedo,sunColor,sunLight.w,shadow,nl,nv);
    if(VALLEY){
        // The shadow of moving cloud banks is anchored to world coordinates,
        // with a cool lunar key for the final pass through the valley.
        float wave=noise((pos.xz-pos.y*SUN.xz)*.047+fieldUV.zw+float2(.021,-.014)*TIME);
        direct*=lerp(.44,1.15,smoothstep(.19,.685,wave));
        direct*=palette(float3(1.08,1,.91),float3(1.09,.927,.768),float3(.15,.284,.635));
    }
    if(scene.x>0)direct+=lightSum(pos,n,v,albedo,metal,nv,f0,a2,k);
    float3 ambSky=palette(float3(.385,.587,.767),float3(.469,.427,.694),float3(.152,.266,.49));
    float3 bounce=palette(float3(.338,.264,.211),float3(.343,.192,.166),float3(.109,.115,.243));
    float3 ambient=lerp(bounce,ambSky,saturate(.53+.52*n.y));
    [branch] if(transport.x>.5)ambient=probeLighting(pos,n,ambient);
    float3 R=reflect(-v,n);
    float3 envF=lerp(schlick(f0,nv),f0,rough*.79);
    float3 env=specEnv(R,rough);
    [branch] if(rayConfig.w>0)env=reflectedScene(pos,n,R,env,rough,metal,dist);
    float3 indirect=((1.-envF)*(1.-metal)*albedo*ambient+env*envF*(1.-.73*rough))*ao;
    float rim=pow(1.-nv,3.);
    float3 glow=emissive+edgeLight;
    if(mat==12){glow*=.8;indirect*=.91;}
    if(VALLEY){
        indirect*=palette(float3(.492,.725,.89),float3(.69,.65,.92),float3(.52,.64,.948));
        // Thin sky-colour contour on the character only, so grazing ground
        // angles don't brighten the whole trail.
        rim*=mat==13?1.21:(mat==18?.02:.368);
    }
    if(finish>0)rim*=.16;
    float3 color=film(direct*(1.-.72*contact)+indirect*(1.-contact)+.217*rim*accent+glow);
    color=lerp(color,float3(1,.89,.743),saturate(p.material.y)*.91);
    if(p.params.z>.5)color=lerp(color,float3(1,.719,.2),.207+rim*.79);
    float fog=1.-exp2(-max(0.,dist-rightRay.w)*.0177);
    if(VALLEY){
        float layer=1.-smoothstep(-1.,12.,pos.y-EYE.y);
        fog=1.-exp2(-max(0.,dist-rightRay.w)*(.0076+layer*.0064));
        float3 lum=dot(color,float3(.2126,.7152,.0722)).xxx;
        color=lerp(lum,color,1.09);
        color=saturate((color-.424)*1.13+.418);
    }
    float3 finalColor=color;
    if(FRONTIER){
#ifdef ATMOSPHERE
        if(ATMOSPHERE)finalColor=aerialPerspective(color,pos,-v,dist);
        else
#endif
        {
            float layer=1.-smoothstep(-4.,14.,pos.y-EYE.y);
            float path=max(0.,dist-rightRay.w);
            fog=1.-exp2(-path*(.0057+.0059*layer));
            float silver=pow(saturate(dot(-v,keyDirection())),12.);
            float3 air=lerp(vapor(),sunColor,.224*silver);
            if(mat==13)color+=float3(.147,.102,.07)*rim*silver;
            finalColor=lerp(color,air,fog);
        }
    }else{
        if(mat==14)fog=max(fog,saturate(.25+dist*.007));
        float3 hazeColor=lerp(haze(),sunColor,.14*saturate(dot(SUN,-v)));
        finalColor=lerp(color,hazeColor,saturate(fog));
    }
    [branch] if(fogGrid.z>0)finalColor=fogLighting(finalColor,pos);
    return float4(finalColor,1);
}
float4 pbrShade(Pixel p,float3 n,float3 v,float dist,float3 base,float3 q,int mat,float emission,float rough,bool alphaTest){
    return shadeMaterial(p,n,v,dist,base,q,mat,emission,rough,alphaTest,false);
}
float4 graphPS(Pixel p):SV_TARGET{
    float3 v=EYE-p.world;
    return shadeMaterial(p,normalize(p.norm),normalize(v),length(v),p.base.rgb,p.local,
                         (int)p.base.a,p.params.x,p.params.y,alphaCutoff>0,true);
}
)sh"
