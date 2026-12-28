// Relief chart built from the physical height field and the painted trails.
struct Survey {
    Terrain source;
    bool water{};
    std::string pixels;
    std::uint64_t revision{0x4641594100000000ull};
    static constexpr int size=512;
    float cx{},cz{},extent{};
    ImageView raster(const Terrain& t,bool lake,V3 player){
        float nextX=t.endless?std::round(player.x/256)*256:0;
        float nextZ=t.endless?std::round(player.z/256)*256:0;
        // Keep the current sheet near a grid boundary to avoid flickering
        // and rebuilding the entire chart when the player turns in place.
        if(t.endless&&source.endless&&std::abs(player.x-cx)<160&&std::abs(player.z-cz)<160){
            nextX=cx;nextZ=cz;
        }
        if(nextX!=cx||nextZ!=cz||t!=source||water!=lake){
            cx=nextX;cz=nextZ;extent=t.endless?1536.f:t.span;
            source=t;water=lake;++revision;
            pixels.resize(size*size*4);
            // Reuse lattice samples across neighbouring chart pixels. In the
            // default landscape this evaluates ~150k heights instead of 1.57M.
            const float step=t.step();
            const int left=int(std::floor(t.gridX(cx-extent*.5f-2)))-1;
            const int top=int(std::floor(t.gridZ(cz-extent*.5f-2)))-1;
            const int stride=t.endless&&step>=2.f?int(std::ceil((extent+4)/step))+5:0;
            std::vector<float> chart(stride*stride);
            for(int v=0;v<stride;++v)for(int u=0;u<stride;++u)
                chart[v*stride+u]=t.sample(left+u,top+v);
            auto elevation=[&](float x,float z){
                if(!stride)return t.height(x,z);
                float u=float(t.gridX(x)-left),v=float(t.gridZ(z)-top);
                int i=int(u),j=int(v);u-=i;v-=j;
                if(i<0||i+1>=stride||j<0||j+1>=stride)return t.height(x,z);
                const auto* a=chart.data()+j*stride+i;
                return u+v<=1?a[0]*(1-u-v)+a[1]*u+a[stride]*v:
                    a[stride+1]*(u+v-1)+a[stride]*(1-u)+a[1]*(1-v);
            };
            for(int row=0;row<size;++row)for(int col=0;col<size;++col){
                float x=cx+(col/float(size)-.5f)*extent,z=cz+(.5f-row/float(size))*extent;
                float h=elevation(x,z);
                float slope=std::clamp((h-elevation(x-2,z+2))*.22f,-.36f,.4f);
                V3 base=V3{34,83,75}+V3{3.7f,2.1f,1.9f}*std::clamp(h,0.f,36.f);
                base=base*(1-slope);
                if(std::abs(h-std::round(h/3)*3)<.11f)base=base*1.23f;
                if(t.trail(int(std::round(t.gridX(x))),int(std::round(t.gridZ(z))))>100)base={193,171,115};
                if(lake&&h<.12f)base=h<0?V3{33,105,145}:V3{131,212,205};
                int off=(row*size+col)*4;
                auto byte=[](float value){return char(std::clamp(int(value),0,255));};
                pixels[off]=byte(base.z);pixels[off+1]=byte(base.y);pixels[off+2]=byte(base.x);pixels[off+3]='\xff';
            }
        }
        return {revision,pixels,size,size};
    }
};
void atlasHud(Canvas& c,const Scene& scene,const World& world,const Object3D& hero,float w,float h){
    static thread_local Survey sheet;
    auto& m=world.space;float side=std::min(h-86,w-398),x=w*.5f-side*.5f-133,y=(h-side)*.5f;
    float rail=x+side+26;
    auto cream=rgb(0xffedcd),gold=rgb(0xffcd72),jade=rgb(0x75f1db),mist=rgb(0xadcccf),ink=rgb(0x0a1d2a,.94f);
    auto title=[&](std::wstring text,float at,float line,float s,Color hue){
        c.text(text,at,line,235,28,s,hue,Align::Left,true);
    };
    c.rect(0,0,w,h,rgb(0x061827,.73f));
    c.rect(x-12,y-12,side+294,side+24,ink,14);
    c.sprite(sheet.raster(m.terrain,m.frontier.lake,hero.pos),x,y,side,side);
    for(int i=1;i<8;++i){
        float d=i*side/8;
        c.line(x+d,y,x+d,y+side,rgb(0xcfefe5,.15f),1);c.line(x,y+d,x+side,y+d,rgb(0xcfefe5,.15f),1);
    }
    c.outline(x,y,side,side,rgb(0xd7c996,.7f),1);
    auto point=[&](V3 v){return Vec2{x+(.5f+(v.x-sheet.cx)/sheet.extent)*side,y+(.5f-(v.z-sheet.cz)/sheet.extent)*side};};
    title(L"N",x+16,y+4,16,cream);
    face(c,cream,{{x+22,y+27},{x+16,y+45},{x+22,y+41},{x+28,y+45}});
    // Reserve symbols first, then try several label positions. Dense towns
    // should never cover the hero, another label or a quest marker.
    struct Area{float x,y,w,h;};
    std::vector<Area> occupied;
    auto reserve=[&](Vec2 p,float r){occupied.push_back({p.x-r,p.y-r,2*r,2*r});};
    reserve(point(hero.pos),12);
    for(auto& o:m.objects)if(o.role==Role3D::Pickup||o.role==Role3D::Beacon||o.role==Role3D::Exit||o.id==scene.story.boss)
        reserve(point(o.pos),o.role==Role3D::Beacon?4.f:8.f);
    auto caption=[&](Vec2 p,const std::wstring& tag,Color hue){
        float width=12+13.f*tag.size();
        for(auto delta:{Vec2{-width*.5f,12},Vec2{-width*.5f,-33},Vec2{13,-10},Vec2{-13-width,-10},
                        Vec2{12,13},Vec2{-width-12,13},Vec2{12,-34},Vec2{-width-12,-34},Vec2{13,36},Vec2{-width-13,36}}){
            float sx=p.x+delta.x,sy=p.y+delta.y;
            if(sx<x||sy<y||sx+width>x+side||sy+21>y+side)continue;
            if(std::any_of(occupied.begin(),occupied.end(),[&](const Area& area){
                return sx<area.x+area.w+1&&sx+width+1>area.x&&sy<area.y+area.h+1&&sy+22>area.y;
            }))continue;
            occupied.push_back({sx,sy,width,21});
            c.line(p.x,p.y,std::clamp(p.x,sx,sx+width),std::clamp(p.y,sy,sy+21),hue,1);
            c.rect(sx,sy,width,21,ink,4);c.text(tag,sx,sy,width,21,12,hue,Align::Center,true);
            break;
        }
    };
    for(auto& o:m.objects){
        bool boss=o.id==scene.story.boss;
        if(o.role!=Role3D::Pickup&&o.role!=Role3D::Beacon&&o.role!=Role3D::Exit&&!boss)continue;
        Vec2 p=point(o.pos);
        if(p.x<x||p.y<y||p.x>x+side||p.y>y+side)continue;
        if(o.role==Role3D::Beacon){
            c.circle(p.x,p.y,4,ink);c.circle(p.x,p.y,2.8f,rgb(0xff9e62));
            if(o.name.find("篝火")==std::string::npos){
                auto tag=wide(o.name).substr(0,6);
                caption(p,tag,cream);
            }
            continue;
        }
        auto tone=!o.visible?mist:boss?rgb(0xff8765):o.role==Role3D::Exit?jade:gold;
        c.circle(p.x,p.y,8,ink);c.ring(p.x,p.y,7,tone,1.1f);
        if(o.visible)face(c,tone,{{p.x,p.y-5},{p.x+3,p.y},{p.x,p.y+5},{p.x-3,p.y}});
        if(o.role==Role3D::Exit)continue; // The exit sits above the tower.
        auto label=wide(o.name.substr(0,o.name.find("  ·"))).substr(0,8);
        caption(p,label,tone);
    }
    auto pos=point(hero.pos);
    auto* destination=m.find(world.expedition.destination);
    if(destination){
        auto pin=point(destination->pos);
        float dx=pin.x-pos.x,dy=pin.y-pos.y;
        float u=1;
        if(std::abs(dx)>.01f)u=std::min(u,((dx<0?x+12:x+side-12)-pos.x)/dx);
        if(std::abs(dy)>.01f)u=std::min(u,((dy<0?y+12:y+side-12)-pos.y)/dy);
        if(u>0)pin={pos.x+u*dx,pos.y+u*dy};
        c.line(pos.x,pos.y,pin.x,pin.y,rgb(0x80fbe3,.8f),1.4f);
        c.ring(pin.x,pin.y,11,jade,2.4f);
    }
    float a=m.camera.yaw*.0174532925f;
    auto tip=[&](float r,float angle){return Vec2{pos.x+r*std::sin(angle),pos.y-r*std::cos(angle)};};
    c.circle(pos.x,pos.y,11,ink);c.ring(pos.x,pos.y,10,jade,1.5f);
    face(c,jade,{tip(8,a),tip(7,a+2.4f),pos,tip(7,a-2.4f)});
    title(L"F U Y A   /   A T L A S",rail,y+3,12,gold);
    title(wide(scene.sceneName),rail,y+39,22,cream);
    for(auto& e:world.entities)if(e.visible&&e.ui&&e.shape==Shape::Label&&!e.script.empty()&&e.x<0){title(wide(e.text).substr(0,27),rail,y+75,14,jade);break;}
    c.line(rail,y+114,rail+224,y+114,rgb(0x355260),1);
    title(L"最近地标   /   直线距离",rail,y+125,13,mist);
    std::vector<std::pair<float,std::wstring>> entries;
    for(auto& o:m.objects)if(o.visible&&(o.role==Role3D::Beacon||o.role==Role3D::Pickup||o.id==scene.story.boss||o.role==Role3D::Exit))
        entries.emplace_back(std::hypot(hero.pos.x-o.pos.x,hero.pos.z-o.pos.z),wide(o.name));
    std::sort(entries.begin(),entries.end());
    for(int i=0;i<std::min(int(entries.size()),6);++i){
        auto& [d,name]=entries[i];float at=y+160+30*i;
        title(name.substr(0,name.find(L"  ·")).substr(0,9),rail,at,14,cream);
        c.text(std::to_wstring(int(std::round(d)))+L" m",rail+152,at,70,28,13,jade,Align::Right,true);
    }
    c.line(rail,y+354,rail+224,y+354,rgb(0x355260),1);
    title(L"Q / E   切换导航点",rail,y+362,14,gold);
    if(destination)title(L"导航     "+wide(destination->name).substr(0,10),rail,y+390,14,jade);
    else title(std::to_wstring(int(m.terrain.span))+L" m     /     北向上",rail,y+390,13,mist);
    if(m.coordinates.enabled){
        auto wp=m.absolute(hero.pos);
        auto stamp=L"X "+std::to_wstring(std::llround(wp.x))+L"   Z "+std::to_wstring(std::llround(wp.z))+L"   /   原点 "+std::to_wstring(m.shifts);
        c.rect(x+6,y+side-29,side-12,23,ink,4);c.text(stamp,x+8,y+side-29,side-16,23,12,cream,Align::Center,true);
    }else if(m.terrain.endless&&side>480)
        title(L"X  "+std::to_wstring(int(hero.pos.x))+L"    Z  "+std::to_wstring(int(hero.pos.z))+L"     /    1.54 km",rail,y+422,14,mist);
    title(L"松开 M   返回原野",rail,y+side-29,14,jade);
}
