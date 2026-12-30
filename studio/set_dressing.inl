// Editing commands are independent of the map widget. A stroke or a batch
// transformation is always a single document transaction.
void App::chooseProp(int id,bool extend){
    if(!extend){select3D(id);return;}
    auto ids=group3D;
    if(object3D)ids.insert(object3D);
    if(id&&!ids.erase(id))ids.insert(id);
    select3D(ids.empty()?0:ids.contains(id)?id:*ids.begin());
    group3D=std::move(ids);
}
bool App::storeView(const std::string& name){
    auto& list=s.project.space.marks;
    if(s.running||name.empty()||name.find("##")!=std::string::npos||name.size()>128||list.size()>=24)return false;
    auto camera=orbit;camera.follow=false;
    s.mark();list.push_back({name,camera});return true;
}
bool App::recallView(int index){
    auto& list=s.project.space.marks;
    if(index<0||size_t(index)>=list.size())return false;
    orbit=list[index].camera;orbit.follow=false;drag3D=0;return true;
}
bool App::moveSet(V3 delta,float yaw,float factor,bool ground){
    auto& m=s.project.space;auto& t=m.terrain;
    if(s.running||!(factor>0)||!t.valid())return false;
    std::vector<Object3D*> items;V3 pivot{};
    for(auto& o:m.objects)if(o.id==object3D||group3D.contains(o.id)){
        items.push_back(&o);pivot=pivot+o.pos;
        for(float d:{o.size.x,o.size.y,o.size.z})if(d*factor<.01f||d*factor>1000)return false;
    }
    if(items.empty())return false;
    pivot=pivot*(1.f/float(items.size()));
    std::set<int> roots;
    for(auto* item:items)if(item->prefab.instance==item->id){
        bool full=std::none_of(m.objects.begin(),m.objects.end(),[&](auto& other){
            return other.prefab.instance==item->id&&other.id!=object3D&&!group3D.contains(other.id);
        });
        if(full){
            if(!prefab3d::validPlacement(0,item->prefab.scale*factor))return false;
            roots.insert(item->id);
        }
    }
    std::map<int,float> correction;
    std::vector<Object3D> proposed;
    proposed.reserve(items.size());
    for(auto* o:items){
        auto& next=proposed.emplace_back(*o);
        next.pos=pivot+delta+prefab3d::yawPoint(o->pos-pivot,yaw)*factor;
        next.rotation.y=std::remainder(o->rotation.y+yaw,360.f);next.size=next.size*factor;
        if(next.role==R::Mover)next.travel=prefab3d::yawPoint(o->travel,yaw)*factor;
        if(!prefab3d::goodPose(next))return false;
        if(roots.contains(next.id)){
            next.prefab.yaw=std::remainder(next.prefab.yaw+yaw,360.f);
            next.prefab.scale*=factor;
        }
        if(ground&&roots.contains(next.prefab.instance)&&next.role!=R::Light){
            // Lift complete assemblies together, including overridden parts.
            // Each base clears terrain without collapsing suspended elements.
            float lift=t.height(next.pos.x,next.pos.z)+.5f*next.size.y+delta.y-next.pos.y;
            auto [it,added]=correction.emplace(next.prefab.instance,lift);
            if(!added)it->second=std::max(it->second,lift);
        }
    }
    if(ground)for(auto& next:proposed){
        if(roots.contains(next.prefab.instance))next.pos.y+=correction[next.prefab.instance];
        else next.pos.y=t.height(next.pos.x,next.pos.z)+.5f*next.size.y+delta.y;
        if(!prefab3d::goodPose(next))return false;
    }
    for(size_t i=0;i<items.size();++i){
        prefab3d::transformJoints(proposed[i],items[i]->pos,proposed[i].pos,yaw,factor);
        if(!prefab3d::validJoints(proposed[i]))return false;
    }
    s.mark();
    for(size_t i=0;i<items.size();++i)*items[i]=std::move(proposed[i]);
    return true;
}
namespace {
struct StampPoint {V3 pos;float yaw;};
std::vector<StampPoint> layoutStamps(const Terrain& field,const std::vector<V3>& path,int count,float spread,bool ring){
    if(path.size()<2||count<2||count>256||!field.valid())return {};
    std::vector<float> distances{0};
    for(size_t i=1;i<path.size();++i){
        V3 d=path[i]-path[i-1];distances.push_back(distances.back()+std::hypot(d.x,d.z));
    }
    float r=distances[1];
    if((ring?r:distances.back())<.01f)return {};
    std::vector<StampPoint> points;
    float base=std::atan2(path[1].x-path[0].x,path[1].z-path[0].z);
    for(int i=0;i<count;++i){
        V3 q;float a;
        if(ring){
            a=base+i*6.28318531f/count;
            q=path[0]+V3{r*std::sin(a),0,r*std::cos(a)};
            a+=1.57079633f;
        }else{
            float length=distances.back()*(float(i)/(count-1));
            size_t j=1;
            while(j+1<path.size()&&(distances[j]<length||distances[j]<=distances[j-1]))++j;
            V3 d=path[j]-path[j-1];
            q=path[j-1]+d*((length-distances[j-1])/std::max(.0001f,distances[j]-distances[j-1]));
            a=std::atan2(d.x,d.z);
        }
        float offset=spread*std::sin((i+2)*153.73f);
        q.x+=offset*std::cos(a);q.z-=offset*std::sin(a);
        if(std::max(std::abs(q.x),std::abs(q.z))>(field.endless?1.e6f:field.span*.5f))continue;
        q.y=field.height(q.x,q.z);points.push_back({q,a*57.29578f});
    }
    return points;
}
}
bool App::scatterPath(int count,float spread,bool tangent,bool circle){
    auto& m=s.project.space;auto* source=m.find(object3D);
    if(s.running||!source||(!source->prefab.instance&&source->role!=R::Decor))return false;
    auto points=layoutStamps(m.terrain,routeNodes,count,spread,circle);
    if(points.empty()||m.objects.size()+points.size()>1024)return false;
    if(source->prefab.instance){
        auto* pivot=m.find(source->prefab.instance);
        if(!pivot)return false;
        auto link=pivot->prefab;
        Space result;result.objects=m.objects;result.prototypes=m.prototypes;
        int firstStamp=0;
        float raise=prefab3d::footOffset(m,link.model)*link.scale;
        for(auto& pt:points){
            auto pos=pt.pos;pos.y+=raise;
            float yaw=tangent?std::remainder(pt.yaw+link.yaw,360.f):link.yaw;
            int placed=prefab3d::place(result,link.model,pos,yaw,link.scale);
            if(!placed)return false;
            if(!firstStamp)firstStamp=placed;
        }
        if(!validPrefabs(result))return false;
        s.mark();m.objects=std::move(result.objects);
        select3D(firstStamp);
        for(auto& item:m.objects)if(item.id>=firstStamp)group3D.insert(item.id);
        return true;
    }
    auto stamp=*source;
    int id=m.nextId();
    if(id>INT_MAX-int(points.size()))return false;
    s.mark();select3D(id);group3D.clear();
    for(auto& pt:points){
        auto& obj=m.objects.emplace_back(stamp);obj.id=id++;
        obj.pos=pt.pos;obj.pos.y+=obj.size.y*.5f;
        if(tangent)obj.rotation.y=pt.yaw;
        group3D.insert(obj.id);
    }
    return true;
}

void App::planWorld(){
    auto& m=s.project.space;auto& t=m.terrain;
    const char* name="场景制作###world_layout";
    if(s.running||!t.valid())openSet=false;
    bool visible=ui::IsPopupOpen(name);
    if(!visible&&!openSet)return;
    auto* vp=ui::GetMainViewport();
    if(openSet&&!visible){marquee=false;ui::OpenPopup(name);}
    ui::SetNextWindowSize({std::min(vp->Size.x*.94f,1190*scale),std::min(vp->Size.y*.93f,834*scale)},ImGuiCond_Appearing);
    ui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Appearing,{.5f,.5f});
    if(!ui::BeginPopupModal(name,&openSet,ImGuiWindowFlags_NoDocking))return;
    if(ui::IsKeyPressed(ImGuiKey_Escape)||!openSet){openSet=false;ui::CloseCurrentPopup();ui::EndPopup();return;}
    static float zoom=1,cx=0,cz=0;
    static fs::path layoutDocument;
    static int layoutScene{};
    static bool endless{};
    auto actor=std::find_if(m.objects.begin(),m.objects.end(),[](auto& item){return item.visible&&item.role==R::Player;});
    bool changedLayout=layoutDocument!=s.document||layoutScene!=s.project.sceneId||endless!=t.endless;
    if(changedLayout){
        if(layoutScene&&visible){marquee=pathMode=ringMode=false;routeNodes.clear();}
        layoutDocument=s.document;layoutScene=s.project.sceneId;endless=t.endless;
        zoom=endless?2.f:1.f;cx=endless?orbit.target.x:0;cz=endless?orbit.target.z:0;
    }
    static int count=16;
    static float spread=0,yaw=0,factor=1,xyz[3]{};
    static bool tangent=true,ground=true,showDecor=true,showPageGrid=true;
    static std::string label;
    auto& io=ui::GetIO();
    auto area=ui::GetContentRegionAvail();
    float side=std::max(100.f,std::min(area.x-322*scale,area.y-72*scale));
    ui::BeginGroup();
    if(endless)ui::TextColored({.38f,.88f,.77f,1},"连续地貌   %.0f m",t.span/zoom);
    else ui::TextColored({.38f,.88f,.77f,1},"地貌总览    %.0f m     %.1fx",t.span,zoom);
    ui::SameLine();if(ui::SmallButton(endless?"查看核心区":"显示全图")){zoom=1;cx=cz=0;}
    ui::SameLine();if(ui::SmallButton("定位视图")){zoom=8;cx=orbit.target.x;cz=orbit.target.z;}
    if(endless&&actor!=m.objects.end()){
        ui::SameLine();if(ui::SmallButton("定位玩家")){zoom=8;cx=actor->pos.x;cz=actor->pos.z;}
    }
    ui::SameLine();ui::Checkbox("装饰",&showDecor);ui::SameLine();ui::Checkbox("页网格",&showPageGrid);
    ImVec2 corner=ui::GetCursorScreenPos(),end={corner.x+side,corner.y+side};
    auto* draw=ui::GetWindowDrawList();
    ui::InvisibleButton("##relief",{side,side},ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    bool hover=ui::IsItemHovered();
    if(!marquee&&!ui::IsMouseDragging(2))
        ui::SetItemTooltip("%s",pathMode?"单击添加路点，中键平移，滚轮缩放":"拖动框选，Ctrl 加选，双击返回场景并定位。\n中键平移，滚轮缩放。");
    auto mousePos=io.MousePos;
    float mx=(mousePos.x-corner.x)/side-.5f,mz=.5f-(mousePos.y-corner.y)/side;
    if(hover&&io.MouseWheel){
        float before=t.span/zoom;zoom=std::clamp(zoom*std::pow(1.32f,io.MouseWheel),endless?.25f:1.f,24.f);
        cx+=mx*(before-t.span/zoom);cz+=mz*(before-t.span/zoom);
    }
    float width=t.span/zoom,k=side/width,limit=(endless?1.e6f:t.span*.5f)-.5f*width;
    if(ui::IsItemActive()&&ui::IsMouseDragging(2)){cx-=io.MouseDelta.x/k;cz+=io.MouseDelta.y/k;}
    cx=std::clamp(cx,-limit,limit);cz=std::clamp(cz,-limit,limit);
    auto screen=[&](float x,float z){return ImVec2{corner.x+.5f*side+(x-cx)*k,corner.y+.5f*side-(z-cz)*k};};
    float wx=cx+mx*width,wz=cz+mz*width;
    draw->PushClipRect(corner,end,true);
    constexpr int bins=156;
    // The modal freezes terrain edits. Rebuild its relief on entry, pan or
    // zoom, not on every frame while selecting objects or sketching a path.
    static std::array<std::array<ImU32,bins+1>,bins+1> colorsMap;
    static V3 sampled{};
    const V3 region{cx,width,cz};
    if(!visible||changedLayout||sampled!=region||!endless){
        sampled=region;
        float step=width/bins;
        std::array<float,bins+2> row{},below{};
        auto heights=[&](auto& line,int j){
            float z=cz+.5f*width-step*j;
            for(int i=0;i<=bins+1;++i)line[i]=t.height(cx-.5f*width+step*i,z);
        };
        heights(row,0);
        for(int j=0;j<=bins;++j){
            heights(below,j+1);
            float z=cz+.5f*width-step*j;
            int iz=int(std::floor((z+t.span*.5f)/t.step()+.5f));
            for(int i=0;i<=bins;++i){
                float x=cx-.5f*width+step*i,h=row[i];
                float slope=(h-below[i+1])/step;
                float sun=std::clamp(.52f+slope*.5f,.05f,1.f);
                float l=std::clamp(h/48.f,0.f,1.f);
                int ix=int(std::floor((x+t.span*.5f)/t.step()+.5f));
                bool trail=t.trail(ix,iz)>140;
                colorsMap[j][i]=h<0&&m.frontier.lake?IM_COL32(19,int(107+13*std::max(-2.f,h)),151,255):
                    trail?IM_COL32(218,186,115,255):IM_COL32(int(13+45*sun+101*l),int(48+89*sun+44*l),int(53+42*sun+64*l),255);
            }
            row=below;
        }
    }
    for(int j=0;j<bins;++j)for(int i=0;i<bins;++i){
        auto a=ImVec2{corner.x+side*i/bins,corner.y+side*j/bins};
        auto b=ImVec2{corner.x+side*(i+1)/bins,corner.y+side*(j+1)/bins};
        draw->AddRectFilledMultiColor(a,b,colorsMap[j][i],colorsMap[j][i+1],colorsMap[j+1][i+1],colorsMap[j+1][i]);
    }
    if(showPageGrid){
        // Terrain page (0,0) starts at the southwest corner of the original
        // field. Negative page numbers use the same lattice on either axis.
        float pitch=32*t.step();
        auto drawPageLines=[&](float center,bool vertical){
            int lo=int(std::ceil((center-.5f*width+.5f*t.span)/pitch));
            int hi=int(std::floor((center+.5f*width+.5f*t.span)/pitch));
            for(int i=lo;i<=hi;++i){
                float p=i*pitch-.5f*t.span;
                if(vertical)draw->AddLine(screen(p,cz-.5f*width),screen(p,cz+.5f*width),IM_COL32(178,246,255,65));
                else draw->AddLine(screen(cx-.5f*width,p),screen(cx+.5f*width,p),IM_COL32(178,246,255,65));
            }
        };
        drawPageLines(cx,true);drawPageLines(cz,false);
        if(endless)draw->AddRect(screen(-.5f*t.span,.5f*t.span),screen(.5f*t.span,-.5f*t.span),IM_COL32(233,196,101,152));
    }
    std::vector<std::pair<ImVec2,ImVec2>> labels;
    int closest=0;float distance=10*scale;
    auto displayed=[&](auto& o){return o.visible&&(showDecor||o.role!=R::Decor);};
    for(int pass=0;pass<2;++pass)for(auto& o:m.objects)if(displayed(o)){
        bool prop=o.role==R::Decor||o.role==R::Light;
        if(prop!=(pass==0))continue;
        auto a=screen(o.pos.x,o.pos.z);
        if(a.x<corner.x||a.y<corner.y||a.x>end.x||a.y>end.y)continue;
        float dist=std::hypot(a.x-mousePos.x,a.y-mousePos.y);
        if(dist<=distance){distance=dist;closest=o.id;}
        auto color=prop?IM_COL32(208,235,226,150):o.role==R::Enemy?IM_COL32(255,102,87,255):
            o.role==R::Player?IM_COL32(82,241,255,255):IM_COL32(255,208,91,255);
        draw->AddCircleFilled(a,(prop?1.6f:4.f)*scale,color,8);
        if(group3D.contains(o.id))draw->AddCircle(a,6*scale,IM_COL32(255,243,172,255),12,2);
        if(o.role==R::Beacon||o.role==R::Pickup){
            auto ts=ui::CalcTextSize(o.name.c_str());
            ImVec2 startTag{a.x+6,a.y-ts.y*.5f};
            if(startTag.x+ts.x+8>end.x)startTag.x=a.x-ts.x-14;
            ImVec2 endTag{startTag.x+ts.x+8,startTag.y+ts.y+4};
            bool occupied=std::any_of(labels.begin(),labels.end(),[&](auto& b){
                return b.first.x<endTag.x&&b.second.x>startTag.x&&b.first.y<endTag.y&&b.second.y>startTag.y;
            });
            if(!occupied){
                labels.emplace_back(startTag,endTag);
                draw->AddRectFilled(startTag,endTag,IM_COL32(14,30,41,210),4);
                draw->AddText({startTag.x+4,startTag.y+2},IM_COL32(255,234,167,255),o.name.c_str());
            }
        }
    }
    auto focus=screen(orbit.target.x,orbit.target.z);
    V3 view=viewForward(orbit);
    for(float a:{-.49f,.49f}){
        ImVec2 q{focus.x+(view.x*std::cos(a)+view.z*std::sin(a))*32*scale,
                 focus.y-(view.z*std::cos(a)-view.x*std::sin(a))*32*scale};
        draw->AddLine(focus,q,IM_COL32(121,224,255,240),2);
    }
    draw->AddCircle(focus,11*scale,IM_COL32(86,204,255,255),24,2);
    auto stamps=layoutStamps(t,routeNodes,count,spread,ringMode);
    if(pathMode){
        for(auto q:routeNodes)draw->AddCircle(screen(q.x,q.z),6*scale,IM_COL32_WHITE,10,2);
        for(auto& pt:stamps)draw->AddCircleFilled(screen(pt.pos.x,pt.pos.z),3*scale,IM_COL32(113,255,222,255),8);
    }
    if(hover&&ui::IsMouseClicked(0)){
        if(pathMode){
            if(ringMode&&routeNodes.size()>=2)routeNodes.clear();
            if(routeNodes.size()<128)routeNodes.push_back({wx,0,wz});
        }else if(ui::IsMouseDoubleClicked(0)){
            orbit.target={wx,t.height(wx,wz)+1,wz};orbit.pitch=24;orbit.distance=28;openSet=false;
        }else{marquee=true;groupX=mousePos.x;groupY=mousePos.y;}
    }
    if(marquee){
        ImVec2 lo{std::min(groupX,mousePos.x),std::min(groupY,mousePos.y)},hi{std::max(groupX,mousePos.x),std::max(groupY,mousePos.y)};
        draw->AddRectFilled(lo,hi,IM_COL32(57,193,255,50));draw->AddRect(lo,hi,IM_COL32_WHITE);
        if(!ui::IsMouseDown(0)){
            marquee=false;
            if(hi.x-lo.x+hi.y-lo.y<5*scale)chooseProp(closest,io.KeyCtrl);
            else{
                std::set<int> ids;if(io.KeyCtrl)ids=group3D;
                for(auto& o:m.objects)if(displayed(o)){
                    auto a=screen(o.pos.x,o.pos.z);
                    if(a.x>=lo.x&&a.x<=hi.x&&a.y>=lo.y&&a.y<=hi.y&&a.x<=end.x&&a.x>=corner.x&&a.y<=end.y&&a.y>=corner.y)ids.insert(o.id);
                }
                select3D(ids.empty()?0:*ids.begin());group3D=std::move(ids);
            }
        }
    }
    draw->PopClipRect();
    if(hover){
        auto* hit=m.find(closest);
        ui::TextColored({.62f,.89f,.96f,1},"X %.1f     Z %.1f     海拔 %.1f m      %s",wx,wz,t.height(wx,wz),hit?hit->name.c_str():"");
    }else ui::Dummy({0,ui::GetTextLineHeight()});
    ui::EndGroup();ui::SameLine(0,16*scale);
    ui::BeginChild("##layout_inspector",{0,0});
    ui::TextColored({.37f,.84f,.98f,1},"场景对象   %zu / 1024      已选 %zu",m.objects.size(),group3D.size());
    ui::SameLine();if(ui::Button("返回场景"))openSet=false;
    if(endless){
        float location[2]={cx,cz};
        ui::SetNextItemWidth(-1);
        if(ui::DragFloat2("##layoutCentre",location,1.f,-limit,limit,"%.1f m",ImGuiSliderFlags_AlwaysClamp)){
            cx=location[0];cz=location[1];
        }
        ui::SetItemTooltip("地图中心 X、Z    中键平移或 Ctrl 点击输入坐标");
    }
    if(auto* active=m.find(object3D)){
        ui::Text("%s    #%d",active->name.c_str(),active->id);
        if(endless&&ui::SmallButton("定位所选对象")){cx=active->pos.x;cz=active->pos.z;zoom=8;}
    }
    if(ui::CollapsingHeader("选择与变换",ImGuiTreeNodeFlags_DefaultOpen)){
        ui::BeginDisabled(!object3D);
        if(ui::Button("加选同类同名")){
            auto* item=m.find(object3D);
            if(item)for(auto& o:m.objects)if(o.role==item->role&&o.name==item->name)group3D.insert(o.id);
        }
        ui::SameLine();if(ui::Button("清空选择"))select3D(0);
        ui::DragFloat3("偏移",xyz,.1f,-2048,2048,"%.1f");
        ui::DragFloat("朝向",&yaw,1,-360,360,"%.0f deg");
        ui::DragFloat("缩放",&factor,.01f,.05f,10,"%.2f");
        ui::Checkbox("底部贴地",&ground);ui::SameLine();
        if(ui::Button("应用变换")&&moveSet({xyz[0],xyz[1],xyz[2]},yaw,factor,ground)){
            xyz[0]=xyz[1]=xyz[2]=yaw=0;factor=1;
        }
        ui::EndDisabled();
    }
    if(ui::CollapsingHeader("路径布景",ImGuiTreeNodeFlags_DefaultOpen)){
        ui::Checkbox("点击地图布点",&pathMode);ui::SameLine();
        if(ui::Checkbox("环形路径",&ringMode))routeNodes.clear();
        ui::SetItemTooltip("切换路径类型会清空当前路点");
        ui::TextDisabled("%s  /  %zu 点",ringMode?"先点圆心，再点边缘":"按顺序绘制折线",routeNodes.size());
        if(ui::Button("移除末点")&&!routeNodes.empty())routeNodes.pop_back();
        ui::SameLine();if(ui::Button("清空路径"))routeNodes.clear();
        ui::SliderInt("数量",&count,2,256);ui::DragFloat("随机偏移",&spread,.1f,0,100);
        ui::Checkbox("沿切线旋转",&tangent);
        auto* src=m.find(object3D);
        size_t countPerStamp=src&&src->prefab.instance?prefab3d::members(m,src->id).size():1;
        if(!src||(!src->prefab.instance&&src->role!=R::Decor))ui::TextDisabled("先选择装饰物或预制体成员");
        else if(stamps.size()*countPerStamp+m.objects.size()>1024)ui::TextDisabled("超过 1024 个对象的场景上限");
        else{
            ui::SameLine();ui::BeginDisabled(stamps.empty()||!pathMode);
            if(ui::Button(std::format("放置 {} {}",stamps.size(),src->prefab.instance?"组":"个").c_str())&&scatterPath(count,spread,tangent,ringMode)){
                pathMode=false;routeNodes.clear();
            }
            ui::EndDisabled();
        }
    }
    if(ui::CollapsingHeader("相机书签",ImGuiTreeNodeFlags_DefaultOpen)){
        ui::SetNextItemWidth(-103*scale);ui::InputTextWithHint("##view","机位名称",&label);
        ui::SameLine();ui::BeginDisabled(label.empty()||label.size()>128||label.find("##")!=std::string::npos||m.marks.size()>=24);
        if(ui::Button("保存机位")&&storeView(label))label.clear();
        ui::EndDisabled();
        int drop=-1;
        for(int i=0;i<int(m.marks.size());++i){
            ui::PushID(i);
            if(ui::Selectable(m.marks[i].name.c_str(),false,ImGuiSelectableFlags_NoAutoClosePopups,{ui::GetContentRegionAvail().x-63*scale,0})){
                recallView(i);openSet=false;
            }
            ui::SameLine();if(ui::SmallButton("删除机位"))drop=i;
            ui::PopID();
        }
        if(drop>=0){s.mark();m.marks.erase(m.marks.begin()+drop);}
    }
    ui::EndChild();
    if(!openSet)ui::CloseCurrentPopup();
    ui::EndPopup();
}
