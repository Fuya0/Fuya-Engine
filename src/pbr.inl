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
float4 pbrShade(Pixel p,float3 n,float3 v,float dist,float3 base,float3 q,int mat,float emission,float rough){
    float3 pos=p.world;
    if(mat==13&&dot(n,v)<0)n=-n; // two-sided cloth and imported open surfaces
    float metal=saturate(p.material.x);
    float ao=1;
    float3 edgeLight=0;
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
        edgeLight=base*(.06+.12*max(0.,dot(-n,SUN)));
    }
    float3 albedo=toLinear(saturate(base));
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
    float3 ambSky=palette(float3(.385,.587,.767),float3(.469,.427,.694),float3(.152,.266,.49));
    float3 bounce=palette(float3(.338,.264,.211),float3(.343,.192,.166),float3(.109,.115,.243));
    float3 ambient=lerp(bounce,ambSky,saturate(.53+.52*n.y));
    float3 R=reflect(-v,n);
    float3 envF=lerp(schlick(f0,nv),f0,rough*.79);
    float3 indirect=((1.-envF)*(1.-metal)*albedo*ambient+specEnv(R,rough)*envF*(1.-.73*rough))*ao;
    float rim=pow(1.-nv,3.);
    float3 glow=(albedo+base*.211)*max(0.,emission)+edgeLight;
    if(mat==12){glow*=.8;indirect*=.91;}
    float3 color=film(direct+indirect+.217*rim*accent+glow);
    color=lerp(color,float3(1,.89,.743),saturate(p.material.y)*.91);
    if(p.params.z>.5)color=lerp(color,float3(1,.719,.2),.207+rim*.79);
    float fog=1.-exp2(-max(0.,dist-rightRay.w)*.0177);
    if(mat==14)fog=max(fog,saturate(.25+dist*.007));
    float3 hazeColor=lerp(haze(),sunColor,.14*saturate(dot(SUN,-v)));
    color=lerp(color,hazeColor,saturate(fog));
    return float4(color,1);
}
)sh"
