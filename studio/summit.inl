// Optional CC0 source meshes are copied into the ordinary project library.
// Published games embed their data, without any connection to the authoring SDK.
bool summitPass(Project& p,std::string& error){
    std::wstring path(32768,L'\0');
    DWORD n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if(!n||n>=path.size()){error="无法定位扫描资源包";return false;}
    path.resize(n);
    auto root=fs::path(path).parent_path()/L"assets"/L"scan";
    for(auto* id:{"boulder_01.glb","rock_moss_set_01.glb","fern_02.glb"}){
        if(!importAsset(p,root/id,error)){error=std::string(id)+"  "+error;return false;}
    }
    auto enable=[](Space& m){
        m.virtualGeometry=m.virtualTextures=m.temporal=m.closeFocus=true;
        for(auto& o:m.objects)if(o.mesh=="ranger.glb"){
            o.color=0xffffff;o.authoredMaterial=true;o.glow=0;
        }
    };
    p.title="岩冠之境";p.sceneName="岩冠隘口  /  日晷古道";
    auto& m=p.space;enable(m);
    m.weather.mist=.53f;m.weather.cloudCover=.42f;
    m.post.saturation=.78f;m.post.contrast=1.065f;m.post.exposure=-.29f;m.post.vignette=.29f;
    m.sun={-.65f,.55f,-.52f};m.light=1.68f;
    auto add=[](Space& scene,const char* mesh,const char* label,V3 at,float height,float yaw){
        Object3D o;
        o.id=scene.nextId();o.role=R::Decor;o.shape=M::Model;
        o.mesh=mesh;o.name=label;o.color=0xffffff;o.authoredMaterial=true;
        o.pos=at;o.size={height,height,height};o.rotation.y=yaw;
        o.detail.nearRatio=3.55f;o.detail.farRatio=7.5f;
        scene.objects.emplace_back(std::move(o));
    };
    auto ground=[&](float x,float z,float h){return V3{x,m.terrain.height(x,z)+h,z};};
    auto rock=[&](float x,float z,float height,float yaw,bool large){
        auto at=ground(x,z,height*(large?.31f:.28f));
        add(m,large?"boulder_01.glb":"rock_moss_set_01.glb",large?"蚀岩  /  岩脊":"苔石  /  林下",at,height,yaw);
        // Preserve the route through the pass. A smaller solid represents the
        // buried core, independent of the visible cluster selection or LOD.
        if(height>1.1f){
            Object3D o;o.role=R::Wall;o.shape=M::Box;o.id=m.nextId();o.name="蚀岩  /  岩芯";
            o.size=V3{.73f,.58f,.79f}*height;o.pos=at-V3{0,height*.12f,0};o.rotation.y=yaw;o.color=0x53514b;o.lightMarker=false;
            m.objects.emplace_back(std::move(o));
        }
        return at;
    };
    auto fern=[&](float x,float z,float height,float yaw){
        auto at=ground(x,z,height*.40f);
        add(m,"fern_02.glb","羽蕨  /  林缘",at,height,yaw);
        return at;
    };
    auto cliff=rock(4.78f,-894.9f,2.63f,24,true);
    rock(3.31f,-895.76f,.69f,120,false);
    rock(6.9f,-890.f,3.4f,116,true);
    rock(-5.92f,-893.86f,2.32f,194,true);
    rock(-4.35f,-894.8f,.93f,90,false);
    rock(-8.f,-887.f,4.3f,105,true);
    auto leaf=fern(2.92f,-896.75f,.71f,35);
    fern(3.96f,-896.91f,.43f,195);
    fern(2.63f,-895.74f,.41f,158);
    fern(-3.43f,-894.9f,.68f,21);
    fern(-2.31f,-894.32f,.4f,100);
    for(float side:{-1.f,1.f}){
        for(int i=0;i<9;++i){
            float z=-891.f+i*2.07f;
            fern(side*(3.51f+.69f*std::sin(i*4.f)),z,.34f+.13f*(i%4),105.f*i*side);
            if(i%3==1)rock(4.7f*side,z-.81f,1.01f,121.f*i,false);
        }
        for(int i=0;i<5;++i){
            float z=-844.f+i*35.21f;
            rock(side*(6.f+i*.74f),z,2.64f+float(i%3),side*95.f*i,true);
            fern(side*(4.1f+i*.48f),z-1,.74f,42.f*i);
        }
    }
    auto& hero=*m.find(1);
    auto focus=hero.pos;
    auto old=m.marks;
    m.marks={
        {"古道全景",{focus+V3{0,.53f,2.4f},0,8,10.32f,51,false}},
        {"旅人面容",{focus+V3{-.021f,.323f,.11f}*hero.size.y,156,1,1.03f,25,false}},
        {"护肩与甲片",{focus+V3{0,.128f*hero.size.y,0},202,9,1.02f,32,false}},
        {"风蚀岩壁",{cliff+V3{-.49f,.18f,-.99f},39,7,2.91f,40,false}},
        {"林下羽蕨",{leaf,11,24,1.63f,32,false}}
    };
    for(auto& mark:old)if(m.marks.size()<24)m.marks.push_back(mark);
    for(auto& level:p.scenes)if(level.sceneId==1){
        auto& lobby=level.space;enable(lobby);
        auto title=[&](size_t index,const char* label){auto& e=level.entities.at(index);e.text=label;e.name=label;};
        title(1,"S U M M I T    /    T H E    S T O N E    P A S S");
        title(2,"岩冠之境");title(3,"沿日晷古道北行，找回三枚风印。");
        title(4,"踏入隘口   ·   空格");title(5,"F7   近景观察      F4   画质      M   地图");
        lobby.sun={-.52f,.41f,-.74f};lobby.light=1.51f;
        lobby.camera={{-1.12f,1.62f,0},4,1,4.85f,40,false};
        for(auto& o:lobby.objects)if(o.mesh=="ranger.glb"){o.pos.x=.38f;o.rotation.y=204;}
        add(lobby,"boulder_01.glb","蚀岩",{2.08f,.38f,1.31f},2.02f,45);
        add(lobby,"fern_02.glb","羽蕨",{1.4f,.25f,-.71f},.78f,65);
    }
    return true;
}
