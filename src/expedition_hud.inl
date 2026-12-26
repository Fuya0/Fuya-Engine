// The adventure HUD is a screen-space layer shared by editor and player.
namespace {
void expeditionHud(Canvas& c,const Project& project,const Scene& scene,const World* world,bool debug){
    const auto& m=world&&world->space.enabled?world->space:scene.space;
    const Object3D* hero=nullptr;
    for(auto& o:m.objects)if(o.visible&&o.role==Role3D::Player){hero=&o;break;}
    if(!hero)return;
    const float unit=std::min(project.width/960.f,project.height/540.f);
    const float w=project.width/unit,h=project.height/unit;
    Local frame(c,0,0,0,unit,unit);
    const auto ink=rgb(0x0c1926,.89f),gold=rgb(0xffd685),fog=rgb(0xe7f4f0),mint=rgb(0x70edcb);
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
        if(!enemy.awake&&enemy.hp==enemy.maxHp)continue;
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
    c.text((m.terrain.valid()?L"风印  ":L"符石  ")+std::to_wstring(world?world->score:0)+L" / "+std::to_wstring(scene.goal),46,91,85,33,14,gold,Align::Left,true);
    c.text(L"守卫  "+std::to_wstring(state?state->kills:0)+L" / "+std::to_wstring(enemies),133,91,96,33,14,fog,Align::Left,true);
    // Heading-relative radar with clamped edge markers for distant objectives.
    const float rx=w-82,ry=82;
    c.circle(rx,ry,62,ink);c.ring(rx,ry,60,rgb(0xe2c78e,.77f),1.5f);
    c.ring(rx,ry,34,rgb(0x93bac9,.28f),1);
    c.line(rx-54,ry,rx+54,ry,rgb(0xb6cde3,.16f),1);
    c.line(rx,ry-55,rx,ry+55,rgb(0xb6cde3,.16f),1);
    for(auto& o:m.objects){
        if(!o.visible)continue;
        auto delta=o.pos-hero->pos;float x=dot(delta,right),y=delta.x*right.z-delta.z*right.x;
        float k=std::min(3.1f,52/std::max(.01f,std::hypot(x,y)));x=rx+x*k;y=ry+y*k;
        switch(o.role){
        case Role3D::Pickup:diamond(x,y,3.7f,gold);break;
        case Role3D::Enemy:c.circle(x,y,3.6f,rgb(0xff6d62));break;
        case Role3D::Heal:c.circle(x,y,2.3f,mint);break;
        case Role3D::Exit:c.ring(x,y,5,m.unlocked?mint:fog,2);break;
        case Role3D::Beacon:c.circle(x,y,2.4f,rgb(0xff9748));break;
        default:break;
        }
    }
    face(c,fog,{{rx,ry-7},{rx+5,ry+5},{rx,ry+3},{rx-5,ry+5}});
    if(m.terrain.valid()&&state){
        float best=1e9f;
        const Object3D* target=nullptr;
        for(auto& o:m.objects)if(o.visible){
            if(m.unlocked?o.role!=Role3D::Exit:(o.role!=Role3D::Pickup&&(!m.clearEnemies||o.role!=Role3D::Enemy)))continue;
            float r=std::hypot(o.pos.x-hero->pos.x,o.pos.z-hero->pos.z);
            if(r<best){best=r;target=&o;}
        }
        if(target){
            const wchar_t* tag=target->role==Role3D::Exit?L"风门":target->role==Role3D::Enemy?L"守卫":L"风印";
            c.rect(rx-58,ry+67,116,24,ink,8);
            c.text(std::wstring(tag)+L"    "+std::to_wstring(int(std::round(best)))+L" m",rx-56,ry+67,112,24,13,gold,Align::Center,true);
        }
    }
    if(state&&state->comboWindow>0&&pilot->chain>1){
        c.text(std::to_wstring(pilot->chain)+L" 连击",27,132,135,36,23,ink,Align::Left,true);
        c.text(std::to_wstring(pilot->chain)+L" 连击",26,130,135,36,23,gold,Align::Left,true);
    }
    std::wstring hint=world&&world->messageClock>0?wide(world->hint):
        m.unlocked?L"星门已开启    /    前往光环":L"左键 / J  连击      K  闪避      空格  跳跃      Shift  疾跑      右键  视角";
    if(world&&world->finishClock>0)hint=world->success?L"封印解除":L"旅者倒下了";
    float length=std::min(w-28.f,std::clamp(24+10.1f*float(hint.size()),268.f,642.f));
    c.rect((w-length)/2,h-49,length,32,ink,10);
    c.text(hint,(w-length)/2+6,h-49,length-12,32,14,m.unlocked?gold:fog,Align::Center,true);
}
}
