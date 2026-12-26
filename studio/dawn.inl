// A complete editable campaign. The player knows only the scene records,
// event graph, and task graph. There are no level numbers in game logic.
void dawnChapter(Scene& scene,bool west){
    using T=Trigger;using P=Prize;
    Highlands valley(scene,west?1:2);
    valley.region();
    auto& s=scene.story;
    auto& m=scene.space;
    if(auto* hero=m.find(1))hero->name="守灯人  ·  岚";
    s.entry=1;
    if(west){
        s.nodes={
            {1,0,0,T::Talk,1,"守灯人  ·  岚","三天前，哥哥砸碎了灯塔的透镜。今晚潮水就要漫过村口。",P::None,2},
            {2,237,0,T::Choice,1,"渡口铁匠","他留下两件东西。你先带哪一件？     F  烬辉剑      G  星纹甲",P::None,3,4},
            {3,474,0,T::Talk,1,"铁匠","这把剑能切开影甲。等你拿齐三枚镜片，我会把甲送到山口。",P::Blade,5},
            {4,474,133,T::Talk,1,"铁匠","甲上有他刻的星图。先平安回来，拿到镜片后再来取剑。",P::Armor,5},
            {5,711,67,T::Collect,3,"寻光  /  01","沿山道收集三枚金色镜片，拼回透镜。",P::Storm,6},
            {6,711,211,T::Defeat,4,"寻光  /  02","清除四名影卫。按 1 呼唤风雷，打击身边的敌人。",P::Heal,7},
            {7,474,266,T::Talk,1,"镜中残音  ·  哥哥","别把它装回去。灯塔一直在烧我们的记忆。你还记得母亲的名字吗？",P::None,8},
            {8,237,266,T::Talk,1,"岚","我想了很久，竟连她的脸也记不清了。我得去哨站找灯塔的账簿。",P::Blade,0}};
        scene.graph.nodes[1].text="按 F 继续对话";
        for(auto& o:m.objects)if(o.role==R::Pickup)o.name="失落镜片";
    }else{
        m.terrain.grass="amber.png";
        s.nodes={
            {1,0,0,T::Talk,1,"哨站抄写员","铁匠送来了最后一件行装。铜匣里有三页旧账，盖着守灯人的印。",P::Armor,2},
            {2,236,0,T::Collect,1,"灰烬档案  /  01","找到第一张金色账页，解读旧日契约。",P::Ward,3},
            {3,472,0,T::Talk,1,"旧契约  ·  第七条","每燃灯一夜，取一户人家最珍贵的记忆。末行签的竟是我的名字。",P::None,4},
            {4,708,0,T::Cast,1,"灰烬档案  /  02","按 2 施放星盾回复生命，或按 1 对影卫施放风雷。",P::None,5},
            {5,708,147,T::Collect,3,"灰烬档案  /  03","收齐三页账簿。小心侧翼斥候。",P::Heal,6},
            {6,472,147,T::Defeat,5,"灰烬档案  /  04","击破哨站五名影卫的封锁。",P::None,7},
            {7,236,147,T::Talk,1,"岚","最后一页夹着母亲的星图。月光也能引潮，只要有人敢熄灭塔火。",P::None,0}};
        scene.graph.nodes[1].text="调查落日哨站";
        for(auto& o:m.objects){
            if(o.mesh=="spruce.obj")o.color=o.color==0x1e6255?0x823533:0xde7536;
            if(o.role==R::Pickup)o.name="灯塔账页";
        }
    }
    // A broken aqueduct and distant, suspended lenses mark the skyline.
    for(int i=0;i<10;++i){
        float x=(west?1.f:-1.f)*19,z=i*9.f-40,deck=11.f+.056f*(z+40);
        float foot=m.terrain.height(x,z);
        if(i==4||i==7)continue;
        valley.add(R::Decor,M::Cylinder,"引潮水道  /  桥墩",{x,(foot+deck)*.5f,z},{2,deck-foot,2},0xc39574);
        valley.add(R::Decor,M::Box,"引潮水道  /  断梁",{x,deck,z},{2.55f,1.24f,9.3f},0xe0c89c);
        for(float f:{.14f,.76f,.89f,.98f}){
            auto& band=valley.add(R::Decor,M::Cylinder,"桥墩箍环",{x,foot+(deck-foot)*f,z},{2.44f,.32f,2.44f},
                f>.9f?0xecab58:0x686685);
            band.metallic=.68f;
        }
        valley.add(R::Decor,M::Box,"琉璃渠",{x,deck+.69f,z},{1.87f,.21f,9.05f},west?0x55d6e8:0xff9552,.4f);
        for(float k:{-1.f,1.f}){
            auto& brace=valley.add(R::Decor,M::Box,"廊桥拱撑",{x,deck-1.68f,z+1.67f*k},{1.22f,.72f,4.35f},0x926445);
            brace.rotation.x=-k*35;
        }
        auto& banner=valley.add(R::Decor,M::Box,"渡口旗",{x+(west?-1.05f:1.05f),deck-3.2f,z},{.11f,3.68f,1.42f},west?0x315b80:0x842b32);
        banner.rotation.y=west?37.f:-37.f;
        valley.add(R::Decor,M::Crystal,"浮空导光石",{x,deck+2,z},{.74f,2,.74f},west?0x56ffea:0xff8c3e,.52f);
    }
    for(float side:{-1.f,1.f}){
        auto& ring=valley.add(R::Decor,M::Ring,"远方镜轮",{side*12,16,58},{10,10,1},0xffce73,.14f);
        ring.rotation.z=22;
    }
}
void dawnSpire(Scene& scene){
    using T=Trigger;using P=Prize;
    Highlands v(scene,2);v.initialize();v.landscape(true);
    auto& m=scene.space;auto& t=m.terrain;
    m.theme=2;m.light=1.46f;m.speed=7;m.camera.distance=6.8f;m.camera.pitch=14;
    t.rock="basalt.png";t.grass="frost.png";
    for(int iz=0;iz<t.n;++iz)for(int ix=0;ix<t.n;++ix){
        auto [x,y,z]=t.point(ix,iz);auto radius=std::hypot(x,z);
        auto i=iz*t.n+ix;
        t.heights[i]=std::max(0.f,radius-24.f)*(.28f+.14f*std::sin(.13f*x+.38f*z));
        t.paint[i]=radius<16||std::abs(x)<2.5f?255:0;
    }
    v.actor(0,-15,false,false,0);
    auto& hero=m.objects.back();hero.health=185;hero.states[5].name="sprint";hero.states[6].name="jump";hero.states[7].name="dash";
    v.actor(0,6,true,false,180,1.68f);
    auto& boss=m.objects.back();
    boss.name="烛渊  ·  噬忆者";boss.health=850;boss.mass=550;boss.damage=30;boss.awareness=25;
    boss.vision=320;boss.memory=24;boss.reach=3.12f;boss.pace=3.35f;boss.brain=sentryTree();boss.mesh="eclipse.glb";boss.color=0xffffff;
    scene.story.boss=boss.id;scene.story.entry=1;
    scene.story.nodes={
        {1,0,0,T::Talk,1,"塔心  ·  烛渊","交出你哥哥的名字，我便让海潮退去。",P::None,2},
        {2,236,0,T::Talk,1,"岚","他叫望川。这个名字，你拿不走。",P::None,3},
        {3,472,0,T::Boss,1,"最终战  /  塔心","击败烛渊。看到红圈按方向键和 K 闪出落点。",P::Heal,4},
        {4,472,145,T::Talk,1,"望川","岚，你还记得我！快，把透镜转向月亮。",P::None,5},
        {5,236,145,T::Talk,1,"岚","潮水退了。母亲叫晚禾。明天，我们一起把她的名字刻在塔门上。",P::None,0}};
    for(int i=0;i<20;++i){
        float a=i*.314159265f,x=std::sin(a)*18.5f,z=std::cos(a)*18.5f;
        if(i==0||i==10)continue;
        v.pillar(x,z,6+(i%3)*1.25f,1.82f);
        v.add(R::Decor,M::Crystal,"月晷",{x,7.6f+(i%3)*1.25f,z},{1.26f,2.82f,1.26f},0x67dfff,.72f);
        if(i%2==0)v.lamp(x*.91f,2.25f,z*.91f,0x17caff,16,10);
    }
    for(float sign:{-1.f,1.f}){
        v.fire(5.4f*sign,-9);v.lamp(5.4f*sign,1.4f,-9,0xff8034,12,7);
        v.add(R::Heal,M::Crystal,"回春草",{sign*9,.65f,2},{.72f,1.1f,.72f},0x7affbc,.55f);
        v.add(R::Decor,M::Ring,"星环",{sign*9,12,22},{12,12,1.2f},0xeeb26a,.24f);
    }
    for(int i=0;i<3;++i){
        float d=14.f-3.5f*i;
        v.add(R::Decor,M::Ring,"天顶星盘",{0,13,24+i*.6f},{d,d,1.f},i%2?0x65ddff:0xffcc72,.37f).rotation.z=22.f*i;
    }
    v.lamp(0,3,3,0xff5250,17,13);v.lamp(0,3,-12,0x79dfff,9,9);
    v.portal(18);v.forest();v.place();
}
void dawnGame(Project& p){
    p.title="逐光之誓";p.sceneName="序章  /  被遗忘的名字";p.onWin=2;
    p.assets.push_back({"eclipse.glb",Kind::Mesh,bossGlb()});
    p.assets.push_back({"amber.png",Kind::Image,tile(7)});
    p.assets.push_back({"basalt.png",Kind::Image,tile(8)});
    p.assets.push_back({"frost.png",Kind::Image,tile(9)});
    for(int id=1;id<=8;++id){
        Scene& s=id==1?static_cast<Scene&>(p):p.scenes.emplace_back();
        s.sceneId=id;
        if(id==2||id==3){
            s.sceneName=id==2?"01   风铃渡":"02   落日哨站";
            s.onWin=id==2?3:6;s.onLose=id==2?5:7;dawnChapter(s,id==2);
        }else if(id==6){
            s.sceneName="03   镜月高台";s.onWin=4;s.onLose=8;dawnSpire(s);
        }else{
            bool start=id==1,win=id==4;
            if(!start)s.sceneName=win?"尾声  /  破晓":"重试  "+std::to_string(id==5?1:id==7?2:3);
            Highlands(s,start?1:2).card(start?1:win?4:5);
            auto& m=s.space;
            if(start||win){
                m.theme=start?2:0;
                auto& e=s.entities;
                auto label=[&](int i,const char* t){e.at(i).name=e.at(i).text=t;};
                label(1,start?"O A T H    O F    D A W N":"E P I L O G U E    /    破 晓");
                label(2,start?"逐光之誓":"潮落天明");
                label(3,start?"循着遗失的名字，登上最后一座灯塔":"兄妹守着月光，渡口再无人忘记故乡。");
                label(4,start?"踏上旅途":"再启旅途");
                if(start){
                    label(5,"F  对话      I  行装      J  连击      K  闪避");
                    label(6,"C  继续旅程       F2  存档      F3  读档");
                    m.light=1.5f;
                    // The ring at the back of the terrace frames the traveller.
                    std::erase_if(m.objects,[](auto& o){return o.role==R::Exit||o.role==R::Beacon||o.role==R::Light||o.name=="门楣";});
                    auto& terrain=m.terrain;terrain.rock="basalt.png";terrain.grass="frost.png";
                    Highlands set(s,1);
                    m.camera.yaw=2;m.camera.pitch=4;m.camera.distance=5.9f;
                    for(auto& o:m.objects)if(o.mesh=="ranger.glb"){o.rotation.y=206;o.pos.x=.43f;}
                    for(int i=0;i<2;++i){
                        auto& halo=set.add(R::Decor,M::Ring,"月相仪",{1.08f,2.67f,2.85f+i*.08f},{6.48f-i*.94f,6.48f-i*.94f,.29f},i?0x81e9ff:0xebbb6a,i?.33f:.09f);
                        halo.rotation.z=i*40.f;
                    }
                    for(int i=0;i<18;++i){
                        float a=i*.349066f;
                        set.add(R::Decor,M::Crystal,"星盘刻度",{1.08f+3.17f*std::sin(a),2.67f+3.17f*std::cos(a),2.55f},
                            {.21f,i%3?.54f:.98f,.21f},0xffda86,.4f).rotation.z=-i*20.f;
                    }
                    set.lamp(1.26f,2,1.72f,0x36bffd,11,6);
                    set.lamp(-1.47f,2,-2,0xff9125,8,6);
                    set.lamp(2,2,-2,0xffc890,4,6);
                    for(int n=0;n<4;++n){
                        float z=-1.4f+2.9f*n;
                        for(float side:{-1.f,1.f}){
                            float x=.5f+side*3.31f;
                            set.pillar(x,z,.8f,.55f);
                            set.add(R::Decor,M::Crystal,"月灯",{x,1.3f,z},{.48f,1.08f,.48f},0x52e7ff,.84f);
                        }
                    }
                }
            }else{
                for(auto& e:s.entities)if(e.shape==Shape::Button&&e.target==2)e.target=id==5?2:id==7?3:6;
            }
        }
    }
    p.activate(2);
}
