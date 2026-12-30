// Mouse rays and terrain brushes use the collision surface's triangle split.
namespace {
constexpr const char* tasks9[]{"警戒","巡逻","追击","近战","搜查","返回","包抄","撤退"};
constexpr const char* conditions9[]{"始终","可近战","看见玩家","警觉中","残血","丢失目标","远离驻地","近距离"};
constexpr const char* motions9[]{"待机","跑步","攻击","受击","倒下","疾跑","跳跃","闪避"};
bool hitTerrain(const Terrain& t,V3 eye,V3 ray,V3& hit){
    if(!t.valid())return false;
    float delta=std::clamp(t.step()*.35f,.05f,1.f);
    float last=0;
    for(float f=delta;f<std::max(1100.f,t.span*2.5f);f+=delta){
        V3 p=eye+ray*f;
        if(!t.endless&&(std::abs(p.x)>t.span*.5f||std::abs(p.z)>t.span*.5f))continue;
        if(p.y>t.height(p.x,p.z)){last=f;continue;}
        if(last==0)return false;
        float high=f;
        for(int i=0;i<11;++i){
            float mid=(last+high)*.5f;
            V3 test=eye+ray*mid;
            if(test.y>t.height(test.x,test.z))last=mid;else high=mid;
        }
        hit=eye+ray*high;
        return true;
    }
    return false;
}
}

namespace {
constexpr const char* landscapeNames[]{"升高","降低","整平","平滑","铺路","草地","播种","清林","还原",
                                       "绘泥","擦泥","河道","坡台","路桩","岩石","木箱","四驱车"};
constexpr bool floraBrush(int mode){return mode>=6&&mode<=8;}
constexpr bool obstacleBrush(int mode){return mode>=App::Slope&&mode<=App::Truck;}
constexpr float trackRad=.01745329252f;
void chassisBody(Component& body);
void beginTrackChange(App& app,int mode){
    if(app.sculptStroke)return;
    app.s.mark(std::string(obstacleBrush(mode)?"放置":"绘制")+landscapeNames[mode]);
    app.sculptStroke=true;
}
bool insideTrack(const Terrain& t,float x,float z){
    return t.valid()&&std::isfinite(x)&&std::isfinite(z)&&std::abs(x)<=t.span*.5f&&std::abs(z)<=t.span*.5f;
}
bool isPool(const Object3D& o){
    for(const auto& c:o.behaviors)if(c.kind==ComponentKind::Body&&c.value("mode")==2&&c.value("water"))return true;
    return false;
}
// Every generated volume is an ordinary editable trigger. Subtract existing
// rectangles before adding a strip, so touching strokes never double buoyancy.
struct WaterFootprint {
    float x0,z0,x1,z1;
    bool valid()const{return x1-x0>=.01f&&z1-z0>=.01f;}
    WaterFootprint intersection(WaterFootprint other)const{
        return {std::max(x0,other.x0),std::max(z0,other.z0),std::min(x1,other.x1),std::min(z1,other.z1)};
    }
    bool extend(WaterFootprint other){
        // A single authored mesh has a 1 km maximum dimension.
        if(std::max(x1,other.x1)-std::min(x0,other.x0)>1000||
           std::max(z1,other.z1)-std::min(z0,other.z0)>1000)return false;
        auto equal=[](float x,float y){return std::abs(x-y)<.001f;};
        if(equal(x0,other.x0)&&equal(x1,other.x1)&&(equal(z1,other.z0)||equal(z0,other.z1))){
            z0=std::min(z0,other.z0);z1=std::max(z1,other.z1);return true;
        }
        if(equal(z0,other.z0)&&equal(z1,other.z1)&&(equal(x1,other.x0)||equal(x0,other.x1))){
            x0=std::min(x0,other.x0);x1=std::max(x1,other.x1);return true;
        }
        return false;
    }
};
struct RiverPart {int index;WaterFootprint area;float bottom;bool dirty;};
WaterFootprint riverFootprint(const Terrain& t,V3 point,float radius){
    // Quantized banks keep long, straight drags in a single object. Raster
    // granularity follows brush size rather than mouse frequency.
    radius=std::min(radius,499.f);
    float pitch=std::min(radius,std::max(t.step(),std::round(radius*.5f/t.step())*t.step()));
    float x=std::round(point.x/pitch)*pitch,z=std::round(point.z/pitch)*pitch;
    float half=std::min(radius*.78f+.5f*pitch,radius),extent=t.span*.5f;
    return {std::max(-extent,x-half),std::max(-extent,z-half),
                       std::min(extent,x+half),std::min(extent,z+half)};
}
bool extendRiver(App& app,V3 point,float radius,float depth){
    auto& scene=app.s.project.space;
    const auto& t=scene.terrain;
    const float level=app.riverLevel;
    auto box=riverFootprint(t,point,radius);
    if(!box.valid())return true;
    std::vector<WaterFootprint> pending{box},remaining;
    std::vector<RiverPart> parts;
    float bottom=level-depth-.22f;
    for(int i=0;i<int(scene.objects.size());++i){
        const auto& o=scene.objects[i];
        if(!o.visible||o.shape!=Mesh3D::Box||o.rotation!=V3{}||o.behaviors.size()!=1||
           o.behaviors[0].value("river")!=1||!o.behaviors[0].enabled||!isPool(o)||
           std::abs(o.pos.y+o.size.y*.5f-level)>.001f)continue;
        WaterFootprint area{o.pos.x-o.size.x*.5f,o.pos.z-o.size.z*.5f,o.pos.x+o.size.x*.5f,o.pos.z+o.size.z*.5f};
        float base=o.pos.y-.5f*o.size.y;
        bool deeper=base>bottom+.001f&&area.intersection(box).valid();
        parts.push_back({i,area,deeper?bottom:base,deeper});
        remaining.clear();
        for(auto r:pending){
            auto cut=r.intersection(area);
            if(!cut.valid()){remaining.push_back(r);continue;}
            auto keep=[&](WaterFootprint piece){if(piece.valid())remaining.push_back(piece);};
            keep({r.x0,r.z0,cut.x0,r.z1});keep({cut.x1,r.z0,r.x1,r.z1});
            keep({cut.x0,r.z0,cut.x1,cut.z0});keep({cut.x0,cut.z1,cut.x1,r.z1});
        }
        remaining.swap(pending);
    }
    size_t added=0;
    for(auto r:pending){
        bool merged=false;
        for(auto& part:parts)if(part.area.extend(r)){
            part.dirty=true;part.bottom=std::min(part.bottom,bottom);merged=true;break;
        }
        if(!merged){parts.push_back({-1,r,bottom,true});++added;}
    }
    if(scene.objects.size()+added>1024){
        app.s.say(L"水体对象已达场景上限，请扩大笔刷或关闭自动填水",true);return false;
    }
    for(auto& part:parts)if(part.dirty){
        beginTrackChange(app,App::RiverCut);
        if(part.index<0){
            Object3D water;
            water.id=scene.nextId();water.name=std::format("河道水域 {:02}",water.id);
            water.color=0x518eac;water.roughness=.64f;water.metallic=.04f;
            auto body=makeComponent(ComponentKind::Body,true);
            body.channel="water";body.params["mode"]=2;body.params["water"]=1;body.params["river"]=1;
            water.behaviors.push_back(std::move(body));
            part.index=int(scene.objects.size());scene.objects.push_back(std::move(water));
        }
        auto& o=scene.objects[part.index];
        auto r=part.area;
        o.pos={(r.x0+r.x1)*.5f,(level+part.bottom)*.5f,(r.z0+r.z1)*.5f};
        o.size={r.x1-r.x0,level-part.bottom,r.z1-r.z0};
    }
    return true;
}
void sizeObstacle(Object3D& o,int mode,V3 ground,float factor,float yaw){
    o.pos=ground;o.rotation.y=std::remainder(yaw,360.f);
    switch(mode){
    case App::Slope:
        o.size=V3{3.6f,.22f,4.8f}*factor;o.rotation.x=-13;
        o.pos.y+=.5f*(o.size.z*std::sin(13*trackRad)-o.size.y*std::cos(13*trackRad));
        o.color=0xd29958;o.roughness=.81f;break;
    case App::Bollard:
        o.shape=Mesh3D::Cylinder;o.size=V3{.43f,1.55f,.43f}*factor;o.pos.y+=o.size.y*.46f;
        o.color=0xe78c37;o.metallic=.54f;break;
    case App::Boulder:
        o.shape=Mesh3D::Sphere;o.size=V3{1.3f,1.3f,1.3f}*factor;o.pos.y+=o.size.y*.07f;
        o.color=0x70675a;o.roughness=.96f;break;
    case App::Cargo:
        o.size=V3{1.12f,1.12f,1.12f}*factor;o.pos.y+=o.size.y*.5f+.025f;
        o.color=0xab653e;o.roughness=.84f;break;
    case App::Truck:
        o.size={2,.7f,3.6f};o.pos.y+=.87f;o.color=0xe4983e;o.metallic=.54f;o.roughness=.32f;break;
    }
}
int placeObstacle(App& app,int mode,V3 point,float factor,float yaw){
    auto& scene=app.s.project.space;
    if(scene.objects.size()>=1024){app.s.say(L"单个场景最多放入 1024 个对象",true);return -1;}
    Object3D o;
    o.id=scene.nextId();o.name=std::format("{} {:02}",landscapeNames[mode],o.id);
    sizeObstacle(o,mode,point,std::clamp(factor,.25f,5.f),yaw);
    auto body=makeComponent(ComponentKind::Body,true);
    body.channel=mode==App::Truck?"vehicle":"obstacle";
    body.params["friction"]=.72;body.params["bounce"]=.05;
    if(mode==App::Slope||mode==App::Boulder)body.params["surface"]=3;
    if(mode==App::Boulder)body.params["shape"]=1;
    if(mode==App::Cargo){
        body.params["mode"]=1;body.params["mass"]=26;body.params["gravity"]=-18;body.params["rotate"]=1;
    }
    if(mode==App::Truck)chassisBody(body);
    o.behaviors.push_back(std::move(body));
    if(mode==App::Bollard){
        auto hull=makeComponent(ComponentKind::Collider,true);
        hull.params["shape"]=2;hull.params["sx"]=o.size.x;hull.params["sy"]=o.size.y;hull.params["sz"]=o.size.z;
        for(float y:{-.5f,.5f})for(int i=0;i<12;++i){
            float a=i*30*trackRad;
            hull.hull.push_back({.5f*std::cos(a),y,.5f*std::sin(a)});
        }
        o.behaviors.push_back(std::move(hull));
    }
    if(mode==App::Truck){
        auto car=makeComponent(ComponentKind::Vehicle,true);
        car.params["fullWheel"]=1;car.params["drivetrain"]=1;car.params["damage"]=1;car.params["layout"]=0;
        o.behaviors.push_back(std::move(car));
    }
    beginTrackChange(app,mode);scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

int stampTrack(App& app,int mode,V3 point,float radius,float value,float yaw,bool dry){
    auto& scene=app.s.project.space;
    auto& t=scene.terrain;
    if(!scene.scripted||!t.deformable||!insideTrack(t,point.x,point.z))return -1;
    point.y=t.height(point.x,point.z);
    if(obstacleBrush(mode))return placeObstacle(app,mode,point,value,yaw);
    if(mode<App::MudPaint||mode>App::RiverCut)return -1;
    radius=std::clamp(radius,t.step(),t.span);
    const bool river=mode==App::RiverCut;
    value=river?std::clamp(value,.05f,12.f):std::clamp(value,0.f,1.f);
    if(river&&!dry&&!extendRiver(app,point,radius,value))return -1;
    int cx=int(std::round(t.gridX(point.x))),cz=int(std::round(t.gridZ(point.z)));
    int span=int(std::ceil(radius/t.step()));
    for(int z=std::max(0,cz-span);z<=std::min(t.n-1,cz+span);++z){
        for(int x=std::max(0,cx-span);x<=std::min(t.n-1,cx+span);++x){
            float r=std::hypot(t.localX(x)-point.x,t.localZ(z)-point.z)/radius;
            if(r>=1)continue;
            int idx=z*t.n+x;
            float k=std::clamp((1-r)/(river?.52f:.42f),0.f,1.f);
            k=k*k*(3-2*k);
            if(river){
                // Absolute bed height keeps repeat passes stable. A larger brush
                // widens banks without digging a deeper hole on every frame.
                float h=app.riverLevel-value+(1-k)*(value+.4f);
                h=std::clamp(h,-120.f,120.f);
                if(t.heights[idx]<=h)continue;
                beginTrackChange(app,mode);t.heights[idx]=h;
            }else{
                int old=t.mud.size()==t.heights.size()?t.mud[idx]:0;
                int pressure=int(std::round(value*255.f*k));
                int next=mode==App::MudPaint?std::max(old,pressure):std::min(old,255-pressure);
                if(next==old)continue;
                beginTrackChange(app,mode);
                if(t.mud.size()!=t.heights.size())t.mud.resize(t.heights.size());
                t.mud[idx]=static_cast<unsigned char>(next);
            }
        }
    }
    return 0;
}
}
bool App::makeTestTerrain(float span,int n){
    auto& scene=s.project.space;
    auto& t=scene.terrain;
    if(s.running||!scene.enabled||!scene.scripted||scene.adventure)return false;
    if(t.endless||scene.paging){
        s.say(L"可变形地形适用于有限地形，请先关闭无限分块和地形分页",true);return false;
    }
    bool create=!t.valid();
    if(create&&(!std::isfinite(span)||span<16||span>2048||n<2||n>257))return false;
    if(create||!t.deformable||t.mud.size()!=t.heights.size()){
        s.mark(create?"创建可变形地形":"开启地形变形");
        if(create){
            t={};t.n=n;t.span=span;
            t.heights.assign(n*n,0);t.paint.assign(n*n,0);scene.fall=-124;
        }
        t.deformable=true;t.mud.resize(t.heights.size());
    }
    riverLevel=std::clamp(t.height(0,0)-.08f,-108.f,118.f);
    float radius=std::clamp(t.span*.045f,1.5f,6.f);
    if(!focusTerrainBrush(MudPaint,0,0,radius))return false;
    orbit.distance=std::clamp(t.span*.68f,12.f,160.f);orbit.pitch=56;
    return true;
}
bool App::focusTerrainBrush(int mode,float x,float z,float radius){
    auto& scene=s.project.space;
    auto& t=scene.terrain;
    if(s.running||!scene.enabled||!insideTrack(t,x,z)||!std::isfinite(radius)||
       mode<0||mode>Truck||(mode>=MudPaint&&(!scene.scripted||!t.deformable))||
       (floraBrush(mode)&&!scene.frontier.enabled))return false;
    if(lastScene3D!=s.project.sceneId)resetOrbit();
    select3D(0);
    componentOpen=logicVisible=false;tool=0;sculpt=true;trackPrevious=false;
    brush=mode;brushSize=std::clamp(radius,t.step(),t.span);
    orbit.target={x,t.height(x,z),z};orbit.yaw=0;orbit.pitch=62;
    orbit.distance=std::clamp(brushSize*6.f,8.f,180.f);
    library.focusLandscape=true;revealPanel(Properties);revealPanel(SceneView);
    return true;
}
int App::terrainStamp(int mode,float x,float z,float radius,float value,float yaw){
    auto& t=s.project.space.terrain;
    if(s.running||!s.project.space.enabled||!insideTrack(t,x,z)||!std::isfinite(radius)||
       !std::isfinite(value)||!std::isfinite(yaw)||(!obstacleBrush(mode)&&radius<=0)||
       mode<0||(mode>2&&mode<MudPaint)||mode>Truck)return -1;
    sculptStroke=trackPrevious=false;
    V3 point{x,t.height(x,z),z};
    int result=0;
    if(mode>=MudPaint){
        result=stampTrack(*this,mode,point,radius,value,yaw,!riverWater);
    }else{
        const bool wasActive=sculpt;
        const int former=brush;
        const float oldSize=brushSize,oldRate=brushRate,oldPlane=plane;
        sculpt=true;brush=mode;brushSize=std::clamp(radius,t.step(),t.span);
        plane=std::clamp(value,-120.f,120.f);
        brushRate=(mode==2?.5f:std::clamp(value,0.f,240.f))/.08f;
        brushTerrain(point,.08f);
        sculpt=wasActive;brush=former;brushSize=oldSize;brushRate=oldRate;plane=oldPlane;
    }
    sculptStroke=false;
    return result;
}
bool App::brushTerrain(V3 point,float dt,bool reverse){
    auto& m=s.project.space;auto& t=m.terrain;
    if(!sculpt||s.running||!t.valid()||brushSize<=0)return false;
    brushSize=std::max(brushSize,t.step());
    if(brush>=MudPaint){
        if(!m.scripted||!t.deformable||!insideTrack(t,point.x,point.z)||brush>Truck)return false;
        bool prop=obstacleBrush(brush);
        if(prop&&sculptStroke)return false;
        int mode=brush;
        if(reverse&&(brush==MudPaint||brush==MudErase))mode=brush==MudPaint?MudErase:MudPaint;
        float amount=prop?propSize:mode==RiverCut?riverDepth:mudPressure;
        int count=1;
        V3 priorPoint=point;
        if(!prop&&trackPrevious){
            priorPoint=lastTrackPoint;
            float distance=std::hypot(point.x-priorPoint.x,point.z-priorPoint.z);
            count=std::clamp(int(std::ceil(distance/std::max(t.step(),brushSize*.33f))),1,48);
        }
        lastTrackPoint=point;trackPrevious=!prop;
        for(int i=1;i<=count;++i){
            auto at=priorPoint+(point-priorPoint)*(float(i)/count);
            if(stampTrack(*this,mode,at,brushSize,amount,propYaw,reverse||!riverWater)<0)return false;
        }
        return sculptStroke;
    }
    bool changed=false;
    auto ensureUndo=[&](){if(!sculptStroke){s.mark();sculptStroke=true;}changed=true;};
    if(brush>=6&&!m.frontier.enabled)return false;
    auto before=brush<4?t.heights:std::vector<float>{};
    int extent=int(std::ceil(brushSize/t.step()));
    int cx=int(std::round((point.x+t.span*.5f)/t.step()));
    int cz=int(std::round((point.z+t.span*.5f)/t.step()));
    auto previousEdits=t.patches;
    std::shared_ptr<WildLayer::Grid> edits;
    bool full=false;
    auto layer=t.endless?2000000:t.n-1;
    auto low=t.endless?-layer:0;
    for(int z=std::max(low,cz-extent);z<=std::min(layer,cz+extent);++z){
        for(int x=std::max(low,cx-extent);x<=std::min(layer,cx+extent);++x){
            auto d=t.point(x,z)-point;
            float u=std::max(0.f,1-std::hypot(d.x,d.z)/brushSize);
            if(!u)continue;
            float k=u*u*(3-2*u)*brushRate*std::clamp(dt,.005f,.08f);
            if(x<0||x>=t.n||z<0||z>=t.n){
                auto* original=t.patches.find(x,z);
                WildVertex patch=original?*original:WildVertex{};
                if(brush>=6){
                    int mode=reverse&&brush!=8?(brush==6?7:6):brush;
                    patch.flora=mode==8?0:mode==7?1:16*(floraKind+1)+floraPressure-1;
                }else if(brush>=4){
                    int sign=(brush==4)!=reverse?1:-1;
                    patch.road=std::clamp(int(t.trail(x,z))+sign*std::max(1,int(k*120)),0,255);
                }else{
                    auto value=[&](int i,int j){
                        if(i>=0&&j>=0&&i<t.n&&j<t.n)return before[j*t.n+i];
                        return t.sample(i,j);
                    };
                    float v=value(x,z);
                    if(brush<2)v+=((brush==0)!=reverse?1.f:-1.f)*k;
                    else if(brush==2)v=std::lerp(v,plane,std::min(1.f,k*2));
                    else{
                        float sum=0;
                        for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j)sum+=value(x+i,z+j);
                        v=std::lerp(v,sum/9,std::min(1.f,k*3));
                    }
                    patch.height=std::clamp(v,-120.f,120.f);patch.raised=true;
                }
                if(patch==(original?*original:WildVertex{}))continue;
                if(!edits){
                    edits=std::make_shared<WildLayer::Grid>();
                    if(t.patches.data)*edits=*t.patches.data;
                }
                if(!original&&edits->size()>=WildLayer::limit){full=true;continue;}
                ensureUndo();
                if(patch==WildVertex{})edits->erase({x,z});
                else (*edits)[{x,z}]=patch;
                continue;
            }
            int idx=z*t.n+x;
            if(brush>=6){
                int mode=reverse&&brush!=8?(brush==6?7:6):brush;
                unsigned char mask=mode==8?0:mode==7?1:static_cast<unsigned char>(16*(floraKind+1)+floraPressure-1);
                if(mask!=(t.foliage.empty()?0:t.foliage[idx])){
                    ensureUndo();
                    if(t.foliage.empty())t.foliage.resize(t.heights.size());
                    t.foliage[idx]=mask;
                }
            }else if(brush==4||brush==5){
                int sign=(brush==4)!=reverse?1:-1;
                int added=std::max(1,int(k*120));
                auto next=static_cast<unsigned char>(std::clamp(t.paint[idx]+sign*added,0,255));
                if(next!=t.paint[idx]){ensureUndo();t.paint[idx]=next;}
            }else{
                float v=before[idx];
                if(brush==0||brush==1)v+=((brush==0)!=reverse?1.f:-1.f)*k;
                else if(brush==2)v=std::lerp(v,plane,std::min(1.f,k*2));
                else{
                    float sum=0;
                    for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j)
                        sum+=before[std::clamp(z+i,0,t.n-1)*t.n+std::clamp(x+j,0,t.n-1)];
                    v=std::lerp(v,sum/9,std::min(1.f,k*3));
                }
                auto next=std::clamp(v,-120.f,120.f);
                if(next!=t.heights[idx]){ensureUndo();t.heights[idx]=next;}
            }
        }
    }
    if(edits&&changed)t.patches.data=edits->empty()?nullptr:edits;
    if(full)s.say(L"外域手绘层已满，可清空外域笔刷后重新绘制",true);
    if(changed&&snapSurface&&brush<4){
        Terrain previous=t;previous.heights=std::move(before);previous.patches=previousEdits;
        for(auto& o:m.objects)if(!isPool(o))o.pos.y+=t.height(o.pos.x,o.pos.z)-previous.height(o.pos.x,o.pos.z);
    }
    return changed;
}
