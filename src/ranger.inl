// The ranger shares the old traveller's rig and motion library. All authored
// profile coordinates in the portrait are millimetres, measured from the chin.
// Convert once here so UV grain and skin details stay in the same units.
struct Site {
    V3 point,colour;
    float u,v;
};
static float sqr(float x){return x*x;}
static float sat(float x){return std::clamp(x,0.f,1.f);}
static float fade(float a,float b,float t){float f=sat((t-a)/(b-a));return f*f*(3-2*f);}
static float bell(float x,float y){return std::exp(-sqr(x)-sqr(y));}
static V3 norm(V3 a){
    auto l=std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);
    return l>1e-8f?a*(1/l):V3{0,0,1};
}
static float randomAt(unsigned n){
    n^=n>>16;n*=0x7feb352du;n^=n>>15;n*=0x846ca68bu;n^=n>>16;
    return (n&65535)/65535.f;
}
static Site site(float x,float y,float z,V3 dye={1,1,1}){
    return {{x*.001f,1.453f+y*.001f,z*.001f},dye,x*.001f,y*.001f};
}
template<class Patch>
void sheet(int joint,int material,int width,int height,const Patch& sample,bool reverse=false){
    std::vector<Site> samples;
    samples.reserve((width+1)*(height+1));
    for(int row=0;row<=height;++row)for(int col=0;col<=width;++col)
        samples.push_back(sample(float(col)/width,float(row)/height));
    int stride=width+1;
    std::vector<MeshPoint> grid(samples.size());
    for(int row=0;row<=height;++row)for(int col=0;col<=width;++col){
        int i=row*stride+col;
        auto& s=samples[i];
        auto a=norm(samples[col<width?i+1:i].point-samples[col?i-1:i].point);
        auto b=norm(samples[row<height?i+stride:i].point-samples[row?i-stride:i].point);
        auto n=norm({a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x});
        if(reverse)n=n*(-1);
        auto& v=grid[i];
        v.p={s.point.x,s.point.y,-s.point.z};v.n={n.x,n.y,-n.z};
        v.joint[0]=static_cast<unsigned char>(joint);
        v.shade=s.colour;v.u=s.u;v.v=s.v;
    }
    auto& part=faces[material];
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        int a=y*stride+x,b=a+1,c=a+stride+1,d=a+stride;
        if(reverse)std::swap(b,d);
        part.insert(part.end(),{grid[a],grid[c],grid[b],grid[a],grid[d],grid[c]});
    }
}
// The frontal arc flattens near the zygoma. Vary both jaw width and
// anteroposterior depth independently along a non-uniform vertical profile.
static V3 skull(float h){
    struct Station {float y,width,tip,nape;};
    static constexpr Station P[]{
        {0,7,116,87},{4,23,129,47},{13,40,135,12},{24,54,134,-17},{35,63,129,-40},
        {50,71,133,-59},{68,77,132,-73},{86,82,130,-81},{105,87,131,-86},
        {121,89,129,-89},{137,90,133,-90},{153,90,134,-91},{175,91,133,-87},
        {195,91,129,-82},{215,86,120,-72},{235,71,105,-60},{254,40,75,-27},{265,7,32,9}
    };
    int i=0;
    while(i<16&&P[i+1].y<h)++i;
    auto at=[](int j){auto& p=P[std::clamp(j,0,17)];return V3{p.width,p.tip,p.nape};};
    float t=sat((h-P[i].y)/(P[i+1].y-P[i].y));
    V3 a=at(i),b=at(i+1);
    V3 u=(b-at(i-1))*.5f,v=(at(i+2)-a)*.5f;
    return a+(b-a)*(t*t*(3-2*t))+u*(t*sqr(1-t))-v*(t*t*(1-t));
}
static float faceDepth(float x,float y){
    auto section=skull(y);
    float q=std::abs(x);
    float angle=1-std::sqrt(sat(1-sqr(q/section.x)));
    float z=section.y-.5f*(section.y-section.z)*std::pow(angle,1.32f);
    // Orbits, under-eye folds, temples, cheek pads and temporal ridge.
    z-=9.8f*bell((q-37)/21,(y-122)/13);
    z-=1.65f*bell((q-34)/19,(y-111)/3);
    z+=4.6f*bell((q-39)/30,(y-141)/7);
    z-=3.4f*bell((q-74)/12,(y-131)/25);
    z+=5.8f*bell((q-53)/19,(y-96)/17);
    z-=4.4f*bell((q-53)/18,(y-69)/17);
    // Nasal root, bridge, tip, cartilage, wings and philtrum.
    z+=(9+11*fade(145,91,y))*bell(x/(9.2f+1.6f*fade(138,88,y)),0)*fade(157,119,y)*fade(74,92,y);
    z+=19.5f*bell(x/13,(y-88)/10);
    z+=8.8f*bell((q-13.8f)/6.7f,(y-84)/6);
    z+=3.7f*bell((q-6.4f)/6,(y-68)/9);
    z-=2*bell(x/3.1f,(y-72)/7);
    z-=1.62f*bell((q-(21+.48f*(78-y)))/3,(y-67)/18);
    z-=2.64f*bell((q-31)/4.2f,(y-51)/5);
    z+=3.6f*bell(x/26,(y-19)/12);
    return z;
}
static float mouthLine(float x){
    return 53.1f+.42f*std::sin(x*.044f)-.44f*std::cos(x*.22f)-.00129f*x*x;
}
void visage(){
    sheet(Head,SkinTone,94,80,[](float u,float v){
        float h=191*v,t=u*2-1,a=t*(.871f+.541f*t*t);
        auto profile=skull(h);
        float x=profile.x*std::sin(a),q=std::abs(x);
        float z=std::cos(a)>0?faceDepth(x,h):.5f*(profile.y+profile.z+(profile.y-profile.z)*std::cos(a));
        float cheek=bell((q-47)/27,(h-91)/17);
        float beard=fade(45+q*.53f,18+q*.51f,h)*fade(1,15,h);
        float under=bell((q-37)/20,(h-122)/12);
        float red=cheek*.12f+.18f*bell(q/15,(h-88)/12);
        float folds=bell((q-34)/15,(h-111-2.6f*std::cos(.113f*q))/1.3f)
            +.53f*bell((q-37)/17,(h-106-2.6f*std::cos(.113f*q))/1.5f);
        float crease=bell((q-(20+.53f*(80-h)))/1.6f,(h-65)/12);
        float stubble=fade(49+q*.57f,35+q*.43f,h);
        float shade=(1-.48f*under-.19f*bell((q-47)/25,(h-113)/8))*(1-.69f*fade(128,161,h))*
                    (1-.163f*folds-.32f*crease)*(1-.53f*stubble)*
                    (.74f+.26f*fade(62,38,q))*(1-.28f*beard)*(.52f+.48f*fade(3,21,h));
        V3 colour=V3{.896f+red*.19f,.838f-red*.69f,.826f-red*.35f}*shade;
        auto p=site(x,h,z,colour);p.u=a*.093f;return p;
    });
    for(float sign:{-1.f,1.f}){
        // Recessed nostrils on the underside of each alar wing.
        sheet(Head,Obsidian,14,3,[&](float u,float v){
            float x=sign*(6.6f+10.1f*u);
            float y=78.5f+2.7f*u+(v-.5f)*2.64f*std::sin(u*tau*.5f);
            return site(x,y,faceDepth(x,y)+.32f);
        },sign<0);
        eye(sign);
    }
    for(float sign:{-1.f,1.f}){
        sheet(Head,Lips,40,7,[&](float u,float v){
            float x=u*61-30.5f,a=std::abs(x),extent=std::sqrt(sat(1-sqr(x/30.5f)));
            float height=sign>0?3.4f+1.8f*bell((a-6)/4,0):5.75f;
            float y=mouthLine(x)+sign*(.38f+height*v)*extent;
            float rise=.48f+extent*(1-v)*(.85f+(sign>0?3.2f:4.4f)*std::sin(v*2.86f));
            float l=(sign>0?.46f:.74f)*(.74f+.26f*extent)*(.48f+.52f*fade(0,.29f,v));
            return site(x,y,faceDepth(x,y)+rise,V3{1,.92f,.9f}*l);
        },sign<0);
    }
    sheet(Head,Obsidian,36,2,[](float u,float v){
        float x=u*61-30.5f,y=mouthLine(x)+(v-.5f)*1.21f;
        return site(x,y,faceDepth(x,y)+.92f);
    });
    // Small difference in sun exposure at the bridge and malar bones.
    for(unsigned i=0;i<95;++i){
        float x=(2*randomAt(i+812)-1)*70,y=90+17*randomAt(i+331);
        if(std::abs(x)<21)continue;
        float r=.23f+.74f*randomAt(i+537);
        sheet(Head,SkinTone,3,2,[&](float u,float v){
            float a=x+(u-.5f)*r,b=y+std::sin(u*tau*.5f)*(v-.5f)*r;
            return site(a,b,faceDepth(a,b)+.18f,V3{.44f,.34f,.25f});
        });
    }
}
void eye(float sign){
    // Parameterise the exposed cornea directly between the upper and lower
    // lid margins. The iris and eyelashes share that surface in all poses.
    auto margin=[&](float u,float t){
        float width=std::pow(sat(std::sin(tau*.5f*u)),.78f);
        float y=119.5f+2.28f*u;
        return y+width*(t<0?3.62f*t:4.62f*t)*(.98f+.047f*sign);
    };
    auto lens=[&](float x,float y){
        float dx=(std::abs(x)-36.5f)/17.1f,dy=(y-121.f)/15;
        return faceDepth(x,y)+.96f+5.8f*sat(1-dx*dx-.68f*dy*dy);
    };
    auto eyeX=[&](float u){return sign*(19+34*u);};
    sheet(Head,Sclera,28,9,[&](float u,float v){
        float x=eyeX(u),y=margin(u,v*2-1);
        float occlusion=(1-.72f*std::pow(v,2.f))*(.31f+.57f*std::sin(u*tau*.5f));
        return site(x,y,lens(x,y),V3{.94f,.89f,.85f}*occlusion);
    },sign<0);
    for(int k=0;k<2;++k)sheet(Head,k?Obsidian:Iris,32,k?3:6,[&](float u,float v){
        float a=u*tau,r=k?3.16f*v:3+3.72f*v;
        float x=sign*35.85f+r*std::cos(a),y=121.55f+r*std::sin(a);
        float s=(x*sign-19)/34;
        y=std::clamp(y,margin(s,-1)+.06f,margin(s,1)-.06f);
        float fibres=.8f+.17f*std::sin(a*11)+.07f*std::sin(a*5.f+.1f);
        float ring=(1-.87f*fade(.62f,1,v))*(1-.61f*fade(121,126,y));
        return site(x,y,lens(x,y)+(k?.94f:.55f),k?V3{1,1,1}:V3{1.f,.96f,.97f}*(ring*fibres));
    },true);
    // A shallow specular meniscus catches the sky at the lower lid.
    for(float edge:{-1.f,1.f}){
        sheet(Head,SkinTone,26,6,[&](float u,float v){
            float x=eyeX(u),w=sat(std::sin(tau*.5f*u));
            float y=margin(u,edge)+edge*v*(.82f+w*(edge>0?8.1f:7.31f));
            float target=lens(x,margin(u,edge))+1.91f+1.02f*std::sin(5*v);
            float z=std::lerp(target,faceDepth(x,y)+.16f,fade(.08f,1,v));
            auto l=edge>0?.56f+.14f*v:.86f-.22f*v;
            return site(x,y,z,V3{1,.82f,.77f}*l);
        },sign*edge<0);
        sheet(Head,edge>0?Obsidian:Lips,30,3,[&](float u,float v){
            float w=sat(std::sin(u*tau*.5f)),x=eyeX(u);
            float y=margin(u,edge)+edge*(v-.44f)*(edge>0?1.56f:.73f)*w;
            return site(x,y,lens(x,margin(u,edge))+2.32f*w+.38f,V3{.85f,.67f,.68f});
        },sign*edge<0);
    }
    for(int tip=0;tip<2;++tip){
        float r=tip?.32f:.83f;
        sheet(Head,Glint,12,2,[&](float u,float v){
            float a=u*tau;
            float x=sign*36.2f+(tip?.46f:-1.58f)+r*v*std::cos(a);
            float y=(tip?119.4f:122.52f)+.78f*r*v*std::sin(a);
            return site(x,y,lens(x,y)+1.45f);
        },true);
    }
    // Broken taper across the brow and fine directional fibres.
    auto brow=[&](float u){return 130.8f+6.05f*std::sin((u-.23f)*3.67f)-.63f*u+1.3f*sign;};
    sheet(Head,Hair,32,5,[&](float u,float v){
        float x=sign*(12+53*u),w=std::pow(sat(std::sin(u*tau*.5f)),.45f);
        float y=brow(u)+(v-.42f)*w*(8.81f-4.9f*u);
        return site(x,y,faceDepth(x,y)+1.3f*w+.64f,V3{.47f,.38f,.33f});
    },sign<0);
    for(unsigned i=0;i<48;++i){
        float t=.91f*i/48,offset=(randomAt(i+57)-.56f)*6.65f;
        sheet(Head,Hair,1,3,[&](float u,float v){
            float s=t+.091f*v,x=sign*(12+53*s+u*(1-v)*1.46f);
            float y=brow(s)+offset+4*v*(1-t)-1.21f*v;
            float shade=.38f+.57f*randomAt(i+361);
            return site(x,y,faceDepth(x,y)+2.61f,V3{1,.84f,.81f}*shade);
        });
    }
}
void beard(){
    for(float sign:{-1.f,1.f}){
        auto line=[](float q){return 40.f+.60f*q+12*fade(47,71,q)-10*bell((q-13)/10,0)+4*bell((q-42)/8,0);};
        // Coarse, curved sideburns and a softer undercut beneath the jaw.
        sheet(Head,Hair,36,18,[&](float u,float v){
            float h=std::lerp(3.f,104.f,v);
            float a=sign*(u*1.65f),x=skull(h).x*std::sin(a);
            float cover=fade(-11,7,line(std::abs(x))-h);
            float z=(std::cos(a)>0?faceDepth(x,h):skull(h).y*.5f)-5+cover*9;
            float shade=.39f+.2f*std::sin(134*u+.4f*std::sin(13*v))+.11f*std::cos(51*u);
            auto s=site(x,h,z,V3{1,.91f,.79f}*shade);
            s.u=.13f*a;return s;
        },sign<0);
        // Upper lip hair falls towards the corners, leaving the lip readable.
        sheet(Head,Hair,22,6,[&](float u,float v){
            float x=sign*(.065f+37.4f*u),y=mouthLine(x)+4.7f-8.5f*std::pow(u,3.f)+v*(11.6f-2.8f*u);
            float z=faceDepth(x,y)+.63f+2.18f*std::sin(v*3.14f);
            return site(x,y,z,V3{.52f,.47f,.42f});
        },sign<0);
        for(unsigned i=0;i<418;++i){
            float q=randomAt(i+53)*73;
            float h=std::lerp(8.f,line(q)+4.f,randomAt(i+1702));
            bool upper=i<80;
            if(upper){q=.16f+randomAt(i+47)*33;h=mouthLine(q)+10.8f+randomAt(i+31)*3.72f-6.23f*std::pow(q/33,3.f);}
            if(skull(h).x<q+.7f)continue;
            float length=upper?7.f+1.41f*randomAt(i):9+randomAt(i+110)*17;
            float grey=randomAt(i+1271)>.89f?1:.46f;
            sheet(Head,Hair,1,3,[&](float u,float v){
                float y=h-length*v;
                float x=std::min(skull(h).x-1,q+(upper?7:-.093f*q)*v+2.42f*(u-.5f)*(1-v));
                float z=faceDepth(x,h)+(upper?2.f:2.86f)+3.27f*v+1.66f*std::sin(3.14f*v);
                return site(sign*x,y,z,V3{1,.957f,.93f}*(grey*(.56f+.4f*randomAt(i+912))));
            });
        }
    }
}
void headPiece(){
    // Open-faced reinforced kettle helm. Shell grooves continue across the
    // crown. The rim dips over the temples without covering the eyes.
    auto crown=[](float a,float t,float relief){
        float along=t*tau*.25f;
        float s=std::sin(a),c=std::cos(a),e=std::cos(along);
        float line=std::pow(sat(.5f+.5f*std::cos(14*a)),9.f);
        float flare=3.2f*line*e*fade(.08f,.2f,t)+relief;
        float y=152.f+125*std::sin(along)-(1-c)*13*e;
        float k=(.97f+.044f*std::cos(2*t))*e;
        auto p=site(s*(112*k+flare),y,11+c*(134*k+flare));
        p.u=a*.123f;p.v=.18f*t;
        return p;
    };
    sheet(Head,Patina,84,14,[&](float u,float v){
        float a=(u-.5f)*tau;
        auto p=crown(a,.993f*v,0);
        float l=(.55f+.33f*fade(.08f,.4f,v))*(1-.29f*std::pow(sat(.5f-.5f*std::cos(14*a)),6.f));
        p.colour=V3{1,1,1}*l;return p;
    });
    for(int i=0;i<5;++i){
        float t=float(i)*.025f;
        sheet(Head,i==2?Patina:i==1?Gold:Flash,88,2,[&](float u,float v){
            return crown((u-.5f)*tau,t+v*.025f,3.6f+1.87f*std::sin(tau*.5f*v));
        });
    }
    for(int i=0;i<14;++i){
        sheet(Head,i?Steel:Gold,4,16,[&](float u,float v){
            float a=tau*i/14+(u-.5f)*(.042f+.06f*(1-v));
            return crown(a,.096f+.871f*v,1.26f+2.75f*std::sin(tau*.5f*u));
        });
    }
    for(int i=0;i<32;++i){
        float a=i*tau/32;
        auto p=crown(a,.063f,5.6f).point;
        shard(Head,Gold,p,{.0038f,.0043f,.0038f});
    }
    // Five engraved concentric feathers and a cut stone at the brow.
    for(float sign:{-1.f,1.f}){
        for(int i=0;i<3;++i){
            sheet(Head,i==1?Gold:Flash,18,3,[&](float u,float v){
                float a=sign*(u*(.55f-.082f*i)+.032f);
                float f=.098f+.048f*i+.133f*u+.037f*std::sin(5*u);
                return crown(a,f+v*.034f*(1-u),3.4f+1.45f*std::sin(tau*.5f*v));
            },sign<0);
        }
        sheet(Head,Ink,38,11,[&](float u,float v){
            float a=sign*(.82f+2.34f*u);
            float h=14+163*v,x=std::sin(a)*(98+6*std::sin(v*3.14f));
            auto p=site(x,h,8+124*std::cos(a));p.u=.11f*a;return p;
        },sign<0);
        auto cheekPlate=[&](float u,float v,float extra){
            float a=sign*(.772f+1.01f*u+.074f*std::sin(v*4)+.22f*(1-v));
            float h=11+72*u+v*(153-79*u);
            float scale=.7f+.291f*fade(-.5f,.75f,v)+.08f*std::sin(u*3.14f);
            auto p=site((109*scale+extra)*std::sin(a),h,14+std::cos(a)*(135+extra));
            p.u=.11f*a;return p;
        };
        sheet(Head,Steel,18,12,[&](float u,float v){return cheekPlate(u,v,0);},sign<0);
        sheet(Head,Gold,4,14,[&](float u,float v){return cheekPlate(u*.032f,v,1.8f);},sign<0);
        sheet(Head,Gold,14,3,[&](float u,float v){return cheekPlate(u,v*.044f,1.8f);},sign<0);
        for(int j=0;j<3;++j)sheet(Head,j==1?Gold:Ink,12,3,[&](float u,float v){
            return cheekPlate(.11f+.682f*u,.24f+.243f*u+.086f*j+v*.038f*(1-u),2.65f);
        },sign<0);
        sheet(Head,Patina,32,3,[&](float u,float v){
            float a=u*tau;
            return site(sign*(81+37*v),125+39*std::sin(a),23+39*std::cos(a));
        },sign>0);
        // Turned brass earpieces layer a rolled edge around a recessed boss.
        for(int i=0;i<4;++i){
            float dx=116+3.64f*i,r=40-8.3f*i;
            sheet(Head,i==3?Gold:i==1?Ink:i==0?Gold:Steel,32,4,[&](float u,float v){
                float a=u*tau,q=(i==3?v:1-.32f*v);
                auto p=site(sign*(dx+3.8f*std::sin(tau*.33f*v)),125+r*q*std::sin(a),23+r*q*std::cos(a));
                p.u=p.point.z;return p;
            },i==3?sign<0:sign>0);
        }
    }
    shard(Head,Gold,{0,1.645f,.15f},{.017f,.039f,.013f});
    shard(Head,Light,{0,1.642f,.161f},{.009f,.018f,.007f});
    band(Head,Gold,0,.012f,1.73f,.015f,.015f,.009f,22);
    for(float sign:{-1.f,1.f}){
        // Stray dark locks at the temples.
        for(unsigned i=0;i<18;++i){
            float t=randomAt(i+317),w=2+randomAt(i+234)*4.51f;
            sheet(Head,Hair,2,8,[&](float u,float v){
                float y=170-(61+45*t)*v;
                float q=61.f+t*12+7*std::sin(v*3.38f+t*1.7f)+(u-.5f)*w*(1-v*v);
                return site(sign*q,y,faceDepth(q,y)+3.65f+2.2f*u+3.8f*t,V3{.7f,.64f,.62f});
            });
        }
    }
}
void armour(){
    for(auto& part:faces)std::erase_if(part,[](auto& v){return v.joint[0]==Head||v.joint[0]==Crest;});
    for(int i:{Ink,Cloth,Shade,Gold,Steel})std::erase_if(faces[i],[&](auto& v){
        return v.joint[0]==Body&&(i==Ink||i==Cloth||i==Shade||v.p.y>1.403f);
    });
    palette[Ink]={0x171b24,.02f,.71f,0};
    palette[Cloth]={0x3c3633,.01f,.86f,0};
    palette[Steel]={0x626f77,.91f,.329f,0};
    palette[Gold]={0xb27c36,.85f,.29f,0};
    palette[Ivory]={0xc6d1d1,.9f,.226f,0};
    palette[Sash]={0x702123,.018f,.89f,0};
    palette[Flash]={0xe8bd78,.86f,.244f,0};
    palette[SkinTone]={0xbd805b,.0f,.57f,0};
    palette[Lips]={0x9d5441,.0f,.51f,0};
    palette[Iris]={0x63503b,.0f,.41f,0};
    palette[Sclera]={0xb0a59b,.0f,.46f,0};
    palette[Hair]={0x533b32,.013f,.79f,0};
    palette[Obsidian]={0x180f11,.05f,.62f,0};
    palette[Glint]={0xe6f8ff,.03f,.13f,.35f};
    palette[Patina]={0x364653,.82f,.39f,0};
    palette[Lining]={0x791f1c,.01f,.95f,0};
    // Neck and gorget are anchored to different joints with an overlap.
    loft(Head,SkinTone,0,.032f,20,{{1.378f,.059f,.056f},{1.51f,.071f,.074f}});
    // Soften only connected curved surfaces. Keep sharp edges, the blade,
    // material boundaries and disconnected joints split in the export.
    for(size_t i=0;i<faces.size();++i){
        auto& group=faces[i];
        using Key=std::array<int,4>;
        auto key=[](const MeshPoint& point){
            auto p=point.p;
            return Key{point.joint[0],int(std::round(p.x*20000)),int(std::round(p.y*20000)),int(std::round(p.z*20000))};
        };
        std::map<Key,std::vector<V3>> shared;
        for(auto& v:group)shared[key(v)].push_back(v.n);
        for(auto& v:group){
            auto p=v.p;
            v.u=std::abs(v.n.x)>.73f?p.z:p.x;v.v=std::abs(v.n.y)>.73f?p.z:p.y;
            V3 n{};
            for(auto d:shared.at(key(v)))if(d.x*v.n.x+d.y*v.n.y+d.z*v.n.z>.722f)n=n+d;
            if(v.joint[0]!=Blade)v.n=norm(n);
            float light=.89f+.11f*std::max(-1.f,v.n.y);
            if(v.joint[0]==Cape)light*=.81f+.15f*std::cos(65*p.x+1.85f*p.y);
            v.shade={light,light,light};
        }
    }
}
void mantle(){
    // Folded wool gorget sits underneath the mandible, anchored to the
    // spine so the head can turn without dragging the shoulder seams.
    auto wrap=[](float a,float v,int bandIndex,float lift){
        float t=(v+bandIndex)/4.f;
        float c=std::cos(a),s=std::sin(a);
        float flare=std::sin(v*tau*.5f);
        float radius=lift+flare*(12+6*std::sin(a*4+bandIndex))+2*std::sin(13*a+v);
        float drop=c*(30+18*(1-t))+s*std::sin(3*t+2)*17;
        float y=1.323f+.154f*t+.001f*(v*13-drop+4*std::sin(a*3+v+bandIndex));
        float x=s*(233-114*t+radius),z=c*(192-71*t+radius);
        float shade=.4f+.56f*fade(0,.4f,v)-.26f*fade(.59f,.99f,v);
        return Site{{x*.001f,y,.008f+z*.001f},V3{1,.91f,.85f}*shade,a*.195f,y};
    };
    for(int k=0;k<4;++k){
        sheet(Body,Lining,56,6,[&](float u,float v){return wrap(tau*u,v,k,0);});
        if(k==0||k==2)sheet(Body,Gold,56,1,[&](float u,float v){return wrap(tau*u,.156f+v*.052f,k,1.33f);});
    }
    sheet(Body,Ink,64,6,[&](float u,float v){
        float a=.45f+u*(tau-.9f);
        auto p=wrap(a,.52f,1,0);
        float edge=fade(0,.083f,u)*fade(1,.917f,u);
        float r=(.121f*v+.015f)*edge;
        p.point=p.point+V3{r*std::sin(a),.038f-.099f*v*v+.011f*std::cos(5*a),r*std::cos(a)};
        p.v=v*.124f;return p;
    },true);
    // Tufts are tapered in pairs, overlapping towards the outer shoulders.
    for(unsigned i=0;i<192;++i){
        float a=.51f+randomAt(i+441)*(tau-1.02f);
        float width=.05f+.125f*randomAt(i+153);
        float length=.069f+.047f*randomAt(i+739);
        float tone=.33f+.63f*randomAt(i+189);
        sheet(Body,i%5?Cloth:Hair,2,3,[&](float u,float v){
            auto p=wrap(a+width*(u-.5f)*(1-v*v),.41f+.21f*randomAt(i),1,2);
            float s=std::sin(a),c=std::cos(a);
            float weight=length*v+.019f*std::sin(v*3.14f)+.010f*std::sin(u*3.14f);
            p.point=p.point+V3{s*weight,.022f-v*v*.072f+.031f*randomAt(i+281),c*weight};
            p.colour=V3{1,.92f,.83f}*(tone*(.48f+.52f*v));
            p.u=u*.027f;p.v=.083f*v;return p;
        },true);
    }
    // Gilded falcon: a comb of curved inlaid pinions flanking the keystone.
    for(float sign:{-1.f,1.f}){
        for(int k=0;k<5;++k)sheet(Body,k%2?Gold:Flash,17,3,[&](float u,float v){
            float x=sign*(.024f+u*(.135f-.018f*k));
            float y=1.211f-.019f*k+(.082f-.013f*k)*u+.011f*v*(1-u);
            float z=.011f+.183f*std::sqrt(sat(1-sqr(x/.242f)))-.366f*std::max(0.f,1.214f-y)-.424f*std::max(0.f,y-1.268f);
            return Site{{x,y,z+.0014f*std::sin(v*3.14f)},{.95f,.98f,1},x,y};
        },sign<0);
        for(int k=0;k<7;++k){
            float x=sign*(.064f+.019f*k);
            float z=.011f+.183f*std::sqrt(sat(1-sqr(x/.242f)));
            shard(Body,Gold,{x,1.252f,z},{.0039f,.0044f,.0043f});
        }
    }
}
void ranger(){
    sentinel();
    regalia=true;
    armour();
    mantle();
    visage();
    beard();
    headPiece();
}
