#include "editor.hpp"
#include "inspector.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "backends/imgui_impl_win32.h"
#include <format>
#include <fstream>
#include <stdexcept>
#include <shobjidl.h>
#include <shellapi.h>
#include "fuya/windows_diagnostics.hpp"
#include <cmath>
#include <ctime>

namespace studio {
namespace ui=ImGui;
namespace {
fuya::diagnostics::Summary previousCrash;
ImVec4 color(unsigned n,float alpha=1.f){
    return {float((n>>16)&255)/255,float((n>>8)&255)/255,float(n&255)/255,alpha};
}
const auto azure=color(0x69abff), white=color(0xf3f7ff), aqua=color(0x61e4bc);
constexpr ImGuiWindowFlags plain=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
    ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus|
    ImGuiWindowFlags_NoNavFocus|ImGuiWindowFlags_NoScrollWithMouse;
void strip(const char* name,ImGuiViewport* vp,float y,float h,unsigned bg){
    ui::SetNextWindowPos({vp->Pos.x,vp->Pos.y+y});ui::SetNextWindowSize({vp->Size.x,h});
    ui::SetNextWindowViewport(vp->ID);
    ui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));ui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ui::PushStyleColor(ImGuiCol_WindowBg,color(bg));
    ui::PushStyleVar(ImGuiStyleVar_WindowMinSize,ImVec2(1,1));
    ui::Begin(name,nullptr,plain);
    ui::PopStyleColor();ui::PopStyleVar(3);
}
// Translate window names and selected-tab hashes together. Keep the on-disk
// format compatible with earlier builds, including detached windows.
void layoutNames(std::string& ini,bool saving){
    auto replace=[&](const std::string& from,const std::string& to){
        for(size_t pos=0;(pos=ini.find(from,pos))!=std::string::npos;pos+=to.size())
            ini.replace(pos,from.size(),to);
    };
    for(int i=0;i<PanelCount;++i){
        auto from=saving?panels[i]:savedPanels[i];
        auto to=saving?savedPanels[i]:panels[i];
        if(std::string_view(from)==to)continue;
        replace(std::format("[Window][{}]",from),std::format("[Window][{}]",to));
        replace(std::format("Selected=0x{:08X}",ImHashStr(from)),std::format("Selected=0x{:08X}",ImHashStr(to)));
    }
}
struct Example {const char* label;Op op;};
constexpr Example samples3D[]{
    {"暮光石庭 · 素材对照",Op::Gallery},
    {"岩冠之境",Op::SummitGame},{"霜岭遗境",Op::FrostGame},{"曙光边境",Op::WildsGame},
    {"潮汐之境",Op::TidesGame},{"苍岚远境",Op::HorizonGame},{"雾海行纪",Op::FrontierGame},
    {"逐光之誓",Op::Dawn},{"长风谷",Op::Highlands},{"风塔遗迹",Op::Ruins},{"云端回路",Op::Island}
};
constexpr Example samples2D[]{
    {"裂核行动 · 物理弹射",Op::Reactor},{"星潮信使 · 多场景",Op::Example},{"星海拾光 · 单场景",Op::Classic}
};
void hint(const char* s){if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort))ui::SetTooltip("%s",s);}
}


namespace {
void pickProjectFolder(HWND owner,std::string& dir){
    IFileOpenDialog* picker{};
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker))))return;
    DWORD options{};picker->GetOptions(&options);
    picker->SetOptions(options|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT);
    picker->SetTitle(L"选择项目存放目录");
    IShellItem* initial{};
    if(SUCCEEDED(SHCreateItemFromParsingName(wide(dir).c_str(),nullptr,IID_PPV_ARGS(&initial)))){
        picker->SetFolder(initial);initial->Release();
    }
    IShellItem* item{};
    if(SUCCEEDED(picker->Show(owner))&&SUCCEEDED(picker->GetResult(&item))){
        PWSTR path{};
        if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))){dir=utf8(path);CoTaskMemFree(path);}
        item->Release();
    }
    picker->Release();
}
// Normalised artwork stays sharp at any DPI, including narrow launcher windows.
void templateArt(ImDrawList* d,ImVec2 a,ImVec2 b,int kind){
    const float w=b.x-a.x,h=b.y-a.y,k=h/100;
    auto pt=[&](float x,float y){return ImVec2(a.x+w*.5f+x*k,a.y+y*k);};
    auto col=[](int rgb,int alpha=255){return IM_COL32((rgb>>16)&255,(rgb>>8)&255,rgb&255,alpha);};
    auto top=col(kind==0?0x0b2740:kind==1?0x212446:0x323453);
    auto bottom=col(kind==0?0x185769:kind==1?0x544885:0xd68668);
    d->PushClipRect(a,b,true);
    d->AddRectFilledMultiColor(a,b,top,top,bottom,bottom);
    for(int i=0;i<31;++i)d->AddCircleFilled({a.x+std::fmod(float(13+i*179),w),a.y+(i*37%73)*k},(i%6?0.75f:1.4f)*k,col(0xddeaff,80+i*5),6);
    if(kind==0){
        for(int i=0;i<3;++i){
            auto t=pt(-22.f-i*5,60.f+i*7);
            d->AddLine({t.x-53*k,t.y+32*k},t,col(0x49fbd9,180-i*42),k*(4-i));
        }
        d->AddTriangleFilled(pt(33,17),pt(-32,42),pt(-6,56),col(0xf2ffff));
        d->AddTriangleFilled(pt(33,17),pt(-6,56),pt(6,83),col(0x4dcfdc));
        d->AddTriangleFilled(pt(33,17),pt(-6,56),pt(-22,69),col(0x13929c));
        for(auto q:{pt(50,69),pt(-55,24),pt(69,43)}){
            d->AddQuadFilled({q.x-6*k,q.y},{q.x,q.y-8*k},{q.x+6*k,q.y},{q.x,q.y+8*k},col(0xffdb81));
            d->AddCircle(q,10*k,col(0xffda77,80));
        }
    }else if(kind==1){
        for(int i=-5;i<=5;++i){
            d->AddLine(pt(-140,31+i*13.f),pt(140,160+i*13.f),col(0xbcb5ff,42),k);
            d->AddLine(pt(140,31+i*13.f),pt(-140,160+i*13.f),col(0xbcb5ff,42),k);
        }
        auto block=[&](float x,float y,float r){
            auto p=[&](float u,float v){return pt(x+r*u,y+r*v);};
            d->AddQuadFilled(p(0,0),p(1,.5),p(0,1),p(-1,.5),col(0xe1e4ff));
            d->AddQuadFilled(p(-1,.5),p(0,1),p(0,2),p(-1,1.5),col(0x9a98ff));
            d->AddQuadFilled(p(0,1),p(1,.5),p(1,1.5),p(0,2),col(0x5340c4));
        };
        block(-7,11,36);block(43,49,18);block(-53,58,14);
    }else{
        d->AddCircleFilled(pt(26,41),22*k,col(0xffda9c),48);
        for(int z=0;z<3;++z){
            auto shade=col(z==0?0x765573:z==1?0x444469:0x222b49);
            for(int i=-5;i<=5;++i){
                float x=i*45.f+z*13;
                d->AddTriangleFilled(pt(x-65,108),pt(x,36.f+z*17+float((i*i*9+z)%19)),pt(x+65,108),shade);
            }
        }
        d->AddTriangleFilled(pt(-145,107),pt(-20,60),pt(94,107),col(0x172338));
        d->AddRectFilled(pt(-32,33),pt(-8,67),col(0x172338));
        d->AddTriangleFilled(pt(-38,35),pt(-20,14),pt(-2,35),col(0x172338));
        d->AddRectFilled(pt(-24,44),pt(-16,60),col(0xffce8b));
        for(float x:{-74.f,-54.f,42.f,62.f,78.f}){
            float y=std::abs(x)*.4f+17;
            d->AddTriangleFilled(pt(x-14,102),pt(x,y),pt(x+14,102),col(0x162136));
        }
    }
    d->PopClipRect();
}
}

void App::hubView(){
    auto* vp=ui::GetMainViewport();
    if(dockRoot&&ui::DockBuilderGetNode(dockRoot)){
        strip("###fuya-dock",vp,0,1,0x0e131d);
        ui::DockSpace(dockRoot,{1,1},ImGuiDockNodeFlags_KeepAliveOnly);ui::End();
    }
    auto& io=ui::GetIO();
    const bool popup=ui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup);
    if(!popup&&ui::IsKeyPressed(ImGuiKey_Escape)&&!io.WantTextInput&&!s.document.empty())hub.visible=false;
    if(!popup&&io.KeyCtrl&&ui::IsKeyPressed(ImGuiKey_N)){chooseTemplate(Op::New);hub.requestFocus=true;}
    bool open=!popup&&io.KeyCtrl&&ui::IsKeyPressed(ImGuiKey_O);
    ui::SetNextWindowPos(vp->Pos);ui::SetNextWindowSize(vp->Size);ui::SetNextWindowViewport(vp->ID);
    ui::PushStyleColor(ImGuiCol_WindowBg,color(0x0e131d));
    ui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ui::Begin("###projectHub",nullptr,plain&~(ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse));
    ui::PopStyleVar();ui::PopStyleColor();
    hub.buttons.fill({});
    auto capture=[&](int i){
        auto p=ui::GetItemRectMin(),size=ui::GetItemRectSize();
        hub.buttons[i]={p.x,p.y,size.x,size.y};
    };
    auto* draw=ui::GetWindowDrawList();
    const float unit=scale,full=vp->Size.x,content=std::min(full-56*unit,1170*unit);
    const bool stacked=content<866*unit;
    const float gap=22*unit;
    const float left=stacked?content:std::floor(content*.375f),right=stacked?content:content-gap-left;
    const float px=(full-content)*.5f;
    const float py=std::max(23*unit,(vp->Size.y-664*unit)*.43f);
    const float ph=std::max(551*unit,ui::GetFontSize()*10+410*unit);
    auto title=[&](const char* value,float size){ui::PushFont(bold,size);ui::TextUnformatted(value);ui::PopFont();};
    auto pos=[&](float x,float y){ui::SetCursorPos({x,y});};
    pos(px,py);auto logo=ui::GetCursorScreenPos();
    auto pt=[&](float x,float y){return ImVec2(logo.x+x*unit,logo.y+y*unit);};
    draw->AddQuadFilled(pt(0,37),pt(13,0),pt(25,0),pt(12,37),IM_COL32(94,172,255,255));
    draw->AddQuadFilled(pt(12,0),pt(45,0),pt(41,10),pt(9,10),IM_COL32(94,172,255,255));
    draw->AddQuadFilled(pt(22,17),pt(36,17),pt(32,27),pt(18,27),IM_COL32(86,229,197,255));
    pos(px+58*unit,py);title("Fuya Engine",31);
    ui::SameLine(0,14*unit);ui::TextColored(azure,FUYA_VERSION);
    if(!previousCrash.file.empty()){
        ui::SameLine(0,12*unit);
        if(ui::SmallButton("崩溃诊断"))ui::OpenPopup("##diagnostic");
        if(ui::BeginPopup("##diagnostic")){
            ui::TextUnformatted("最近一次本地崩溃");
            ui::Separator();
            ui::TextUnformatted(previousCrash.text.c_str());
            if(ui::Button("复制摘要"))ui::SetClipboardText(previousCrash.text.c_str());
            ui::SameLine();
            if(ui::Button("打开诊断目录")){
                auto folder=previousCrash.file.parent_path();
                if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                    hub.error="无法打开诊断目录";
            }
            ui::EndPopup();
        }
    }
    if(!s.document.empty()){
        pos(px+content-154*unit,py);
        if(ui::Button("返回编辑器",{154*unit,36*unit}))hub.visible=false;
        hint("返回当前项目    Esc");
    }
    const float top=py+66*unit;
    ui::PushStyleColor(ImGuiCol_ChildBg,color(0x171f2c));
    ui::PushStyleColor(ImGuiCol_Border,color(0x293447));
    ui::PushStyleVar(ImGuiStyleVar_WindowPadding,{24*unit,22*unit});
    ui::PushStyleVar(ImGuiStyleVar_ChildRounding,12*unit);
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{10*unit,8*unit});
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{10*unit,10*unit});
    const float row=38*unit;
    pos(px,top+(stacked?ph+gap:0));
    fs::path recent,forget;int restore=-1,dropBackup=-1;
    if(ui::BeginChild("##recent",{left,stacked?375*unit:ph},ImGuiChildFlags_Borders)){
        auto width=ui::GetContentRegionAvail().x;
        title("最近项目",22);
        ui::SetNextItemWidth(-1);
        ui::InputTextWithHint("##recentSearch","搜索名称或路径",&hub.filter);
        if(ui::BeginChild("##recentList",{0,-row-gap})){
            for(size_t i=0;i<hub.rescues.size();++i){
                const auto& item=hub.rescues[i];
                ui::PushID(int(i));
                ui::TextColored(color(0xffc579),"待恢复  ·  %s",item.title.c_str());
                ui::TextDisabled("%s",utf8(item.document.filename().wstring()).c_str());
                auto stamp=std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(item.time));
                ui::SetItemTooltip("%s",utf8(item.document.wstring()).c_str());
                std::tm local{};localtime_s(&local,&stamp);
                ui::TextDisabled("%04d-%02d-%02d   %02d:%02d",1900+local.tm_year,1+local.tm_mon,local.tm_mday,local.tm_hour,local.tm_min);
                if(ui::Button("恢复为独立副本",{-86*unit,0}))restore=int(i);
                if(!i)capture(2);
                hint("原项目保持不变。如果最近备份损坏，会尝试前一份");
                ui::SameLine();
                if(ui::Button("丢弃…",{-1,0})&&MessageBoxW(window,
                    (L"删除「"+wide(item.title)+L"」所选编辑会话的自动备份？原项目文件会保留。").c_str(),
                    L"丢弃备份",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)==IDYES)dropBackup=int(i);
                ui::Separator();ui::PopID();
            }
            if(hub.recent.empty()&&hub.rescues.empty()){
                auto room=ui::GetContentRegionAvail();
                auto corner=ui::GetCursorScreenPos();
                ImVec2 middle{corner.x+room.x*.5f,corner.y+room.y*.4f};
                auto* d=ui::GetWindowDrawList();
                auto point=[&](float x,float y){return ImVec2(middle.x+x*unit,middle.y+y*unit);};
                d->AddCircleFilled(middle,48*unit,ui::GetColorU32(color(0x1e2a3d)),52);
                d->AddRectFilled(point(-26,-15),point(-3,8),ui::GetColorU32(color(0x537cb5)),4*unit);
                d->AddRectFilled(point(-26,-10),point(26,18),ui::GetColorU32(color(0x537cb5)),4*unit);
                d->AddRectFilled(point(-23,-5),point(23,14),ui::GetColorU32(color(0xbedaf7)),3*unit);
                d->AddQuadFilled(point(-20,1),point(32,1),point(26,19),point(-26,19),ui::GetColorU32(color(0x77a8e4)));
                auto center=[&](float y,const char* str,unsigned tint){
                    auto pos=point(0,y);pos.x-=ui::CalcTextSize(str).x*.5f;
                    d->AddText(pos,ui::GetColorU32(color(tint)),str);
                };
                center(65,"还没有最近项目",0xd5e1f3);center(94,"可将 .fuya 文件拖到这里",0x92a2ba);
            }
            int count=0;
            for(auto& path:hub.recent){
                auto line=utf8(path.wstring());
                if(!hub.filter.empty()&&!ImStristr(line.c_str(),nullptr,hub.filter.c_str(),nullptr))continue;
                ui::PushID(line.c_str());auto at=ui::GetCursorScreenPos();
                if(ui::Selectable("##open",false,0,{0,55*unit}))recent=path;
                if(!count++)capture(3);
                ui::SetItemTooltip("%s",line.c_str());
                if(ui::BeginPopupContextItem("##recentOptions")){
                    if(ui::MenuItem("打开项目目录"))reveal(window,path.parent_path());
                    if(ui::MenuItem("从最近列表移除"))forget=path;
                    ui::EndPopup();
                }
                auto* d=ui::GetWindowDrawList();
                auto folder=path.parent_path();
                bool recovered=folder.parent_path()==workspace/L"recovered";
                auto label=utf8(path.stem().wstring());
                if(recovered)label+="    ·    恢复副本";
                if(path==s.document)label+="    ·    当前";
                d->AddText({at.x+5*unit,at.y+5*unit},ui::GetColorU32(recovered?aqua:white),label.c_str());
                auto sub=utf8(folder.wstring());
                auto limit=ui::GetContentRegionAvail().x-12*unit;
                if(ui::CalcTextSize(sub.c_str()).x>limit){
                    auto tail=utf8(folder.filename().wstring());
                    sub=utf8(folder.root_path().wstring())+"… / "+tail;
                }
                d->AddText({at.x+5*unit,at.y+30*unit},ui::GetColorU32(color(0x8c9db8)),sub.c_str());
                ui::PopID();
            }
            if(!count&&!hub.filter.empty())ui::TextDisabled("没有匹配的项目");
        }
        ui::EndChild();
        if(ui::Button("打开本地项目…",{width,row}))open=true;
        hint("打开 .fuya 项目文件    Ctrl+O");
    }
    ui::EndChild();

    pos(stacked?px:px+left+gap,top);
    bool create=false;
    if(ui::BeginChild("##start",{right,ph},ImGuiChildFlags_Borders)){
        title("新建项目",22);
        auto width=ui::GetContentRegionAvail().x;
        const float card=(width-20*unit)/3;
        const float picture=std::min(113*unit,card*.54f);
        auto* d=ui::GetWindowDrawList();
        std::string sampleName;
        for(auto ex:samples2D)if(ex.op==hub.kind)sampleName=ex.label;
        for(auto ex:samples3D)if(ex.op==hub.kind)sampleName=ex.label;
        constexpr Op choices[]{Op::New,Op::NewSpace,Op::EmptyQuest};
        constexpr const char* labels[]{"空白 2D","空白 3D","第三人称冒险"};
        ui::Spacing();
        for(int j=0;j<3;++j){
            if(j)ui::SameLine();
            ui::PushID(j);
            auto at=ui::GetCursorScreenPos();
            if(ui::InvisibleButton("##template",{card,picture+41*unit}))chooseTemplate(choices[j]);
            if(!j)capture(0);
            const bool selected=hub.kind==choices[j],hover=ui::IsItemHovered();
            if(hover)ui::SetMouseCursor(ImGuiMouseCursor_Hand);
            auto end=ui::GetItemRectMax();
            d->AddRectFilled(at,end,ui::GetColorU32(color(selected?0x233f62:hover?0x303f55:0x202b3c)),7*unit);
            templateArt(d,{at.x+3*unit,at.y+3*unit},{end.x-3*unit,at.y+picture},j);
            d->AddText({at.x+12*unit,at.y+picture+10*unit},ui::GetColorU32(selected?white:color(0xc0cede)),labels[j]);
            if(selected){
                d->AddRect(at,end,ui::GetColorU32(azure),7*unit,0,2*unit);
                ImVec2 marker{end.x-17*unit,end.y-20*unit};
                d->AddCircleFilled(marker,8*unit,ui::GetColorU32(azure));
                d->AddCircleFilled(marker,3*unit,ui::GetColorU32(white));
            }
            ui::PopID();
        }
        ui::SetNextItemWidth(-1);
        if(ui::BeginCombo("##examples",sampleName.empty()?"从示例新建…":("示例  ·  "+sampleName).c_str())){
            ui::SeparatorText("2D");
            for(auto ex:samples2D)if(ui::Selectable(ex.label,ex.op==hub.kind))chooseTemplate(ex.op);
            ui::SeparatorText("3D");
            for(auto ex:samples3D)if(ui::Selectable(ex.label,ex.op==hub.kind))chooseTemplate(ex.op);
            ui::EndCombo();
        }
        ui::Spacing();
        ui::TextDisabled("项目名称");
        if(hub.requestFocus){ui::SetKeyboardFocusHere();hub.requestFocus=false;}
        ui::SetNextItemWidth(-1);
        create=ui::InputTextWithHint("##projectName","输入名称",&hub.name,ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_AutoSelectAll);
        capture(4);
        if(ui::IsItemEdited()){hub.editName=true;hub.error.clear();}
        ui::TextDisabled("存放目录");
        ui::SetNextItemWidth(-96*unit);
        if(ui::InputText("##location",&hub.folder))hub.error.clear();
        hint(hub.folder.c_str());
        ui::SameLine();
        if(ui::Button("浏览…",{-1,0})){pickProjectFolder(window,hub.folder);hub.error.clear();}
        if(hub.kind==Op::New){
            ui::Checkbox("打开新手引导",&hub.guide);capture(5);
            ui::SameLine();ui::TextDisabled("星潮航线  ·  6 步完成收集游戏");
        }else if(hub.kind==Op::NewSpace)ui::TextDisabled("空场景 · 拖入组件，连接逻辑节点，自定义玩法");
        else if(hub.kind==Op::EmptyQuest)ui::TextDisabled("空白冒险关卡，包含角色模型和音效");
        else ui::TextDisabled("创建独立的示例副本");
        if(!hub.error.empty()){
            ui::TextColored(color(0xff9b93),"%s",hub.error.c_str());
            hint(hub.error.c_str());
        }else if(!hub.name.empty()){
            ui::TextColored(color(0x869db8),"新建文件夹   %s  /  %s.fuya",hub.name.c_str(),hub.name.c_str());
        }
        float room=ui::GetContentRegionAvail().y;
        if(room>row)ui::SetCursorPosY(ui::GetCursorPosY()+room-row);
        ui::PushStyleColor(ImGuiCol_Button,color(0x2464c7));
        ui::PushStyleColor(ImGuiCol_ButtonHovered,color(0x347ae3));
        ui::BeginDisabled(hub.name.empty()||hub.folder.empty());
        if(ui::Button("创建项目",{-1,row}))create=true;
        capture(1);ui::EndDisabled();ui::PopStyleColor(2);
    }
    ui::EndChild();
    ui::PopStyleVar(4);ui::PopStyleColor(2);
    ui::End();
    if(!forget.empty()){
        std::erase(hub.recent,forget);hub.guided.erase(forget);storeRecent();
    }
    if(dropBackup>=0){
        if(recovery::discard(workspace,hub.rescues[dropBackup]))hub.rescues.erase(hub.rescues.begin()+dropBackup);
        else hub.error="无法清理备份，请检查目录权限";
    }
    if(open)go(Op::Open);
    else if(restore>=0)restoreProject(size_t(restore));
    else if(!recent.empty()){
        if(recent==s.document)hub.visible=false;
        else openProject(recent);
    }else if(create){
        try{
            auto name=wide(hub.name);
            if(name.empty()||name.find_first_of(L"<>:\"/\\|?*")!=name.npos||name.front()==L'.')
                hub.error="项目名称不能包含路径符号或以点开头";
            else{
                const auto folder=fs::path(wide(hub.folder)).lexically_normal();
                createProject(hub.kind,folder/name/(name+L".fuya"),hub.guide);
            }
        }catch(const std::exception& ex){hub.error=ex.what();}
    }
}

void App::initUI(){
    IMGUI_CHECKVERSION();
    ui::CreateContext();
    auto& io=ui::GetIO();
    io.IniFilename=io.LogFilename=nullptr;
    io.ConfigFlags|=ImGuiConfigFlags_DockingEnable;
    if(!automated)io.ConfigFlags|=ImGuiConfigFlags_ViewportsEnable;
    io.ConfigWindowsMoveFromTitleBarOnly=true;
    io.ConfigDockingTransparentPayload=true;
    io.ConfigViewportsNoTaskBarIcon=true;
    io.ConfigInputTrickleEventQueue=true;
    io.IniSavingRate=1.5f;
    RECT desk{};SystemParametersInfoW(SPI_GETWORKAREA,0,&desk,0);
    scale=automated?1.f:std::clamp(std::min({GetDpiForWindow(window)/96.f,
        float(desk.right-desk.left)/1470,float(desk.bottom-desk.top)/860}),.93f,2.2f);
    auto& st=ui::GetStyle();
    st.FontSizeBase=17;st.FontScaleMain=scale;st.WindowPadding={12,10};
    st.WindowRounding=0;st.ChildRounding=5;st.FrameRounding=4;st.PopupRounding=6;
    st.TabRounding=4;st.GrabRounding=4;st.ScrollbarRounding=6;st.ScrollbarSize=11;
    st.WindowBorderSize=1;st.FrameBorderSize=0;st.TabBorderSize=0;
    st.TabBarBorderSize=1;st.TabBarOverlineSize=2;
    st.FramePadding={9,5};st.ItemSpacing={7,6};st.ItemInnerSpacing={6,5};
    st.IndentSpacing=16;st.DockingSeparatorSize=4;st.WindowMinSize={152,90};
    st.WindowMenuButtonPosition=ImGuiDir_Right;
    st.ScaleAllSizes(scale);
    auto& t=st.Colors;
    t[ImGuiCol_Text]=color(0xdbe3ed);t[ImGuiCol_TextDisabled]=color(0x93a2b6);
    t[ImGuiCol_WindowBg]=color(0x1a1e26);t[ImGuiCol_ChildBg]=color(0x191d25,0);
    t[ImGuiCol_PopupBg]=color(0x222933);t[ImGuiCol_MenuBarBg]=color(0x171b22);
    t[ImGuiCol_Border]=color(0x333b49);t[ImGuiCol_BorderShadow]=color(0,0);
    t[ImGuiCol_FrameBg]=color(0x11151d);t[ImGuiCol_FrameBgHovered]=color(0x2e3c4f);t[ImGuiCol_FrameBgActive]=color(0x354c68);
    t[ImGuiCol_ScrollbarBg]=color(0x171b22);t[ImGuiCol_ScrollbarGrab]=color(0x404958);
    t[ImGuiCol_Button]=color(0x29313e);t[ImGuiCol_ButtonHovered]=color(0x364d69);t[ImGuiCol_ButtonActive]=color(0x234f88);
    t[ImGuiCol_Header]=color(0x254369);t[ImGuiCol_HeaderHovered]=color(0x2b4059);t[ImGuiCol_HeaderActive]=color(0x345c8b);
    t[ImGuiCol_Separator]=color(0x343c49);t[ImGuiCol_SeparatorHovered]=azure;
    t[ImGuiCol_TitleBg]=t[ImGuiCol_Tab]=t[ImGuiCol_TabDimmed]=color(0x11151c);
    t[ImGuiCol_TitleBgActive]=color(0x232d3b);
    t[ImGuiCol_TabHovered]=color(0x293c55);
    t[ImGuiCol_TabSelected]=color(0x273345);t[ImGuiCol_TabDimmedSelected]=color(0x212836);
    t[ImGuiCol_TabSelectedOverline]=azure;t[ImGuiCol_TabDimmedSelectedOverline]=color(0x455976);
    t[ImGuiCol_DockingPreview]=color(0x539bfa,.62f);t[ImGuiCol_DockingEmptyBg]=color(0x0c1016);
    t[ImGuiCol_CheckMark]=azure;t[ImGuiCol_DragDropTarget]=aqua;t[ImGuiCol_SliderGrab]=azure;
    t[ImGuiCol_TableHeaderBg]=color(0x252c38);t[ImGuiCol_TableRowBgAlt]=color(0xffffff,.023f);
    std::wstring system(1024,0);system.resize(GetWindowsDirectoryW(system.data(),UINT(system.size())));
    auto fonts=fs::path(system)/L"Fonts";
    ImFontConfig config;config.OversampleH=2;config.OversampleV=1;
    auto font=[&](const wchar_t* file){
        auto path=fonts/file;
        if(!fs::exists(path))return static_cast<ImFont*>(nullptr);
        return io.Fonts->AddFontFromFileTTF(utf8(path.wstring()).c_str(),17,&config);
    };
    io.FontDefault=font(L"msyh.ttc");
    if(!io.FontDefault)io.FontDefault=font(L"simhei.ttf");
    if(!io.FontDefault)throw std::runtime_error("Install Microsoft YaHei or SimHei to use Fuya Studio.");
    bold=font(L"msyhbd.ttc");if(!bold)bold=io.FontDefault;
    if(!ImGui_ImplWin32_Init(window))throw std::runtime_error("Win32 UI initialization failed");
    uiReady=true;
    std::fill_n(openPanel,PanelCount,true);
    s.logSink=[this](const std::wstring& msg,bool error){log(utf8(msg),error?2:msg.starts_with(L"[警告] ")?1:0);};
    log("Fuya Engine " FUYA_VERSION " 已启动");
    if(!automated){
        previousCrash=fuya::diagnostics::latest(home/L".codex"/L"crashes");
        if(!previousCrash.file.empty())log("项目启动器可查看上次崩溃诊断",1);
    }
    if(!automated)loadLayout(workspace/"layout.ini");
}
void App::saveLayout(const fs::path& path) {
    size_t n{};auto* data=ui::SaveIniSettingsToMemory(&n);
    auto temp=path;temp+=L".tmp";
    std::ofstream out(temp,std::ios::binary);
    out<<"FUYA8 "<<selectedLayout<<" ";
    for(bool open:openPanel)out<<int(open);
    std::string ini(data,n);layoutNames(ini,true);
    out<<"\n"<<ini;out.close();
    if(!out||!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))
        s.say(L"布局未能写入工作区，请检查文件夹权限",true);
    else if(path.filename()=="custom.ini")s.say(L"已保存自定义布局");
}
bool App::loadLayout(const fs::path& path){
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file||file.tellg()>1024*1024)return false;
    file.seekg(0);
    std::string magic,flags;int preset;
    if(!(file>>magic>>preset>>flags)||magic!="FUYA8"||(flags.size()!=PanelCount&&flags.size()!=Guide)||
       flags.find_first_not_of("01")!=flags.npos||preset<0||preset>3)return false;
    std::string ini((std::istreambuf_iterator<char>(file)),{});
    if(ini.find("[Docking][Data]")==ini.npos||ini.find("DockSpace")==ini.npos)return false;
    layoutNames(ini,false);
    ui::ClearIniSettings();
    ui::LoadIniSettingsFromMemory(ini.data(),ini.size());
    for(int i=0;i<PanelCount;++i)openPanel[i]=size_t(i)<flags.size()&&flags[i]=='1';
    selectedLayout=preset;setup=-1;
    return true;
}
void App::dockLayout(int preset){
    std::fill_n(openPanel,PanelCount,true);
    openPanel[Guide]=guideWanted;openPanel[History]=false;
    selectedLayout=preset;
    ui::DockBuilderRemoveNode(dockRoot);
    auto center=ui::DockBuilderAddNode(dockRoot,ImGuiDockNodeFlags_DockSpace);
    auto size=ui::GetContentRegionAvail();
    ui::DockBuilderSetNodeSize(center,size);
    unsigned left=0,right=0,bottom=0,info=0,game=0;
    auto split=[](unsigned& node,ImGuiDir dir,float ratio,unsigned& dest){
        ui::DockBuilderSplitNode(node,dir,ratio,&dest,&node);
    };
    auto put=[](unsigned id,std::initializer_list<int> list){for(int i:list)ui::DockBuilderDockWindow(panels[i],id);};
    if(preset==3){
        split(center,ImGuiDir_Right,.23f,right);split(center,ImGuiDir_Down,.52f,bottom);
        split(center,ImGuiDir_Left,.22f,left);
        put(center,{SceneView,GameView});put(left,{Tree,Scenes,Plugins});
        put(bottom,{GraphView,Resources,Catalog,Console,Timeline,Materials,Prefabs});put(right,{Properties,Monitor});
    }else if(preset==2){
        split(center,ImGuiDir_Down,.34f,bottom);split(bottom,ImGuiDir_Right,.56f,info);
        split(center,ImGuiDir_Left,.22f,left);
        put(center,{GameView,SceneView});put(left,{Tree,Properties,Scenes,Plugins});
        put(bottom,{Console,Resources,GraphView,Catalog,Prefabs,Materials,Timeline});put(info,{Monitor});
    } else {
        split(center,ImGuiDir_Right,std::clamp(354*scale/size.x,.19f,.28f),right);
        split(center,ImGuiDir_Down,std::clamp(269*scale/size.y,.24f,.33f),bottom);
        split(center,ImGuiDir_Left,std::clamp(249*scale/(size.x-345*scale),.16f,.26f),left);
        if(preset==1)split(center,ImGuiDir_Right,.5f,game);
        split(bottom,ImGuiDir_Right,std::clamp(415*scale/(size.x-345*scale),.29f,.42f),info);
        put(left,{Tree,Scenes});put(right,{Properties,Plugins});
        put(center,{SceneView});put(game?game:center,{GameView});
        if(s.project.space.enabled&&!s.project.space.marks.empty()){
            put(bottom,{Materials,Resources,Timeline,Catalog,GraphView,Prefabs});
        }else if(s.project.space.enabled){
            put(bottom,{Resources,Catalog,GraphView,Timeline,Materials,Prefabs});
        }else put(bottom,{Resources,Materials,Prefabs,Timeline,Catalog,GraphView});
        put(info,{Monitor,Console});
    }
    put(preset==2?left:right,{Guide,History});
    ui::DockBuilderFinish(dockRoot);setup=-1;
    revealPanel(s.running||preset==2?GameView:SceneView);
}
void App::revealPanel(int panel){
    if(panel<0||panel>=PanelCount)return;
    openPanel[panel]=true;focusPanel=panel;focusFrames=2;
}

void App::shortcuts(){
    const bool inLibrary=library.focused;library.focused=false;
    auto& io=ui::GetIO();
    auto press=[](ImGuiKey key){return ui::IsKeyPressed(key,false);};
    if(ui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup)||io.WantTextInput)return;
    if(io.KeyCtrl&&press(ImGuiKey_K)){wantCommand=true;return;}
    if(press(ImGuiKey_F1))go(Op::Help);
    if(!s.running&&press(ImGuiKey_F2)&&io.KeyCtrl){showHub();return;}
    if(press(ImGuiKey_F5))go(Op::Play);
    if(!s.running&&press(ImGuiKey_F6))go(Op::PlayHere);
    if(press(ImGuiKey_F8))go(Op::OverlayPhysics);
    if(s.running&&io.KeyShift&&press(ImGuiKey_F10)){
        debugPhysics=true;seekPhysics(s.game.history().cursor-1);
    }else if(press(ImGuiKey_F10))go(Op::OneFrame);
    if(press(ImGuiKey_Escape)&&s.running)go(Op::Stop);
    if(io.KeyCtrl) {
        if(press(ImGuiKey_S))go(Op::Save);
        if(press(ImGuiKey_B))go(Op::Export);
        if(press(ImGuiKey_Z))go(io.KeyShift?Op::Redo:Op::Undo);
        if(press(ImGuiKey_Y))go(Op::Redo);
        if(press(ImGuiKey_N))go(Op::New);
        if(press(ImGuiKey_O))go(Op::Open);
        if(!graphFocused&&!inLibrary&&press(ImGuiKey_D))go(Op::Duplicate);
        if(press(ImGuiKey_L)&&io.KeyShift)setup=0;
        return;
    }
    if(s.running){
        if(press(ImGuiKey_P))go(Op::Pause);
        if(press(ImGuiKey_R))go(Op::Replay);
        return;
    }
    if(graphFocused||inLibrary)return;
    if(press(ImGuiKey_W))go(Op::Tool,0);
    if(press(ImGuiKey_E))go(Op::Tool,1);
    if(press(ImGuiKey_R))go(Op::Tool,2);
    if(press(ImGuiKey_Q))go(Op::Tool,3);
    if(press(ImGuiKey_F))go(Op::Center,1);
    if(press(ImGuiKey_F2))go(Op::Edit,Name);
    if(press(ImGuiKey_Delete))go(Op::Delete);
    if(!s.selected())return;
    auto arrow=[](ImGuiKey k){return float(ui::IsKeyPressed(k,true));};
    Vec2 delta{arrow(ImGuiKey_RightArrow)-arrow(ImGuiKey_LeftArrow),arrow(ImGuiKey_DownArrow)-arrow(ImGuiKey_UpArrow)};
    if(delta.x||delta.y){
        if(press(ImGuiKey_LeftArrow)||press(ImGuiKey_RightArrow)||press(ImGuiKey_UpArrow)||press(ImGuiKey_DownArrow))s.mark();
        s.move(delta*(io.KeyShift?10.f:1.f));
    }
}

void App::createMenu(){
    if(s.project.space.enabled){spaceTools();return;}
    const char* devices[]{"静态地台","合金梁","弹射器","反应堆","玻璃支柱","火花源"};
    ui::BeginDisabled(s.running);
    ui::TextDisabled("物理与特效");
    for(int i=0;i<6;++i)if(ui::MenuItem(devices[i]))go(Op::Device,i);
    ui::Separator();ui::TextDisabled("基础与界面");
    for(int i=0;i<=int(Shape::Button);++i)
        if(ui::MenuItem(utf8(kindName(Shape(i))).c_str()))go(Op::Create,i);
    ui::EndDisabled();
}

void App::mainMenu(){
    auto* vp=ui::GetMainViewport();
    const float width=vp->Size.x;
    const bool shortBar=width<1320*scale;
    const bool narrow=width<1010*scale;
    const bool spatial=s.project.space.enabled;
    const bool selected=object3D||s.selected();
    strip("###commands",vp,0,52*scale,0x151922);
    auto* d=ui::GetWindowDrawList();
    auto point=[&](float x,float y){return ImVec2(vp->Pos.x+x*scale,vp->Pos.y+y*scale);};
    const bool showBrand=width>=680*scale;
    if(showBrand){
        ui::SetCursorPos({8*scale,6*scale});
        if(ui::InvisibleButton("##home",{103*scale,40*scale})&&!s.running)showHub();
        if(ui::IsItemHovered()&&!s.running){
            ui::SetMouseCursor(ImGuiMouseCursor_Hand);
            d->AddRectFilled(point(6,5),point(112,47),ui::GetColorU32(color(0x24364c)),5*scale);
            hint("项目启动器    Ctrl+F2");
        }
        d->AddQuadFilled(point(14,40),point(24,12),point(48,12),point(45,20),IM_COL32(102,180,255,255));
        d->AddQuadFilled(point(14,40),point(24,12),point(33,12),point(23,40),IM_COL32(102,180,255,255));
        d->AddQuadFilled(point(29,31),point(32,24),point(42,24),point(39,31),IM_COL32(80,227,198,255));
        ui::PushFont(bold,20);d->AddText(point(55,15),IM_COL32(237,245,255,255),"FUYA");ui::PopFont();
    }
    ui::SetCursorPos({(showBrand?119.f:6.f)*scale,11*scale});
    ui::PushStyleColor(ImGuiCol_Button,color(0,0));
    auto menu=[&](const char* name,float buttonWidth=0.f){
        if(ui::Button(name,{buttonWidth*scale,30*scale}))ui::OpenPopup(name);
        auto b=ui::GetItemRectMin();b.y=ui::GetItemRectMax().y+3;
        ui::SetNextWindowPos(b,ImGuiCond_Appearing);
        return ui::BeginPopup(name);
    };
    auto item=[&](const char* name,Op op,const char* key=nullptr,int arg=0){
        if(ui::MenuItem(name,key))go(op,arg);
    };
    if(menu("文件")){
        ui::BeginDisabled(s.running);
        if(ui::MenuItem("项目启动器…","Ctrl+F2"))showHub();
        if(ui::BeginMenu("新建项目")){
            item("空白 2D 项目",Op::New,"Ctrl+N");
            item("空白 3D 项目",Op::NewSpace);
            item("第三人称冒险",Op::EmptyQuest);
            ui::EndMenu();
        }
        if(ui::BeginMenu("从示例新建")){
            ui::SeparatorText("3D");
            for(auto ex:samples3D)item(ex.label,ex.op);
            ui::SeparatorText("2D");
            for(auto ex:samples2D)item(ex.label,ex.op);
            ui::EndMenu();
        }
        item("打开项目…",Op::Open,"Ctrl+O");
        ui::EndDisabled();
        item("保存项目",Op::Save,"Ctrl+S");
        item("打开项目目录",Op::Folder);
        ui::Separator();
        ui::BeginDisabled(s.running);item("导入资源…",Op::Import);ui::EndDisabled();
        item("导出 EXE",Op::Export,"Ctrl+B");
        if(!s.exported.empty())item("打开导出目录",Op::BuildFolder);
        ui::Separator();if(ui::MenuItem("新手引导"))revealPanel(Guide);
        item("操作指南",Op::Help,"F1");ui::EndPopup();
    }
    ui::SameLine(0,2);
    if(menu("编辑")){
        ui::BeginDisabled(s.running);
        if(ui::MenuItem(s.undoCount()?("撤销 · "+s.undoLabel()).c_str():"撤销","Ctrl+Z",false,s.undoCount()!=0))go(Op::Undo);
        if(ui::MenuItem(s.redoCount()?("重做 · "+s.redoLabel()).c_str():"重做","Ctrl+Y",false,s.redoCount()!=0))go(Op::Redo);
        if(ui::MenuItem("查看历史"))revealPanel(History);
        ui::Separator();
        ui::BeginDisabled(!selected);
        item("复制对象",Op::Duplicate,"Ctrl+D");item("重命名…",Op::Edit,"F2",Name);item("删除对象",Op::Delete,"Del");
        ui::EndDisabled();
        if(spatial&&!s.selected()){
            if(ui::MenuItem("3D 预制体…"))openPrefab3D=true;
        }else{
            ui::BeginDisabled(!s.selected());item("保存为预制体…",Op::MakePrefab);ui::EndDisabled();
        }
        ui::EndDisabled();ui::EndPopup();
    }
    ui::SameLine(0,2);
    if(menu("创建")){createMenu();ui::EndPopup();}
    ui::SameLine(0,2);
    if(menu("窗口")){
        for(int i:{SceneView,GameView,Tree,Properties,Scenes,Resources,Materials,Prefabs,Timeline,Console,Monitor,GraphView,Catalog,Plugins,Guide,History})
            if(ui::MenuItem(panels[i]))revealPanel(i);
        ui::Separator();
        if(s.project.space.enabled&&!s.running&&ui::MenuItem("材质图工作台")){
            revealPanel(Materials);library.expandSurface=true;
        }
        if(ui::MenuItem("命令搜索","Ctrl+K"))wantCommand=true;
        if(ui::MenuItem("恢复默认布局","Ctrl+Shift+L"))setup=0;
        ui::EndPopup();
    }
    if(!narrow){
        ui::SameLine(0,12*scale);
        if(ui::Button("保存",{60*scale,30*scale}))go(Op::Save);
        hint("保存项目    Ctrl+S");
    }
    if(!shortBar){
        ui::SameLine(0,10*scale);ui::SetCursorPosY(11*scale);
        ui::PushStyleColor(ImGuiCol_Text,s.dirty?color(0xf8bf70):color(0xaab6c9));
        ui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,{0,.5f});
        if(ui::Button((s.project.title+(s.dirty?" *":"")+"###title").c_str(),{std::min(172*scale,std::max(64*scale,width*.5f-ui::GetCursorPosX()-152*scale)),30*scale}))go(Op::Folder);
        ui::PopStyleVar();ui::PopStyleColor();hint("打开项目目录");
    }
    ui::PopStyleColor();
    // Keep the transport centred even when switching between play and edit.
    const bool running=s.running;
    const bool paused=s.paused;
    const bool compact=width<880*scale;
    const float transport=compact?166.f:260.f;
    ui::SetCursorPos({std::max(ui::GetItemRectMax().x-vp->Pos.x+8*scale,(width-transport*scale)*.5f),10*scale});
    auto control=[&](int id,Op op,const char* label,bool disabled){
        if(id)ui::SameLine(0,3*scale);
        ui::BeginDisabled(disabled);
        ui::PushID(id);
        auto pos=ui::GetCursorScreenPos();
        const float w=id?40.f:compact?37.f:running?131.f:103.f;
        if(ui::InvisibleButton("##transport",{w*scale,32*scale}))go(op);
        auto hover=ui::IsItemHovered();
        auto p=[&](float x,float y){return ImVec2(pos.x+x*scale,pos.y+y*scale);};
        bool hot=id==0||(id==1&&paused)||(id==3&&running);
        auto shade=hot?(id==3?0x872f43:id==1?0x315684:hover?0x4089f0:0x276aca):hover?0x3b506b:0x262f3d;
        d->AddRectFilled(pos,p(w,32),ui::GetColorU32(color(shade)),4*scale);
        auto fg=ui::GetColorU32(hover||hot?white:color(0xb3c5dc));
        if(!id){
            playButton={pos.x,pos.y,w*scale,32*scale};
            const char* title=running?"重新运行":"运行项目";
            float offset=compact?12.f:(w-21-ui::CalcTextSize(title).x/scale)*.5f;
            d->AddTriangleFilled(p(offset,9),p(offset,23),p(offset+12,16),fg);
            if(!compact)d->AddText(p(offset+21,16-ui::GetFontSize()*.5f/scale),fg,title);
        }
        if(id==1&&!paused){d->AddRectFilled(p(14,9),p(18,23),fg);d->AddRectFilled(p(22,9),p(26,23),fg);}
        if(id==2||(id==1&&paused))d->AddTriangleFilled(p(13,9),p(13,23),p(24,16),fg);
        if(id==2)d->AddRectFilled(p(26,9),p(29,23),fg);
        if(id==3)d->AddRectFilled(p(14,10),p(26,22),fg,1.7f);
        if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort|ImGuiHoveredFlags_AllowWhenDisabled))ui::SetTooltip("%s",label);
        ui::PopID();ui::EndDisabled();
    };
    control(0,running?Op::Replay:Op::Play,running?"从本次起点重新运行    R":"从入口场景运行    F5",false);
    if(!running&&!compact){
        ui::SameLine(0,1*scale);
        auto arrow=ui::GetCursorScreenPos();
        if(ui::InvisibleButton("##runOptions",{27*scale,32*scale}))ui::OpenPopup("runOptions");
        auto at=[&](float x,float y){return ImVec2(arrow.x+x*scale,arrow.y+y*scale);};
        d->AddRectFilled(arrow,at(27,32),ui::GetColorU32(color(ui::IsItemHovered()?0x4089f0:0x276aca)),4*scale);
        d->AddTriangleFilled(at(9,14),at(18,14),at(13.5f,19),ui::GetColorU32(white));
        hint("选择运行起点");
        if(ui::BeginPopup("runOptions")){
            item("从入口场景运行",Op::Play,"F5");
            item("运行当前场景",Op::PlayHere,"F6");
            ui::EndPopup();
        }
    }
    control(1,Op::Pause,paused?"继续运行    P":"暂停运行    P",!running);
    control(2,Op::OneFrame,running&&s.game.logicPaused()?"执行当前节点    F10":running?"单步运行并暂停    F10":"启动并单步运行    F10",false);
    control(3,Op::Stop,"停止运行    Esc / F5",!running);
    if(running&&width>1320*scale&&(s.game.history().last||s.game.history().exhausted)){
        ui::SameLine(0,8*scale);
        if(ui::Button("物理回放",{94*scale,32*scale}))go(Op::OverlayPhysics);
        hint("查看碰撞与悬挂，拖动时间轴回到过去    F8");
    }
    ui::SetCursorPos({width-(compact?120:narrow?223:shortBar?258:390)*scale,11*scale});
    if(!shortBar){
        ui::PushStyleColor(ImGuiCol_Text,color(0x9eabc0));
        if(ui::Button("命令    Ctrl+K",{122*scale,30*scale}))wantCommand=true;
        ui::PopStyleColor();ui::SameLine(0,10*scale);
    }
    if(!compact){
        const auto workspaceAt=ui::GetCursorScreenPos();
        if(menu("工作区    ",98)){
            int i=0;
            for(auto name:{"默认布局","双视图布局","运行诊断布局","逻辑开发布局"}){
                if(ui::MenuItem(name,nullptr,i==selectedLayout))setup=i;
                ++i;
            }
            ui::Separator();
            if(ui::MenuItem("保存为自定义布局"))layoutTask=1;
            if(ui::MenuItem("载入自定义布局"))layoutTask=2;
            ui::EndPopup();
        }
        d->AddTriangleFilled({workspaceAt.x+77*scale,workspaceAt.y+13*scale},
            {workspaceAt.x+85*scale,workspaceAt.y+13*scale},{workspaceAt.x+81*scale,workspaceAt.y+18*scale},IM_COL32(178,200,220,255));
        ui::SameLine(0,10*scale);
    }
    if(width>=560*scale){
        ui::PushStyleColor(ImGuiCol_Button,color(0x234976));ui::PushStyleColor(ImGuiCol_Text,color(0xc9e4ff));
        if(ui::Button("导出 EXE",{(narrow?96.f:126.f)*scale,30*scale}))go(Op::Export);
        const auto exportAt=ui::GetItemRectMin(),exportSize=ui::GetItemRectSize();
        exportButton={exportAt.x,exportAt.y,exportSize.x,exportSize.y};
        ui::PopStyleColor(2);hint("保存项目并导出到 Build 文件夹    Ctrl+B");
    }
    if(wantCommand){commands.clear();ui::OpenPopup("命令面板");wantCommand=false;}
    ui::SetNextWindowPos({vp->Pos.x+width/2,vp->Pos.y+80*scale},ImGuiCond_Appearing,{.5f,0});
    ui::SetNextWindowSize({513*scale,405*scale});
    if(ui::BeginPopup("命令面板")){
        const bool opening=ui::IsWindowAppearing();
        if(opening)ui::SetKeyboardFocusHere();
        ui::SetNextItemWidth(-1);
        bool enter=ui::InputTextWithHint("##find","搜索命令、面板或快捷键",&commands,ImGuiInputTextFlags_EnterReturnsTrue);
        // Keep the query visible as the user browses results by keyboard.
        const bool reset=opening||ui::IsItemEdited();
        auto* memory=ui::GetStateStorage();
        const auto indexKey=ui::GetID("##commandIndex"),countKey=ui::GetID("##commandCount");
        int index=reset?0:memory->GetInt(indexKey);
        const int delta=int(ui::IsKeyPressed(ImGuiKey_DownArrow))-int(ui::IsKeyPressed(ImGuiKey_UpArrow));
        index=std::clamp(index+delta,0,std::max(0,memory->GetInt(countKey)-1));
        ui::Separator();
        int count=0;
        bool chosen=false;
        // An exact panel name or function key wins over a substring in an action.
        bool exactPanel=false;
        for(auto title:panels)if(commands==title)exactPanel=true;
        const bool exactKey=commands.size()==2&&(commands[0]=='F'||commands[0]=='f')&&commands[1]>='0'&&commands[1]<='9';
        ui::BeginChild("##commandResults",{0,0});
        if(reset)ui::SetScrollY(0);
        auto match=[&](const char* name,const char* key="",const char* alias=""){
            auto matches=[&](const char* value){return ImStristr(value,nullptr,commands.c_str(),nullptr)!=nullptr;};
            if(exactPanel&&commands!=name)return false;
            if(exactKey&&key[0]&&key[1]&&key[2]>='0'&&key[2]<='9')return false;
            if(chosen||(!commands.empty()&&!matches(name)&&!matches(key)&&!matches(alias)))return false;
            bool active=count++==index;
            const auto pos=ui::GetCursorScreenPos();
            float right=pos.x+ui::GetContentRegionAvail().x;
            bool pick=ui::Selectable(name,active,ImGuiSelectableFlags_NoAutoClosePopups);
            if(*key)ui::GetWindowDrawList()->AddText({right-ui::CalcTextSize(key).x-5*scale,pos.y},
                ui::GetColorU32(active?white:color(0x9eabc0)),key);
            if(active&&delta)ui::SetScrollHereY(.5f);
            chosen=pick||(enter&&active);
            return chosen;
        };
        if(match("保存项目","Ctrl+S","Save"))go(Op::Save);
        if(!s.running){
            if(match("项目启动器","Ctrl+F2","Launcher"))showHub();
            if(s.undoCount()&&match("撤销","Ctrl+Z","Undo"))go(Op::Undo);
            if(s.redoCount()&&match("重做","Ctrl+Y / Ctrl+Shift+Z","Redo"))go(Op::Redo);
        }
        if(s.running){
            if(match("停止运行","F5 / Esc","Stop"))go(Op::Stop);
            if(match(s.paused?"继续运行":"暂停运行","P","Pause Resume"))go(Op::Pause);
            if(match("重新运行","R","Restart"))go(Op::Replay);
        }else{
            if(match("从入口场景运行","F5","Play Run"))go(Op::Play);
            if(match("运行当前场景","F6","Play Here"))go(Op::PlayHere);
            if(match("打开项目…","Ctrl+O","Open"))go(Op::Open);
            if(match("导入资源…","","Import"))go(Op::Import);
        }
        if(match("单步运行","F10","Step"))go(Op::OneFrame);
        if(match("导出 EXE","Ctrl+B","Build Export"))go(Op::Export);
        if(match("打开项目目录","","Folder"))go(Op::Folder);
        if(!s.exported.empty()&&match("打开导出目录","","Build Folder"))go(Op::BuildFolder);
        if(match(spatial?"物理回放与碰撞调试":"切换碰撞调试","F8","Debug Physics"))go(Op::OverlayPhysics);
        if(commands.empty())ui::SeparatorText("面板");
        for(int i=0;i<PanelCount;++i)
            if(match(panels[i],"",i==Scenes?"Scenes":i==Tree?"Hierarchy":i==Guide?"Guide":i==History?"History":savedPanels[i]))revealPanel(i);
        if(commands.empty())ui::SeparatorText("工作区");
        if(match("双视图布局","","Dual"))setup=1;
        if(match("运行诊断布局"))setup=2;
        if(match("逻辑开发布局"))setup=3;
        if(match("恢复默认布局","Ctrl+Shift+L","Layout"))setup=0;
        if(match("操作指南","F1","Help Guide"))go(Op::Help);
        if(!s.running){
            if(commands.empty())ui::SeparatorText("新建项目");
            if(match("新建空白 2D 项目","Ctrl+N","New"))go(Op::New);
            if(match("新建空白 3D 项目","","New"))go(Op::NewSpace);
            if(match("新建第三人称冒险","","New"))go(Op::EmptyQuest);
            for(auto ex:samples3D)if(match(std::format("从示例新建 · {}",ex.label).c_str(),"","3D"))go(ex.op);
            for(auto ex:samples2D)if(match(std::format("从示例新建 · {}",ex.label).c_str(),"","2D"))go(ex.op);
        }
        if(!count)ui::TextDisabled("没有匹配的命令或面板");
        ui::EndChild();
        memory->SetInt(indexKey,index);memory->SetInt(countKey,count);
        if(chosen)ui::CloseCurrentPopup();
        ui::EndPopup();
    }
    ui::End();
}

void App::historyPanel(){
    ui::TextColored(azure,"撤销 %zu    ·    重做 %zu",s.undoCount(),s.redoCount());
    const float w=(ui::GetContentRegionAvail().x-ui::GetStyle().ItemSpacing.x)*.5f;
    ui::BeginDisabled(s.running||!s.undoCount());
    if(ui::Button("撤销",{w,0}))go(Op::Undo);
    ui::EndDisabled();hint("撤销上一步    Ctrl+Z");
    ui::SameLine();
    ui::BeginDisabled(s.running||!s.redoCount());
    if(ui::Button("重做",{-1,0}))go(Op::Redo);
    ui::EndDisabled();hint("重做下一步    Ctrl+Y / Ctrl+Shift+Z");
    ui::Separator();
    const int cursor=int(s.undoCount()),last=cursor+int(s.redoCount());
    int jump=0;
    ui::BeginDisabled(s.running);
    for(int i=last;i>=0;--i){
        std::string action=i==0?"起始状态":i<=cursor?s.undoLabel(cursor-i):s.redoLabel(i-cursor-1);
        ui::PushID(i);
        const bool active=i==cursor;
        ui::PushStyleColor(ImGuiCol_Text,active?aqua:i>cursor?color(0x94a1b4):white);
        if(ui::Selectable(std::format("{:02}   {}{}",i,action,active?"   ·   当前":"").c_str(),active))jump=i-cursor;
        ui::PopStyleColor();
        if(!active)ui::SetItemTooltip("%s %d 步，到达「%s」",i<cursor?"撤销":"重做",std::abs(i-cursor),action.c_str());
        ui::PopID();
    }
    ui::EndDisabled();
    if(jump)go(jump<0?Op::Undo:Op::Redo,std::abs(jump));
}

void App::seekPhysics(int frame){
    auto h=s.game.history();
    if(!h.available||h.pending>=0)return;
    if(!s.game.seekPhysics(std::clamp(frame,h.first,h.last))&&s.game.history().pending<0)return;
    s.driveEdit={};s.paused=true;stale=true;
    clearPointer();stage.stop();
}

void App::physicsPanel(){
    s.advanceComparison();
    auto h=s.game.history();
    if(!h.last&&!h.available&&!h.exhausted&&h.pending<0)return;
    auto vp=ui::GetMainViewport();
    constexpr const char* replayName="物理回放###PhysicsReplay";
    auto* previous=ui::FindWindowByName(replayName);
    if(!previous||previous->LastFrameActive<ui::GetFrameCount()-1)ui::SetNextWindowFocus();
    if(auto* target=ui::FindWindowByName(panels[Resources]);target&&target->DockId)
        ui::SetNextWindowDockID(target->DockId,ImGuiCond_FirstUseEver);
    else ui::SetNextWindowPos({vp->WorkPos.x+.5f*vp->WorkSize.x,vp->WorkPos.y+vp->WorkSize.y-44*scale},
                              ImGuiCond_FirstUseEver,{.5f,1});
    ui::SetNextWindowSize({std::min(vp->WorkSize.x-32,944*scale),std::min(336*scale,vp->WorkSize.y-90*scale)},ImGuiCond_FirstUseEver);
    if(!ui::Begin(replayName,&debugPhysics)){ui::End();return;}
    if(!s.paused&&ui::IsWindowHovered()&&ui::IsMouseClicked(0)&&!ui::GetIO().WantTextInput)gameInput=true;
    graphFocused|=ui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    ui::PushID("replay");
    if(h.pending>=0){
        ui::TextColored(aqua,"正在还原 Lua 和物理状态   %d / %d",h.processed,h.pending);
        ui::SameLine();if(ui::Button("取消"))s.game.seekPhysics(-1);
        ui::ProgressBar(float(h.processed)/std::max(1,h.pending),{-1,8*scale},"");
    }else if(h.exhausted)ui::TextColored(color(0xffb775),"录制已到上限，重新运行可开始新的记录");
    else if(h.limit)ui::TextDisabled("Lua 与物理同步回放    最长 %d 秒",h.limit/120);
    ui::BeginDisabled(!h.available||h.pending>=0);
    if(ui::Button("回退 1 秒"))seekPhysics(h.cursor-120);
    ui::SameLine();
    if(ui::Button("上一帧"))seekPhysics(h.cursor-1);
    auto boxOfItem=[](){auto p=ui::GetItemRectMin(),size=ui::GetItemRectSize();return Box{p.x,p.y,size.x,size.y};};
    timelineBack=boxOfItem();ui::SetItemTooltip("Shift + F10");
    ui::SameLine();
    if(ui::Button("下一帧")){
        if(h.cursor<h.last)seekPhysics(h.cursor+1);else go(Op::OneFrame);
    }
    ui::SameLine();if(ui::Button("最新帧"))seekPhysics(h.last);
    ui::SameLine();
    if(ui::Button(!s.paused?"暂停":h.cursor<h.last?"从此处继续":"继续"))go(Op::Pause);
    ui::SetItemTooltip("从旧帧继续运行会替换后续记录");
    ui::SameLine();ui::Checkbox("慢放  1/4",&slow);
    ui::SameLine();ui::TextColored(aqua,"%.3f s    %d / %d",s.game.world().time,h.cursor,h.last);
    auto p=ui::GetCursorScreenPos();
    const float width=std::max(10.f,ui::GetContentRegionAvail().x);
    ui::InvisibleButton("##physicsTime",{width,37*scale});scrubPhysics=boxOfItem();
    auto* draw=ui::GetWindowDrawList();
    auto at=[&](int index){return p.x+6.f+(width-12.f)*float(index-h.first)/float(std::max(1,h.last-h.first));};
    auto line=[&](int index,float top,float bottom,unsigned rgb,float thick){
        float x=at(index);draw->AddLine({x,p.y+top*scale},{x,p.y+bottom*scale},ui::GetColorU32(color(rgb)),thick);
    };
    draw->AddRectFilled(p,{p.x+width,p.y+36*scale},ui::GetColorU32(color(0x0d1420)),4);
    draw->AddRectFilled({at(h.first),p.y+16*scale},{at(h.cursor),p.y+21*scale},ui::GetColorU32(color(0x2f92cc)),2);
    for(int i=h.first;i<=h.last;i+=24)line(i,i%120?24.f:18.f,32,0x53687e,1);
    for(auto& marker:timelineHits)if(marker.frame>=h.first&&marker.frame<=h.last)
        line(marker.frame,6,15,marker.hit.impulse>0?0xffb863:0x65e0ad,2);
    line(h.cursor,3,34,0xf9fafb,2);
    if(ui::IsItemActive()||ui::IsItemHovered()){
        const float t=std::clamp((ui::GetMousePos().x-p.x-6)/(width-12),0.f,1.f);
        int target=h.first+int(std::round(t*float(h.last-h.first)));
        if(ui::IsItemActive())seekPhysics(target);
        ui::SetTooltip("第 %d 帧   ·   拖动回放",target);
    }
    ui::EndDisabled();
    if(!h.available&&h.pending<0&&!h.exhausted)ui::TextDisabled("逻辑节点暂停中，继续到完整物理帧后可回放");
    const auto& w=s.game.world();
    const int index=s.game.history().cursor;
    auto last=std::find_if(timelineHits.rbegin(),timelineHits.rend(),[&](auto& item){return item.frame<=index;});
    if(last!=timelineHits.rend()){
        auto& e=last->hit;
        auto name=[&](int id){
            if(auto* o=w.space.find(id))return o->name;
            for(auto& entity:w.entities)if(entity.id==id)return entity.name;
            return std::to_string(id);
        };
        if(ui::SmallButton("定位接触")){
            // A completed script seek replaces the world and its Lua VMs.
            seekPhysics(last->frame);ui::PopID();ui::End();return;
        }
        ui::SameLine();ui::Text("%d    %s  /  %s    冲量 %.2f    接触点  %.2f   %.2f   %.2f",
            last->frame,name(e.a).c_str(),name(e.b).c_str(),e.impulse,e.point.x,e.point.y,e.point.z);
    }else ui::TextDisabled("橙色标记为碰撞冲量，绿色标记为其他接触。每帧 1/120 秒");
    for(auto& o:w.space.objects){
        if(!o.visible||!std::any_of(o.behaviors.begin(),o.behaviors.end(),[](const auto& b){
            return b.kind==ComponentKind::Vehicle&&b.enabled;}))continue;
        ui::Separator();
        ui::TextDisabled("%s",o.name.c_str());
        if(o.drive.initialized&&std::any_of(o.behaviors.begin(),o.behaviors.end(),[](const auto& b){
              return b.kind==ComponentKind::Vehicle&&b.enabled&&b.value("drivetrain");})){
            const auto& drive=o.drive;
            if(ui::GetContentRegionAvail().x>560*scale)ui::SameLine();
            ui::TextColored(aqua,"%s %s%d    %4.0f rpm    %.0f Nm    差速锁 %s    热负荷 %.0f%%",
                drive.low?"低速":"高速",drive.gear<0?"R":"D",std::abs(drive.gear),drive.rpm,drive.torque,
                drive.locked?"已锁止":"开放",drive.heat*100);
            ui::Text("损伤     发动机 %.1f%%     转向 %.1f%%     悬挂 %.1f%%     峰值冲击 %.1f m/s",
                drive.engine*100,drive.steering*100,drive.suspension*100,drive.impact);
            ui::BeginDisabled(h.pending>=0||s.game.logicPaused());
            auto request=[&](int field,float value){s.driveEdit={o.id,field,value};};
            if(ui::Button(drive.locked?"解锁  L":"锁止  L"))request(-1,drive.locked?0.f:1.f);
            ui::SameLine();if(ui::Button(drive.low?"切高速  B":"切低速  B"))request(-1,drive.low?2.f:3.f);
            ui::SameLine();if(ui::Button("维修"))request(-1,4);
            ui::SameLine();ui::BeginDisabled(s.driveEdit.owner||h.first||!h.available||h.cursor<=0||h.limit||
                w.sceneId!=s.project.sceneId);
            if(ui::Button("同输入对照差速锁"))s.compareDrive(o.id);
            ui::EndDisabled();
            if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::SetTooltip("用当前参数，从起点分别复跑至游标。仅限当前场景无 Lua 且记录完整。");
            if(s.comparison&&s.comparison->owner==o.id){
                const auto& trial=*s.comparison;
                if(trial.trials[0]){
                    ui::SameLine();if(ui::Button("取消对照"))s.comparison.reset();
                    else ui::ProgressBar(float(trial.frame)/float(trial.controls.size()),{-1,8*scale},"");
                }else{
                    ui::SameLine();ui::TextDisabled("上次对照   %.2f 秒",double(trial.frame)/120);
                    for(int lane=0;lane<2;++lane){
                        const auto& m=trial.values[lane];
                        ui::Text("%s    位移 %.2f m    路程 %.2f m    平均纵滑 %.2f m/s    最深车辙 %.1f mm    损伤 %.1f%%",
                            lane?"锁止":"开放",m.displacement,m.distance,m.slip,m.rut*1000,m.damage*100);
                    }
                }
            }
            if(ui::CollapsingHeader("试驾调校")){
                constexpr const char* names[]{"峰值扭矩","主减速比","低速倍率","抓地力","弹簧刚度","阻尼","损伤倍率"};
                constexpr float steps[]{2,.02f,.02f,.01f,100,20,.05f};
                static_assert(std::size(names)==std::size(driveParameters));
                for(auto& component:o.behaviors)if(component.kind==ComponentKind::Vehicle&&component.enabled){
                    if(ui::BeginTable("##drive",std::clamp(int(ui::GetContentRegionAvail().x/(210*scale)),1,4))){
                        for(int i=0;i<int(std::size(names));++i){
                            const auto& k=driveParameters[i];
                            ui::TableNextColumn();ui::SetNextItemWidth(-94*scale);
                            float value=float(component.value(k.key,k.fallback));
                            if(s.driveEdit.owner==o.id&&s.driveEdit.field==i)value=s.driveEdit.value;
                            if(ui::DragFloat(names[i],&value,steps[i],k.low,k.high,steps[i]>=1?"%.0f":"%.2f",ImGuiSliderFlags_AlwaysClamp))
                                request(i,value);
                        }
                        ui::EndTable();
                    }
                    break;
                }
                ui::BeginDisabled(s.driveEdit.owner||w.sceneId!=s.project.sceneId);
                if(ui::Button("写回车辆参数"))s.commitDrive(o.id);
                ui::EndDisabled();
                ui::SameLine();ui::TextDisabled(s.paused?"继续或单步后生效":"仅写回调校值，停止后可撤销");
            }
            ui::EndDisabled();
        }
        constexpr const char* labels[]{"左前","右前","左后","右后"};
        if(ui::BeginTable("##suspension",4)){
            for(int i=0;i<4;i++){
                ui::TableNextColumn();const auto& tire=o.wheels[i];
                ui::TextColored(tire.support?aqua:color(0xffb775),"%s   %s",labels[i],tire.support?"接地":"悬空");
                ui::Text("压缩 %.0f mm   载荷 %.0f N",tire.compression*1000,tire.load);
                constexpr const char* surfaces[]{"普通","泥地","浅水","岩面","冰面"};
                if(w.space.terrain.deformable)ui::Text("泥地 %.0f%%   下陷 %.0f mm",tire.mud*100,tire.sink*1000);
                ui::Text("纵滑 %+.1f   横滑 %+.1f m/s",tire.longitudinalSlip,tire.lateralSlip);
                ui::Text("%s   %.0f rpm   胎侧 %.0f N",tire.support?surfaces[std::clamp(tire.surface,0,4)]:"空中",tire.rpm,tire.sideLoad);
            }
            ui::EndTable();
        }
        break;
    }
    for(const auto& cable:w.space.cables)if(cable.winch||cable.wrapped){
        auto* owner=w.space.find(cable.owner);
        ui::TextColored(cable.attached?aqua:color(0xffb775),"%s   %s   路径 %.2f m   绳长 %.2f m   张力 %.0f N   绕点 %d",
            owner?owner->name.c_str():"绳索",cable.attached?"已挂钩":"已脱钩",cable.distance,cable.length,cable.tension,
            cable.attached?std::max(0,int(cable.points.size())-2):0);
    }
    ui::PopID();ui::End();
}

void App::workspaceUI(){
    graphFocused=false;
    mainMenu();
    auto* vp=ui::GetMainViewport();
    const float top=52*scale,foot=27*scale;
    strip("###fuya-dock",vp,top,vp->Size.y-top-foot,0x0d1015);
    dockRoot=ui::GetID("FuyaDock08");
    bool resetting=setup>=0||!ui::DockBuilderGetNode(dockRoot);
    if(resetting)dockLayout(std::max(0,setup));
    ui::DockSpace(dockRoot,{0,0});
    ui::End();

    gameVisible=false;
    for(int id:{Tree,Scenes,SceneView,GameView,Properties,Resources,Materials,Prefabs,Timeline,Monitor,Console,GraphView,Catalog,Plugins,Guide,History}) {
        if(!openPanel[id])continue;
        if(id==Guide||id==History){
            if(auto* target=ui::FindWindowByName(panels[Properties]);target&&target->DockId)
                ui::SetNextWindowDockID(target->DockId,ImGuiCond_FirstUseEver);
            if(id==Guide&&guideFocus>0){ui::SetNextWindowFocus();--guideFocus;}
        }
        bool viewPanel=id==SceneView||id==GameView;
        if(viewPanel)ui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
        ui::SetNextWindowSize({(viewPanel?780.f:425.f)*scale,470*scale},ImGuiCond_FirstUseEver);
        if(resetting&&(id==Tree||(selectedLayout==3?id==Properties:id==Monitor)||id==(selectedLayout==2?Console:selectedLayout==3?GraphView:Resources)))ui::SetNextWindowFocus();
        if(id==focusPanel&&focusFrames>0){ui::SetNextWindowFocus();--focusFrames;}
        bool visible=ui::Begin(panels[id],&openPanel[id],viewPanel?
            ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse:0);
        if(viewPanel)ui::PopStyleVar();
        if(visible){
            if(id==GameView)gameVisible=true;
            if(id==Resources||id==Materials||id==Prefabs||id==Timeline){
                if(ui::IsWindowFocused()||id==Timeline)tab=id;
            }
            switch(id){
            case Tree:hierarchy();break;
            case Properties:drawInspector(*this);break;
            case SceneView:case GameView:views(id==GameView);break;
            case Scenes:sceneList();break;
            case Resources:drawLibrary(*this);break;
            case Materials:drawMaterials(*this);break;
            case Prefabs:drawPrefabs(*this);break;
            case Timeline:animation();break;
            case Monitor:profiler();break;
            case Console:console();break;
            case GraphView:graphPanel();break;
            case Catalog:catalogPanel();break;
            case Plugins:pluginsPanel();break;
            case Guide:starterGuide();break;
            case History:historyPanel();break;
            }
        }
        ui::End();
    }
    if(guideWanted!=openPanel[Guide]){guideWanted=openPanel[Guide];if(!automated||beginnerTest)rememberProject();}
    if(!gameVisible&&s.running&&focusPanel!=GameView){gameInput=false;clearPointer();}
    if(!focusFrames)focusPanel=-1;
    strip("###status",vp,vp->Size.y-foot,foot,0x131820);
    auto* d=ui::GetWindowDrawList();auto pos=ui::GetWindowPos();
    d->AddCircleFilled({pos.x+15*scale,pos.y+foot/2},4*scale,ui::GetColorU32(s.failed?color(0xf06d70):aqua));
    ui::PushFont(nullptr,15);
    const char* state=s.running?s.paused?"已暂停":"运行中":protection.trouble?"备份失败":
        protection.job.valid()?"备份中":!s.dirty?"已保存":
        protection.owned&&protection.written==s.editRevision()?"未保存 · 已备份":"未保存";
    const std::string metrics=std::format("{}{}    {}",fps?std::format("{} FPS    ",fps):"",
        s.project.space.enabled?"3D":"2D",c.software()?"WARP":c.d3d12()?"D3D12":"D3D11");
    const char* folder="打开导出目录";
    float statusX=vp->Size.x-ui::CalcTextSize(state).x-ui::CalcTextSize(metrics.c_str()).x-36*scale;
    if(!s.exported.empty())statusX-=ui::CalcTextSize(folder).x+20*scale;
    ui::SetCursorPos({27*scale,4*scale});
    ui::PushClipRect(pos,{pos.x+statusX-16*scale,pos.y+foot},true);
    auto message=utf8(s.message);
    ui::TextColored(s.failed?color(0xff9494):color(0xaab6c9),"%s",message.c_str());
    if(ui::IsItemClicked())revealPanel(Console);
    if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort)){
        ui::BeginTooltip();ui::PushTextWrapPos(520*scale);
        ui::TextUnformatted(message.c_str());ui::TextDisabled("点击打开控制台");
        ui::PopTextWrapPos();ui::EndTooltip();
    }
    ui::PopClipRect();
    ui::SetCursorPos({statusX,4*scale});
    ui::TextColored(s.running?aqua:s.dirty?color(0xeec184):azure,"%s",state);
    if(!s.running)hint(s.dirty?"恢复副本与项目分开保存。按 Ctrl+S 保存项目":"项目文件已保存");
    ui::SameLine(0,18*scale);
    ui::TextDisabled("%s",metrics.c_str());
    hint("Fuya Engine " FUYA_VERSION " · Windows x64");
    if(!s.exported.empty()){
        ui::SameLine(0,20*scale);ui::TextColored(aqua,"%s",folder);
        if(ui::IsItemClicked())go(Op::BuildFolder);
    }
    ui::PopFont();
    ui::End();
    planWorld();prefabWorkshop();
    componentEditor();
    logicEditor();
    if(s.running){
        auto replay=s.game.history();
        if(replay.pending>=0){
            if(!debugPhysics||!s.paused)s.game.seekPhysics(-1);
            else if(s.game.seekPhysics(replay.pending)){stale=true;clearPointer();stage.stop();}
        }
        if(debugPhysics)physicsPanel();
    }
    first=false;
}
} // namespace studio
