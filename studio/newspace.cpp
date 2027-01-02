#include "fuya/gltf.hpp"
#include "fuya/prefab_transfer.hpp"
#include "fuya/dynamics.hpp"
#include "fuya/rigid.hpp"
#include "editor.hpp"
#include "inspector.hpp"
#include "imgui.h"
#include "imgui_stdlib.h"
#include <DirectXMath.h>
#include <algorithm>
#include <format>

namespace studio {
namespace ui=ImGui;
#include "terrain_brush.inl"
namespace {
using R=Role3D;
using M=Mesh3D;
constexpr const char* roles[]{"装饰","平台","玩家","晶体","星门","危险","移动平台","弹簧","敌人","石墙","刚体箱","回春草","篝火","动态灯"};
constexpr const char* meshes[]{"立方体","球体","圆柱","宝石","圆环","模型","棱锥","机器人"};
constexpr unsigned colors[]{0x9faeff,0x54e8c3,0xf8ffff,0xffb429,0xffdf84,0xff4857,0x88ccff,0xd489ff,0xffffff,0xdaccab,0xab6839,0x58ffae,0xfb8642,0xffd17b};
constexpr V3 sizes[]{{1,1,1},{5,1,4},{1.1f,1.1f,1.1f},{.8f,1.18f,.8f},{3,3,1.1f},{3,.5f,1},{4,1,3},{2,.4f,2},{.96f,2.1f,.96f},{5,2.8f,1},{1.1f,1.1f,1.1f},{.85f,1,.85f},{1,1.55f,1},{.3f,.3f,.3f}};
constexpr M shapes[]{M::Box,M::Box,M::Sphere,M::Crystal,M::Ring,M::Box,M::Box,M::Box,M::Box,M::Box,M::Box,M::Crystal,M::Cylinder,M::Sphere};
constexpr float rad=.01745329252f;
const char* componentName(ComponentKind k);
bool hasPilot(const Space& m,int except=0){
    for(auto& o:m.objects)if(o.role==R::Player&&o.id!=except&&o.visible)return true;
    return false;
}
ImU32 tint(unsigned c){return IM_COL32((c>>16)&255,(c>>8)&255,c&255,255);}
float dot(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
V3 axisVector(int i,float amount=1){return {i==0?amount:0.f,i==1?amount:0.f,i==2?amount:0.f};}
}
#include "set_dressing.inl"
#include "prefab_workshop.inl"
void App::resetOrbit(){
    cachedFoliage.reset();
    auto& m=s.project.space;orbit=m.camera;lastScene3D=s.project.sceneId;
    if(orbit.follow){
        for(auto& o:m.objects)if(o.role==R::Player&&o.visible){orbit.target=orbit.target+o.pos;break;}
        orbit.pitch=33;orbit.yaw=-24;orbit.distance=15.2f;
        orbit.target.y=.45f;orbit.target.z+=1.3f;
        if(m.adventure){orbit.target.z+=3.8f;
            if(m.terrain.valid())orbit.target.y+=m.terrain.height(orbit.target.x,orbit.target.z);orbit.yaw=-24;orbit.pitch=24;orbit.distance=12.8f;}
    }
    drag3D=0;
}
void App::select3D(int id){
    if(id!=jointObject){jointSlot=-1;jointDrag=0;jointAnchor=jointTarget={};}
    group3D.clear();if(id)group3D.insert(id);
    sculpt=sculptStroke=trackPrevious=false;previewPose8=-1;object3D=id;s.selection=0;extras.clear();stopPreview();drag3D=0;
}
void App::spaceAdd(int i){
    if(s.running||i<0||i>14||!s.project.space.enabled)return;
    auto& m=s.project.space;
    if(m.objects.size()>=1024){s.say(L"单个场景最多放入 1024 个 3D 对象",true);return;}
    if(i==2&&hasPilot(m)){s.say(L"当前场景已有玩家",true);return;}
    Object3D o;
    const int t=i==8?0:i>8?i-1:i;
    o.id=m.nextId();o.name=roles[t]+std::format("  {:02}",o.id);o.role=R(t);
    if(m.scripted&&t==0)o.name=meshes[0]+std::format("  {:02}",o.id);
    o.shape=shapes[t];o.color=colors[t];o.size=sizes[t];o.glow=(i==3||i==4)?.3f:0;
    o.pos={std::round(orbit.target.x),((i==1||i==6)?-.5f:i==3?1.f:o.size.y*.5f),std::round(orbit.target.z)};
    if(m.adventure){
        if(t==1){o.size={9,1,10};o.color=0xcfbf95;}
        if(t==10)o.mass=12;
        if(t==2||t==8){
            const bool enemy=t==8;
            o.size=enemy?V3{.96f,2.1f,.96f}:V3{.84f,1.9f,.84f};o.pos.y=.01f+o.size.y*.5f;
            o.mass=enemy?85.f:70.f;o.health=enemy?65:125;o.damage=enemy?14:34;
            o.reach=enemy?2.14f:2.95f;o.rotation.y=enemy?180.f:0.f;o.color=0xffffff;
            if(enemy&&m.terrain.valid())o.brain=sentryTree();
            if(!enemy){
                o.states[5].name="sprint";o.states[6].name="jump";o.states[7]={"dash",.038f,1};
            }
            auto model=enemy?"guardian.glb":"ranger.glb";
            if(s.project.asset(model)){o.mesh=model;o.clip="idle";o.shape=M::Model;}
        }
        if(t==3)++o.glow;
        if(t==13){o.pos.y=2.6f;o.intensity=8;o.pulse=.4f;}
    }
    if(i==8){
        if(!s.project.asset(asset3D)||s.project.asset(asset3D)->kind!=Kind::Mesh)return;
        o.shape=M::Model;o.mesh=o.name=asset3D;
        if(gltfName(o.mesh)){o.color=0xffffff;o.size={1,2,1};o.pos.y=1;}
    }
    if(m.terrain.valid())o.pos.y+=m.terrain.height(o.pos.x,o.pos.z);
    s.mark("添加 "+o.name);m.objects.push_back(o);select3D(o.id);
    if(i==2){s.project.hud=true;if(m.camera.follow)m.camera.target=m.adventure?V3{0,.52f,0}:V3{0,.2f,3};}
    s.say(L"已创建  "+wide(o.name));
}
void App::spaceOp(Op op){
    auto& m=s.project.space;auto o=m.find(object3D);if(s.running||!o)return;
    int i=int(o-m.objects.data());
    if(op==Op::Center){orbit.target=o->pos;orbit.distance=std::clamp(3*std::max({o->size.x,o->size.y,o->size.z}),4.f,150.f);return;}
    if(op==Op::Edit){
        auto name=prompt(window,L"重命名 3D 对象",wide(o->name));
        if(name&&!name->empty()){s.mark();o->name=utf8(*name);}return;
    }
    if(op==Op::Duplicate){
        if(m.objects.size()>=1024||o->role==R::Player){s.say(L"无法复制玩家或超出对象数量上限",true);return;}
        auto copy=*o;copy.prefab={};copy.name+=" 副本";copy.id=m.nextId();copy.pos.x+=1;
        prefab3d::remapTargets(copy,{{o->id,copy.id}},true);
        prefab3d::transformJoints(copy,o->pos,copy.pos);
        if(!prefab3d::goodPose(copy)){s.say(L"复制后对象或关节锚点超出范围",true);return;}
        s.mark("复制 "+o->name);m.objects.push_back(copy);select3D(copy.id);
    }else if(op==Op::Delete){
        s.mark("删除 "+o->name);
        if(s.project.story.boss==o->id)s.project.story.boss=0;
        for(auto& q:s.project.story.nodes)if(q.trigger==Trigger::Reach&&q.count==o->id)q.count=0;
        const std::map<int,int> removed{{o->id,INT_MAX}};
        for(auto& object:m.objects)prefab3d::remapTargets(object,removed,true);
        prefab3d::unlinkInstance(m,o->id);
        m.objects.erase(m.objects.begin()+i);select3D(0);
    }else{
        int j=i+(op==Op::Up?-1:1);
        if(j>=0&&j<int(m.objects.size())){s.mark();std::swap(m.objects[i],m.objects[j]);}
    }
}
void App::spaceTools(){
    ui::BeginDisabled(s.running);
    if(s.project.space.adventure){
        ui::TextDisabled("第三人称冒险");
        for(int id:{2,8,9,10,11,12,13})if(ui::MenuItem(roles[id]))spaceAdd(id==2?2:id+1);
        ui::Separator();
    }
    if(s.project.space.scripted){
        ui::TextDisabled("基础几何体");
        for(int i:{0,1,2,3,4,6,7})if(ui::MenuItem(meshes[i])){
            const auto size=s.project.space.objects.size();
            spaceAdd(0);
            if(s.project.space.objects.size()>size){
                auto& obj=s.project.space.objects.back();
                obj.name=meshes[i]+std::format("  {:02}",obj.id);obj.shape=M(i);
                s.say(L"已创建  "+wide(obj.name));
            }
        }
    }else{
        ui::TextDisabled("3D 组件");
        for(int i:{1,2,3,4,5,6,7,0})if((!s.project.space.adventure||(i!=2&&i!=7))&&ui::MenuItem(roles[i]))spaceAdd(i);
    }
    if(ui::BeginMenu("模型")){
        bool any=false;
        for(auto& item:s.project.assets)if(item.kind==Kind::Mesh){
            any=true;
            if(ui::MenuItem(item.name.c_str())){asset3D=item.name;spaceAdd(8);}
        }
        if(!any)ui::TextDisabled("导入 GLB / glTF / OBJ 后可用");
        ui::EndMenu();
    }
    ui::Separator();
    ui::TextDisabled("屏幕 UI");
    for(auto sh:{Shape::Button,Shape::Panel,Shape::Label,Shape::Sprite}){
        if(ui::MenuItem(utf8(kindName(sh)).c_str())){
            go(Op::Create,int(sh));
            if(!s.failed)if(auto* e=s.selected())e->ui=true;
        }
    }
    ui::EndDisabled();
}
void App::spaceTree(){
    auto& p=s.project;
    ui::SetNextItemWidth(std::max(66.f,ui::GetContentRegionAvail().x-44*scale));
    ui::InputTextWithHint("##filter","搜索名称或类型",&treeQuery);ui::SameLine();
    if(ui::Button("+",{34*scale,0}))ui::OpenPopup("add3");
    ui::SetItemTooltip("添加对象");
    if(ui::BeginPopup("add3")){spaceTools();ui::EndPopup();}
    ui::Spacing();
    ui::BeginDisabled(s.running);
    if(ui::Selectable((p.sceneName+"###world").c_str(),!object3D&&!s.selection)){
        select3D(0);revealPanel(Properties);
    }
    ui::SetItemTooltip("编辑场景、环境与相机");
    const bool stack=ui::GetContentRegionAvail().x<186*scale;
    float half=stack?-1.f:(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x)*.5f;
    if(ui::Button("场景设置",{half,0})){select3D(0);revealPanel(Properties);}
    if(!stack)ui::SameLine();
    if(ui::Button("3D 预制体",{-1.f,0}))openPrefab3D=true;
    ui::Separator();
    auto row=[&](Object3D& o){
        const auto* type=p.space.scripted?meshes[int(o.shape)]:roles[int(o.role)];
        if(o.name.find(treeQuery)==std::string::npos&&std::string_view(type).find(treeQuery)==std::string_view::npos&&
           std::none_of(o.behaviors.begin(),o.behaviors.end(),[&](auto& b){return b.script.find(treeQuery)!=std::string::npos||b.channel.find(treeQuery)!=std::string::npos||std::string_view(componentName(b.kind)).find(treeQuery)!=std::string_view::npos;}))return;
        ui::PushID(o.id);
        bool visible=o.visible;
        if(ui::Checkbox("##show",&visible)){
            if(visible&&o.role==R::Player&&hasPilot(p.space,o.id))s.say(L"已有启用中的玩家",true);
            else{s.mark();o.visible=visible;}
        }
        ui::SetItemTooltip("%s对象",p.space.scripted?(o.visible?"隐藏":"显示"):(o.visible?"禁用":"启用"));
        ui::SameLine(0,7*scale);
        auto at=ui::GetCursorScreenPos();
        auto* d=ui::GetWindowDrawList();
        if(ui::Selectable("##node",object3D==o.id||group3D.contains(o.id),ImGuiSelectableFlags_AllowDoubleClick,{0,ui::GetFrameHeight()})){
            chooseProp(o.id,ui::GetIO().KeyCtrl);if(ui::IsMouseDoubleClicked(0))spaceOp(Op::Center);
        }
        if(ui::IsItemHovered())ui::SetTooltip("%s    /    %s   #%d",o.name.c_str(),type,o.id);
        if(!p.space.adventure&&ui::BeginDragDropTarget()){
            if(auto* data=ui::AcceptDragDropPayload("FUYA_ASSET")){
                int index=*static_cast<const int*>(data->Data);
                if(index>=0&&index<int(p.assets.size())&&p.assets[index].kind==Kind::Lua){
                    select3D(o.id);go(Op::Bind,index);revealPanel(Properties);
                }else s.say(L"请拖入 Lua 脚本",true);
            }
            ui::EndDragDropTarget();
        }
        auto y=at.y+ui::GetFrameHeight()*.5f;
        float x=at.x+9*scale,b=5*scale;
        ImVec2 diamond[]{{x-b,y},{x,y-b},{x+b,y},{x,y+b}};
        d->AddConvexPolyFilled(diamond,4,tint(o.color));
        d->AddText({x+13*scale,y-ui::GetFontSize()*.5f},ui::GetColorU32(visible?ImGuiCol_Text:ImGuiCol_TextDisabled),o.name.c_str());
        ui::PopID();
    };
    if(p.space.scripted){
        if(treeQuery.empty()&&p.space.objects.empty()){
            if(ui::Button("+ 立方体",{-1,0}))spaceAdd(0);
            ui::SetItemTooltip("创建物体，在检查器中拖入组件");
        }
        const bool grouped=p.space.objects.size()>32&&
            std::any_of(p.space.objects.begin(),p.space.objects.end(),[](auto& item){return !item.behaviors.empty();});
        if(grouped){
            if(ui::CollapsingHeader("组件对象",ImGuiTreeNodeFlags_DefaultOpen))
                for(auto& o:p.space.objects)if(!o.behaviors.empty())row(o);
            if(ui::CollapsingHeader("场景布景",ImGuiTreeNodeFlags_DefaultOpen))
                for(auto& o:p.space.objects)if(o.behaviors.empty())row(o);
        }else for(auto& o:p.space.objects)row(o);
    }else for(int group:{0,1,2}){
        const char* label=group==0?"关卡对象":group==1?"地形与机关":"环境装饰";
        if(treeQuery.empty()&&!ui::CollapsingHeader(label,group<2?ImGuiTreeNodeFlags_DefaultOpen:0))continue;
        for(auto& o:p.space.objects){
            int section=o.role==R::Decor?2:o.role==R::Player||o.role==R::Enemy||o.role==R::Pickup||o.role==R::Exit?0:1;
            if(group==section)row(o);
        }
    }
    if(!p.entities.empty()&&ui::CollapsingHeader("屏幕 UI",ImGuiTreeNodeFlags_DefaultOpen)){
        for(auto& e:p.entities){
            if(e.name.find(treeQuery)!=std::string::npos&&ui::Selectable((e.name+"###hud"+std::to_string(e.id)).c_str(),s.selection==e.id))go(Op::Select,e.id);
        }
    }
    ui::EndDisabled();
}

namespace {
bool parameterName(const std::string& key){
    if(key.empty()||key.size()>40||(key.front()>='0'&&key.front()<='9'))return false;
    return std::all_of(key.begin(),key.end(),[](char ch){
        return ch=='_'||(ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9');
    });
}
void behaviorParameters(Session& s,Behavior3D& b,const auto& mark){
    constexpr double lo=-1000000,hi=1000000;
    if(!b.params.empty()&&ui::BeginTable("##values",3,ImGuiTableFlags_SizingStretchProp)){
        ui::TableSetupColumn("参数",ImGuiTableColumnFlags_WidthStretch,.45f);
        ui::TableSetupColumn("数值",ImGuiTableColumnFlags_WidthStretch,.55f);
        ui::TableSetupColumn("删除",ImGuiTableColumnFlags_WidthFixed,ui::GetFrameHeight());
        for(auto it=b.params.begin();it!=b.params.end();){
            auto& [key,value]=*it;
            ui::PushID(key.c_str());
            ui::TableNextRow();ui::TableNextColumn();
            ui::AlignTextToFramePadding();ui::TextUnformatted(key.c_str());
            ui::SetItemTooltip("param('%s', 0)",key.c_str());
            ui::TableNextColumn();
            double edited=value;
            ui::SetNextItemWidth(-1);
            if(ui::DragScalar("##value",ImGuiDataType_Double,&edited,.05f,&lo,&hi,"%.10g",
                    ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoRoundToFormat)&&std::isfinite(edited)){
                mark();value=std::clamp(edited,lo,hi);
            }
            ui::SetItemTooltip("拖动调整，Ctrl + 单击输入");
            ui::TableNextColumn();
            bool remove=ui::Button("-",{-1,0});
            ui::SetItemTooltip("移除参数 %s",key.c_str());ui::PopID();
            if(remove){s.mark("移除参数 "+key);it=b.params.erase(it);}else ++it;
        }
        ui::EndTable();
    }
    static std::string key;
    static double value{};
    ui::BeginDisabled(b.params.size()>=32);
    if(ui::Button("+ 参数")){key.clear();value=0;ui::OpenPopup("参数设置");}
    ui::EndDisabled();
    ui::SetItemTooltip("Lua 读取示例  param('speed', 50)");
    if(ui::BeginPopup("参数设置")){
        if(ui::IsWindowAppearing())ui::SetKeyboardFocusHere();
        ui::InputTextWithHint("名称","speed",&key);
        ui::InputDouble("初值",&value,0,0,"%.10g");
        const bool submit=ui::IsKeyPressed(ImGuiKey_Enter,false);
        const bool valid=parameterName(key)&&!b.params.contains(key)&&std::isfinite(value)&&value>=lo&&value<=hi;
        if(!parameterName(key))ui::TextDisabled("英文、数字或下划线，首位不能是数字，最多 40 字符");
        else if(b.params.contains(key))ui::TextDisabled("已存在同名参数");
        else if(!valid)ui::TextDisabled("数值范围  -1000000 到 1000000");
        else ui::TextDisabled("param('%s', %.10g)",key.c_str(),value);
        ui::BeginDisabled(!valid);
        if((ui::Button("添加")||submit)&&valid){
            s.mark("添加参数 "+key);b.params.emplace(key,value);ui::CloseCurrentPopup();
        }
        ui::EndDisabled();ui::SameLine();
        if(ui::Button("取消"))ui::CloseCurrentPopup();
        ui::EndPopup();
    }
}
const char* componentName(ComponentKind kind){
    const auto* spec=describeComponent(kind);
    return spec?spec->label:"未知组件";
}
const char* jointLabel(int kind){
    constexpr const char* labels[]{"铰链","定长连杆","球窝","固定","弹簧","绳索"};
    return kind>=0&&kind<int(std::size(labels))?labels[kind]:"关节";
}
void chassisBody(Component& body){configureVehicleBody(body);}

// Orthographic vertex editing works in normalized child space. Keep the same
// scale, plane and point for the whole gesture, including coincident vertices.
int hullProjection(Session& session,std::vector<HullPoint>& points,bool spatial,float unit){
    auto* state=ui::GetStateStorage();
    auto planeKey=ui::GetID("plane"),pointKey=ui::GetID("point"),sizeKey=ui::GetID("size");
    auto dragKey=ui::GetID("drag"),changedKey=ui::GetID("changed");
    int plane=spatial?state->GetInt(planeKey):0,n=int(points.size());
    int selected=std::clamp(state->GetInt(pointKey),0,n-1);
    if(spatial){
        constexpr const char* planes[]{"XY 正视","XZ 俯视","ZY 侧视"};
        for(int i=0;i<3;++i){
            if(i)ui::SameLine();
            if(ui::RadioButton(planes[i],i==plane)){plane=i;state->SetInt(planeKey,i);}
        }
    }
    auto horiz=[&](HullPoint& p)->float&{return plane==2?p.z:p.x;};
    auto vert=[&](HullPoint& p)->float&{return plane==1?p.z:p.y;};
    const float sign=spatial?-1.f:1.f;
    ImVec2 at=ui::GetCursorScreenPos(),size{std::max(80.f,ui::GetContentRegionAvail().x),145*unit};
    ui::InvisibleButton("##hull-canvas",size);
    bool held=ui::IsItemActive(),clicked=ui::IsItemClicked(),over=ui::IsItemHovered();
    auto mouse=ui::GetIO().MousePos;
    float bound=.5f;
    for(auto& p:points)bound=std::max({bound,std::abs(horiz(p)),std::abs(vert(p))});
    if(!held||clicked)state->SetFloat(sizeKey,bound);
    float factor=.39f*std::min(size.x,size.y)/state->GetFloat(sizeKey,bound);
    ImVec2 mid{at.x+.5f*size.x,at.y+.5f*size.y};
    auto project=[&](int i){return ImVec2{mid.x+factor*horiz(points[i]),mid.y+factor*sign*vert(points[i])};};
    int hot=-1;
    float nearest=10*unit;
    for(int i=0;i<n;++i){
        auto p=project(i);
        float dist=std::hypot(p.x-mouse.x,p.y-mouse.y);
        if(dist<nearest){hot=i;nearest=dist;}
    }
    if(over&&hot>=0){
        ui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if(!held)ui::SetTooltip("拖动顶点 · Ctrl 吸附 · 右键切换重合点");
        ImVec2 pos=project(hot);
        auto aligned=[&](int i){
            auto p=project(i);return std::hypot(pos.x-p.x,pos.y-p.y)<1.5f*unit;
        };
        if(aligned(selected))hot=selected;
        if(ui::IsMouseClicked(1)){
            for(int i=1;i<=n;++i)if(aligned((hot+i)%n)){selected=(hot+i)%n;break;}
        }
    }
    if(clicked){
        state->SetInt(dragKey,hot);state->SetBool(changedKey,false);
        if(hot>=0)selected=hot;
    }
    int drag=state->GetInt(dragKey,-1);
    if(held&&drag>=0&&drag<n&&ui::IsMouseDragging(0,2.f)){
        if(!state->GetBool(changedKey)){session.mark("拖动凸包顶点");state->SetBool(changedKey,true);}
        auto snap=[](float x){
            return std::clamp(ui::GetIO().KeyCtrl?std::round(x*20)*.05f:x,-100.f,100.f);
        };
        horiz(points[drag])=snap((mouse.x-mid.x)/factor);
        vert(points[drag])=snap((mouse.y-mid.y)*sign/factor);
    }
    state->SetInt(pointKey,selected);
    auto* draw=ui::GetWindowDrawList();
    ImVec2 end{at.x+size.x,at.y+size.y};
    draw->PushClipRect(at,end,true);
    draw->AddRectFilled(at,end,IM_COL32(13,22,33,245),4*unit);
    draw->AddLine({at.x,mid.y},{end.x,mid.y},IM_COL32(64,80,100,155));
    draw->AddLine({mid.x,at.y},{mid.x,end.y},IM_COL32(64,80,100,155));
    float side=factor*.5f;
    draw->AddRect({mid.x-side,mid.y-side},{mid.x+side,mid.y+side},IM_COL32(99,128,151,142));
    for(int i=0;i<n;++i)for(int j=i+1;j<n;++j){
        auto a=project(i),b=project(j);
        bool left=false,right=false;
        for(int k=0;k<n;++k){
            auto p=project(k);
            float cross2=(b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x);
            left|=cross2<-.01f;right|=cross2>.01f;
            if(left&&right)break;
        }
        if(!(left&&right))draw->AddLine(a,b,IM_COL32(86,211,181,240),1.7f*unit);
    }
    for(int i=0;i<n;++i)draw->AddCircleFilled(project(i),4.3f*unit,IM_COL32(137,227,212,255));
    draw->AddCircleFilled(project(selected),5.8f*unit,IM_COL32(255,201,90,255));
    auto label=std::format("#{:02}",selected+1);
    draw->AddText({at.x+7*unit,at.y+4*unit},IM_COL32(255,207,114,255),label.c_str());
    draw->PopClipRect();
    return selected;
}
void drawHullProperties(Session& session,Component& part,bool spatial,float unit,const auto& mark){
    auto& vertices=part.hull;
    const int minimum=spatial?4:3;
    if(vertices.empty()){
        ui::TextDisabled("默认楔形");
        ui::SameLine();
        if(ui::Button("展开顶点")){
            session.mark("复制楔形顶点");
            vertices=physics::wedgePoints(spatial);
        }
    }else{
        ui::TextDisabled("归一化顶点   %d / 24",int(vertices.size()));
        ui::SameLine();
        if(ui::SmallButton("恢复楔形")){session.mark("恢复楔形顶点");vertices.clear();return;}
        ui::SetItemTooltip("恢复默认楔形，撤销可找回自定义顶点");
        ui::SetNextItemOpen(true,ImGuiCond_Once);
        if(ui::TreeNode("编辑凸包")){
            int selected=hullProjection(session,vertices,spatial,unit);
            auto activeKey=ui::GetID("point");
            constexpr float lo=-100,hi=100;
            for(int i=0;i<int(vertices.size());++i){
                ui::PushID(i);
                const auto& v=vertices[i];float values[]{v.x,v.y,v.z};
                auto label=std::format("{:02}",i+1);
                if(ui::Selectable(label.c_str(),selected==i,0,{24*unit,0}))ui::GetStateStorage()->SetInt(activeKey,i);
                ui::SameLine();ui::SetNextItemWidth(-51*unit);
                if(ui::DragScalarN("##vertex",ImGuiDataType_Float,values,spatial?3:2,.01f,&lo,&hi,"%.3f",ImGuiSliderFlags_AlwaysClamp)
                   &&std::isfinite(values[0])&&std::isfinite(values[1])&&std::isfinite(values[2])){
                    mark();vertices[i]={values[0],values[1],values[2]};ui::GetStateStorage()->SetInt(activeKey,i);
                }
                ui::SameLine();ui::BeginDisabled(int(vertices.size())<=minimum);
                bool erase=ui::SmallButton("移除");ui::EndDisabled();ui::PopID();
                if(erase){session.mark("移除凸包顶点");vertices.erase(vertices.begin()+i);break;}
            }
            ui::BeginDisabled(vertices.size()>=24);
            if(ui::Button("+ 顶点")){
                session.mark("新增凸包顶点");
                ui::GetStateStorage()->SetInt(activeKey,int(vertices.size()));
                vertices.push_back({0,.5f,spatial?-.5f:0});
            }
            ui::EndDisabled();
            ui::SameLine();ui::TextDisabled("坐标按尺寸缩放");
            std::string issue;
            if(!vertices.empty()&&!validateComponents({part},issue,spatial?3:2)){
                ui::PushTextWrapPos();ui::TextColored({1,.67f,.32f,1},"%s",issue.c_str());ui::PopTextWrapPos();
            }
            ui::TreePop();
        }
    }
}
Box lastBox(){
    auto p=ui::GetItemRectMin(),s=ui::GetItemRectSize();return {p.x,p.y,s.x,s.y};
}
std::vector<Component>* objectComponents(Project& p,bool space,int id){
    if(space){if(auto* o=p.space.find(id))return &o->behaviors;}
    else if(auto* e=p.find(id))return &e->behaviors;
    return nullptr;
}
}

void App::componentEntry(bool spatial,int id){
    auto* list=objectComponents(s.project,spatial,id);
    if(!list)return;
    ui::PushID("module-entry");
    auto caption=std::format("组件库    +    已挂载 {} 个",list->size());
    ui::PushStyleColor(ImGuiCol_Button,ImVec4(.12f,.32f,.38f,1));
    if(ui::Button(caption.c_str(),{-1,30*scale})){
        componentOpen=true;componentOwner=id;componentSpatial=spatial;
    }
    ui::PopStyleColor();
    componentButton=lastBox();
    ui::SetItemTooltip(spatial&&s.project.space.adventure?"添加箱形或球形物理体":"拖入物理、控制、逻辑或界面组件");
    if(spatial&&std::any_of(list->begin(),list->end(),[](const auto& item){
        return item.kind==ComponentKind::Body||item.kind==ComponentKind::Collider||item.kind==ComponentKind::Vehicle;
    }))ui::Checkbox("碰撞体线框",&showColliders);
    int slot=0;
    for(auto& b:*list){
        ui::PushID(slot);
        if(b.kind==ComponentKind::Logic){
            if(ui::Button("打开逻辑图"))openLogic(spatial,id,slot);
            ui::SameLine();ui::TextDisabled("%d 主节点  ·  %d 子图",int(b.logic.nodes.size()),int(b.functions.size()));
        }else if(spatial&&b.kind==ComponentKind::Joint){
            const bool editing=jointObject==id&&jointSlot==slot&&jointScene==s.project.sceneId;
            if(ui::Button(editing?"完成锚点":"编辑锚点")){
                if(editing){jointSlot=-1;jointDrag=0;}
                else editConstraint(id,slot);
            }
            ui::SameLine();
            if(ui::SmallButton(jointLabel(int(b.value("kind"))))){
                componentOpen=true;componentOwner=id;componentSpatial=true;
            }
        }else{
            if(ui::Selectable(b.kind==ComponentKind::Script?b.script.c_str():componentName(b.kind),false)){
                componentOpen=true;componentOwner=id;componentSpatial=spatial;
            }
        }
        if(!b.enabled){ui::SameLine();ui::TextDisabled("已停用");}
        ui::PopID();++slot;
    }
    ui::PopID();
}

void App::componentEditor(){
    if(!componentOpen)return;
    const auto is3D=componentSpatial;
    const int owner=componentOwner;
    auto& p=s.project;
    auto* list=objectComponents(p,is3D,owner);
    const bool adventure=is3D&&p.space.adventure;
    auto* target=adventure?p.space.find(owner):nullptr;
    if(!list||s.running||p.space.enabled!=is3D||
       (adventure&&(!target||target->streamed||(target->role!=R::Decor&&target->role!=R::Crate&&
           target->role!=R::Wall&&target->role!=R::Platform)))){
        componentOpen=false;return;
    }
    auto& v=*list;
    auto* vp=ui::GetMainViewport();
    ui::SetNextWindowPos(vp->GetWorkCenter(),ImGuiCond_Appearing,{.5f,.5f});
    ui::SetNextWindowSize({std::min(704*scale,vp->WorkSize.x-20),std::min(518*scale,vp->WorkSize.y-32)},ImGuiCond_Appearing);
    ui::SetNextWindowSizeConstraints({std::min(510*scale,vp->WorkSize.x-20),std::min(350*scale,vp->WorkSize.y-32)},vp->WorkSize);
    if(!ui::Begin("组件库###Components",&componentOpen,ImGuiWindowFlags_NoDocking)){
        ui::End();return;
    }
    graphFocused|=ui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    ui::PushID(owner);ui::PushID(is3D?1:0);
    const auto& name=is3D?p.space.find(owner)->name:p.find(owner)->name;
    ui::TextColored({.40f,.89f,.83f,1},"%s  /  %s",is3D?"3D":"2D",name.c_str());
    ui::SameLine();ui::TextDisabled(" #%d",owner);
    ui::Separator();
    int add=-1;
    auto findKind=[&](ComponentKind kind){
        return std::find_if(v.begin(),v.end(),[&](const auto& b){return b.kind==kind;});
    };
    auto lua=std::find_if(p.assets.begin(),p.assets.end(),[](auto& a){return a.kind==Kind::Lua;});
    bool haveLua=lua!=p.assets.end();
    ui::BeginChild("##palette",{166*scale,0},ImGuiChildFlags_Borders);
    ui::TextDisabled("拖放或点击添加");
    const auto types=componentCatalog();
    const auto dimension=is3D?ComponentSpace::Spatial:ComponentSpace::Planar;
    const float rowH=std::clamp(std::floor((ui::GetContentRegionAvail().y-39*scale)/std::size(types)-ui::GetStyle().ItemSpacing.y),
                                20*scale,32*scale);
    for(const auto& spec:types){
        auto kind=spec.kind;
        if(adventure&&kind!=ComponentKind::Body)continue;
        const int i=int(kind);
        bool unique=spec.singleton&&findKind(kind)!=v.end();
        bool absent=(kind==ComponentKind::Script&&!haveLua)||!spec.supports(dimension);
        ui::BeginDisabled(unique||absent);
        ui::PushID(i);
        ui::PushStyleColor(ImGuiCol_Button,kind==ComponentKind::Logic?ImVec4(.12f,.32f,.38f,1):ImVec4(.16f,.21f,.28f,1));
        if(ui::Button(spec.label,{-1,rowH}))add=i;
        componentTile[i]=ui::IsItemVisible()?lastBox():Box{};
        ui::PopStyleColor();
        if(!ui::IsMouseDown(0)&&ui::IsItemHovered(ImGuiHoveredFlags_DelayShort|ImGuiHoveredFlags_AllowWhenDisabled)){
            if(unique)ui::SetTooltip("已添加，可在右侧调整");
            else if(absent)ui::SetTooltip("%s",kind==ComponentKind::Script?"先导入 Lua 脚本":"适用于 3D 对象");
            else if(kind==ComponentKind::Collider)ui::SetTooltip("添加一个子形状，组合成复合碰撞体");
            else if(kind==ComponentKind::Joint)ui::SetTooltip("连接两个物体或固定在世界锚点上");
            else if(kind==ComponentKind::Vehicle)ui::SetTooltip("添加四轮悬挂、驱动、转向与制动");
        }
        if(ui::BeginDragDropSource()){
            ui::SetDragDropPayload("FUYA_COMPONENT",&i,sizeof(i));
            ui::Text("+  %s",componentName(kind));
            ui::EndDragDropSource();
        }
        ui::PopID();
        ui::EndDisabled();
    }
    if(is3D&&!adventure&&ui::Button("新建 Lua 脚本",{-1,0})){
        object3D=owner;componentOpen=false;go(Op::NewScript);
    }
    if(!haveLua&&!is3D)ui::TextWrapped("导入 Lua 文件后可挂载脚本。");
    if(adventure)ui::TextWrapped("与玩家、箱子和地形一起碰撞。");
    else if(is3D&&!p.space.scripted)ui::TextWrapped("添加后启用自由模式");
    ui::EndChild();ui::SameLine();
    ui::BeginGroup();
    ui::PushStyleColor(ImGuiCol_Button,ImVec4(.105f,.18f,.22f,1));
    ui::Button("+   将组件拖到这里",{-1,48*scale});
    componentDrop=lastBox();ui::PopStyleColor();
    if(ui::BeginDragDropTarget()){
        if(auto* data=ui::AcceptDragDropPayload("FUYA_COMPONENT"))add=*static_cast<const int*>(data->Data);
        ui::EndDragDropTarget();
    }
    ui::BeginChild("##instances",{0,0});
    // Only scroll the instance list. The palette and drag target remain fixed.
    auto focusKey=ui::GetID("focus-added");
    int focusSlot=ui::GetStateStorage()->GetInt(focusKey,-1);
    if(focusSlot>=0)ui::GetStateStorage()->SetInt(focusKey,-1);
    if(v.empty())ui::TextDisabled("从左侧选择第一个组件");
    auto mark=[&](){
        const auto item=ui::GetItemID();
        auto* store=ui::GetStateStorage();const auto key=ui::GetID("last");
        if(!ui::IsItemActive()||ui::IsItemActivated()||store->GetInt(key)!=int(item))s.mark("修改组件参数");
        store->SetInt(key,ui::IsItemActive()?int(item):0);
    };
    for(int i=0;i<int(v.size());++i){
        auto& b=v[i];ui::PushID(i);
        ui::Separator();
        bool on=b.enabled;
        if(ui::Checkbox("##on",&on)){s.mark("切换组件");b.enabled=on;}
        if(i==focusSlot)ui::SetScrollHereY(0.f);
        ui::SameLine();ui::TextUnformatted(componentName(b.kind));
        ui::SameLine(std::max(130.f*scale,ui::GetWindowWidth()-124*scale));
        ui::BeginDisabled(!i);bool up=ui::ArrowButton("##up",ImGuiDir_Up);ui::EndDisabled();ui::SameLine();
        ui::BeginDisabled(i+1==int(v.size()));bool down=ui::ArrowButton("##down",ImGuiDir_Down);ui::EndDisabled();ui::SameLine();
        bool remove=ui::Button("移除");
        if(remove||up||down){
            s.mark(remove?"移除组件":"调整组件顺序");
            if(remove)v.erase(v.begin()+i);else std::swap(b,v[i+(up?-1:1)]);
            if(jointObject==owner){jointSlot=-1;jointDrag=0;}
            logicVisible=false;ui::PopID();break;
        }
        auto field=[&](const char* key,const char* label,float lo,float hi,float step=.1f,double fallback=0){
            float val=float(b.value(key,fallback));
            ui::SetNextItemWidth(-92*scale);
            if(ui::DragFloat(label,&val,step,lo,hi,"%.3g",ImGuiSliderFlags_AlwaysClamp)&&std::isfinite(val)){
                mark();b.params[key]=std::clamp(val,lo,hi);
                // .01f is slightly below the serialized double lower bound.
                if(b.kind==ComponentKind::Vehicle){
                    if(lo==.01f&&b.params[key]<.01)b.params[key]=.01;
                    if(std::string_view(key)=="travel")b.params[key]=std::min(b.params[key],b.value("rest",.53));
                    if(std::string_view(key)=="rest")b.params[key]=std::max(b.params[key],b.value("travel",.36));
                }
            }
        };
        auto combo=[&](const char* key,const char* label,const char* names){
            int val=int(b.value(key));ui::SetNextItemWidth(-92*scale);
            if(ui::Combo(label,&val,names)){s.mark("切换组件模式");b.params[key]=val;}
        };
        auto editText=[&](const char* label){
            auto str=b.channel;
            ui::SetNextItemWidth(-92*scale);
            if(ui::InputText(label,&str)&&str.size()<=255){mark();b.channel=str;}
        };
        auto toggle=[&](const char* key,const char* label,bool fallback=false){
            bool flag=b.value(key,fallback)!=0;
            if(ui::Checkbox(label,&flag)){s.mark("调整物理选项");b.params[key]=flag?1:0;}
            return flag;
        };
        auto triple=[&](const char* title,const char* x,const char* y,const char* z,float lo,float hi,float step){
            float pos[]{float(b.value(x)),float(b.value(y)),float(b.value(z))};
            ui::SetNextItemWidth(-92*scale);
            if(ui::DragScalarN(title,ImGuiDataType_Float,pos,is3D?3:2,step,&lo,&hi,"%.3f",ImGuiSliderFlags_AlwaysClamp)&&
                std::isfinite(pos[0])&&std::isfinite(pos[1])&&std::isfinite(pos[2])){
                mark();b.params[x]=pos[0];b.params[y]=pos[1];if(is3D)b.params[z]=pos[2];
            }
        };
        switch(b.kind){
        case ComponentKind::Joint:{
            const int oldKind=int(b.value("kind"));
            combo("kind","约束","铰链\0定长连杆\0球窝\0固定\0弹簧\0绳索\0");
            const int jointKind=int(b.value("kind"));
            if(jointKind!=oldKind&&jointKind>=4){
                b.params["stiffness"]=jointKind==4?60:0;
                b.params["damping"]=6;
            }
            const int dest=int(b.value("target"));
            const auto* label=dest?(is3D?(p.space.find(dest)?p.space.find(dest)->name.c_str():nullptr):
                (p.find(dest)?p.find(dest)->name.c_str():nullptr)):"世界";
            ui::SetNextItemWidth(-92*scale);
            if(ui::BeginCombo("连接到",label?label:"目标缺失")){
                auto select=[&](int id,const char* title){
                    ui::PushID(id);
                    if(ui::Selectable(title,id==dest)){
                        s.mark("更改关节目标");b.params["target"]=id;
                        b.params["bx"]=id?0:(is3D?p.space.find(owner)->pos.x:p.find(owner)->x);
                        b.params["by"]=id?0:(is3D?p.space.find(owner)->pos.y:p.find(owner)->y);
                        b.params["bz"]=id||!is3D?0:p.space.find(owner)->pos.z;
                    }
                    ui::PopID();
                };
                select(0,"世界");
                auto listBodies=[&](const auto& items){
                    for(auto& item:items)if(item.id!=owner&&std::any_of(item.behaviors.begin(),item.behaviors.end(),
                        [](auto& c){return c.kind==ComponentKind::Body&&c.enabled&&c.value("mode")!=2;}))
                        select(item.id,item.name.c_str());
                };
                if(is3D)listBodies(p.space.objects);else listBodies(p.entities);
                ui::EndCombo();
            }
            auto body=findKind(ComponentKind::Body);
            if(body==v.end()||!body->enabled||body->value("mode")!=1)
                ui::TextColored({1,.76f,.38f,1},"此关节需要动态物理体");
            else if(!body->value("rotate"))ui::TextDisabled("启用物理体旋转后可绕锚点转动");
            triple("局部锚点","ax","ay","az",-1e6f,1e6f,is3D?.02f:1.f);
            triple(dest?"目标局部":"世界锚点","bx","by","bz",-1e6f,1e6f,is3D?.02f:1.f);
            if(is3D&&ui::Button("在场景中编辑锚点"))editConstraint(owner,i);
            if(b.value("kind")==0){
                if(is3D)combo("axis","世界转轴","X\0Y\0Z\0");
                if(toggle("limit","角度限制")){
                    field("min","下限 °",-360,float(b.value("max",90)),.5f);
                    field("max","上限 °",float(b.value("min",-90)),360,.5f);
                }
                field("motor","转速 °/s",-10000,10000,1);field("torque","最大力矩",0,1e6f,1);
                ui::SetItemTooltip("力矩为 0 时关闭马达");
            }else if(jointKind==1||jointKind>=4){
                field("length",jointKind==4?"原长":jointKind==5?"绳长":"长度",0,100000,.02f);
                ui::SetItemTooltip("0 表示采用初始间距");
                if(jointKind>=4){
                    field("stiffness","刚度",0,1000000,1);
                    if(jointKind==5)ui::SetItemTooltip("仅在拉紧后受力。刚度为 0 时不可伸长");
                    field("damping","阻尼",0,1000000,.1f);
                }
                if(jointKind==5){
                    toggle("wrap","自动绕障");
                    if(toggle("winch","启用绞盘")){
                        ui::SameLine();toggle("attached","初始挂钩",true);
                        int direction=int(b.value("auto"))+1;
                        ui::SetNextItemWidth(-92*scale);
                        if(ui::Combo("启动时",&direction,"放线\0停止\0收线\0")){
                            s.mark("调整绞盘方向");b.params["auto"]=direction-1;
                        }
                        field("minLength","最短绳长",.02f,float(b.value("maxLength",100)),.05f,.1);
                        field("maxLength","最长绳长",float(b.value("minLength",.1)),100000,.1f,100);
                        editText("仪表前缀");
                        field("reel","线速 m/s",0,100,.05f,2);
                        field("pull","限力 N",0,1000000,100);
                        ui::SetItemTooltip("0 表示不限制拉力。逻辑图中使用「控制绞盘」。");
                    }
                }
                if(is3D)field("rod",jointKind==1?"连杆直径":"线径",0,5,.01f);
            }
            if(dest)toggle("collide","允许连接的物体互相碰撞");
            break;
        }
        case ComponentKind::Body:
            if(adventure&&target->role!=R::Decor)
                ui::TextDisabled("%s",target->role==R::Crate?"动态刚体箱":"静态碰撞体");
            else combo("mode","类别",adventure?"静态\0动态\0":"静态\0动态\0触发器\0");
            if(std::any_of(v.begin(),v.end(),[](auto& child){return child.enabled&&child.kind==ComponentKind::Collider;}))
                ui::TextDisabled("使用已启用的子碰撞体");
            else combo("shape","形状",is3D?"盒体\0球体\0":"矩形\0圆形\0");
            if(!adventure)editText("接触标签");
            if(b.value("mode")==1){
                field("mass","质量",.01f,100000);field("gravity","Y 加速度",-10000,10000);
                field("vx","初速度 X",-10000,10000);field("vy","初速度 Y",-10000,10000);
                if(is3D)field("vz","初速度 Z",-10000,10000);
                toggle("ccd",adventure?"高速自适应子步":"连续碰撞检测",b.value("shape")==1);
                if(toggle("rotate","允许刚体旋转")){
                    if(is3D){
                        field("wx","角速 X °/s",-1e5f,1e5f,1);field("wy","角速 Y °/s",-1e5f,1e5f,1);
                    }
                    field("wz","角速 Z °/s",-1e5f,1e5f,1);field("angularDrag","角阻尼",0,100,.01f);
                }
            }
            if(b.value("mode")!=2){field("bounce","弹性",0,1,.01f);field("friction","摩擦",0,1,.01f);}
            if(is3D&&b.value("mode")==2&&b.value("shape")==0&&toggle("water","水体区域")){
                field("waterDrag","水阻系数",0,10,.05f,1.5);
                field("buoyancy","浮力倍率",0,2,.01f,.45);
                ui::SetItemTooltip("设置为 1 时，完全浸没的动态体抵消自身重力。");
            }
            if(is3D&&!adventure&&b.value("mode")!=2){
                combo("surface","行车路面","普通\0泥地\0浅水\0岩面\0冰面\0");
                ui::SetItemTooltip("仅对启用轮胎碰撞的车辆生效。浅水设置在河床上。");
                field("gripScale","抓地倍率",0,4,.01f,1);
                field("drag","附加阻力",0,30,.05f);
                ui::SetItemTooltip("车轮接地时的额外减速度，单位 m/s²");
            }
            break;
        case ComponentKind::Collider:{
            combo("shape","形状",is3D?"盒体\0球体\0凸包\0":"矩形\0圆形\0凸包\0");
            auto sizeToObject=[&](){
                b.params["sx"]=is3D?p.space.find(owner)->size.x:p.find(owner)->w;
                b.params["sy"]=is3D?p.space.find(owner)->size.y:p.find(owner)->h;
                b.params["sz"]=is3D?p.space.find(owner)->size.z:1.f;
            };
            triple("局部中心","x","y","z",-1e6f,1e6f,is3D?.01f:1.f);
            triple("尺寸","sx","sy","sz",.001f,1e6f,is3D?.01f:1.f);
            if(is3D)triple("旋转 °","rx","ry","rz",-360,360,.5f);
            else field("rz","旋转 °",-360,360,.5f);
            if(ui::SmallButton("匹配对象大小")){s.mark("匹配碰撞体大小");sizeToObject();}
            if(is3D){ui::SameLine();ui::Checkbox("显示线框",&showColliders);}
            if(b.value("shape")==1)ui::TextDisabled("直径取最小尺寸");
            if(b.value("shape")==2)drawHullProperties(s,b,is3D,scale,mark);
            auto body=findKind(ComponentKind::Body);
            if(body==v.end()||!body->enabled)ui::TextColored({1,.76f,.38f,1},"请添加并启用物理体");
            break;
        }
        case ComponentKind::Vehicle:{
            if(!is3D)break;
            auto body=findKind(ComponentKind::Body);
            if(body==v.end())ui::TextDisabled("请先添加物理体");
            else{
                if(!body->enabled||body->value("mode")!=1||!body->value("rotate"))
                    ui::TextColored({1,.76f,.38f,1},"车辆需要可旋转的动态物理体");
                if(ui::Button("标准底盘")){
                    s.mark("应用标准底盘");
                    auto& car=*p.space.find(owner);
                    car.size={2,.7f,3.6f};car.pos.y=.80f;chassisBody(*body);
                }
                ui::SetItemTooltip("车身尺寸 2 × 0.7 × 3.6 m，中心高度 0.8 m，质量 1200 kg");
            }
            toggle("follow","跟随相机",true);ui::SameLine();
            toggle("shell","生成车身",true);
            toggle("towCamera","拖挂时拉远相机");
            editText("仪表前缀");
            ui::SeparatorText("传动与损伤");
            if(toggle("drivetrain","自动变速箱")){
                combo("layout","驱动方式","四轮驱动\0前轮驱动\0后轮驱动\0");
                field("engineTorque","扭矩 N·m",0,5000,2,420);
                field("finalDrive","主减速比",.1f,20,.02f,4.1);
                field("lowRatio","低速倍率",1,10,.02f,2.6);
                toggle("low","低速挡起步");ui::SameLine();toggle("diffLock","差速锁起步");
                toggle("shiftKeys","键盘控制    L 差速锁    B 高低挡",true);
                if(toggle("damage","机械损伤"))field("fragility","损伤倍率",0,10,.01f,1);
            }
            ui::SeparatorText("车轮与悬挂");
            if(!b.value("drivetrain")){
                toggle("fullWheel","轮胎碰撞与路面摩擦");
                ui::SetItemTooltip("按胎宽与半径检测接地和侧撞。关闭后恢复旧版射线悬挂。");
            }
            field("track","轮距",.1f,20,.01f);field("wheelbase","轴距",.1f,20,.01f);
            field("radius","轮半径",.05f,5,.01f);field("wheelWidth","轮胎宽度",.01f,5,.01f);
            field("rest","自由长度",std::clamp(float(b.value("travel",.36)),.05f,5.f),5,.01f);
            field("travel","压缩行程",.01f,std::clamp(float(b.value("rest",.53)),.01f,5.f),.01f);
            field("spring","弹簧刚度",0,1e6f,100);field("damping","阻尼",0,1e5f,10);
            field("grip","抓地力",0,4,.01f);
            ui::SeparatorText("转向与驱动");
            field("steer","转角 °",0,65,.5f);if(!b.value("drivetrain"))field("accel","加速度",0,100);
            field("brake","制动",0,100);field("speed","前进速度",0,100);field("reverse","倒车速度",0,100);
            break;
        }
        case ComponentKind::Drive:{
            auto it=findKind(ComponentKind::Body);
            if(it==v.end()||it->value("mode")!=1||!it->enabled)ui::TextColored({1,.76f,.38f,1},"启用动态物理体后可以移动");
            field("speed","移动速度",0,10000);field("accel","加速度",0,100000);
            field("jump","跳跃速度",0,10000);break;
        }
        case ComponentKind::Spin:
            if(is3D)combo("axis","旋转轴","X\0Y\0Z\0");
            field("speed","度 / 秒",-3600,3600,1);break;
        case ComponentKind::Label:{
            editText("文字");
            ui::TextDisabled("{score}  得分    {time}  秒    {变量名}");
            field("x","横坐标",-10000,10000,1);field("y","纵坐标",-10000,10000,1);
            field("w","宽度",10,8192,1);field("h","高度",10,2048,1);field("size","字号",6,150,1);
            combo("align","对齐","左\0居中\0右\0");combo("panel","底板","隐藏\0显示\0");
            unsigned col=unsigned(b.value("color",0xffffff));
            float rgb[]{float(col>>16)/255,float((col>>8)&255)/255,float(col&255)/255};
            ui::SetNextItemWidth(-92*scale);
            if(ui::ColorEdit3("颜色",rgb,ImGuiColorEditFlags_NoInputs)){
                mark();b.params["color"]=int(rgb[0]*255+.5f)*65536+int(rgb[1]*255+.5f)*256+int(rgb[2]*255+.5f);
            }
            break;
        }
        case ComponentKind::Logic:
            if(ui::Button("编辑逻辑图")){openLogic(is3D,owner,i);componentOpen=false;}
            ui::SameLine();ui::TextDisabled("%d 主节点  ·  %d 子图",int(b.logic.nodes.size()),int(b.functions.size()));break;
        case ComponentKind::Script:
            ui::SetNextItemWidth(-80*scale);
            if(ui::BeginCombo("##source",b.script.c_str())){
                for(auto& a:p.assets)if(a.kind==Kind::Lua&&ui::Selectable(a.name.c_str(),a.name==b.script)){
                    s.mark("选择脚本");b.script=a.name;
                }
                ui::EndCombo();
            }
            ui::SameLine();
            if(ui::Button("编辑"))for(int k=0;k<int(p.assets.size());++k)if(p.assets[k].name==b.script){
                componentOpen=false;openScript(k);break;
            }
            behaviorParameters(s,b,mark);break;
        default:break;
        }
        ui::Spacing();ui::PopID();
    }
    if(const auto* spec=describeComponent(ComponentKind(add))){
        const auto kind=spec->kind;
        auto next=v;
        std::string error;
        std::string_view scriptName;
        if(kind==ComponentKind::Script&&haveLua)scriptName=lua->name;
        if(!is3D&&(spec->needsBody||kind==ComponentKind::Body)&&
           (screenSpace(*p.find(owner))||p.find(owner)->rigid!=Rigid::Off))
            s.say(L"请选择场景实体并关闭原有刚体",true);
        else if(adventure&&kind!=ComponentKind::Body)s.say(L"冒险场景可添加物理体",true);
        else if(!attachComponent(next,kind,dimension,error,scriptName))s.say(wide(error),true);
        else{
            s.mark(std::string("添加")+spec->label);
            if(adventure){
                auto& params=next.back().params;
                params["gravity"]=-p.space.gravity;
                params["mode"]=target->role==R::Crate?1:0;
                params["shape"]=target->shape==M::Sphere?1:0;
                params["mass"]=target->mass;
                params["friction"]=std::min(1.f,target->friction);
                params["bounce"]=target->restitution;
            }else if(is3D)p.space.scripted=true;
            v.swap(next);
            if(kind==ComponentKind::Joint){
                auto& params=v.back().params;
                params["bx"]=is3D?p.space.find(owner)->pos.x:p.find(owner)->x;
                params["by"]=is3D?p.space.find(owner)->pos.y:p.find(owner)->y;
                params["bz"]=is3D?p.space.find(owner)->pos.z:0;
            }
            if(kind==ComponentKind::Collider){
                auto& params=v.back().params;
                params["sx"]=is3D?p.space.find(owner)->size.x:p.find(owner)->w;
                params["sy"]=is3D?p.space.find(owner)->size.y:p.find(owner)->h;
                params["sz"]=is3D?p.space.find(owner)->size.z:1.f;
            }
            ui::GetStateStorage()->SetInt(focusKey,int(v.size())-1);stale=true;
        }
    }
    ui::EndChild();ui::EndGroup();ui::PopID();ui::PopID();ui::End();
}

void App::spaceInspector(){
    auto& p=s.project;auto& m=p.space;
    if(s.running){
        auto& w=s.game.world();
        auto* scene=p.scene(w.sceneId);
        if(!scene)return;
        ui::TextColored({.44f,.93f,.78f,1},"运行中    ·    %s",scene->sceneName.c_str());
        if(w.space.scripted){
            int pendingScript=-1;
            ui::TextDisabled("自由场景    ·    %.2f s",w.totalTime);
            for(const auto& obj:w.space.objects)if(!obj.behaviors.empty()){
                ui::PushID(obj.id);
                if(ui::CollapsingHeader(obj.name.c_str(),obj.id==object3D?ImGuiTreeNodeFlags_DefaultOpen:0)){
                    ui::Text("位置   %.2f  %.2f  %.2f",obj.pos.x,obj.pos.y,obj.pos.z);
                    ui::Text("旋转   %.2f  %.2f  %.2f",obj.rotation.x,obj.rotation.y,obj.rotation.z);
                    drawLiveComponents(*this,obj.id,pendingScript);
                }
                ui::PopID();
            }
            // Switching scripts can save and reload the currently running world.
            if(pendingScript>=0)openScript(pendingScript);
            return;
        }
        ui::SeparatorText("运行实例");
        ui::Text("得分    %d / %d      用时    %.2f s",w.score,scene->goal,w.totalTime);
        ui::Text("逻辑事件    %u       粒子    %zu",w.graph.sequence,w.space.sparks.size());
        if(w.space.adventure){
            auto& f=w.expedition;
            ui::Text("生命    %d      守卫    %d / %d",w.lives,f.kills,f.enemies);
            ui::Text("活动箱体   %d    A* 规划   %d 次",f.rigids,f.paths);
            ui::TextColored({.61f,.86f,1,1},"GPU 蒙皮 %u    贴图 %u    灯 %u",c.skinnedInstances(),c.texturedDraws(),c.activeLights());
            ui::Checkbox("显示 AI 路径",&debugPhysics);
            for(auto& a:f.actors){
                auto* obj=w.space.find(a.id);
                if(!obj)continue;
                ui::TextDisabled("#%d   %s   %d HP   %s",a.id,obj->name.c_str(),a.hp,motions9[int(obj->motion)]);
                if(obj->blend<1)ui::ProgressBar(obj->blend,{-1,4*scale},"");
                if(a.branch>=0&&a.hp>0)ui::TextColored({.48f,.79f,.7f,1},"      %02d  %s     %s",a.branch+1,tasks9[int(a.task)],a.sees?"已发现":a.lost?"搜索中":"");
            }
        }
        if(ui::Button("追踪逻辑图"))revealPanel(GraphView);
        for(auto& o:w.space.objects)if(o.role==R::Player){
            ui::SeparatorText("玩家控制器");
            if(w.space.coordinates.enabled){
                auto pos=w.space.absolute(o.pos);
                ui::TextColored({.44f,.89f,.79f,1},"64 位世界   /   已重定位 %u 次",w.space.shifts);
                ui::Text("X    %.6f m",pos.x);ui::Text("Y    %.6f m",pos.y);ui::Text("Z    %.6f m",pos.z);
            }
            ui::Text("位置   %6.2f  %6.2f  %6.2f",o.pos.x,o.pos.y,o.pos.z);
            ui::Text("速度   %6.2f  %6.2f  %6.2f",w.velocity.x,w.velocity.y,w.velocity.z);
            if(w.space.adventure)ui::TextUnformatted(w.ground?"状态    接地":"状态    腾空");
            else ui::Text("落脚平台    #%d",w.ground);
            ui::Text("星门    %s",w.space.unlocked?"已激活":"锁定");
        }
        return;
    }
    ui::PushID(p.sceneId);ui::PushID(object3D);
    auto* state=ui::GetStateStorage();
    auto mark=[&](){
        auto key=ui::GetID("##edit");
        const auto id=ui::GetItemID();
        if(!ui::IsItemActive()||ui::IsItemActivated()||state->GetInt(key)!=int(id))s.mark();
        state->SetInt(key,ui::IsItemActive()?int(id):0);
    };
    auto line=[&](const char* label){
        ui::AlignTextToFramePadding();ui::TextUnformatted(label);
        ui::SameLine(std::max(81*scale,ui::GetCursorStartPos().x+ui::CalcTextSize(label).x+7*scale));
        ui::SetNextItemWidth(-1);
    };
    auto number=[&](const char* label,float& field,float speed,float lo,float hi){
        ui::PushID(label);line(label);float value=field;
        if(ui::DragFloat("##val",&value,speed,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp)){mark();field=value;}
        ui::PopID();
    };
    auto integer=[&](const char* label,int& field,int lo,int hi){
        ui::PushID(label);line(label);int value=field;
        if(ui::DragInt("##int",&value,1,lo,hi,"%d",ImGuiSliderFlags_AlwaysClamp)){mark();field=value;}
        ui::PopID();
    };
    auto vec=[&](const char* label,V3& field,float speed=.05f,float lo=-10000,float hi=10000){
        ui::PushID(label);line(label);float val[]{field.x,field.y,field.z};
        if(ui::DragFloat3("##axis",val,speed,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp)){mark();field={val[0],val[1],val[2]};}
        ui::SetItemTooltip("X  /  Y  /  Z        Ctrl + 单击输入");ui::PopID();
    };
    auto toggle=[&](const char* label,bool& field){
        bool v=field;if(ui::Checkbox(label,&v)){s.mark();field=v;}
    };
    auto name=[&](std::string& ref){
        auto temp=ref;ui::SetNextItemWidth(-1);
        if(ui::InputText("##name",&temp)&&!temp.empty()){mark();ref=temp;}
    };
    auto editPoint=[&](WorldPoint& wp){
        const char* axes[]{"世界 X","世界 Y","世界 Z"};
        double* values[]{&wp.x,&wp.y,&wp.z};bool changed=false;
        for(int i=0;i<3;++i){
            double n=*values[i];
            ui::PushID(axes[i]);line(axes[i]);
            if(ui::InputDouble("##absolute",&n,0,0,"%.6f",ImGuiInputTextFlags_EnterReturnsTrue)&&std::isfinite(n)){
                *values[i]=n;changed=true;
            }
            ui::SetItemTooltip("双精度坐标，单位米。回车应用。");
            ui::PopID();
        }
        return changed;
    };
    auto section=[](const char* label,bool expand=true){
        ui::Spacing();
        ui::PushStyleColor(ImGuiCol_Header,IM_COL32(37,46,59,255));
        bool opened=ui::CollapsingHeader(label,expand?ImGuiTreeNodeFlags_DefaultOpen:0);
        ui::PopStyleColor();
        return opened;
    };
    auto texture=[&](const char* title,std::string& key){
        auto replaceMap=[&](){s.mark();if(auto* o=m.find(object3D))o->liveSurface=0;};
        ui::PushID(title);line(title);
        if(ui::BeginCombo("##texture",key.empty()?"默认":key.c_str())){
            if(ui::Selectable("默认",key.empty())){replaceMap();key.clear();}
            for(auto& a:p.assets)if(a.kind==Kind::Image&&ui::Selectable(a.name.c_str(),a.name==key)){
                replaceMap();key=a.name;
            }
            ui::EndCombo();
        }
        ui::PopID();
    };
    if(auto* o=m.find(object3D)){
        ui::TextColored({.41f,.75f,1,1},"%s   #%d",m.scripted?meshes[int(o->shape)]:roles[int(o->role)],o->id);
        name(o->name);
        if(m.frontier.enabled&&o->role==R::Decor){
            toggle("随分区加载",o->streamed);
            ui::SetItemTooltip("仅加载附近分区的装饰和独占贴图。大型地标建议常驻。");
        }
        if(section("变换")){
            vec("位置",o->pos,.05f,-1000000.f,1000000.f);vec("旋转",o->rotation,1);vec("尺寸",o->size,.02f,.01f,1000);
            if(m.coordinates.enabled&&ui::TreeNode("世界坐标")){
                auto point=m.absolute(o->pos);
                if(editPoint(point)){
                    auto local=m.local(point);
                    if(std::max({std::abs(local.x),std::abs(local.y),std::abs(local.z)})<=1000000.f){
                        s.mark();o->pos=local;
                    }else s.say(L"超出本区可编辑范围，请在环境中调整世界锚点",true);
                }
                ui::TreePop();
            }
            if(ui::Button("聚焦对象"))spaceOp(Op::Center);
            if(m.terrain.valid()){
                ui::SameLine();if(ui::Button("贴地")){s.mark();o->pos.y=m.terrain.height(o->pos.x,o->pos.z)+.5f*o->size.y+.01f;}
            }
            ui::SameLine();if(ui::Button("重置旋转")){s.mark();o->rotation={};}
        }
        if((!m.adventure||(!o->streamed&&(o->role==R::Decor||o->role==R::Crate||
            o->role==R::Wall||o->role==R::Platform)))&&section("组件"))componentEntry(true,o->id);
        if(m.adventure&&o->role==R::Enemy&&section("行为树")){
            ui::SetItemTooltip("按优先级执行首个满足条件的分支");
            auto& tree=o->brain;
            if(ui::Button("巡逻哨兵")){s.mark();tree=sentryTree();}
            ui::SameLine();if(ui::Button("侧翼斥候")){s.mark();tree=sentryTree();tree[1].task=Task3D::Flank;}
            ui::SameLine();if(ui::Button("清空分支")){s.mark();tree.clear();}
            ui::SetItemTooltip("清空行为树后，敌人按距离追击");
            if(!tree.empty()){
                number("视野角度",o->vision,1,1,360);number("记忆 s",o->memory,.1f,0,120);number("巡逻半径",o->patrol,.1f,0,256);
                int remove=-1,swap=-1;
                for(int i=0;i<int(tree.size());++i){
                    ui::PushID(i);auto& b=tree[i];int test=int(b.when),action=int(b.task);
                    float sw=std::max(50.f,(ui::GetContentRegionAvail().x-98*scale)*.5f);
                    ui::TextColored({.48f,.8f,.76f,1},"%02d",i+1);ui::SameLine();ui::SetNextItemWidth(sw);
                    if(ui::Combo("##if",&test,conditions9,8)){s.mark();b.when=Condition3D(test);}
                    ui::SameLine(0,4*scale);ui::SetNextItemWidth(sw);
                    if(ui::Combo("##do",&action,tasks9,8)){s.mark();b.task=Task3D(action);}
                    ui::SameLine(0,4*scale);if(ui::SmallButton("^")&&i)swap=i;
                    ui::SetItemTooltip("提高优先级");ui::SameLine(0,3*scale);
                    if(ui::SmallButton("x"))remove=i;
                    ui::SetItemTooltip("移除分支");ui::PopID();
                }
                if(remove>=0){s.mark();tree.erase(tree.begin()+remove);}
                else if(swap>0){s.mark();std::swap(tree[swap],tree[swap-1]);}
            }else ui::TextDisabled("当前行为  按距离追击");
            if(tree.size()<16&&ui::Button("+ 添加条件与任务",{-1,0})){s.mark();tree.push_back({});}
        }
        if(section("网格与材质")){
            line("形状");
            if(ui::BeginCombo("##mesh",o->mesh.empty()?meshes[int(o->shape)]:o->mesh.c_str())){
                for(int i=0;i<8;++i)if(i!=int(M::Model)&&ui::Selectable(meshes[i],o->shape==M(i))){
                    s.mark();o->shape=M(i);o->mesh.clear();o->clip.clear();
                }
                for(auto& a:p.assets)if(a.kind==Kind::Mesh&&ui::Selectable(a.name.c_str(),o->mesh==a.name)){
                    s.mark();o->shape=M::Model;o->mesh=a.name;o->clip.clear();
                    if(gltfName(a.name))o->color=0xffffff;
                }
                ui::EndCombo();
            }
            line("基色");
            auto col=ui::ColorConvertU32ToFloat4(tint(o->color));float rgb[]{col.x,col.y,col.z};
            if(ui::ColorEdit3("##tint",rgb,ImGuiColorEditFlags_DisplayHex)){
                mark();o->color=(unsigned(rgb[0]*255+.5f)<<16)|(unsigned(rgb[1]*255+.5f)<<8)|unsigned(rgb[2]*255+.5f);
            }
            if(gltfName(o->mesh))toggle("使用 glTF 原始材质参数",o->authoredMaterial);
            ui::BeginDisabled(gltfName(o->mesh)&&o->authoredMaterial);
            number("金属度",o->metallic,.01f,0,1);number("粗糙度",o->roughness,.01f,0,1);
            ui::EndDisabled();number("自发光",o->glow,.01f,0,4);
        }
        if(o->liveSurface&&o->liveSurface<=m.surfaces.size()){
            ui::TextColored({.28f,.88f,.83f,1},"实时着色  /  %s",m.surfaces[o->liveSurface-1].name.c_str());
            if(ui::Button("编辑材质图")){revealPanel(Materials);library.expandSurface=true;}
            ui::SameLine();if(ui::Button("解除绑定")){s.mark();o->liveSurface=0;}
        }
        if(o->role==R::Wall){toggle("显示墙体",o->lightMarker);ui::SetItemTooltip("隐藏墙体后仍会发生碰撞");}
        if(o->role==R::Light&&section("动态光源")){
            ui::TextDisabled("%s",o->cone>0?"聚光灯":"点光源");
            ui::SetItemTooltip("半角大于 0 时为聚光灯。旋转 X 调俯仰，Y 调偏航");
            toggle("显示灯具模型",o->lightMarker);
            number("强度",o->intensity,.1f,0,500);number("半径 m",o->radius,.1f,.1f,250);
            number("半角 °",o->cone,.2f,0,89);number("脉动 Hz",o->pulse,.05f,0,20);
        }
        if((m.adventure||m.scripted)&&o->role!=R::Light&&ui::CollapsingHeader("PBR 贴图")){
            texture("基色",o->albedoMap);texture("法线",o->normalMap);texture("金属度与粗糙度",o->metalRoughMap);
            ui::SetItemTooltip("B 通道为金属度，G 通道为粗糙度");
            texture("环境遮蔽",o->aoMap);texture("自发光",o->emissiveMap);number("平铺",o->uvScale,.05f,.01f,256);
        }
#include "detail_panel.inl"
        if(gltfName(o->mesh)&&section("骨骼与动作")){
            static unsigned revision=~0u;static std::string loadedKey;
            static GltfModel model;static std::string error;
            static bool freeze=false;static float time=0;
            if(revision!=s.assetRevision||loadedKey!=o->mesh){
                model={};revision=s.assetRevision;loadedKey=o->mesh;time=0;freeze=false;
                if(auto* asset=p.asset(o->mesh))parseGltf(asset->data,model,error);
            }
            ui::TextDisabled("%u 三角形    %u 关节    %zu 动作",model.triangles,model.joints,model.clips.size());
            if(!model.clips.empty()){
                line("预览");
                if(ui::BeginCombo("##clip",o->clip.empty()?"首个片段":o->clip.c_str())){
                    for(auto& action:model.clips)if(ui::Selectable(action.name.c_str(),o->clip==action.name)){
                        s.mark();o->clip=action.name;freeze=false;time=0;
                    }
                    ui::EndCombo();
                }
                number("播放倍速",o->animationSpeed,.01f,0,4);
                auto duration=model.clips.front().duration;
                for(auto& action:model.clips)if(o->clip==action.name)duration=action.duration;
                if(ui::Button(freeze?"播放":"暂停")){freeze=!freeze;time=std::fmod(artClock*o->animationSpeed,std::max(.001f,duration));}
                ui::SameLine();ui::SetNextItemWidth(-1);
                if(!freeze)time=std::fmod(artClock*o->animationSpeed,std::max(.001f,duration));
                if(ui::SliderFloat("##pose",&time,0,std::max(.001f,duration),"%.2f s"))freeze=true;
                previewPose8=freeze?time:-1;
                if(m.adventure&&(o->role==R::Player||o->role==R::Enemy)){
                    if(ui::TreeNodeEx("动画状态机",ImGuiTreeNodeFlags_DefaultOpen)){
                        ui::SetItemTooltip("根据受击、攻击与运动状态切换动作");
                        static int selected=1;
                        float sw=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x*3)*.25f;
                        for(int k=0;k<8;++k){
                            if(k%4)ui::SameLine();
                            bool lit=k==selected;
                            if(lit)ui::PushStyleColor(ImGuiCol_Button,IM_COL32(31,121,159,255));
                            if(ui::Button(motions9[k],{sw,0}))selected=k;
                            if(lit)ui::PopStyleColor();
                        }
                        auto& st=o->states[selected];
                        ui::PushID(selected);
                        line("动作");
                        if(ui::BeginCombo("##binding",st.name.empty()?defaultClips[selected]:st.name.c_str())){
                            if(ui::Selectable("自动匹配",st.name.empty())){s.mark();st.name.clear();}
                            for(auto& act:model.clips)if(ui::Selectable(act.name.c_str(),st.name==act.name)){
                                s.mark();st.name=act.name;
                            }
                            ui::EndCombo();
                        }
                        number("过渡 s",st.fade,.005f,0,3);number("状态倍速",st.rate,.02f,0,8);
                        if(ui::Button("设为预览动作")){
                            s.mark();o->clip=st.name.empty()?defaultClips[selected]:st.name;freeze=false;time=0;previewPose8=-1;
                        }
                        ui::PopID();ui::TreePop();
                    }
                }
            }
        }
        if(!m.scripted&&section("内置行为")){
            line("组件");int role=int(o->role);
            const bool ownsBody=m.adventure&&std::any_of(o->behaviors.begin(),o->behaviors.end(),
                [](const auto& part){return part.kind==ComponentKind::Body;});
            ui::BeginDisabled(ownsBody);
            if(ui::Combo("##role",&role,roles,m.adventure?14:8)){
                if(o->prefab.instance&&!prefab3d::allowed(R(role)))s.say(L"先解包此预制体，再改为玩家或剧情对象",true);
                else if(R(role)==R::Player&&hasPilot(m,o->id))s.say(L"请先禁用当前玩家",true);
                else{s.mark();o->role=R(role);
                    if(m.adventure&&o->role==R::Enemy&&o->brain.empty())o->brain=sentryTree();
                }
            }
            ui::EndDisabled();
            if(ownsBody)ui::SetItemTooltip("移除物理体组件后可切换内置行为");
            if(o->role==R::Mover){vec("位移",o->travel);number("周期 s",o->period,.05f,.1f,120);}
            if(m.adventure&&(o->role==R::Player||o->role==R::Enemy)){
                ui::TextDisabled("胶囊控制器   /   直径 X   高度 Y");
                integer("生命",o->health,1,100000);integer("攻击力",o->damage,0,10000);
                number("攻击范围",o->reach,.05f,.1f,20);
                if(o->role==R::Enemy){number("追击速度",o->pace,.1f,0,30);number("感知距离",o->awareness,.2f,0,150);}
                else number("移动速度",m.speed,.1f,.1f,50);
                number("质量 kg",o->mass,.2f,.05f,5000);
            }else if(m.adventure&&adventureBody(*o)){
                ui::TextDisabled("物理参数由物理体组件控制");
            }else if(m.adventure&&o->role==R::Crate){
                ui::TextDisabled("动态刚体    ReactPhysics3D");
                number("质量 kg",o->mass,.1f,.05f,5000);number("摩擦",o->friction,.01f,0,2);
                number("弹性",o->restitution,.01f,0,1);
            }else ui::TextDisabled("%s",o->role==R::Light?"实时灯光":o->role==R::Player?"球形控制器  /  X 尺寸为直径":o->role==R::Decor?"仅渲染":
                o->role==R::Pickup||o->role==R::Exit?"球形触发区":"定向盒碰撞体");
            if(ui::Button("编辑事件图"))revealPanel(GraphView);
        }
        ui::Spacing();
        if(ui::Button("复制"))spaceOp(Op::Duplicate);
        ui::SameLine();if(ui::Button("删除"))spaceOp(Op::Delete);
    }else{
        ui::TextColored({.41f,.75f,1,1},"场景设置    ·    %zu 个对象",m.objects.size());
        name(p.sceneName);
        if(!m.adventure){
            const bool attached=std::any_of(m.objects.begin(),m.objects.end(),[](auto& obj){return !obj.behaviors.empty();});
            const bool locked=m.scripted?m.terrain.valid():!attached;
            ui::BeginDisabled(locked);
            bool scripted=m.scripted;
            if(ui::Checkbox("自由组件模式",&scripted)){s.mark("切换场景规则");m.scripted=scripted;}
            ui::EndDisabled();
            if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::SetTooltip("%s",locked?(scripted?"内置平台玩法不支持地形":"先为对象添加组件"):
                    "开启时按组件顺序运行 Lua，关闭时恢复平台玩法并保留组件设置");
            if(m.scripted&&!m.terrain.valid()&&m.objects.empty()){
                if(ui::Button("创建可变形地形",{-1,0}))makeTestTerrain();
                ui::SetItemTooltip("64 × 64 m   ·   257 × 257 采样    可绘制泥地、河道与物理对象");
            }
            if(m.scripted&&m.objects.empty()){
                if(ui::Button("添加立方体",{-1,0}))spaceAdd(0);
                ui::SetItemTooltip("选中物体，打开组件库，拖入物理体或逻辑图");
            }
        }
        if(m.terrain.valid()&&ui::Button("编辑区域、路径与机位",{-1,0}))openSet=true;
        if(m.adventure&&section("渲染")){
            toggle("时域抗锯齿与超分辨率",m.temporal);
            ui::SetItemTooltip("开启后处理时，节能档会将多帧样本重建到更高分辨率，其他档位平滑边缘");
            toggle("近景景深",m.closeFocus);
            ui::SetItemTooltip("开启后处理和时域抗锯齿后对焦镜头目标，4 米外淡出");
            toggle("虚拟几何体",m.virtualGeometry);
            ui::SetItemTooltip("按需加载几何簇");
            toggle("虚拟纹理",m.virtualTextures);
            ui::SetItemTooltip("分页加载基色贴图");
            if(ui::TreeNode("渲染详情")){
                auto timing=c.gpuTiming();
                ui::TextDisabled("后端    %s",c.software()?"WARP":c.d3d12()?"D3D12":"D3D11");
                ui::TextDisabled("硬件光追    %s",c.dxrSupported()?"支持 DXR":"不支持 DXR");
                if(m.lighting.trace&&m.lighting.bounce&&m.lighting.enabled)
                    ui::TextDisabled("探针求交    %s",c.dxrActive()?"DXR DispatchRays":c.computeRays()?"DX12 Compute":"Shader BVH");
                if(timing.temporalViews)ui::TextDisabled("时域历史    %u 帧    %u px",timing.historyFrames,timing.reconstructedEdge);
                if(timing.ambientSamples)ui::TextDisabled("屏幕空间遮蔽    %u 次采样",timing.ambientSamples);
                if(timing.clusterResident||timing.virtualPages)
                    ui::TextDisabled("驻留    %u 簇    %u 纹理页",timing.clusterResident,timing.virtualPages);
                if(p.asset("boulder_01.glb"))ui::TextDisabled("扫描资源    Poly Haven / CC0");
                ui::TreePop();
            }
        }
        if(m.adventure&&!m.marks.empty()&&section("观察机位")){
            ui::SetItemTooltip("在导出的游戏中按 F7 切换至观察模式");
            const bool paired=ui::GetContentRegionAvail().x>230*scale;
            const float half=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x)*.5f;
            for(size_t i=0;i<std::min<size_t>(6,m.marks.size());++i){
                if(paired&&i%2)ui::SameLine();
                ui::PushID(int(i));
                if(ui::Button(m.marks[i].name.c_str(),{paired?half:-1.f,0}))recallView(int(i));
                ui::SetItemTooltip("切换到%s",m.marks[i].name.c_str());
                ui::PopID();
            }
        }
        if(m.terrain.endless&&section("大世界坐标",false)){
            auto& coord=m.coordinates;
            toggle("双精度坐标与浮动原点",coord.enabled);
            if(coord.enabled){
                WorldPoint wp=coord.anchor;
                if(editPoint(wp)){
                    Coordinates next=coord;next.anchor=wp;
                    if(next.valid()){s.mark();coord=next;}
                    else s.say(L"锚点需在正负一千亿米以内",true);
                }
                ui::PushID("threshold");line("阈值 m");int radius=coord.threshold;
                if(ui::SliderInt("##radius",&radius,128,4096,"%d",ImGuiSliderFlags_AlwaysClamp)){
                    mark();coord.threshold=std::clamp(((radius+64)/128)*128,128,4096);
                }
                ui::SetItemTooltip("沿 X、Z 自动重定位，位移按 128 m 对齐。");ui::PopID();
                auto target=m.absolute(orbit.target);
                ui::TextDisabled("视点 X  %.3f",target.x);ui::TextDisabled("视点 Z  %.3f",target.z);
                if(ui::SmallButton("复制视点坐标"))ui::SetClipboardText(std::format("{:.6f}, {:.6f}, {:.6f}",target.x,target.y,target.z).c_str());
                ui::SameLine();
                if(ui::SmallButton("锚点归零")){s.mark();coord.anchor={};}
            }
        }
        if(m.frontier.enabled&&section("大气与水体",false)){
            auto& env=m.weather;
            toggle("实时散射",env.enabled);
            if(env.enabled){
                ui::SameLine();if(ui::SmallButton("晴朗")){s.mark();env=Weather3D{true};}
                ui::SameLine();if(ui::SmallButton("风暴")){s.mark();env={true,6.3f,.94f,1.76f,3.4f,.35f,.31f};}
                number("浑浊度",env.turbidity,.04f,1,8);number("云量",env.cloudCover,.01f,0,1);
                number("雾密度",env.mist,.02f,.05f,3);number("风速",env.wind,.02f,0,4);
                if(m.frontier.enabled&&m.frontier.lake){
                    number("波高 m",env.waveHeight,.003f,0,.45f);number("清澈度",env.clarity,.01f,0,1);
                }else ui::TextDisabled("世界分区中开启零米水面");
            }
        }
#include "lighting_panel.inl"
        if(section("画面后处理",false)){
            auto& fx=m.post;toggle("启用后处理",fx.enabled);
            if(fx.enabled){
                ui::SameLine();if(ui::SmallButton("重置后处理")){s.mark();fx=PostFX{true};}
                number("泛光",fx.bloom,.01f,0,2);number("曝光 EV",fx.exposure,.01f,-2,2);
                number("对比度",fx.contrast,.005f,.5f,1.5f);number("饱和度",fx.saturation,.005f,0,2);
                number("暗角",fx.vignette,.005f,0,1);number("抗锯齿",fx.antialias,.005f,0,1);
            }
        }
        if(m.adventure&&m.terrain.valid()&&section("世界分区",false)){
            auto& cfg=m.frontier;auto& field=m.terrain;
            toggle("流式加载",cfg.enabled);
            if(!cfg.enabled){field.endless=false;m.coordinates.enabled=false;}
            if(!cfg.enabled&&m.theme==3)m.theme=0;
            if(cfg.enabled){
                ui::SameLine();toggle("零米水面",cfg.lake);
                toggle("多级地形分页",m.paging);
                if(!m.paging){field.endless=false;m.coordinates.enabled=false;}
                if(m.paging){
#include "wild_panel.inl"
                    if(!field.endless)m.coordinates.enabled=false;
                    integer("近景 m",m.pageRange,32,320);
                    if(editPages){
                        int levels[3]{};
                        for(auto& page:*editPages)++levels[page->level];
                        ui::TextDisabled("页数   近 %d   中 %d   远 %d",levels[0],levels[1],levels[2]);
                    }
                }
                integer("预读半径",cfg.radius,1,4);integer("植被密度",cfg.density,0,60);
                integer("随机种子",cfg.seed,0,999999);
                line("树冠");
                if(ui::BeginCombo("##canopy",cfg.canopy.empty()?"简模":cfg.canopy.c_str())){
                    if(ui::Selectable("简模",cfg.canopy.empty())){s.mark();cfg.canopy.clear();}
                    for(auto& asset:p.assets)if(asset.kind==Kind::Mesh&&ui::Selectable(asset.name.c_str(),asset.name==cfg.canopy)){
                        s.mark();cfg.canopy=asset.name;
                    }
                    ui::EndCombo();
                }
                int edge=int(std::ceil(field.span/64)),side=edge*2;
                int cx=field.endless?int(std::floor(orbit.target.x/32)):0;
                int cz=field.endless?int(std::floor(orbit.target.z/32)):0;
                int x=std::clamp(int(std::floor(orbit.target.x/32))-cx,-edge,edge-1);
                int z=std::clamp(int(std::floor(orbit.target.z/32))-cz,-edge,edge-1);
                ui::TextDisabled("%d x %d    /    32 m    /    [%d, %d]",side,side,x+cx,z+cz);
                float span=std::min(218.f*scale,ui::GetContentRegionAvail().x);
                if(span>=72){
                    auto pos=ui::GetCursorScreenPos();float pitch=span/side;
                    ui::InvisibleButton("##region_map",{span,span});
                    auto* d=ui::GetWindowDrawList();
                    for(int j=-edge;j<edge;++j)for(int i=-edge;i<edge;++i){
                        float u=pos.x+(i+edge)*pitch,v=pos.y+(edge-1-j)*pitch;
                        float height=field.height((i+cx)*32+16.f,(j+cz)*32+16.f);
                        bool active=std::max(std::abs(i-x),std::abs(j-z))<=cfg.radius;
                        auto tint=active?IM_COL32(23,117,149,255):cfg.lake&&height<0?IM_COL32(43,94,142,255):IM_COL32(38,60+int(std::clamp(height,0.f,30.f)),76,255);
                        d->AddRectFilled({u,v},{u+pitch-.75f,v+pitch-.75f},tint);
                    }
                    for(auto& item:m.objects){
                        if(!item.visible)continue;
                        unsigned tint=item.role==R::Player?IM_COL32(235,251,255,255):item.role==R::Pickup?IM_COL32(255,190,75,255):
                            item.role==R::Enemy?IM_COL32(252,92,88,255):item.role==R::Beacon?IM_COL32(85,234,192,255):0;
                        float dx=item.pos.x/32-cx,dz=item.pos.z/32-cz;
                        if(tint&&std::abs(dx)<edge&&std::abs(dz)<edge)
                            d->AddCircleFilled({pos.x+(edge+dx)*pitch,pos.y+(edge-dz)*pitch},2.8f*scale,tint);
                    }
                    d->AddRect({pos.x+(x+edge)*pitch,pos.y+(edge-1-z)*pitch},{pos.x+(x+edge+1)*pitch,pos.y+(edge-z)*pitch},IM_COL32(126,250,204,255));
                    if(field.endless?ui::IsItemClicked():ui::IsItemActive()){
                        auto mapCursor=ui::GetIO().MousePos;
                        float wx=std::clamp(((mapCursor.x-pos.x)/pitch-edge)*32,-field.span*.5f,field.span*.5f);
                        float wz=std::clamp((edge-(mapCursor.y-pos.y)/pitch)*32,-field.span*.5f,field.span*.5f);
                        wx+=cx*32;wz+=cz*32;
                        orbit.target={wx,field.height(wx,wz)+1,wz};orbit.pitch=32;orbit.distance=24;
                    }
                    ui::SetItemTooltip("点击定位视口。青色为预读区域，黄色为收集品。游戏中按住 M 查看地图");
                }
                bool daylight=m.theme==3;
                if(ui::Checkbox("昼夜循环",&daylight)){s.mark();m.theme=daylight?3:0;}
                ui::SetItemTooltip("游戏内 200 秒一天。读档后从原来的时间继续。");
            }
        }
        if(m.adventure&&section("场景脚本",false)){
            // A screen-space label outside the canvas hosts a script. The
            // first active host supplies the compact exploration readout.
            for(auto& entity:p.entities)if(entity.shape==Shape::Label&&entity.ui&&entity.x<0){
                ui::PushID(entity.id);
                ui::TextDisabled("#%d   %s",entity.id,entity.name.c_str());
                ui::SetNextItemWidth(-1);
                if(ui::BeginCombo("##lua",entity.script.empty()?"挂载脚本":entity.script.c_str())){
                    if(ui::Selectable("解除挂载",entity.script.empty())){s.mark();entity.script.clear();}
                    for(auto& a:p.assets)if(a.kind==Kind::Lua&&ui::Selectable(a.name.c_str(),a.name==entity.script)){
                        s.mark();entity.script=a.name;
                    }
                    ui::EndCombo();
                }
                toggle("运行",entity.visible);
                if(!entity.script.empty()){
                    ui::SameLine();
                    if(ui::Button("编辑脚本"))for(int i=0;i<int(p.assets.size());++i)
                        if(p.assets[i].name==entity.script){openScript(i);break;}
                }
                ui::PopID();
            }
            if(ui::Button("+ 新建持久脚本",{-1,0})&&s.canAddEntities()&&closeScript()){
                Entity host;host.id=1;
                while(p.find(host.id))++host.id;
                host.name="手记 "+std::to_string(host.id);host.shape=Shape::Label;host.ui=true;
                host.x=-350;host.y=-65;host.w=212;host.h=16;
                s.mark("添加手记对象");p.entities.push_back(host);
                int old=s.selection;s.selection=host.id;
                if(s.newScript())openScript(int(p.assets.size())-1);
                else p.entities.pop_back();
                s.selection=old;
            }
            ui::SetItemTooltip("fuya.state 保存脚本字段。首个启用脚本的 self.text 将显示在地图与手记栏。");
        }
        if((m.adventure||m.scripted)&&library.focusLandscape)ui::SetNextItemOpen(true,ImGuiCond_Always);
        if((m.adventure||m.scripted)&&section("地形",false)){
            if(library.focusLandscape){ui::SetScrollHereY(.12f);library.focusLandscape=false;}
            auto& t = m.terrain;
            if(!t.valid()){
                if(m.scripted){
                    if(ui::Button("创建可变形地形  ·  64 m",{-1,0}))makeTestTerrain();
                    ui::SetItemTooltip("257 × 257 采样    每格 0.25 m");
                }
                ui::TextDisabled("Y 向上   /   原点居中");
                number("边长 m",newSpan,1,16,2048);
                if(ui::RadioButton("65",newResolution==65))newResolution=65;
                for(int size:{129,257}){ui::SameLine();if(ui::RadioButton(std::to_string(size).c_str(),newResolution==size))newResolution=size;}
                if(ui::Button("创建平坦地形",{-1,0})){
                    s.mark();t.n=newResolution;t.span=newSpan;t.heights.assign(t.n*t.n,0);t.paint.assign(t.n*t.n,0);
                    m.fall=-124;sculpt=true;tool=0;
                }
            }else{
                ui::TextDisabled("%.0f x %.0f m     %d x %d     %.2f m",t.span,t.span,t.n,t.n,t.step());
                ui::Checkbox("启用笔刷",&sculpt);ui::SameLine();ui::Checkbox("对象随地面",&snapSurface);
                ui::SetItemTooltip("升降、整平和平滑时同步移动对象。水域保持当前水位");
                if(m.scripted&&!t.deformable){
                    if(ui::Button("转换为可变形地形",{-1,0}))makeTestTerrain();
                    ui::SetItemTooltip("保留高度和贴图，启用泥地、车辙与物理障碍");
                }
                const float size=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x*2)/3;
                const bool track=m.scripted&&t.deformable;
                if((!m.frontier.enabled&&floraBrush(brush))||(!track&&brush>=MudPaint)){
                    brush=0;sculpt=false;
                }
                auto brushButton=[&](int i){
                    bool selected=brush==i&&sculpt;
                    if(selected)ui::PushStyleColor(ImGuiCol_Button,IM_COL32(29,116,153,255));
                    bool picked=ui::Button(landscapeNames[i],{size,0});
                    if(selected)ui::PopStyleColor();
                    if(picked){brush=i;sculpt=true;sculptStroke=trackPrevious=false;tool=0;}
                };
                for(int i=0;i<(m.frontier.enabled?9:6);++i){
                    if(i%3)ui::SameLine();
                    brushButton(i);
                }
                if(track){
                    brushButton(MudPaint);ui::SameLine();brushButton(MudErase);ui::SameLine();brushButton(RiverCut);
                    ui::SetItemTooltip("开挖河床并自动填水。扩大半径重刷可拓宽河道");
                    ui::SeparatorText("物理对象");
                    for(int i=Slope;i<=Truck;++i){
                        if((i-Slope)%3)ui::SameLine();
                        brushButton(i);
                    }
                    ui::SetItemTooltip("带传动、悬挂与损伤的车辆，按 F6 在当前场景试车");
                    ui::SameLine();
                    if(ui::Button("结束",{size,0})){sculpt=sculptStroke=trackPrevious=false;}
                }
                ui::Spacing();
                auto setting=[&](const char* label,float& v,float speed,float lo,float hi){
                    ui::PushID(label);line(label);
                    ui::DragFloat("##brush",&v,speed,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp);
                    ui::PopID();
                };
                if(!obstacleBrush(brush))
                    setting("半径 m",brushSize,.1f,std::max(.25f,t.step()),
                            std::max(brush>=MudPaint?std::min(80.f,t.span):80.f,t.step()));
                if(brush<6){
                    setting("强度",brushRate,.05f,.2f,25);
                    if(brush==2)setting("目标高程",plane,.1f,-120,120);
                }else if(floraBrush(brush)){
                    line("群落");ui::Combo("##flora",&floraKind,"青松林\0丹枫林\0雾蓝杉\0萤石花\0");
                    line("密度");ui::SliderInt("##pressure",&floraPressure,1,16,"%d / 16",ImGuiSliderFlags_AlwaysClamp);
                    ui::TextDisabled("避开路面、水域与营地   /   还原为自动分布");
                    if(!t.foliage.empty()&&ui::Button("移除植被手绘层",{-1,0})){s.mark();t.foliage.clear();}
                }else if(brush==MudPaint||brush==MudErase){
                    setting("覆盖率",mudPressure,.01f,.01f,1);
                }else if(brush==RiverCut){
                    setting("水面高度",riverLevel,.02f,-108,118);
                    setting("河深 m",riverDepth,.01f,.05f,12);
                    ui::Checkbox("自动填水",&riverWater);
                    ui::SetItemTooltip("生成带浮力和水阻的水域对象，后续可单独编辑");
                }else if(obstacleBrush(brush)){
                    if(brush!=Truck)setting("对象比例",propSize,.01f,.25f,5);
                    setting("朝向 °",propYaw,1,-180,180);
                }
                if(obstacleBrush(brush))ui::TextDisabled("左键放置    Ctrl+Z 撤销    F6 试跑");
                else if(brush==RiverCut)ui::TextDisabled("Alt 取水位    Shift 只挖沟");
                else ui::TextDisabled("左键绘制    Shift 反向    Ctrl+Z 撤销");
                if(track&&ui::TreeNode("土壤与车辙")){
                    number("松软度",t.softness,.01f,0,4);
                    number("车辙深度 m",t.maxRut,.005f,.01f,1);
                    number("泥浆流速",t.flow,.01f,0,2);
                    ui::SetItemTooltip("控制泥浆沿坡流动和车辙回填。设为 0 可保留车辙");
                    ui::TreePop();
                }
                if(ui::Button("查看全景")){orbit.target={0,0,0};orbit.pitch=61;orbit.distance=t.span*.97f;orbit.yaw=0;}
                ui::SameLine();if(ui::Button("重置视角"))resetOrbit();
                texture("草地贴图",t.grass);texture("路面贴图",t.rock);
                if(ui::Button("移除地形")){s.mark();m.coordinates.enabled=false;m.frontier.enabled=false;if(m.theme==3)m.theme=0;t={};sculpt=sculptStroke=false;}
            }
        }
        if(section("关卡流程",false)){
            auto target=[&](const char* label,int& ref){
                ui::PushID(label);line(label);
                if(ui::BeginCombo("##scene",p.scene(ref)?p.scene(ref)->sceneName.c_str():"结算并停止")){
                    if(ui::Selectable("结算并停止",!ref)){s.mark();ref=0;}
                    for(auto* sc:s.orderedScenes())if(ui::Selectable(sc->sceneName.c_str(),ref==sc->sceneId)){s.mark();ref=sc->sceneId;}
                    ui::EndCombo();
                }
                ui::PopID();
            };
            if(m.adventure){
                toggle("击败所有敌人后才开启星门",m.clearEnemies);
                ui::Checkbox("显示导航预览",&navDebug);
            }
            if(!m.scripted){
                int goal=p.goal;line("目标分");
                if(ui::DragInt("##goal",&goal,.1f,0,99999,"%d",ImGuiSliderFlags_AlwaysClamp)){mark();p.goal=goal;}
                toggle("显示关卡 HUD",p.hud);
            }
            target("胜利",p.onWin);target("失败",p.onLose);
            if(ui::Button("编辑逻辑图"))revealPanel(GraphView);
            ui::SameLine();if(ui::Button("管理关卡"))revealPanel(Scenes);
        }
        if(section("透视相机",false)){
            auto& cam=m.camera;
            toggle("跟随玩家",cam.follow);vec(cam.follow?"跟随偏移":"目标点",cam.target);
            number("偏航",cam.yaw,.4f,-360,360);number("俯仰",cam.pitch,.3f,-89,89);
            number("距离",cam.distance,.1f,.5f,500);number("视野",cam.fov,.2f,15,110);
            if(ui::Button("相机对齐视图")){
                s.mark();cam=orbit;cam.distance=std::min(cam.distance,500.f);cam.follow=false;
            }
            ui::SetItemTooltip("将当前视角设为游戏相机并关闭跟随");
            ui::SameLine();if(ui::Button("预览相机"))revealPanel(GameView);
        }
        if(section("光照与天空",false)){
            line("天空");int idx=m.theme;
            if(ui::Combo("##sky",&idx,m.frontier.enabled?"云海\0日落\0星夜\0昼夜循环\0":"云海\0日落\0星夜\0")){s.mark();m.theme=idx;}
            vec("光源方向",m.sun,.01f,-1,1);number("强度",m.light,.01f,0,6);
        }
        if(!m.scripted&&section("运动",false)){
            number("速度",m.speed,.1f,.1f,50);number("重力",m.gravity,.1f,1,120);
            number("跳跃",m.jump,.1f,0,50);number("坠落线",m.fall,.1f,-10000,10000);
            if(!m.scripted)ui::TextDisabled("逻辑图中的冲量会覆盖跳跃初值");
        }
    }
    ui::PopID();ui::PopID();
}
namespace {
// Project and unproject with the same LH perspective used by Canvas.
struct Lens {
    V3 eye,fwd,right,up;float focus;ImVec2 ctr;
    Lens(Camera3D cam,Box box){
        eye=eyePoint(cam);fwd=viewForward(cam);right={std::cos(cam.yaw*rad),0,-std::sin(cam.yaw*rad)};
        up=cross(fwd,right);ctr={box.x+box.w*.5f,box.y+box.h*.5f};
        focus=.5f*box.h/std::tan(cam.fov*.5f*rad);
    }
    bool screen(V3 p,ImVec2& v)const{
        auto d=p-eye;auto z=dot(d,fwd);if(z<=.05f)return false;
        v={ctr.x+dot(d,right)*focus/z,ctr.y-dot(d,up)*focus/z};return true;
    }
    V3 ray(ImVec2 mouse)const{
        return fwd+right*((mouse.x-ctr.x)/focus)+up*((ctr.y-mouse.y)/focus);
    }
    int pick(ImVec2 mouse,const Space& m)const{
        using namespace DirectX;
        float closest=10000;int id=0;
        auto direction=ray(mouse);
        for(auto& o:m.objects)if(o.visible){
            auto inverse=XMMatrixTranspose(XMMatrixRotationRollPitchYaw(o.rotation.x*rad,o.rotation.y*rad,o.rotation.z*rad));
            auto local=[&](V3 v){
                XMFLOAT3 out;XMStoreFloat3(&out,XMVector3TransformNormal(XMVectorSet(v.x,v.y,v.z,0),inverse));return V3{out.x,out.y,out.z};
            };
            auto start=local(eye-o.pos),dir=local(direction);
            float a=0,b=closest;
            for(int i=0;i<3;++i){
                V3 axis=axisVector(i);float v=dot(dir,axis),d=dot(start,axis),r=dot(o.size,axis)*.5f;
                if(std::abs(v)<.000001f){if(std::abs(d)>r)b=-1;continue;}
                float x=(-r-d)/v,y=(r-d)/v;
                a=std::max(a,std::min(x,y));b=std::min(b,std::max(x,y));
            }
            if(a<=b&&a<closest){closest=a;id=o.id;}
        }
        return id;
    }
};
float segment(ImVec2 p,ImVec2 a,ImVec2 b){
    float x=b.x-a.x,y=b.y-a.y;
    float u=std::clamp(((p.x-a.x)*x+(p.y-a.y)*y)/std::max(.001f,x*x+y*y),0.f,1.f);
    return std::hypot(p.x-a.x-u*x,p.y-a.y-u*y);
}

// Joint data is stored in body space. World attachments use authored coordinates directly.
V3 bodyRotate(V3 point,V3 angles,bool inverse=false){
    using namespace DirectX;
    auto rotation=XMMatrixRotationRollPitchYaw(angles.x*rad,angles.y*rad,angles.z*rad);
    if(inverse)rotation=XMMatrixTranspose(rotation);
    XMFLOAT3 out;
    XMStoreFloat3(&out,XMVector3TransformNormal(XMVectorSet(point.x,point.y,point.z,0),rotation));
    return {out.x,out.y,out.z};
}
V3 jointWorld(const Object3D* body,const Component& part,bool second){
    V3 point{float(part.value(second?"bx":"ax")),float(part.value(second?"by":"ay")),float(part.value(second?"bz":"az"))};
    return body?body->pos+bodyRotate(point,body->rotation):point;
}
void setJointWorld(const Object3D* body,Component& part,bool second,V3 point){
    if(body)point=bodyRotate(point-body->pos,body->rotation,true);
    part.params[second?"bx":"ax"]=std::clamp(point.x,-1e6f,1e6f);
    part.params[second?"by":"ay"]=std::clamp(point.y,-1e6f,1e6f);
    part.params[second?"bz":"az"]=std::clamp(point.z,-1e6f,1e6f);
}
Component* jointAt(Object3D* body,int slot){
    if(!body||slot<0||slot>=int(body->behaviors.size()))return nullptr;
    auto& part=body->behaviors[slot];
    return part.kind==ComponentKind::Joint?&part:nullptr;
}
float norm3(V3 v){return std::sqrt(dot(v,v));}
void updateJoint(App& app,const Lens& lens,Box view,Object3D& body,Component& joint,bool active,bool hover,bool clicked){
    auto* other=app.s.project.space.find(int(joint.value("target")));
    if(!other&&joint.value("target")){app.jointDrag=0;return;}
    auto a=jointWorld(&body,joint,false),b=jointWorld(other,joint,true);
    const float radius=12*app.scale;
    if(!active||!ui::IsMouseDown(0))app.jointDrag=0;
    auto layout=[&](){
        ImVec2 pa,pb;
        bool va=lens.screen(a,pa),vb=lens.screen(b,pb);
        // Separate coincident pivots on screen without changing either world position.
        if(va&&vb){
            ImVec2 startA=pa,startB=pb;
            // When B was offset to expose A, preserve its leader length until
            // mouse-up. Otherwise small drags would leave the handle behind.
            if(app.jointDrag==2){
                lens.screen(app.jointInitial,startB);lens.screen(app.jointPartner,startA);
            }
            if(std::hypot(startA.x-startB.x,startA.y-startB.y)<2.3f*radius){
                float shift=startA.x<view.x+view.w-4*radius?2.6f:-2.6f;
                pb.x+=startA.x+shift*radius-startB.x;
            }
        }
        app.jointAnchor=va?Box{pa.x-radius,pa.y-radius,2*radius,2*radius}:Box{};
        app.jointTarget=vb?Box{pb.x-radius,pb.y-radius,2*radius,2*radius}:Box{};
    };
    layout();
    auto& io=ui::GetIO();
    Vec2 mouse{io.MousePos.x,io.MousePos.y};
    int hot=app.jointAnchor.hit(mouse)?1:app.jointTarget.hit(mouse)?2:0;
    if(hot&&hover&&view.hit(mouse)){
        ui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if(!app.jointDrag)ui::SetTooltip("%s\n拖动移动 · Shift 同移两端 · Ctrl 吸附 · Alt 调深度",
            hot==1?"A · 本体局部锚点":other?"B · 目标局部锚点":"B · 世界锚点");
        if(clicked){
            app.jointDrag=hot;app.jointMoved=false;app.jointBoth=io.KeyShift;
            app.jointPress=mouse;app.jointInitial=hot==1?a:b;app.jointPartner=hot==1?b:a;
        }
    }
    if(!app.jointDrag||!ui::IsMouseDragging(0,2.f))return;
    ui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    float dx=mouse.x-app.jointPress.x,dy=mouse.y-app.jointPress.y;
    float units=dot(app.jointInitial-lens.eye,lens.fwd)/std::max(lens.focus,1.f);
    auto delta=(io.KeyAlt?lens.fwd*(-dy):lens.right*dx-lens.up*dy)*units;
    if(io.KeyCtrl){
        auto snap=[](float v){return std::round(v*4)*.25f;};
        delta={snap(delta.x),snap(delta.y),snap(delta.z)};
    }
    if(!app.jointMoved){
        if(dot(delta,delta)<1.e-12f)return;
        app.s.mark(app.jointBoth?"移动关节两端":"移动关节锚点");app.jointMoved=true;
    }
    bool second=app.jointDrag==2;
    if(!second||app.jointBoth)setJointWorld(&body,joint,false,(second?app.jointPartner:app.jointInitial)+delta);
    if(second||app.jointBoth)setJointWorld(other,joint,true,(second?app.jointInitial:app.jointPartner)+delta);
    a=jointWorld(&body,joint,false);b=jointWorld(other,joint,true);
    layout();
}

// A hull edge belongs to at least two distinct supporting planes. This omits
// diagonals on planar faces and interior points without building a render mesh.
void hullWire(const std::vector<HullPoint>& points,const auto& edge){
    const int n=std::min(24,int(points.size()));
    auto p=[&](int i){return V3{points[i].x,points[i].y,points[i].z};};
    for(int i=0;i<n;++i)for(int j=i+1;j<n;++j){
        V3 base=p(i),direction=p(j)-base,first{};
        for(int k=0;k<n;++k){
            if(k==i||k==j)continue;
            V3 normal=cross(direction,p(k)-base);
            float length=norm3(normal);
            if(length<1.e-7f)continue;
            normal=normal*(1.f/length);
            bool front=false,back=false;
            for(int t=0;t<n;++t){
                if(t==i||t==j||t==k)continue;
                float side=dot(normal,p(t)-base);
                front|=side>1.e-5f;back|=side<-1.e-5f;
                if(front&&back)break;
            }
            if(front&&back)continue;
            if(dot(first,first)<.5f)first=normal;
            else if(std::abs(dot(first,normal))<.99999f){edge(base,p(j));break;}
        }
    }
}
struct PhysicsOverlay {
    const Lens& lens;
    ImDrawList* draw;
    float unit;
    void line(V3 a,V3 b,ImU32 color,float width=1.4f)const{
        ImVec2 v,w;
        if(lens.screen(a,v)&&lens.screen(b,w))draw->AddLine(v,w,color,width*unit);
    }
    void arc(V3 center,V3 x,V3 y,ImU32 color,float start=0,float end=360,float width=1.4f)const{
        auto point=[&](float angle){return center+x*std::cos(angle*rad)+y*std::sin(angle*rad);};
        V3 prior=point(start);
        for(int i=1;i<=36;++i){
            auto cur=point(start+(end-start)*i/36.f);
            line(prior,cur,color,width);prior=cur;
        }
    }
    void trackPreview(const App& app,V3 hit,Box view,bool reverse)const{
        const auto& terrain=app.s.project.space.terrain;
        int mode=app.brush;
        if(reverse&&(mode==App::MudPaint||mode==App::MudErase))mode=mode==App::MudPaint?App::MudErase:App::MudPaint;
        ImU32 color=mode==App::MudPaint?IM_COL32(255,186,102,255):mode==App::MudErase?IM_COL32(156,240,160,255):
                    mode==App::RiverCut?IM_COL32(94,204,255,255):IM_COL32(89,240,210,255);
        std::string label=landscapeNames[mode];
        if(obstacleBrush(mode)){
            Object3D preview;
            sizeObstacle(preview,mode,hit,app.propSize,app.propYaw);
            auto local=[&](V3 v){return preview.pos+bodyRotate(v,preview.rotation);};
            if(mode==App::Boulder){
                for(int i=0;i<3;++i)arc(preview.pos,axisVector(i,preview.size.x*.5f),axisVector((i+1)%3,preview.size.x*.5f),color);
            }else if(mode==App::Bollard){
                V3 r{preview.size.x*.5f,0,0},h{0,preview.size.y*.5f,0},z{0,0,preview.size.z*.5f};
                arc(preview.pos+h,r,z,color);arc(preview.pos-h,r,z,color);
                for(auto p:{r,z,r*-1.f,z*-1.f})line(preview.pos+p-h,preview.pos+p+h,color);
            }else{
                V3 half=preview.size*.5f;
                auto corner=[&](int i){return local({i&1?half.x:-half.x,i&2?half.y:-half.y,i&4?half.z:-half.z});};
                for(int i=0;i<8;++i)for(int bit=1;bit<=4;bit*=2)if(!(i&bit))line(corner(i),corner(i|bit),color,1.8f);
                if(mode==App::Truck){
                    for(float x:{-.89f,.89f})for(float z:{-1.28f,1.28f})
                        arc(local({x,-.53f,z}),{0,.39f,0},bodyRotate({0,0,.39f},preview.rotation),color);
                }
                if(mode==App::Slope||mode==App::Truck){
                    auto tip=local({0,half.y,half.z*1.16f});
                    line(local({0,half.y,0}),tip,color,3);
                    for(float x:{-.24f,.24f})line(local({x*half.x,half.y,half.z*.8f}),tip,color,3);
                }
            }
            label+=std::format("    {:.0f}°    单击放置",app.propYaw);
        }else{
            for(float factor:{1.f,mode==App::RiverCut?.48f:.58f}){
                auto point=[&](int i){
                    float a=i*6.2831853f/64;
                    float x=hit.x+app.brushSize*factor*std::sin(a),z=hit.z+app.brushSize*factor*std::cos(a);
                    return V3{x,terrain.height(x,z)+.05f,z};
                };
                for(int i=0;i<64;++i){
                    if(factor!=1&&i%2)continue;
                    auto a=point(i),b=point(i+1);
                    line(a,b,IM_COL32(8,17,30,172),factor==1?4.f:2.5f);
                    line(a,b,color,factor==1?2.f:1.f);
                }
            }
            if(mode==App::RiverCut){
                float level=app.riverLevel;
                line({hit.x,level,hit.z},{hit.x,level-app.riverDepth,hit.z},color,3);
                if(!reverse&&app.riverWater){
                    auto pool=riverFootprint(terrain,hit,app.brushSize);
                    auto corner=[&](int i){return V3{i&1?pool.x1:pool.x0,level,i&2?pool.z1:pool.z0};};
                    for(int i:{0,3})for(int j:{1,2})line(corner(i),corner(j),color,1.7f);
                }
                label+=std::format("    水位 {:.2f} m    深度 {:.2f} m    {}",level,app.riverDepth,
                    reverse||!app.riverWater?"只挖沟":"自动填水");
            }else{
                int x=std::clamp(int(std::round(terrain.gridX(hit.x))),0,terrain.n-1);
                int z=std::clamp(int(std::round(terrain.gridZ(hit.z))),0,terrain.n-1);
                int coverage=terrain.mud.size()==terrain.heights.size()?terrain.mud[z*terrain.n+x]:0;
                label+=std::format("    半径 {:.1f} m    当前泥地 {:.0f}%    Shift 反向",app.brushSize,coverage*100.f/255);
            }
        }
        if(view.w<440*unit)label=landscapeNames[mode];
        ImVec2 p{view.x+10*unit,view.y+10*unit};
        auto size=ui::CalcTextSize(label.c_str());
        draw->AddRectFilled(p,{p.x+size.x+20*unit,p.y+size.y+12*unit},IM_COL32(11,23,41,225),5*unit);
        draw->AddText({p.x+10*unit,p.y+6*unit},color,label.c_str());
    }
    void colliders(const Object3D& body,ImU32 color)const{
        auto rotate=[&](V3 p){return bodyRotate(p,body.rotation);};
        auto shape=[&](const Component& item,bool child){
            V3 size=body.size,center=body.pos,angles{};
            if(child){
                size={float(item.value("sx",size.x)),float(item.value("sy",size.y)),float(item.value("sz",size.z))};
                center=center+rotate({float(item.value("x")),float(item.value("y")),float(item.value("z"))});
                angles={float(item.value("rx")),float(item.value("ry")),float(item.value("rz"))};
            }
            auto transform=[&](V3 v){return center+rotate(bodyRotate({v.x*size.x,v.y*size.y,v.z*size.z},angles));};
            auto edge=[&](V3 a,V3 b){line(transform(a),transform(b),color);};
            int kind=int(item.value("shape"));
            if(kind==1){
                float r=.5f*std::min({size.x,size.y,size.z});
                for(int i=0;i<3;++i)arc(center,rotate(axisVector(i,r)),rotate(axisVector((i+1)%3,r)),color);
            }else if(kind==2&&child){
                if(item.hull.empty())hullWire(physics::wedgePoints(true),edge);
                else hullWire(item.hull,edge);
            }else{
                auto corner=[](int bits){return V3{(bits&1)?.5f:-.5f,(bits&2)?.5f:-.5f,(bits&4)?.5f:-.5f};};
                for(int i=0;i<8;++i)for(int j=1;j<=4;j*=2)if(!(i&j))edge(corner(i),corner(i|j));
            }
        };
        bool compound=false;
        const Component* base=nullptr;
        for(auto& part:body.behaviors)if(part.enabled){
            if(part.kind==ComponentKind::Collider){shape(part,true);compound=true;}
            if(part.kind==ComponentKind::Body)base=&part;
            if(part.kind==ComponentKind::Vehicle){
                float r=float(part.value("radius",.39)),w=.5f*float(part.value("wheelWidth",.32));
                float rest=float(part.value("rest",.53)),travel=float(part.value("travel",.36));
                for(float x:{-.5f,.5f})for(float z:{-.5f,.5f}){
                    auto mount=body.pos+rotate({x*float(part.value("track",1.78)),0,z*float(part.value("wheelbase",2.56))});
                    auto hub=mount+rotate({0,-rest,0});
                    line(mount,hub,color);line(hub,hub+rotate({0,travel,0}),IM_COL32(254,199,95,235),3);
                    V3 dx=rotate({w,0,0}),dy=rotate({0,r,0}),dz=rotate({0,0,r});
                    arc(hub+dx,dy,dz,color);arc(hub-dx,dy,dz,color);
                    for(auto v:{dy,dz,dy*-1.f,dz*-1.f})line(hub+v+dx,hub+v-dx,color);
                }
            }
        }
        if(base&&!compound)shape(*base,false);
    }
    void handle(V3 world,Box box,const char* label,ImU32 color,bool active)const{
        ImVec2 p;
        if(box.w<=0||!lens.screen(world,p))return;
        ImVec2 center{box.x+box.w*.5f,box.y+box.h*.5f};
        draw->AddLine(p,center,color,2*unit);
        if(std::abs(p.x-center.x)>unit)draw->AddCircleFilled(p,3*unit,color);
        if(active)draw->AddCircle(center,16*unit,color,28,2*unit);
        draw->AddCircleFilled(center,13*unit,IM_COL32(14,26,42,235),28);
        draw->AddCircleFilled(center,11*unit,color,28);
        auto extent=ui::CalcTextSize(label);
        draw->AddText({center.x-.5f*extent.x,center.y-.5f*extent.y},IM_COL32(8,25,45,255),label);
    }
    void constraint(App& app,const Object3D& body,const Component& joint,bool selected,Box view)const{
        const int kind=int(joint.value("kind"));
        const auto* other=app.s.project.space.find(int(joint.value("target")));
        if(!other&&joint.value("target"))return;
        auto a=jointWorld(&body,joint,false),b=jointWorld(other,joint,true);
        const ImU32 gold=IM_COL32(255,201,88,255),cyan=IM_COL32(89,227,255,255);
        const ImU32 color=selected?gold:IM_COL32(255,216,126,173);
        if(selected&&other&&app.showColliders)colliders(*other,IM_COL32(255,205,109,170));
        line(body.pos,a,IM_COL32(84,223,255,200),1.8f);
        if(other)line(other->pos,b,IM_COL32(243,192,86,200),1.8f);
        auto length=norm3(b-a);
        if(kind==4&&length>.001f){
            V3 normal=cross(b-a,lens.fwd);
            float amp=std::min(.17f,length*.055f);
            V3 offset=normal*(amp/std::max(norm3(normal),.001f)),prior=a;
            for(int i=1;i<22;++i){
                V3 cur=a+(b-a)*(i/22.f)+offset*(i%2?1.f:-1.f);
                line(prior,cur,color,2);prior=cur;
            }
            line(prior,b,color,2);
        }else if(kind==5){
            float slack=std::max(0.f,float(joint.value("length"))-length);
            V3 prior=a;
            for(int i=1;i<=24;++i){
                float t=i/24.f;
                V3 cur=a+(b-a)*t-V3{0,t*(1-t)*2*slack,0};
                line(prior,cur,color,2.3f);prior=cur;
            }
        }else line(a,b,color,2.5f);
        if(kind==0){
            int axis=std::clamp(int(joint.value("axis")),0,2);
            auto x=axisVector((axis+1)%3,.48f),y=axisVector((axis+2)%3,.48f),dir=axisVector(axis,.78f);
            line(a-dir,a+dir,color,2);arc(a,x,y,IM_COL32(253,216,142,145));
            if(joint.value("limit"))arc(a,x,y,cyan,float(joint.value("min",-90)),float(joint.value("max",90)),3);
        }else if(kind==2){
            for(int i=0;i<3;++i)arc(a,axisVector(i,.23f),axisVector((i+1)%3,.23f),color);
        }else if(kind==3){
            for(int i=0;i<3;++i)line(a-axisVector(i,.27f),a+axisVector(i,.27f),color,2);
        }
        if(!selected){
            ImVec2 pos;
            if(lens.screen(a,pos))draw->AddCircleFilled(pos,4*unit,cyan);
            if(lens.screen(b,pos))draw->AddCircleFilled(pos,4*unit,color);
            return;
        }
        handle(a,app.jointAnchor,"A",cyan,app.jointDrag==1);
        handle(b,app.jointTarget,"B",gold,app.jointDrag==2);
        auto caption=std::format("{}    {:.2f} m",jointLabel(kind),length);
        if(view.w>=530*unit)caption+="    Shift 同移    Ctrl 吸附    Alt 深度";
        auto size=ui::CalcTextSize(caption.c_str());
        ImVec2 at{view.x+11*unit,view.y+11*unit};
        draw->AddRectFilled(at,{at.x+size.x+20*unit,at.y+size.y+11*unit},IM_COL32(11,23,41,221),5*unit);
        draw->AddText({at.x+10*unit,at.y+5*unit},0xffedf6ff,caption.c_str());
    }
};
}
void App::editConstraint(int object,int slot){
    auto& space=s.project.space;
    auto* body=space.find(object);
    auto* part=jointAt(body,slot);
    if(s.running||!space.enabled||!part)return;
    auto* other=space.find(int(part->value("target")));
    if(!other&&part->value("target")){s.say(L"请先在关节组件中重新选择目标",true);return;}
    if(lastScene3D!=s.project.sceneId)resetOrbit();
    select3D(object);tool=0;
    componentOpen=logicVisible=false;showColliders=true;
    jointObject=object;jointSlot=slot;jointScene=s.project.sceneId;jointDrag=0;
    jointAnchor=jointTarget={};
    auto a=jointWorld(body,*part,false),b=jointWorld(other,*part,true);
    orbit.target=(a+b)*.5f;
    const float padding=std::clamp(norm3(body->size)*.5f,.75f,4.f);
    orbit.distance=std::clamp((norm3(a-b)*.5f+padding)*1.4f/std::tan(orbit.fov*.5f*rad),3.f,500.f);
    revealPanel(SceneView);
}
void App::spaceView(){
    auto& p=s.project;auto& m=p.space;
    if(lastScene3D!=p.sceneId)resetOrbit();
    if(object3D&&!m.find(object3D))select3D(0);
    jointAnchor=jointTarget={};
    if(s.running||sculpt||jointObject!=object3D||jointScene!=p.sceneId||!jointAt(m.find(object3D),jointSlot)){
        jointSlot=-1;jointDrag=0;
    }
    ui::SetCursorPosX(8*scale);ui::SetCursorPosY(ui::GetCursorPosY()+7*scale);
    float width=ui::GetContentRegionAvail().x;
    const bool compact=width<535*scale;
    const bool tiny=width<325*scale;
    const bool wideTools=width>=805*scale;
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,4*scale});
    auto button=[&](const char* label,bool highlight){
        if(highlight)ui::PushStyleColor(ImGuiCol_Button,IM_COL32(37,88,144,255));
        bool result=ui::Button(label);
        if(highlight)ui::PopStyleColor();
        return result;
    };
    constexpr const char* actions[]{"移动","旋转","缩放","平移"};
    constexpr const char* hints[]{"移动对象","旋转对象","缩放对象","平移视图"};
    constexpr const char* keys[]{"W","E","R","Q"};
    if(!tiny&&jointSlot<0){
        for(int t=0;t<4;++t){
            if(button(compact?keys[t]:actions[t],tool==t&&!sculpt)){tool=t;sculpt=false;}
            ui::SetItemTooltip("%s    %s",hints[t],keys[t]);ui::SameLine(0,t==3?10*scale:3*scale);
        }
        if(button("吸附",grid))grid=!grid;
        ui::SetItemTooltip("显示网格并吸附，移动和缩放步长 0.25 m，旋转步长 15°");ui::SameLine();
    }
    if(ui::Button("视角"))ui::OpenPopup("cameraMenu");
    ui::SetItemTooltip("右键环绕 · 中键平移 · 滚轮缩放");
    if(ui::BeginPopup("cameraMenu")){
        if(ui::MenuItem("重置视角"))resetOrbit();
        if(ui::MenuItem("聚焦所选对象","F",false,object3D&&!s.running))spaceOp(Op::Center);
        if(ui::MenuItem("切到游戏相机")){
            orbit=m.camera;
            if(orbit.follow)for(auto& o:m.objects)if(o.role==R::Player&&o.visible){orbit.target=orbit.target+o.pos;break;}
        }
        if(!m.marks.empty()){
            ui::SeparatorText("观察机位");
            for(int i=0;i<int(m.marks.size());++i){
                ui::PushID(i);if(ui::MenuItem(m.marks[i].name.c_str()))recallView(i);ui::PopID();
            }
        }
        ui::EndPopup();
    }
    auto openBrush=[&](bool vegetation){
        bool activate=!sculpt||vegetation!=floraBrush(brush);
        select3D(0);sculpt=activate;tool=0;
        if(!activate)return;
        if(vegetation){brush=6;brushSize=std::max(brushSize,12.f);}
        else if(floraBrush(brush))brush=0;
        library.focusLandscape=true;revealPanel(Properties);
    };
    auto surfaceGraph=[&](){revealPanel(Materials);library.expandSurface=true;};
    if(jointSlot>=0){
        ui::SameLine();
        if(button("完成锚点",true)){jointSlot=-1;jointDrag=0;}
        if(!tiny){
            ui::SameLine();
            if(ui::Button("聚焦两端"))editConstraint(object3D,jointSlot);
            ui::SameLine();ui::Checkbox("碰撞体",&showColliders);
        }
    }else if(wideTools){
        ui::BeginDisabled(s.running);
        if(m.adventure||m.scripted){
            ui::SameLine(0,15*scale);
            if(button("地形笔刷",sculpt&&!floraBrush(brush)))openBrush(false);
            ui::SetItemTooltip("左键绘制 · Shift 反向 · Alt 采样高度");
        }
        if(m.frontier.enabled){
            ui::SameLine();if(button("植被笔刷",sculpt&&floraBrush(brush)))openBrush(true);
        }
        if(m.terrain.valid()){ui::SameLine();if(button("造景",openSet))openSet=true;}
        ui::EndDisabled();
        if(m.adventure){ui::SameLine();if(button("导航网格",navDebug))navDebug=!navDebug;}
        ui::SameLine();if(ui::Button("材质图"))surfaceGraph();
        ui::SameLine();if(ui::Button("逻辑图"))revealPanel(GraphView);
    }else{
        ui::SameLine();if(button("工具",sculpt||navDebug))ui::OpenPopup("sceneTools");
        if(ui::BeginPopup("sceneTools")){
            if(tiny){
                for(int t=0;t<4;++t)if(ui::MenuItem(hints[t],keys[t],tool==t&&!sculpt)){tool=t;sculpt=false;}
                ui::MenuItem("网格吸附",nullptr,&grid);
                ui::Separator();
            }
            if((m.adventure||m.scripted)&&ui::MenuItem("地形笔刷",nullptr,sculpt&&!floraBrush(brush),!s.running))openBrush(false);
            if(m.frontier.enabled&&ui::MenuItem("植被笔刷",nullptr,sculpt&&floraBrush(brush),!s.running))openBrush(true);
            if(m.terrain.valid()&&ui::MenuItem("造景",nullptr,false,!s.running))openSet=true;
            if(m.adventure)ui::MenuItem("导航网格",nullptr,&navDebug);
            if(ui::MenuItem("材质图"))surfaceGraph();
            if(ui::MenuItem("逻辑图"))revealPanel(GraphView);
            ui::EndPopup();
        }
    }
    ui::PopStyleVar();ui::SetCursorPosY(ui::GetCursorPosY()+2*scale);
    auto at=ui::GetCursorScreenPos(),size=ui::GetContentRegionAvail();
    if(size.x<32||size.y<32)return;
    auto& io=ui::GetIO();auto mousePos=io.MousePos;
    float k=std::min(size.x/p.width,size.y/p.height);
    sceneFit=k;sceneArea={at.x+(size.x-k*p.width)*.5f,at.y+(size.y-k*p.height)*.5f,k*p.width,k*p.height};
    auto b=sceneArea;
    ui::InvisibleButton("##space",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight|ImGuiButtonFlags_MouseButtonMiddle);
    bool hover=ui::IsItemHovered(),active=ui::IsItemActive();
    bool clicked=ui::IsItemClicked(0)&&b.hit({mousePos.x,mousePos.y});
    if(hover&&io.MouseWheel!=0)orbit.distance=std::clamp(orbit.distance*std::pow(.86f,io.MouseWheel),.5f,std::max(500.f,m.terrain.span*1.35f));
    if(active&&ui::IsMouseDown(1)){
        orbit.yaw=std::remainder(orbit.yaw-io.MouseDelta.x*.27f,360.f);
        orbit.pitch=std::clamp(orbit.pitch+io.MouseDelta.y*.27f,-89.f,89.f);
    }
    if(active&&(ui::IsMouseDown(2)||(ui::IsMouseDown(0)&&tool==3&&!sculpt&&jointSlot<0))){
        Lens panLens(orbit,b);
        orbit.target=orbit.target+(panLens.right*(-io.MouseDelta.x)+panLens.up*io.MouseDelta.y)*(orbit.distance/panLens.focus);
    }
    Lens lens(orbit,b);
    if(m.terrain.valid()){
        brushSize=std::max(brushSize,m.terrain.step());
        if(brush>=MudPaint)brushSize=std::min(brushSize,m.terrain.span);
    }
    V3 brushHit{};
    bool drawing=sculpt&&m.terrain.valid()&&!s.running;
    bool inside=drawing&&hover&&b.hit({mousePos.x,mousePos.y})&&hitTerrain(m.terrain,lens.eye,lens.ray(mousePos),brushHit);
    if(!active||!ui::IsMouseDown(0))sculptStroke=trackPrevious=false;
    if(!inside)trackPrevious=false;
    if(inside&&active&&ui::IsMouseDown(0)){
        if(io.KeyAlt){
            if(brush==RiverCut)riverLevel=std::clamp(brushHit.y-.08f,-108.f,118.f);
            else plane=brushHit.y;
            trackPrevious=false;
        }else brushTerrain(brushHit,io.DeltaTime,io.KeyShift);
    }
    if(!s.running&&ui::BeginDragDropTarget()){
        if(auto data=ui::AcceptDragDropPayload("FUYA_ASSET")){
            int index=*static_cast<const int*>(data->Data);
            if(index>=0&&index<int(p.assets.size())&&p.assets[index].kind==Kind::Mesh){
                auto ray=lens.ray(mousePos);
                size_t count=m.objects.size();go(Op::Bind,index);
                if(m.objects.size()>count){
                    auto& placed=m.objects.back();
                    V3 hit{};
                    if(hitTerrain(m.terrain,lens.eye,ray,hit))
                        placed.pos=hit+V3{0,.5f*placed.size.y,0};
                    else if(ray.y<-.001f&&lens.eye.y>0){
                        placed.pos=lens.eye+ray*(-lens.eye.y/ray.y);
                        placed.pos.y=m.terrain.height(placed.pos.x,placed.pos.z)+.5f*placed.size.y;
                    }
                }
            }else if(index>=0&&index<int(p.assets.size())&&p.assets[index].kind==Kind::Lua&&!m.adventure){
                if(auto id=lens.pick(mousePos,m)){select3D(id);go(Op::Bind,index);revealPanel(Properties);}
                else s.say(L"请将脚本拖到 3D 对象上",true);
            }else s.say(m.adventure?L"请拖入 OBJ、GLB 或 glTF 模型":L"请拖入模型，或将 Lua 拖到 3D 对象上",true);
        }
        ui::EndDragDropTarget();
    }
    auto* obj=m.find(object3D);
    auto* constraint=jointAt(obj,jointSlot);
    if(constraint)updateJoint(*this,lens,b,*obj,*constraint,active,hover,clicked);
    ImVec2 center{},ends[3]{};
    bool gizmo=!constraint&&obj&&tool!=3&&!s.running&&lens.screen(obj->pos,center);
    float axisLength=gizmo?std::clamp(dot(obj->pos-lens.eye,lens.fwd)/lens.focus*85*scale,.05f,100.f):0;
    int hot=-1;
    if(gizmo){
        float nearest=10*scale;
        for(int i=0;i<3;++i){
            if(!lens.screen(obj->pos+axisVector(i,axisLength),ends[i]))ends[i]=center;
            auto dist=segment(mousePos,center,ends[i]);
            if(dist<nearest){nearest=dist;hot=i;}
        }
    }
    if(!constraint&&!s.running&&!drawing&&clicked&&tool!=3){
        if(hot>=0&&obj){
            drag3D=obj->id;axis3D=hot;moved=false;
            poses.clear();
            if(!tool&&group3D.contains(obj->id))for(auto& item:m.objects)
                if(group3D.contains(item.id)&&item.id!=obj->id)poses.push_back({item.id,item.pos,item.rotation,item.size});
            start={mousePos.x,mousePos.y};origin3D=tool==0?obj->pos:tool==1?obj->rotation:obj->size;
            map3D={ends[hot].x-center.x,ends[hot].y-center.y,0};range3D=axisLength;
        }else{chooseProp(lens.pick(mousePos,m),io.KeyCtrl);gizmo=false;}
    }
    if(!ui::IsMouseDown(0)||s.running||!active)drag3D=0;
    if(drag3D&&obj&&ui::IsMouseDragging(0)){
        if(!moved){s.mark(tool==1?"旋转 3D 对象":tool==2?"缩放 3D 对象":"移动 3D 对象");moved=true;}
        float amount=((mousePos.x-start.x)*map3D.x+(mousePos.y-start.y)*map3D.y)/std::max(30.f,dot(map3D,map3D));
        float f=dot(origin3D,axisVector(axis3D));
        float v=f+amount*(tool==1?85.f:range3D);
        if(grid||io.KeyCtrl){float q=tool==1?15.f:.25f;v=std::round(v/q)*q;}
        if(tool==2)v=std::clamp(v,.01f,1000.f);
        auto& editing=tool==0?obj->pos:tool==1?obj->rotation:obj->size;
        editing=origin3D+axisVector(axis3D,v-f);
        if(m.terrain.valid()&&snapSurface&&!tool&&axis3D!=1)
            editing.y+=m.terrain.height(editing.x,editing.z)-m.terrain.height(origin3D.x,origin3D.z);
        if(!tool)for(auto& pose:poses)if(auto* other=m.find(pose.id)){
            other->pos=pose.pos+axisVector(axis3D,v-f);
            if(m.terrain.valid()&&snapSurface&&axis3D!=1)
                other->pos.y+=m.terrain.height(other->pos.x,other->pos.z)-m.terrain.height(pose.pos.x,pose.pos.z);
        }
    }
    auto started=Clock::now();
    unsigned w=unsigned(std::clamp(size.x,1.f,4096.f)),h=unsigned(std::clamp(size.y,1.f,4096.f));
    auto tex=c.renderLayer(0,w,h,{.049f,.065f,.086f,1},[&]{
        c.transform(k,b.x-at.x,b.y-at.y);c.clip(0,0,float(p.width),float(p.height));
        auto previewSpace=m;previewSpace.camera=orbit;previewSpace.unlocked=!p.goal;
        if(previewPose8>=0)if(auto* inspect=previewSpace.find(object3D)){
            inspect->animationSpeed=1;inspect->animTime=previewPose8;
        }
        previewChoreography(previewSpace);
        if(m.frontier.enabled&&m.terrain.valid()){
            int tileX=int(std::floor(orbit.target.x/32)),tileZ=int(std::floor(orbit.target.z/32));
            bool rebuild=!cachedFoliage||foliageConfig!=m.frontier||foliageField!=m.terrain||
                         editPaging!=m.paging||editRange!=m.pageRange;
            if(rebuild||tileX!=foliageX||tileZ!=foliageZ){
                previewSpace.pages=editPages;
                previewRegion(previewSpace,orbit.target,&foliageField,foliageConfig.lake);
                cachedFoliage=previewSpace.scenery;editPages=previewSpace.pages;
                editPaging=m.paging;editRange=m.pageRange;
                foliageConfig=m.frontier;foliageField=m.terrain;foliageX=tileX;foliageZ=tileZ;
            }
            previewSpace.scenery=cachedFoliage;previewSpace.pages=editPages;
        }
        c.spatial(p,previewSpace,artClock,object3D);c.unclip();
    });
    cachedViews[0].texture=nullptr;
    current.views+=ms(started);
    auto* d=ui::GetWindowDrawList();
    d->AddImage((ImTextureID)(uintptr_t)tex,at,{at.x+size.x,at.y+size.y});
    d->PushClipRect({b.x,b.y},{b.x+b.w,b.y+b.h},true);
    if(group3D.size()>1)for(auto& item:m.objects)if(item.visible&&group3D.contains(item.id)){
        ImVec2 pixel;
        if(lens.screen(item.pos,pixel))d->AddCircle(pixel,8*scale,IM_COL32(255,197,79,234),12,2);
    }
    if(grid){
        float cx=std::floor(orbit.target.x),cz=std::floor(orbit.target.z);
        for(int i=-15;i<=15;++i)for(int j=-15;j<15;++j)for(int a:{0,2}){
            auto pt=V3{cx,0,cz}+axisVector(a,float(j))+axisVector(2-a,float(i));
            ImVec2 v,w2;
            if(lens.screen(pt,v)&&lens.screen(pt+axisVector(a),w2))
                d->AddLine(v,w2,IM_COL32(19,36,66,63),1);
        }
    }
    if(inside&&brush>=MudPaint&&brush<=Truck&&m.scripted&&m.terrain.deformable){
        PhysicsOverlay overlay{lens,d,scale};
        overlay.trackPreview(*this,brushHit,b,io.KeyShift);
    }else if(inside){
        auto& t=m.terrain;
        for(int i=0;i<64;++i){
            auto ring=[&](int k){
                float a=k*6.2831853f/64;
                float x=brushHit.x+brushSize*std::sin(a),z=brushHit.z+brushSize*std::cos(a);
                return V3{x,t.height(x,z)+.07f,z};
            };
            ImVec2 a,b2;if(lens.screen(ring(i),a)&&lens.screen(ring(i+1),b2)){
                d->AddLine(a,b2,IM_COL32(12,20,29,134),4*scale);
                d->AddLine(a,b2,brush<6?IM_COL32(255,224,138,255):brush==8?IM_COL32(149,187,255,255):
                    (brush==6)!=io.KeyShift?IM_COL32(97,255,187,255):IM_COL32(255,125,110,255),2*scale);
            }
        }
    }
    if(navDebug&&m.adventure&&!sculptStroke&&!drag3D){
        // Recompute only when the authored collision layout changes.
        static Space design;
        static std::vector<std::vector<V3>> paths;
        static std::vector<V3> navSurface;
        if(design!=m){
            design=m;paths.clear();
            Dynamics nav;std::string error;
            bool baked=nav.build(m,error);navSurface.clear();
            if(baked&&m.terrain.valid())navSurface=nav.navTriangles(.5f);
            if(baked)for(auto& hero:m.objects)if(hero.visible&&hero.role==R::Player){
                for(auto& enemy:m.objects)if(enemy.visible&&enemy.role==R::Enemy){
                    auto path=nav.path(enemy.pos,hero.pos,enemy.size.x*.51f);
                    if(!path.empty())path.insert(path.begin(),enemy.pos);
                    paths.push_back(std::move(path));
                }
            }
        }
        for(size_t j=0;j+2<navSurface.size();j+=3){
            auto point=navSurface[j]-orbit.target;
            float range=std::clamp(orbit.distance*1.2f,14.f,28.f);
            if(point.x*point.x+point.z*point.z>range*range)continue;
            ImVec2 tri[3];bool ok=true;
            for(int pt=0;pt<3;++pt)ok=ok&&lens.screen(navSurface[j+pt]+V3{0,.04f,0},tri[pt]);
            if(!ok)continue;
            d->AddTriangleFilled(tri[0],tri[1],tri[2],IM_COL32(22,167,202,54));
            d->AddTriangle(tri[0],tri[1],tri[2],IM_COL32(19,68,94,90),1);
        }
        if(!navSurface.empty()){
            const auto info=std::format("NavMesh    /    {} 三角面    ·    半径 0.50 m",navSurface.size()/3);
            d->AddRectFilled({b.x+10,b.y+12},{b.x+10+ui::CalcTextSize(info.c_str()).x+25,b.y+45},IM_COL32(10,26,39,219),6);
            d->AddText({b.x+22,b.y+19},IM_COL32(133,245,235,255),info.c_str());
        }
        for(auto& path:paths)for(size_t i=1;i<path.size();++i){
            ImVec2 a,b2;
            if(!lens.screen(path[i-1]+V3{0,.14f,0},a)||!lens.screen(path[i]+V3{0,.14f,0},b2))continue;
            d->AddLine(a,b2,IM_COL32(5,32,58,178),5*scale);d->AddLine(a,b2,IM_COL32(40,243,208,255),2.5f*scale);
            d->AddCircleFilled(b2,4*scale,IM_COL32(255,213,92,255));
        }
    }
    if(!s.running&&obj&&(constraint||showColliders)){
        PhysicsOverlay overlay{lens,d,scale};
        if(showColliders){
            overlay.colliders(*obj,IM_COL32(81,238,199,214));
            for(const auto& part:obj->behaviors)
                if(part.kind==ComponentKind::Joint&&part.enabled && &part!=constraint)
                    overlay.constraint(*this,*obj,part,false,b);
        }
        if(constraint)overlay.constraint(*this,*obj,*constraint,true,b);
    }
    const ImU32 axisColors[]{IM_COL32(255,85,95,255),IM_COL32(63,231,141,255),IM_COL32(66,151,255,255)};
    auto axes=[&](ImVec2 middle,int i,ImVec2 end,bool small){
        auto color=(!small&&((drag3D&&i==axis3D)||(hover&&hot==i)))?IM_COL32(255,225,103,255):axisColors[i];
        d->AddLine(middle,end,IM_COL32(8,20,41,118),5*scale);
        d->AddLine(middle,end,color,2.6f*scale);
        d->AddCircleFilled(end,(small?9:8)*scale,color);
        const char* tag[]{"X","Y","Z"};
        auto label=ui::CalcTextSize(tag[i]);
        d->AddText({end.x-label.x/2,end.y-label.y/2},IM_COL32(8,20,42,255),tag[i]);
    };
    if(gizmo){
        for(int i=0;i<3;++i)axes(center,i,ends[i],false);
        d->AddCircleFilled(center,4*scale,0xffffffff);
    }
    auto compass=ImVec2{b.x+b.w-52*scale,b.y+54*scale};
    d->AddCircleFilled(compass,42*scale,IM_COL32(12,28,48,155));
    for(int i=0;i<3;++i){
        auto v=axisVector(i,29*scale);
        axes(compass,i,{compass.x+dot(v,lens.right),compass.y-dot(v,lens.up)},true);
    }
    d->PopClipRect();
}
} // namespace studio
