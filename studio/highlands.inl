// Project assets are ordinary lossless PNGs. Write stored DEFLATE blocks
// so the starter project can be regenerated offline without external files.
std::string tile(int id){
    const int n=128;
    std::string result="\x89PNG\r\n\x1a\n";
    auto word=[](std::string& s,unsigned n){for(int i=24;i>=0;i-=8)s+=char(n>>i);};
    auto chunk=[&](std::string name,std::string content){
        word(result,unsigned(content.size()));
        name+=content;unsigned crc=~0u;
        for(unsigned char c:name){
            crc^=c;
            for(int i=0;i<8;++i)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));
        }
        result+=name;word(result,~crc);
    };
    std::string header;word(header,n);word(header,n);header+=char(8);header+=char(2);header.append(3,0);chunk("IHDR",header);
    auto h=[](int x,int y){
        unsigned v=(x&127u)*374761393u+(y&127u)*668265263u+1441;
        v=(v^(v>>13))*1274126177u;
        return float((v^(v>>16))&65535u)/65535.f;
    };
    auto height=[](float x,float y){
        float a=std::abs(x-64),b=std::abs(y-64);
        float arc=std::abs(std::hypot(a,b)-36);
        float gem=std::abs(.7f*a+b-28);
        float trim=std::abs(std::max(a,b)-56);
        float d=std::min({arc,gem,trim});
        return std::clamp(1.f-d/4,0.f,1.f);
    };
    std::string scan;
    for(int y=0;y<n;++y){
        scan+=char(0);
        for(int x=0;x<n;++x){
            float grain=h(x,y)-.5f;
            float m=14*std::sin((x+y)*.09817477f)+12*std::cos((x-2*y)*.04908739f)+grain*27;
            float band=height(float(x),float(y));
            V3 c;
            if(id==0){
                float leaf=h(x/2,y/4)>.92f?19.f:0.f;
                c=V3{102,157,66}+V3{.74f,.86f,.62f}*(grain*25+6*(h(x/4,y/4)-.5f))+V3{1,.7f,.1f}*leaf;
            }else if(id==1){
                int row=y/32,sx=(x+row*19)%64;
                float k=std::min({sx,63-sx,y%32,31-y%32})<1?-.13f:0.f;
                c=V3{191,164,125}*(1+k+.12f*(h(sx>x%64?0:1,row)-.5f))+V3{1,1,.9f}*(m*.47f);
            }else if(id==7)c=V3{178,116,50}+V3{1,.8f,.5f}*(grain*37+.7f*m);
            else if(id==8)c=V3{53,72,110}+V3{1,1,1}*(grain*17+(x%32==0||y%32==0?22.f:0.f)+.36f*m);
            else if(id==9)c=V3{94,127,144}+V3{1,1,1}*(grain*25+.5f*m);
            else if(id==2)c=V3{45,84,87}+V3{199,119,20}*band+V3{1,1,1}*(.33f*m);
            else if(id==3)c={128+104*(height(float(x-1),float(y))-height(float(x+1),float(y))),
                            128+104*(height(float(x),float(y+1))-height(float(x),float(y-1))),236};
            else if(id==4)c={0,189-125*band,68+179*band};
            else if(id==5)c=V3{1,1,1}*(198+57*band);
            else c=V3{8,207,255}*std::clamp(1-std::abs(.7f*std::abs(x-64.f)+std::abs(y-64.f)-17)/2,0.f,1.f);
            for(float v:{c.x,c.y,c.z})scan+=char(std::clamp(int(v),0,255));
        }
    }
    std::string z="\x78\x01\x01";
    unsigned len=unsigned(scan.size());
    z+=char(len);z+=char(len>>8);z+=char(~len);z+=char(~len>>8);
    z+=scan;unsigned a=1,b=0;
    for(unsigned char c:scan){a=(a+c)%65521;b=(b+a)%65521;}
    word(z,a|(b<<16));chunk("IDAT",z);chunk("IEND",{});
    return result;
}

constexpr const char* mapNames[]{"meadow.png","trail.png","inlay.png","normal.png","metal-rough.png","cavity.png","rune.png"};
void inlay(Object3D& o){
    o.color=0xffffff;o.albedoMap=mapNames[2];o.normalMap=mapNames[3];o.metalRoughMap=mapNames[4];
    o.aoMap=mapNames[5];o.emissiveMap=mapNames[6];o.glow=1.9f;o.metallic=.93f;o.roughness=.96f;
}

// Shared low-poly props are stored as editable mesh assets. Facets in a
// ring alternate in depth so the crown reads clearly against the sky.
std::string mountainMesh(bool tree){
    std::string mesh;
    constexpr int count=14;
    int base=1;
    auto vertex=[&](float x,float y,float z){
        mesh+="v "+std::to_string(x)+" "+std::to_string(y)+" "+std::to_string(z)+"\n";
    };
    auto face=[&](int a,int b,int c){
        mesh+="f "+std::to_string(a)+" "+std::to_string(b)+" "+std::to_string(c)+"\n";
    };
    vertex(0,0,0);
    int rings=tree?4:3;
    for(int k=0;k<rings;++k){
        for(int j=0;j<count;++j){
            float a=6.2831853f*j/count+.09f*k;
            float r=tree?std::array{.28f,.48f,.31f,.16f}[k]:std::array{.38f,.5f,.37f}[k];
            r*=tree?(j%2?.71f:1.f):.89f+.12f*std::cos(4*a+k);
            float y=tree?std::array{.09f,.15f,.36f,.63f}[k]-(j%2?0:.085f)+.039f*std::sin(a*3):
                std::array{.07f,.46f,.86f}[k]+.09f*std::sin(3*a+k);
            vertex(std::cos(a)*r+(tree?0:.11f*k),y,std::sin(a)*r);
        }
    }
    vertex(tree?0:.16f,1,0);
    for(int j=0;j<count;++j){
        int a=base+1+j,b=base+1+(j+1)%count;
        face(1,a,b);
        for(int k=1;k<rings;++k){
            face(a,a+count,b);face(b,a+count,b+count);
            a+=count;b+=count;
        }
        face(a,2+rings*count,b);
    }
    return mesh;
}
// The stone path is painted on the same triangles that support the controller.
struct Highlands : Valley {
    int zone;
    explicit Highlands(Scene& scene,int area):Valley{scene},zone(area){}
    float road(float z)const{
        float u=std::clamp((z+48)/100,0.f,1.f);
        return std::sin(6.2831853f*u)*13.f*(zone==1?-1.f:1.f);
    }
    void landscape(bool menu=false){
        auto& t=s.space.terrain;
        t.span=160;t.n=129;
        t.heights.resize(t.n*t.n);t.paint.resize(t.n*t.n);
        t.grass=mapNames[0];t.rock=mapNames[1];
        for(int iz=0;iz<t.n;++iz)for(int ix=0;ix<t.n;++ix){
            auto [x,y,z]=t.point(ix,iz);
            float ridge=std::max(0.f,std::max(std::abs(x)-27,std::abs(z)-56));
            float centre=x-road(z);
            float ripple=.68f*std::sin(x*.196f+zone)*std::sin(z*.131f)+.95f*std::sin(x*.09f+z*.103f);
            float slope=.054f*(z+48)+.8f*std::cos(z*.119f)+(zone-1)*.75f*std::sin(z*.21f);
            float side=ridge*(.32f+.092f*std::sin(1.4f+x*.145f)+.137f*std::cos(z*.164f));
            float value=slope+ripple+side;
            if(menu)value=(value+1.4f)*std::clamp((std::hypot(x,z)-9)*.057f,0.f,1.f);
            t.heights[iz*t.n+ix]=value;
            float d=menu?std::hypot(x,z)*.5f:std::abs(centre);
            float stone=std::clamp(3.2f+.38f*std::sin(x*2.23f+z*.81f)-d,0.f,1.f);
            t.paint[iz*t.n+ix]=static_cast<unsigned char>(255*std::max(stone,std::clamp(ridge*.05f,0.f,.91f)));
        }
    }
    void lamp(float x,float y,float z,unsigned color,float watt,float radius,float cone=0){
        auto& l=add(R::Light,M::Sphere,cone?"山门聚光灯":"灯火",{x,y,z},{.22f,.22f,.22f},color);
        l.intensity=watt;l.radius=radius;l.cone=cone;l.pulse=cone?.35f:1.65f;l.rotation.x=64;
    }
    void shrine(float x,float z,float scale){
        for(float k:{-1.f,1.f}){
            pillar(x+k*3.3f*scale,z,5.15f*scale,1.04f*scale);
            add(R::Decor,M::Pyramid,"鎏金檐帽",{x+k*3.3f*scale,5.76f*scale,z},{1.55f*scale,1.32f*scale,1.55f*scale},0xdaa557);
            add(R::Decor,M::Box,"飘带",{x+k*2.22f*scale,3.29f*scale,z},{.69f*scale,2.68f*scale,.13f},zone==1?0xc33f32:0x286995);
            add(R::Decor,M::Box,"织金边",{x+k*2.22f*scale,2.18f*scale,z-.005f},{.7f*scale,.15f,.15f},0xffc365);
        }
        add(R::Decor,M::Box,"古驿山门",{x,4.95f*scale,z},{8.7f*scale,.58f*scale,1.06f},0xd7b476);
        auto& plate=add(R::Decor,M::Box,"铜嵌风纹",{x,4.75f*scale,z-.58f},{1.68f*scale,1.68f*scale,.28f},0xffffff);
        inlay(plate);
        lamp(x,3.94f*scale,z-.76f,0x58ebff,10,8,49);
    }
    void grove(float x,float z,float size){
        float h=std::clamp(size*.69f,2.8f,7.3f);
        float seed=x*1.313f+z*.78f;
        add(R::Wall,M::Cylinder,"树干",{x,h*.42f,z},{h*.09f,h*.93f,h*.09f},0x805136);
        constexpr unsigned greens[]{0x1e6255,0x25745d,0x378857,0x72a853,0xa2ba57};
        int tint=std::sin(seed)>.45f?2:std::sin(seed)<-.4f?0:1;
        for(int i=0;i<3;++i){
            float w=h*(.74f-.136f*i);
            auto& crown=add(R::Decor,M::Model,"山松",{x,h*(.58f+.205f*i),z},
                {w,h*(.7f-.095f*i),w},greens[tint+i]);
            crown.mesh="spruce.obj";crown.rotation.y=i*37+std::remainder(seed*37,360.f);
        }
    }
    void forest(){
        unsigned seed=421u+zone*883u;
        auto rng=[&](){seed=seed*1664525+1013904223;return float(seed>>8)/16777216.f;};
        for(int i=0;i<72;++i){
            float z=rng()*129-63;
            float x=(i%2?1.f:-1.f)*(21.f+rng()*41);
            float size=3.5f+rng()*7.2f;
            grove(x,z,size);
            if(i%2==0){
                auto& rock=add(R::Wall,M::Sphere,"崖石",{x+1,.25f,z-1},{size*.62f,size*.43f,size*.73f},i%4?0x86979a:0x8c9e99);
                rock.shape=M::Model;rock.mesh="crag.obj";rock.rotation.y=rng()*360;
            }
        }
        for(int i=0;i<9;++i){
            float x=float(i-4)*7.3f,z=57+9*rng(),height=4+rng()*11;
            pillar(x,z,height,2.25f);grove(x+2,z+1,6.f+rng()*4.f);
        }
    }
    void place(){
        auto& m=s.space;
        for(auto& o:m.objects){
            o.pos.y+=m.terrain.height(o.pos.x,o.pos.z);
        }
    }
    void region(){
        initialize();auto& m=s.space;
        m.theme=zone-1;m.sun={-.56f,.83f,-.21f};m.light=zone==1?1.16f:1.31f;
        m.speed=6.7f;m.camera.distance=5.75f;m.camera.pitch=13;
        s.goal=3;landscape();
        s.graph.nodes={{1,GraphOp::Enter,0,0,0,"",2},
            {2,GraphOp::Message,210,0,0,zone==1?"沿石径寻找三枚风印，击败巡逻守卫":"穿越落日哨站，重启山巅风门"},
            {3,GraphOp::Pickup,0,106,0,"",4},{4,GraphOp::AddScore,210,106,1,"",5},
            {5,GraphOp::Sound,420,106,0,"crystal.wav"},
            {6,GraphOp::Portal,0,212,0,"",7},{7,GraphOp::Sound,210,212,0,"portal.wav",8},
            {8,GraphOp::Win,420,212,0,""},{9,GraphOp::Danger,0,318,0,"",10},{10,GraphOp::Lose,210,318,0,""}};
        actor(0,-48,false,false,0);
        auto& traveler=m.objects.back();traveler.health=155;
        traveler.states[5]={"sprint",.18f,1};traveler.states[6]={"jump",.075f,1};traveler.states[7]={"dash",.04f,1};
        traveler.states[2].fade=.068f;traveler.states[3].fade=.05f;
        auto guard=[&](float x,float z,bool flank,bool chief=false){
            actor(x,z,true,false,180,chief?1.18f:1.f);
            auto& o=m.objects.back();
            o.name=chief?"巡山统领":flank?"侧翼斥候":"山门巡卫";
            o.pace=chief?3.8f:flank?3.55f:3.f;o.patrol=chief?2.5f:3.5f;
            o.vision=210;o.memory=6;o.awareness=chief?21.f:17.f;
            o.health=chief?155:zone==1?70:83;o.damage=chief?24:zone==1?16:20;
            o.pos.y=chief?1.28f:1.08f;
            o.brain=sentryTree();
            if(flank)o.brain[1].task=Task3D::Flank;
            if(chief){o.color=0xffbb7a;o.reach=2.5f;o.states[1].rate=1.18f;}
        };
        guard(road(-36)+1,-36,false);
        guard(road(-15)-2,-15,true);
        guard(road(12)+2.6f,12,false);
        if(zone==2)guard(road(21)-2.9f,21,true);
        guard(road(40),40,false,true);
        for(float z:{-28.f,1.f,33.f}){
            float x=road(z)+(z>0&&z<10?-4.4f:3.3f)*(zone==1?1.f:-1.f);
            relic(x,z);
            lamp(x,1.8f,z,0xffba37,5,5);
            for(float sign:{-1.f,1.f})pillar(x+sign*1.9f,z+.3f,1.25f,.57f);
        }
        shrine(road(-39),-39,1);shrine(road(8),8,1.3f);
        for(float z:{-19.f,20.f,43.f}){
            float x=road(z);
            wall(x,z,6.6f,1.35f,2.23f);
            for(float sign:{-1.f,1.f}){
                wall(x+sign*9.9f,z-3,1.3f,9.f,2.5f);
                pillar(x+sign*3.4f,z,3.1f,1.08f);
                grove(x+sign*12.5f,z-3,7.f);
            }
            fire(x-5,z-4);lamp(x-5,1.5f,z-4,0xff812b,9,7);
            crate(x+6,z-3);crate(x+7.2f,z-3);crate(x+6.6f,z-3,1.18f);
            add(R::Heal,M::Crystal,"回春草",{x+5,.52f,z+4},{.83f,1,.83f},0x54ffb1,.3f);
        }
        fire(-6.55f,-43.7f);lamp(-6.55f,1.55f,-43.7f,0xff9537,9,8);
        crate(2.65f,-43.5f);crate(3.83f,-43.5f);
        for(int i=0;i<12;++i)for(float sign:{-1.f,1.f}){
            float z=-44.f+i*8.6f;float x=road(z)+sign*(10.5f+1.8f*std::sin(i*1.2f));
            if(i%3==0)grove(x,z,5.4f+i*.25f);
            else if(i%3==1)pillar(x,z,2.1f+(i%5)*.65f);
        }
        portal(52);lamp(0,2.4f,51,0x62dfff,12,10);
        forest();place();
    }
    void card(int id){
        Valley::card(id);
        auto& m=s.space;
        std::erase_if(m.objects,[](auto& o){return o.role==R::Platform;});
        landscape(true);
        for(auto& e:s.entities){
            if(e.text=="风塔遗迹")e.name=e.text="长风谷";
            if(e.text=="风塔重明")e.name=e.text="长风归谷";
            if(e.text.starts_with("R U I N"))e.name=e.text="V A L E    O F    W I N D S";
            if(e.text.starts_with("寻找符石"))e.name=e.text="寻回六枚风印，穿过落日山门";
            if(e.text.starts_with("符石"))e.name=e.text="风印   {score}     /    用时  {time} 秒";
        }
        lamp(2.68f,1.6f,.45f,0xff7230,6,5);
        lamp(0,2.f,6,0x53ddff,8,7);
        for(int i=0;i<10;++i)grove(-12+float(i)*2.67f,11+float(i%3)*2,4.5f+i%4);
        forest();place();
    }
};
