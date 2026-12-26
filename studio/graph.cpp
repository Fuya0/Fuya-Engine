#include "editor.hpp"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace studio {
namespace {
namespace gui=ImGui;
using G=GraphOp;
constexpr float width=156,height=72;
constexpr ImU32 cyan=IM_COL32(89,186,255,255), mint=IM_COL32(80,229,181,255);
constexpr ImU32 amber=IM_COL32(255,192,101,255), rose=IM_COL32(255,122,147,255);
constexpr ImU32 ink=IM_COL32(232,239,252,255), muted=IM_COL32(180,197,218,255);
constexpr ImU32 panel=IM_COL32(33,42,56,255), ground=IM_COL32(18,23,32,255);
constexpr const char* titles[]{
    "进入关卡","按下跳跃","拾取物品","触碰传送门","触碰危险",
    "增加分数","设置分数","目标达成","比较分数","播放音效","跳跃冲量","输出消息",
    "胜利","失败","计数器增减","比较计数器"
};
static_assert(std::size(titles)==int(G::Count));

ImU32 accent(G op){
    if(graphSource(op))return cyan;
    if(graphBranch(op))return amber;
    if(op==G::Win)return mint;
    if(op==G::Lose)return rose;
    if(op==G::Sound||op==G::Message)return IM_COL32(183,155,255,255);
    return IM_COL32(100,219,222,255);
}

std::string summary(const GraphNode& n,int goal){
    if(graphSource(n.op))return n.next?"事件入口":"未接线";
    const auto val=std::to_string(int(n.value));
    switch(n.op){
        case G::AddScore: case G::AddCounter:return n.value>=0?"+ "+val:val;
        case G::SetScore:return "= "+val;
        case G::Goal:return "分数 >= "+std::to_string(goal);
        case G::Compare: case G::CounterTest:return ">= "+val;
        case G::Impulse:{char buf[32];std::snprintf(buf,sizeof buf,"Y   %.2f",n.value);return buf;}
        case G::Sound:return n.text.empty()?"选择 WAV":n.text;
        case G::Message:return n.text.empty()?"输入消息":n.text;
        default:return "结束关卡";
    }
}

struct CanvasTransform {
    ImVec2 origin{};
    float zoom{1};
    bool fit{true};

    void frame(const auto& graph,ImVec2 area,float scale,float w=width,float h=height){
        if(graph.nodes.empty()){
            zoom=scale;origin={(area.x-w*zoom)*.5f,(area.y-h*zoom)*.5f};return;
        }
        float lx=10000,ly=10000,hx=-10000,hy=-10000;
        for(auto& n:graph.nodes){
            lx=std::min(lx,n.x);ly=std::min(ly,n.y);
            hx=std::max(hx,n.x+w);hy=std::max(hy,n.y+h);
        }
        zoom=std::clamp(std::min((area.x-38*scale)/(hx-lx),(area.y-24*scale)/(hy-ly)),.18f*scale,1.2f*scale);
        origin={(area.x-(hx+lx)*zoom)*.5f,(area.y-(hy+ly)*zoom)*.5f};
    }
    ImVec2 local(ImVec2 point)const{return {(point.x-origin.x)/zoom,(point.y-origin.y)/zoom};}
    void rescale(float factor,ImVec2 center,float scale){
        const auto p=local(center);
        zoom=std::clamp(zoom*factor,.18f*scale,2.f*scale);
        origin={center.x-p.x*zoom,center.y-p.y*zoom};fit=false;
    }
};

int focusRequested{};

struct Diagram {
    fs::path document;
    int scene{};
    CanvasTransform view;
    int selection{},wire{},moving{};
    bool alternate{},pan{},moved{};
    ImVec2 offset{},insertion{};
    GraphState preview;
    int score{};
    std::string result;
    void clearTest(){preview={};score=0;result.clear();}
    void release(){moving=wire=0;pan=moved=false;}
};

struct Painter {
    ImDrawList* dl;
    ImVec2 zero;
    float z;
    int goal;
    const GraphState& trace;

    ImVec2 pos(const GraphNode& n,float x=0,float y=0)const{
        return {zero.x+(n.x+x)*z,zero.y+(n.y+y)*z};
    }
    ImVec2 out(const GraphNode& n,bool alt)const{return pos(n,width,graphBranch(n.op)?(alt?54.f:20.f):36.f);}
    ImVec2 in(const GraphNode& n)const{return pos(n,0,36);}
    void cable(ImVec2 a,ImVec2 b,ImU32 tint,bool live)const{
        const float d=std::clamp(std::abs(b.x-a.x)*.46f,24*z,125*z);
        const ImVec2 p{a.x+d,a.y},q{b.x-d,b.y};
        dl->AddBezierCubic(a,p,q,b,live?IM_COL32(80,229,181,55):ground,(live?9.f:5.f)*z);
        dl->AddBezierCubic(a,p,q,b,live?mint:tint,std::max(1.6f,(live?3.6f:2.6f)*z));
    }
    void links(const Graph& graph)const{
        for(auto& n:graph.nodes){
            auto path=std::find(trace.path.begin(),trace.path.end(),n.id);
            for(bool alt:{false,true}){
                int id=alt?n.other:n.next;
                if(!id)continue;
                if(auto* target=graph.find(id)){
                    bool live=path!=trace.path.end()&&path+1!=trace.path.end()&&*(path+1)==id;
                    cable(out(n,alt),in(*target),graphBranch(n.op)?(alt?rose:mint):IM_COL32(117,152,195,255),live);
                }
            }
        }
    }
    void port(ImVec2 p,ImU32 tint,bool connected,bool over)const{
        float r=std::max(3.f,(over?7.f:5.5f)*z);
        dl->AddCircleFilled(p,r+1.4f,ground);
        dl->AddCircleFilled(p,r,over?ink:tint);
        if(!over&&!connected)dl->AddCircleFilled(p,r*.62f,panel);
    }
    void card(const GraphNode& n,bool selected,bool over,int socket)const{
        const auto a=pos(n),b=pos(n,width,height);
        if(!gui::IsRectVisible(a,b))return;
        const bool live=std::find(trace.path.begin(),trace.path.end(),n.id)!=trace.path.end();
        const auto tint=accent(n.op);
        const bool branch=graphBranch(n.op);
        dl->AddRectFilled(pos(n,2,4),pos(n,width+2,height+4),IM_COL32(0,0,0,72),8*z);
        dl->AddRectFilled(a,b,live?IM_COL32(28,59,59,255):panel,7*z);
        dl->AddRectFilled(a,pos(n,width,34),(tint&0xffffffu)|0x23000000u,7*z,ImDrawFlags_RoundCornersTop);
        dl->AddRect(a,b,selected?ink:live?mint:over?tint:IM_COL32(67,84,108,255),7*z,0,selected||live?2.f:1.f);
        if(z>.31f){
            auto label=[&](float x,float y,float size,ImU32 col,const char* text){
                dl->AddText(gui::GetFont(),size*z,pos(n,x,y),col,text);
            };
            const auto badge=pos(n,16,17);
            if(branch)dl->AddQuadFilled(pos(n,16,10),pos(n,23,17),pos(n,16,24),pos(n,9,17),tint);
            else if(graphTerminal(n.op))dl->AddRectFilled(pos(n,11,12),pos(n,21,22),tint,1);
            else if(graphSource(n.op))dl->AddTriangleFilled(pos(n,12,10),pos(n,23,17),pos(n,12,24),tint);
            else dl->AddCircleFilled(badge,5*z,tint);
            label(30,8,18,ink,titles[int(n.op)]);
            dl->PushClipRect(pos(n,11,35),pos(n,branch?126.f:145.f,height),true);
            label(13,43,16,live?mint:muted,summary(n,goal).c_str());
            dl->PopClipRect();
            if(branch){label(130,11,16,mint,"是");label(130,45,16,rose,"否");}
        }
        if(!graphSource(n.op))port(in(n),muted,false,socket==1);
        if(!graphTerminal(n.op))port(out(n,false),branch?mint:tint,n.next!=0,socket==2);
        if(branch)port(out(n,true),rose,n.other!=0,socket==3);
    }
};

void parameterEditor(Session& session,Diagram& d,const GraphNode& node){
    GraphNode edit=node;
    const bool integer=node.op==G::Compare||node.op==G::AddScore||node.op==G::SetScore||
                       node.op==G::AddCounter||node.op==G::CounterTest;
    if(!integer&&node.op!=G::Impulse&&node.op!=G::Sound&&node.op!=G::Message)return;
    gui::SetNextItemWidth(224);
    if(integer){
        int value=int(node.value);
        if(gui::InputInt("##integer",&value,1,10))
            edit.value=float(std::clamp(value,node.op==G::SetScore?0:-1000000,1000000));
    }else if(node.op==G::Impulse){
        gui::DragFloat("##jump",&edit.value,.1f,.1f,60,"%.2f",ImGuiSliderFlags_AlwaysClamp);
    }else if(node.op==G::Sound){
        if(gui::BeginCombo("##wav",node.text.empty()?"选择项目音效":node.text.c_str())){
            if(gui::Selectable("静音",node.text.empty()))edit.text.clear();
            for(auto& asset:session.project.assets)if(asset.kind==Kind::Audio&&
                 gui::Selectable(asset.name.c_str(),asset.name==node.text))edit.text=asset.name;
            gui::EndCombo();
        }
    }else if(node.op==G::Message){
        gui::InputText("##message",&edit.text);
    }
    bool active=gui::IsItemActive();
    auto* storage=gui::GetStateStorage();
    const auto key=gui::GetID("editing");
    if(gui::IsItemActivated()||!active)storage->SetBool(key,false);
    if(edit!=node){
        Graph copy=session.project.graph;
        *copy.find(edit.id)=std::move(edit);
        std::string error;
        if(!validateGraph(copy,error))gui::TextColored({1,.54f,.45f,1},"%s",error.c_str());
        else{
            if(!storage->GetBool(key))session.mark();
            storage->SetBool(key,active);
            session.project.graph=std::move(copy);
            d.clearTest();
        }
    }
}

void finishPopup(){
    // Ctrl+Z etc. are dispatched by the editor, which leaves ImGui's optional
    // keyboard navigation off. Keep Escape local instead of cancelling a playtest.
    if(gui::IsWindowFocused()&&!gui::GetIO().WantTextInput&&gui::IsKeyPressed(ImGuiKey_Escape,false))
        gui::CloseCurrentPopup();
    gui::EndPopup();
}

void trial(Diagram& d,const Scene& scene){
    gui::TextDisabled("仅运行逻辑图，不修改游戏");
    gui::SetNextItemWidth(115);gui::InputInt("得分",&d.score);
    gui::SameLine();gui::Text("目标 %d    计数器 %d",scene.goal,d.preview.counter);
    bool empty=true;
    for(auto& n:scene.graph.nodes)if(graphSource(n.op)&&n.next){
        empty=false;
        if(gui::Button(titles[int(n.op)])){
            auto result=runGraph(scene.graph,d.preview,GraphEvent(n.op),d.score,scene.goal);
            d.score=result.score;
            d.result=std::string(titles[int(n.op)])+"  /  "+std::to_string(d.preview.path.size())+" 个节点";
            if(result.jump>0)d.result+="\nY  "+std::to_string(result.jump);
            for(auto& wav:result.sounds)d.result+="\n"+wav;
            for(auto& msg:result.messages)d.result+="\n"+msg;
            if(result.win)d.result+="\n胜利";
            if(result.lose)d.result+="\n失败";
        }
        gui::SameLine();
    }
    if(gui::Button("重置"))d.clearTest();
    if(empty)gui::TextDisabled("请先连接事件入口。");
    if(!d.result.empty()){gui::Separator();gui::TextWrapped("%s",d.result.c_str());}
}
} // namespace

#include "story_graph.inl"

// Called by the asset browser after switching to the referenced scene.
void focusGraphNode(int id){focusRequested=id;}

void App::graphPanel(){
    graphFocused=gui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    // The application has one docked graph view. A document or scene switch
    // must never carry a pending wire or selection into a different graph.
    static Diagram d;
    const Scene* scene=&s.project;
    if(s.running)if(auto* currentScene=s.project.scene(s.game.world().sceneId))scene=currentScene;
    static bool hadStory{};
    const bool hasStory=scene->space.adventure&&!scene->story.nodes.empty();
    if(s.document!=d.document||scene->sceneId!=d.scene||hasStory!=hadStory){
        d=Diagram{};d.document=s.document;d.scene=scene->sceneId;
        storyGraph=hadStory=hasStory;
    }
    if(focusRequested)storyGraph=false;
    if(scene->space.adventure){
        gui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,3*scale});
        gui::SetNextItemWidth(110*scale);
        if(gui::BeginCombo("##graphKind",storyGraph?"剧情任务":"事件逻辑")){
            if(gui::Selectable("剧情任务",storyGraph))storyGraph=true;
            if(gui::Selectable("事件逻辑",!storyGraph))storyGraph=false;
            gui::EndCombo();
        }
        gui::PopStyleVar();
        gui::SameLine();
        if(storyGraph){d.release();storyPanel(*this,*scene);return;}
    }
    if(s.running){d.moving=d.wire=0;}
    if(!gui::IsMouseDown(0)&&!gui::IsMouseReleased(0)&&!gui::IsMouseDown(2))d.release();
    const auto& graph=scene->graph;
    auto& view=d.view;
    auto& io=gui::GetIO();
    auto apply=[&](Graph proposed){
        if(s.running||graph==proposed)return false;
        std::string error;
        if(!validateGraph(proposed,error)){s.say(wide(error),true);return false;}
        s.mark();s.project.graph=std::move(proposed);
        d.clearTest();return true;
    };
    auto link=[&](int id,bool alt,int target){
        auto proposed=graph;
        std::string error;
        if(!connectGraph(proposed,id,alt,target,error))s.say(wide(error),true);
        else apply(std::move(proposed));
    };
    auto erase=[&]{
        auto proposed=graph;eraseGraphNode(proposed,d.selection);
        if(apply(std::move(proposed))){d.selection=0;d.release();}
    };
    auto create=[&](GraphNode node,ImVec2 point){
        node.id=1;
        while(graph.find(node.id))++node.id;
        node.x=std::clamp(point.x,-8192.f,8192.f);node.y=std::clamp(point.y,-8192.f,8192.f);
        node.next=node.other=0;
        Graph proposed=graph;
        proposed.nodes.push_back(node);
        if(apply(std::move(proposed))){d.selection=node.id;d.release();}
    };
    auto duplicate=[&]{
        if(auto* n=graph.find(d.selection);n&&!graphSource(n->op))create(*n,{n->x+24,n->y+84});
    };
    bool keys=graphFocused&&!io.WantTextInput&&!gui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup);
    if(!s.running&&keys){
        if(gui::IsKeyPressed(ImGuiKey_Delete,false))erase();
        if(io.KeyCtrl&&gui::IsKeyPressed(ImGuiKey_D,false))duplicate();
        if(io.KeyCtrl&&(gui::IsKeyPressed(ImGuiKey_Z)||gui::IsKeyPressed(ImGuiKey_Y))){
            d.clearTest();d.release();
        }
    }
    const float available=gui::GetContentRegionAvail().x;
    gui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,3*scale});
    bool addAtCenter=false;
    if(!s.running){
        if(gui::Button("+ 节点"))addAtCenter=true;
        gui::SameLine();
        if(gui::Button("模板"))gui::OpenPopup("templates");
        if(gui::BeginPopup("templates")){
            gui::TextDisabled("替换当前逻辑图   Ctrl+Z 撤销");
            if(gui::MenuItem("收集与传送门")){
                auto example=gameGraph();
                for(auto& node:example.nodes)if(node.op==G::Sound){
                    auto* asset=s.project.asset(node.text);
                    if(!asset||asset->kind!=Kind::Audio)node.text.clear();
                }
                apply(std::move(example));view.fit=true;d.selection=0;
            }
            if(gui::MenuItem("空白图")){apply({});view.fit=true;d.selection=0;}
            finishPopup();
        }
        gui::SameLine();
        if(gui::Button("试算"))gui::OpenPopup("test");
        if(gui::BeginPopup("test")){trial(d,*scene);finishPopup();}
        gui::SameLine();
        if(available>380*scale){
            if(gui::Button("校验")){
                std::string error;
                if(!validateGraph(graph,error))s.say(wide(error),true);
                else{
                    int missing=0,events=0;
                    for(auto& n:graph.nodes){
                        if(graphSource(n.op)&&n.next)++events;
                        if(n.op==G::Sound&&!s.project.asset(n.text))++missing;
                    }
                    s.say(L"逻辑图通过校验，已连接 "+std::to_wstring(events)+L" 个事件，未绑定音效 "+
                          std::to_wstring(missing)+L" 个",!events||missing>0);
                }
            }
            gui::SameLine();
        }
    }else{
        gui::TextColored({.3f,.85f,.75f,1},"实时追踪");gui::SameLine();
    }
    if(gui::Button("适配")||(keys&&gui::IsKeyPressed(ImGuiKey_F,false)))view.fit=true;
    if(gui::IsItemHovered())gui::SetTooltip("F  适配画布      滚轮缩放      拖动空白处平移\n右键新建      拖动右侧端口接线      Alt + 单击断开\n双击编辑      Ctrl + D 复制      Delete 删除");
    const auto& trace=s.running?s.game.world().graph:d.preview;
    if(available>465*scale){
        gui::SameLine();gui::TextDisabled("%d%%    %d 节点",int(std::round(view.zoom/scale*100)),int(graph.nodes.size()));
        if(available>650*scale){
            gui::SameLine();
            if(trace.sequence)gui::TextColored({.3f,.85f,.75f,1},"%s   %s   /   %u",s.running?"执行":"试算",titles[int(trace.last)],trace.sequence);
            else gui::TextDisabled("%s",s.running?"等待事件":"右键添加   双击编辑   拖动端口连线");
        }
    }
    gui::PopStyleVar();

    auto size=gui::GetContentRegionAvail();
    if(size.x<48||size.y<42)return;
    const auto top=gui::GetCursorScreenPos();
    const ImVec2 rel{io.MousePos.x-top.x,io.MousePos.y-top.y},end{top.x+size.x,top.y+size.y};
    gui::InvisibleButton("##nodeSurface",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle|ImGuiButtonFlags_MouseButtonRight);
    bool hover=gui::IsItemHovered();
    if(focusRequested){
        if(auto* n=graph.find(focusRequested)){
            d.release();d.selection=n->id;
            view.zoom=1.1f*scale;view.fit=false;
            view.origin={size.x*.5f-(n->x+width*.5f)*view.zoom,size.y*.5f-(n->y+height*.5f)*view.zoom};
        }
        focusRequested=0;
    }
    if(view.fit)view.frame(graph,size,scale);
    if(hover&&io.MouseWheel!=0)view.rescale(std::pow(1.14f,io.MouseWheel),rel,scale);
    if(hover&&gui::IsMouseClicked(2))d.pan=true;
    if(d.pan&&(gui::IsMouseDown(2)||gui::IsMouseDown(0))){
        view.origin.x+=io.MouseDelta.x;view.origin.y+=io.MouseDelta.y;view.fit=false;
    }else d.pan=false;
    auto* dl=gui::GetWindowDrawList();
    Painter painter{dl,{top.x+view.origin.x,top.y+view.origin.y},view.zoom,scene->goal,trace};
    const float z=view.zoom;
    auto cursor=view.local(rel);
    auto nearPin=[&](ImVec2 p){
        float a=p.x-io.MousePos.x,b=p.y-io.MousePos.y;
        return a*a+b*b<=std::pow(std::max(7*scale,10*z),2.f);
    };
    int hit=0,pin=0;
    if(hover)for(auto it=graph.nodes.rbegin();it!=graph.nodes.rend();++it){
        auto& n=*it;
        if(!graphTerminal(n.op)&&nearPin(painter.out(n,false)))pin=2;
        else if(graphBranch(n.op)&&nearPin(painter.out(n,true)))pin=3;
        else if(!graphSource(n.op)&&nearPin(painter.in(n)))pin=1;
        if(pin||(cursor.x>=n.x&&cursor.y>=n.y&&cursor.x<=n.x+width&&cursor.y<=n.y+height)){hit=n.id;break;}
    }
    if(addAtCenter||(!s.running&&hover&&gui::IsMouseClicked(1)&&!hit)){
        d.insertion=addAtCenter?view.local({size.x*.5f,size.y*.5f}):cursor;
        d.insertion.x-=width*.5f;d.insertion.y-=height*.5f;
        gui::OpenPopup("create");d.release();
    }
    if(!s.running&&hover&&hit&&(gui::IsMouseClicked(1)||gui::IsMouseDoubleClicked(0))){
        d.selection=hit;
        d.release();gui::OpenPopup("properties");
    }else if(hover&&gui::IsMouseClicked(0)){
        d.selection=hit;
        if(!hit)d.pan=true;
        else if(!s.running){
            if(pin>=2){
                d.alternate=pin==3;
                if(io.KeyAlt)link(hit,d.alternate,0);
                else d.wire=hit;
            }else if(auto* node=graph.find(hit)){
                d.moving=hit;
                d.offset={cursor.x-node->x,cursor.y-node->y};
            }
        }
    }
    if(keys&&gui::IsKeyPressed(ImGuiKey_Escape))d.release();
    if(d.moving&&gui::IsMouseDragging(0,2))if(auto* n=s.project.graph.find(d.moving)){
        if(!d.moved){s.mark();d.moved=true;view.fit=false;}
        n->x=std::clamp(cursor.x-d.offset.x,-8192.f,8192.f);
        n->y=std::clamp(cursor.y-d.offset.y,-8192.f,8192.f);
    }
    if(gui::IsMouseReleased(0)){
        if(d.wire&&hit)link(d.wire,d.alternate,hit);
        d.release();
    }
    if(hover&&hit){
        if(pin>=2)gui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if(!d.wire&&!d.moving&&gui::IsItemHovered(ImGuiHoveredFlags_DelayShort)){
            auto* n=graph.find(hit);
            if(n)gui::SetTooltip("%s   #%d\n%s",titles[int(n->op)],hit,summary(*n,scene->goal).c_str());
        }
    }
    dl->PushClipRect(top,end,true);
    dl->AddRectFilled(top,end,ground,5);
    float spacing=28*z;
    while(spacing<14*scale)spacing*=2;
    for(float x=std::fmod(view.origin.x,spacing);x<size.x;x+=spacing)
        for(float y=std::fmod(view.origin.y,spacing);y<size.y;y+=spacing)
            dl->AddRectFilled({top.x+x,top.y+y},{top.x+x+1.5f,top.y+y+1.5f},IM_COL32(57,70,90,210));
    painter.links(graph);
    if(d.wire)if(auto* n=graph.find(d.wire))painter.cable(painter.out(*n,d.alternate),io.MousePos,ink,true);
    for(auto& n:graph.nodes)painter.card(n,n.id==d.selection,n.id==hit,n.id==hit?pin:0);
    if(graph.nodes.empty()){
        const char* hint=s.running?"此场景没有逻辑图":"右键添加事件节点，或从模板开始";
        auto sz=gui::CalcTextSize(hint);
        dl->AddText({top.x+(size.x-sz.x)*.5f,top.y+(size.y-sz.y)*.5f},muted,hint);
    }
    dl->AddRect(top,end,IM_COL32(53,66,83,255),5);
    dl->PopClipRect();
    if(!s.running&&gui::BeginPopup("create")){
        auto item=[&](G op){
            const auto& nodes=graph.nodes;
            bool exists=graphSource(op)&&std::any_of(nodes.begin(),nodes.end(),[&](auto& n){return n.op==op;});
            gui::PushStyleColor(ImGuiCol_Text,accent(op));
            if(gui::MenuItem(titles[int(op)],exists?"已添加":nullptr,false,!exists)){
                GraphNode n;n.op=op;
                n.value=op==G::Impulse?10.5f:1.f;
                if(op==G::Message)n.text="事件已触发";
                create(n,d.insertion);
            }
            gui::PopStyleColor();
        };
        gui::TextDisabled("事件入口");
        for(auto op:{G::Enter,G::Jump,G::Pickup,G::Portal,G::Danger})item(op);
        gui::Separator();gui::TextDisabled("动作");
        for(auto op:{G::AddScore,G::SetScore,G::AddCounter,G::Impulse,G::Sound,G::Message,G::Win,G::Lose})item(op);
        gui::Separator();gui::TextDisabled("条件分支");
        for(auto op:{G::Goal,G::Compare,G::CounterTest})item(op);
        finishPopup();
    }
    if(!s.running&&gui::BeginPopup("properties")){
        if(auto* node=graph.find(d.selection)){
            auto n=*node;
            gui::TextColored(gui::ColorConvertU32ToFloat4(accent(n.op)),"%s    #%d",titles[int(n.op)],n.id);
            if(graphBranch(n.op))gui::TextDisabled("上方为是   下方为否");
            gui::PushTextWrapPos(gui::GetCursorPosX()+250*scale);
            gui::TextDisabled("%s",summary(n,scene->goal).c_str());
            gui::PopTextWrapPos();
            parameterEditor(s,d,n);
            gui::Separator();
            if(n.next&&gui::MenuItem(graphBranch(n.op)?"断开是分支":"断开输出"))link(n.id,false,0);
            if(n.other&&gui::MenuItem("断开否分支"))link(n.id,true,0);
            if(!graphSource(n.op)&&gui::MenuItem("复制","Ctrl+D"))duplicate();
            if(gui::MenuItem("删除节点","Del"))erase();
        }else gui::CloseCurrentPopup();
        finishPopup();
    }
}
} // namespace studio
