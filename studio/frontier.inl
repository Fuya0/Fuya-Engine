// The expedition is an editable project. There are no world coordinates in
// the player. Routes, the logbook, character tracks and camps serialize normally.
#include "tide_coast.inl"
void frontierGame(Project& p,bool horizon,bool tides,bool wilds,bool frost){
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
    self.text=place.."  "..log.count.." / "..#places.."  ·  "..math.floor(log.metres).." m"
end
)lua"});
    if(horizon){
        p.title="苍岚远境";
        auto& script=p.assets.back().data;
        script.insert(script.find("function update"),R"lua(places[8]={-355,300,"白鲸岬"}
places[9]={-350,-285,"朱砂关"}
places[10]={344,-320,"鸣沙塔"}
places[11]={352,300,"星坠谷"}
)lua");
    }
    if(tides){
        p.title="潮汐之境";p.sceneName="序幕  /  潮声";
        if(wilds){
            p.title=frost?"霜岭遗境":"曙光边境";p.sceneName=frost?"序幕  /  冰川来信":"序幕  /  初光";
            auto& script=p.assets.back().data;
            script.insert(script.find("function update"),R"lua(places[12]={0,-896,"日晷山道"}
places[13]={0,-672,"松影哨所"}
)lua");
        }
        p.assets.push_back({"mentor.glb",Kind::Mesh,mentorGlb()});
    }
    for(int id:{1,4,5}){
        auto& card=id==1?static_cast<Scene&>(p):p.scenes.emplace_back();
        card.sceneId=id;
        Highlands v(card,1);v.card(id);
        auto& m=card.space;
        auto title=[&](int i,const char* text){card.entities.at(i).name=card.entities.at(i).text=text;};
        if(id==1){
            title(1,"T H E    M I S T   /   A T L A S");
            title(2,"雾海行纪");title(3,"循着三枚风印的回声，绘完最后一张海图。");
            if(horizon){
                title(1,"F A R    H O R I Z O N S");
                title(2,"苍岚远境");title(3,"点亮三座风庭，或循山脊去看四方奇境。");
                m.post.enabled=true;
            }
            if(tides){
                title(1,"T I D E S    /    O F    D A W N");
                title(2,"潮汐之境");title(3,"潮水淹没了旧港，沿海堤找回三枚风印。");
                m.weather.enabled=true;
            }
            if(wilds){
                title(1,"F I R S T    L I G H T    /    T H E    W I L D S");
                title(2,"曙光边境");title(3,"从南境日晷出发，追随第一缕天光。");
            }
            title(4,wilds?"踏入山道":tides?"踏上海堤":"进入原野");title(5,"M  地图     Shift  疾跑     F  交谈");
            title(6,"C  继续旅程     F2  存档     F3  读档");
            m.camera={{-1.66f,1.36f,0},4,3,5.8f,44,false};
            m.light=1.26f;m.sun={-.6f,.75f,-.5f};
            if(wilds){
                title(4,"踏入山道   ·   空格");
                title(5,"V  步行    Shift  疾跑    M  地图    F  交谈");
                m.theme=1;m.lighting=lightingPreset(1);m.sun={-.48f,.42f,-.64f};
                m.post.bloom=.17f;m.post.exposure=-.16f;
            }
            if(frost){
                title(1,"F R O S T    /    T H E    L A S T    P A S S");
                title(2,"霜岭遗境");title(3,"沿古道穿过山口，找回三枚失落的风印。");
                title(4,"进入霜岭   ·   空格");m.lighting=lightingPreset15(1);
            }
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
    auto& t=m.terrain;t.span=horizon?1024.f:512.f;
    if(horizon){
        s.sceneName="苍岚  /  四方境";m.post.enabled=true;
        m.post.bloom=.18f;m.post.exposure=-.09f;m.post.antialias=.32f;
        m.frontier.density=28;m.speed=10.4f;
    }
    if(tides){
        s.sceneName="潮汐  /  海岬湾";m.paging=true;
        m.weather={true,2.65f,.41f,.87f,1.13f,.16f,.73f};
        m.camera.pitch=8;m.camera.distance=7.3f;m.camera.fov=62;
        m.frontier.density=24;m.post.bloom=.23f;m.sun={-.47f,.56f,.62f};
    }
    if(wilds){
        t.endless=true;t.relief=1.15f;t.trailWidth=3.3f;
        t.trailPins={{0,22,-980},{0,20,-896},{0,16,-843},{0,11,-750},{0,10,-672},{0,14,-565},{0,14,-512}};
        m.lighting=lightingPreset(1);m.sun={-.38f,.38f,.81f};m.light=1.44f;m.theme=1;
        m.weather={true,2.2f,.37f,.78f,1.1f,.16f,.71f};m.frontier.density=22;
        m.camera.pitch=9;m.camera.distance=6.87f;m.camera.fov=59;
        m.post.bloom=.27f;m.post.exposure=-.15f;
    }
    t.n=257;t.grass=mapNames[0];t.rock=mapNames[1];
    t.heights.resize(t.n*t.n);t.paint.resize(t.n*t.n);
    // Each road is painted on the same triangle grid as physics and navigation.
    struct Way{float x,z;};
    constexpr Way stops[]={{0,-40},{-130,-36},{127,34},{0,145},{0,202},{115,-110},{-130,125},{0,12},{-355,300},{-350,-285},{344,-320},{352,300}};
    constexpr int roads[][2]={{0,7},{7,1},{7,2},{7,3},{1,6},{1,0},{6,3},{2,3},{3,4},{2,5},{0,5},{6,8},{8,9},{1,9},{9,10},{5,10},{10,11},{11,8},{2,11},{4,11},{8,4}};
    auto strip=[horizon](float x,float z,Way a,Way b){
        float dx=b.x-a.x,dz=b.z-a.z;
        float k=std::clamp(((x-a.x)*dx+(z-a.z)*dz)/(dx*dx+dz*dz),0.f,1.f);
        float u=x-a.x-k*dx,v=z-a.z-k*dz;
        if(horizon&&std::max({std::abs(a.x),std::abs(a.z),std::abs(b.x),std::abs(b.z)})>250){
            // Bend only the longer trails, preserving all branches at their endpoints.
            float bend=.043f*std::sin(k*6.2831853f)*std::sin(k*3.14159265f);
            u+=bend*dz;v-=bend*dx;
        }
        return std::hypot(u,v);
    };
    for(int iz=0;iz<t.n;++iz)for(int ix=0;ix<t.n;++ix){
        auto [x,unused,z]=t.point(ix,iz);
        float d=1000;
        for(auto& r:roads)if(horizon||(r[0]<8&&r[1]<8))d=std::min(d,strip(x,z,stops[r[0]],stops[r[1]]));
        float valley=std::clamp((d-5)*.03f,0.f,1.f);
        float rim=std::max(0.f,std::max(std::abs(x),std::abs(z))-(horizon?452:223));
        float basin=std::hypot(x-115,z+110);
        if(horizon){
            float inlet=5*std::sin(.113f*z)+3*std::sin(.09f*x+.08f*z);
            basin=std::min({basin,std::hypot((x+297)*.79f,(z-190)*1.2f)-28+inlet,
                            std::hypot((x-225)*1.18f,(z-343)*.86f)-16+inlet});
        }
        float h=4.6f+1.5f*std::sin(z*.064f)+1.13f*std::cos(.063f*x+.026f*z)+
            .7f*std::cos(x*.12f-z*.042f)+.033f*std::max(0.f,z)+rim*.62f;
        h+=valley*(7+4.6f*std::cos(.054f*x+.061f*z)+2.85f*std::sin(x*.13f-z*.08f));
        if(horizon){
            float outer=std::clamp((std::hypot(x,z)-180)*.009f,0.f,1.f);
            float ridges=std::cos(.021f*x-.032f*z+std::sin(.038f*z)*1.2f);
            float peaks=std::sin(.032f*x+.015f*z+1.5f*std::cos(x*.023f));
            h+=outer*(5+valley*(10+7*peaks+6*ridges));
        }
        h=std::lerp(-.43f+.12f*std::sin(.18f*z),h,std::clamp((basin-42+3*std::cos(x*.16f))/26,0.f,1.f));
        if(tides)h=tidalShelf(x,z,h);
        if(wilds&&z< -44){
            float r=std::abs(x),k=wild::blend((-z-44)/80);
            h=std::lerp(h,14+1.8f*std::sin((z+512)*.034f),k*(1-wild::blend((r-6)/32)));
            d=std::min(d,r);
        }
        auto i=iz*t.n+ix;t.heights[i]=h;
        t.paint[i]=static_cast<unsigned char>(255*std::clamp(std::max((horizon?4.3f:3.22f)-d+.52f*std::cos(.64f*x-z*.75f),1.35f-h),0.f,1.f));
    }
    v.actor(0,wilds?-896.f:-40.f,false,false,0);auto& hero=m.objects.front();hero.health=195;hero.name="绘图师  ·  砚";applyTrailPreset(hero);
    hero.footing.enabled=horizon;
    if(tides)applyBodyPreset(hero.body);
    if(wilds)hero.matching.enabled=true;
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
    if(!tides)v.shrine(0,-22,1.22f);
    v.shrine(0,167,1.66f);
    for(float side:{-1.f,1.f}){
        if(!tides){v.grove(side*8,-29,10);v.grove(side*11,-20,8);}
        for(int j=0;j<4;++j){
            float x=side*(3.52f+j*.18f),z=-35+j*3.4f;
            v.pillar(x,z,1.15f,.63f);
            detail(M::Crystal,"泊灯",{x,1.61f,z},{.48f,.83f,.48f},0xffb538,.5f);
        }
    }
    // An aqueduct frames the first fork in the road.
    for(int i=-6;i<=6;++i){
        float x=i*9.f+4.5f,z=12+.22f*x;
        if(i==3||i==-4||(tides&&(i< -3||i>2)))continue;
        float height=16-t.height(x,z);
        v.pillar(x,z,height,1.63f);
        for(float f:{.36f,.86f,.98f})detail(M::Cylinder,"铜箍",{x,height*f,z},{2.24f,.46f,2.24f},0xeab363);
        if(tides&&(i==-1||i==0))continue;
        auto& beam=v.add(R::Decor,M::Box,tides?"潮汐飞桥":"凌空栈道",{x,height,z},{9.45f,1.17f,2.4f},0xf4dbaf);
        beam.rotation.y=-12.4f;
        detail(M::Box,"风帆",{x,height-2.56f,z-1},{1.29f,4.3f,.14f},i%2?0x167381:0xc74531);
        detail(M::Pyramid,"望楼",{x,height+1.48f,z},{3.1f,2.13f,3.1f},0x216f82);
    }
    v.add(R::Decor,M::Ring,"悬日",{0,tides?12.f:14.f,12},{9,9,.8f},0xffcb57,.55f);
    if(tides){
        v.add(R::Decor,M::Ring,"流金",{0,12,12},{7.55f,7.55f,.43f},0xffc357,.58f);
        for(int j=0;j<12;++j){
            float a=j*.52359878f;
            auto& gem=v.add(R::Decor,M::Crystal,"十二刻",{3.36f*std::cos(a),12+3.36f*std::sin(a),11.86f},
                            {.48f,j%3?.77f:1.45f,.48f},0xffcb57,.63f);
            gem.rotation.z=j*30.f-90;
        }
    }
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
    if(horizon){
        // Reuse exactly the same per-vertex coverage masks as the editor brush.
        t.foliage.resize(t.heights.size());
        for(int z=0;z<t.n;++z)for(int x=0;x<t.n;++x){
            auto q=t.point(x,z);
            auto& value=t.foliage[z*t.n+x];
            if(std::hypot(q.x+21,q.z+35)<15)value=39;
            if(std::hypot(q.x-22,q.z+23)<14)value=54;
            if(std::hypot(q.x-12,q.z+39)<8)value=79;
            for(int j=0;j<4;++j){
                auto a=stops[8+j];float r=std::hypot(q.x-a.x,q.z-a.z);
                if(r<56)value=static_cast<unsigned char>(r<22?1:(j+1)*16+6);
            }
        }
        const char* names[]{"白鲸岬","朱砂关","鸣沙塔","星坠谷"};
        constexpr unsigned colors[]{0x80ffe9,0xff7454,0xffc34e,0x81aaff};
        for(int j=0;j<4;++j){
            auto [x,z]=stops[8+j];auto hue=colors[j];
            v.fire(x,z);m.objects.back().name=names[j];v.lamp(x,2,z,hue,15,12);
            v.add(R::Heal,M::Crystal,"远行露",{x+1.5f,1,z},{.83f,1.5f,.83f},hue,.47f);
            for(int k=0;k<10;++k){
                float a=k*.62831853f+.314159f,cx=std::cos(a),cz=std::sin(a);
                float u=x+cx*17,w=z+cz*17;
                if(j==0){ // Two rows of curved ivory ribs along the cape.
                    u=x+(k<5?1:-1)*10.f;w=z+6.f*(k%5-2);
                    float h=19.f-std::abs(k%5-2)*3.f;
                    auto& rib=v.add(R::Decor,M::Crystal,"鲸骨",{u,h*.43f,w},{2.7f,h,3.5f},0xf9ecd0);
                    rib.rotation.z=k<5?25.f:-25.f;
                    detail(M::Crystal,"潮光",{u,h*.9f,w},{1.42f,2.8f,1.42f},hue,.53f);
                }else if(j==1){
                    float h=10+(k%2)*3.f;
                    v.pillar(u,w,h,2.2f);detail(M::Box,"檐座",{u,h,w},{5.6f,.7f,5.6f},0xffbc66);
                    v.add(R::Decor,M::Pyramid,"赤瓦",{u,h+1.7f,w},{6.8f,3.2f,6.8f},0xd33e1e);
                    detail(M::Box,"赤帛",{u-cx*1.3f,h-3,w-cz*1.3f},{1.65f,5.45f,.22f},hue).rotation.y=90.f-a*57.29578f;
                }else if(j==2){
                    float h=k*3.1f+1.4f;
                    auto& disc=v.add(R::Decor,M::Cylinder,"鸣沙盘",{x,h,z+14},{16-k*1.1f,1.65f,16-k*1.1f},k%2?hue:0xa66f4a,.08f);
                    disc.rotation.z=4;
                    detail(M::Crystal,"琥珀",{u,1.7f,w},{1.8f,4,1.8f},hue,.54f);
                }else{
                    float h=4.f+(k%3)*4;
                    v.add(R::Decor,M::Crystal,"陨星",{u,h*.43f,w},{5,h,4},hue,.14f).rotation.x=20;
                    detail(M::Crystal,"星屑",{u-cx*1.5f,h+2,w-cz*1.5f},{1,2,1},0xf1fdff,.62f);
                }
            }
            auto& dial=v.add(R::Decor,M::Ring,names[j],{x,19,z},{16,16,1.2f},hue,.54f);
            dial.rotation.y=j*40.f;dial.rotation.x=j*13.f;
            v.add(R::Decor,M::Crystal,"天枢",{x,19,z},{3.2f,9,3.2f},0xffda88,.71f);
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
    if(tides){
        s.story.nodes[0].text="上一轮大潮吞没了旧港。找回三枚风印，点亮北境的引航灯。";
        buildHarbour(p,v,m);
    }
    if(wilds)firstLight(v,s);
    p.activate(2);
    if(horizon){ // Bake once and share each finish across the map.
        auto& world=p.space;
        world.surfaces={surfacePreset(0),surfacePreset(1),surfacePreset(2)};
        if(tides){
            world.surfaces.push_back(surfacePreset(3));
            world.surfaces.push_back(surfacePreset(4));
        }
        auto& jade=world.surfaces[0];jade.nodes[1].rgb={.25f,.52f,.48f};
        jade.nodes[3].frequency=3;jade.metal=.24f;jade.depth=.2f;jade.rough=.58f;
        for(auto& o:world.objects){
            if(tides){
                if(o.name=="泊灯"||o.name=="观星石"||o.name=="天球仪"||o.name=="潮光")o.liveSurface=4;
                if(o.name=="悬日"||o.name=="琥珀"||o.name=="天枢")o.liveSurface=5;
            }
            if(o.name=="断柱"&&o.pos.z<0&&std::abs(o.pos.x)<15)seedSurface(p,o,0);
            if(o.name=="古驿山门"||o.name=="檐座")seedSurface(p,o,1);
            if(o.name=="凌空栈道"||o.name=="鸣沙盘")seedSurface(p,o,2);
        }
        if(wilds)prefab3d::seedHarbour(world);
        if(frost){
            p.sceneName="霜岭  /  日晷古道";
            world.coordinates={true,{8712345678.125,3650.25,-4532109876.875},256};
            world.lighting=lightingPreset15(1);
            frostArt(p);
        }
    }
}
