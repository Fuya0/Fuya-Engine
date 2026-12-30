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
    gui::TextDisabled("模拟事件");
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
    if(gui::Button("重置模拟"))d.clearTest();
    if(empty)gui::TextDisabled("连接事件入口后可模拟");
    if(!d.result.empty()){gui::Separator();gui::TextWrapped("%s",d.result.c_str());}
}
void graphNext(const char* label){
    const auto& style=gui::GetStyle();
    float right=gui::GetCursorScreenPos().x+gui::GetContentRegionAvail().x;
    float end=gui::GetItemRectMax().x+style.ItemSpacing.x+2*style.FramePadding.x+gui::CalcTextSize(label).x;
    if(end<=right)gui::SameLine();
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
    const bool componentMode=scene->space.scripted;
    const bool hasEntityComponents=!scene->space.enabled&&std::any_of(scene->entities.begin(),scene->entities.end(),
        [](const auto& e){return !e.behaviors.empty();});
    static bool useSceneEvents=false;
    if(componentMode||hasEntityComponents){
        if(hasEntityComponents){
            if(gui::RadioButton("组件逻辑",!useSceneEvents))useSceneEvents=false;
            gui::SameLine();if(gui::RadioButton("场景事件",useSceneEvents))useSceneEvents=true;
            gui::Separator();
        }
        if(componentMode||!useSceneEvents){
            const auto selectedOwner=componentMode?object3D:s.selection;
            gui::AlignTextToFramePadding();
            gui::TextColored({.38f,.9f,.81f,1},"组件逻辑");
            gui::SameLine();gui::TextDisabled("%s",scene->sceneName.c_str());
            const bool editingActiveScene=scene==static_cast<const Scene*>(&s.project);
            if(!s.running&&selectedOwner>0){
                gui::SameLine();
                if(gui::Button("为选中对象添加组件")){
                    componentSpatial=componentMode;componentOwner=selectedOwner;componentOpen=true;
                }
            }
            gui::Separator();
            int total=0;
            const auto listLogic=[&](const auto& objects){
                for(auto& obj:objects)for(int i=0;i<int(obj.behaviors.size());++i){
                    const auto& b=obj.behaviors[i];
                    if(b.kind!=ComponentKind::Logic)continue;
                    ++total;
                    gui::PushID(obj.id);gui::PushID(i);
                    gui::BeginDisabled(!editingActiveScene);
                    if(gui::SmallButton(s.running?"追踪":"打开")){
                        if(componentMode)select3D(obj.id);else s.selection=obj.id;
                        openLogic(componentMode,obj.id,i);
                    }
                    gui::EndDisabled();gui::SameLine();
                    if(!b.enabled)gui::TextDisabled("%s   (已停用)",obj.name.c_str());
                    else gui::TextUnformatted(obj.name.c_str());
                    size_t count=b.logic.nodes.size();
                    for(const auto& fn:b.functions)count+=fn.graph.nodes.size();
                    gui::SameLine();gui::TextDisabled("#%d   /   %d 个节点",obj.id,int(count));
                    if(!b.functions.empty()){
                        gui::SameLine();gui::TextDisabled("·  %d 个函数",int(b.functions.size()));
                    }
                    auto signals=[&](const LogicGraph& graph,const std::string& fn){
                        for(const auto& n:graph.nodes)if((n.op==LogicOp::OnSignal||n.op==LogicOp::Send)&&!n.text.empty()){
                            gui::SameLine();gui::TextColored(n.op==LogicOp::Send?ImVec4(.39f,.86f,.8f,1):ImVec4(.48f,.74f,1,1),
                                "%s  %s",n.op==LogicOp::Send?"发送":"接收",n.text.c_str());
                            gui::SetItemTooltip("%s  ·  #%d",fn.empty()?"主图":fn.c_str(),n.id);
                        }
                    };
                    signals(b.logic,{});
                    for(const auto& fn:b.functions)signals(fn.graph,fn.name);
                    gui::PopID();gui::PopID();
                }
            };
            if(componentMode)listLogic(scene->space.objects);else listLogic(scene->entities);
            if(!total)gui::TextWrapped("选中场景物体，打开组件库，拖入「逻辑图」。");
            if(!editingActiveScene)gui::TextDisabled("停止试玩后切换到此场景即可编辑");
            return;
        }
    }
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
        if(gui::GetContentRegionAvail().x>490*scale)gui::SameLine();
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
        if(gui::Button("添加节点"))addAtCenter=true;
        graphNext("模板");
        if(gui::Button("模板"))gui::OpenPopup("templates");
        if(gui::BeginPopup("templates")){
            gui::TextDisabled("将替换当前逻辑图，可撤销");
            if(gui::MenuItem("收集与传送门")){
                auto example=gameGraph();
                for(auto& node:example.nodes)if(node.op==G::Sound){
                    auto* asset=s.project.asset(node.text);
                    if(!asset||asset->kind!=Kind::Audio)node.text.clear();
                }
                apply(std::move(example));view.fit=true;d.selection=0;
            }
            if(gui::MenuItem("清空逻辑图")){apply({});view.fit=true;d.selection=0;}
            finishPopup();
        }
        graphNext("模拟");
        if(gui::Button("模拟"))gui::OpenPopup("test");
        gui::SetItemTooltip("单独触发事件，查看得分和执行路径");
        if(gui::BeginPopup("test")){trial(d,*scene);finishPopup();}
        if(available>380*scale){
            graphNext("检查");
            if(gui::Button("检查")){
                std::string error;
                if(!validateGraph(graph,error))s.say(wide(error),true);
                else{
                    int missing=0,events=0;
                    for(auto& n:graph.nodes){
                        if(graphSource(n.op)&&n.next)++events;
                        if(n.op==G::Sound&&!s.project.asset(n.text))++missing;
                    }
                    std::wstring report=events?L"已连接 "+std::to_wstring(events)+L" 个事件":L"尚未连接事件入口";
                    if(missing)report+=L"，"+std::to_wstring(missing)+L" 个音效节点缺少资源";
                    s.say(report,!events||missing>0);
                }
            }
        }
    }else{
        gui::TextColored({.3f,.85f,.75f,1},"实时追踪");
    }
    graphNext("适配画布");
    if(gui::Button("适配画布")||(keys&&gui::IsKeyPressed(ImGuiKey_F,false)))view.fit=true;
    gui::SetItemTooltip("显示全部节点 (F)    滚轮缩放    拖动空白处平移\n右键添加节点    双击编辑    Ctrl+D 复制    Delete 删除\n拖动输出端口连线    Alt + 单击断开");
    const auto& trace=s.running?s.game.world().graph:d.preview;
    if(available>465*scale){
        gui::SameLine();gui::TextDisabled("%d%%    %d 节点",int(std::round(view.zoom/scale*100)),int(graph.nodes.size()));
        if(available>680*scale&&(trace.sequence||s.running)){
            gui::SameLine();
            if(trace.sequence)gui::TextColored({.3f,.85f,.75f,1},"%s   %s   /   %u",s.running?"执行":"模拟",titles[int(trace.last)],trace.sequence);
            else gui::TextDisabled("等待事件");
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
        const char* hint=s.running?"此场景没有逻辑图":"右键添加节点，或选择模板";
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
            gui::PushTextWrapPos(gui::GetCursorPosX()+250*scale);
            gui::TextDisabled("%s",summary(n,scene->goal).c_str());
            gui::PopTextWrapPos();
            parameterEditor(s,d,n);
            gui::Separator();
            if(n.next&&gui::MenuItem(graphBranch(n.op)?"断开“是”分支":"断开输出"))link(n.id,false,0);
            if(n.other&&gui::MenuItem("断开“否”分支"))link(n.id,true,0);
            if(!graphSource(n.op)&&gui::MenuItem("复制","Ctrl+D"))duplicate();
            if(gui::MenuItem("删除节点","Del"))erase();
        }else gui::CloseCurrentPopup();
        finishPopup();
    }
}

// Component graphs keep their own document key and interaction state. The
// editor never hangs on to a scene pointer across undo, play or project load.
namespace {
using LOp=LogicOp;
using Node=LogicNode;
constexpr float nodeW=174,nodeH=74;
constexpr int opCount=static_cast<int>(LOp::Count);
const LogicDescriptor& opInfo(LOp op){
    static constexpr LogicDescriptor missing{LOp::Count,"","未知节点",LogicGroup::Flow,"无法识别节点"};
    auto* descriptor=describeLogic(op);
    return descriptor?*descriptor:missing;
}
constexpr const char* keyCodes[]{"up","down","left","right","action","attack","dodge","interact","click","q","e","sprint","lock","low"};
constexpr const char* keyLabels[]{"W  /  上","S  /  下","A  /  左","D  /  右","空格","J","K","F","鼠标左键","Q","E","Shift","L","B"};
constexpr const char* opGroups[]{"事件","条件","数值与信号","对象与物理","界面与流程","函数","旋转与关节"};
bool availableOp(LOp op,bool inFunction){
    if(op==LOp::Function)return false; // Created once with every named graph.
    if(inFunction&&logicSource(op))return false;
    return inFunction||op!=LOp::Return;
}
static_assert(std::size(opGroups)==size_t(LogicGroup::Count));
int opGroup(LOp op){return int(opInfo(op).group);}
ImU32 opColor(LOp op){
    constexpr ImU32 colors[]{cyan,amber,IM_COL32(185,155,255,255),IM_COL32(64,210,213,255),mint,IM_COL32(218,159,248,255),IM_COL32(250,157,100,255)};
    return op==LOp::Lose?rose:colors[opGroup(op)];
}
const char* keyLabel(std::string_view code){
    for(int i=0;i<int(std::size(keyCodes));++i)if(keyCodes[i]==code)return keyLabels[i];
    return "选择按键";
}
std::string decimal(float v){
    char buf[32];std::snprintf(buf,sizeof buf,"%.5g",double(v));return buf;
}
std::string sourceCaption(const std::string& input){
    return input=="$arg"?"本次参数":input=="$result"?"返回值":input;
}
std::string objectLabel(const Scene& project,bool spatial,int id){
    if(id==-1)return "对方";
    if(id==0)return "自身";
    const auto suffix="  #"+std::to_string(id);
    if(spatial){
        if(auto* object=project.space.find(id))return object->name+suffix;
    }else for(auto& e:project.entities)if(e.id==id)return e.name+suffix;
    return "对象丢失"+suffix;
}
constexpr const char* driveActions[]{"打开差速器","锁止差速器","切换高速挡","切换低速挡","修复车辆"};
constexpr const char* winchActions[]{"脱钩","放线","停止","收线","挂钩"};
int winchAction(float v){return int(std::clamp(v,-2.f,2.f))+2;}
std::string nodeCaption(const Node& n,const Project& p,bool spatial){
    const auto amount=n.input.empty()?decimal(n.value):sourceCaption(n.input);
    switch(n.op){
    case LOp::Function:return "输入  ·  本次参数";
    case LOp::Call:return n.text.empty()?"请选择函数":n.text+" ( "+amount+" )";
    case LOp::Return:return "返回  "+amount;
    case LOp::IfArg:return "参数 >= "+amount;
    case LOp::IfResult:return "结果 >= "+amount;
    case LOp::Powertrain:return n.input.empty()?driveActions[int(std::clamp(n.value,0.f,4.f))]:"传动  "+amount;
    case LOp::Winch:return n.input.empty()?winchActions[winchAction(n.value)]:"绞盘  "+amount;
    case LOp::Motor:return "速度  "+amount;
    case LOp::Gravity:return "倍率  "+amount;
    case LOp::ReleaseJoint:return objectLabel(p,spatial,n.target);
    case LOp::OnStart:return "仅一次";
    case LOp::OnTouch:case LOp::OnLeave:return n.text.empty()?"任意标签":n.text;
    case LOp::OnKey:return keyLabel(n.text);
    case LOp::Every:case LOp::After:return amount+" 秒";
    case LOp::IfTag:return n.text.empty()?"未填标签":n.text;
    case LOp::AddScore:return (n.value>=0?"+ ":"")+amount;
    case LOp::IfScore:return "分数 >= "+amount;
    case LOp::AddValue:return n.text+" += "+amount;
    case LOp::SetValue:return n.text+" = "+amount;
    case LOp::IfValue:return n.text+" >= "+amount;
    case LOp::OnSignal:return n.text.empty()?"选取信号":n.text;
    case LOp::Send:return n.text.empty()?"选择信号":n.text+"  /  "+amount;
    case LOp::Torque:case LOp::AngularVelocity:
        if(!spatial)return "Z  "+decimal(n.c)+(n.input.empty()?"":" × "+amount);
        [[fallthrough]];
    case LOp::PointImpulse:case LOp::MoveTo:case LOp::Velocity:case LOp::Impulse:
        return decimal(n.a)+"  "+decimal(n.b)+(spatial?"  "+decimal(n.c):"")+(n.input.empty()?"":" × "+amount);
    case LOp::Show:case LOp::Hide:case LOp::Tint:return objectLabel(p,spatial,n.target);
    case LOp::Hint:return n.text.empty()?"输入内容":n.text;
    case LOp::Sound:return n.text.empty()?"选择音效":n.text;
    case LOp::SwitchScene:if(auto* scene=p.scene(int(n.value)))return scene->sceneName;return "选择场景";
    default:return "结束游戏";
    }
}
bool opTargets(LOp op){return opGroup(op)==3||opGroup(op)==6||op==LOp::IfTag;}
LogicGraph* functionGraph(Component& c,const std::string& name){
    if(name.empty())return &c.logic;
    for(auto& f:c.functions)if(f.name==name)return &f.graph;
    return nullptr;
}
// Checking reachability before displaying the picker prevents a cycle even
// when the indirect call currently sits on a disconnected branch.
bool allowedCall(Component& c,const std::string& caller,const std::string& candidate){
    if(caller.empty())return true;
    std::set<std::string> visited;
    auto reaches=[&](auto& self,const std::string& name)->bool{
        if(name==caller)return true;
        if(name.empty()||!visited.insert(name).second)return false;
        if(auto* graph=functionGraph(c,name))for(auto& node:graph->nodes)
            if(node.op==LOp::Call&&self(self,node.text))return true;
        return false;
    };
    return !reaches(reaches,candidate);
}
Component* logicComponent(Scene& p,bool spatial,int id,int slot){
    auto component=[&](auto* object)->Component*{
        if(!object||slot<0||slot>=int(object->behaviors.size()))return nullptr;
        auto& c=object->behaviors[slot];
        return c.kind==ComponentKind::Logic?&c:nullptr;
    };
    if(spatial)return component(p.space.find(id));
    for(auto& e:p.entities)if(e.id==id)return component(&e);
    return nullptr;
}
}

struct App::LogicEditorState {
    fs::path document;
    bool spatial{},requestFocus{true},pan{},alternate{},dragged{};
    int owner{},sceneId{},slot{},selected{},wire{},moving{},scrollTo{-1},revealFrames{};
    ImVec2 dragAnchor{};
    CanvasTransform view;
    std::map<std::string,CanvasTransform> views;
    std::array<Box,opCount> palette{};
    std::map<int,Box> cards;
    std::set<int> branches;
    std::string filter,issue,function,draft,functionError;
    int center{},stopped{},dialog{};
    bool focusName{},editingInput{};
    Scene* scope(Session& s)const{
        if(document!=s.document)return nullptr;
        if(s.project.sceneId==sceneId)return &s.project;
        if(s.running)for(auto& scene:s.project.scenes)if(scene.sceneId==sceneId)return &scene;
        return nullptr;
    }
    Component* resolve(Session& s)const{
        auto* scene=scope(s);
        return scene?logicComponent(*scene,spatial,owner,slot):nullptr;
    }
    std::vector<int> trace;
    float lastSignal{-1};
    std::string signal;
    void release(){wire=moving=0;pan=dragged=false;}
    void alert(const std::string& msg){issue=msg;}
    void select(int id){selected=id;issue.clear();editingInput=false;release();}
    bool apply(Session& session,LogicGraph& graph,LogicGraph copy,const char* label,bool group=false){
        if(session.running||graph==copy)return false;
        std::string error;
        if(!validateLogic(copy,error)){alert(error);return false;}
        if(!group)session.mark(label);
        graph=std::move(copy);issue.clear();
        return true;
    }
    void connect(Session& session,LogicGraph& graph,int source,bool branch,int dest){
        auto copy=graph;
        std::string error;
        if(!connectLogic(copy,source,branch,dest,error)){alert(error);return;}
        if(apply(session,graph,std::move(copy),dest?"连接节点":"断开连线"))select(dest?dest:source);
    }
    void remove(Session& session,LogicGraph& graph){
        auto* item=graph.find(selected);
        if(!item)return;
        if(item->op==LOp::Function){alert("函数入口随函数一起创建和删除");return;}
        auto copy=graph;
        eraseLogicNode(copy,selected);
        if(apply(session,graph,std::move(copy),"删除节点"))select(0);
    }
    void add(Session& session,LogicGraph& graph,LOp op,ImVec2 dropPoint,const Node* from=nullptr){
        int id=1;while(graph.find(id))++id;
        if(!availableOp(op,!function.empty()))return;
        Node node=from?*from:makeLogicNode(op,id,0,0);
        if(op==LOp::Call&&!from){
            auto* ownerComponent=resolve(session);
            if(!ownerComponent)return;
            auto it=std::find_if(ownerComponent->functions.begin(),ownerComponent->functions.end(),[&](auto& f){return allowedCall(*ownerComponent,function,f.name);});
            if(it==ownerComponent->functions.end()){alert("请先新建可调用的函数，函数间不能递归调用");return;}
            node.text=it->name;
        }
        node.id=id;
        node.x=std::clamp(dropPoint.x-nodeW/2,-8192.f,8192.f);
        node.y=std::clamp(dropPoint.y-nodeH/2,-8192.f,8192.f);
        node.next=node.other=0;
        auto copy=graph;
        copy.nodes.push_back(std::move(node));
        if(apply(session,graph,std::move(copy),from?"复制节点":"添加节点")){
            select(id);view.fit=false;
        }
    }
    void toggleBreak(Session& session,LogicGraph& graph){
        auto copy=graph;
        if(auto* n=copy.find(selected)){
            n->breakpoint=!n->breakpoint;
            apply(session,graph,std::move(copy),"切换节点断点");
        }
    }
    void duplicate(Session& session,LogicGraph& graph){
        auto* n=graph.find(selected);
        if(n)add(session,graph,n->op,{n->x+nodeW/2+18,n->y+nodeH*1.5f+16},n);
    }
};

void App::openLogic(bool spatial,int object,int slot){
    if(!logicComponent(s.project,spatial,object,slot))return;
    logicUi=std::make_shared<LogicEditorState>();
    auto& d=*logicUi;
    d.document=s.document;d.sceneId=s.project.sceneId;
    d.spatial=spatial;d.owner=object;d.slot=slot;
    logicVisible=true;logicFitNext=true;
}
LogicGraph* App::currentLogicGraph(){
    if(!logicUi)return nullptr;
    auto* ownerComponent=logicUi->resolve(s);
    return ownerComponent?functionGraph(*ownerComponent,logicUi->function):nullptr;
}

bool App::selectLogicFunction(const std::string& name){
    if(!logicUi)return false;
    auto& d=*logicUi;
    auto* ownerComponent=d.resolve(s);
    if(!ownerComponent||!functionGraph(*ownerComponent,name))return false;
    // Preserve screen positions when returning to an in-progress graph, in
    // particular a main graph originally framed around an empty canvas.
    d.views.insert_or_assign(d.function,d.view);
    d.function=name;d.select(0);d.center=d.stopped=0;
    d.cards.clear();d.branches.clear();d.trace.clear();d.signal.clear();
    if(auto prior=d.views.find(name);prior!=d.views.end())d.view=prior->second;
    else{d.view={};d.view.fit=false;d.view.zoom=scale;}
    d.filter.clear();
    d.scrollTo=-1;d.revealFrames=0;
    logicFitNext=false;
    return true;
}

bool App::addLogicFunction(const std::string& name){
    if(!logicUi||s.running)return false;
    auto& d=*logicUi;
    auto* ownerComponent=d.resolve(s);
    if(!ownerComponent)return false;
    d.functionError.clear();
    if(name.empty()||name.find_first_not_of(' ')==name.npos){d.functionError="输入函数名";return false;}
    if(functionGraph(*ownerComponent,name)){d.functionError="已存在同名函数";return false;}
    if(ownerComponent->functions.size()>=16){d.functionError="每个逻辑组件最多 16 个函数";return false;}
    LogicFunction fn{name,{}};
    fn.graph.nodes.push_back(makeLogicNode(LOp::Function,1,105-nodeW*.5f,65-nodeH*.5f));
    auto candidate=*ownerComponent;
    candidate.functions.push_back(fn);
    if(!validateComponents({candidate},d.functionError))return false;
    s.mark("新建函数 "+name);
    ownerComponent->functions.push_back(std::move(fn));
    d.views.erase(name);
    return selectLogicFunction(name);
}

void App::showLogicBreak(){
    if(!s.running||!s.game.logicPaused())return;
    const auto& w=s.game.world();
    const auto& t=w.logicTrace;
    if(!logicUi||logicUi->sceneId!=w.sceneId||logicUi->document!=s.document||
       logicUi->owner!=t.owner||logicUi->spatial!=t.spatial||logicUi->slot!=t.slot){
        logicUi=std::make_shared<LogicEditorState>();
        logicUi->document=s.document;logicUi->sceneId=w.sceneId;
        logicUi->owner=t.owner;logicUi->slot=t.slot;logicUi->spatial=t.spatial;
    }
    auto& d=*logicUi;
    if(!selectLogicFunction(t.function)){s.say(L"当前组件无法定位，停止后重新运行场景",true);return;}
    d.select(t.node);d.center=d.stopped=t.node;d.requestFocus=true;
    logicVisible=true;componentOpen=false;
}

void App::revealLogicOp(int op){
    if(logicUi&&op>=0&&op<opCount){
        logicUi->scrollTo=op;logicUi->filter.clear();logicUi->revealFrames=2;
    }
}
Box App::logicPalette(int op) const{
    if(logicVisible&&logicUi&&op>=0&&op<opCount)return logicUi->palette[op];
    return {};
}
Box App::logicNodeBox(int id) const{
    if(logicVisible&&logicUi){
        auto it=logicUi->cards.find(id);
        if(it!=logicUi->cards.end())return it->second;
    }
    return {};
}
Vec2 App::logicPin(int id,int socket) const{
    auto b=logicNodeBox(id);
    if(!logicUi||b.w<=0)return {};
    bool branch=logicUi->branches.contains(id);
    return {b.x+(socket?b.w:0.f),b.y+b.h*(socket&&branch?(socket==2?.74f:.26f):.5f)};
}

namespace {
using LogicUi=App::LogicEditorState;

bool modifyFunction(App& app,LogicUi& d,Component& c){
    if(app.s.running)return false;
    d.functionError.clear();
    if(d.dialog==1)return app.addLogicFunction(d.draft);
    auto it=std::find_if(c.functions.begin(),c.functions.end(),[&](auto& fn){return fn.name==d.function;});
    if(it==c.functions.end()){d.functionError="函数已移除";return false;}
    if(d.dialog==3){
        auto uses=[&](const LogicGraph& graph){
            return std::any_of(graph.nodes.begin(),graph.nodes.end(),[&](auto& n){
                return n.op==LOp::Call&&n.text==d.function;
            });
        };
        if(uses(c.logic)){d.functionError="主图正在调用它，请先移除调用节点";return false;}
        for(auto& fn:c.functions)if(uses(fn.graph)){
            d.functionError="请先移除「"+fn.name+"」中的调用节点";return false;
        }
        app.s.mark("删除函数 "+d.function);
        c.functions.erase(it);
        auto old=d.function;
        bool selected=app.selectLogicFunction("");
        d.views.erase(old);return selected;
    }
    if(d.draft.empty()||d.draft.find_first_not_of(' ')==d.draft.npos){d.functionError="输入函数名";return false;}
    if(d.function==d.draft)return true;
    auto changed=c;
    auto refs=[&](LogicGraph& graph){
        for(auto& n:graph.nodes)if(n.op==LOp::Call&&n.text==d.function)n.text=d.draft;
    };
    refs(changed.logic);
    for(auto& fn:changed.functions){
        if(fn.name==d.function)fn.name=d.draft;
        refs(fn.graph);
    }
    if(!validateComponents({changed},d.functionError))return false;
    app.s.mark("重命名函数 "+d.function);
    c=std::move(changed);
    d.views.erase(d.function);d.function=d.draft;d.issue.clear();
    return true;
}

void functionBar(App& app,LogicUi& d,Component& c){
    const float unit=app.scale;
    gui::SetNextItemWidth(156*unit);
    if(gui::BeginCombo("##activeGraph",d.function.empty()?"主图":d.function.c_str())){
        if(gui::Selectable("主图",d.function.empty())){app.selectLogicFunction("");app.logicFitNext=true;}
        if(!c.functions.empty())gui::SeparatorText("组件函数");
        int index=0;
        for(auto& fn:c.functions){
            gui::PushID(++index);
            if(gui::Selectable(fn.name.c_str(),d.function==fn.name)){
                app.selectLogicFunction(fn.name);app.logicFitNext=true;
            }
            gui::PopID();
        }
        gui::EndCombo();
    }
    if(app.s.running)return;
    gui::SameLine();
    auto request=[&](int op){
        d.dialog=op;d.focusName=true;d.functionError.clear();
        d.draft=op==1?"":d.function;
        gui::OpenPopup("##functionEdit");
    };
    if(gui::Button("+ 函数"))request(1);
    gui::SetItemTooltip("新建一个可传入参数、返回数值的子图");
    if(!d.function.empty()){
        gui::SameLine();
        if(gui::Button("管理"))gui::OpenPopup("##manageFn");
        int chosen=0;
        if(gui::BeginPopup("##manageFn")){
            if(gui::MenuItem("重命名函数"))chosen=2;
            if(gui::MenuItem("删除函数"))chosen=3;
            finishPopup();
        }
        if(chosen)request(chosen);
    }
    if(gui::BeginPopup("##functionEdit")){
        const bool removing=d.dialog==3;
        gui::TextUnformatted(removing?"删除函数":d.dialog==1?"新建函数":"重命名函数");
        gui::Separator();
        gui::SetNextItemWidth(285*unit);
        bool submit=false;
        if(removing)gui::TextWrapped("删除「%s」及其全部节点？",d.function.c_str());
        else{
            if(d.focusName){gui::SetKeyboardFocusHere();d.focusName=false;}
            submit=gui::InputTextWithHint("##name","函数名",&d.draft,ImGuiInputTextFlags_EnterReturnsTrue);
        }
        if(!d.functionError.empty()){
            gui::PushTextWrapPos(gui::GetCursorPosX()+300*unit);
            gui::TextColored({1,.6f,.42f,1},"%s",d.functionError.c_str());
            gui::PopTextWrapPos();
        }
        if(gui::Button(removing?"删除":d.dialog==1?"创建":"确认")||submit){
            if(modifyFunction(app,d,c)){
                gui::CloseCurrentPopup();
                if(removing)app.logicFitNext=true;
            }
        }
        gui::SameLine();
        if(gui::Button("取消"))gui::CloseCurrentPopup();
        finishPopup();
    }
}

void debugPanel(App& app,LogicUi& d){
    const auto& world=app.s.game.world();
    const auto& t=world.logicTrace;
    bool paused=app.s.game.logicPaused();
    if(paused){
        gui::TextColored({1,.72f,.32f,1},"暂停于 #%d",t.node);
        if(gui::Button("定位节点",{-1,0})&&world.sceneId==d.sceneId&&t.owner==d.owner&&t.spatial==d.spatial&&t.slot==d.slot)app.showLogicBreak();
    }else gui::TextDisabled("实时调试");
    if(world.sceneId==d.sceneId&&t.owner==d.owner&&t.slot==d.slot&&t.spatial==d.spatial){
        if(gui::CollapsingHeader("调用栈",ImGuiTreeNodeFlags_DefaultOpen)){
            if(gui::Selectable("主图",d.function.empty())){app.selectLogicFunction("");app.logicFitNext=true;}
            for(size_t i=0;i<t.stack.size();++i){
                const auto& name=t.stack[i];
                gui::PushID(int(i));
                if(gui::Selectable(name.empty()?"主图":name.c_str(),name==d.function)){
                    if(app.selectLogicFunction(name))app.logicFitNext=true;
                }
                gui::PopID();
            }
            gui::Text("本次参数    %.5g",double(t.argument));
            gui::Text("返回值       %.5g",double(t.result));
            if(t.peer)gui::Text("对方          #%d",t.peer);
        }
    }
    if(gui::CollapsingHeader("共享变量",ImGuiTreeNodeFlags_DefaultOpen)){
        gui::Text("分数     %d",world.score);
        for(auto& [key,value]:world.variables)gui::TextWrapped("%s    %.5g",key.c_str(),value);
    }
}

void componentDetails(Session& s,LogicUi& d,LogicGraph& graph,Component& component){
    const auto* current=graph.find(d.selected);
    if(!current){
        gui::TextDisabled("节点检查器");
        gui::Separator();
        gui::TextWrapped("选择节点编辑参数。");
        gui::Spacing();
        gui::TextDisabled("连接方式");
        gui::TextWrapped("从右侧输出点拖向另一个节点，按住 Alt 点击端口断开。");
        if(s.running){
            gui::SeparatorText("共享变量");
            for(auto& [k,v]:s.game.world().variables)gui::TextWrapped("%s    %.5g",k.c_str(),v);
        }
        return;
    }
    gui::PushID(current->id);
    auto edit=*current;
    const auto op=edit.op;
    gui::TextColored(gui::ColorConvertU32ToFloat4(opColor(op)),"%s",opInfo(op).label);
    gui::SameLine();gui::TextDisabled("#%d",edit.id);
    gui::Separator();
    ImGuiID active{};
    auto capture=[&](const char* key){
        if(gui::IsItemActive())active=gui::GetID(key);
    };
    auto heading=[](const char* text){
        gui::TextDisabled("%s",text);
        gui::SetNextItemWidth(-1);
    };
    gui::BeginDisabled(s.running);
    gui::Checkbox("执行前暂停",&edit.breakpoint);
    gui::SetItemTooltip("设置断点    F9");
    if(opTargets(op)){
        heading("操作对象");
        if(gui::BeginCombo("##object",objectLabel(s.project,d.spatial,edit.target).c_str())){
            auto pick=[&](int id){
                gui::PushID(id);
                if(gui::Selectable(objectLabel(s.project,d.spatial,id).c_str(),id==edit.target))edit.target=id;
                gui::PopID();
            };
            pick(0);pick(-1);gui::Separator();
            if(d.spatial)for(auto& o:s.project.space.objects)pick(o.id);
            else for(auto& e:s.project.entities)pick(e.id);
            gui::EndCombo();
        }
        if(edit.target==-1)gui::TextWrapped("对方指触碰对象或信号发送者。");
    }
    auto input=[&](const char* caption,const char* placeholder){
        heading(caption);
        gui::InputTextWithHint("##text",placeholder,&edit.text);
        capture("text");
    };
    auto numeric=[&](const char* name,float& v,float low=-1000000.f){
        heading(name);gui::PushID(name);
        gui::DragFloat("##number",&v,.05f,low,1000000.f,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        capture("number");gui::PopID();
    };
    auto existing=[&](const char* label,std::string* source=nullptr){
        std::set<std::string> names;
        auto collect=[&](const auto& items){
            for(auto& item:items)for(auto& c:item.behaviors){
                if(op==LOp::OnTouch||op==LOp::OnLeave||op==LOp::IfTag){
                    if(c.kind==ComponentKind::Body&&!c.channel.empty())names.insert(c.channel);
                }else if(c.kind==ComponentKind::Logic){
                    auto scan=[&](const LogicGraph& other){
                        for(auto& n:other.nodes){
                            if(n.text.empty())continue;
                            bool signal=n.op==LOp::Send||n.op==LOp::OnSignal;
                            if(signal||((source||(op!=LOp::Send&&op!=LOp::OnSignal))&&
                                (n.op==LOp::AddValue||n.op==LOp::IfValue||n.op==LOp::SetValue)))names.insert(n.text);
                        }
                    };
                    scan(c.logic);for(auto& f:c.functions)scan(f.graph);
                }
            }
        };
        collect(s.project.entities);collect(s.project.space.objects);
        if(!names.empty()){
            auto& field=source?*source:edit.text;
            gui::SetNextItemWidth(-1);
            if(gui::BeginCombo(source?"##existingInput":"##existing",label)){
                for(auto& k:names)if(gui::Selectable(k.c_str(),k==field))field=k;
                gui::EndCombo();
            }
        }
    };
    auto settings=[&](const char* label,float minimum=-1000000.f){
        if(edit.input.empty())numeric(label,edit.value,minimum);
    };
    bool vectorInput=op==LOp::Impulse||op==LOp::Velocity||op==LOp::MoveTo||
        op==LOp::PointImpulse||op==LOp::Torque||op==LOp::AngularVelocity;
    if(vectorInput||op==LOp::Call||op==LOp::Return||op==LOp::IfArg||op==LOp::IfResult||
       op==LOp::AddValue||op==LOp::SetValue||op==LOp::IfValue||op==LOp::AddScore||
       op==LOp::IfScore||op==LOp::Send||op==LOp::Gravity||op==LOp::Motor||op==LOp::Winch||op==LOp::Powertrain||op==LOp::Hint||
       op==LOp::Tint||op==LOp::SwitchScene){
        heading(vectorInput?"向量倍率":op==LOp::Hint?"时长来源":"数值来源");
        const char* source=edit.input.empty()?(vectorInput?"原向量":"常量"):
            edit.input=="$arg"?"本次参数":edit.input=="$result"?"上次返回值":"共享变量";
        if(gui::BeginCombo("##source",source)){
            if(gui::Selectable(vectorInput?"原向量":"常量",edit.input.empty()))edit.input.clear();
            if(gui::Selectable("本次参数",edit.input=="$arg"))edit.input="$arg";
            if(gui::Selectable("上次返回值",edit.input=="$result"))edit.input="$result";
            if(gui::Selectable("共享变量",!edit.input.empty()&&edit.input!="$arg"&&edit.input!="$result")){
                if(edit.input.empty()||edit.input=="$arg"||edit.input=="$result")edit.input="count";
            }
            gui::EndCombo();
        }
        if((!edit.input.empty()||d.editingInput)&&edit.input!="$arg"&&edit.input!="$result"){
            heading("读取变量");
            gui::InputTextWithHint("##var","变量名",&edit.input);
            capture("var");
            d.editingInput=edit.input.empty()&&gui::IsItemActive();
            existing("选择输入变量",&edit.input);
        }
    }
    switch(op){
    case LOp::Function:gui::TextWrapped("读取调用者传入的数值，连接返回节点给出结果。");break;
    case LOp::Call:
        heading("调用函数");
        if(gui::BeginCombo("##call",edit.text.empty()?"选择函数":edit.text.c_str())){
            int index=0;
            for(auto& fn:component.functions){
                gui::PushID(++index);
                bool allowed=allowedCall(component,d.function,fn.name);
                gui::BeginDisabled(!allowed);
                if(gui::Selectable(fn.name.c_str(),fn.name==edit.text))edit.text=fn.name;
                gui::EndDisabled();
                if(!allowed&&gui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    gui::SetTooltip("此调用会形成递归");
                gui::PopID();
            }
            gui::EndCombo();
        }
        settings("传入参数");break;
    case LOp::Return:settings("返回数值");break;
    case LOp::IfArg:case LOp::IfResult:settings("大于或等于");break;
    case LOp::Gravity:settings("重力倍率");break;
    case LOp::Powertrain:
        if(edit.input.empty()){
            heading("车辆操作");
            int selectedMode=int(std::clamp(edit.value,0.f,4.f));
            if(gui::Combo("##powertrain",&selectedMode,driveActions,5))edit.value=float(selectedMode);
        }else gui::TextWrapped("0 解锁    1 锁止    2 高速    3 低速    4 维修");
        break;
    case LOp::Winch:
        if(edit.input.empty()){
            heading("绞盘操作");
            int mode=winchAction(edit.value);
            if(gui::Combo("##winch",&mode,winchActions,5))edit.value=float(mode-2);
        }else gui::TextWrapped("挂钩 2    收线 1    停止 0    放线 -1    脱钩 -2");
        break;
    case LOp::Motor:settings("目标角速度（度/秒）");numeric("最大力矩",edit.a,0);break;
    case LOp::Torque:case LOp::AngularVelocity:
        if(d.spatial){numeric("X",edit.a);numeric("Y",edit.b);}
        numeric("Z",edit.c);break;
    case LOp::PointImpulse:
        gui::SeparatorText("冲量");
        numeric("X",edit.a);numeric("Y",edit.b);if(d.spatial)numeric("Z",edit.c);
        gui::SeparatorText("世界作用点");
        gui::PushID("point");
        numeric("X",edit.px);numeric("Y",edit.py);if(d.spatial)numeric("Z",edit.pz);
        gui::PopID();break;
    case LOp::OnKey:
        heading("触发按键");
        if(gui::BeginCombo("##key",keyLabel(edit.text))){
            for(int i=0;i<int(std::size(keyCodes));++i)if(gui::Selectable(keyLabels[i],keyCodes[i]==edit.text))edit.text=keyCodes[i];
            gui::EndCombo();
        }
        break;
    case LOp::Every:case LOp::After:
        numeric(op==LOp::Every?"间隔（秒）":"延时（秒）",edit.value,.01f);break;
    case LOp::OnTouch:case LOp::OnLeave:case LOp::IfTag:
        input(op==LOp::IfTag?"物理标签":"对方的物理标签",op==LOp::IfTag?"标签名称":"留空匹配全部");
        existing("从物理体选择");
        break;
    case LOp::AddValue:case LOp::SetValue:case LOp::IfValue:
        input("共享变量","变量名称");existing("使用已有变量");
        settings(op==LOp::IfValue?"大于或等于":op==LOp::AddValue?"增量":"设为");
        if(s.running){
            auto& vars=s.game.world().variables;
            auto it=vars.find(edit.text);gui::Text("当前值   %.4g",it!=vars.end()?it->second:0.);
        }
        break;
    case LOp::Send:case LOp::OnSignal:
        input("信号主题","信号名称");existing("使用已有信号");
        if(op==LOp::Send)settings("发送值");
        gui::TextWrapped("接收后可读取同名共享变量。");
        break;
    case LOp::Hint:input("提示内容","单行文字");settings("显示时长（秒）",.01f);break;
    case LOp::Tint:{
        if(!edit.input.empty())break;
        unsigned rgb=unsigned(edit.value);
        float c[]{((rgb>>16)&255)/255.f,((rgb>>8)&255)/255.f,(rgb&255)/255.f};
        heading("颜色");
        if(gui::ColorEdit3("##color",c,ImGuiColorEditFlags_DisplayHex)){
            auto byte=[](float v){return unsigned(std::clamp(v,0.f,1.f)*255+.5f);};
            edit.value=float((byte(c[0])<<16)|(byte(c[1])<<8)|byte(c[2]));
        }
        capture("color");
        break;
    }
    case LOp::AddScore:case LOp::IfScore:{
        if(!edit.input.empty())break;
        heading(op==LOp::AddScore?"分数增量":"分数大于或等于");
        int v=int(edit.value);
        if(gui::InputInt("##score",&v))edit.value=float(std::clamp(v,-1000000,1000000));
        capture("score");
        break;
    }
    case LOp::Sound:
        heading("项目音效");
        if(gui::BeginCombo("##sound",edit.text.empty()?"选择音效":edit.text.c_str())){
            if(gui::Selectable("静音",edit.text.empty()))edit.text.clear();
            for(auto& a:s.project.assets)if(a.kind==Kind::Audio&&gui::Selectable(a.name.c_str(),a.name==edit.text))edit.text=a.name;
            gui::EndCombo();
        }
        break;
    case LOp::SwitchScene:
        if(!edit.input.empty())break;
        heading("目标场景");
        if(gui::BeginCombo("##scene",nodeCaption(edit,s.project,d.spatial).c_str())){
            auto pick=[&](const Scene& sc){
                gui::PushID(sc.sceneId);
                if(gui::Selectable(sc.sceneName.c_str(),sc.sceneId==int(edit.value)))edit.value=float(sc.sceneId);
                gui::PopID();
            };
            pick(s.project);for(auto& scene:s.project.scenes)pick(scene);
            gui::EndCombo();
        }
        break;
    case LOp::Impulse:case LOp::Velocity:case LOp::MoveTo:
        numeric("X",edit.a);numeric("Y",edit.b);if(d.spatial)numeric("Z",edit.c);
        break;
    default:break;
    }
    auto* storage=gui::GetStateStorage();
    const auto token=gui::GetID("activeEditor");
    int last=storage->GetInt(token);
    if(edit!=*current){
        auto copy=graph;
        *copy.find(edit.id)=edit;
        if(d.apply(s,graph,std::move(copy),"修改节点参数",active&&last==int(active)))
            storage->SetInt(token,int(active));
    }else if(!active||last!=int(active))storage->SetInt(token,0);
    if(!logicTerminal(op)){
        gui::SeparatorText("输出");
        auto output=[&](bool alt){
            int id=alt?edit.other:edit.next;
            auto* target=graph.find(id);
            auto desc=target?std::string(opInfo(target->op).label)+"  #"+std::to_string(id):"未连接";
            gui::PushID(alt?1:0);
            if(logicBranch(op))heading(alt?"否":"是");else gui::SetNextItemWidth(-1);
            if(gui::BeginCombo("##dest",desc.c_str())){
                int next=-1;
                if(gui::Selectable("断开",!id))next=0;
                for(auto& n:graph.nodes)if(!logicSource(n.op)&&n.id!=edit.id){
                    auto label=std::string(opInfo(n.op).label)+"  #"+std::to_string(n.id);
                    if(gui::Selectable(label.c_str(),id==n.id))next=n.id;
                }
                gui::EndCombo();
                if(next!=-1)d.connect(s,graph,edit.id,alt,next);
            }
            gui::PopID();
        };
        output(false);if(logicBranch(op))output(true);
    }
    gui::Separator();
    if(op!=LOp::Function){
        if(gui::Button("复制节点",{-1,0}))d.duplicate(s,graph);
        if(gui::Button("删除节点",{-1,0}))d.remove(s,graph);
    }
    gui::EndDisabled();gui::PopID();
}

} // namespace


namespace {
void checkWiring(Session& s,LogicUi& d,const LogicGraph& graph){
    std::string error;
    if(!validateLogic(graph,error)){d.alert(error);return;}
    std::set<int> reachable;
    auto visit=[&](auto& self,int id)->void{
        if(!id||!reachable.insert(id).second)return;
        auto* n=graph.find(id);
        if(!n)return;
        self(self,n->next);self(self,n->other);
    };
    for(auto& n:graph.nodes)if(logicSource(n.op))visit(visit,n.id);
    for(auto& n:graph.nodes){
        auto show=[&](const char* text){
            d.select(n.id);d.alert("#"+std::to_string(n.id)+"    "+text);d.view.fit=true;
        };
        if(!reachable.contains(n.id)){show("这个节点尚未连接到事件");return;}
        if(logicSource(n.op)&&!n.next){show("请把事件连接到动作或条件");return;}
        if(logicBranch(n.op)&&!n.next&&!n.other){show("请连接至少一个条件分支");return;}
        if(n.op==LOp::SwitchScene&&n.input.empty()&&!s.project.scene(int(n.value))){show("请选择目标场景");return;}
        if((n.op==LOp::Send||n.op==LOp::OnSignal)&&n.text.empty()){show("请填写信号主题");return;}
        if((n.op==LOp::AddValue||n.op==LOp::IfValue||n.op==LOp::SetValue)&&n.text.empty()){show("请填写变量名");return;}
        if(opTargets(n.op)&&n.target>0&&
           (d.spatial?!s.project.space.find(n.target):!s.project.find(n.target))){show("请重新选择目标对象");return;}
    }
    if(graph.nodes.empty())d.alert("从左侧拖入一个事件节点");
    else{d.issue.clear();s.say(L"逻辑图检查通过");}
}

void nodeLibrary(LogicUi& d,int& click,float unit){
    gui::TextDisabled("节点库");
    gui::SetNextItemWidth(-1);
    gui::InputTextWithHint("##search","搜索节点",&d.filter);
    gui::BeginChild("##items",{},ImGuiChildFlags_None);
    gui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,3*unit});
    for(int g=0;g<int(std::size(opGroups));++g){
        bool named=false;
        for(const auto& spec:logicCatalog()){
            const auto op=spec.op;
            const int i=int(op);
            if(!availableOp(op,!d.function.empty())||int(spec.group)!=g)continue;
            if(!d.filter.empty()&&std::string_view(spec.label).find(d.filter)==std::string_view::npos&&
               spec.key.find(d.filter)==std::string_view::npos)continue;
            if(!named){gui::SeparatorText(opGroups[g]);named=true;}
            gui::PushID(i);
            const auto ul=gui::GetCursorScreenPos();
            const float row=27*unit;
            const float line=gui::GetContentRegionAvail().x;
            if(gui::Selectable("##add",false,0,{line,row}))click=i;
            if(d.scrollTo==i){
                gui::SetScrollHereY(.5f);
                if(--d.revealFrames<=0)d.scrollTo=-1;
            }
            if(gui::IsItemVisible()){
                d.palette[i]={ul.x,ul.y,line,row};
                auto* dl=gui::GetWindowDrawList();
                dl->AddRectFilled({ul.x+4*unit,ul.y+7*unit},{ul.x+8*unit,ul.y+20*unit},opColor(op),2*unit);
                dl->AddText({ul.x+16*unit,ul.y+(row-gui::GetFontSize())*.5f},ink,spec.label);
            }
            if(!gui::IsMouseDown(0)&&gui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                gui::SetTooltip("%s",spec.help);
            if(gui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoDisableHover)){
                gui::SetDragDropPayload("FUYA_LOGIC_OP",&i,sizeof i);
                gui::TextColored(gui::ColorConvertU32ToFloat4(opColor(op)),"%s",spec.label);
                gui::EndDragDropSource();
            }
            gui::PopID();
        }
    }
    gui::PopStyleVar();gui::EndChild();
}

void logicSurface(App& app,LogicUi& d,LogicGraph& graph,ImVec2 size,int click,bool keys){
    const float unit=app.scale;
    auto& session=app.s;
    const bool edit=!session.running;
    auto& io=gui::GetIO();
    auto& view=d.view;
    auto top=gui::GetCursorScreenPos();
    const ImVec2 end{top.x+size.x,top.y+size.y};
    app.logicCanvas={top.x,top.y,size.x,size.y};
    const ImVec2 rel{io.MousePos.x-top.x,io.MousePos.y-top.y};
    gui::InvisibleButton("##logic_graph",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle|ImGuiButtonFlags_MouseButtonRight);
    bool hover=gui::IsItemHovered();
    if(view.fit||app.logicFitNext){
        view.frame(graph,size,unit,nodeW,nodeH);
        app.logicFitNext=false;view.fit=false;
    }
    if(d.center){
        if(auto* node=graph.find(d.center)){
            view.zoom=unit;
            view.origin={size.x*.5f-(node->x+nodeW*.5f)*view.zoom,
                         size.y*.5f-(node->y+nodeH*.5f)*view.zoom};
        }
        d.center=0;
    }
    if(hover&&io.MouseWheel!=0)view.rescale(std::pow(1.14f,io.MouseWheel),rel,unit);
    if(hover&&gui::IsMouseClicked(2))d.pan=true;
    if(d.pan&&(gui::IsMouseDown(2)||gui::IsMouseDown(0))){
        view.origin.x+=io.MouseDelta.x;view.origin.y+=io.MouseDelta.y;
    }else d.pan=false;
    const auto cursor=view.local(rel);
    if(edit&&gui::BeginDragDropTarget()){
        if(auto* payload=gui::AcceptDragDropPayload("FUYA_LOGIC_OP");payload&&payload->DataSize==sizeof(int)){
            int op=*static_cast<const int*>(payload->Data);
            if(op>=0&&op<opCount)d.add(session,graph,LOp(op),cursor);
        }
        gui::EndDragDropTarget();
    }
    if(edit&&click>=0){
        auto where=view.local({size.x*.5f,size.y*.5f});
        if(auto* selected=graph.find(d.selected)){
            where={selected->x+nodeW*1.5f+32,selected->y+nodeH*.5f};
        }
        for(size_t i=0;i<graph.nodes.size();++i){
            bool occupied=std::any_of(graph.nodes.begin(),graph.nodes.end(),[&](auto& n){
                return std::abs(where.x-n.x-nodeW*.5f)<nodeW&&std::abs(where.y-n.y-nodeH*.5f)<nodeH;
            });
            if(!occupied)break;
            where.y+=nodeH+24;
        }
        d.add(session,graph,LOp(click),where);
        app.logicFitNext=true;
    }
    const float z=view.zoom;
    auto pin=[&](const Node& n,int socket)->ImVec2{
        auto point=app.logicPin(n.id,socket);
        return {point.x,point.y};
    };
    auto hoverPin=[&](ImVec2 pt){
        const float dx=pt.x-io.MousePos.x,dy=pt.y-io.MousePos.y;
        const float radius=std::max(8*unit,10*z);
        return dx*dx+dy*dy<=radius*radius;
    };
    auto position=[&](const Node& n){
        d.cards[n.id]={top.x+view.origin.x+n.x*z,top.y+view.origin.y+n.y*z,nodeW*z,nodeH*z};
        if(logicBranch(n.op))d.branches.insert(n.id);
    };
    for(auto& n:graph.nodes)position(n);
    int hit{},socket{};
    if(hover)for(auto it=graph.nodes.rbegin();it!=graph.nodes.rend();++it){
        const auto& n=*it;
        if(!logicTerminal(n.op)&&hoverPin(pin(n,1)))socket=1;
        else if(logicBranch(n.op)&&hoverPin(pin(n,2)))socket=2;
        else if(!logicSource(n.op)&&hoverPin(pin(n,0)))socket=-1;
        if(socket||d.cards[n.id].hit({io.MousePos.x,io.MousePos.y})){hit=n.id;break;}
    }
    if(keys&&gui::IsKeyPressed(ImGuiKey_Escape,false))d.release();
    if(edit&&hover&&gui::IsMouseClicked(1)){
        d.select(hit);
        if(hit)gui::OpenPopup("##editNode");
        else{d.dragAnchor=cursor;gui::OpenPopup("##createNode");}
    }else if(hover&&gui::IsMouseClicked(0)){
        d.select(hit);
        if(!hit)d.pan=true;
        else if(edit&&socket>0){
            if(io.KeyAlt)d.connect(session,graph,hit,socket==2,0);
            else{d.wire=hit;d.alternate=socket==2;}
        }else if(edit&&io.KeyAlt&&socket==-1){
            auto copy=graph;
            for(auto& n:copy.nodes){
                if(n.next==hit)n.next=0;
                if(n.other==hit)n.other=0;
            }
            d.apply(session,graph,std::move(copy),"断开所有输入");
        }else if(edit&&socket==0){
            auto* node=graph.find(hit);d.moving=hit;
            d.dragAnchor={cursor.x-node->x,cursor.y-node->y};
        }
    }
    if(edit&&d.moving&&gui::IsMouseDragging(0,2))if(auto* n=graph.find(d.moving)){
        if(!d.dragged){session.mark("移动节点");d.dragged=true;}
        n->x=std::clamp(cursor.x-d.dragAnchor.x,-8192.f,8192.f);
        n->y=std::clamp(cursor.y-d.dragAnchor.y,-8192.f,8192.f);
        position(*n);
    }
    if(gui::IsMouseReleased(0)){
        if(edit&&d.wire&&hit)d.connect(session,graph,d.wire,d.alternate,hit);
        d.release();
    }
    if(!gui::IsMouseDown(0)&&!gui::IsMouseDown(2))d.release();
    if(hover&&socket)gui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if(hit&&!d.wire&&!d.moving&&gui::IsItemHovered(ImGuiHoveredFlags_DelayShort)){
        if(auto* n=graph.find(hit)){
            gui::BeginTooltip();gui::PushTextWrapPos(335*unit);
            gui::TextUnformatted(opInfo(n->op).help);
            auto summaryText=nodeCaption(*n,session.project,d.spatial);
            gui::TextDisabled("%s",summaryText.c_str());
            gui::PopTextWrapPos();gui::EndTooltip();
        }
    }
    auto* dl=gui::GetWindowDrawList();
    dl->PushClipRect(top,end,true);
    dl->AddRectFilled(top,end,ground,5);
    float grid=24*z;
    while(grid<13*unit)grid*=2;
    for(float x=std::fmod(view.origin.x,grid);x<size.x;x+=grid)
        for(float y=std::fmod(view.origin.y,grid);y<size.y;y+=grid)
            dl->AddRectFilled({top.x+x,top.y+y},{top.x+x+1.6f,top.y+y+1.6f},IM_COL32(58,72,91,230));
    const GraphState emptyPath;
    Painter painter{dl,top,z,0,emptyPath};
    std::set<int> incoming;
    for(auto& n:graph.nodes){
        auto path=std::find(d.trace.begin(),d.trace.end(),n.id);
        for(int port=1;port<=2;++port){
            int target=port==1?n.next:n.other;
            if(!target)continue;
            if(auto* to=graph.find(target)){
                bool hot=path!=d.trace.end()&&path+1!=d.trace.end()&&*(path+1)==target;
                incoming.insert(target);
                painter.cable(pin(n,port),pin(*to,0),logicBranch(n.op)?(port==2?rose:mint):IM_COL32(134,173,214,255),hot);
            }
        }
    }
    if(d.wire)if(auto* src=graph.find(d.wire))painter.cable(pin(*src,d.alternate?2:1),io.MousePos,ink,true);
    for(auto& n:graph.nodes){
        auto box=d.cards[n.id];
        auto at=[&](float x,float y){return ImVec2(box.x+x*z,box.y+y*z);};
        if(!gui::IsRectVisible(at(0,0),at(nodeW,nodeH)))continue;
        bool branch=logicBranch(n.op);
        bool highlight=std::find(d.trace.begin(),d.trace.end(),n.id)!=d.trace.end();
        bool selected=d.selected==n.id;
        bool stopped=d.stopped==n.id;
        if(stopped)dl->AddRectFilled(at(-6,-6),at(nodeW+6,nodeH+6),IM_COL32(251,173,64,52),11*z);
        bool over=hit==n.id;
        ImU32 tint=opColor(n.op);
        dl->AddRectFilled(at(2,5),at(nodeW+2,nodeH+5),IM_COL32(0,0,0,85),7*z);
        dl->AddRectFilled(at(0,0),at(nodeW,nodeH),highlight?IM_COL32(25,69,62,255):panel,7*z);
        dl->AddRectFilled(at(0,0),at(nodeW,34),(tint&0xffffffu)|0x25000000u,7*z,ImDrawFlags_RoundCornersTop);
        dl->AddRect(at(0,0),at(nodeW,nodeH),stopped?amber:selected?ink:highlight?mint:over?tint:IM_COL32(72,91,111,255),7*z,0,stopped?3.f:selected||highlight?2.f:1.f);
        if(n.breakpoint){
            dl->AddCircleFilled(at(5,2),std::max(5.f,8.f*z),ground);
            dl->AddCircleFilled(at(5,2),std::max(4.f,6.f*z),IM_COL32(255,82,101,255));
        }
        if(stopped)dl->AddTriangleFilled(at(-27,26),at(-10,37),at(-27,48),amber);
        if(z>.30f){
            auto label=[&](float x,float y,float fontSize,ImU32 color,const char* t){
                dl->AddText(gui::GetFont(),fontSize*z,at(x,y),color,t);
            };
            if(branch)dl->AddQuadFilled(at(17,9),at(25,17),at(17,25),at(9,17),tint);
            else if(logicSource(n.op))dl->AddTriangleFilled(at(11,10),at(24,17),at(11,24),tint);
            else if(logicTerminal(n.op))dl->AddRectFilled(at(11,11),at(23,23),tint,1);
            else dl->AddCircleFilled(at(17,17),5*z,tint);
            label(31,8,17,ink,opInfo(n.op).label);
            if(branch){label(144,11,15,mint,"是");label(144,47,15,rose,"否");}
            else label(126,10,14,muted,("#"+std::to_string(n.id)).c_str());
            if(n.op==LOp::Tint)dl->AddCircleFilled(at(20,54),7*z,ImGui::ColorConvertFloat4ToU32({
                float((unsigned(n.value)>>16)&255)/255,float((unsigned(n.value)>>8)&255)/255,float(unsigned(n.value)&255)/255,1}));
            dl->PushClipRect(at(10,35),at(branch?138.f:162.f,nodeH),true);
            label(n.op==LOp::Tint?34.f:13.f,45,15,highlight?mint:muted,nodeCaption(n,session.project,d.spatial).c_str());
            dl->PopClipRect();
        }
        if(!logicSource(n.op))painter.port(pin(n,0),muted,incoming.contains(n.id),over&&(socket==-1||d.wire));
        if(!logicTerminal(n.op))painter.port(pin(n,1),branch?mint:tint,n.next!=0,over&&socket==1);
        if(branch)painter.port(pin(n,2),rose,n.other!=0,over&&socket==2);
    }
    if(graph.nodes.empty()){
        const char* hint=edit?"从左侧拖入事件和动作，再连接端口":"没有节点";
        auto sz=gui::CalcTextSize(hint);
        dl->AddText({top.x+(size.x-sz.x)*.5f,top.y+(size.y-sz.y)*.5f},muted,hint);
    }
    dl->AddRect(top,end,IM_COL32(56,71,93,255),5);dl->PopClipRect();
    if(edit&&gui::BeginPopup("##createNode")){
        for(int g=0;g<int(std::size(opGroups));++g)if(gui::BeginMenu(opGroups[g])){
            for(const auto& spec:logicCatalog())
                if(int(spec.group)==g&&availableOp(spec.op,!d.function.empty())&&gui::MenuItem(spec.label))
                    d.add(session,graph,spec.op,d.dragAnchor);
            gui::EndMenu();
        }
        finishPopup();
    }
    if(edit&&gui::BeginPopup("##editNode")){
        if(auto* n=graph.find(d.selected)){
            auto item=*n;
            if(item.next&&gui::MenuItem(logicBranch(item.op)?"断开是分支":"断开输出"))d.connect(session,graph,item.id,false,0);
            if(item.other&&gui::MenuItem("断开否分支"))d.connect(session,graph,item.id,true,0);
            if(gui::MenuItem(item.breakpoint?"取消断点":"设置断点","F9"))d.toggleBreak(session,graph);
            if(item.op!=LOp::Function){
                if(gui::MenuItem("复制节点","Ctrl+D"))d.duplicate(session,graph);
                if(gui::MenuItem("删除节点","Del"))d.remove(session,graph);
            }
        }else gui::CloseCurrentPopup();
        finishPopup();
    }
}
} // namespace

void App::logicEditor(){
    logicCanvas={};
    if(!logicVisible||!logicUi)return;
    auto& d=*logicUi;
    d.palette={};d.cards.clear();d.branches.clear();
    auto* component=d.resolve(s);
    if(!component){
        logicVisible=false;logicUi.reset();return;
    }
    if(!currentLogicGraph()){selectLogicFunction("");logicFitNext=true;}
    d.stopped=0;
    if(s.running){
        const auto& world=s.game.world();
        const auto& t=world.logicTrace;
        if(world.sceneId!=d.sceneId){d.trace.clear();d.signal.clear();}
        else if(t.owner==d.owner&&t.slot==d.slot&&t.spatial==d.spatial&&t.function==d.function){
            d.trace=t.path;d.signal=t.signal;d.lastSignal=t.at;
            if(s.game.logicPaused())d.stopped=t.node;
        }
        d.release();
    }else{d.trace.clear();d.signal.clear();d.lastSignal=-1;}
    const auto* vp=gui::GetMainViewport();
    const auto area=vp->WorkSize;
    const ImVec2 preferred{std::min(1420*scale,std::max(320.f,area.x-36*scale)),
                           std::min(850*scale,std::max(265.f,area.y-52*scale))};
    gui::SetNextWindowSize(preferred,ImGuiCond_FirstUseEver);
    gui::SetNextWindowSizeConstraints({std::min(preferred.x,728*scale),std::min(preferred.y,375*scale)},area);
    if(d.requestFocus){
        gui::SetNextWindowCollapsed(false);gui::SetNextWindowFocus();gui::SetNextWindowPos(vp->GetWorkCenter(),ImGuiCond_Appearing,{.5f,.5f});
        d.requestFocus=false;
    }
    std::string caption="组件逻辑    /    "+objectLabel(*d.scope(s),d.spatial,d.owner)+"    /    "+std::to_string(d.slot+1)+"###FuyaComponentLogic";
    if(!gui::Begin(caption.c_str(),&logicVisible,ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoScrollbar)){
        gui::End();return;
    }
    bool focused=gui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    graphFocused|=focused;
    auto& io=gui::GetIO();
    bool keys=focused&&!io.WantTextInput&&!gui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup);
    gui::PushStyleVar(ImGuiStyleVar_FramePadding,{8*scale,4*scale});
    functionBar(*this,d,*component);
    gui::SameLine();
    auto& graph=*currentLogicGraph();
    if(keys&&!s.running){
        if(gui::IsKeyPressed(ImGuiKey_F9,false))d.toggleBreak(s,graph);
        if(gui::IsKeyPressed(ImGuiKey_Delete,false))d.remove(s,graph);
        if(io.KeyCtrl&&gui::IsKeyPressed(ImGuiKey_D,false))d.duplicate(s,graph);
        if(io.KeyCtrl&&(gui::IsKeyPressed(ImGuiKey_Z)||gui::IsKeyPressed(ImGuiKey_Y)))d.release();
    }
    if(!s.running){
    gui::BeginDisabled(!s.undoCount());
    bool back=gui::Button("撤销");gui::EndDisabled();
    gui::SameLine();gui::BeginDisabled(s.running||!s.redoCount());
    bool forward=gui::Button("重做");gui::EndDisabled();
    if(back||forward){
        d.release();d.issue.clear();
        gui::PopStyleVar();gui::End();
        go(back?Op::Undo:Op::Redo);
        return;
    }
    gui::SameLine();
    }else if(s.game.logicPaused()){
        bool one=gui::Button("单步");
        gui::SetItemTooltip("运行一个节点    F10");
        gui::SameLine();
        bool resume=gui::Button("继续");
        gui::SetItemTooltip("继续到下一个断点    P");
        gui::SameLine();
        if(one||resume){s.game.resumeLogic(one);s.paused=false;d.stopped=0;}
    }
    if(gui::Button("适配画布")||(keys&&gui::IsKeyPressed(ImGuiKey_F,false)))logicFitNext=true;
    gui::SetItemTooltip("F 适配画布    滚轮缩放    拖动空白处平移");
    if(!s.running){
        gui::SameLine();
        if(gui::Button("检查连线"))checkWiring(s,d,graph);
        gui::SetItemTooltip("定位未接入事件的节点、空分支和缺失目标");
    }
    if(gui::GetContentRegionAvail().x>764*scale){
        gui::SameLine();gui::TextDisabled("%d%%    %d 节点",int(std::round(100*d.view.zoom/scale)),int(graph.nodes.size()));
    }
    if(!component->enabled){gui::SameLine();gui::TextColored({1,.7f,.3f,1},"已停用");}
    if(s.running){
        gui::SameLine();
        if(s.game.logicPaused())gui::TextColored({1,.75f,.34f,1},"已暂停    #%d",s.game.world().logicTrace.node);
        else if(!d.trace.empty())gui::TextColored({.32f,.87f,.72f,1},"执行追踪   %.2f s   %d 节点",d.lastSignal,int(d.trace.size()));
        else gui::TextDisabled("等待事件");
    }else if(gui::GetContentRegionAvail().x>1130*scale){
        gui::SameLine();gui::TextDisabled("拖放添加    拖动端口连线    Alt + 单击断开    Delete 删除");
    }
    gui::Separator();
    auto size=gui::GetContentRegionAvail();
    auto gap=gui::GetStyle().ItemSpacing;
    float bar=gui::GetTextLineHeight()+gap.y*2;
    float body=std::max(48.f,size.y-bar);
    float left=std::min(166*scale,size.x*.22f);
    float right=std::min(214*scale,size.x*.29f);
    float middle=size.x-left-right-gap.x*2;
    int click=-1;
    if(middle>48){
        gui::BeginChild("##logicShelf",{left,body},ImGuiChildFlags_Borders,ImGuiWindowFlags_NoScrollbar);
        if(s.running)debugPanel(*this,d);
        else nodeLibrary(d,click,scale);
        gui::EndChild();
        gui::SameLine();
        auto& shownGraph=*currentLogicGraph();
        logicSurface(*this,d,shownGraph,{middle,body},click,keys);
        gui::SameLine();
        gui::BeginChild("##logicDetails",{right,body},ImGuiChildFlags_Borders);
        gui::PushID(d.function.c_str());
        componentDetails(s,d,shownGraph,*component);
        gui::PopID();
        gui::EndChild();
    }
    if(!d.issue.empty())gui::TextColored({1,.57f,.46f,1},"%s",d.issue.c_str());
    else if(s.running&&!d.signal.empty())gui::Text("最近信号    %s",d.signal.c_str());
    else if(d.wire)gui::TextColored({.35f,.84f,.98f,1},"拖向目标节点完成连接，Esc 取消");
    else{
        int events=0,connected=0;
        for(auto& n:graph.nodes)if(logicSource(n.op)){++events;if(n.next)++connected;}
        if(d.function.empty())gui::TextDisabled("已连接事件   %d / %d",connected,events);
        else gui::TextDisabled("函数图   %d 节点",int(graph.nodes.size()));
        if(!s.running){gui::SameLine();gui::TextDisabled("    右键添加    Ctrl+D 复制    F 适配    F6 试玩");}
    }
    gui::PopStyleVar();
    gui::End();
}
} // namespace studio
