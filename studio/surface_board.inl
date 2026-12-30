// Surface graphs stay in Scene snapshots. Only camera and interaction state
// live here. A drag is one undo step, irrespective of the number of frames.
namespace surface_ui {
using O=SurfaceOp;
constexpr const char* opNames[]{"PBR 输出","颜色","标量","矿脉","砖缝","年轮","噪波","混合","相乘","相加","反相","对比度",
                                "时间","UV 坐标","世界坐标","潮汐波","流焰","边缘光"};
constexpr auto& presetNames=surfaceNames;
static_assert(std::size(opNames)==unsigned(O::Count));
constexpr const char* portNames[]{"基色","高度","粗糙度","金属度","遮蔽","自发光"};
constexpr const char* flowNames[]{"坐标","时间","扰动"};
constexpr bool flow(O op){return op==O::Wave||op==O::Corona;}
constexpr ImU32 amber=IM_COL32(245,189,99,255),violet=IM_COL32(180,156,255,255);
constexpr float card=166,slot=25;
ImU32 tint(O op){
    if(op==O::Output)return mint;
    if(flow(op))return IM_COL32(247,146,126,255);
    if(op>=O::Time)return IM_COL32(92,215,241,255);
    if(op==O::Color||op==O::Value)return blue;
    return op<=O::Noise?amber:violet;
}
float cardHeight(O op){return 44+slot*std::max(1,surfaceInputs(op));}
ImU32 rgbColor(const SurfaceRGB& c){return ui::ColorConvertFloat4ToU32({c[0],c[1],c[2],1});}
struct Board {
    int page{},selected{},drag{-1},port{-2},channel{};
    float zoom{1};
    ImVec2 pan{},size{};
    bool fit{true},sliding{},panning{};
    int scene{-1},object{-1};
    SurfacePreview swatch;
    float angle{},frozen{};
    bool hold{};
    fs::path doc;
    SurfaceGraph last;
    std::vector<ImU32> preview;
    int shown{-1};
    char pendingName[97]{};

    void choose(int index){
        page=index;selected=0;drag=-1;panning=sliding=false;fit=true;
    }
    void image(App& app,const SurfaceGraph& g,float side){
        if(side<4)return;
        auto* d=static_cast<ID3D11Device*>(app.c.device());
        auto* texture=swatch.draw(d,g,hold?frozen:app.artClock,angle,channel);
        if(texture){
            auto p=ui::GetCursorScreenPos();
            ui::InvisibleButton("##swatch",{side,side});
            auto* draw=ui::GetWindowDrawList();
            draw->AddImageRounded((ImTextureID)(uintptr_t)texture,p,{p.x+side,p.y+side},
                                  {0,0},{1,1},IM_COL32_WHITE,7);
            if(channel==0){
                if(ui::IsItemActive())angle+=ui::GetIO().MouseDelta.x*.022f;
                if(ui::IsItemHovered())ui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                ui::SetItemTooltip("左右拖动可查看球面 UV");
            }
            return;
        }
        ui::TextDisabled("静态预览");
        constexpr int n=60;
        if(last!=g||shown!=channel){
            last=g;shown=channel;preview.resize(n*n);
            SurfaceProgram(g).raster(n,[&](int x,int y,SurfaceRGB c,SurfaceRGB normal,SurfaceRGB orm,SurfaceRGB emissive){
                if(channel==0){
                    const float d=std::max(0.f,.72f*(normal[2]*2-1)-.48f*(normal[0]*2-1)+.5f*(normal[1]*2-1));
                    float spec=std::pow(d,3+(1-orm[1])*32)*(.55f-.45f*orm[1]);
                    for(auto& value:c)value=std::clamp(value*(.36f+.84f*d)*orm[0]+spec*(.25f+.75f*orm[2]),0.f,1.f);
                }
                preview[y*n+x]=rgbColor(channel==2?normal:channel==3?orm:channel==4?emissive:c);
            });
        }
        auto p=ui::GetCursorScreenPos();
        ui::Dummy({side,side});
        auto point=[&](int x,int y){return ImVec2{std::floor(p.x+x*side/n),std::floor(p.y+y*side/n)};};
        auto* dl=ui::GetWindowDrawList();
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)dl->AddRectFilled(point(x,y),point(x+1,y+1),preview[y*n+x]);
        dl->AddRect(point(0,0),point(n,n),line,4);
    }
    void board(App& app,SurfaceGraph& g,ImVec2 extent){
        const float scale=app.scale;
        auto at=ui::GetCursorScreenPos();
        auto& io=ui::GetIO();
        auto mouse=io.MousePos;
        ui::InvisibleButton("##surfaceBoard",extent,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
        const bool hover=ui::IsItemHovered();
        auto& nodes=g.nodes;
        if(size.x!=extent.x||size.y!=extent.y){size=extent;fit=true;}
        if(fit){
            float x0=8192,y0=8192,x1=-8192,y1=-8192;
            for(auto& n:nodes){
                x0=std::min(x0,n.x);y0=std::min(y0,n.y);
                x1=std::max(x1,n.x+card);y1=std::max(y1,n.y+cardHeight(n.op));
            }
            zoom=std::clamp(std::min(size.x/(x1-x0+50),size.y/(y1-y0+30))/scale,.14f,1.65f);
            pan={(size.x-(x0+x1)*zoom*scale)*.5f,(size.y-(y0+y1)*zoom*scale)*.5f};
            fit=false;
        }
        if(hover&&io.MouseWheel!=0){
            float old=zoom;
            zoom=std::clamp(zoom*std::pow(1.15f,io.MouseWheel),.14f,2.3f);
            pan.x+=(mouse.x-at.x-pan.x)*(1-zoom/old);
            pan.y+=(mouse.y-at.y-pan.y)*(1-zoom/old);
        }
        float z=scale*zoom;
        auto point=[&](const SurfaceNode& n,float x,float y){
            return ImVec2{at.x+pan.x+(n.x+x)*z,at.y+pan.y+(n.y+y)*z};
        };
        auto pin=[&](int id,int k){return point(nodes[id],k<0?card:0,k<0?47:47+slot*k);};
        auto* dl=ui::GetWindowDrawList();
        ImVec2 end{at.x+size.x,at.y+size.y};
        dl->PushClipRect(at,end,true);
        dl->AddRectFilled(at,end,IM_COL32(15,20,29,255),5);
        const float gap=std::max(16*scale,28*z);
        for(float x=at.x+std::fmod(pan.x,gap);x<end.x;x+=gap)
            for(float y=at.y+std::fmod(pan.y,gap);y<end.y;y+=gap)dl->AddRectFilled({x,y},{x+1.6f,y+1.6f},line);
        auto wire=[&](ImVec2 a,ImVec2 b,ImU32 color){
            const float dx=std::max(42*z,std::abs(b.x-a.x)*.45f);
            dl->AddBezierCubic(a,{a.x+dx,a.y},{b.x-dx,b.y},b,color,std::max(1.5f,2.4f*z));
        };
        int hit=-1,socket=-2;
        for(int i=0;i<int(nodes.size());++i){
            auto& n=nodes[i];
            for(int k=0;k<surfaceInputs(n.op);++k)if(n.links[k])
                wire(pin(int(n.links[k]),-1),pin(i,k),tint(nodes[n.links[k]].op));
            if(!hover)continue;
            auto a=point(n,0,0),b=point(n,card,cardHeight(n.op));
            if(mouse.x>=a.x&&mouse.x<=b.x&&mouse.y>=a.y&&mouse.y<=b.y){hit=i;socket=-2;}
            for(int k=i?-1:0;k<surfaceInputs(n.op);++k){
                auto pt=pin(i,k);
                if(std::hypot(mouse.x-pt.x,mouse.y-pt.y)<std::max(8*scale,10*z)){hit=i;socket=k;}
            }
        }
        if(drag>=int(nodes.size())||(drag>=0&&port>=surfaceInputs(nodes[drag].op)))drag=-1;
        if(hover&&ui::IsMouseClicked(0)){
            if(hit>=0){selected=drag=hit;port=socket;}
            else panning=true;
        }
        if(hover&&ui::IsMouseClicked(2)){panning=true;drag=-1;}
        if(panning){
            if(!ui::IsMouseDown(0)&&!ui::IsMouseDown(2))panning=false;
            else{pan.x+=io.MouseDelta.x;pan.y+=io.MouseDelta.y;}
        }
        if(hover&&ui::IsMouseClicked(1)&&socket>=0&&nodes[hit].links[socket]){
            app.s.mark();nodes[hit].links[socket]=0;
        }
        if(drag>=0){
            auto& n=nodes[drag];
            if(port==-2&&ui::IsMouseDragging(0)){
                if(!sliding){app.s.mark();sliding=true;}
                n.x=std::clamp(n.x+io.MouseDelta.x/z,-8192.f,8192.f);
                n.y=std::clamp(n.y+io.MouseDelta.y/z,-8192.f,8192.f);
            }else if(port==-1)wire(pin(drag,port),mouse,mint);
            else if(port>=0)wire(mouse,pin(drag,port),mint);
            if(!ui::IsMouseDown(0)){
                if((port==-1&&socket>=0)||(port>=0&&socket==-1)){
                    auto trial=g;
                    if(linkSurface(trial,port<0?drag:hit,port<0?hit:drag,port<0?socket:port)){
                        if(trial!=g){app.s.mark();g=std::move(trial);}
                    }else app.s.say(L"连接会形成循环，已保留原有输入",true);
                }
                drag=-1;sliding=false;
            }
        }
        if(socket!=-2)ui::SetMouseCursor(ImGuiMouseCursor_Hand);
        for(int i=0;i<int(nodes.size());++i){
            const auto& n=nodes[i];
            const auto a=point(n,0,0),b=point(n,card,cardHeight(n.op));
            auto color=tint(n.op);
            auto label=[&](float x,float y,ImU32 col,const char* txt,float px=15){
                dl->AddText(ui::GetFont(),px*z,point(n,x,y),col,txt);
            };
            dl->AddRectFilled({a.x+3,a.y+4},{b.x+3,b.y+4},IM_COL32(0,0,0,75),7*z);
            dl->AddRectFilled(a,b,IM_COL32(32,40,54,255),7*z);
            dl->AddRectFilled(a,point(n,card,30),(color&0x00ffffff)|0x22000000,7*z,ImDrawFlags_RoundCornersTop);
            dl->AddRect(a,b,selected==i?color:line,7*z,0,selected==i?2.f:1.f);
            label(12,7,color,opNames[int(n.op)],16);
            label(129,8,muted,std::format("{:02}",i).c_str(),13);
            if(n.op==O::Color){
                auto c=rgbColor(n.rgb);
                dl->AddRectFilled(point(n,12,38),point(n,57,58),c,3*z);
                label(64,41,ink,std::format("#{:02X}{:02X}{:02X}",c&255,(c>>8)&255,(c>>16)&255).c_str(),13);
            }else if(n.op==O::Value)label(12,40,ink,std::format("{:.3f}",n.value).c_str());
            else if(n.op==O::Time)label(12,40,ink,std::format("速度    {:.2f} ×",1.5f*n.value).c_str(),14);
            else if(n.op==O::World)label(12,40,ink,std::format("XYZ    {:.2f} ×",.025f+1.975f*n.value*n.value).c_str(),14);
            else if(n.op==O::UV)label(12,40,ink,std::format("UV     {:.2f} ×",g.repeat).c_str(),14);
            else if(n.op==O::Rim)label(12,40,ink,std::format("指数    {:.2f}",.3f+7*n.value).c_str(),14);
            else if(surfaceInputs(n.op)==0)
                label(12,40,ink,std::format("周期  {:02}     {:.2f}",n.frequency,n.value).c_str(),14);
            for(int k=i?-1:0;k<surfaceInputs(n.op);++k){
                auto p=pin(i,k);
                ImU32 c=k<0?color:n.links[k]?tint(nodes[n.links[k]].op):muted;
                if(k>=0){
                    const char* desc=!i?portNames[k]:flow(n.op)?flowNames[k]:k==0?"A":k==1?"B":"权重";
                    label(14,39+slot*k,!i&&k==5?amber:ink,desc);
                    if(!i&&k==5&&n.links[k])label(95,39+slot*k,amber,std::format("{:.2f} ×",g.emission).c_str(),14);
                    if(flow(n.op)&&!k)label(71,39+slot*k,muted,std::format("{} 周期",n.frequency).c_str(),13);
                }
                dl->AddCircleFilled(p,7*z,canvas);
                dl->AddCircle(p,5*z,c,14,1.6f*z);
                if(k<0||n.links[k]||(hit==i&&socket==k))dl->AddCircleFilled(p,3*z,c);
            }
        }
        dl->PopClipRect();
    }
    void inspector(App& app,SurfaceGraph& g,bool expanded){
        float scale=app.scale;
        auto next=g;
        auto& n=next.nodes[selected];
        const float width=ui::GetContentRegionAvail().x;
        ui::SetNextItemWidth(std::max(30.f,width-51*scale));
        ui::Combo("##display",&channel,"材质球\0基色\0切线法线\0ORM\0自发光\0平面预览\0");
        ui::SameLine();
        if(ui::Button(hold?"继续":"暂停")){hold=!hold;frozen=app.artClock;}
        ui::SetItemTooltip("%s",hold?"继续预览":"暂停预览");
        float side=std::max(0.f,std::min(width,(expanded?222.f:106.f)*scale));
        ui::SetCursorPosX(ui::GetCursorPosX()+(width-side)*.5f);
        image(app,g,side);
        ui::Separator();
        ui::TextColored(ui::ColorConvertU32ToFloat4(tint(n.op)),"%02d    %s",selected,opNames[int(n.op)]);
        ui::PushItemWidth(-65*scale);
        if(n.op==O::Color||(n.op==O::Output&&!n.links[0]))
            ui::ColorEdit3("颜色",n.rgb.data(),ImGuiColorEditFlags_DisplayHex);
        if((n.op>=O::Veins&&n.op<=O::Noise)||flow(n.op))
            ui::SliderInt("周期",&n.frequency,1,32,"%d",ImGuiSliderFlags_AlwaysClamp);
        auto slider=[](const char* label,float& v,float lo=0,float hi=1){
            ui::SliderFloat(label,&v,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        };
        if(n.op==O::Output){
            if(n.links[5])slider("发光",next.emission,0,8);
            slider("浮雕",next.depth);
            if(!n.links[2])slider("粗糙度",next.rough);
            if(!n.links[3])slider("金属度",next.metal);
            slider("平铺",next.repeat,.1f,16);
            int resolution=next.resolution==128?0:next.resolution==256?1:2;
            if(ui::Combo("尺寸",&resolution,"128 px\0" "256 px\0" "512 px\0"))next.resolution=128<<resolution;
        }else{
            if(n.op==O::Mix){
                if(!n.links[2])slider("权重",n.value);
            }else if(n.op==O::Add||n.op==O::Multiply){
                if(!n.links[1])slider("B",n.value);
            }else if(n.op==O::Time)slider("速度",n.value);
            else if(n.op==O::World)slider("缩放",n.value);
            else if(n.op!=O::Color&&n.op!=O::Invert&&n.op!=O::UV)slider(n.op==O::Value?"数值":"强度",n.value);
            if(ui::SmallButton("删除节点")){
                eraseSurfaceNode(next,selected);selected=0;
            }
            materialNext("输出设置");if(ui::SmallButton("输出设置"))selected=0;
        }
        ui::PopItemWidth();
        if(next!=g){
            if(!sliding)app.s.mark();
            g=std::move(next);
            sliding=ui::IsMouseDown(0);
        }
        if(!ui::IsMouseDown(0))sliding=false;
        ui::Separator();
        ui::TextDisabled("%d px    /    %zu 个节点",g.resolution,g.nodes.size());
        if(expanded){
            ui::Separator();
            if(auto* obj=paintTarget(app)){
                ui::TextWrapped("目标    %s",obj->name.c_str());
            }else ui::TextWrapped("选择可应用材质的 3D 对象");
        }
    }
    void edit(App& app,bool expanded){
        auto& s=app.s;
        auto& space=s.project.space;
        auto& graphs=space.surfaces;
        auto* target=paintTarget(app);
        float scale=app.scale;
        auto width=ui::GetContentRegionAvail().x/scale;
        if(scene!=s.project.sceneId||doc!=s.document||page>=int(graphs.size())){
            choose(0);doc=s.document;scene=s.project.sceneId;object=-1;
        }
        if(object!=app.object3D){
            object=app.object3D;
            if(target&&target->liveSurface&&target->liveSurface<=graphs.size())choose(int(target->liveSurface)-1);
        }
        auto title=[&](int i){return std::format("{:02}  {}",i+1,graphs[i].name);};
        if(!graphs.empty()){
            ui::SetNextItemWidth((width>450?158.f:113.f)*scale);
            if(ui::BeginCombo("##surfaceList",title(page).c_str())){
                for(int i=0;i<int(graphs.size());++i)if(ui::Selectable(title(i).c_str(),i==page))choose(i);
                ui::EndCombo();
            }
            if(width>435){
                ui::SameLine();
                if(ui::Button("重命名")){
                    const auto& original=graphs[page].name;
                    std::memcpy(pendingName,original.c_str(),original.size()+1);
                    ui::OpenPopup("##surfaceName");
                }
            }
            if(ui::BeginPopup("##surfaceName")){
                if(ui::IsWindowAppearing())ui::SetKeyboardFocusHere();
                bool enter=ui::InputText("材质名称",pendingName,sizeof(pendingName),ImGuiInputTextFlags_EnterReturnsTrue);
                const std::string nextName=pendingName;
                const bool valid=!nextName.empty()&&nextName.find("##")==std::string::npos&&
                    std::none_of(nextName.begin(),nextName.end(),[](unsigned char c){return c<32;});
                ui::BeginDisabled(!valid);
                if((ui::Button("确定")||enter)&&valid){
                    if(nextName!=graphs[page].name){s.mark();graphs[page].name=nextName;}
                    ui::CloseCurrentPopup();
                }
                ui::EndDisabled();
                ui::SameLine();if(ui::Button("取消"))ui::CloseCurrentPopup();
                ui::EndPopup();
            }
            materialNext("管理材质");
        }
        if(ui::Button("管理材质"))ui::OpenPopup("##newGraph");
        if(ui::BeginPopup("##newGraph")){
            ui::TextDisabled("从预设新建");
            ui::BeginDisabled(graphs.size()>=surfaceLimit);
            for(int i=0;i<int(std::size(presetNames));++i)if(ui::MenuItem(presetNames[i])){
                s.mark();graphs.push_back(surfacePreset(i));choose(int(graphs.size())-1);
            }
            if(!graphs.empty()&&ui::MenuItem("复制材质图")){
                auto copy=graphs[page];s.mark();graphs.push_back(std::move(copy));choose(int(graphs.size())-1);
            }
            ui::EndDisabled();
            if(!graphs.empty()){
                ui::Separator();
                if(ui::MenuItem("删除材质图", "Ctrl+Z 撤销")){
                    s.mark();
                    for(auto* records:{&space.objects,&space.prototypes})for(auto& obj:*records){
                        if(obj.liveSurface==unsigned(page+1))obj.liveSurface=0;
                        else if(obj.liveSurface>unsigned(page+1))--obj.liveSurface;
                    }
                    graphs.erase(graphs.begin()+page);choose(0);
                }
            }
            ui::EndPopup();
        }
        if(graphs.empty()){
            materialNext("选择预设新建材质图");
            ui::TextDisabled("选择预设新建材质图");
            for(int i=0;i<int(std::size(presetNames));++i){
                if(i&&(width>570||(width>340&&i%3)))ui::SameLine();
                if(ui::Button(presetNames[i],{98*scale,44*scale})){
                    s.mark();graphs.push_back(surfacePreset(i));choose(0);
                }
            }
            return;
        }
        auto& g=graphs[page];
        if(selected>=int(g.nodes.size()))selected=0;
        materialNext("添加节点");
        ui::BeginDisabled(g.nodes.size()>=surfaceNodeLimit);
        if(ui::Button("添加节点"))ui::OpenPopup("##surfaceAdd");
        if(ui::BeginPopup("##surfaceAdd")){
            for(int i=1;i<int(O::Count);++i){
                if(i==3||i==7||i==12)ui::Separator();
                if(ui::MenuItem(opNames[i])){
                    s.mark();
                    SurfaceNode n{O(i)};
                    if(size.x>0&&size.y>0){
                        n.x=std::clamp((size.x*.5f-pan.x)/(scale*zoom)-card*.5f,-8192.f,8192.f);
                        n.y=std::clamp((size.y*.5f-pan.y)/(scale*zoom)-30,-8192.f,8192.f);
                    }
                    selected=int(g.nodes.size());g.nodes.push_back(n);
                }
            }
            ui::EndPopup();
        }
        ui::EndDisabled();
        materialNext("适配画布");
        if(ui::Button("适配画布"))fit=true;
        ui::SetItemTooltip("显示全部节点    滚轮缩放    拖动空白处平移\n拖动端口连线    右键点击输入端口断开");
        materialNext("实时绑定");
        const bool bound=target&&target->liveSurface==unsigned(page+1);
        ui::BeginDisabled(!target);
        ui::PushStyleColor(ImGuiCol_Button,bound?IM_COL32(31,99,85,255):IM_COL32(31,100,168,255));
        if(ui::Button(bound?"解除绑定":"实时绑定")&&target){
            s.mark();target->liveSurface=bound?0:unsigned(page+1);
            s.say(bound?L"已恢复原有材质":L"已绑定实时材质");
        }
        ui::PopStyleColor();
        ui::EndDisabled();
        if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::SetTooltip("%s",!target?"请先选择可应用材质的 3D 对象":bound?"解除绑定并恢复原有材质":"编辑时同步更新所有绑定此图的对象");
        materialNext("烘焙贴图");
        if(ui::Button("烘焙贴图"))bakeTile(app,g,false);
        ui::SetItemTooltip("按第 0 秒的平面预览生成基色、法线、ORM 和已连接的自发光贴图");
        materialNext("烘焙并应用");
        ui::BeginDisabled(!target);
        if(ui::Button("烘焙并应用"))bakeTile(app,g,true);
        ui::EndDisabled();
        if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::SetTooltip("%s",target?"应用第 0 秒的静态贴图并解除实时绑定":"请先选择可应用材质的 3D 对象");
        if(expanded){
            materialNext("关闭");if(ui::Button("关闭"))ui::CloseCurrentPopup();
        }
        if(width>980){
            int linked=0;
            for(auto& obj:space.objects)if(obj.liveSurface==unsigned(page+1))++linked;
            const auto count=std::format("已绑定 {} 个对象",linked);
            materialNext(count.c_str());
            ui::TextColored(ui::ColorConvertU32ToFloat4(linked?mint:muted),"%s",count.c_str());
        }
        auto avail=ui::GetContentRegionAvail();
        float right=std::min(avail.x*.54f,(expanded?262.f:210.f)*scale);
        ImVec2 extent{std::max(55.f,avail.x-right-ui::GetStyle().ItemSpacing.x),std::max(80.f,avail.y)};
        board(app,g,extent);ui::SameLine();
        if(ui::BeginChild("##surfaceInspect",{0,extent.y}))inspector(app,g,expanded);
        ui::EndChild();
    }
};
} // namespace surface_ui

void materialStudio(App& app){
    static surface_ui::Board panel;
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{6*app.scale,2*app.scale});
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6*app.scale,4*app.scale});
    ui::BeginDisabled(app.s.running);
    // Let docking finish its focus pass before opening a modal over it.
    bool expand=app.library.expandSurface&&app.focusFrames==0;
    if(expand)app.library.expandSurface=false;
    bool enlarged=ui::IsPopupOpen("材质图工作台");
    if(ui::BeginTabBar("##surfaceMode")){
        if(ui::TabItemButton("展开材质图",ImGuiTabItemFlags_Trailing))expand=true;
        if(ui::BeginTabItem("节点材质")){
            if(!enlarged)panel.edit(app,false);
            ui::EndTabItem();
        }
        const auto selectTiles=app.library.focusTiles?ImGuiTabItemFlags_SetSelected:ImGuiTabItemFlags_None;
        if(ui::BeginTabItem("贴图制作",nullptr,selectTiles)){
            app.library.focusTiles=false;
            classicTiles(app);ui::EndTabItem();
        }
        if(ui::BeginTabItem("扫描材质")){scanPanel(app);ui::EndTabItem();}
        if(ui::BeginTabItem("绑定通道")){assignMaps(app);ui::EndTabItem();}
        ui::EndTabBar();
    }
    if(expand)ui::OpenPopup("材质图工作台");
    const auto* view=ui::GetMainViewport();
    ui::SetNextWindowSize({view->Size.x*.90f,view->Size.y*.86f},ImGuiCond_Appearing);
    ui::SetNextWindowPos(view->GetCenter(),ImGuiCond_Appearing,{.5f,.5f});
    bool open=true;
    if(ui::BeginPopupModal("材质图工作台",&open,ImGuiWindowFlags_NoSavedSettings)){
        if(ui::IsKeyPressed(ImGuiKey_Escape))ui::CloseCurrentPopup();
        panel.edit(app,true);ui::EndPopup();
    }
    ui::EndDisabled();
    ui::PopStyleVar(2);
}
