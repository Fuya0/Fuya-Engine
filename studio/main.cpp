#include "editor.hpp"
#include <windowsx.h>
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
            if(a->canLeave())a->quit=true;
            return 0;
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
            for(auto& file:files) {
                if(_wcsicmp(file.extension().c_str(),L".fuya")==0) {
                    if(files.size()==1&&a->canLeave()&&a->s.open(file))a->defaults();
                } else if(a->s.addResource(file)) {
                    a->assetIndex=int(a->s.project.assets.size())-1;a->revealPanel(Resources);
                }
            }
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
void App::shutdownUI() {
    if(!uiReady)return;
    if(!automated)saveLayout(workspace/"layout.ini");
    s.logSink=nullptr;
    uiReady=false;
    ImGui::DestroyPlatformWindows();
    if(graphics)ImGui_ImplDX11_Shutdown();
    graphics=nullptr;
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

void App::paint(const fs::path& shot) {
    RECT rect{};GetClientRect(window,&rect);
    if(rect.right<1||rect.bottom<1)return;
    c.resize(rect.right,rect.bottom);
    if(!c.begin({.05f,.056f,.07f,1}))return;
    syncDevice();
    refresh();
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
    shortcuts();
    workspaceUI();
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
        if(!automated)saveLayout(workspace/"layout.ini");
        io.WantSaveIniSettings=false;
    }
    sample();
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
    a.window=CreateWindowW(wc.lpszClassName,L"Fuya Engine 2.0    /    Studio",WS_OVERLAPPEDWINDOW,
        (desktop.right+desktop.left-width)/2,(desktop.top+desktop.bottom-height)/2,width,height,
        nullptr,nullptr,wc.hInstance,&a);
    if(!a.window)throw std::runtime_error("Cannot create editor window");
    DWORD dark=1;
    DwmSetWindowAttribute(a.window,20,&dark,sizeof(dark));
    GetClientRect(a.window,&r);
    a.c.open(a.window,r.right,r.bottom);
    a.workspace=a.home/L".codex"/L"workspace";
    if(a.automated)a.workspace=fs::current_path()/".codex"/"qa"/("workspace-"+std::to_string(GetTickCount64()));
    fs::create_directories(a.workspace);
    a.initUI();
    if(a.automated) {
        a.smoke(fs::current_path()/".codex"/"qa");
        a.shutdownUI();DestroyWindow(a.window);return true;
    }
    DragAcceptFiles(a.window,TRUE);
    fs::create_directories(a.projects);
    auto doc=file.empty()?a.projects/L"岩冠之境"/L"岩冠之境.fuya":file;
    const bool loaded=file.empty()&&!fs::exists(doc)?a.s.ruins(doc,false,true,false,false,false,false,false,false,true):a.s.open(doc);
    if(!loaded) {
        MessageBoxW(a.window,a.s.message.c_str(),L"项目打开失败",MB_ICONWARNING);
        auto scratch=a.projects/(L"空白项目-"+std::to_wstring(GetTickCount64()))/L"空白项目.fuya";
        if(!a.s.fresh(scratch))return false;
    }
    if(file.empty()&&loaded&&!a.s.project.space.enabled)a.s.selectScene(a.s.project.entry);
    a.defaults();
    if(file.empty()&&loaded&&!a.s.project.space.marks.empty()){
        a.recallView(0);a.select3D(0);
    }
    a.s.say(L"拖动标签可停靠面板    ·    F5 运行    ·    Ctrl+K 搜索命令");
    ShowWindow(a.window,SW_SHOWMAXIMIZED);UpdateWindow(a.window);
    auto before=Clock::now();
    fuya::FixedClock clock;
    bool lastRun=false,gameKeys=false;
    HIMC editorIme=nullptr;
    while(!a.quit) {
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT){a.quit=true;break;}
            if(a.scriptKeys(msg))continue;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        if(a.quit)break;
        if(IsIconic(a.window)){
            MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);before=Clock::now();continue;
        }
        auto now=Clock::now();
        const double elapsed=std::chrono::duration<double>(now-before).count();before=now;
        a.current.frame=float(elapsed*1000);
        a.watchTime+=elapsed;a.frameTime+=elapsed;
        if(a.watchTime>.32){a.watchTime=0;a.refreshTools();}
        const bool live=a.s.running&&!a.s.paused;
        if(live!=lastRun){clock.reset();lastRun=live;}
        if(a.preview&&!live&&a.s.selected())
            a.previewAt=std::fmod(a.previewAt+float(elapsed),a.s.selected()->period);
        a.artClock+=float(elapsed);
        if(live)clock.advance(a.slow?elapsed*.25:elapsed,[&](float){a.tick();});
        if(a.frameTime>.5){a.fps=int(a.frames/a.frameTime+.5);a.frameTime=0;a.frames=0;}
        a.paint();
        // Leave IME composition available in property and script fields,
        // even during play. Restore precisely the original window context.
        bool capture=a.s.running&&!a.s.paused&&!ImGui::GetIO().WantTextInput;
        if(capture!=gameKeys){
            if(capture)editorIme=ImmAssociateContext(a.window,nullptr);
            else ImmAssociateContext(a.window,editorIme);
            gameKeys=capture;
        }
        // Bound the background redraw rate. Never throttle a running game.
        if(!live&&GetForegroundWindow()!=a.window&&!ImGui::IsMouseDown(0))
            MsgWaitForMultipleObjects(0,nullptr,FALSE,130,QS_ALLINPUT);
    }
    if(gameKeys)ImmAssociateContext(a.window,editorIme);
    a.stage.stop();a.shutdownUI();DestroyWindow(a.window);return true;
}
} // namespace studio

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool automated=false;
    int result=0;
    const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(hr))return 3;
    try {
        studio::App app;
        int count{};
        auto args=CommandLineToArgvW(GetCommandLineW(),&count);
        std::filesystem::path file;
        for(int i=1;args&&i<count;++i) {
            if (std::wstring_view(args[i])==L"--smoke")automated=true;
            else file=args[i];
        }
        LocalFree(args);
        app.automated=automated;
        std::wstring name(32768,L'\0');
        name.resize(GetModuleFileNameW(nullptr,name.data(),DWORD(name.size())));
        app.home=std::filesystem::path(name).parent_path();
        app.projects=app.home/L".codex"/L"projects";
        if(!studio::launch(app,file))result=2;
    } catch(const std::exception& error) {
        std::fprintf(stderr,"Studio: %s\n",error.what());
        if(automated)std::ofstream(".codex/qa/studio-error.txt")<<error.what();
        else MessageBoxW(nullptr,studio::wide(error.what()).c_str(),L"Fuya Engine",MB_ICONERROR);
        result=1;
    }
    CoUninitialize();
    return result;
}
