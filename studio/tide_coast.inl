// A curved lateen sail and a swept hull, kept as two ordinary OBJ assets.
std::string schoonerMesh(bool canvas){
    std::string mesh;
    auto v=[&](float x,float y,float z){
        mesh+="v "+std::to_string(x)+" "+std::to_string(y)+" "+std::to_string(z)+"\n";
    };
    auto tri=[&](int i,int j,int k){
        mesh+="f "+std::to_string(i)+" "+std::to_string(j)+" "+std::to_string(k)+"\n";
    };
    for(int i=0;i<=12;++i){
        float u=i/12.f,x=2*u-1,bow=1-x*x;
        if(canvas){
            float y=u,w=1-.975f*u;
            for(int j=0;j<=6;++j){
                float t=j/6.f;
                v(w*t+.12f*u,y+.11f*t*w,.21f*std::sin(t*3.14159f)*w);
            }
        }else{
            float r=.03f+.97f*bow;
            v(x,1.4f-.45f*bow,-r);v(x,.34f-.34f*bow,-.52f*r);
            v(x,.34f-.34f*bow,.52f*r);v(x,1.4f-.45f*bow,r);
        }
    }
    int n=canvas?7:4;
    for(int i=0;i<12;++i)for(int j=0;j<(canvas?6:4);++j){
        int a=i*n+j+1,b=i*n+(j+1)%n+1;
        tri(a,b,b+n);tri(a,b+n,a+n);
        if(canvas){tri(a,b+n,b);tri(a,a+n,b+n);}
    }
    return mesh;
}
float tidalShelf(float x,float z,float h){
    // A narrow walkable breakwater, with the original forks kept above water.
    float distance=std::hypot((x-2)*.74f,(z+5)*1.38f);
    float radius=std::max(0.f,distance+3*std::sin(x*.17f)*std::cos(z*.24f));
    float edge=std::clamp((radius-46)/22,0.f,1.f);
    float lane=std::abs(x+.4f*std::sin(z*.33f));
    float shelf=std::lerp(.54f+.07f*std::cos(z*.27f),-2.4f,std::clamp((lane-4)/5,0.f,1.f));
    float cove=std::max(shelf,1.3f-.053f*std::hypot(x+27,z-1)*std::hypot(x+27,z-1));
    return std::lerp(cove,h,edge*edge*(3-2*edge));
}
// Called after grounding. These heights are absolute, relative to the sea.
void buildHarbour(Project& p,Highlands& v,Space& m){
    p.assets.push_back({"lateen.obj",Kind::Mesh,schoonerMesh(true)});
    p.assets.push_back({"keel.obj",Kind::Mesh,schoonerMesh(false)});
    auto make=[&](M shape,const char* label,V3 pos,V3 size,unsigned tint)->Object3D&{
        return v.add(R::Decor,shape,label,pos,size,tint);
    };
    auto boat=[&](float x,float z,float sc,float bearing,unsigned sail){
        float a=bearing*.017453293f;
        auto part=[&](M type,const char* name,float left,float y,V3 size,unsigned tint)->Object3D&{
            auto& o=make(type,name,{x+sc*left*std::cos(a),sc*y,z-sc*left*std::sin(a)},size*sc,tint);
            o.rotation.y=bearing;return o;
        };
        part(M::Model,"海燕 / 船身",0,.52f,{10,1.93f,2.68f},0x914933).mesh="keel.obj";
        part(M::Cylinder,"海燕 / 桅杆",-.84f,4.4f,{.2f,7.45f,.2f},0x3a2930);
        part(M::Model,"海燕 / 风帆",1.27f,4.79f,{4.1f,6.24f,1.2f},sail).mesh="lateen.obj";
        auto& jib=part(M::Model,"海燕 / 前帆",-2.32f,3.83f,{2.56f,4.71f,.7f},0xffe8c6);
        jib.mesh="lateen.obj";jib.rotation.y+=180;
        part(M::Box,"海燕 / 旌旗",-1.62f,7.93f,{1.74f,.52f,.1f},0xffb835);
        part(M::Box,"海燕 / 横桁",.84f,1.67f,{4.7f,.13f,.13f},0x613b26);
        part(M::Box,"海燕 / 舱板",-.18f,1.06f,{7.8f,.16f,1.84f},0xda974a);
        part(M::Box,"海燕 / 尾舱",-2.92f,1.51f,{1.82f,.91f,1.41f},0x254858);
        part(M::Box,"海燕 / 顶篷",-2.88f,2,{2.12f,.12f,1.57f},0xe38c30);
        for(int i=0;i<5;i++){
            float u=i*1.35f-2.7f;
            auto& port=part(M::Sphere,"海燕 / 舷窗",u,.76f,{.35f,.35f,.13f},0xffc362);
            port.pos=port.pos+V3{-std::sin(a),0,-std::cos(a)}*(sc*(1.22f-.042f*u*u));
            port.glow=.32f;
        }
    };
    boat(13,-14,.92f,27,0xd64924);boat(-15,9,1.31f,-13,0x0e97aa);boat(34,13,1.48f,-34,0xd45125);
    // Carved buttresses support the upper aqueduct. Each voussoir is an
    // ordinary editable prop so designers can use it as a path stamp.
    for(int arch:{-2,-1,1,2})for(int i=0;i<9;++i){
        float a=(i+.5f)*.34906585f;
        float x=arch*9.f+4.48f*std::cos(a);
        auto& stone=make(M::Box,i==4?"拱心石":"拱券",
            {x,10.45f+4.48f*std::sin(a),12.f+.22f*x},
            {i==4?1.78f:1.22f,1.79f,i==4?2.4f:1.77f},i==4?0xf4ba5f:0xe3d5b8);
        stone.rotation.z=a*57.29578f;
    }
    for(float side:{-1.f,1.f}){
        float x=side*4.5f,z=12+.22f*x;
        make(M::Cylinder,"引潮桥 · 石墩",{x,.7f,z},{3.38f,2.45f,3.38f},0x44566b);
        make(M::Cylinder,"引潮桥 · 金箍",{x,2.1f,z},{3.6f,.42f,3.6f},0xf8b246);
        make(M::Box,"引潮桥 · 幡",{x,6.84f,z-1.06f},{1.36f,6.54f,.14f},0x086087);
        make(M::Box,"引潮桥 · 织金",{x,3.96f,z-1.17f},{1.44f,.22f,.14f},0xf8c263);
        make(M::Box,"引潮桥 · 海徽",{x,7.13f,z-1.17f},{.84f,.84f,.12f},0xffd777).rotation.z=45;
        make(M::Box,"引潮桥 · 玉饰",{x,7.13f,z-1.29f},{.52f,.52f,.12f},0x418f92).rotation.z=45;
        // Coiled mooring lines strung between bronze bollards.
        for(int i=0;i<4;++i)for(int j=0;j<3;++j){
            float z0=-19+i*5.5f+j*5.5f/3.f;
            auto& rope=make(M::Box,"泊舟索",{side*3.43f,j==1?.92f:1.08f,z0+.916667f},
                            {.072f,.072f,1.89f},0xb57a45);
            rope.rotation.x=float(1-j)*10;
        }
    }
    for(int i=0;i<23;++i){
        float a=i*2.399963f;
        float r=5.4f+std::sin(i*5.f)*1.67f;
        float size=2.35f+std::cos(i*32.f)*1.4f;
        auto& rock=make(M::Model,"西岬礁石",{-27+r*std::sin(a),.22f,1+r*std::cos(a)},
            {size*1.39f,size,size*1.12f},i%3?0x56657b:0x89a49a);
        rock.mesh="crag.obj";rock.rotation.y=a*57.29578f;rock.rotation.z=17;
    }
    auto turret=[&](M form,float y,float diameter,float height,unsigned color){
        make(form,"海岬灯塔",{-27,y,1},{diameter,height,diameter},color);
    };
    turret(M::Cylinder,2,8,3.5f,0x435068);
    for(int k=0;k<5;k++)turret(M::Cylinder,4.75f+k*2.7f,5.3f-.42f*k,2.8f,k%2?0xc53a2a:0xffe7b2);
    turret(M::Cylinder,17,6.6f,.66f,0x304462);
    turret(M::Cylinder,17.5f,5.5f,.4f,0xe59544);
    for(int k=0;k<8;k++){
        float a=k*.78539816f;
        make(M::Cylinder,"灯室铜柱",{-27+1.98f*std::cos(a),19,1+1.98f*std::sin(a)},{.21f,3,.21f},0x422531);
    }
    make(M::Crystal,"昼夜之火",{-27,19,1},{2.62f,3,2.62f},0xffc961).liveSurface=5;
    turret(M::Pyramid,22,6.9f,3.4f,0x136780);
    turret(M::Cylinder,24,.28f,3.5f,0xd08125);
    v.lamp(-27,19,1,0xff9245,32,28);
    for(int i=0;i<4;i++){
        float a=i*1.57079633f;
        V3 outward{std::sin(a),0,-std::cos(a)};
        for(int j=0;j<3;++j){
            auto& window=make(M::Box,"灯塔气窗",V3{-27,5+j*5.4f,1}+outward*(2.62f-j*.42f),
                              {.64f,1.27f,.17f},0x123c51);
            window.rotation.y=-a*57.29578f;
        }
    }
    for(auto& o:m.objects)if(o.name=="海岬灯塔"||o.name=="灯室铜柱"||o.name=="昼夜之火"||o.name=="灯塔气窗"||
                             (o.role==R::Light&&o.pos.x==-27&&o.pos.z==1)){
        o.pos.y*=.73f;o.size.y*=.73f;
    }
    for(float side:{-1.f,1.f})for(int i=0;i<5;++i){
        float z=-19+i*5.5f,x=side*3.43f;
        make(M::Cylinder,"潮阶 · 铜桩",{x,.57f,z},{.61f,1.45f,.61f},0x36495b);
        make(M::Cylinder,"潮阶 · 铜箍",{x,1.26f,z},{.76f,.18f,.76f},0xffbb53);
        make(M::Crystal,"潮阶 · 引航晶",{x,1.78f,z},{.69f,.86f,.69f},0x7fefff).liveSurface=4;
    }
    m.marks={
        {"潮汐栈道",{{0,2.17f,-33},-3,10,12,61,false}},
        {"海燕扬帆",{{13,2.8f,-14},-30,6,16,48,false}},
        {"西岬灯塔",{{-26,7,1},-35,8,29,46,false}},
        {"镜湖星盘",{{115,4,-110},16,14,41,49,false}},
        {"朱砂古关",{{-350,m.terrain.height(-350,-285)+12,-285},-24,18,56,51,false}},
        {"四方群山",{{0,0,0},10,68,1200,56,false}}
    };
}
