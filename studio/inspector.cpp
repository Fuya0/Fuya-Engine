#include "inspector.hpp"
#include "editor.hpp"
#include "imgui.h"
#include "imgui_stdlib.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <shellapi.h>

namespace studio {
namespace {
namespace ui = ImGui;
constexpr ImVec4 accent{.36f,.66f,1,.99f}, mint{.32f,.85f,.73f,1}, muted{.62f,.69f,.78f,1};
constexpr ImU32 blue=IM_COL32(103,177,255,255), cyan=IM_COL32(75,213,188,255),
    amber=IM_COL32(255,180,100,255), lilac=IM_COL32(178,151,253,255);
constexpr auto clampInput=ImGuiSliderFlags_AlwaysClamp;
constexpr const char* shapes[]{"方块","圆球","星星","飞船","文字","图片","宝石","刺球","面板","按钮"};
constexpr const char* materials[]{"纯色","拉丝合金","等离子","反应堆","能量玻璃"};
constexpr const char* motions[]{"关闭","浮动","旋转","脉冲","横移","关键帧"};
constexpr const char* effects[]{"关闭","火花","火焰","烟雾"};
constexpr const char* modes[]{"关闭","静态","动态"};
constexpr const char* roles[]{"普通","弹射器","爆炸物"};

float width(){return std::max(1.f,ui::GetContentRegionAvail().x);}
float gap(){return ui::GetStyle().ItemSpacing.x;}
float part(int n){return std::max(1.f,(width()+gap())/float(n)-gap());}

enum class Icon { Move, Paint, Body, Blast, Sparks, Asset, Action, Clock, Level, Camera };

// Small vector glyphs keep the headers legible with just the system text font.
void glyph(Icon type,ImVec2 c,float r){
    auto d=ui::GetWindowDrawList();
    const auto color=type==Icon::Blast||type==Icon::Sparks?amber:
                     type==Icon::Paint||type==Icon::Clock?lilac:
                     type==Icon::Body||type==Icon::Action?cyan:blue;
    const auto at=[&](float x,float y){return ImVec2(c.x+x*r,c.y+y*r);};
    const auto line=[&](float x,float y,float xx,float yy){
        d->AddLine(at(x,y),at(xx,yy),color,1.5f);
    };
    switch(type){
    case Icon::Move:
        line(-1,0,1,0);line(0,-1,0,1);
        for(float i:{1.f,-1.f}) for(float j:{1.f,-1.f}){
            line(i,0,.61f*i,.35f*j);line(0,i,.35f*j,.61f*i);
        }break;
    case Icon::Level:case Icon::Body:
        for(float i:{1.f,-1.f}){
            line(0,-1,.9f*i,-.5f);line(.9f*i,-.5f,0,0);
            line(.9f*i,-.5f,.9f*i,.5f);line(.9f*i,.5f,0,1);
        }
        line(0,0,0,1);break;
    case Icon::Camera:
        d->AddRect(at(-1,-.6f),at(.3f,.6f),color,1,0,1.4f);
        line(.3f,-.16f,1,-.57f);line(1,-.57f,1,.57f);line(1,.57f,.3f,.16f);break;
    case Icon::Paint:
        d->AddCircle(c,r,color,24,1.5f);
        d->AddCircleFilled(at(-.28f,-.3f),.3f*r,color);break;
    case Icon::Clock:
        d->AddCircle(c,r,color,24,1.5f);line(0,0,0,-.6f);line(0,0,.5f,.3f);break;
    case Icon::Asset:case Icon::Action:
        line(-1,0,-.45f,-.6f);line(-1,0,-.45f,.6f);line(1,0,.45f,-.6f);
        line(1,0,.45f,.6f);line(-.21f,.91f,.21f,-.91f);break;
    case Icon::Sparks:case Icon::Blast:
        for(float i:{1.f,-1.f}){
            line(i,0,.6f*i,0);line(0,i,0,.6f*i);
            for(float j:{1.f,-1.f})line(.75f*i,.75f*j,.45f*i,.45f*j);
        }
        d->AddCircleFilled(c,r*.28f,color);break;
    }
}

bool card(const char* title,Icon icon,bool open=true,
          const std::function<void()>& remove={}){
    bool present=true;
    ui::PushID(title);
    ui::PushStyleColor(ImGuiCol_Header,ImVec4(.16f,.20f,.26f,1));
    ui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4(.21f,.28f,.38f,1));
    ui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4(.20f,.32f,.49f,1));
    const int flags=open?ImGuiTreeNodeFlags_DefaultOpen:0;
    const bool expanded=remove?ui::CollapsingHeader("##component",&present,flags):
                               ui::CollapsingHeader("##component",flags);
    ui::PopStyleColor(3);
    const auto lo=ui::GetItemRectMin(),hi=ui::GetItemRectMax();
    if(ui::IsItemVisible()){
        const float fs=ui::GetFontSize(),x=lo.x+2.95f*fs,y=(lo.y+hi.y-fs)*.5f;
        auto draw=ui::GetWindowDrawList();
        glyph(icon,{x-.88f*fs,y+.5f*fs},.42f*fs);
        float end=hi.x-(remove?1.9f:.65f)*fs;
        if(x<end){
            draw->PushClipRect({x,lo.y},{end,hi.y},true);
            draw->AddText({x,y},ui::GetColorU32(ImGuiCol_Text),title);
            draw->PopClipRect();
        }
    }
    if(remove)ui::SetItemTooltip("点击 × 移除组件");
    ui::PopID();
    if(!present){remove();return false;}
    return expanded;
}

void label(const char* name){
    const float col=4.55f*ui::GetFontSize();
    const float x=ui::GetCursorPosX(),w=width();
    ui::AlignTextToFramePadding();
    ui::TextColored(muted,"%s",name);
    if(w>col+4*ui::GetFontSize())ui::SameLine(x+col);
}

// Keep one undo record for an entire drag or typing gesture, and none on focus.
bool editing(Session& s,bool changed){
    const auto key=ui::GetItemID()^ui::GetID("##inspectorGesture");
    auto storage=ui::GetStateStorage();
    const int frame=ui::GetFrameCount();
    if(ui::IsItemActivated())storage->SetInt(key,-1);
    if(changed&&storage->GetInt(key,-1)<frame-1)s.mark();
    if(changed||storage->GetInt(key,-1)==frame-1)
        storage->SetInt(key,ui::IsItemActive()?frame:-1);
    return changed;
}

bool real(Session& s,const char* labelText,float& value,float speed,float lo,float hi,
          const char* format="%.2f",bool slider=false){
    label(labelText);
    ui::PushID(labelText);
    float v=value;
    bool changed=slider?ui::SliderFloat("##v",&v,lo,hi,format,clampInput):
                        ui::DragFloat("##v",&v,speed,lo,hi,format,clampInput);
    changed=editing(s,changed&&std::isfinite(v)&&v!=value);
    if(changed)value=v;
    ui::PopID();
    return changed;
}

bool whole(Session& s,const char* name,int& value,int max){
    label(name);ui::PushID(name);
    int v=value;
    bool changed=editing(s,ui::DragInt("##int",&v,1,0,max,"%d",clampInput)&&v!=value);
    if(changed)value=v;
    ui::PopID();return changed;
}

bool pairField(Session& s,const char* name,float& x,float& y,float lo,float hi,
               const char* fx="X  %.1f",const char* fy="Y  %.1f"){
    label(name);ui::PushID(name);
    const float w=part(2);
    bool changed=false;
    for(int i:{0,1}){
        if(i)ui::SameLine();
        ui::SetNextItemWidth(w);
        auto& v=i?y:x;float f=v;
        if(editing(s,ui::DragFloat(i?"##y":"##x",&f,.5f,lo,hi,i?fy:fx,clampInput)&&
                   std::isfinite(f)&&f!=v)){v=f;changed=true;}
        const auto a=ui::GetItemRectMin(),b=ui::GetItemRectMax();
        ui::GetWindowDrawList()->AddLine({a.x+2,a.y+4},{a.x+2,b.y-4},
            i?cyan:IM_COL32(255,132,139,255),2);
    }
    ui::PopID();
    return changed;
}

void textEntry(Session& s,const char* id,std::string& value,bool allowEmpty=false){
    std::string v=value;
    if(editing(s,ui::InputText(id,&v)&&v!=value&&
            (allowEmpty||!v.empty())&&wide(v).size()<=(allowEmpty?320u:60u)))value=std::move(v);
    ui::SetItemTooltip("%s",value.c_str());
}

void tint(Session& s,const char* name,unsigned& value){
    label(name);ui::PushID(name);
    float v[]{((value>>16)&255)/255.f,((value>>8)&255)/255.f,(value&255)/255.f};
    if(editing(s,ui::ColorEdit3("##tint",v,ImGuiColorEditFlags_DisplayHex|ImGuiColorEditFlags_NoOptions))){
        auto channel=[](float x){return unsigned(std::clamp(x,0.f,1.f)*255+.5f);};
        value=(channel(v[0])<<16)|(channel(v[1])<<8)|channel(v[2]);
    }
    ui::PopID();
}

template<size_t N>
int chooseIndex(const char* name,int current,const char* const (&items)[N]){
    label(name);ui::PushID(name);
    const bool changed=ui::Combo("##mode",&current,items,int(N));
    ui::PopID();return changed?current:-1;
}

void route(Session& s,const char* name,int& target){
    label(name);ui::PushID(name);
    auto* scene=s.project.scene(target);
    if(ui::BeginCombo("##scene",scene?scene->sceneName.c_str():"无跳转")){
        auto item=[&](int id,const char* caption){
            ui::PushID(id);
            if(ui::Selectable(caption,target==id)&&id!=target){s.mark();target=id;}
            ui::PopID();
        };
        item(0,"无跳转");
        for(const Scene* entry:s.orderedScenes())item(entry->sceneId,entry->sceneName.c_str());
        ui::EndCombo();
    }
    ui::PopID();
}

bool toggle(Session& s,const char* name,bool& value){
    bool b=value;
    if(!ui::Checkbox(name,&b))return false;
    s.mark();value=b;return true;
}

void drop(App& a,int kind=-1){
    if(!ui::BeginDragDropTarget())return;
    if(auto payload=ui::AcceptDragDropPayload("FUYA_ASSET");payload&&payload->DataSize==sizeof(int)){
        const int index=*static_cast<const int*>(payload->Data);
        const auto& items=a.s.project.assets;
        if(index>=0&&index<int(items.size())){
            auto type=items[index].kind;
            if(kind!=-1&&kind!=int(type))a.s.say(L"拖入的资源类型与此槽位不符",true);
            else a.go(Op::Bind,index);
        }
    }
    ui::EndDragDropTarget();
}

void assetSlot(App& a,const char* name,Kind kind,const std::string& key){
    auto& assets=a.s.project.assets;
    label(name);
    ui::PushID(name);
    const bool held=!key.empty();
    if(held)ui::SetNextItemWidth(std::max(1.f,width()-ui::GetFrameHeight()-gap()));
    if(ui::BeginCombo("##asset",held?key.c_str():"拖入或选择")){
        bool any=false;
        for(int n=0;n<int(assets.size());++n)if(assets[n].kind==kind){
            ui::PushID(n);any=true;
            if(ui::Selectable(assets[n].name.c_str(),assets[n].name==key))a.go(Op::Bind,n);
            ui::PopID();
        }
        if(!any)ui::TextDisabled("项目中暂无此类资源");
        ui::EndCombo();
    }
    drop(a,int(kind));
    if(held){
        ui::SameLine();
        if(ui::Button("×",{-1,0}))a.go(Op::Unbind,int(kind));
        ui::SetItemTooltip("解除绑定，保留资源文件");
    }
    ui::PopID();
}

void scenePanel(App& a){
    auto& s=a.s;auto& p=s.project;
    if(card("场景设置",Icon::Level)){
        label("游戏标题");textEntry(s,"##gameTitle",p.title);
        label("场景名称");
        if(ui::Button((p.sceneName+"###rename").c_str(),{-1,0}))a.go(Op::SceneRename);
        ui::SetItemTooltip("重命名场景");
        label("画布");ui::Text("%d × %d px",p.width,p.height);
        if(p.entry==p.sceneId)ui::TextColored(mint,"游戏入口场景");
        else if(ui::Button("设为游戏入口",{-1,0}))a.go(Op::Entry);
        tint(s,"背景颜色",p.background);
        if(toggle(s,"工业废墟",p.industrial)&&p.industrial){p.stars=false;p.cinematic=false;p.hud=true;}
        ui::SameLine();
        if(toggle(s,"星空",p.stars)){p.industrial=false;if(!p.stars)p.cinematic=false;}
        ui::SameLine();
        if(toggle(s,"星环",p.cinematic)&&p.cinematic){p.stars=true;p.industrial=false;}
        toggle(s,"显示游戏信息栏",p.hud);
    }
    if(card("摄像机",Icon::Camera)){
        pairField(s,"中心",p.camX,p.camY,-65535,65535);
        real(s,"缩放",p.zoom,.01f,1,4,"%.2f ×",true);
        toggle(s,"跟随首个玩家",p.follow);
        if(ui::Button("重置摄像机",{-1,0})){
            s.mark();p.zoom=1;p.follow=false;p.camX=p.width*.5f;p.camY=p.height*.5f;
        }
    }
    if(card("场景物理",Icon::Body)){
        real(s,"重力",p.acceleration,1,-5000,5000,"%.1f px/s²");
        whole(s,"弹数",p.ammo,999);
        ui::SetItemTooltip("设为 0 时弹药不限");
    }
    if(card("关卡流程",Icon::Action)){
        if(whole(s,"目标分数",p.goal,65535))p.hud=true;
        if(whole(s,"初始生命",p.lives,65535))p.hud=true;
        route(s,"胜利跳转",p.onWin);route(s,"失败跳转",p.onLose);
        for(auto& e:p.entities)if(e.shape==Shape::Button&&e.target){
            ui::PushID(e.id);
            if(auto* dest=p.scene(e.target)){
                const auto link=e.text+"  →  "+dest->sceneName+"###button";
                if(ui::Button(link.c_str(),{-1,0})){
                    a.go(Op::SceneSelect,e.target);
                    ui::PopID();break;
                }
            }
            ui::PopID();
        }
    }
}

void controls(App& a,Entity& e){
    auto& s=a.s;
    if(e.rigid!=Rigid::Off||screenSpace(e))return;
    if(!(e.body||e.collider||e.control||e.hazard||e.pickup||e.bounce))return;
    if(!card("角色与碰撞",Icon::Action,true,[&]{
        s.mark();e.body=e.bounce=e.control=e.collider=e.pickup=e.hazard=false;
    }))return;
    if(toggle(s,"玩家控制",e.control)&&e.control){e.collider=true;e.pickup=e.hazard=false;}
    ui::SameLine();toggle(s,"碰撞体",e.collider);
    if(toggle(s,"拾取物",e.pickup)&&e.pickup){e.collider=true;e.hazard=e.control=false;}
    ui::SameLine();
    if(toggle(s,"危险物",e.hazard)&&e.hazard){e.collider=true;e.control=e.pickup=false;}
    if(toggle(s,"运动体",e.body)&&!e.body)e.bounce=false;
    ui::SameLine();
    if(toggle(s,"边界反弹",e.bounce)&&e.bounce)e.body=true;
    if(e.control)real(s,"移动速度",e.speed,1,0,65535,"%.1f");
    if(e.body){
        pairField(s,"初速度",e.vx,e.vy,-65535,65535);
        real(s,"重力",e.gravity,1,-65535,65535,"%.1f");
    }
}

void physics(App& a,Entity& e){
    auto& s=a.s;
    if(e.rigid==Rigid::Off||screenSpace(e))return;
    if(card("二维刚体",Icon::Body,true,[&]{a.go(Op::BodyMode,0);})){
        int mode=chooseIndex("类型",int(e.rigid),modes);
        if(e.parent&&e.rigid==Rigid::Dynamic)ui::SetItemTooltip("动态刚体在运行时独立运动");
        if(mode>=0)a.go(Op::BodyMode,mode);
        if(e.rigid==Rigid::Off)return;
        if(e.rigid==Rigid::Dynamic){
            real(s,"质量",e.mass,.02f,.05f,1000);
        }
        real(s,"摩擦",e.friction,.01f,0,2,"%.2f",true);
        real(s,"回弹",e.restitution,.01f,0,1,"%.2f",true);
        if(e.rigid==Rigid::Dynamic&&ui::TreeNode("初速度与重力")){
            pairField(s,"初速度",e.vx,e.vy,-65535,65535);
            real(s,"角速度",e.spin,1,-3600,3600,"%.1f °/s");
            real(s,"附加重力",e.gravity,1,-65535,65535,"%.1f");
            ui::TreePop();
        }
        int role=chooseIndex("角色",e.launcher?1:e.explosive?2:0,roles);
        if(role>=0)a.go(Op::Role,role);
    }
    if(e.explosive&&card("爆炸物",Icon::Blast,true,[&]{a.go(Op::Role,0);})){
        real(s,"作用半径",e.radius,1,1,4096,"%.1f px");
        real(s,"冲量",e.blast,2,0,5000,"%.1f");
        real(s,"引爆阈值",e.threshold,1,1,5000,"%.1f px/s");
        ui::SetItemTooltip("碰撞速度超过阈值时引爆");
        whole(s,"粒子数",e.burst,512);
    }
    if(e.launcher&&card("弹射器",Icon::Blast,true,[&]{a.go(Op::Role,0);})){
        real(s,"弹力",e.launchPower,.05f,1,30,"%.2f",true);
        whole(s,"场景弹数",s.project.ammo,999);
        ui::SetItemTooltip("设为 0 时弹药不限");
    }
}

void shaderProgram(App& a,Entity& e){
    // Single transient draft for this modal. Never write uncompiled code into the project.
    static std::string draft;
    label("着色器");
    if(ui::Button("编辑 HLSL",{-1,0})){
        draft=e.shader.empty()?"color":e.shader;
        a.feedback.clear();ui::OpenPopup("像素着色器###inspector_shader");
    }
    ui::SetItemTooltip("%s",e.shader.empty()?"当前使用内置表达式":"当前使用自定义表达式");
    ui::SetNextWindowSize({std::max(200.f,std::min(540.f,ui::GetMainViewport()->Size.x-44)),0},ImGuiCond_Appearing);
    if(ui::BeginPopupModal("像素着色器###inspector_shader",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        ui::TextColored(accent,"HLSL 颜色表达式");
        ui::TextDisabled("color  tint  uv  time  emission  roughness");
        ui::InputTextMultiline("##expression",&draft,{-1,ui::GetFontSize()*5});
        ui::TextDisabled("%d / 192 ASCII",int(draft.size()));
        if(!a.feedback.empty()){
            ui::PushStyleColor(ImGuiCol_Text,a.shaderError?ImVec4(1,.51f,.4f,1):mint);
            ui::TextWrapped("%s",utf8(a.feedback).c_str());ui::PopStyleColor();
        }
        const float w=part(4);
        if(ui::Button("编译并应用",{w,0})&&a.applyShader(draft))ui::CloseCurrentPopup();
        ui::SameLine();
        if(ui::Button("脉冲示例",{w,0}))draft="color * (0.85 + 0.15 * sin(time * 5 + uv.x * 8))";
        ui::SameLine();
        if(ui::Button("恢复默认",{w,0})&&a.applyShader(""))ui::CloseCurrentPopup();
        ui::SameLine();
        if(ui::Button("取消",{-1,0})||ui::IsKeyPressed(ImGuiKey_Escape))ui::CloseCurrentPopup();
        ui::EndPopup();
    }
}

void renderer(App& a,Entity& e){
    auto& s=a.s;
    if(!card("渲染器",Icon::Paint))return;
    auto linked=[&]{return e.parent||std::any_of(s.project.entities.begin(),s.project.entities.end(),
            [&](const Entity& child){return child.parent==e.id;});};
    auto layerOK=[&](bool screen){
        if(screenSpace(e)==screen)return true;
        if(linked())return s.say(L"请先解除父子关系，再切换屏幕与世界坐标",true);
        if(e.rigid!=Rigid::Off)return s.say(L"请先移除刚体，再切换为屏幕 UI",true);
        return true;
    };
    if(int idx=chooseIndex("形状",int(e.shape),shapes);idx>=0){
        auto shape=Shape(idx);
        if(e.launcher)s.say(L"请先取消弹射器角色",true);
        else if(layerOK(e.ui||shape==Shape::Button||shape==Shape::Panel)){
            s.mark();e.shape=shape;e.target=0;e.resetRun=false;
            if(shape==Shape::Button&&e.text.empty())e.text="开始游戏";
            if(shape==Shape::Label&&e.text.empty())e.text="Fuya";
        }
    }
    tint(s,"颜色",e.color);
    if(!screenSpace(e)&&(e.shape==Shape::Ball||e.shape==Shape::Box)){
        label("材质");
        int selected=int(e.surface);
        if(void* srv=a.swatch(selected)){
            const float side=ui::GetFrameHeight();
            ui::Image(reinterpret_cast<ImTextureID>(srv),{side,side});
            ui::SameLine();
        }
        if(ui::Combo("##material",&selected,materials,5))a.go(Op::Paint,selected);
        if(e.surface!=Surface::Flat){
            real(s,"粗糙度",e.roughness,.01f,0,1,"%.2f",true);
            real(s,"发光",e.emission,.01f,0,4,"%.2f",true);
            shaderProgram(a,e);
        }
    }
    if(e.shape==Shape::Label||e.shape==Shape::Panel||e.shape==Shape::Button){
        label("文本");textEntry(s,"##text",e.text,true);
        ui::TextDisabled("{score}   {time}   {scene}   {lives}");
    }
    if(e.shape==Shape::Button){
        route(s,"点击跳转",e.target);
        toggle(s,"重置得分与计时",e.resetRun);
    }else if(e.shape!=Shape::Panel){
        bool flag=e.ui;
        if(ui::Checkbox("屏幕 UI",&flag)&&layerOK(flag)){s.mark();e.ui=flag;}
    }
}

void particles(App& a,Entity& e){
    auto& s=a.s;
    if(e.emitter==Emitter::Off||screenSpace(e))return;
    if(!card("粒子发射器",Icon::Sparks,true,[&]{a.go(Op::PresetFx,0);}))return;
    if(int i=chooseIndex("效果",int(e.emitter),effects);i>=0)a.go(Op::PresetFx,i);
    if(e.emitter==Emitter::Off)return;
    tint(s,"粒子颜色",e.particleColor);
    real(s,"发射速率",e.rate,1,0,1000,"%.1f /s");
    real(s,"寿命",e.lifetime,.01f,.05f,10,"%.2f s");
    real(s,"散射",e.spread,1,0,5000,"%.1f");
    if(!e.explosive)whole(s,"粒子数",e.burst,512);
}

void animation(App& a,Entity& e){
    if(e.motion==Motion::None)return;
    if(!card("动画",Icon::Clock,true,[&]{a.go(Op::MotionType,0);}))return;
    if(int i=chooseIndex("轨道",int(e.motion),motions);i>=0)a.go(Op::MotionType,i);
    if(e.motion==Motion::None)return;
    if(e.motion!=Motion::Keys)real(a.s,"幅度",e.amount,.1f,-3600,3600);
    if(real(a.s,"周期",e.period,.01f,.1f,120,"%.2f s"))a.stopPreview();
    if(ui::Button("打开动画时间轴",{-1,0}))a.revealPanel(Timeline);
}

void addComponent(App& a,Entity& e){
    const bool world=!screenSpace(e),simple=world&&e.rigid==Rigid::Off;
    if(ui::BeginPopup("components")){
        auto add=[&](const char* name,bool can,Op command,int index){
            if(ui::MenuItem(name,nullptr,false,can))a.go(command,index);
        };
        ui::TextDisabled("物理与运动");
        add("动态刚体",simple,Op::BodyMode,2);
        add("静态刚体",simple,Op::BodyMode,1);
        add("弹射器",world&&!e.launcher&&!a.hasLauncher(),Op::Role,1);
        add("爆炸物",world&&!e.explosive,Op::Role,2);
        if(simple&&(e.control||e.body||e.collider||e.pickup||e.hazard))
            ui::TextDisabled("添加刚体会替换简易运动和触发器");
        if(ui::BeginMenu("运动与触发器",simple)){
            add("运动体",!e.body,Op::Toggle,Body);
            add("玩家控制",!e.control,Op::Toggle,Control);
            add("碰撞体",!e.collider,Op::Toggle,Collider);
            add("拾取物",!e.pickup,Op::Toggle,Pickup);
            add("危险物",!e.hazard,Op::Toggle,Hazard);
            ui::EndMenu();
        }
        ui::Separator();ui::TextDisabled("外观与行为");
        if(ui::BeginMenu("粒子发射器",world&&e.emitter==Emitter::Off)){
            for(int i=1;i<=3;++i)add(effects[i],true,Op::PresetFx,i);
            ui::EndMenu();
        }
        if(ui::BeginMenu("材质",world&&(e.shape==Shape::Ball||e.shape==Shape::Box))){
            for(int i=1;i<=4;++i)add(materials[i],int(e.surface)!=i,Op::Paint,i);
            ui::EndMenu();
        }
        if(ui::BeginMenu("动画轨道",e.motion==Motion::None)){
            for(int i=1;i<=5;++i)add(motions[i],true,Op::MotionType,i);
            ui::EndMenu();
        }
        add("新建 Lua 脚本",e.script.empty(),Op::NewScript,0);
        auto link=[&](const char* name,Kind kind){
            if(!ui::BeginMenu(name))return;
            const auto& list=a.s.project.assets;
            bool any=false;
            for(int i=0;i<int(list.size());++i)if(list[i].kind==kind){
                any=true;ui::PushID(i);add(list[i].name.c_str(),true,Op::Bind,i);ui::PopID();
            }
            if(!any)ui::TextDisabled("请先导入资源");
            ui::EndMenu();
        };
        link("绑定音效",Kind::Audio);link("绑定脚本",Kind::Lua);
        ui::EndPopup();
    }
}

void transform(App& a,Entity& e){
    if(!card("变换",Icon::Move))return;
    auto& s=a.s;
    if(const auto* parent=s.project.find(e.parent)){
        label("父对象");
        if(ui::Button((parent->name+"###parent").c_str(),{std::max(1.f,width()-ui::GetFrameHeight()-gap()),0}))
            a.go(Op::Select,e.parent);
        ui::SetItemTooltip("选择父对象");
        ui::SameLine();
        if(ui::Button("×##parent",{-1,0}))s.reparent(e.id,0);
        ui::SetItemTooltip("移至场景根节点");
    }
    float x=e.x,y=e.y,w=e.w,h=e.h,r=e.angle;
    bool changed=pairField(s,"位置",x,y,-65535,65535);
    changed|=pairField(s,"尺寸",w,h,1,65535,"W  %.1f","H  %.1f");
    changed|=real(s,"旋转",r,.5f,-65535,65535,"%.1f °");
    if(changed){
        if(e.launcher)w=h=(w==e.w?h:w);
        s.transform(e.id,x,y,w,h,r);
    }
}

void objectPanel(App& a,Entity& e){
    auto& s=a.s;
    const float h=ui::GetFrameHeight();
    const bool widePanel=width()>ui::GetFontSize()*13;
    toggle(s,"##visible",e.visible);
    ui::SetItemTooltip("切换可见性");
    ui::SameLine();
    if(widePanel)ui::SetNextItemWidth(std::max(1.f,width()-4.f*ui::GetFontSize()));
    textEntry(s,"##object",e.name);
    drop(a);
    if(widePanel){ui::SameLine();ui::TextColored(muted,"#%03d",e.id);}
    if(!a.extras.empty())ui::TextColored(accent,"多选 · 仅编辑主对象");
    ui::PushStyleColor(ImGuiCol_Button,ImVec4(.15f,.28f,.46f,1));
    ui::PushStyleColor(ImGuiCol_Text,ImVec4(.67f,.83f,1,1));
    if(ui::Button("基础属性",{part(2),h}))ui::OpenPopup("components");
    ui::PopStyleColor(2);
    ui::SameLine();
    if(ui::Button("场景设置",{-1,h}))a.go(Op::Select,0);
    if(!s.selected())return;
    addComponent(a,e);
    if(!a.s.project.space.enabled)a.componentEntry(false,e.id);
    if(e.prefab&&card("预制体实例",Icon::Level,false)){
        if(ui::Button("同步到全部实例",{-1,0}))a.go(Op::SyncPrefab);
        ui::SetItemTooltip("用当前实例更新预制体及所有场景中的关联实例");
        if(ui::Button("还原实例",{part(2),0}))a.go(Op::RevertPrefab);
        ui::SetItemTooltip("从预制体恢复当前实例的组件");
        ui::SameLine();
        if(ui::Button("解除关联",{-1,0}))a.go(Op::Detach);
        ui::SetItemTooltip("保留当前对象，停止同步预制体");
    }
    transform(a,e);
    if(s.selection!=e.id)return;
    physics(a,e);controls(a,e);renderer(a,e);particles(a,e);animation(a,e);
    if(card("资源与脚本",Icon::Asset)){
        assetSlot(a,"图像",Kind::Image,e.image);
        assetSlot(a,"音效",Kind::Audio,e.sound);
        if(!e.sound.empty()&&ui::Button("试听音效",{-1,0}))a.go(Op::Music);
        assetSlot(a,"脚本",Kind::Lua,e.script);
        if(e.script.empty()){
            if(ui::Button("新建 Lua 脚本",{-1,0}))a.go(Op::NewScript);
        }else if(ui::Button("编辑脚本",{-1,0}))a.go(Op::EditScript,-1);
    }
    if(!e.prefab&&ui::Button("保存为预制体",{-1,0}))a.go(Op::MakePrefab);
}

void livePanel(App& a){
    const auto& s=a.s;
    const auto& w=s.game.world();
    auto sc=s.project.scene(w.sceneId);
    ui::TextColored(mint,"%s",s.paused?"已暂停":"运行中");
    auto metric=[](const char* name,const std::string& value){
        label(name);ui::AlignTextToFramePadding();ui::TextUnformatted(value.c_str());
    };
    if(card("当前场景",Icon::Level)){
        if(sc)metric("场景",sc->sceneName);
        metric("得分",std::format("{}    /    累计 {}",w.score,w.totalScore));
        metric("耗时",std::format("{:.2f} s",w.totalTime));
        metric("生命",std::to_string(w.lives));
        if(sc&&sc->industrial){
            metric("发射",std::to_string(w.shots));metric("引爆",std::to_string(w.detonations));
        }
        if(sc)metric("镜头",std::format("{}   {:.2f} ×",sc->follow?"跟随":"固定",sc->zoom));
    }
    int pendingScript=-1;
    if(w.sceneId==s.project.sceneId)for(const auto& item:w.entities)if(item.id==s.selection){
        if(card("对象状态",Icon::Move)){
            metric("对象",item.name);
            metric("可见",item.visible?"是":"否");
            metric("位置",std::format("{:.1f},  {:.1f}",item.x,item.y));
            metric("速度",std::format("{:.1f},  {:.1f}",item.vx,item.vy));
            metric("旋转",std::format("{:.1f} °",item.angle));
            if(!item.script.empty()&&ui::Button("编辑 Lua 脚本",{-1,0}))a.go(Op::EditScript,-1);
        }
        if(!item.behaviors.empty()&&card("运行组件",Icon::Action))
            drawLiveComponents(a,item.id,pendingScript);
        break;
    }
    if(pendingScript>=0){a.openScript(pendingScript);return;}
    if(card("物理世界",Icon::Body)){
        metric("刚体",std::to_string(std::count_if(w.entities.begin(),w.entities.end(),
            [](const Entity& item){return item.visible&&item.rigid!=Rigid::Off;})));
        metric("接触点",std::to_string(w.contacts.size()));
        metric("粒子",std::to_string(w.particles.size()));
        bool debug=a.debugPhysics;
        if(ui::Checkbox("碰撞调试",&debug))a.go(Op::OverlayPhysics);
        ui::SetItemTooltip("切换碰撞调试显示  F8");
        if(ui::Button("查看性能曲线",{-1,0}))a.revealPanel(Monitor);
    }
}
} // namespace

void drawLiveComponents(App& app,int owner,int& pendingScript){
    auto& session=app.s;
    auto& game=session.game;
    const auto& world=game.world();
    const auto* object=world.space.scripted?world.space.find(owner):nullptr;
    const std::vector<Component>* list=object?&object->behaviors:nullptr;
    if(!world.space.enabled)for(auto& entity:world.entities)if(entity.id==owner){list=&entity.behaviors;break;}
    if(!list)return;
    const bool blocked=game.history().pending>=0||world.phase!=Phase::Playing||game.logicPaused();
    for(const auto& part:game.components(owner)){
        size_t slot=part.handle.slot;
        auto& b=list->at(slot);
        const auto* description=describeComponent(part.kind);
        ImGui::PushID(int(slot));
        bool active=part.enabled;
        ImGui::BeginDisabled(!part.switchable||blocked);
        if(ImGui::Checkbox("##enabled",&active)){
            if(game.setEnabled(part.handle,active)!=SubmitResult::Queued)session.say(L"无法切换组件，检查运行状态",true);
            else if(session.paused)session.say(L"已排队，按 F10 单步或继续运行后生效");
        }
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",!part.switchable?"停止后在工程中修改":blocked?"请先完成回放或单步调试":"仅影响当前运行，下一个物理步生效");
        if(part.kind==ComponentKind::Logic){
            ImGui::SameLine();
            if(ImGui::SmallButton("追踪"))app.openLogic(world.space.enabled,owner,int(slot));
        }else if(part.kind==ComponentKind::Script){
            ImGui::SameLine();
            if(ImGui::SmallButton("编辑"))for(int i=0;i<int(session.project.assets.size());++i)
                if(session.project.assets[i].name==b.script){pendingScript=i;break;}
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(part.kind==ComponentKind::Script?b.script.c_str():description?description->label:"?");
        ImGui::PopID();
    }
}

void drawInspector(App& a){
    if(a.s.project.space.enabled&&(a.s.running||a.object3D||!a.s.selected())){a.spaceInspector();return;}
    auto& s=a.s;
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(6,5));
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(6,4));
    ui::PushItemWidth(-1);
    const auto last=ui::GetID("##previousSelection");
    auto state=ui::GetStateStorage();
    const int selected=s.running?-1:s.selection;
    if(state->GetInt(last,-2)!=selected){
        ui::SetScrollY(0);state->SetInt(last,selected);
    }
    ui::PushID(s.project.sceneId);ui::PushID(selected);
    if(s.running)livePanel(a);
    else if(auto e=s.selected())objectPanel(a,*e);
    else scenePanel(a);
    ui::PopID();ui::PopID();
    ui::PopItemWidth();
    ui::PopStyleVar(2);
}

namespace {
// The document is the source of progress. Hand-built objects, a recovered
// project and undo/redo all go through the same checks as the guide buttons.
struct FirstFlight {
    int pilot{},crystals{},mine{};
    bool rules{};
    explicit FirstFlight(const Scene& level){
        for(const auto& e:level.entities){
            if(!e.visible||screenSpace(e)||!e.collider)continue;
            if(e.control){
                if(e.speed>0&&e.rigid==Rigid::Off)pilot=e.id;
            }else if(e.pickup)++crystals;
            else if(e.hazard)mine=e.id;
        }
        rules=level.goal>0&&level.goal<=crystals&&level.lives>0&&level.hud;
    }
    int stage() const {return !pilot?0:crystals<3?1:!mine?2:!rules?3:4;}
};

int lessonChoice(const char* title,const char* choices){
    auto* state=ui::GetStateStorage();
    const auto id=ui::GetID(title);
    int selected=state->GetInt(id);
    ui::TextColored(muted,"%s",title);
    ui::SetNextItemWidth(-1);
    if(ui::Combo(("##"+std::string(title)).c_str(),&selected,choices))state->SetInt(id,selected);
    return selected;
}

// Only append objects. The player can freely edit the layout, and completing
// a step after deleting one object must not replace the other two.
void flightStep(App& app,const FirstFlight& flight,int step,int choice){
    auto& session=app.s;
    auto& p=session.project;
    const int needed=step==0?1:step==1?3-flight.crystals:step==2?5:0;
    if(p.entities.size()+needed>4096){session.say(L"当前场景的对象数量已达上限",true);return;}
    constexpr const char* edits[]{"添加玩家飞船","布置星核","布置危险物","设置收集目标与生命值"};
    session.mark(edits[step]);
    app.stopPreview();app.extras.clear();app.stale=true;app.treeQuery.clear();
    app.guidePlayed=app.guideDone=false;
    const float unit=std::min(p.width/960.f,p.height/540.f);
    int id=1;
    auto add=[&](Shape shape,const std::string& name,float x,float y,float size,unsigned color)->Entity&{
        while(p.find(id))++id;
        auto& obj=p.entities.emplace_back();
        obj.id=id++;obj.name=name;obj.shape=shape;obj.color=color;
        obj.x=p.width*x/960.f;obj.y=p.height*y/540.f;
        obj.w=obj.h=size*unit;obj.collider=true;
        session.selection=obj.id;
        return obj;
    };
    if(step==0){
        constexpr unsigned palettes[]{0x54f5dc,0xff9e48,0x79baff};
        auto& ship=add(Shape::Ship,"逐潮号",130,270,56,palettes[choice]);
        ship.angle=90;ship.control=true;ship.speed=320*unit;
    }else if(step==1){
        // Prefer vacant slots when the user supplied or removed a pickup.
        constexpr float x[]{320,558,810};
        constexpr float lanes[][3]{{251,292,258},{185,350,230}};
        bool used[3]{};
        for(int n=0;n<needed;++n){
            int best=-1;float clearance=-1;
            for(int j=0;j<3;++j)if(!used[j]){
                float distance=1e7f;
                for(const auto& e:p.entities)if(e.visible&&e.collider&&!screenSpace(e))
                    distance=std::min(distance,std::hypot(e.x-p.width*x[j]/960.f,e.y-p.height*lanes[choice][j]/540.f));
                if(distance>clearance){clearance=distance;best=j;}
            }
            used[best]=true;
        }
        for(int j=0;j<3;++j)if(used[j]){
            auto& gem=add(Shape::Gem,std::format("星核 {}",j+1),x[j],lanes[choice][j],44,0xffce59);
            gem.pickup=true;gem.motion=Motion::Bob;gem.amount=8*unit;gem.period=1.5f+.23f*j;
        }
    }else if(step==2){
        constexpr Vec2 posts[]{{130,135},{328,394},{490,137},{710,382},{844,122}};
        int index=0;
        for(auto at:posts){
            auto& mine=add(Shape::Spikes,std::format("脉冲雷 {}",++index),at.x,at.y,54,0xff506c);
            mine.hazard=true;mine.motion=choice?Motion::Spin:Motion::Bob;
            mine.amount=choice?360.f:24*unit;mine.period=2.55f+.38f*index;
        }
    }else{
        p.goal=flight.crystals;p.lives=choice?3:1;
        p.stars=p.cinematic=p.hud=true;
        session.selection=flight.pilot;
    }
    session.say(L"已"+wide(edits[step]));
    app.revealPanel(SceneView);
}
} // namespace

void App::starterGuide(){
    guideButtons.fill({});
    auto& p=s.project;
    if(p.space.enabled||p.industrial||!p.scenes.empty()||p.entry!=p.sceneId){
        ui::TextColored(accent,"星潮航线");
        ui::TextWrapped("在空白 2D 项目中制作收集游戏，学习角色、碰撞和导出。");
        ui::BeginDisabled(s.running);
        if(ui::Button("新建空白 2D 项目",{-1,0}))go(Op::New);
        ui::EndDisabled();
        return;
    }
    const FirstFlight flight(p);
    const int stageNow=flight.stage();
    if(s.dirty||s.exported.empty())guideDone=false;
    const int step=stageNow<4?stageNow:guideDone?6:guidePlayed?5:4;
    constexpr const char* lessons[]{"创建玩家","布置星核","添加危险物","设置胜负","试玩关卡","导出游戏"};
    const auto doc=utf8(s.document.wstring());
    ui::PushID(doc.c_str());
    const auto page=ui::GetID("##lesson");
    auto* state=ui::GetStateStorage();
    const int active=s.running?7:step;
    if(state->GetInt(page,-1)!=active){state->SetInt(page,active);ui::SetScrollY(0);}
    auto action=[&](int slot,const char* caption){
        ui::PushID(slot);
        ui::PushStyleColor(ImGuiCol_Button,ImVec4(.14f,.38f,.72f,1));
        ui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(.19f,.47f,.85f,1));
        ui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(.11f,.31f,.64f,1));
        bool clicked=ui::Button(caption,{-1,ui::GetFrameHeight()+8*scale});
        const auto at=ui::GetItemRectMin(),size=ui::GetItemRectSize();
        guideButtons[slot]={at.x,at.y,size.x,size.y};
        ui::PopStyleColor(3);ui::PopID();
        return clicked;
    };
    ui::TextColored(accent,"星潮航线");
    if(width()>165*scale){ui::SameLine(width()-53*scale);ui::TextDisabled("%d / 6",step);}
    ui::PushStyleColor(ImGuiCol_PlotHistogram,mint);
    ui::ProgressBar(step/6.f,{-1,5*scale},"");
    ui::PopStyleColor();
    ui::Spacing();
    if(s.running){
        const auto& world=s.game.world();
        const char* status=world.phase==Phase::Won?"收集成功":world.phase==Phase::Lost?"生命耗尽":s.paused?"已暂停":"试玩中";
        ui::TextColored(mint,"%s",status);
        ui::Text("星核  %d / %d    生命  %d",world.score,p.goal,world.lives);
        ui::TextWrapped("用方向键或 WASD 移动，碰到红色脉冲雷会损失生命。按 R 重试。");
        if(action(7,"停止试玩"))go(Op::Stop);
    }else if(step<4){
        ui::Text("%02d   %s",step+1,lessons[step]);
        int option=0;
        if(step==0){
            ui::TextWrapped("让飞船收集三颗星核。飞船自带玩家控制和碰撞体，在检查器里可以调整移动速度。");
            option=lessonChoice("飞船配色","薄荷绿\0落日橙\0冰湖蓝\0");
        }else if(step==1){
            ui::TextWrapped("每颗星核值 1 分。选好路线后，可以在场景里拖动星核调整难度。");
            option=lessonChoice("航线","直航 · 入门\0折返 · 挑战\0");
        }else if(step==2){
            ui::TextWrapped("用红色脉冲雷划出危险区。每枚雷都开启了碰撞体和危险物组件。");
            option=lessonChoice("脉冲雷动画","上下浮动\0原地旋转\0");
        }else{
            ui::TextWrapped("收集全部 %d 颗星核即可获胜，生命耗尽则失败。同时启用星空背景和计分显示。",flight.crystals);
            option=lessonChoice("初始生命","1 条\0" "3 条\0");
        }
        ui::Spacing();
        const std::string caption=step==0?"添加玩家飞船":step==1?std::format("添加 {} 颗星核",3-flight.crystals):
            step==2?"添加 5 枚脉冲雷":"应用规则和星空背景";
        if(action(step,caption.c_str()))flightStep(*this,flight,step,option);
        if(ui::TreeNode("手动制作方法")){
            constexpr const char* manual[]{
                "在「创建」菜单添加飞船，拖到画布左侧。检查器的「角色与碰撞」里应开启玩家控制和碰撞体。",
                "用「创建」添加宝石，拖到飞行路线上。Ctrl+D 复制后拖到新位置，放满三颗。",
                "用「创建」添加刺球，把它拖离飞船出生点。可在检查器的「动画」中设置浮动。",
                "在层级树点「场景设置」。在「关卡流程」里把目标分数设为星核数，初始生命设为 1。勾选「显示游戏信息栏」。"
            };
            ui::TextWrapped("%s",manual[step]);
            ui::TreePop();
        }
    }else if(step==4){
        ui::Text("05   试玩关卡");
        ui::TextWrapped("用方向键或 WASD 收集星核。碰一次红色脉冲雷，检查生命是否减少。");
        if(action(4,"运行项目")){
            go(Op::Play);
            guidePlayed=s.running;
        }
    }else if(step==5){
        ui::Text("06   导出游戏");
        ui::TextWrapped("保存项目并生成可独立运行的 Windows 游戏。");
        ui::TextColored(muted,"导出位置");
        ui::TextWrapped("%s",utf8((s.document.parent_path()/L"Build"/(s.document.stem().wstring()+L".exe")).wstring()).c_str());
        if(action(5,"导出 EXE"))go(Op::Export);
    }else{
        ui::TextColored(mint,"游戏已导出");
        ui::TextWrapped("%s",utf8(s.exported.filename().wstring()).c_str());
        if(action(6,"打开导出目录"))go(Op::BuildFolder);
        if(ui::Button("运行导出的 EXE",{-1,0})){
            const auto directory=s.exported.parent_path();
            if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",s.exported.c_str(),nullptr,directory.c_str(),SW_SHOWNORMAL))<=32)
                s.say(L"无法启动已导出的游戏，请检查文件是否仍在导出目录",true);
        }
    }
    ui::Spacing();ui::Separator();ui::Spacing();
    for(int i=0;i<6;++i){
        const bool currentStep=i==(s.running?4:step);
        const bool done=i<step&&!currentStep;
        auto origin=ui::GetCursorScreenPos();
        auto* draw=ui::GetWindowDrawList();
        float r=.42f*ui::GetFontSize();
        auto point=[&](float x,float y){return ImVec2(origin.x+r*(1+x),origin.y+r*(1.2f+y));};
        if(done){
            draw->AddCircleFilled(point(0,0),r,cyan);
            draw->AddLine(point(-.54f,0),point(-.11f,.4f),IM_COL32(10,32,45,255),1.5f*scale);
            draw->AddLine(point(-.11f,.4f),point(.55f,-.45f),IM_COL32(10,32,45,255),1.5f*scale);
        }else{
            draw->AddCircle(point(0,0),r*.8f,currentStep?blue:IM_COL32(96,113,137,255),16,1.5f*scale);
            if(currentStep)draw->AddCircleFilled(point(0,0),.36f*r,blue);
        }
        ui::Dummy({r*2,r*2.5f});ui::SameLine();
        ui::TextColored(currentStep?accent:done?mint:muted,"%s",lessons[i]);
    }
    if(step>=5&&!s.running){
        ui::Spacing();
        if(ui::Button("再次试玩",{-1,0}))go(Op::Play);
    }
    ui::PopID();
}

} // namespace studio
