#include "editor.hpp"
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace studio {
namespace {
LRESULT CALLBACK procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if(msg==WM_NCCREATE) {
        auto* data=reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h,GWLP_USERDATA,LONG_PTR(data->lpCreateParams));
    }
    auto* a=reinterpret_cast<App*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!a) return DefWindowProcW(h,msg,w,l);
    auto point=[&] {return a->view.toWorld({float(GET_X_LPARAM(l)),float(GET_Y_LPARAM(l))});};
    try {
        switch(msg){
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={992,675};return 0;
        case WM_CLOSE:
            if(a->canLeave())a->quit=true;
            a->stale=true;return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint{};BeginPaint(h,&paint);EndPaint(h,&paint);
            a->stale=true;return 0;
        }
        case WM_SIZE:a->stale=true;return 0;
        case WM_DPICHANGED: {
            RECT r=*reinterpret_cast<RECT*>(l);
            SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
        case WM_KILLFOCUS:a->pad={};a->clickPending=a->actionPending=a->scrub=a->drag=false;return 0;
        case WM_MOUSEMOVE:a->move(point());return 0;
        case WM_MOUSEWHEEL:a->wheel(GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA);return 0;
        case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:
            a->click(point(),msg==WM_LBUTTONDBLCLK);
            if(a->drag||a->scrub||a->pad.click)SetCapture(h);
            a->stale=true;return 0;
        case WM_LBUTTONUP:
            if(GetCapture()==h)ReleaseCapture();
            [[fallthrough]];
        case WM_CAPTURECHANGED:a->scrub=a->drag=false;a->pad.click=false;return 0;
        case WM_KEYDOWN:case WM_KEYUP:a->key(unsigned(w),msg==WM_KEYDOWN,(l&(1LL<<30))!=0);return 0;
        }
    } catch(const std::exception& e){a->s.say(wide(e.what()),true);a->stale=true;}
    return DefWindowProcW(h,msg,w,l);
}

bool launch(App& a,const fs::path& file) {
    WNDCLASSW wc{};
    wc.lpfnWndProc=procedure;wc.lpszClassName=L"FuyaStudio04";
    wc.style=CS_DBLCLKS;wc.hInstance=GetModuleHandleW(nullptr);
    wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc))throw std::runtime_error("Cannot register editor window");
    RECT desktop{};SystemParametersInfoW(SPI_GETWORKAREA,0,&desktop,0);
    const float scale=a.automated?1.f:std::min({1.f,(desktop.right-desktop.left-38)/W,(desktop.bottom-desktop.top-74)/H});
    RECT r{0,0,LONG(W*scale),LONG(H*scale)};
    AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE);
    const int width=r.right-r.left,height=r.bottom-r.top;
    a.window=CreateWindowW(wc.lpszClassName,L"Fuya Engine 0.4   /   场景编辑器",WS_OVERLAPPEDWINDOW,
        (desktop.right+desktop.left-width)/2,(desktop.top+desktop.bottom-height)/2,width,height,
        nullptr,nullptr,wc.hInstance,&a);
    if(!a.window)throw std::runtime_error("Cannot create editor window");
    GetClientRect(a.window,&r);
    a.c.open(a.window,r.right,r.bottom);
    if(a.automated) {
        a.smoke(fs::current_path()/".codex"/"qa");return true;
    }

    fs::create_directories(a.projects);
    auto doc=file.empty()?a.projects/L"星潮信使"/L"星潮信使.fuya":file;
    const bool loaded=file.empty()&&!fs::exists(doc)?a.s.adventure(doc):a.s.open(doc);
    if(!loaded) {
        MessageBoxW(a.window,a.s.message.c_str(),L"项目打开失败",MB_ICONWARNING);
        auto scratch=a.projects/(L"空白项目-"+std::to_wstring(GetTickCount64()))/L"空白项目.fuya";
        if(!a.s.fresh(scratch))return false;
    }
    if(file.empty()&&loaded) {
        a.s.selection=0;
        a.s.selectScene(a.s.project.entry);
        a.s.say(L"F5 从菜单试玩   ·   F6 直接进入当前场景   ·   在下方选择场景、预制体、资源和动画");
    }
    a.refresh();a.paint();
    ShowWindow(a.window,SW_SHOWNORMAL);UpdateWindow(a.window);
    auto before=std::chrono::steady_clock::now();
    fuya::FixedClock clock;
    bool lastRun=false;
    while(!a.quit) {
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT){a.quit=true;break;}
            if(a.scriptKeys(msg))continue;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        if(a.quit)break;
        auto now=std::chrono::steady_clock::now();
        const double elapsed=std::chrono::duration<double>(now-before).count();before=now;
        a.watchTime+=elapsed;a.frameTime+=elapsed;
        if(a.watchTime>.32) {
            a.watchTime=0;
            auto old=a.s.message;
            a.s.watch();
            if(old!=a.s.message)a.stale=true;
        }
        bool live=a.s.running&&!a.s.paused&&!IsIconic(a.window);
        if(live!=lastRun){clock.reset();lastRun=live;}
        if(a.preview&&!live&&!IsIconic(a.window)&&a.s.selected()){
            a.previewAt=std::fmod(a.previewAt+float(elapsed),a.s.selected()->period);
            a.stale=true;
        }
        if(live) clock.advance(elapsed,[&](float){a.tick();});
        if(a.frameTime>.5) {
            a.fps=int(a.frames/a.frameTime+.5);a.frameTime=0;a.frames=0;
        }
        if(a.stale&&!IsIconic(a.window)) a.paint();
        else MsgWaitForMultipleObjects(0,nullptr,FALSE,live?2:50,QS_ALLINPUT);
    }
    a.stage.stop();DestroyWindow(a.window);
    return true;
}
} // namespace

// Built-in integration test: send normal mouse commands to the native editor,
// using only temporary projects. No player's current document is touched.
void App::smoke(const fs::path& dir) {
    fs::create_directories(dir);
    const auto sandbox=dir/(L"studio-"+std::to_wstring(GetTickCount64()));
    auto require=[&](bool ok,const char* action){
        if(!ok)throw std::runtime_error(std::string(action)+" / "+utf8(s.message));
    };
    auto send=[&](UINT msg,Vec2 pos) {
        const Vec2 actual=view.toPixel(pos);
        SendMessageW(window,msg,0,MAKELPARAM(int(actual.x+.5f),int(actual.y+.5f)));
    };
    auto press=[&](Op op,int arg=0){
        paint();
        for(auto& h:hot) if(h.op==op && h.arg==arg){
            const Vec2 p{h.box.x+h.box.w/2,h.box.y+h.box.h/2};
            send(WM_LBUTTONDOWN,p);send(WM_LBUTTONUP,p);return;
        }
        throw std::runtime_error("Control not accessible");
    };
    auto travel=[&](Vec2 from,Vec2 to) {
        auto surfaceBox=surface();
        auto convert=[&](Vec2 pt){return Vec2{surfaceBox.x,surfaceBox.y}+pt*(surfaceBox.w/s.project.width);};
        send(WM_LBUTTONDOWN,convert(from));send(WM_MOUSEMOVE,convert(to));send(WM_LBUTTONUP,convert(to));
    };
    projects=sandbox;
    refresh();
    press(Op::New);
    const auto blank=s.document;
    require(!blank.empty() && s.project.entities.empty() && fs::exists(blank),"new");
    paint();
    press(Op::Create,int(Shape::Ship));
    travel({480,270},{150,268});
    require(s.selected() && s.selected()->x<155,"drag ship");
    press(Op::Create,int(Shape::Gem));
    travel({480,270},{420,268});
    press(Op::Toggle,Hud);
    press(Op::Toggle,Stars);
    s.project.goal=1;
    press(Op::Save);
    require(!s.dirty && s.open(blank) && s.project.entities.size()==2,"save and open");
    press(Op::Play);
    pad.right=true;
    for(int i=0;i<116;++i)tick();
    require(s.game.world().phase==Phase::Won,"collect and win");
    paint(dir/L"studio-win.png");
    press(Op::Stop);
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export blank game");
    fs::copy_file(s.exported,dir/L"FromBlank.exe",fs::copy_options::overwrite_existing);
    // Build a second scene through the actual scene strip, create a
    // template, instantiate it across scenes and exercise the timeline.
    press(Op::Select,2);
    press(Op::Tab,Prefabs);press(Op::MakePrefab);
    require(s.project.prefabs.size()==1,"save template");
    press(Op::Tab,Scenes);press(Op::AddScene);
    require(s.project.sceneId==2&&s.project.entities.empty(),"create scene");
    press(Op::Tab,Prefabs);press(Op::PlacePrefab,1);
    require(s.selected()&&s.selected()->prefab==1,"place template");
    press(Op::Tab,Timeline);press(Op::MotionType,int(Motion::Bob));press(Op::Seek);
    require(previewAt>.8f && previewAt<1.2f,"scrub timeline");
    press(Op::MotionType,int(Motion::Keys));press(Op::Seek);
    travel({480,270},{572,338});
    require(s.selected()->keys.size()==3&&std::abs(pose(*s.selected(),1).x-572)<2,"record motion");
    press(Op::KeyValue,5);
    require(s.selected()->keys.size()==2,"delete key");
    press(Op::Undo);
    require(s.selected()->keys.size()==3,"undo key removal");
    press(Op::MotionType,int(Motion::Bob));
    press(Op::Rewind);press(Op::Tab,Prefabs);press(Op::SyncPrefab);
    require(s.project.scene(1)->entities[1].motion==Motion::Bob,"cross-scene update");
    press(Op::Create,int(Shape::Button));
    press(Op::Tab,Scenes);press(Op::AddScene);
    press(Op::Create,int(Shape::Label));
    press(Op::SceneSelect,2);press(Op::Select,2);
    press(Op::Destination,2);press(Op::Toggle,ResetScore);
    press(Op::Camera,1);press(Op::Toggle,Follow);
    press(Op::Save);
    require(s.open(blank)&&s.project.sceneId==2&&s.project.follow&&s.project.entities[1].target==3,"restore links");
    press(Op::PlayHere);
    require(s.game.world().sceneId==2,"preview just this scene");
    travel({480,270},{480,270});tick();
    require(s.game.world().sceneId==3,"dispatch a brief button click");
    press(Op::Stop);press(Op::Camera,0);
    const auto sample=sandbox/L"星海拾光"/L"星海拾光.fuya";
    require(s.fresh(sample,true),"create sample");
    refresh();
    press(Op::Play);
    for(int i=0;i<12;++i)tick();
    const auto time=s.game.world().time;
    press(Op::Tab,Resources);
    press(Op::PickAsset,1);
    press(Op::EditScript,-2);
    require(testEdit(L"function update(self,dt) self.angle=121 end"),"reload in script window");
    tick();
    require(s.game.world().entities.back().angle==121 && s.game.world().time>time,"live state");
    require(!testEdit(L"function update("),"reject syntax");
    tick();
    require(s.game.world().entities.back().angle==121,"preserve previous script");
    require(testEdit(L"function update(self,dt) self.angle=141 end") && closeScript(),"repair Lua in place");
    tick();
    require(s.game.world().entities.back().angle==141,"applied repaired version");
    press(Op::Stop);
    // Start fresh again, leaving the distributed sample untouched by the negative test.
    require(s.fresh(sandbox/L"demo"/L"星海拾光.fuya",true),"new playable sample");
    refresh();
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"standalone sample");
    fs::copy_file(s.exported,dir/L"StarRun.exe",fs::copy_options::overwrite_existing);
    const auto game=sandbox/L"星潮信使"/L"星潮信使.fuya";
    require(s.adventure(game)&&s.open(game),"reopen campaign");
    tab=Scenes;assetIndex=-1;refresh();
    press(Op::SceneSelect,2);
    press(Op::Camera,1);press(Op::Select,2);press(Op::Tab,Timeline);
    paint(dir/L"animation.png");press(Op::Tab,Prefabs);paint(dir/L"prefabs.png");
    press(Op::Tab,Scenes);press(Op::Camera,0);
    press(Op::Play);
    require(s.game.world().sceneId==1,"entry differs from currently edited scene");
    travel({184,348},{104,195});tick();
    require(s.game.world().sceneId==2,"menu start");
    pad.right=true;
    for(int i=0;i<405&&s.game.world().sceneId==2;++i)tick();
    require(s.game.world().sceneId==3,"first goal");
    pad={};pad.left=true;
    for(int i=0;i<120;++i)tick();
    pad={};pad.up=true;
    for(int i=0;i<156;++i)tick();
    pad={};pad.right=true;
    for(int i=0;i<322&&s.game.world().sceneId==3;++i)tick();
    require(s.game.world().sceneId==4&&s.game.world().totalScore==6,"results");
    paint(dir/L"campaign-win.png");
    press(Op::Stop);
    require(s.project.sceneId==2,"restore edited scene");
    press(Op::SceneSelect,1);press(Op::Select,2);press(Op::Tab,Timeline);
    press(Op::Seek);paint(dir/L"keyframes.png");
    press(Op::Tab,Scenes);press(Op::SceneSelect,1);press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export full campaign");
    fs::copy_file(s.exported,dir/L"Startide.exe",fs::copy_options::overwrite_existing);
    mouse={-1,-1};assetIndex=-1;s.exported.clear();s.say(L"F5 从菜单试玩   ·   F6 直接进入当前场景   ·   在下方选择场景、预制体、资源和动画");
    paint(dir/L"studio.png");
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
