#include "editor.hpp"
#include "inspector.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "backends/imgui_impl_win32.h"
#include <format>
#include <fstream>
#include <stdexcept>

namespace studio {
namespace ui=ImGui;
namespace {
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
void hint(const char* s){if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort))ui::SetTooltip("%s",s);}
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
    log("Fuya Engine 2.0    ·    Studio 已启动");
    if(!automated)loadLayout(workspace/"layout.ini");
}
void App::saveLayout(const fs::path& path) {
    size_t n{};auto* data=ui::SaveIniSettingsToMemory(&n);
    auto temp=path;temp+=L".tmp";
    std::ofstream out(temp,std::ios::binary);
    out<<"FUYA8 "<<selectedLayout<<" ";
    for(bool open:openPanel)out<<int(open);
    out<<"\n";out.write(data,std::streamsize(n));out.close();
    if(!out||!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))
        s.say(L"布局未能写入工作区，请检查文件夹权限",true);
    else if(path.filename()=="custom.ini")s.say(L"已保存自定义布局");
}
bool App::loadLayout(const fs::path& path){
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file||file.tellg()>1024*1024)return false;
    file.seekg(0);
    std::string magic,flags;int preset;
    if(!(file>>magic>>preset>>flags)||magic!="FUYA8"||flags.size()!=PanelCount||
       flags.find_first_not_of("01")!=flags.npos||preset<0||preset>3)return false;
    std::string ini((std::istreambuf_iterator<char>(file)),{});
    if(ini.find("[Docking][Data]")==ini.npos||ini.find("DockSpace")==ini.npos)return false;
    ui::ClearIniSettings();
    ui::LoadIniSettingsFromMemory(ini.data(),ini.size());
    for(int i=0;i<PanelCount;++i)openPanel[i]=flags[i]=='1';
    selectedLayout=preset;setup=-1;
    return true;
}
void App::dockLayout(int preset){
    std::fill_n(openPanel,PanelCount,true);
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
    ui::DockBuilderFinish(dockRoot);setup=-1;
    revealPanel(s.running||preset==2?GameView:SceneView);
}
void App::revealPanel(int panel){
    if(panel<0||panel>=PanelCount)return;
    openPanel[panel]=true;focusPanel=panel;focusFrames=2;
}

void App::shortcuts(){
    auto& io=ui::GetIO();
    auto press=[](ImGuiKey key){return ui::IsKeyPressed(key,false);};
    if(io.KeyCtrl&&press(ImGuiKey_K)){wantCommand=true;return;}
    if(ui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup)||io.WantTextInput)return;
    if(press(ImGuiKey_F1))go(Op::Help);
    if(press(ImGuiKey_F5))go(Op::Play);
    if(!s.running&&press(ImGuiKey_F6))go(Op::PlayHere);
    if(press(ImGuiKey_F8))go(Op::OverlayPhysics);
    if(press(ImGuiKey_F10))go(Op::OneFrame);
    if(press(ImGuiKey_Escape)&&s.running)go(Op::Stop);
    if(io.KeyCtrl) {
        if(press(ImGuiKey_S))go(Op::Save);
        if(press(ImGuiKey_B))go(Op::Export);
        if(press(ImGuiKey_Z))go(Op::Undo);
        if(press(ImGuiKey_Y))go(Op::Redo);
        if(press(ImGuiKey_N))go(Op::New);
        if(press(ImGuiKey_O))go(Op::Open);
        if(!graphFocused&&press(ImGuiKey_D))go(Op::Duplicate);
        if(press(ImGuiKey_L)&&io.KeyShift)setup=0;
        return;
    }
    if(s.running){
        if(press(ImGuiKey_P))go(Op::Pause);
        if(press(ImGuiKey_R))go(Op::Replay);
        return;
    }
    if(graphFocused)return;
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
    const bool small=width<1320*scale;
    strip("###commands",vp,0,52*scale,0x151922);
    auto* d=ui::GetWindowDrawList();
    auto point=[&](float x,float y){return ImVec2(vp->Pos.x+x*scale,vp->Pos.y+y*scale);};
    d->AddQuadFilled(point(14,40),point(24,12),point(48,12),point(45,20),IM_COL32(102,180,255,255));
    d->AddQuadFilled(point(14,40),point(24,12),point(33,12),point(23,40),IM_COL32(102,180,255,255));
    d->AddQuadFilled(point(29,31),point(32,24),point(42,24),point(39,31),IM_COL32(80,227,198,255));
    ui::PushFont(bold,20);d->AddText(point(55,15),IM_COL32(237,245,255,255),"FUYA");ui::PopFont();
    ui::SetCursorPos({119*scale,11*scale});
    ui::PushStyleColor(ImGuiCol_Button,color(0,0));
    auto menu=[&](const char* name){
        if(ui::Button(name,{0,30*scale}))ui::OpenPopup(name);
        auto b=ui::GetItemRectMin();b.y=ui::GetItemRectMax().y+3;
        ui::SetNextWindowPos(b,ImGuiCond_Appearing);
        return ui::BeginPopup(name);
    };
    auto item=[&](const char* name,Op op,const char* key=nullptr,int arg=0){
        if(ui::MenuItem(name,key))go(op,arg);
    };
    if(menu("文件")){
        item("新建岩冠之境  /  扫描实景",Op::SummitGame);
        item("新建霜岭遗境  /  大世界光追",Op::FrostGame);
        item("新建曙光边境  /  连续山野",Op::WildsGame);
        item("新建潮汐之境  /  动态海岸",Op::TidesGame);
        item("新建苍岚远境  /  千米山海",Op::HorizonGame);
        item("新建雾海行纪  /  开放世界",Op::FrontierGame);
        item("新建逐光之誓  /  剧情冒险",Op::Dawn);item("新建长风谷  /  3D",Op::Highlands);item("新建第三人称冒险",Op::EmptyQuest);item("新建风塔遗迹  /  3D",Op::Ruins);ui::Separator();
        item("新建空白 3D 项目",Op::NewSpace);item("新建云端回路  /  3D",Op::Island);ui::Separator();
        item("新建空白 2D 项目",Op::New,"Ctrl+N");item("打开项目",Op::Open,"Ctrl+O");
        item("保存项目",Op::Save,"Ctrl+S");item("打开目录",Op::Folder);ui::Separator();
        item("新建弹射示例",Op::Reactor);item("新建多场景示例",Op::Example);item("新建单场景示例",Op::Classic);
        ui::Separator();item("导出游戏",Op::Export,"Ctrl+B");
        if(!s.exported.empty())item("打开产物",Op::BuildFolder);
        ui::Separator();item("快速入门",Op::Help,"F1");ui::EndPopup();
    }
    ui::SameLine(0,2);
    if(menu("编辑")){
        item("撤销",Op::Undo,"Ctrl+Z");item("重做",Op::Redo,"Ctrl+Y");ui::Separator();
        item("复制对象",Op::Duplicate,"Ctrl+D");item("重命名",Op::Edit,"F2",Name);item("删除对象",Op::Delete,"Del");
        item("保存为预制体",Op::MakePrefab);item("导入资源",Op::Import);ui::EndPopup();
    }
    ui::SameLine(0,2);
    if(menu("创建")){createMenu();ui::EndPopup();}
    ui::SameLine(0,2);
    if(menu("窗口")){
        for(int i:{SceneView,GameView,Tree,Properties,Scenes,Resources,Materials,Prefabs,Timeline,Console,Monitor,GraphView,Catalog,Plugins})
            if(ui::MenuItem(panels[i],nullptr,openPanel[i]))revealPanel(i);
        ui::Separator();
        if(s.project.space.enabled&&!s.running&&ui::MenuItem("材质图工作台")){
            revealPanel(Materials);library.expandSurface=true;
        }
        if(ui::MenuItem("命令搜索","Ctrl+K"))wantCommand=true;
        if(ui::MenuItem("恢复默认布局","Ctrl+Shift+L"))setup=0;
        ui::EndPopup();
    }
    if(!small){
        ui::SameLine(0,14);ui::SetCursorPosY(11*scale);
        ui::PushStyleColor(ImGuiCol_Text,s.dirty?color(0xf8bf70):color(0xaab6c9));
        ui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,{0,.5f});
        if(ui::Button((s.project.title+(s.dirty?" *":"")+"###title").c_str(),{std::min(178*scale,width*.13f),30*scale}))go(Op::Folder);
        ui::PopStyleVar();ui::PopStyleColor();hint("打开项目目录");
    }
    ui::PopStyleColor();
    ui::SetCursorPos({width*.5f-88*scale,10*scale});
    auto control=[&](int id,Op op,const char* label,bool disabled){
        if(id)ui::SameLine(0,3*scale);
        ui::BeginDisabled(disabled);
        ui::PushID(id);
        auto pos=ui::GetCursorScreenPos();
        if(ui::InvisibleButton("##transport",{42*scale,32*scale}))go(op);
        auto hover=ui::IsItemHovered();
        auto p=[&](float x,float y){return ImVec2(pos.x+x*scale,pos.y+y*scale);};
        bool hot=(id==0&&!s.running)||(id==1&&s.paused)||(id==3&&s.running);
        auto shade=hot?(id==3?0x872f43:id==1?0x315684:0x357be0):hover?0x3b506b:0x262f3d;
        d->AddRectFilled(pos,p(42,32),ui::GetColorU32(color(shade)),4*scale);
        auto fg=ui::GetColorU32(hover||hot?white:color(0xb3c5dc));
        if(id==0||id==2)d->AddTriangleFilled(p(id?14.f:16.f,9),p(id?14.f:16.f,23),p(id?25.f:28.f,16),fg);
        if(id==0)playButton={pos.x,pos.y,42*scale,32*scale};
        if(id==1){d->AddRectFilled(p(15,9),p(19,23),fg);d->AddRectFilled(p(23,9),p(27,23),fg);}
        if(id==2)d->AddRectFilled(p(26,9),p(29,23),fg);
        if(id==3)d->AddRectFilled(p(15,10),p(27,22),fg,1.7f);
        hint(label);ui::PopID();ui::EndDisabled();
    };
    control(0,Op::Play,"从入口运行   F5",s.running);
    control(1,Op::Pause,"暂停 / 继续   P",!s.running);
    control(2,Op::OneFrame,"单步  1/120 秒   F10",false);
    control(3,Op::Stop,"停止并返回编辑   Esc",!s.running);
    ui::SetCursorPos({width-(small?263:399)*scale,11*scale});
    if(!small){
        ui::PushStyleColor(ImGuiCol_Text,color(0x9eabc0));
        if(ui::Button("命令    Ctrl+K",{122*scale,30*scale}))wantCommand=true;
        ui::PopStyleColor();ui::SameLine(0,10*scale);
    }
    auto workspaceAt=ui::GetCursorScreenPos();
    if(menu("   工作区    ")){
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
    d->AddTriangleFilled({workspaceAt.x+79*scale,workspaceAt.y+13*scale},
        {workspaceAt.x+87*scale,workspaceAt.y+13*scale},{workspaceAt.x+83*scale,workspaceAt.y+18*scale},IM_COL32(178,200,220,255));
    ui::SameLine(0,10*scale);
    ui::PushStyleColor(ImGuiCol_Button,color(0x234976));ui::PushStyleColor(ImGuiCol_Text,color(0xc9e4ff));
    if(ui::Button("导出  EXE",{126*scale,30*scale}))go(Op::Export);
    ui::PopStyleColor(2);hint("保存、检查并导出独立游戏    Ctrl+B");
    if(wantCommand){commands.clear();ui::OpenPopup("命令面板");wantCommand=false;}
    ui::SetNextWindowPos({vp->Pos.x+width/2,vp->Pos.y+80*scale},ImGuiCond_Appearing,{.5f,0});
    ui::SetNextWindowSize({513*scale,405*scale});
    if(ui::BeginPopup("命令面板")){
        ui::TextDisabled("查找面板或执行命令    /    Ctrl+K");
        if(ui::IsWindowAppearing())ui::SetKeyboardFocusHere();
        ui::SetNextItemWidth(-1);
        bool enter=ui::InputTextWithHint("##find","搜索命令或面板名称",&commands,ImGuiInputTextFlags_EnterReturnsTrue);
        ui::Separator();
        auto match=[&](const char* name){
            if(!commands.empty()&&!ImStristr(name,nullptr,commands.c_str(),nullptr))return false;
            if(ui::Selectable(name)||enter){enter=false;ui::CloseCurrentPopup();return true;}return false;
        };
        for(int i=0;i<PanelCount;++i)if(match(i==Scenes?"关卡   Scenes":i==Tree?"层级树   Hierarchy":panels[i]))revealPanel(i);
        for(auto [name,op]:{std::pair{"保存项目   Ctrl+S",Op::Save},{"从入口运行 / 停止    F5",Op::Play},
            {"运行本关    F6",Op::PlayHere},{"导出 EXE    Ctrl+B",Op::Export},{"新建项目   Ctrl+N",Op::New},
            {"新建岩冠之境",Op::SummitGame},{"新建霜岭遗境",Op::FrostGame},{"新建曙光边境",Op::WildsGame},{"新建潮汐之境",Op::TidesGame},{"新建苍岚远境",Op::HorizonGame},{"新建雾海行纪",Op::FrontierGame},{"新建逐光之誓",Op::Dawn},{"新建长风谷",Op::Highlands},{"新建第三人称冒险",Op::EmptyQuest},{"新建风塔遗迹",Op::Ruins},{"新建 3D 项目",Op::NewSpace},{"新建云端回路",Op::Island},{"打开项目   Ctrl+O",Op::Open},{"导入资源",Op::Import},{"碰撞调试   F8",Op::OverlayPhysics}})
            if(match(name))go(op);
        if(match("双视图布局"))setup=1;
        if(match("恢复默认布局"))setup=0;
        ui::EndPopup();
    }
    ui::End();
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
    for(int id:{Tree,Scenes,SceneView,GameView,Properties,Resources,Materials,Prefabs,Timeline,Monitor,Console,GraphView,Catalog,Plugins}) {
        if(!openPanel[id])continue;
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
            }
        }
        ui::End();
    }
    if(!gameVisible&&s.running&&focusPanel!=GameView){gameInput=false;clearPointer();}
    if(!focusFrames)focusPanel=-1;
    strip("###status",vp,vp->Size.y-foot,foot,0x131820);
    auto* d=ui::GetWindowDrawList();auto pos=ui::GetWindowPos();
    d->AddCircleFilled({pos.x+15*scale,pos.y+foot/2},4*scale,ui::GetColorU32(s.failed?color(0xf06d70):aqua));
    ui::PushFont(nullptr,15);
    ui::SetCursorPos({27*scale,4*scale});
    ui::PushClipRect(pos,{pos.x+vp->Size.x-565*scale,pos.y+foot},true);
    ui::TextDisabled("%s",utf8(s.message).c_str());
    ui::PopClipRect();
    if(ui::IsItemClicked())revealPanel(Console);
    ui::SetCursorPos({vp->Size.x-548*scale,4*scale});
    ui::TextColored(s.running?aqua:azure,"%s",s.running?s.paused?"暂停":"运行":"编辑");
    ui::SameLine(0,18*scale);
    ui::TextDisabled("%s%s     %s     Win64      /      FUYA   2.0.1",fps?std::format("{} FPS     ",fps).c_str():"",
        s.running?"120 Hz":s.project.space.adventure?"3D RPG":s.project.space.enabled?"3D":"2D",c.software()?"WARP":c.d3d12()?"D3D12":"D3D11");
    if(!s.exported.empty()){
        ui::SameLine(0,15*scale);ui::TextColored(aqua,"打开产物");
        if(ui::IsItemClicked())go(Op::BuildFolder);
    }
    ui::PopFont();
    ui::End();
    planWorld();prefabWorkshop();first=false;
}
} // namespace studio
