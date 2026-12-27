// The adventure HUD is a screen-space layer shared by editor and player.
namespace {
#include "atlas.inl"
void expeditionHud(Canvas& c,const Project& project,const Scene& scene,const World* world,bool debug){
    const auto& m=world&&world->space.enabled?world->space:scene.space;
    const Object3D* hero=nullptr;
    for(auto& o:m.objects)if(o.visible&&o.role==Role3D::Player){hero=&o;break;}
    if(!hero)return;
    const float unit=std::min(project.width/960.f,project.height/540.f);
    const float w=project.width/unit,h=project.height/unit;
    Local frame(c,0,0,0,unit,unit);
    const auto ink=rgb(0x0c1926,.89f),gold=rgb(0xffd685),fog=rgb(0xe7f4f0),mint=rgb(0x70edcb);
    if(world&&world->atlas&&m.frontier.enabled&&m.terrain.valid()){
        atlasHud(c,scene,*world,*hero,w,h);return;
    }
    if(m.frontier.enabled){
        c.rect(18,131,217,29,ink,8);
        c.text(L"M",27,132,22,26,13,gold,Align::Center,true);
        std::wstring readout=L"按住打开地图";
        if(world)for(auto& e:world->entities)if(e.visible&&e.ui&&e.shape==Shape::Label&&!e.script.empty()&&e.x<0&&!e.text.empty()){readout=wide(e.text).substr(0,25);break;}
        c.text(readout,51,132,181,26,readout.size()>20?11.f:12.f,mint,Align::Left,true);
    }
    auto* state=world&&world->expedition.player?&world->expedition:nullptr;
    auto* pilot=state?&state->actors.front():nullptr;
    int hp=pilot?pilot->hp:hero->health,maxHp=pilot?pilot->maxHp:hero->health;
    auto bar=[&](float x,float y,float width,float height,float pct,Color fill){
        c.rect(x,y,width,height,rgb(0x030c16,.95f),height*.5f);
        auto span=std::clamp(pct,0.f,1.f)*width;
        if(span>1)c.rect(x,y,span,height,fill,std::min(span,height)*.5f);
    };
    auto diamond=[&](float x,float y,float r,Color color){
        face(c,color,{{x-r,y},{x,y-r*1.28f},{x+r,y},{x,y+r*1.28f}});
    };
    auto& cam=m.camera;
    auto eye=eyePoint(cam),forward=viewForward(cam);
    constexpr float rad=.01745329252f;
    V3 right{std::cos(cam.yaw*rad),0,-std::sin(cam.yaw*rad)};
    V3 up{-right.z*std::sin(cam.pitch*rad),std::cos(cam.pitch*rad),right.x*std::sin(cam.pitch*rad)};
    auto dot=[](V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
    auto projectPoint=[&](V3 p,Vec2& out){
        auto ray=p-eye;auto z=dot(ray,forward);
        if(z<.2f)return false;
        float k=h*.5f/(z*std::tan(.5f*cam.fov*rad));
        out={w*.5f+dot(ray,right)*k,h*.5f-dot(ray,up)*k};
        return out.x>=0&&out.y>=0&&out.x<w&&out.y<h;
    };
    if(state)for(auto& enemy:state->actors){
        if(enemy.id==hero->id||enemy.hp<=0)continue;
        auto* o=m.find(enemy.id);if(!o)continue;
        if(debug){
            auto from=o->pos;
            for(size_t i=std::max(0,enemy.nextCorner);i<enemy.route.size();++i){
                auto dest=enemy.route[i]+V3{0,.14f,0};
                Vec2 a,b;
                if(projectPoint(from,a)&&projectPoint(dest,b)){
                    c.line(a.x,a.y,b.x,b.y,rgb(0x0c2435),5);c.line(a.x,a.y,b.x,b.y,mint,2);
                    c.circle(b.x,b.y,4,gold);
                }
                from=dest;
            }
        }
        if(enemy.id==scene.story.boss||(!enemy.awake&&enemy.hp==enemy.maxHp))continue;
        Vec2 v;
        if(!projectPoint(o->pos+V3{0,o->size.y*.68f,0},v)||v.y<38||v.y>h-30)continue;
        bool warning=enemy.swing>0&&enemy.swing<=.42f;
        c.rect(v.x-37,v.y-5,74,11,ink,5);
        bar(v.x-34,v.y-2,68,5,float(enemy.hp)/enemy.maxHp,rgb(warning?0xffc550:0xf16354));
        if(warning){
            diamond(v.x,v.y-22,10,rgb(0xf03526));
            c.text(L"!",v.x-10,v.y-35,20,24,16,fog,Align::Center,true);
            bar(v.x-35,v.y+7,70,3,enemy.swing/.4f,rgb(0xff542e));
        }
    }
    if(pilot&&pilot->hit>0)c.outline(2,2,w-4,h-4,rgb(0xff4027,pilot->hit*4),10);
    c.rect(18,16,226,68,ink,12);c.rect(30,29,3,17,gold,1);
    c.text(wide(scene.sceneName),41,21,178,28,16,fog,Align::Left,true);
    c.text(std::to_wstring(hp),172,22,57,24,16,mint,Align::Right,true);
    bar(30,53,202,8,float(hp)/std::max(1,maxHp),hp*3<maxHp?rgb(0xff755e):mint);
    bar(30,67,202,4,pilot?1-pilot->dashDelay/.88f:1,gold);
    int enemies=state?state->enemies:0;
    if(!state)for(auto& o:m.objects)if(o.visible&&o.role==Role3D::Enemy)++enemies;
    c.rect(18,91,217,33,ink,9);
    diamond(34,107,6,gold);
    if(scene.story.boss&&!scene.goal){
        c.text(state&&state->kills==enemies?L"首领已击败":L"首领挑战",46,91,106,33,14,gold,Align::Left,true);
        c.text(L"最终战",140,91,82,33,14,fog,Align::Left,true);
    }else{
        c.text((m.frontier.enabled?L"风印  ":scene.story.entry?(scene.goal?L"线索  ":L"封印  "):m.terrain.valid()?L"风印  ":L"符石  ")+std::to_wstring(world?world->score:0)+L" / "+std::to_wstring(scene.goal),46,91,85,33,14,gold,Align::Left,true);
        c.text(L"守卫  "+std::to_wstring(state?state->kills:0)+L" / "+std::to_wstring(enemies),133,91,96,33,14,fog,Align::Left,true);
    }
    // Heading-relative radar with clamped edge markers for distant objectives.
    const float rx=w-82,ry=82;
    c.circle(rx,ry,62,ink);c.ring(rx,ry,60,rgb(0xe2c78e,.77f),1.5f);
    c.ring(rx,ry,34,rgb(0x93bac9,.28f),1);
    c.line(rx-54,ry,rx+54,ry,rgb(0xb6cde3,.16f),1);
    c.line(rx,ry-55,rx,ry+55,rgb(0xb6cde3,.16f),1);
    for(auto& o:m.objects){
        if(!o.visible)continue;
        auto delta=o.pos-hero->pos;float x=dot(delta,right),y=delta.x*right.z-delta.z*right.x;
        if(m.frontier.enabled&&std::hypot(x,y)>55&&o.role!=Role3D::Pickup&&o.role!=Role3D::Exit&&o.id!=scene.story.boss)continue;
        float k=std::min(m.frontier.enabled?1.1f:3.1f,52/std::max(.01f,std::hypot(x,y)));x=rx+x*k;y=ry+y*k;
        switch(o.role){
        case Role3D::Pickup:diamond(x,y,3.7f,gold);break;
        case Role3D::Enemy:c.circle(x,y,3.6f,rgb(0xff6d62));break;
        case Role3D::Heal:c.circle(x,y,2.3f,mint);break;
        case Role3D::Exit:c.ring(x,y,5,m.unlocked?mint:fog,2);break;
        case Role3D::Beacon:c.circle(x,y,2.4f,rgb(0xff9748));break;
        default:break;
        }
    }
    if(state&&state->destination){
        if(auto* destination=m.find(state->destination)){
            auto d=destination->pos-hero->pos;
            float r=std::hypot(d.x,d.z),k=53/std::max(.01f,r);
            float x=rx+dot(d,right)*k,y=ry+(d.x*right.z-d.z*right.x)*k;
            c.line(rx,ry,x,y,rgb(0x63ffe1,.52f),1.5f);c.circle(x,y,7,ink);diamond(x,y,5,mint);
            c.rect(rx-71,ry+94,142,24,ink,8);
            auto label=wide(destination->name).substr(0,6)+L"   "+std::to_wstring(int(r))+L" m";
            c.text(label,rx-70,ry+94,140,24,13,mint,Align::Center,true);
        }
    }
    face(c,fog,{{rx,ry-7},{rx+5,ry+5},{rx,ry+3},{rx-5,ry+5}});
    if(m.terrain.valid()&&state){
        float best=1e9f;
        const Object3D* target=nullptr;
        for(auto& o:m.objects)if(o.visible){
            if(m.frontier.enabled&&!m.unlocked&&world&&world->score>=scene.goal&&scene.story.boss){
                if(o.id!=scene.story.boss)continue;
            }else if(m.unlocked?o.role!=Role3D::Exit:(o.role!=Role3D::Pickup&&(!m.clearEnemies||o.role!=Role3D::Enemy)))continue;
            float r=std::hypot(o.pos.x-hero->pos.x,o.pos.z-hero->pos.z);
            if(r<best){best=r;target=&o;}
        }
        if(target){
            const wchar_t* tag=target->role==Role3D::Exit?L"风门":target->role==Role3D::Enemy?(target->id==scene.story.boss?L"首领":L"守卫"):(scene.story.entry&&!m.frontier.enabled)?L"线索":L"风印";
            c.rect(rx-58,ry+67,116,24,ink,8);
            c.text(std::wstring(tag)+L"    "+std::to_wstring(int(std::round(best)))+L" m",rx-56,ry+67,112,24,13,gold,Align::Center,true);
        }
    }
    if(state&&!m.frontier.enabled&&state->comboWindow>0&&pilot->chain>1){
        c.text(std::to_wstring(pilot->chain)+L" 连击",27,132,135,36,23,ink,Align::Left,true);
        c.text(std::to_wstring(pilot->chain)+L" 连击",26,130,135,36,23,gold,Align::Left,true);
    }
    if(world&&state&&(scene.story.entry||scene.story.boss||world->journal.gear)){
        auto& j=world->journal;
        auto* q=scene.story.find(j.node);
        auto panel=rgb(0x081622,.94f),mist=rgb(0xaac6d5),pink=rgb(0xff8b79);
        auto txt=[&](std::wstring v,float x,float y,float width,float size,Color col,Align align=Align::Left){
            c.text(v,x,y,width,24,size,col,align,true);
        };
        for(auto& a:state->actors)if(a.id==scene.story.boss&&a.hp>0){
            if(m.frontier.enabled){
                auto delta=m.find(a.id)->pos-hero->pos;
                if(std::hypot(delta.x,delta.z)>32)continue;
            }
            auto mid=w*.5f;
            c.rect(mid-178,17,356,54,panel,10);
            diamond(mid-156,36,7,pink);
            txt(wide(m.find(a.id)->name),mid-138,23,210,16,gold);
            txt(a.hp*2<=a.maxHp?L"Ⅱ    狂怒":L"Ⅰ    噬忆",mid+47,23,110,13,pink,Align::Right);
            bar(mid-156,51,312,7,float(a.hp)/a.maxHp,pink);
            if(j.windup>0){
                c.rect(mid-115,81,230,32,rgb(0x741f26,.92f),6);
                txt(L"裂地重击     K  闪出红圈",mid-109,85,218,15,fog,Align::Center);
                const float radius=a.hp*2<=a.maxHp?3.5f:2.85f;
                Vec2 prev{};bool have=false;
                for(int i=0;i<=72;++i){
                    V3 pt=j.target+V3{radius*std::cos(i*.08726646f),0,radius*std::sin(i*.08726646f)};
                    pt.y=m.terrain.valid()?m.terrain.height(pt.x,pt.z)+.08f:j.target.y-.87f;
                    Vec2 now;bool seen=projectPoint(pt,now);
                    if(have&&seen)c.line(prev.x,prev.y,now.x,now.y,rgb(0xff4539,.88f),3);
                    prev=now;have=seen;
                }
            }
        }
        const bool talk=q&&(q->trigger==Trigger::Talk||q->trigger==Trigger::Choice);
        if(!talk&&!j.bag){
            c.rect(18,h-96,456,77,panel,9);
            c.rect(18,h-87,3,56,gold,1);
            diamond(39,h-73,5,gold);
            txt(q?wide(q->speaker):L"任务完成   /   前往圆环",53,h-85,403,15,gold);
            auto todo=q?wide(q->text):L"跟随雷达上的青色圆环，穿过山门。";
            if(todo.size()>29)todo=todo.substr(0,28)+L"…";
            txt(todo,36,h-55,425,14,fog);
            auto action=[&](float x,int key,const wchar_t* name,int flag,float cd,float max,Color hue){
                bool open=(j.gear&flag)!=0;
                c.rect(x,h-88,109,68,panel,10);
                c.circle(x+21,h-65,12,open?hue:mist);
                txt(std::to_wstring(key),x+9,h-77,24,14,panel,Align::Center);
                txt(name,x+42,h-77,65,16,open?hue:mist);
                txt(!open?L"尚未习得":cd?std::to_wstring(int(std::ceil(cd)))+L" 秒":L"已就绪",x+12,h-52,84,12,fog,Align::Center);
                if(open)bar(x+9,h-27,91,3,1-cd/max,hue);
            };
            action(w-251,1,L"风雷",4,j.storm,4.2f,rgb(0x85dbff));
            action(w-134,2,L"星盾",8,j.ward,10,mint);
            c.rect(w-249,h-121,222,26,ink,6);
            txt(L"I   行装      J   连击      K   闪避",w-246,h-120,216,13,fog,Align::Center);
            if(world->messageClock>0||m.unlocked){
                c.rect(w*.5f-173,h-141,346,30,ink,9);
                txt(world->messageClock>0?wide(world->hint):L"山门已开启",w*.5f-170,h-138,340,14,mint,Align::Center);
            }
        }
        if(j.noticeTime>0&&!j.bag){
            float y=talk?100:h-182;
            c.rect(w*.5f-152,y,304,33,panel,7);
            txt(wide(j.notice),w*.5f-150,y+4,300,15,gold,Align::Center);
        }
        if(talk&&!j.bag){
            c.rect(0,0,w,h,rgb(0x020a17,.2f));
            float x=w*.5f-349;
            c.rect(x,h-174,698,150,panel,12);
            c.rect(x+32,h-174,88,3,gold,1);
            diamond(x+34,h-143,7,gold);
            txt(wide(q->speaker),x+52,h-155,460,18,gold);
            auto line=wide(q->text);
            // Long user text pages through the dialogue every five seconds.
            size_t start=line.size()>70?(size_t(world->time/5)%((line.size()+69)/70))*70:0;
            for(int i=0;i<2&&start+i*35<line.size();++i)
                txt(line.substr(start+i*35,35),x+30,h-120+i*27,638,17,fog);
            c.line(x+30,h-61,x+666,h-61,rgb(0xa5cced,.24f),1);
            txt(q->trigger==Trigger::Choice?L"F   选择左项       G   选择右项":L"F   继续对话    ›",x+25,h-56,642,14,mint,Align::Right);
        }
        if(j.bag){
            c.rect(0,0,w,h,rgb(0x040e19,.54f));float x=w*.5f-238;
            c.rect(x,78,476,380,panel,15);
            txt(L"行装    /    装备与技能",x+28,108,332,21,gold);
            txt(L"I    返回",x+328,108,116,14,fog,Align::Right);
            const wchar_t* labels[]={L"1    烬辉剑",L"2    星纹甲",L"风雷",L"星盾"};
            const wchar_t* details[]={L"挥剑伤害 +16",L"受到的攻击伤害降低 35%",L"7.5 米内造成 68 伤害",L"恢复 36 生命，免伤 2.1 秒"};
            for(int n=0;n<4;++n){
                unsigned flag=1u<<n;bool have=j.gear&flag;
                float y=153+55.f*n;
                c.rect(x+24,y,428,46,rgb(0x203749),7);
                txt(labels[n],x+38,y+11,110,16,have?gold:mist);
                txt(details[n],x+147,y+11,209,13,fog);
                txt(!have?L"未获得":n>=2?L"已习得":(j.equipped&flag)?L"已装备":L"已卸下",x+350,y+11,84,14,have?mint:mist,Align::Right);
            }
            txt(L"按 1 / 2 切换装备        F2 存档    F3 读档",x+29,379,420,14,mist);
            txt(j.noticeTime>0?wide(j.notice):L"任务节点   "+std::to_wstring(j.completed)+L"     /     施法   "+std::to_wstring(j.casts),x+29,410,420,14,gold);
        }
        return;
    }
    std::wstring hint=world&&world->messageClock>0?wide(world->hint):
        m.unlocked?L"星门已开启    /    前往光环":L"左键 / J  连击      K  闪避      空格  跳跃      Shift  疾跑      右键  视角";
    if(world&&world->finishClock>0)hint=world->success?L"封印解除":L"旅者倒下了";
    float length=std::min(w-28.f,std::clamp(24+10.1f*float(hint.size()),268.f,642.f));
    c.rect((w-length)/2,h-49,length,32,ink,10);
    c.text(hint,(w-length)/2+6,h-49,length-12,32,14,m.unlocked?gold:fog,Align::Center,true);
}
}
