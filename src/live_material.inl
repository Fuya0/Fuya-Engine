// The graph entry is independent of the ordinary PBR shaders. D3DCompile
// eliminates this program and its constant buffer from the legacy entries.
R"sh(
cbuffer LiveMaterial : register(b2){
    uint4 liveChannels;     // albedo, height, roughness, metallic
    uint4 liveExtra;        // occlusion, emission, instruction count, reserved
    float4 liveFactors;     // depth, roughness, metallic, UV repeat
    float4 liveFallback;    // base colour, emission power
    uint4 liveCode[48];     // low byte = SurfaceOp, next byte = frequency, then A / B / C
    float4 liveValues[48];  // RGB and scalar
};
float graphScalar(float3 rgb){return dot(rgb,float3(.2126,.7152,.0722));}
float graphHash(uint2 ij,uint period){
    ij%=period;
    uint h=ij.x*0x27d4eb2du+ij.y*0x165667b1u;
    uint t=(h^(h>>16))*0x85ebca6bu;
    return float((t^(t>>15))&65535u)/65535.;
}
float graphNoise(float2 xy,uint period){
    float2 f=frac(xy);f=f*f*(3-2*f);
    uint2 ij=uint2(floor(xy));
    return lerp(lerp(graphHash(ij,period),graphHash(ij+uint2(1,0),period),f.x),
                lerp(graphHash(ij+uint2(0,1),period),graphHash(ij+uint2(1,1),period),f.x),f.y);
}
float graphPattern(uint op,float2 uv,uint freq,float amount){
    const float tau=6.28318530718;
    float2 xy=uv*freq;
    float x=xy.x,y=xy.y;
    float pattern=0;
    if(op==3){
        float warp=.22*sin(tau*(2*x+y))+.12*cos(tau*(x-3*y));
        float vein=abs(sin(tau*(x+warp))+.65*cos(tau*(y+warp)));
        pattern=.15*graphNoise(xy*8,freq*8)+.85*saturate(1-vein/(.035+.55*amount));
    }else if(op==4){
        float bx=x+.5*floor(y*2);
        float grout=min(abs(sin(tau*.5*bx)),abs(sin(tau*y)));
        pattern=saturate(grout/(.025+.60*amount))*(.8+.2*graphNoise(xy*7,freq*7));
    }else if(op==5){
        float band=sin(tau*x+amount*(sin(tau*uv.y)+.3*cos(tau*(2*uv.y+3*x))));
        pattern=.5+.30*band+.15*sin(12*band+tau*x)+.05*cos(tau*(6*x+2*y));
    }else pattern=lerp(graphNoise(xy,freq),graphNoise(3*xy,freq*3),amount);
    return pattern;
}
float graphFlow(uint op,float3 coord,float t,float warp,float freq,float strength){
    const float tau=6.28318530718;
    float x=coord.x+.61*coord.z,y=coord.y-.37*coord.z;
    if(op==15){
        float drift=.36*sin(tau*(x+.31*t))+.13*cos(tau*(2*x+y-.23*t));
        float phase=y*freq-t+strength*drift+warp;
        float crest=.5+.5*sin(tau*phase);
        float fine=.5+.5*cos(tau*(2*phase+x+t*.38));
        return saturate(.16*crest+.69*pow(saturate(crest),6)+.15*fine);
    }
    float swirl=sin(tau*(x+y-.27*t))+.54*cos(tau*(2*y-x+.12*t));
    float a=sin(tau*(freq*x+strength*swirl+.34*t+warp));
    float b=cos(tau*(freq*y-strength*.57*swirl-.19*t));
    float lava=saturate(1-abs(a+b)*3.4);
    return saturate(.12+.075*(a-b)+lava*lava);
}
void liveSurface(Pixel p,float3 viewDir,inout float3 normal,out float3 baseColor,
                 out float roughness,out float metallic,out float ao,out float3 emissive){
    float3 regs[48];
    [unroll] for(uint r=0;r<48;++r)regs[r]=0;
    float2 uv=frac(p.uvPaint.xy*liveFactors.w);
    // All lanes in this draw execute the same validated list. Register
    // indices are remapped to earlier producers on the CPU; no recursion.
    [loop] for(uint i=0;i<liveExtra.z;++i){
        uint4 cmd=liveCode[i];
        uint op=cmd.x&255u,freq=max(1u,cmd.x>>8);
        float4 data=liveValues[i];
        float a=data.w;
        float3 value=0;
        [branch] if(op==1)value=data.rgb;
        else if(op==2)value=a;
        else if(op<=6)value=graphPattern(op,uv,freq,a);
        else if(op<=11){
            float3 argA=cmd.y?regs[cmd.y]:.25;
            float3 argB=cmd.z?regs[cmd.z]:a;
            float weight=cmd.w?graphScalar(regs[cmd.w]):a;
            value=op==7?lerp(argA,argB,weight):op==8?argA*argB:op==9?argA+argB:
                  op==10?1-argA:(argA-.5)*(.25+7.75*a)+.5;
            value=saturate(value);
        }
        else if(op==12)value=TIME*(1.5*a);
        else if(op==13)value=float3(uv,0);
        else if(op==14)value=p.world*(.025+1.975*a*a);
        else if(op<=16){
            float3 coord=cmd.y?regs[cmd.y]:float3(uv,0);
            float phase=cmd.z?graphScalar(regs[cmd.z]):0;
            float warp=cmd.w?graphScalar(regs[cmd.w]):0;
            value=graphFlow(op,coord,phase,warp,freq,a);
        }
        else value=pow(saturate(1-abs(dot(normal,viewDir))),.3+7*a);
        regs[i+1]=value;
    }
    float3 c=liveChannels.x?regs[liveChannels.x]:liveFallback.rgb;
    baseColor=toLinear(saturate(c));
    float h=liveChannels.y?saturate(graphScalar(regs[liveChannels.y])):.5;
    roughness=liveChannels.z?saturate(graphScalar(regs[liveChannels.z])):liveFactors.y;
    metallic=liveChannels.w?saturate(graphScalar(regs[liveChannels.w])):liveFactors.z;
    ao=liveExtra.x?saturate(graphScalar(regs[liveExtra.x])):1-liveFactors.x*(1-h)*.47;
    emissive=toLinear(saturate(regs[liveExtra.y]))*liveFallback.w;
    float3 du=ddx(p.world),dv=ddy(p.world);
    float3 d1=cross(dv,normal),d2=cross(normal,du);
    float det=dot(du,d1);
    float bump=h*liveFactors.x*.03125;
    float3 slope=ddx(bump)*d1+ddy(bump)*d2;
    normal=normalize(normal-sign(det)*slope/max(.00001,abs(det)));
}
)sh"
