#include "editor.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <unordered_map>

namespace studio {
namespace ui=ImGui;
namespace {
constexpr ImU32 fg=IM_COL32(211,225,241,255),accent=IM_COL32(103,176,255,255),
    teal=IM_COL32(96,228,187,255),orange=IM_COL32(255,164,91,255),
    dim=IM_COL32(128,147,170,255),red=IM_COL32(255,105,113,255);
ImVec2 xy(Vec2 v){return {v.x,v.y};}
Vec2 vec(ImVec2 v){return {v.x,v.y};}
Box item(){auto a=ui::GetItemRectMin(),b=ui::GetItemRectSize();return {a.x,a.y,b.x,b.y};}
Vec2 center(Box b){return {b.x+b.w*.5f,b.y+b.h*.5f};}
void tip(const char* s){if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort))ui::SetTooltip("%s",s);}
void badge(ImDrawList* d,ImVec2 p,const Entity& e,float k) {
    auto pt=[&](float x,float y){return ImVec2(p.x+x*k,p.y+y*k);};
    auto tint=e.prefab?accent:e.rigid!=Rigid::Off?IM_COL32(138,197,248,255):dim;
    if(e.explosive||e.launcher||e.shape==Shape::Ball){
        auto color=e.explosive?orange:e.launcher?teal:accent;
        d->AddCircle(p,6*k,color,20,1.5f);d->AddCircleFilled(p,2.2f*k,color);
    } else if(screenSpace(e)||e.shape==Shape::Label){
        d->AddRect(pt(-7,-5),pt(7,5),IM_COL32(192,157,253,255),2,0,1.3f);
        d->AddLine(pt(-4,-2),pt(4,-2),IM_COL32(192,157,253,255));
    } else {
        ImVec2 pts[6]{pt(0,-7),pt(6,-3.5f),pt(6,3.5f),pt(0,7),pt(-6,3.5f),pt(-6,-3.5f)};
        d->AddPolyline(pts,6,tint,ImDrawFlags_Closed,1.2f);d->AddLine(pts[1],p,tint);
        d->AddLine(pts[5],p,tint);d->AddLine(pts[3],p,tint);
    }
}
int hit(const std::vector<Entity>& nodes,Vec2 world){
    for(int uiLayer=1;uiLayer>=0;--uiLayer)
        for(auto it=nodes.rbegin();it!=nodes.rend();++it) {
            auto& e=*it;if(!e.visible||screenSpace(e)!=bool(uiLayer))continue;
            float angle=e.angle*std::numbers::pi_v<float>/180;
            float x=(world.x-e.x)*std::cos(angle)+(world.y-e.y)*std::sin(angle);
            float y=(world.y-e.y)*std::cos(angle)-(world.x-e.x)*std::sin(angle);
            if(e.shape==Shape::Ball){
                if(4*(x*x/(e.w*e.w)+y*y/(e.h*e.h))<=1)return e.id;
            }else if(std::abs(x)<=e.w/2&&std::abs(y)<=e.h/2)return e.id;
        }
    return 0;
}
void dropAsset(App& a,int i,int target,Vec2 point){
    auto& s=a.s;
    if(s.running||i<0||i>=int(s.project.assets.size()))return;
    if(!target&&s.project.assets[i].kind==Kind::Image) {
        s.create(Shape::Sprite);
        if(s.failed)return;
        if(auto* obj=s.selected()){obj->x=point.x;obj->y=point.y;obj->w=obj->h=96;target=obj->id;}
    }
    if(!target){s.say(L"将音频或脚本拖到需要绑定的对象上",true);return;}
    a.go(Op::Select,target);a.go(Op::Bind,i);
}
}

void App::hierarchy(){
    if(s.project.space.enabled){spaceTree();return;}
    auto& p=s.project;
    float available=ui::GetContentRegionAvail().x;
    ui::SetNextItemWidth(std::max(68.f,available-41*scale));
    ui::InputTextWithHint("##search","搜索对象",&treeQuery);
    ui::SameLine();
    if(ui::Button("+",{32*scale,0}))ui::OpenPopup("create");
    tip("添加对象");
    if(ui::BeginPopup("create")){createMenu();ui::EndPopup();}
    ui::Spacing();
    int moveId=-1,dest=0;Op pending=Op::Fit;int arg=0;
    auto drop=[&](int target){
        if(s.running||!ui::BeginDragDropTarget())return;
        if(auto data=ui::AcceptDragDropPayload("FUYA_NODE")){
            moveId=*static_cast<const int*>(data->Data);dest=target;
        }
        if(target)if(auto a=ui::AcceptDragDropPayload("FUYA_ASSET"))dropAsset(*this,*static_cast<const int*>(a->Data),target,{});
        if(target)if(auto a=ui::AcceptDragDropPayload("FUYA_MATERIAL")){
            go(Op::Select,target);go(Op::Paint,*static_cast<const int*>(a->Data));
        }
        if(auto a=ui::AcceptDragDropPayload("FUYA_PREFAB")){pending=Op::PlacePrefab;arg=*static_cast<const int*>(a->Data);}
        ui::EndDragDropTarget();
    };
    ui::PushFont(bold,17);
    if(ui::Selectable(("  "+p.sceneName+"###scene").c_str(),!s.selection,0,{available-37*scale,25*scale})){
        if(!s.running)go(Op::Select,0);
        revealPanel(Properties);
    }
    ui::PopFont();
    drop(0);tip("选中以修改场景属性，拖动对象至此解除父级");
    ui::SameLine();ui::TextDisabled("%d",int(p.entities.size()));
    ui::Separator();treeRows.clear();
    if(ui::BeginChild("##nodes",{0,-33*scale})){
        std::unordered_map<int,std::vector<int>> groups;
        for(auto& e:p.entities)groups[e.parent].push_back(e.id);
        std::vector<std::pair<int,int>> pendingRows;
        auto children=[&](int id,int level){
            auto& list=groups[id];for(auto it=list.rbegin();it!=list.rend();++it)pendingRows.emplace_back(*it,level);
        };
        if(treeQuery.empty())children(0,0);
        else for(auto i=p.entities.rbegin();i!=p.entities.rend();++i){
            if(ImStristr(i->name.c_str(),nullptr,treeQuery.c_str(),nullptr))pendingRows.emplace_back(i->id,0);
        }
        if(pendingRows.empty())ui::TextDisabled("%s",treeQuery.empty()?"空场景，点 + 创建对象":"没有匹配的对象");
        auto* d=ui::GetWindowDrawList();
        ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{2,2});
        while(!pendingRows.empty()) {
            auto [id,depth]=pendingRows.back();pendingRows.pop_back();
            const auto* e=p.find(id);if(!e)continue;
            bool branch=groups.contains(id)&&treeQuery.empty(),fold=collapsed.contains(id);
            if(branch&&!fold)children(id,depth+1);
            float wt=std::max(90.f,ui::GetContentRegionAvail().x);
            float h=27*scale;
            ui::PushID(id);
            auto pos=ui::GetCursorScreenPos();
            float l=pos.x+std::min(float(depth)*15*scale,wt*.45f);
            auto pt=[&](float x,float y){return ImVec2(l+x*scale,pos.y+h*.5f+y*scale);};
            bool selected=id==s.selection||extras.contains(id);
            ui::InvisibleButton("node",{wt-24*scale,h});
            treeRows[id]=item();
            bool over=ui::IsItemHovered();
            if(selected||over)d->AddRectFilled(pos,{pos.x+wt,pos.y+h},selected?IM_COL32(40,70,108,255):IM_COL32(44,54,69,255),3);
            if(id==s.selection)d->AddRectFilled(pos,{pos.x+3,pos.y+h},accent,2);
            if(depth)d->AddLine(pt(-3,-15),pt(-3,13),IM_COL32(60,74,94,255));
            if(branch){
                if(fold)d->AddTriangleFilled(pt(6,-4),pt(6,4),pt(11,0),dim);
                else d->AddTriangleFilled(pt(5,-2),pt(13,-2),pt(9,3),fg);
            }
            badge(d,pt(25,0),*e,scale);
            d->PushClipRect({l,pos.y},{pos.x+wt-26*scale,pos.y+h},true);
            d->AddText(pt(40,-8.5f),!e->visible?dim:id==s.selection?IM_COL32(178,216,255,255):fg,e->name.c_str());
            d->PopClipRect();
            if(ui::IsItemClicked()){
                if(branch&&ui::GetMousePos().x<pt(17,0).x){
                    if(fold)collapsed.erase(id);else collapsed.insert(id);
                } else {
                    if(ui::GetIO().KeyCtrl&&s.selection!=id&&s.selection&&!s.running) {
                        if(extras.contains(id))extras.erase(id);
                        else extras.insert(id);
                    } else {
                        if(!s.running){if(id!=s.selection)go(Op::Select,id);else extras.clear();}
                        else s.selection=id;
                        if(!openPanel[Properties])revealPanel(Properties);
                    }
                    if(ui::IsMouseDoubleClicked(0)&&!s.running){go(Op::Center,1);revealPanel(SceneView);}
                }
            }
            if(!s.running&&ui::BeginDragDropSource()){
                ui::SetDragDropPayload("FUYA_NODE",&id,sizeof(id));ui::TextUnformatted(e->name.c_str());ui::EndDragDropSource();
            }
            drop(id);
            if(!s.running&&ui::BeginPopupContextItem("node-actions")){
                if(id!=s.selection)go(Op::Select,id);
                if(ui::MenuItem("聚焦对象","F")){go(Op::Center,1);revealPanel(SceneView);}
                if(ui::MenuItem("重命名","F2")){pending=Op::Edit;arg=Name;}
                if(ui::MenuItem("复制子树","Ctrl+D"))pending=Op::Duplicate;
                if(ui::MenuItem("保存为预制体"))pending=Op::MakePrefab;
                if(ui::MenuItem("移到根层级",nullptr,false,e->parent!=0)){moveId=id;dest=0;}
                if(ui::MenuItem("向上移动"))pending=Op::Up;
                if(ui::MenuItem("向下移动"))pending=Op::Down;
                ui::Separator();if(ui::MenuItem("删除子树","Del"))pending=Op::Delete;
                ui::EndPopup();
            }
            ui::SameLine(0,0);
            if(ui::InvisibleButton("visibility",{23*scale,h})&&!s.running)go(Op::Visible,id);
            tip("切换对象可见性");
            auto eye=center(item());
            d->AddEllipse(xy(eye),{6*scale,4*scale},ui::IsItemHovered()?fg:dim);
            if(e->visible)d->AddCircleFilled(xy(eye),2*scale,dim);
            else d->AddLine({eye.x-6,eye.y+6},{eye.x+6,eye.y-6},dim);
            ui::PopID();
        }
        ui::PopStyleVar();
        if(ui::GetContentRegionAvail().y>8){
            if(ui::InvisibleButton("###blank",{-1,ui::GetContentRegionAvail().y})&&!s.running)go(Op::Select,0);
            drop(0);
        }
        if(ui::BeginPopupContextWindow("add-node",ImGuiPopupFlags_MouseButtonRight|ImGuiPopupFlags_NoOpenOverItems)){
            createMenu();ui::EndPopup();
        }
    }
    ui::EndChild();
    if(moveId>0&&s.reparent(moveId,dest)){collapsed.erase(dest);extras.clear();treeQuery.clear();}
    if(pending!=Op::Fit)go(pending,arg);
    if(ui::Button("场景设置",{-1,0})){if(!s.running)go(Op::Select,0);revealPanel(Properties);}
}

void* App::thumbnail(int i){
    if(i<0||i>=int(s.project.assets.size())||i>=int(thumbs.size()))return nullptr;
    if(previewRev!=s.assetRevision){thumbs.fill(nullptr);previewRev=s.assetRevision;}
    auto& asset=s.project.assets[i];if(asset.kind!=Kind::Image)return nullptr;
    if(!thumbs[i]){
        auto byte=[&](int n){return float(static_cast<unsigned char>(asset.data[n])*256+static_cast<unsigned char>(asset.data[n+1]));};
        float w=1,h=1;
        if(asset.data.size()>=24){w=byte(18);h=byte(22);}
        float k=126/std::max({w,h,1.f});
        thumbs[i]=c.renderLayer(10+i,128,128,{0,0,0,0},[&]{
            c.sprite(fuya::ImageView{0xf600000000000000ULL+(std::uint64_t(previewRev)<<12)+i,asset.data},
                (128-w*k)*.5f,(128-h*k)*.5f,w*k,h*k);
        });
    }
    return thumbs[i];
}
void* App::swatch(int surfaceId) {
    if(surfaceId<0||surfaceId>4)return nullptr;
    constexpr unsigned colors[]{0x72879f,0x81a1cb,0x36d9ff,0xff7724,0x48dbde};
    if(!balls[surfaceId])balls[surfaceId]=c.renderLayer(2+surfaceId,116,116,{0,0,0,0},[&]{
        if(surfaceId==0||!c.material(2,2,112,112,surfaceId,colors[surfaceId],true,.4f,1.3f,.39f))
            c.circle(58,58,55,{.45f,.53f,.64f});
    });
    return balls[surfaceId];
}

void App::views(bool game){
    if(!game&&s.project.space.enabled&&(!s.selected()||object3D||s.running)){spaceView();return;}
    auto& p=s.project;
    auto* d=ui::GetWindowDrawList();
    auto width=ui::GetContentRegionAvail().x;
    bool compact=width<(p.space.enabled?800:715)*scale;
    ui::SetCursorPosX(9*scale);ui::SetCursorPosY(ui::GetCursorPosY()+7*scale);
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,4*scale});
    auto toggle=[&](const char* label,bool on,const char* hover){
        if(on){ui::PushStyleColor(ImGuiCol_Button,IM_COL32(39,68,104,255));ui::PushStyleColor(ImGuiCol_Text,IM_COL32(154,206,255,255));}
        bool click=ui::Button(label);
        if(on)ui::PopStyleColor(2);
        tip(hover);
        return click;
    };
    if(!game){
        if(p.space.enabled){
            if(ui::Button("返回 3D"))select3D(0);
            ui::SameLine();
        }
        const char* toolNames[]{"移动","旋转","缩放","平移"};
        const char* keys[]{"W","E","R","Q"};
        const char* hints[]{"移动对象    W","旋转对象    E","缩放对象    R","平移视图    Q"};
        const float room=width/scale-(p.space.enabled?85:0);
        if(room>=264){
            for(int i=0;i<4;++i){
                if(i)ui::SameLine(0,3*scale);
                if(toggle(room<485?keys[i]:toolNames[i],tool==i,hints[i]))tool=i;
            }
            ui::SameLine(0,10*scale);
        }
        if(room>=555){
            if(toggle("吸附",grid,"显示网格并吸附，步长 16 像素，旋转步长 15°"))grid=!grid;
            ui::SameLine();if(toggle("取景框",cameraFrame,"显示游戏相机取景框"))cameraFrame=!cameraFrame;
            ui::SameLine();if(toggle("碰撞轮廓",debugPhysics,"切换碰撞调试    F8"))go(Op::OverlayPhysics);
        }else{
            if(ui::Button("工具"))ui::OpenPopup("canvasTools");
            if(ui::BeginPopup("canvasTools")){
                if(room<264){
                    for(int i=0;i<4;++i)if(ui::MenuItem(toolNames[i],keys[i],tool==i))tool=i;
                    ui::Separator();
                }
                ui::MenuItem("网格吸附",nullptr,&grid);
                ui::MenuItem("相机取景框",nullptr,&cameraFrame);
                if(ui::MenuItem("碰撞轮廓","F8",debugPhysics))go(Op::OverlayPhysics);
                if(ui::MenuItem("重置视图"))go(Op::Center);
                ui::EndPopup();
            }
        }
        if(room>320){
            ui::SameLine();
            if(ui::Button(std::format("{:.0f}%",viewZoom*100).c_str()))go(Op::Center);
            tip("重置缩放与平移");
        }
        if(!compact){
            ui::SameLine(width-152*scale);ui::SetNextItemWidth(141*scale);
            int next=0;
            if(ui::BeginCombo("##scene",p.sceneName.c_str())){
                for(auto* scene:s.orderedScenes())
                    if(ui::Selectable(scene->sceneName.c_str(),scene->sceneId==p.sceneId))next=scene->sceneId;
                ui::Separator();if(ui::Selectable("管理场景…"))revealPanel(Scenes);
                ui::EndCombo();
            }
            if(next&&next!=p.sceneId)go(Op::SceneSelect,next);
        }
    }else{
        if(toggle(!s.running?"运行当前场景":s.paused?"继续":"暂停",s.paused,!s.running?"运行当前场景    F6":s.paused?"继续运行    P":"暂停运行    P"))
            go(s.running?Op::Pause:Op::PlayHere);
        ui::SameLine();
        if(toggle(slow?"0.25x":"1.0x",slow,slow?"恢复正常速度":"切换到四分之一速度"))go(Op::Slow);
        if(!p.space.enabled&&width>322*scale){ui::SameLine();if(toggle("碰撞轮廓",debugPhysics,"切换碰撞调试    F8"))go(Op::OverlayPhysics);}
        if(s.running&&width>406*scale){ui::SameLine();if(ui::Button("重新运行"))go(Op::Replay);tip("从本次起点重新运行    R");}
        const bool game3D=s.running?s.game.world().space.enabled:p.space.enabled;
        if(game3D&&width>302*scale){
            ui::SameLine();
            const auto label=autoGameBudget&&s.running?
                std::format("自动 · {} px###autoRes",gameBudget.width):std::string("自动分辨率###autoRes");
            if(toggle(label.c_str(),autoGameBudget,"仅调整运行中的 3D 游戏视图，目标 60 FPS")){
                autoGameBudget=!autoGameBudget;
                gameBudget.reset();
            }
            if(ui::IsItemHovered()&&autoGameBudget&&gameBudget.predictedMs>0)
                ui::SetTooltip("GPU 预测 %.1f ms    已调整 %u 次",gameBudget.predictedMs,gameBudget.changes);
        }
        if(width>(game3D?635:490)*scale){
            ui::SameLine();auto* sc=s.running?p.scene(s.game.world().sceneId):&p;
            ui::TextDisabled("   %s   /   %d x %d",sc?sc->sceneName.c_str():"",p.width,p.height);
        }
    }
    ui::PopStyleVar();
    ui::SetCursorPosY(ui::GetCursorPosY()+2*scale);
    auto avail=ui::GetContentRegionAvail();
    if(avail.x<20||avail.y<20)return;
    auto pos=ui::GetCursorScreenPos();
    Box box{pos.x,pos.y,avail.x,avail.y};
    ui::InvisibleButton("canvas",avail,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    auto& io=ui::GetIO();mouse=vec(io.MousePos);
    bool over=ui::IsItemHovered();
    bool clicked=ui::IsItemClicked();
    const float fit=std::min((avail.x-10)/p.width,(avail.y-10)/p.height);
    float k=fit;
    if(!game){sceneArea=box;sceneFit=fit;k*=viewZoom;}
    Box b=surface();
    if(game){
        gameArea=b={pos.x+(avail.x-p.width*k)/2,pos.y+(avail.y-p.height*k)/2,p.width*k,p.height*k};
        if(s.running){
            if(clicked||(over&&ui::IsMouseClicked(1)))gameInput=true;
            if((ui::IsMouseClicked(0)&&!over)||io.WantTextInput||focusLost)gameInput=false;
            focusLost=false;
            if(!gameInput&&!gameHeld)clearPointer();
            if(gameInput&&!s.paused&&!io.KeyCtrl){
                auto held=[](ImGuiKey key,ImGuiKey key2){return ui::IsKeyDown(key)||ui::IsKeyDown(key2);};
                pad.left=held(ImGuiKey_LeftArrow,ImGuiKey_A);pad.right=held(ImGuiKey_RightArrow,ImGuiKey_D);
                pad.up=held(ImGuiKey_UpArrow,ImGuiKey_W);pad.down=held(ImGuiKey_DownArrow,ImGuiKey_S);
                pad.action=held(ImGuiKey_Space,ImGuiKey_Enter);
                pad.attack=ui::IsKeyDown(ImGuiKey_J);pad.dodge=ui::IsKeyDown(ImGuiKey_K);pad.sprint=io.KeyShift;pad.walk=ui::IsKeyDown(ImGuiKey_V);
                pad.leftCam=ui::IsKeyDown(ImGuiKey_Q);pad.rightCam=ui::IsKeyDown(ImGuiKey_E);pad.interact=ui::IsKeyDown(ImGuiKey_F);
                pad.toggleLock=ui::IsKeyDown(ImGuiKey_L);pad.toggleLow=ui::IsKeyDown(ImGuiKey_B);
                pad.atlas=ui::IsKeyDown(ImGuiKey_M);pad.gear=ui::IsKeyDown(ImGuiKey_I);pad.choice=ui::IsKeyDown(ImGuiKey_G);
                pad.storm=ui::IsKeyDown(ImGuiKey_1);pad.ward=ui::IsKeyDown(ImGuiKey_2);
                pad.save=ui::IsKeyDown(ImGuiKey_F2);pad.load=ui::IsKeyDown(ImGuiKey_F3);pad.resume=ui::IsKeyDown(ImGuiKey_C);
                if(over&&ui::IsMouseDown(1)){pad.lookX+=io.MouseDelta.x*.24f;pad.lookY+=io.MouseDelta.y*.24f;}
                actionPending|=ui::IsKeyPressed(ImGuiKey_Space,false)||ui::IsKeyPressed(ImGuiKey_Enter,false);
            }
            if(clicked&&b.hit(mouse)&&!s.paused){
                gameHeld=true;clickPending=true;clickAt={(mouse.x-b.x)/k,(mouse.y-b.y)/k};
            }
            if((gameHeld||over)&&gameInput&&!s.paused){
                pad.mx=(mouse.x-b.x)/k;pad.my=(mouse.y-b.y)/k;
            } else if(!gameHeld&&!s.game.world().aiming){pad.mx=pad.my=-1;}
            if(!ui::IsMouseDown(0))gameHeld=false;
            pad.click=gameHeld;
        }
    } else {
        if(over&&io.MouseWheel!=0)setView(viewZoom*std::pow(1.13f,io.MouseWheel),mouse);
        if(over&&(ui::IsMouseClicked(2)||(clicked&&tool==3))){panning=true;start=mouse;panBase=pan;}
        if(panning&&(ui::IsMouseDown(2)||(tool==3&&ui::IsMouseDown(0)))){
            pan=panBase+mouse-start;
            pan.x=std::clamp(pan.x,-b.w*.55f,b.w*.55f);pan.y=std::clamp(pan.y,-b.h*.55f,b.h*.55f);
            ui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }else panning=false;
        if(over&&ui::IsMouseClicked(1)&&!s.running)ui::OpenPopup("create-here");
        if(ui::BeginPopup("create-here")){createMenu();ui::EndPopup();}
        b=surface();k=b.w/p.width;
        Vec2 point=logical(mouse);
        auto selection=s.selected();
        auto poseAt=[&](const Entity& e){return previewAt>0||record?pose(e,previewAt):e;};
        if(clicked&&!s.running&&tool!=3){
            axis=0;resize=false;drag=false;
            int id=0;
            if(selection&&selection->visible){
                auto e=poseAt(*selection);
                Vec2 delta=(point-Vec2{e.x,e.y})*k;
                if(tool==0&&delta.x>8&&delta.x<67&&std::abs(delta.y)<7)axis=1;
                if(tool==0&&delta.y< -8&&delta.y> -67&&std::abs(delta.x)<7)axis=2;
                if(tool==1&&std::abs(std::hypot(delta.x,delta.y)-48)<10)axis=3;
                if(std::abs(delta.x-e.w*k/2)<8&&std::abs(delta.y-e.h*k/2)<8)resize=true;
                if(axis||resize)id=e.id;
                else if((previewAt>0||record)&&std::abs(point.x-e.x)<=e.w*.5f&&std::abs(point.y-e.y)<=e.h*.5f)id=e.id;
            }
            if(!id)id=hit(p.entities,point);
            if(extras.contains(id))id=s.selection;
            if(id!=s.selection)go(Op::Select,id);
            if(auto* e=s.selected()){
                if(!openPanel[Properties])revealPanel(Properties);
                auto at=poseAt(*e);base={at.x,at.y};start=point;
                initialAngle=at.angle;sizeBase={at.w,at.h};grab=base;
                moved=false;drag=true;draggingId=e->id;
                if(ui::IsMouseDoubleClicked(0)){go(Op::Center,1);drag=false;}
            }
        }
        if(!ui::IsMouseDown(0)||s.running||s.selection!=draggingId)drag=false;
        if(drag&&ui::IsMouseDragging(0,2)&&s.selected()){
            const auto e=*s.selected();
            auto delta=point-start;
            auto dest=base+delta;float angle=initialAngle;
            auto size=sizeBase;
            if(axis==1)dest.y=base.y;
            if(axis==2)dest.x=base.x;
            auto snap=[&](float n){return grid?std::round(n/16)*16:n;};
            dest.x=std::clamp(snap(dest.x),0.f,float(p.width));dest.y=std::clamp(snap(dest.y),0.f,float(p.height));
            if(tool==1){
                auto a=[](Vec2 v){return std::atan2(v.y,v.x)*180/std::numbers::pi_v<float>;};
                angle=initialAngle+std::remainder(a(point-base)-a(start-base),360.f);
                if(grid)angle=std::round(angle/15)*15;
                dest=base;
            } else if(resize||tool==2){
                dest=base;size.x=std::clamp(snap(size.x+2*delta.x),1.f,4096.f);
                size.y=std::clamp(snap(size.y+2*delta.y),1.f,4096.f);
                if(e.launcher||io.KeyShift)size.y=sizeBase.y*size.x/sizeBase.x;
            }
            if(!moved)s.mark(record?"录制关键帧":tool==1?"旋转对象":resize||tool==2?"调整尺寸":"移动对象");
            if(record&&e.motion==Motion::Keys){
                preview=false;
                s.keyframe({std::clamp(previewAt/e.period,0.f,1.f),dest.x-e.x,dest.y-e.y,
                    angle-e.angle,std::clamp(size.x/e.w,.05f,10.f)},false,false);
            } else {
                auto move=dest-grab;
                if(!extras.empty()&&tool==0&&!resize){
                    std::set<int> group=extras;group.insert(e.id);
                    for(int id:group)if(auto* node=p.find(id)){
                        int up=node->parent;
                        while(up&&!group.contains(up)){
                            auto* ancestor=p.find(up);up=ancestor?ancestor->parent:0;
                        }
                        if(!up)s.transform(id,node->x+move.x,node->y+move.y,node->w,node->h,node->angle);
                    }
                }else s.transform(e.id,dest.x,dest.y,size.x,size.y,angle);
                grab=dest;
            }
            moved=true;
        }
        if(!s.running&&ui::BeginDragDropTarget()){
            auto pick=[&](const char* id){return ui::AcceptDragDropPayload(id);};
            auto number=[](const ImGuiPayload* data){return *static_cast<const int*>(data->Data);};
            if(auto data=pick("FUYA_ASSET"))dropAsset(*this,number(data),hit(p.entities,point),point);
            if(auto data=pick("FUYA_PREFAB")){
                if(s.placePrefab(number(data)))s.move(point-Vec2{s.selected()->x,s.selected()->y});
            }
            if(auto data=pick("FUYA_MATERIAL")){
                int id=hit(p.entities,point);
                if(id){go(Op::Select,id);go(Op::Paint,number(data));}
                else s.say(L"请将材质拖到方块或圆球上",true);
            }
            ui::EndDragDropTarget();
        }
    }

    auto timeStart=Clock::now();
    const unsigned tw=unsigned(std::clamp(avail.x,1.f,4096.f)),th=unsigned(std::clamp(avail.y,1.f,4096.f));
    // A second, static Scene tab should not double the cost of playing.
    // Compare actual content (including undo/redo and asset replacement).
    auto& cache=cachedViews[game?1:0];
    const bool live=game?s.running:preview||previewAt>0||record;
    const bool reusable=!live&&cache.texture&&graphics==cache.device&&cache.revision==s.assetRevision&&
        cache.w==p.width&&cache.h==p.height&&cache.tw==tw&&cache.th==th&&
        cache.zoom==k&&cache.x==b.x-box.x&&cache.y==b.y-box.y&&cache.debug==debugPhysics&&
        cache.design==static_cast<const Scene&>(p);
    auto texture=reusable?cache.texture:c.renderLayer(game?1:0,tw,th,{.052f,.065f,.084f,1},[&]{
        c.transform(k,b.x-box.x,b.y-box.y);
        c.clip(0,0,float(p.width),float(p.height));
        if(game&&s.running){
            auto& w=s.game.world();
            if(autoGameBudget&&w.space.enabled){
                if(budgetScene!=w.sceneId){
                    budgetScene=w.sceneId;
                    gameBudget.reset();
                }
                const auto edge=unsigned(std::max(0.f,k*float(std::max(p.width,p.height))));
                if(!s.paused)gameBudget.update(c.gpuTiming().frame,c.resolvedTimings(),current.frame,edge);
                else gameBudget.suspend();
                // Never carry a Game override into Scene, thumbnails or other panels.
                struct RestoreBudget {
                    fuya::Canvas& canvas;
                    ~RestoreBudget(){canvas.spatialBudget(0);}
                } restore{c};
                c.spatialBudget(gameBudget.width);
                stage.draw(c,p,&w,w.time,debugPhysics);
            }else stage.draw(c,p,&w,w.time,debugPhysics);
        } else if(game) {
            budgetScene=-1;
            World initial;initial.entities=p.entities;initial.sceneId=p.sceneId;initial.lives=p.lives;
            if(p.space.enabled){
                initial.space=p.space;
                if(initial.space.camera.follow)for(auto& o:p.space.objects)if(o.visible&&o.role==Role3D::Player){
                    initial.space.camera.target=initial.space.camera.target+o.pos;break;
                }
                if(initial.space.frontier.enabled)previewRegion(initial.space,initial.space.camera.target);
            }
            for(auto& e:p.entities)if(e.launcher)initial.anchor={e.x,e.y};
            stage.draw(c,p,&initial,.25f,debugPhysics,true);
        } else if(preview||record||previewAt>0){
            Project animated;
            animated.width=p.width;animated.height=p.height;
            static_cast<Scene&>(animated)=p;
            sampleHierarchy(animated.entities,previewAt);
            editStage.draw(c,animated,nullptr,previewAt,debugPhysics);
        } else editStage.draw(c,p,nullptr,0,debugPhysics);
        c.unclip();
    });
    if(live)cache.texture=nullptr;
    else if(!reusable)cache={static_cast<const Scene&>(p),s.assetRevision,graphics,texture,
        p.width,p.height,tw,th,k,b.x-box.x,b.y-box.y,debugPhysics};
    d->PushClipRect(pos,{pos.x+avail.x,pos.y+avail.y},true);
    d->AddImage((ImTextureID)(uintptr_t)texture,pos,{pos.x+avail.x,pos.y+avail.y});
    d->AddRect({b.x,b.y},{b.x+b.w,b.y+b.h},game&&s.running?teal:IM_COL32(60,75,93,255));
    if(!game){
        auto pixel=[&](float x,float y){return ImVec2(b.x+k*x,b.y+k*y);};
        if(grid){
            int step=16;while(step*k<8)step*=2;
            for(int x=0;x<p.width;x+=step)d->AddLine(pixel(float(x),0),pixel(float(x),float(p.height)),IM_COL32(160,214,252,40));
            for(int y=0;y<p.height;y+=step)d->AddLine(pixel(0,float(y)),pixel(float(p.width),float(y)),IM_COL32(160,214,252,40));
        }
        if(cameraFrame||cameraTab){
            auto at=cameraCenter(p,p.width,p.height,p.entities);float w=p.width*.5f/p.zoom,h=p.height*.5f/p.zoom;
            d->AddRect(pixel(at.x-w,at.y-h),pixel(at.x+w,at.y+h),teal,0,0,2);
        }
        for(auto& object:p.entities)if(object.visible&&(object.id==s.selection||extras.contains(object.id))){
            auto e=previewAt>0||record?pose(object,previewAt):object;
            auto origin=pixel(e.x,e.y);
            const float a=e.angle*std::numbers::pi_v<float>/180;
            auto corner=[&](float x,float y){
                return ImVec2(origin.x+(e.w*x*std::cos(a)-e.h*y*std::sin(a))*k*.5f,
                    origin.y+(e.w*x*std::sin(a)+e.h*y*std::cos(a))*k*.5f);
            };
            auto edge=e.id==s.selection?accent:teal;
            d->AddQuad(corner(-1,-1),corner(1,-1),corner(1,1),corner(-1,1),edge,1.6f);
            if(e.id!=s.selection)continue;
            for(float x:{-1.f,1.f})for(float y:{-1.f,1.f}){
                auto v=corner(x,y);d->AddRectFilled({v.x-3,v.y-3},{v.x+3,v.y+3},fg);
                d->AddRect({v.x-4,v.y-4},{v.x+4,v.y+4},edge);
            }
            if(tool==1)d->AddCircle(origin,48,orange,48,2);
            if(tool==0){
                auto pt=[&](int x,int y){return ImVec2(origin.x+x,origin.y+y);};
                d->AddLine(origin,pt(58,0),red,2.4f);d->AddTriangleFilled(pt(65,0),pt(54,-5),pt(54,5),red);
                d->AddLine(origin,pt(0,-58),teal,2.4f);d->AddTriangleFilled(pt(0,-65),pt(-5,-54),pt(5,-54),teal);
                d->AddCircleFilled(origin,4,fg);
            }
            if(record||previewAt>0){
                ImVec2 previous{};bool has=false;
                for(auto& key:object.keys){
                    auto v=pixel(object.x+key.dx,object.y+key.dy);
                    if(has)d->AddLine(previous,v,teal,1.5f);
                    has=true;previous=v;d->AddCircleFilled(v,4,teal);
                }
            }
        }
        if(p.entities.empty()){
            const char* helpText="右键创建对象，或从项目面板拖入资源";
            d->AddText({pos.x+(avail.x-ui::CalcTextSize(helpText).x)*.5f,pos.y+avail.y*.5f},fg,helpText);
        }
    }
    d->PopClipRect();
    current.views+=ms(timeStart);
}
} // namespace studio
