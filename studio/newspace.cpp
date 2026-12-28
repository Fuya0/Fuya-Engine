#include "fuya/gltf.hpp"
#include "fuya/prefab_transfer.hpp"
#include "fuya/dynamics.hpp"
#include "editor.hpp"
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
    group3D.clear();if(id)group3D.insert(id);
    sculpt=sculptStroke=false;previewPose8=-1;object3D=id;s.selection=0;extras.clear();stopPreview();drag3D=0;
}
void App::spaceAdd(int i){
    if(s.running||i<0||i>14||!s.project.space.enabled)return;
    auto& m=s.project.space;
    if(m.objects.size()>=1024){s.say(L"单个场景最多放入 1024 个 3D 对象",true);return;}
    if(i==2&&hasPilot(m)){s.say(L"当前场景已有玩家",true);return;}
    Object3D o;
    const int t=i==8?0:i>8?i-1:i;
    o.id=m.nextId();o.name=roles[t]+std::format("  {:02}",o.id);o.role=R(t);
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
    s.mark();m.objects.push_back(o);select3D(o.id);
    if(i==2){s.project.hud=true;if(m.camera.follow)m.camera.target=m.adventure?V3{0,.52f,0}:V3{0,.2f,3};}
    s.say(L"已创建  "+wide(o.name)+L"    ·    W 移动   E 旋转   R 缩放   F 聚焦");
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
        s.mark();m.objects.push_back(copy);select3D(copy.id);
    }else if(op==Op::Delete){
        s.mark();
        if(s.project.story.boss==o->id)s.project.story.boss=0;
        for(auto& q:s.project.story.nodes)if(q.trigger==Trigger::Reach&&q.count==o->id)q.count=0;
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
    ui::TextDisabled("3D 组件");
    for(int i:{1,2,3,4,5,6,7,0})if((!s.project.space.adventure||(i!=2&&i!=7))&&ui::MenuItem(roles[i]))spaceAdd(i);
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
            go(Op::Create,int(sh));if(auto* e=s.selected())e->ui=true;
        }
    }
    ui::EndDisabled();
}
void App::spaceTree(){
    auto& p=s.project;
    ui::SetNextItemWidth(std::max(66.f,ui::GetContentRegionAvail().x-44*scale));
    ui::InputTextWithHint("##filter","搜索对象或组件",&treeQuery);ui::SameLine();
    if(ui::Button("+",{34*scale,0}))ui::OpenPopup("add3");
    if(ui::BeginPopup("add3")){spaceTools();ui::EndPopup();}
    ui::Spacing();
    ui::BeginDisabled(s.running);
    if(ui::Selectable((p.sceneName+"###world").c_str(),!object3D&&!s.selection))select3D(0);
    ui::SetItemTooltip("编辑关卡、环境与相机");
    if(ui::Button(ui::GetContentRegionAvail().x<265*scale?"环境":"环境 / 相机"))select3D(0);
    if(p.space.terrain.valid()){ui::SameLine();if(ui::Button("造景"))openSet=true;}
    if(p.space.adventure){ui::SameLine();if(ui::Button("地形")){select3D(0);sculpt=true;tool=0;library.focusLandscape=true;revealPanel(Properties);}}
    if(ui::GetContentRegionAvail().x>206*scale)ui::SameLine();
    if(ui::Button("逻辑图"))revealPanel(GraphView);
    if(ui::Button("三维预制体",{-1,0}))openPrefab3D=true;
    ui::Separator();
    auto row=[&](Object3D& o){
        if(o.name.find(treeQuery)==std::string::npos&&std::string_view(roles[int(o.role)]).find(treeQuery)==std::string::npos)return;
        ui::PushID(o.id);
        bool visible=o.visible;
        if(ui::Checkbox("##show",&visible)){
            if(visible&&o.role==R::Player&&hasPilot(p.space,o.id))s.say(L"已有启用中的玩家",true);
            else{s.mark();o.visible=visible;}
        }
        ui::SameLine(0,7*scale);
        auto at=ui::GetCursorScreenPos();
        auto* d=ui::GetWindowDrawList();
        if(ui::Selectable("##node",object3D==o.id||group3D.contains(o.id),ImGuiSelectableFlags_AllowDoubleClick,{0,ui::GetFrameHeight()})){
            chooseProp(o.id,ui::GetIO().KeyCtrl);if(ui::IsMouseDoubleClicked(0))spaceOp(Op::Center);
        }
        if(ui::IsItemHovered())ui::SetTooltip("%s    /    %s   #%d",o.name.c_str(),roles[int(o.role)],o.id);
        auto y=at.y+ui::GetFrameHeight()*.5f;
        float x=at.x+9*scale,b=5*scale;
        ImVec2 diamond[]{{x-b,y},{x,y-b},{x+b,y},{x,y+b}};
        d->AddConvexPolyFilled(diamond,4,tint(o.color));
        d->AddText({x+13*scale,y-ui::GetFontSize()*.5f},ui::GetColorU32(visible?ImGuiCol_Text:ImGuiCol_TextDisabled),o.name.c_str());
        ui::PopID();
    };
    for(int group:{0,1,2}){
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

void App::spaceInspector(){
    auto& p=s.project;auto& m=p.space;
    if(s.running){
        auto& w=s.game.world();
        auto* scene=p.scene(w.sceneId);
        if(!scene)return;
        ui::TextColored({.44f,.93f,.78f,1},"LIVE    /    %s",scene->sceneName.c_str());
        ui::SeparatorText("运行实例");
        ui::Text("得分    %d / %d      用时    %.2f s",w.score,scene->goal,w.totalTime);
        ui::Text("逻辑事件    %u       粒子    %zu",w.graph.sequence,w.space.sparks.size());
        if(w.space.adventure){
            auto& f=w.expedition;
            ui::Text("生命    %d      守卫    %d / %d",w.lives,f.kills,f.enemies);
            ui::Text("活动箱体   %d    A* 规划   %d 次",f.rigids,f.paths);
            ui::TextColored({.61f,.86f,1,1},"GPU 蒙皮 %u    贴图 %u    灯 %u",c.skinnedInstances(),c.texturedDraws(),c.activeLights());
            ui::Checkbox("绘制 AI 路径    F8",&debugPhysics);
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
        ui::AlignTextToFramePadding();ui::TextUnformatted(label);ui::SameLine(81*scale);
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
    auto section=[](const char* label){ui::Spacing();return ui::CollapsingHeader(label,ImGuiTreeNodeFlags_DefaultOpen);};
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
        ui::TextColored({.41f,.75f,1,1},"3D    /    %s    #%d",roles[int(o->role)],o->id);
        name(o->name);
        if(m.frontier.enabled&&o->role==R::Decor){
            toggle("随分区加载",o->streamed);
            ui::SetItemTooltip("仅加载附近分区的装饰和独占贴图。大型地标建议常驻。");
        }
        if(section("变换    Transform")){
            vec("位置",o->pos,.05f,-1000000.f,1000000.f);vec("旋转",o->rotation,1);vec("尺寸",o->size,.02f,.01f,1000);
            if(m.coordinates.enabled&&ui::TreeNode("绝对坐标   /   64 bit")){
                auto point=m.absolute(o->pos);
                if(editPoint(point)){
                    auto local=m.local(point);
                    if(std::max({std::abs(local.x),std::abs(local.y),std::abs(local.z)})<=1000000.f){
                        s.mark();o->pos=local;
                    }else s.say(L"超出本区可编辑范围，请在环境中调整世界锚点",true);
                }
                ui::TreePop();
            }
            if(ui::Button("聚焦    F"))spaceOp(Op::Center);
            if(m.terrain.valid()){
                ui::SameLine();if(ui::Button("贴地")){s.mark();o->pos.y=m.terrain.height(o->pos.x,o->pos.z)+.5f*o->size.y+.01f;}
            }
            ui::SameLine();if(ui::Button("重置旋转")){s.mark();o->rotation={};}
        }
        if(m.adventure&&o->role==R::Enemy&&section("行为树    Behavior Tree")){
            ui::TextColored({.54f,.8f,.96f,1},"优先选择器     /     首个成功的分支");
            auto& tree=o->brain;
            if(ui::Button("巡逻哨兵")){s.mark();tree=sentryTree();}
            ui::SameLine();if(ui::Button("侧翼斥候")){s.mark();tree=sentryTree();tree[1].task=Task3D::Flank;}
            ui::SameLine();if(ui::Button("旧版")){s.mark();tree.clear();}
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
            }else ui::TextDisabled("使用 0.8 距离追击逻辑");
            if(tree.size()<16&&ui::Button("+ 添加条件与任务",{-1,0})){s.mark();tree.push_back({});}
        }
        if(section("网格与材质    Mesh")){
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
            ui::SameLine();if(ui::Button("解绑")){s.mark();o->liveSurface=0;}
        }
        if(o->role==R::Wall)toggle("显示墙体   /   关闭只参与碰撞",o->lightMarker);
        if(o->role==R::Light&&section("动态光源    Light")){
            ui::TextDisabled(o->cone>0?"聚光灯  /  旋转 X 俯仰，Y 偏航":"点光源  /  调大半角切换聚光灯");
            toggle("显示灯具模型",o->lightMarker);
            number("强度",o->intensity,.1f,0,500);number("半径 m",o->radius,.1f,.1f,250);
            number("半角",o->cone,.2f,0,89);number("脉动 Hz",o->pulse,.05f,0,20);
        }
        if(m.adventure&&o->role!=R::Light&&ui::CollapsingHeader("材质贴图    PBR Maps")){
            texture("基色",o->albedoMap);texture("法线",o->normalMap);texture("金属粗糙",o->metalRoughMap);
            texture("环境遮蔽",o->aoMap);texture("自发光",o->emissiveMap);number("平铺",o->uvScale,.05f,.01f,256);
            ui::TextDisabled("金属度用 B 通道，粗糙度用 G 通道");
        }
#include "detail_panel.inl"
        if(gltfName(o->mesh)&&section("骨骼与动作    Animation")){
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
                    ui::TextDisabled("状态优先级由受击、攻击与运动驱动");
                    if(ui::TreeNodeEx("动画状态机    Animator",ImGuiTreeNodeFlags_DefaultOpen)){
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
                        if(ui::Button("预览该动作")){
                            s.mark();o->clip=st.name.empty()?defaultClips[selected]:st.name;freeze=false;time=0;previewPose8=-1;
                        }
                        ui::PopID();ui::TreePop();
                    }
                }
            }
        }
        if(section("行为    Gameplay")){
            line("组件");int role=int(o->role);
            if(ui::Combo("##role",&role,roles,m.adventure?14:8)){
                if(o->prefab.instance&&!prefab3d::allowed(R(role)))s.say(L"先解包此预制体，再改为玩家或剧情对象",true);
                else if(R(role)==R::Player&&hasPilot(m,o->id))s.say(L"请先禁用当前玩家",true);
                else{s.mark();o->role=R(role);
                    if(m.adventure&&o->role==R::Enemy&&o->brain.empty())o->brain=sentryTree();
                }
            }
            if(o->role==R::Mover){vec("位移",o->travel);number("周期 s",o->period,.05f,.1f,120);}
            if(m.adventure&&(o->role==R::Player||o->role==R::Enemy)){
                ui::TextDisabled("胶囊控制器   /   直径 X   高度 Y");
                integer("生命",o->health,1,100000);integer("攻击力",o->damage,0,10000);
                number("攻击范围",o->reach,.05f,.1f,20);
                if(o->role==R::Enemy){number("追击速度",o->pace,.1f,0,30);number("感知距离",o->awareness,.2f,0,150);}
                else number("移动速度",m.speed,.1f,.1f,50);
                number("质量 kg",o->mass,.2f,.05f,5000);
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
        ui::TextColored({.41f,.75f,1,1},"3D    /    %zu 个对象",m.objects.size());
        name(p.sceneName);
        if(m.terrain.valid()&&ui::Button("场景制作   /   区域、路径与机位",{-1,0}))openSet=true;
        if(m.adventure&&section("渲染管线    Rendering")){
            ui::TextColored({.52f,.89f,.88f,1},"%s   /   %s",c.software()?"WARP":c.d3d12()?"D3D12":"D3D11",
                c.dxrSupported()?"DXR 设备可用":"此设备无 DXR");
            auto timing=c.gpuTiming();
            if(m.lighting.trace&&m.lighting.bounce&&m.lighting.enabled)
                ui::TextDisabled("探针求交    %s",c.dxrActive()?"DXR DispatchRays":c.computeRays()?"DX12 Compute":"Shader BVH");
            toggle("时域抗锯齿     TAA",m.temporal);
            ui::SetItemTooltip("抖动采样、深度重投影和历史裁剪。节能模式停用。");
            toggle("近景景深        镜头目标对焦",m.closeFocus);
            ui::SetItemTooltip("后处理与 TAA 开启时生效。聚焦镜头目标，4 米外淡出。");
            toggle("虚拟几何体     分簇加载",m.virtualGeometry);
            toggle("虚拟纹理        基色分页",m.virtualTextures);
            if(timing.temporalViews)ui::TextDisabled("时间历史    %u 帧",timing.historyFrames);
            if(timing.clusterResident||timing.virtualPages)
                ui::TextDisabled("驻留    %u 簇    %u 纹理页",timing.clusterResident,timing.virtualPages);
            if(m.marks.size()){
                ui::SeparatorText("观察机位    F7");
                for(size_t i=0;i<std::min<size_t>(6,m.marks.size());++i){
                    if(i%2)ui::SameLine();
                    ui::PushID(int(i));
                    float half=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x)*.5f;
                    if(ui::Button(m.marks[i].name.c_str(),{i%2?-1.f:std::max(half,60.f),0}))
                        recallView(int(i));
                    if(ui::IsItemHovered())ui::SetTooltip("定位至 %s，滚轮调距离，右键拖动环绕",m.marks[i].name.c_str());
                    ui::PopID();
                }
                ui::TextDisabled("导出后按 F7 进入机位观察");
            }
            if(p.asset("boulder_01.glb"))ui::TextDisabled("扫描资源    Poly Haven  /  CC0");
        }
        if(m.terrain.endless&&section("大世界坐标    World Origin")){
            auto& coord=m.coordinates;
            toggle("双精度世界 / 浮动原点",coord.enabled);
            if(coord.enabled){
                WorldPoint wp=coord.anchor;
                if(editPoint(wp)){
                    Coordinates next=coord;next.anchor=wp;
                    if(next.valid()){s.mark();coord=next;}
                    else s.say(L"锚点需在正负一千亿米以内",true);
                }
                ui::PushID("threshold");line("换点 m");int radius=coord.threshold;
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
        if(m.frontier.enabled&&section("大气与水体    Environment")){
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
        if(section("画面后处理    Post FX")){
            auto& fx=m.post;toggle("启用后处理",fx.enabled);
            if(fx.enabled){
                ui::SameLine();if(ui::SmallButton("复位")){s.mark();fx=PostFX{true};}
                number("泛光",fx.bloom,.01f,0,2);number("曝光 EV",fx.exposure,.01f,-2,2);
                number("对比度",fx.contrast,.005f,.5f,1.5f);number("饱和度",fx.saturation,.005f,0,2);
                number("暗角",fx.vignette,.005f,0,1);number("抗锯齿",fx.antialias,.005f,0,1);
            }
        }
        if(m.adventure&&m.terrain.valid()&&section("世界分区    World")){
            auto& cfg=m.frontier;auto& field=m.terrain;
            toggle("连续流送",cfg.enabled);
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
                    ui::SetItemTooltip("点击定位视口。青色为预读区域，黄色为收集品。");
                }
                ui::TextDisabled("点击地图定位    /    游戏中按住 M");
                bool daylight=m.theme==3;
                if(ui::Checkbox("昼夜循环",&daylight)){s.mark();m.theme=daylight?3:0;}
                ui::SetItemTooltip("游戏内 200 秒一天。读档后从原来的时间继续。");
            }
        }
        if(m.adventure&&section("场景脚本    Lua")){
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
            if(ui::Button("+ 新建持久脚本",{-1,0})&&closeScript()){
                Entity host;host.id=1;
                while(p.find(host.id))++host.id;
                host.name="手记 "+std::to_string(host.id);host.shape=Shape::Label;host.ui=true;
                host.x=-350;host.y=-65;host.w=212;host.h=16;
                s.mark();p.entities.push_back(host);
                int old=s.selection;s.selection=host.id;
                if(s.newScript())openScript(int(p.assets.size())-1);
                else p.entities.pop_back();
                s.selection=old;
            }
            ui::SetItemTooltip("fuya.state 保存脚本字段。首个启用脚本的 self.text 将显示在地图与手记栏。");
        }
        if(m.adventure&&library.focusLandscape)ui::SetNextItemOpen(true);
        if(m.adventure&&ui::CollapsingHeader("地形    Landscape",ImGuiTreeNodeFlags_DefaultOpen)){
            if(library.focusLandscape){ui::SetScrollHereY(.12f);library.focusLandscape=false;}
            auto& t = m.terrain;
            if(!t.valid()){
                ui::TextDisabled("Y 向上   /   原点居中");
                number("边长 m",newSpan,1,16,2048);
                if(ui::RadioButton("65",newResolution==65))newResolution=65;
                for(int size:{129,257}){ui::SameLine();if(ui::RadioButton(std::to_string(size).c_str(),newResolution==size))newResolution=size;}
                if(ui::Button("新建平地  +",{-1,0})){
                    s.mark();t.n=newResolution;t.span=newSpan;t.heights.assign(t.n*t.n,0);t.paint.assign(t.n*t.n,0);
                    m.fall=-124;sculpt=true;tool=0;
                }
            }else{
                ui::TextDisabled("%.0f x %.0f m     %d x %d     %.2f m",t.span,t.span,t.n,t.n,t.step());
                ui::Checkbox("启用笔刷",&sculpt);ui::SameLine();ui::Checkbox("对象随地面",&snapSurface);
                constexpr const char* stamps[]{"升高","降低","整平","平滑","铺路","草地","播种","清林","还原"};
                const float size=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x*2)/3;
                if(!m.frontier.enabled&&brush>=6){brush=0;sculpt=false;}
                for(int i=0;i<(m.frontier.enabled?9:6);++i){
                    if(i%3)ui::SameLine();
                    if(brush==i)ui::PushStyleColor(ImGuiCol_Button,IM_COL32(30,112,161,255));
                    const bool picked=ui::Button(stamps[i],{size,0});
                    if(brush==i)ui::PopStyleColor();
                    if(picked){brush=i;sculpt=true;tool=0;}
                }
                line("半径 m");ui::DragFloat("##radius",&brushSize,.12f,std::max(.25f,t.step()),80,"%.1f",ImGuiSliderFlags_AlwaysClamp);
                if(brush<6){line("强度");ui::DragFloat("##rate",&brushRate,.05f,.2f,25,"%.1f",ImGuiSliderFlags_AlwaysClamp);}
                else{
                    line("群落");ui::Combo("##flora",&floraKind,"青松林\0丹枫林\0雾蓝杉\0萤石花\0");
                    line("密度");ui::SliderInt("##pressure",&floraPressure,1,16,"%d / 16",ImGuiSliderFlags_AlwaysClamp);
                    ui::TextDisabled("避开路面、水域与营地   /   还原为自动分布");
                    if(!t.foliage.empty()&&ui::Button("移除植被手绘层",{-1,0})){s.mark();t.foliage.clear();}
                }
                if(brush==2)number("目标高程",plane,.1f,-120,120);
                if(ui::Button("全景")){orbit.target={0,0,0};orbit.pitch=61;orbit.distance=t.span*.97f;orbit.yaw=0;}
                ui::SameLine();if(ui::Button("出生点"))resetOrbit();
                ui::TextDisabled("左键绘制    Shift 反向    Ctrl+Z 撤销");
                texture("草地贴图",t.grass);texture("路面贴图",t.rock);
                if(ui::Button("移除地形")){s.mark();m.coordinates.enabled=false;m.frontier.enabled=false;if(m.theme==3)m.theme=0;t={};sculpt=sculptStroke=false;}
            }
        }
        if(section("关卡流程    Scene")){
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
            int goal=p.goal;line("目标分");
            if(ui::DragInt("##goal",&goal,.1f,0,99999,"%d",ImGuiSliderFlags_AlwaysClamp)){mark();p.goal=goal;}
            target("胜利",p.onWin);target("失败",p.onLose);toggle("显示关卡 HUD",p.hud);
            if(ui::Button("编辑逻辑图"))revealPanel(GraphView);
            ui::SameLine();if(ui::Button("切换关卡"))revealPanel(Scenes);
        }
        if(section("透视相机    Camera")){
            auto& cam=m.camera;
            toggle("跟随玩家",cam.follow);vec(cam.follow?"跟随偏移":"目标点",cam.target);
            number("偏航",cam.yaw,.4f,-360,360);number("俯仰",cam.pitch,.3f,-89,89);
            number("距离",cam.distance,.1f,.5f,500);number("视野",cam.fov,.2f,15,110);
            if(ui::Button("对齐到当前视角")){
                s.mark();cam=orbit;cam.distance=std::min(cam.distance,500.f);cam.follow=false;
            }
            ui::SameLine();if(ui::Button("预览"))revealPanel(GameView);
        }
        if(section("光照与天空    Lighting")){
            line("天空");int idx=m.theme;
            if(ui::Combo("##sky",&idx,m.frontier.enabled?"云海\0日落\0星夜\0昼夜循环\0":"云海\0日落\0星夜\0")){s.mark();m.theme=idx;}
            vec("光源方向",m.sun,.01f,-1,1);number("强度",m.light,.01f,0,6);
        }
        if(section("运动    Motion")){
            number("速度",m.speed,.1f,.1f,50);number("重力",m.gravity,.1f,1,120);
            number("跳跃",m.jump,.1f,0,50);number("坠落线",m.fall,.1f,-10000,10000);
            ui::TextDisabled("逻辑图中的冲量会覆盖跳跃初值");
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
}
void App::spaceView(){
    auto& p=s.project;auto& m=p.space;
    if(lastScene3D!=p.sceneId)resetOrbit();
    if(object3D&&!m.find(object3D))select3D(0);
    ui::SetCursorPosX(8*scale);ui::SetCursorPosY(ui::GetCursorPosY()+7*scale);
    float width=ui::GetContentRegionAvail().x;
    bool compact=width<665*scale;
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,4*scale});
    auto button=[&](const char* label,bool highlight){
        if(highlight)ui::PushStyleColor(ImGuiCol_Button,IM_COL32(37,88,144,255));
        bool result=ui::Button(label);
        if(highlight)ui::PopStyleColor();
        return result;
    };
    for(int t=0;t<4;++t){
        const char* actions[]{"移动","旋转","缩放","平移"};
        const char* keys[]{"W","E","R","Q"};
        if(button(compact?keys[t]:actions[t],tool==t&&!sculpt)){tool=t;sculpt=false;}
        ui::SetItemTooltip("%s   %s",actions[t],keys[t]);ui::SameLine(0,t==3?11*scale:3*scale);
    }
    if(button("吸附",grid))grid=!grid;
    ui::SetItemTooltip("平移与缩放 0.25 m，旋转 15 度");ui::SameLine();
    if(ui::Button("复位"))resetOrbit();
    if(width>390*scale){
        ui::SameLine();if(ui::Button("相机")){
            orbit=m.camera;
            if(orbit.follow)for(auto& o:m.objects)if(o.role==R::Player&&o.visible){orbit.target=orbit.target+o.pos;break;}
        }
        ui::SameLine();if(ui::Button("添加 +"))ui::OpenPopup("add");
        if(ui::BeginPopup("add")){spaceTools();ui::EndPopup();}
    }
    if(m.adventure&&width>505*scale){
        ui::SameLine();if(button("地形",sculpt)){
            bool activate=!sculpt;select3D(0);sculpt=activate;tool=0;
            if(activate){library.focusLandscape=true;revealPanel(Properties);}
        }
    }
    if(m.frontier.enabled&&width>685*scale){
        ui::SameLine();if(button("植被",sculpt&&brush>=6)){
            select3D(0);sculpt=true;brush=6;brushSize=std::max(brushSize,12.f);
            tool=0;library.focusLandscape=true;revealPanel(Properties);
        }
    }
    if(m.adventure&&width>575*scale){ui::SameLine();if(button("导航",navDebug))navDebug=!navDebug;}
    if(m.terrain.valid()&&width>735*scale){ui::SameLine();if(button("造景",openSet))openSet=true;}
    if(width>836*scale){
        ui::SameLine();if(button("材质图",false)){revealPanel(Materials);library.expandSurface=true;}
    }
    if(width>965*scale){
        ui::SameLine();ui::TextDisabled("   透视    /    %s",p.sceneName.c_str());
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
    if(active&&(ui::IsMouseDown(2)||(ui::IsMouseDown(0)&&tool==3&&!sculpt))){
        Lens panLens(orbit,b);
        orbit.target=orbit.target+(panLens.right*(-io.MouseDelta.x)+panLens.up*io.MouseDelta.y)*(orbit.distance/panLens.focus);
    }
    Lens lens(orbit,b);
    if(m.terrain.valid())brushSize=std::max(brushSize,m.terrain.step());
    V3 brushHit{};
    bool drawing=sculpt&&m.terrain.valid()&&!s.running;
    bool inside=drawing&&hover&&b.hit({mousePos.x,mousePos.y})&&hitTerrain(m.terrain,lens.eye,lens.ray(mousePos),brushHit);
    if(!active||!ui::IsMouseDown(0))sculptStroke=false;
    if(inside&&active&&ui::IsMouseDown(0)){
        if(io.KeyAlt)plane=brushHit.y;
        else brushTerrain(brushHit,io.DeltaTime,io.KeyShift);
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
            }else s.say(L"将 OBJ、GLB 或 glTF 模型拖入 3D 视图",true);
        }
        ui::EndDragDropTarget();
    }
    auto* obj=m.find(object3D);
    ImVec2 center{},ends[3]{};
    bool gizmo=obj&&tool!=3&&!s.running&&lens.screen(obj->pos,center);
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
    if(!s.running&&!drawing&&clicked&&tool!=3){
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
        if(!moved){s.mark();moved=true;}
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
    if(inside){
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
    if(!compact){
        auto hint=drawing?"左键 绘制    Shift 反向    Alt 采样高度    中键 平移":"右键 环绕     中键 平移     滚轮 缩放     F 聚焦";
        auto ext=ui::CalcTextSize(hint);
        d->AddRectFilled({b.x+12,b.y+b.h-42*scale},{b.x+34+ext.x,b.y+b.h-10*scale},IM_COL32(11,26,42,185),6);
        d->AddText({b.x+23,b.y+b.h-26*scale-ext.y/2},IM_COL32(237,244,255,255),hint);
    }
    d->PopClipRect();
}
} // namespace studio
