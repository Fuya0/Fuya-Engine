// The expedition is an editable project. There are no world coordinates in
// the player. Routes, the logbook, character tracks and camps serialize normally.
void frontierGame(Project& p){
    using T=Trigger;using P=Prize;
    p.title="雾海行纪";p.sceneName="序幕  /  风帆";p.onWin=2;
    p.assets.push_back({"eclipse.glb",Kind::Mesh,bossGlb()});
    for(int k=0;k<3;++k)p.assets.push_back({"clan"+std::to_string(k)+".png",Kind::Image,tile(7+k)});
    p.assets.push_back({"atlas.lua",Kind::Lua,R"lua(-- Each actor owns its state. Edit the landmarks, then hot-reload.
local log=fuya.state
log.visited=log.visited or {}
log.count=log.count or 0
log.metres=log.metres or 0
local places={{0,-40,"望风台"},{-130,-36,"丹枫集"},{127,34,"流萤港"},
              {0,145,"蓝杉庭"},{0,202,"悬日塔"},{115,-110,"镜湖"},{-130,125,"栖星台"}}
function update(self,dt)
    if not player_x then return end
    local x,z=player_x,player_z
    if log.last then
        local dx,dz=x-log.last.x,z-log.last.z
        local d=math.sqrt(dx*dx+dz*dz)
        if d<3 then log.metres=log.metres+d end
    end
    log.last={x=x,z=z}
    local place="无名原野"
    for i,v in ipairs(places) do
        local r=(i==6 and 44 or 25)
        if (x-v[1])^2+(z-v[2])^2 < r*r then
            place=v[3]
            if not log.visited[i] then
                log.visited[i]={when=total_time,quest=quest_id}
                log.count=log.count+1
            end
            break
        end
    end
    self.text=place.."    "..log.count.." / "..#places.."    ·    "..math.floor(log.metres).." m"
end
)lua"});
    for(int id:{1,4,5}){
        auto& card=id==1?static_cast<Scene&>(p):p.scenes.emplace_back();
        card.sceneId=id;
        Highlands v(card,1);v.card(id);
        auto& m=card.space;
        auto title=[&](int i,const char* text){card.entities.at(i).name=card.entities.at(i).text=text;};
        if(id==1){
            title(1,"T H E    M I S T   /   A T L A S");
            title(2,"雾海行纪");title(3,"循着三枚风印的回声，绘完最后一张海图。");
            title(4,"进入原野");title(5,"M  地图     Shift  疾跑     F  交谈");
            title(6,"C  继续旅程     F2  存档     F3  读档");
            m.camera={{-1.66f,1.36f,0},4,3,5.8f,44,false};
            m.light=1.26f;m.sun={-.6f,.75f,-.5f};
            for(auto& o:m.objects)if(o.mesh=="ranger.glb"){o.pos.x=.47f;o.rotation.y=210;}
            for(int i=0;i<2;++i){
                auto& ring=v.add(R::Decor,M::Ring,"寻风仪",{1.24f,2.51f,3.2f+i*.26f},{5.75f-i*.6f,5.75f-i*.6f,.2f},
                    i?0x6ce2e5:0xe8a049,.22f);
                ring.rotation.z=i*45.f;
            }
        }else if(id==4){
            card.sceneName="尾声  /  风门重启";title(2,"风帆归港");title(3,"海图补全了。今晚，失航的船都能回家。");
        }else{card.sceneName="重整行装";title(3,"按 C 从旅程存档继续，或从营地重新出发。");}
    }
    auto& s=p.scenes.emplace_back();
    s.sceneId=2;s.sceneName="雾海  /  风之原";s.onWin=4;s.onLose=5;s.goal=3;
    Highlands v(s,1);v.initialize();
    auto& m=s.space;m.frontier={true,31415,24,2,"spruce.obj",true};m.clearEnemies=false;
    m.theme=3;m.speed=9;m.fall=-12;m.light=1.32f;m.sun={-.50f,.67f,.67f};m.camera={{0,.64f,0},0,9,6.35f,59,true};
    auto& t=m.terrain;t.span=512;t.n=257;t.grass=mapNames[0];t.rock=mapNames[1];
    t.heights.resize(t.n*t.n);t.paint.resize(t.n*t.n);
    // Each road is painted on the same triangle grid as physics and navigation.
    struct Way{float x,z;};
    constexpr Way stops[]={{0,-40},{-130,-36},{127,34},{0,145},{0,202},{115,-110},{-130,125},{0,12}};
    constexpr int roads[][2]={{0,7},{7,1},{7,2},{7,3},{1,6},{1,0},{6,3},{2,3},{3,4},{2,5},{0,5}};
    auto strip=[](float x,float z,Way a,Way b){
        float dx=b.x-a.x,dz=b.z-a.z;
        float k=std::clamp(((x-a.x)*dx+(z-a.z)*dz)/(dx*dx+dz*dz),0.f,1.f);
        return std::hypot(x-a.x-k*dx,z-a.z-k*dz);
    };
    for(int iz=0;iz<t.n;++iz)for(int ix=0;ix<t.n;++ix){
        auto [x,unused,z]=t.point(ix,iz);
        float d=1000;
        for(auto& r:roads)d=std::min(d,strip(x,z,stops[r[0]],stops[r[1]]));
        float valley=std::clamp((d-5)*.03f,0.f,1.f);
        float rim=std::max(0.f,std::max(std::abs(x),std::abs(z))-223);
        float basin=std::hypot(x-115,z+110);
        float h=4.6f+1.5f*std::sin(z*.064f)+1.13f*std::cos(.063f*x+.026f*z)+
            .7f*std::cos(x*.12f-z*.042f)+.033f*std::max(0.f,z)+rim*.62f;
        h+=valley*(7+4.6f*std::cos(.054f*x+.061f*z)+2.85f*std::sin(x*.13f-z*.08f));
        h=std::lerp(-.43f+.12f*std::sin(.18f*z),h,std::clamp((basin-42+3*std::cos(x*.16f))/26,0.f,1.f));
        auto i=iz*t.n+ix;t.heights[i]=h;
        t.paint[i]=static_cast<unsigned char>(255*std::clamp(std::max(3.22f-d+.52f*std::cos(.64f*x-z*.75f),1.35f-h),0.f,1.f));
    }
    v.actor(0,-40,false,false,0);auto& hero=m.objects.front();hero.health=195;hero.name="绘图师  ·  砚";applyTrailPreset(hero);
    s.lives=195;
    Entity log;log.id=1;log.name="越野手记";log.script="atlas.lua";log.shape=Shape::Label;log.ui=true;
    log.x=-350;log.y=-65;log.w=212;log.h=16;log.color=0xd5f8eb;s.entities.push_back(log);
    // Markers and silhouettes remain visible at range. Trim, roofs, textiles
    // and their local textures only live inside the streaming window.
    auto detail=[&](M mesh,const char* name,V3 pos,V3 size,unsigned color,float glow=0)->Object3D&{
        auto& o=v.add(R::Decor,mesh,name,pos,size,color,glow);o.streamed=true;return o;
    };
    auto sanctuary=[&](float x,float z,int clan){
        constexpr unsigned hue[]{0xff702c,0x28cdb6,0x70aeff};
        constexpr const char* signs[]{"丹枫集","流萤港","蓝杉庭"};
        unsigned tint=hue[clan];
        v.relic(x,z);m.objects.back().name=signs[clan];m.objects.back().size={1.1f,1.94f,1.1f};
        v.lamp(x,2,z,tint,13,9);
        v.fire(x+5,z-7);m.objects.back().name=std::string(signs[clan])+"篝火";
        v.lamp(x+5,1.5f,z-7,0xff8842,9,8);
        for(int i=0;i<8;++i){
            float a=.39269908f+i*.78539816f,dx=std::sin(a),dz=std::cos(a);
            float px=x+dx*10,pz=z+dz*10;
            float ht=i%2?4.3f:6.1f;
            v.pillar(px,pz,ht,1.55f);
            detail(M::Cylinder,"塔环",{px,ht,pz},{2.12f,.48f,2.12f},0xe6ae5d,.04f);
            detail(M::Pyramid,"彩釉瓦",{px,ht+1.12f,pz},{2.47f,1.88f,2.47f},tint,.08f).rotation.y=45;
            auto& sigil=detail(M::Box,"风纹旗",{px-dx,ht-1.55f,pz-dz},{1.38f,2.96f,.14f},0xffffff);
            sigil.rotation.y=a*57.29578f;sigil.albedoMap="clan"+std::to_string(clan)+".png";
            detail(M::Crystal,"风铃",{px-dx,ht-3.15f,pz-dz},{.47f,.72f,.47f},tint,.63f);
        }
        for(int i=0;i<3;++i){
            float scale=7-i*1.44f;
            auto& ring=v.add(R::Decor,M::Ring,"天穹道标",{x,13.75f,z+i*.36f},{scale,scale,.38f},i==1?tint:0xffcb76,.42f);
            ring.rotation.z=i*22.5f;ring.rotation.y=clan==2?0.f:58.f;
        }
        v.add(R::Decor,M::Crystal,"云心",{x,13.75f,z},{1.5f,3.16f,1.5f},tint,.82f);
        v.actor(x+2,z-3,true);auto& sentry=m.objects.back();
        sentry.brain=sentryTree();sentry.health=78;sentry.pace=3.7f;sentry.vision=300;sentry.awareness=14;
    };
    for(int k=0;k<3;++k)sanctuary(stops[k+1].x,stops[k+1].z,k);
    v.fire(-4,-35);m.objects.back().name="望风台";v.lamp(-4,1.8f,-35,0xfa7535,10,7);
    v.shrine(0,-22,1.22f);v.shrine(0,167,1.66f);
    for(float side:{-1.f,1.f}){
        v.grove(side*8,-29,10);v.grove(side*11,-20,8);
        for(int j=0;j<4;++j){
            float x=side*(3.52f+j*.18f),z=-35+j*3.4f;
            v.pillar(x,z,1.15f,.63f);
            detail(M::Crystal,"泊灯",{x,1.61f,z},{.48f,.83f,.48f},0xffb538,.5f);
        }
    }
    // An aqueduct frames the first fork in the road.
    for(int i=-6;i<=6;++i){
        float x=i*9.f+4.5f,z=12+.22f*x;
        if(i==3||i==-4)continue;
        float height=16-t.height(x,z);
        v.pillar(x,z,height,1.63f);
        for(float f:{.36f,.86f,.98f})detail(M::Cylinder,"铜箍",{x,height*f,z},{2.24f,.46f,2.24f},0xeab363);
        auto& beam=v.add(R::Decor,M::Box,"凌空栈道",{x,height,z},{9.45f,1.17f,2.4f},0xf4dbaf);
        beam.rotation.y=-12.4f;
        detail(M::Box,"风帆",{x,height-2.56f,z-1},{1.29f,4.3f,.14f},i%2?0x167381:0xc74531);
        detail(M::Pyramid,"望楼",{x,height+1.48f,z},{3.1f,2.13f,3.1f},0x216f82);
    }
    v.add(R::Decor,M::Ring,"悬日",{0,14,12},{9,9,.8f},0xffcb57,.55f);
    for(int i=0;i<14;++i){
        float a=i*.448799f;
        for(auto pos:{stops[4],stops[6],stops[5]}){
            float r=pos.z<0?23.f:14.f;
            float x=pos.x+r*std::sin(a+.2244f),z=pos.z+r*std::cos(a+.2244f);
            float height=pos.z>180?10+(i%3)*2.f:pos.z<0?2.18f:3.55f;
            v.pillar(x,z,height,1.68f);
            detail(M::Crystal,"观星石",{x,height+1.3f,z},{1.3f,2.7f,1.3f},pos.z>180?0xff7845:0x58eaff,.54f);
        }
    }
    for(auto pos:{stops[5],stops[6]}){
        v.fire(pos.x+3,pos.z);m.objects.back().name=pos.x<0?"栖星台":"镜湖";
        v.add(R::Heal,M::Crystal,"星草",{pos.x,1,pos.z},{1,1.65f,1},0x62ffd1,.38f);
        for(int j=0;j<3;++j){
            auto& rim=v.add(R::Decor,M::Ring,"天球仪",{pos.x,6,pos.z},{10,10,.44f},j?0xf6b965:0x43d4ed,.42f);
            rim.rotation.y=j*60.f;
        }
    }
    v.actor(0,202,true,false,180,1.54f);auto& keeper=m.objects.back();
    keeper.name="悬日塔  ·  碎帆者";keeper.mesh="eclipse.glb";keeper.pace=3.86f;keeper.mass=440;
    keeper.vision=340;keeper.awareness=18;keeper.health=480;keeper.damage=24;keeper.reach=3;keeper.brain=sentryTree();
    s.story.boss=keeper.id;s.story.entry=1;
    s.story.nodes={
        {1,0,0,T::Talk,1,"绘图师  ·  砚","风停了，船还困在雾里。我要找回三枚风印，让灯塔再唱一次。",P::Storm,2},
        {2,236,0,T::Collect,1,"追风  /  任意顺序","按住 M 看地图，在三个圆环下收集风印。",P::Blade,3},
        {3,472,0,T::Collect,2,"追风  /  第二枚","跟随金色菱形，靠近篝火按 F 可以治疗。",P::Ward,4},
        {4,708,0,T::Collect,3,"追风  /  第三枚","寻找最后一枚风印。按 2 使用星盾。",P::Armor,5},
        {5,708,145,T::Boss,1,"悬日塔  /  回声","前往北境击败碎帆者。闪出红圈后反击。",P::Heal,6},
        {6,472,145,T::Talk,1,"绘图师  ·  砚","有回音了！穿过北方的金环，就能把海图带回港口。",P::None,0}};
    v.portal(222);
    for(auto& o:m.objects)if(o.role==R::Exit)o.name="归航之门";v.place(); // Ground all authored landmarks.
    p.activate(2);
}
