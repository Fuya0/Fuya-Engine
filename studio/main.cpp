#include "editor.hpp"
#include <windowsx.h>
#include "fuya/windows_diagnostics.hpp"
#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

#include <d3d11.h>
#include <dwmapi.h>
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);

namespace studio {
namespace {
LRESULT CALLBACK procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if(msg==WM_NCCREATE)
        SetWindowLongPtrW(h,GWLP_USERDATA,LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* a=reinterpret_cast<App*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!a)return DefWindowProcW(h,msg,w,l);
    if(a->uiReady&&ImGui_ImplWin32_WndProcHandler(h,msg,w,l))return 1;
    try {
        switch(msg){
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={1040,680};return 0;
        case WM_CLOSE:
            if(a->canLeave()){a->finishProtection(true);a->quit=true;}
            return 0;
        case WM_QUERYENDSESSION:
            a->protect(true);return TRUE;
        case WM_KILLFOCUS:
            a->clearPointer();a->drag=false;a->panning=false;a->focusLost=true;return 0;
        case WM_DPICHANGED:{
            auto& r=*reinterpret_cast<RECT*>(l);
            SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);return 0;
        }
        case WM_DROPFILES:{
            auto drop=reinterpret_cast<HDROP>(w);
            const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
            std::vector<fs::path> files;
            for(UINT i=0;i<count&&i<256;++i) {
                std::wstring file(DragQueryFileW(drop,i,nullptr,0)+1,0);
                file.resize(DragQueryFileW(drop,i,file.data(),UINT(file.size())));files.emplace_back(file);
            }
            DragFinish(drop);
            if(a->s.running){a->s.say(L"请停止试玩后导入文件",true);return 0;}
            if(count>256){a->s.say(L"一次最多拖入 256 个文件，请分批导入",true);return 0;}
            const auto doc=std::find_if(files.begin(),files.end(),[](const auto& file){
                return _wcsicmp(file.extension().c_str(),L".fuya")==0;
            });
            if(doc!=files.end()){
                if(files.size()==1)a->openProject(*doc);
                else if(a->hub.visible)a->hub.error="请单独拖入一个项目文件";
                else a->s.say(L"请将工程与素材分开拖入",true);
            }else if(!a->hub.visible){
                a->revealPanel(Resources);
                importProjectFiles(*a,files);
            }else a->hub.error="请先打开项目，再拖入素材";
            return 0;
        }
        case WM_ERASEBKGND:return 1;
        case WM_SYSCOMMAND:if((w&0xfff0)==SC_KEYMENU)return 0;break;
        }
    } catch(const std::exception& ex){a->s.say(wide(ex.what()),true);}
    return DefWindowProcW(h,msg,w,l);
}
}

void App::syncDevice(){
    if(graphics==c.device())return;
    if(graphics)ImGui_ImplDX11_Shutdown();
    graphics=nullptr;
    auto device=static_cast<ID3D11Device*>(c.device());
    if(!device)throw std::runtime_error("No D3D11 device");
    ID3D11DeviceContext* context{};
    device->GetImmediateContext(&context);
    bool ok=ImGui_ImplDX11_Init(device,context);
    context->Release();
    if(!ok)throw std::runtime_error("Cannot initialize D3D11 UI renderer");
    graphics=device;
    thumbs.fill(nullptr);balls.fill(nullptr);
}
static void releaseUI(App& app){
    if(!app.uiReady)return;
    app.s.logSink=nullptr;
    app.uiReady=false;
    ImGui::DestroyPlatformWindows();
    if(app.graphics)ImGui_ImplDX11_Shutdown();
    app.graphics=nullptr;
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}
void App::shutdownUI() {
    if(uiReady&&!automated&&!hub.visible)saveLayout(workspace/"layout.ini");
    releaseUI(*this);
}

// Use the same dispatch path for ordinary frames and queue backpressure.
// Preserve script shortcuts, IME input and platform-window events. Avoid
// starving the GPU completion check under continuous mouse movement.
static void pumpEvents(App& app){
    MSG msg{};
    for(unsigned i=0;i<128&&!app.quit&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i){
        if(msg.message==WM_QUIT){app.quit=true;break;}
        if(app.scriptKeys(msg))continue;
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
}

void App::paint(const fs::path& shot) {
    RECT rect{};GetClientRect(window,&rect);
    if(rect.right<1||rect.bottom<1)return;
    c.resize(rect.right,rect.bottom);
    // Do not start ImGui or advance play mode while waiting on this frame.
    // Automated captures require a complete frame on each paint.
    const fuya::Color clear{.05f,.056f,.07f,1};
    if(automated||!shot.empty()){
        if(!c.begin(clear))throw std::runtime_error("Editor frame unavailable");
    }else{
        for(;;){
            auto status=c.tryBegin(clear,16);
            if(status==fuya::FrameStart::Ready)break;
            if(status==fuya::FrameStart::Suspended)return;
            pumpEvents(*this);
            if(quit||IsIconic(window))return;
            GetClientRect(window,&rect);
            if(rect.right<1||rect.bottom<1)return;
            c.resize(rect.right,rect.bottom);
        }
    }
    syncDevice();
    if(!hub.visible)refresh();
    if(layoutTask){
        if(layoutTask==1)saveLayout(workspace/"custom.ini");
        else if(!loadLayout(workspace/"custom.ini"))s.say(L"尚未保存自定义布局",true);
        layoutTask=0;
    }
    auto& io=ImGui::GetIO();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    if(automated)io.DeltaTime=1/60.f;
    ImGui::NewFrame();
    if(hub.visible)hubView();
    else{shortcuts();workspaceUI();}
    ImGui::Render();
    auto* data=ImGui::GetDrawData();
    current.triangles=data->TotalIdxCount/3;
    auto renderStart=Clock::now();
    c.overlay([&]{ImGui_ImplDX11_RenderDrawData(data);});
    if(io.ConfigFlags&ImGuiConfigFlags_ViewportsEnable){
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
    current.render=ms(renderStart);
    if(!shot.empty())c.savePng(shot.wstring());
    c.end(!automated);
    ++frames;
    if(io.WantSaveIniSettings){
        if(!automated&&!hub.visible)saveLayout(workspace/"layout.ini");
        io.WantSaveIniSettings=false;
    }
    if(!hub.visible){
        sample();
        if(!ImGui::IsAnyItemActive()||protection.job.valid())protect();
    }
}

bool launch(App& a,const fs::path& file) {
    WNDCLASSW wc{};wc.lpfnWndProc=procedure;
    wc.lpszClassName=L"FuyaStudio09";
    wc.style=CS_DBLCLKS;wc.hInstance=GetModuleHandleW(nullptr);
    wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc))throw std::runtime_error("Cannot register editor window");
    RECT desktop{};SystemParametersInfoW(SPI_GETWORKAREA,0,&desktop,0);
    RECT r{0,0,a.automated?LONG(W):std::min<LONG>(1840,desktop.right-desktop.left-48),
        a.automated?LONG(H):std::min<LONG>(1040,desktop.bottom-desktop.top-86)};
    AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE);
    const int width=r.right-r.left,height=r.bottom-r.top;
    a.window=CreateWindowW(wc.lpszClassName,L"Fuya Engine " FUYA_VERSION,WS_OVERLAPPEDWINDOW,
        (desktop.right+desktop.left-width)/2,(desktop.top+desktop.bottom-height)/2,width,height,
        nullptr,nullptr,wc.hInstance,&a);
    if(!a.window)throw std::runtime_error("Cannot create editor window");
    DWORD dark=1;
    DwmSetWindowAttribute(a.window,20,&dark,sizeof(dark));
    GetClientRect(a.window,&r);
    a.c.open(a.window,r.right,r.bottom);
    a.workspace=a.home/L".codex"/L"workspace";
    if(a.automated)a.workspace=fs::current_path()/".codex"/"qa"/("workspace-"+std::to_string(GetTickCount64()));
    if(a.beginnerTest){
        auto root=fs::current_path()/".codex"/"qa"/"first";
        fs::create_directories(root);
        auto run=root/"run.txt";
        uint64_t id{};
        if(a.testPhase==1){
            id=GetTickCount64();
            std::ofstream(run,std::ios::trunc)<<id;
        }else if(!(std::ifstream(run)>>id))throw std::runtime_error("No interrupted project to resume");
        auto folder=root/std::to_string(id);
        a.workspace=folder/"workspace";a.projects=folder/"projects";
    }
    fs::create_directories(a.workspace);
    a.initUI();
    if(a.automated) {
        if(!a.composeFile.empty())a.composeProject(a.composeFile);
        else if(a.galleryTest)a.smokeGallery(fs::current_path()/".codex"/"qa"/"gallery");
        else if(a.beginnerTest)a.smokeBeginner(fs::current_path()/".codex"/"qa"/"first");
        else a.smoke(fs::current_path()/".codex"/"qa");
        a.shutdownUI();DestroyWindow(a.window);return true;
    }
    DragAcceptFiles(a.window,TRUE);
    fs::create_directories(a.projects);
    a.showHub();
    if(!file.empty())a.openProject(file);
    ShowWindow(a.window,SW_SHOWMAXIMIZED);UpdateWindow(a.window);
    auto before=Clock::now();
    fuya::FixedClock clock;
    bool lastRun=false,gameKeys=false;
    HIMC editorIme=nullptr;
    while(!a.quit) {
        pumpEvents(a);
        if(a.quit)break;
        if(IsIconic(a.window)){
            if(!a.hub.visible)a.protect();
            MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);before=Clock::now();continue;
        }
        auto now=Clock::now();
        const double elapsed=std::chrono::duration<double>(now-before).count();before=now;
        a.current.frame=float(elapsed*1000);
        a.watchTime+=elapsed;a.frameTime+=elapsed;
        if(a.watchTime>.32){a.watchTime=0;if(!a.hub.visible)a.refreshTools();}
        const bool live=a.s.running&&!a.s.paused;
        if(live!=lastRun){clock.reset();lastRun=live;}
        if(a.preview&&!live&&a.s.selected())
            a.previewAt=std::fmod(a.previewAt+float(elapsed),a.s.selected()->period);
        a.artClock+=float(elapsed);
        if(live)clock.advance(a.slow?elapsed*.25:elapsed,[&](float){a.tick();});
        if(a.frameTime>.5){a.fps=int(a.frames/a.frameTime+.5);a.frameTime=0;a.frames=0;}
        a.paint();
        if(a.quit)break;
        // Leave IME composition available in property and script fields,
        // even during play. Restore precisely the original window context.
        bool capture=a.s.running&&!a.s.paused&&!ImGui::GetIO().WantTextInput;
        if(capture!=gameKeys){
            if(capture)editorIme=ImmAssociateContext(a.window,nullptr);
            else ImmAssociateContext(a.window,editorIme);
            gameKeys=capture;
        }
        // Bound the background redraw rate. Never throttle a running game.
        if(a.hub.visible)MsgWaitForMultipleObjects(0,nullptr,FALSE,25,QS_ALLINPUT);
        else if(!live&&GetForegroundWindow()!=a.window&&!ImGui::IsMouseDown(0))
            MsgWaitForMultipleObjects(0,nullptr,FALSE,130,QS_ALLINPUT);
    }
    if(gameKeys)ImmAssociateContext(a.window,editorIme);
    a.stage.stop();a.shutdownUI();DestroyWindow(a.window);return true;
}

// The CLI uses the same new-project, asset, validation and package paths as
// the editor. A layout script is executed once and its objects become normal,
// editable scene data. Only attached behaviors run in the shipped player.
static int projectCommand(App& app,int count,wchar_t** args){
    using namespace fuya::studio;
    const std::wstring_view verb=args[1];
    if(count<3)throw std::runtime_error("expected a .fuya document");
    auto file=fs::absolute(args[2]);
    if(verb==L"--new-free"){
        if(count!=3||fs::exists(file))throw std::runtime_error("expected a new project file");
        fs::create_directories(file.parent_path());
        if(!app.s.skyway(file,true,true))throw std::runtime_error(utf8(app.s.message));
        return 0;
    }
    Project p;std::string why;
    if(!loadProject(p,file,why))throw std::runtime_error(why);
    if(verb==L"--export-project"){
        if(count!=3)throw std::runtime_error("expected one project document");
        Game probe;
        auto target=file.parent_path()/L"Build"/(file.stem().wstring()+L".exe");
        if(!probe.start(p,why)||!exportGame(p,app.home/L"FuyaPlayer.exe",target,why))
            throw std::runtime_error(why);
        return 0;
    }
    if(count<4||!importAsset(p,fs::absolute(args[3]),why))
        throw std::runtime_error(why.empty()?"expected an asset":why);
    if(verb!=L"--import-asset"){
        if(!p.space.scripted||p.assets.back().kind!=Kind::Lua)
            throw std::runtime_error("expected a scripted 3D project and Lua source");
        const bool layout=verb==L"--import-scene";
        if(layout&&(!p.space.objects.empty()||!p.entities.empty()||count!=4))
            throw std::runtime_error("import into an empty scene before adding components");
        int host{};
        if(count>4&&std::wstring_view(args[4])!=L"-"){
            auto name=utf8(args[4]);
            for(auto& o:p.space.objects)if(o.name==name){
                if(host)throw std::runtime_error("ambiguous object name");
                host=o.id;
            }
            if(!host)throw std::runtime_error("missing component owner");
        }else{
            host=1;
            while(p.space.find(host))++host;
            Object3D control;
            control.id=host;control.name=utf8(fs::path(args[3]).stem().wstring());
            control.visible=false;p.space.objects.push_back(std::move(control));
        }
        Behavior3D behavior;
        behavior.script=p.assets.back().name;
        for(int i=5;i<count;++i){
            auto opt=utf8(args[i]);
            auto split=opt.find('=');
            if(split==std::string::npos)throw std::runtime_error("expected name=value");
            size_t used{};
            double v=std::stod(opt.substr(split+1),&used);
            if(split+1+used!=opt.size())throw std::runtime_error("invalid parameter");
            behavior.params[opt.substr(0,split)]=v;
        }
        p.space.find(host)->behaviors.push_back(std::move(behavior));
        Game g;
        if(!g.start(p,why))throw std::runtime_error(why);
        if(layout){
            g.tick(1.f/120,{});
            if(!g.error().empty())throw std::runtime_error(g.error());
            p.space=g.world().space;
            std::erase_if(p.space.objects,[host](auto& o){return o.id==host;});
            p.space.post.enabled=true;
            p.assets.pop_back();
        }
    }
    if(!saveProject(p,file,why))throw std::runtime_error(why);
    return 0;
}
} // namespace studio

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    fuya::diagnostics::install(fuya::diagnostics::Host::Editor);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool automated=false;
    int result=0;
    const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(hr))return 3;
    try {
        studio::App app;
        int count{};
        auto args=CommandLineToArgvW(GetCommandLineW(),&count);
        std::wstring name(32768,L'\0');
        name.resize(GetModuleFileNameW(nullptr,name.data(),DWORD(name.size())));
        app.home=std::filesystem::path(name).parent_path();
        const std::wstring_view verb=args&&count>1?args[1]:L"";
        if(verb==L"--new-free"||verb==L"--import-scene"||verb==L"--attach3d"||
           verb==L"--import-asset"||verb==L"--export-project"){
            automated=true;
            try{result=studio::projectCommand(app,count,args);}
            catch(...){LocalFree(args);throw;}
            LocalFree(args);CoUninitialize();return result;
        }
        std::filesystem::path file;
        for(int i=1;args&&i<count;++i) {
            if(std::wstring_view(args[i])==L"--compose"&&i+1<count){
                automated=true;app.composeFile=std::filesystem::absolute(args[++i]);
            }else if (std::wstring_view(args[i])==L"--smoke")automated=true;
            else if(std::wstring_view(args[i])==L"--gallery-create"){automated=true;app.galleryTest=true;}
            else if(std::wstring_view(args[i])==L"--first-create"){automated=true;app.testPhase=1;}
            else if(std::wstring_view(args[i])==L"--first-recover"){automated=true;app.testPhase=2;}
            else file=args[i];
        }
        LocalFree(args);
        app.automated=automated;app.beginnerTest=app.testPhase!=0;
        app.projects=app.home/L".codex"/L"projects";
        try{if(!studio::launch(app,file))result=2;}
        catch(...){
            if(!automated&&app.uiReady){try{app.protect(true);}catch(...){}}
            // The outer error dialog pumps messages after app is destroyed.
            // Disconnect our HWND first, then release platform windows and
            // UI resources on their owning thread while Canvas is still alive.
            HWND h=app.window;
            if(h&&GetWindowLongPtrW(h,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(&app))
                SetWindowLongPtrW(h,GWLP_USERDATA,0);
            else h=nullptr;
            try{studio::releaseUI(app);}catch(...){}
            if(h)DestroyWindow(h);
            app.window=nullptr;
            throw;
        }
    } catch(const std::exception& error) {
        std::fprintf(stderr,"Studio: %s\n",error.what());
        if(automated)std::ofstream(".codex/qa/studio-error.txt")<<error.what();
        else MessageBoxW(nullptr,studio::wide(error.what()).c_str(),L"Fuya Engine",MB_ICONERROR);
        result=1;
    }
    CoUninitialize();
    return result;
}
