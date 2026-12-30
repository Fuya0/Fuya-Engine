#include "editor.hpp"
#include "fuya/gltf.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace studio {
namespace {
namespace ui=ImGui;
constexpr ImVec4 accent{.38f,.66f,1,1},mint{.32f,.85f,.73f,1},muted{.61f,.70f,.8f,1};
constexpr ImU32 blue=IM_COL32(87,164,255,255),green=IM_COL32(85,220,188,255),
    grey=IM_COL32(143,161,182,255),white=IM_COL32(222,233,246,255);
constexpr const char* clips[]{"无动画","浮动","旋转","脉冲","横移","关键帧"};
float avail(){return std::max(1.f,ui::GetContentRegionAvail().x);}
float slot(int count){return std::max(1.f,(avail()+ui::GetStyle().ItemSpacing.x)/count-ui::GetStyle().ItemSpacing.x);}
ImU32 rgb(unsigned n,int a=255){return IM_COL32((n>>16)&255,(n>>8)&255,n&255,a);}

// Cheap, live schematic. No per-scene GPU texture or offscreen camera required.
void drawMiniature(const Scene& sc,int width,int height,ImVec2 origin,float size){
    auto draw=ui::GetWindowDrawList();
    const ImVec2 corner{origin.x+size*1.7f,origin.y+size};
    draw->AddRectFilled(origin,corner,rgb(sc.background),3);
    draw->PushClipRect(origin,corner,true);
    const float fit=std::min(size*1.7f/width,size/height);
    const float left=origin.x+(size*1.7f-fit*width)*.5f,top=origin.y+(size-fit*height)*.5f;
    for(auto& item:sc.entities){
        if(!item.visible)continue;
        const float x=left+item.x*fit,y=top+item.y*fit;
        const float hw=std::max(.8f,item.w*fit*.5f),hh=std::max(.8f,item.h*fit*.5f);
        if(item.shape==Shape::Ball||item.explosive)
            draw->AddCircleFilled({x,y},std::min(hw,hh),rgb(item.color),8);
        else draw->AddRectFilled({x-hw,y-hh},{x+hw,y+hh},rgb(item.color,210));
    }
    draw->PopClipRect();
    draw->AddRect(origin,corner,IM_COL32(175,204,245,54),3);
}

void sceneLink(App& a,const char* label,int& id){
    auto& s=a.s;auto& p=s.project;
    ui::PushID(label);ui::AlignTextToFramePadding();ui::TextColored(muted,"%s",label);ui::SameLine();
    auto scene=p.scene(id);
    float side=ui::GetFrameHeight();
    ui::SetNextItemWidth(std::max(1.f,avail()-side-ui::GetStyle().ItemSpacing.x));
    if(ui::BeginCombo("##target",scene?scene->sceneName.c_str():"无跳转")){
        auto choose=[&](const char* name,int target){
            ui::PushID(target);
            if(ui::Selectable(name,id==target)&&id!=target){s.mark();id=target;}
            ui::PopID();
        };
        choose("无跳转",0);
        for(auto* item:s.orderedScenes())choose(item->sceneName.c_str(),item->sceneId);
        ui::EndCombo();
    }
    ui::SameLine();ui::BeginDisabled(!id);
    if(ui::ArrowButton("##go",ImGuiDir_Right))a.go(Op::SceneSelect,id);
    ui::EndDisabled();
    ui::SetItemTooltip("打开目标场景");ui::PopID();
}

bool firstEdit(){
    const auto id=ui::GetItemID()^ui::GetID("##timelineGesture");
    auto* store=ui::GetStateStorage();
    const int frame=ui::GetFrameCount();
    const bool changed=ui::IsItemEdited();
    const bool first=ui::IsItemActivated()||store->GetInt(id,-1)<frame-1;
    if(changed||!first)store->SetInt(id,ui::IsItemActive()?frame:-1);
    return first;
}

Keyframe sample(const Entity& e,float t){
    if(e.motion==Motion::Keys)return sampleKeys(e.keys,t);
    float v=e.amount*std::sin(t*6.283185307f);
    Keyframe out{t};
    if(e.motion==Motion::Slide)out.dx=v;
    if(e.motion==Motion::Bob)out.dy=v;
    if(e.motion==Motion::Spin)out.angle=e.amount*t;
    if(e.motion==Motion::Pulse)out.scale=std::clamp(1+v*.01f,.05f,10.f);
    return out;
}

float value(const Keyframe& k,int track){
    return track<2?(track?k.dy:k.dx):(track==2?k.angle:k.scale);
}

void jump(App& a,const Entity& e,int direction){
    a.preview=false;
    const float t=std::clamp(a.previewAt/e.period,0.f,1.f);
    float target=direction<0?0.f:1.f;
    for(const auto& k:e.keys){
        if(direction<0&&k.t<t-.0001f)target=k.t;
        if(direction>0&&k.t>t+.0001f){target=k.t;break;}
    }
    a.previewAt=target*e.period;
}

void diamond(ImDrawList* d,float x,float y,float r,ImU32 color){
    d->AddQuadFilled({x-r,y},{x,y-r},{x+r,y},{x,y+r},color);
}

void trackEditor(App& a,Entity& e,float height){
    const float fs=ui::GetFontSize(),ruler=1.4f*fs;
    const float step=(height-ruler)/4.f;
    const auto origin=ui::GetCursorScreenPos();
    const float w=avail(),right=origin.x+w;
    const float labelWidth=std::clamp(.22f*w,4.3f*fs,8.6f*fs);
    const float left=origin.x+labelWidth;
    const float length=std::max(1.f,right-left-1.3f*fs);
    const bool keys=e.motion==Motion::Keys;
    const auto cursor=[&](){return std::clamp(a.previewAt/e.period,0.f,1.f);};
    const auto mouse=ui::GetMousePos();
    const float raw=std::clamp((mouse.x-left)/length,0.f,1.f);
    auto* storage=ui::GetStateStorage();
    const auto index=ui::GetID("##dragKey"),started=ui::GetID("##keyChanged");
    ui::InvisibleButton("##ruler",{w,height});
    if(ui::IsItemHovered())ui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if(ui::IsItemActivated()){
        a.preview=false;
        int pick=-1;
        float best=fs*.52f;
        if(keys&&!ui::GetIO().KeyShift)for(int i=0;i<int(e.keys.size());++i){
            float delta=std::abs(e.keys[i].t-raw)*length;
            if(delta<best){best=delta;pick=i;}
        }
        storage->SetInt(index,mouse.y>=origin.y+ruler?pick:-1);
        storage->SetBool(started,false);
        a.previewAt=(pick<0?raw:e.keys[pick].t)*e.period;
    }
    if(ui::IsItemActive()&&ui::IsMouseDragging(ImGuiMouseButton_Left,2.f)){
        int i=storage->GetInt(index,-1);
        if(keys&&i>=0&&i<int(e.keys.size())){
            const float lo=i?e.keys[i-1].t+.00012f:0;
            const float hi=i+1<int(e.keys.size())?e.keys[i+1].t-.00012f:1;
            if(lo<=hi){
                auto& k=e.keys[i];
                float at=std::clamp(raw,lo,hi);
                if(k.t!=at&&!storage->GetBool(started)){
                    a.s.mark();storage->SetBool(started,true);
                }
                k.t=at;a.previewAt=k.t*e.period;
            }
        }else a.previewAt=raw*e.period;
    }
    if(keys&&ui::IsItemHovered()&&ui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        a.s.keyframe(sample(e,cursor()));
    if(keys)ui::SetItemTooltip("双击添加关键帧，拖动菱形调整时间\n按住 Shift 关闭吸附");
    const float playhead=cursor();
    auto d=ui::GetWindowDrawList();
    d->PushClipRect(origin,{right,origin.y+height},true);
    d->AddRectFilled(origin,{right,origin.y+height},IM_COL32(21,26,34,255),4);
    d->AddText({origin.x+6,origin.y+2},blue,std::format("{:.2f} s",a.previewAt).c_str());
    const int major=std::clamp(int(length/(fs*4.5f)),2,12);
    for(int n=0;n<=major*5;++n){
        const float at=n/(major*5.f),x=left+length*at;
        if(n%5==0){
            auto name=std::format("{:.2f}",at*e.period);
            d->AddText({x-ui::CalcTextSize(name.c_str()).x*.5f,origin.y+1},grey,name.c_str());
            d->AddLine({x,origin.y+ruler-4},{x,origin.y+height},IM_COL32(136,163,196,47));
        }else d->AddLine({x,origin.y+ruler-3},{x,origin.y+ruler},grey);
    }
    constexpr const char* names[]{"位置 X","位置 Y","旋转","缩放"};
    constexpr ImU32 colors[]{IM_COL32(247,126,128,255),green,blue,IM_COL32(203,154,255,255)};
    std::array<Keyframe,129> points;
    for(int i=0;i<=128;++i)points[i]=sample(e,i/128.f);
    auto current=sample(e,playhead);
    for(int row=0;row<4;++row){
        const auto color=colors[row];
        const float y=origin.y+ruler+step*row,mid=y+step*.5f;
        if(!(row%2))d->AddRectFilled({origin.x,y},{right,y+step},IM_COL32(158,180,210,12));
        d->AddRectFilled({origin.x+4,y+4},{origin.x+7,y+step-4},color,1);
        d->AddText({origin.x+12,mid-fs*.5f},white,names[row]);
        if(labelWidth>=7.8f*fs){
            auto txt=std::format("{:.1f}",value(current,row));
            float end=left-12-ui::CalcTextSize(txt.c_str()).x;
            if(end>origin.x+4.f*fs)d->AddText({end,mid-fs*.5f},grey,txt.c_str());
        }
        float lo=value(points.front(),row),hi=lo;
        for(auto& key:points){lo=std::min(lo,value(key,row));hi=std::max(hi,value(key,row));}
        ImVec2 prev{};
        for(auto& k:points){
            const float rel=hi-lo>.00001f?(value(k,row)-lo)/(hi-lo)-.5f:0.f;
            const ImVec2 pos{left+k.t*length,mid-rel*step*.6f};
            if(k.t>0)d->AddLine(prev,pos,hi-lo>.00001f?color:IM_COL32(130,154,188,60),1.5f);
            prev=pos;
        }
        for(const auto& key:e.keys){
            const float x=left+key.t*length;
            diamond(d,x,mid,fs*.36f,IM_COL32(16,20,27,255));
            diamond(d,x,mid,fs*.28f,std::abs(playhead-key.t)<.0001f?white:color);
        }
    }
    const float x=left+length*playhead;
    d->AddLine({x,origin.y+ruler-4},{x,origin.y+height},blue,1.5f);
    d->AddTriangleFilled({x-5,origin.y+ruler-6},{x+5,origin.y+ruler-6},{x,origin.y+ruler+1},blue);
    d->PopClipRect();
}

void keySettings(App& a,Entity& e){
    const float fs=ui::GetFontSize();
    auto k=sample(e,std::clamp(a.previewAt/e.period,0.f,1.f));
    const bool exists=std::any_of(e.keys.begin(),e.keys.end(),[&](auto& x){return std::abs(k.t-x.t)<.0001f;});
    float w=avail();
    const bool separate=w<36*fs;
    const float spacing=ui::GetStyle().ItemSpacing.x;
    const float keyWidth=std::clamp((w-2*ui::GetFrameHeight()-3*spacing)*.5f,1.f,6.25f*fs);
    const bool compact=keyWidth<ui::CalcTextSize("添加关键帧").x+2*ui::GetStyle().FramePadding.x;
    const float button=ui::GetFrameHeight()*2+spacing*4+2*keyWidth;
    if(ui::ArrowButton("##prev",ImGuiDir_Left))jump(a,e,-1);
    ui::SetItemTooltip("上一个关键帧");ui::SameLine();
    if(ui::ArrowButton("##next",ImGuiDir_Right))jump(a,e,1);
    ui::SetItemTooltip("下一个关键帧");ui::SameLine();
    ui::BeginDisabled(exists||e.keys.size()>=64);
    if(ui::Button(compact?"添加":"添加关键帧",{keyWidth,0})){a.preview=false;a.s.keyframe(k);}
    ui::EndDisabled();ui::SetItemTooltip("在当前位置添加关键帧");
    ui::SameLine();ui::BeginDisabled(!exists);
    if(ui::Button(compact?"删除":"删除关键帧",{keyWidth,0})){a.preview=false;a.s.keyframe(k,true);}
    ui::EndDisabled();ui::SetItemTooltip("删除当前关键帧");
    const int rows=w<20*fs?2:4;
    float field=std::max(2.f,((separate?w:w-button)+4)/rows-ui::GetStyle().ItemSpacing.x);
    constexpr const char* fmt[]{"X   %.1f","Y   %.1f","%.1f °","%.2f ×"};
    constexpr const char* desc[]{"水平位移","竖直位移","相对角度","相对缩放"};
    float* values[]{&k.dx,&k.dy,&k.angle,&k.scale};
    for(int i=0;i<4;++i){
        if((!i&&!separate)||i%rows)ui::SameLine();
        ui::PushID(i);ui::SetNextItemWidth(field);
        const float limit=i<2?65535.f:3600.f;
        const bool changed=ui::DragFloat("##channel",values[i],i==3?.01f:.5f,
            i==3?.05f:-limit,i==3?10:limit,fmt[i],ImGuiSliderFlags_AlwaysClamp);
        bool first=firstEdit();
        if(changed&&std::isfinite(*values[i])){a.preview=false;a.s.keyframe(k,false,first);}
        ui::SetItemTooltip("%s，修改时写入关键帧",desc[i]);
        ui::PopID();
    }
}
} // namespace

void App::sceneList(){
    auto& project=s.project;
    const float fs=ui::GetFontSize(),h=ui::GetFrameHeight();
    const auto order=s.orderedScenes();
    ui::BeginDisabled(s.running);
    ui::AlignTextToFramePadding();
    ui::TextColored(muted,"场景   %02d",int(order.size()));ui::SameLine();
    if(ui::Button("新建场景",{-1,0})){go(Op::AddScene);ui::EndDisabled();return;}
    int selected=0;
    bool settings=false;
    const float listHeight=std::max(fs*6.f,ui::GetContentRegionAvail().y-6.9f*ui::GetFrameHeightWithSpacing());
    if(ui::BeginChild("##levels",{0,listHeight})){
        for(const Scene* sc:order){
            const bool active=sc->sceneId==(s.running?s.game.world().sceneId:project.sceneId);
            const bool entry=sc->sceneId==project.entry;
            ui::PushID(sc->sceneId);
            auto pos=ui::GetCursorScreenPos();const float w=avail(),row=fs*3.15f;
            if(ui::InvisibleButton("##select",{w,row})){
                selected=sc->sceneId;
                settings=active;
            }
            if(ui::IsItemHovered()&&ui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
                selected=sc->sceneId;settings=true;
            }
            ui::SetItemTooltip("%s\n双击打开场景设置",sc->sceneName.c_str());
            if(ui::IsItemVisible()){
                auto d=ui::GetWindowDrawList();
                const float top=pos.y+.4f*fs;
                d->AddRectFilled(pos,{pos.x+w,pos.y+row},
                    active?rgb(0x233d5d):ui::IsItemHovered()?rgb(0x293447):rgb(0x1b222c),4);
                if(active)d->AddRectFilled(pos,{pos.x+3,pos.y+row},blue,2);
                const bool thumb=w>9.6f*fs;
                if(thumb)drawMiniature(*sc,project.width,project.height,{pos.x+9,top},2.35f*fs);
                const float left=pos.x+(thumb?4.15f*fs+12:9);
                const float end=pos.x+w-5;
                if(left<end){
                    d->PushClipRect({left,pos.y},{end,pos.y+row},true);
                    d->AddText({left,top},active?IM_COL32(177,215,255,255):white,sc->sceneName.c_str());
                    auto meta=std::format("{}  ·  {} 个对象",entry?"入口":std::format("{:02}",sc->sceneId),sc->entities.size());
                    d->AddText({left,top+fs*1.27f},entry?green:grey,meta.c_str());
                    d->PopClipRect();
                }
            }
            ui::PopID();
        }
    }
    ui::EndChild();
    if(selected){
        go(Op::SceneSelect,selected);
        if(settings){go(Op::Select,0);revealPanel(Properties);}
    }
    const auto w=slot(3);
    if(ui::Button("复制",{w,h}))go(Op::SceneCopy);
    ui::SameLine();
    if(ui::Button("重命名",{w,h}))go(Op::SceneRename);
    ui::SameLine();ui::BeginDisabled(project.scenes.empty()||project.entry==project.sceneId);
    if(ui::Button("删除",{-1,h}))go(Op::SceneRemove);
    ui::EndDisabled();
    ui::BeginDisabled(project.entry==project.sceneId);
    if(ui::Button(project.entry==project.sceneId?"游戏入口场景":"设为游戏入口",{-1,h}))go(Op::Entry);
    ui::EndDisabled();
    if(ui::Button("场景设置",{-1,h})){go(Op::Select,0);revealPanel(Properties);}
    ui::SeparatorText("关卡跳转");
    sceneLink(*this,"胜利",project.onWin);
    sceneLink(*this,"失败",project.onLose);
    ui::EndDisabled();
}

#include "choreography.inl"
void App::animation(){
    if(s.project.space.enabled||(s.running&&s.game.world().space.enabled)){
        rigPanel(*this);return;
    }
    if(s.running){ui::TextColored(muted,"停止试玩后可编辑动画");return;}
    auto e=s.selected();
    const float fs=ui::GetFontSize();
    const float w=avail();
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(6,4));
    ui::SetNextItemWidth(std::min(9.f*fs,slot(2)));
    if(ui::BeginCombo("##animate",e?e->name.c_str():"选择对象")){
        for(auto& item:s.project.entities){
            ui::PushID(item.id);
            if(ui::Selectable(item.name.c_str(),item.id==s.selection)){
                go(Op::Select,item.id);e=s.selected();
            }
            ui::PopID();
        }
        ui::EndCombo();
    }
    if(!e){
        ui::TextColored(muted,"选择对象以编辑动画");
        ui::PopStyleVar();return;
    }
    ui::PushID(s.project.sceneId);ui::PushID(e->id);
    ui::SameLine();ui::SetNextItemWidth(std::min(avail(),7.f*fs));
    int type=int(e->motion);
    if(ui::Combo("##clip",&type,clips,6))go(Op::MotionType,type);
    if(e->motion==Motion::None){
        if(w>27*fs)ui::SameLine();
        if(ui::Button("创建关键帧轨道"))go(Op::MotionType,int(Motion::Keys));
        if(e->motion==Motion::None){
            ui::Spacing();
            ui::SeparatorText("动画预设");
            for(int i=1;i<5;++i){
                if(i!=1&&(w>20*fs||i%2==0))ui::SameLine();
                if(ui::Button(clips[i],{4.5f*fs,2.f*fs}))go(Op::MotionType,i);
            }
            ui::PopID();ui::PopID();ui::PopStyleVar();return;
        }
    }
    const bool keys=e->motion==Motion::Keys;
    if(w>23*fs)ui::SameLine();
    float seconds=e->period;
    ui::SetNextItemWidth(6*fs);
    const bool changed=ui::DragFloat("##seconds",&seconds,.01f,.1f,120,"%.2f s",ImGuiSliderFlags_AlwaysClamp);
    const bool durationStarted=firstEdit();
    if(changed&&std::isfinite(seconds)){
        if(durationStarted)s.mark();
        previewAt*=seconds/e->period;e->period=seconds;
    }
    ui::SetItemTooltip("动画周期");
    if(w>37*fs||(w<23*fs&&w>20*fs))ui::SameLine();
    if(ui::Button(preview?"暂停":"预览",{fs*3.55f,0})){preview=!preview;record=false;}
    ui::SameLine();
    if(ui::Button("重置",{fs*3.55f,0})){stopPreview();record=false;}
    ui::SetItemTooltip("停止预览并返回起点");
    ui::SameLine();
    if(keys){
        ui::PushStyleColor(ImGuiCol_Button,record?ImVec4(.65f,.21f,.23f,1):ImVec4(.29f,.18f,.23f,1));
        ui::PushStyleColor(ImGuiCol_Text,record?ImVec4(1,1,1,1):ImVec4(1,.63f,.63f,1));
        if(ui::Button(record?"录制中":"录制",{fs*4.6f,0})){record=!record;preview=false;}
        ui::PopStyleColor(2);
        ui::SetItemTooltip("拖动场景对象，将变换写入关键帧");
        if(w>44*fs){ui::SameLine();ui::TextColored(muted,"%d / 64",int(e->keys.size()));}
    }else{
        record=false;
        float amplitude=e->amount;
        ui::SetNextItemWidth(6*fs);
        const char* fmt=type==2?"%.1f °":type==3?"%.1f %%":"%.1f px";
        const bool edited=ui::DragFloat("##amount",&amplitude,.2f,-3600,3600,fmt,ImGuiSliderFlags_AlwaysClamp);
        const bool startEdit=firstEdit();
        if(edited&&std::isfinite(amplitude)){
            if(startEdit)s.mark();
            e->amount=amplitude;
        }
        ui::SetItemTooltip("动画幅度");
    }
    const float reserve=keys?ui::GetFrameHeightWithSpacing()*(w<36*fs?2.f:1.f):0.f;
    trackEditor(*this,*e,std::max(6.3f*fs,ui::GetContentRegionAvail().y-reserve));
    if(keys)keySettings(*this,*e);
    ui::PopID();ui::PopID();ui::PopStyleVar();
}
} // namespace studio
