#include "fuya/stage.hpp"
#include "fuya/stream.hpp"
#include "../tests/sky_route.hpp"
#include "../tests/ruins_route.hpp"
#include "../tests/frontier_route.hpp"

#include <windows.h>
#include <imm.h>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace fuya;
using namespace fuya::studio;

std::wstring wide(std::string_view source) {
    if (source.empty()) return {};
    const int size = static_cast<int>(source.size());
    const int count = MultiByteToWideChar(CP_UTF8, 0, source.data(), size, nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, source.data(), size, result.data(), count);
    return result;
}

struct Options {
    bool benchmark{},summit{},album{};
    bool smoke{},flow{},reactor{},sky{},blank3D{},ruins{},arena{},valley{},dawn{},resume{},mist{},mistLoad{};
    Options() {
        int count{};
        auto** args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return;
        for (int i=1;i<count;++i) {
            const std::wstring_view arg=args[i];
            summit |= arg==L"--bench-summit";
            album |= arg==L"--views-summit";
            benchmark |= arg==L"--bench-frost"||summit||album;
            mist |= arg==L"--smoke-mist";
            mistLoad |= arg==L"--resume-mist";
            dawn |= arg==L"--smoke-dawn";
            resume |= arg==L"--smoke-resume";
            valley |= dawn||arg==L"--smoke-valley";
            ruins |= valley||arg==L"--smoke-ruins";
            arena |= arg==L"--smoke-arena";
            blank3D |= arg==L"--smoke-blank3d";
            sky |= arg==L"--smoke-sky";
            flow |= arg==L"--smoke-flow";
            reactor |= arg==L"--smoke-reactor";
            smoke |= arg==L"--smoke";
        }
        LocalFree(args);
        smoke |= benchmark||mist||mistLoad||resume||ruins||arena||blank3D||sky||flow||reactor;
    }
};

struct Window {
    HWND handle{};
    WINDOWPLACEMENT previous{sizeof(WINDOWPLACEMENT)};
    bool qualityKey{},galleryKey{},gallery{};
    float wheel{};
    bool quit{}, paused{}, restart{}, fullscreen{}, minimized{};
    Viewport view;
    Vec2 mouse{-1,-1}, pressPoint{};
    bool tracking{},cancelDrag{},orbiting{};
    Vec2 previousMouse{},look{};
    std::array<bool, 256> held{}, pressed{};

    ~Window() {
        if (handle) DestroyWindow(handle);
    }

    void clearInput() {
        held.fill(false);orbiting=false;look={};
        pressed.fill(false);wheel=0;
    }

    // Keep press edges until a simulation tick has seen them, even when press and
    // release both happened between two presentations.
    Pad sample() {
        auto down = [&](unsigned key) { return held[key] || pressed[key]; };
        const Vec2 world = view.toWorld(pressed[VK_LBUTTON] ? pressPoint : mouse);
        Pad state{down('A') || down(VK_LEFT), down('D') || down(VK_RIGHT),
                  down('W') || down(VK_UP), down('S') || down(VK_DOWN),
                  down(VK_SPACE) || down(VK_RETURN), down(VK_LBUTTON), world.x, world.y};
        state.attack=down('J');state.sprint=down(VK_SHIFT);state.walk=down('V');state.dodge=down('K');
        state.leftCam=down('Q');state.rightCam=down('E');state.interact=down('F');
        state.atlas=down('M');state.gear=down('I');state.choice=down('G');state.storm=down('1');state.ward=down('2');
        state.save=down(VK_F2);state.load=down(VK_F3);state.resume=down('C');
        state.lookX=look.x;state.lookY=look.y;look={};
        pressed.fill(false);
        return state;
    }

    void toggleFullscreen() {
        if (!fullscreen) {
            MONITORINFO monitor{sizeof(MONITORINFO)};
            if (!GetWindowPlacement(handle, &previous) ||
                !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor)) return;
            const auto& r = monitor.rcMonitor;
            SetWindowLongPtrW(handle, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(handle, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        } else {
            SetWindowLongPtrW(handle, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetWindowPlacement(handle, &previous);
            SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                         SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        }
        fullscreen = !fullscreen;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM key, LPARAM data) {
        auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            window = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
            window->handle = hwnd;
        }
        if (!window) return DefWindowProcW(hwnd, msg, key, data);
        auto& self = *window;
        switch (msg) {
        case WM_CLOSE: self.quit = true; return 0;
        case WM_DESTROY: self.handle = nullptr; self.quit = true; return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: self.minimized = key == SIZE_MINIMIZED; return 0;
        case WM_DPICHANGED: {
            const auto& r = *reinterpret_cast<RECT*>(data);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_KILLFOCUS: self.clearInput();self.cancelDrag=true; return 0;
        case WM_KEYDOWN:
            if (data & (1LL << 30)) return 0;
            if(key==VK_F7||(self.gallery&&key==VK_ESCAPE))self.galleryKey=true;
            else if (key == VK_ESCAPE) self.quit = true;
            else if (key == VK_F4) self.qualityKey = true;
            else if (key == VK_F11) self.toggleFullscreen();
            else if (key == 'P'&&!self.gallery) { self.paused = !self.paused; self.clearInput(); self.cancelDrag=true; }
            else if (key == 'R'&&!self.gallery) self.restart = true;
            else if (key < self.held.size()) self.held[key] = self.pressed[key] = true;
            return 0;
        case WM_KEYUP:
            if (key < self.held.size()) self.held[key] = false;
            return 0;
        case WM_MOUSELEAVE:
            self.tracking=false;
            if(!self.held[VK_LBUTTON])self.mouse={-1,-1};
            return 0;
        case WM_MOUSEWHEEL:
            if(self.gallery)self.wheel+=float(GET_WHEEL_DELTA_WPARAM(key))/WHEEL_DELTA;
            return 0;
        case WM_RBUTTONDOWN:
            self.orbiting=true;self.previousMouse={float(GET_X_LPARAM(data)),float(GET_Y_LPARAM(data))};SetCapture(hwnd);return 0;
        case WM_RBUTTONUP:
            self.orbiting=false;if(!self.held[VK_LBUTTON]&&GetCapture()==hwnd)ReleaseCapture();return 0;
        case WM_MOUSEMOVE:
            if(self.orbiting){
                Vec2 pos{float(GET_X_LPARAM(data)),float(GET_Y_LPARAM(data))};
                self.look+=(pos-self.previousMouse)*.22f;self.previousMouse=pos;
            }
            [[fallthrough]];
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            self.mouse = {float(GET_X_LPARAM(data)), float(GET_Y_LPARAM(data))};
            if(!self.tracking) {
                TRACKMOUSEEVENT request{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
                self.tracking = TrackMouseEvent(&request)!=FALSE;
            }
            if (msg == WM_LBUTTONDOWN && self.view.contains(self.view.toWorld(self.mouse))) {
                self.pressPoint = self.mouse;
                self.held[VK_LBUTTON] = self.pressed[VK_LBUTTON] = true;
                SetCapture(hwnd);
            } else if (msg == WM_LBUTTONUP) {
                self.held[VK_LBUTTON] = false;
                if (!self.orbiting && GetCapture() == hwnd) ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            self.orbiting=false;
            if(self.held[VK_LBUTTON])self.cancelDrag=true;
            self.held[VK_LBUTTON] = false; return 0;
        }
        return DefWindowProcW(hwnd, msg, key, data);
    }

    void create(HINSTANCE instance, const Project& project, bool smoke) {
        WNDCLASSW cls{};
        cls.hInstance = instance;
        cls.lpfnWndProc = procedure;
        cls.lpszClassName = L"FuyaNativePlayer";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        if (!cls.hIcon) cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        if (!RegisterClassW(&cls)) throw std::runtime_error("Cannot register game window class");
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int screenW = work.right - work.left, screenH = work.bottom - work.top;
        const float scale = smoke ? 1.f : std::min({1.5f, .8f * screenW / project.width,
                                                      .8f * screenH / project.height});
        RECT size{0, 0, LONG(project.width * scale), LONG(project.height * scale)};
        AdjustWindowRectExForDpi(&size, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
        const int width = size.right - size.left, height = size.bottom - size.top;
        if (!CreateWindowExW(0, cls.lpszClassName, wide(project.title).c_str(), WS_OVERLAPPEDWINDOW,
                             work.left + (screenW - width) / 2, work.top + (screenH - height) / 2,
                             width, height, nullptr, nullptr, instance, this)) {
            throw std::runtime_error("Cannot create game window");
        }
        // The native player only consumes key bindings. A composing IME
        // otherwise replaces gameplay keydown events with VK_PROCESSKEY.
        // This is scoped to this HWND; the default thread IME is untouched.
        ImmAssociateContext(handle,nullptr);
    }
};

#include "lookbook.inl"

void pausedCard(Canvas& c, float w, float h) {
    c.rect(0, 0, w, h, {.01f,.03f,.09f,.65f});
    const float size = std::min(w * .05f, h * .07f);
    c.text(L"已暂停", 0, h * .39f, w, size * 1.7f, size, {.93f,.97f,1}, Align::Center, true);
    c.text(L"按 P 继续", 0, h * .54f, w, size, size * .48f, {.41f,.97f,.82f}, Align::Center);
}

// Native end-to-end acceptance route for the bundled two-level sample.
// Exercise key messages and the regular clock; never mutate the game world.
struct FlowCheck {
    int scene{}, frames{}, captures{};
    void before(Window& window,const World& world) {
        if(world.sceneId!=scene) {
            if(world.sceneId!=scene+1 || world.sceneId>4)
                throw std::runtime_error("Unexpected sample scene transition");
            window.clearInput();
            scene=world.sceneId;
            frames=0;
            if(scene==2 || scene==3)
                SendMessageW(window.handle,WM_KEYDOWN,scene==2 ? VK_RIGHT : VK_LEFT,0);
        }
        if(scene==1 && frames==60) {
            SendMessageW(window.handle,WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(window.handle,WM_KEYUP,VK_RETURN,0);
        }
        if(scene==3 && (frames==60 || frames==138)) {
            SendMessageW(window.handle,WM_KEYUP,frames==60 ? VK_LEFT : VK_UP,0);
            SendMessageW(window.handle,WM_KEYDOWN,frames==60 ? VK_UP : VK_RIGHT,0);
        }
        if(++frames>360) throw std::runtime_error("Sample scene stalled");
    }

    bool capture(Canvas& c,const World& world) {
        if(scene!=world.sceneId) return false;
        const int at=scene==2 ? 64 : scene==3 ? 105 : 60;
        if(frames!=at) return false;
        fs::create_directories(".codex/qa");
        c.savePng(L".codex/qa/flow"+std::to_wstring(scene)+L".png");
        if(++captures!=scene) throw std::runtime_error("Skipped a sample scene capture");
        if(scene!=4) return false;
        if(world.totalScore!=6) throw std::runtime_error("Incorrect final sample score");
        return true;
    }
};

// Send mouse messages to the shipped player, without changing entity data.
struct BlastCheck {
    int scene{}, frame{}, since{};
    bool impact{},aim{};
    void before(Window& win,const World& world) {
        if(world.sceneId!=scene) {
            if(scene+1!=world.sceneId || world.sceneId>3)throw std::runtime_error("Wrong demolition scene");
            scene=world.sceneId;frame=since=0;win.clearInput();
        }
        auto at=[&](float x,float y,UINT msg) {
            auto p=win.view.toPixel({x,y});
            SendMessageW(win.handle,msg,0,MAKELPARAM(int(p.x+.5f),int(p.y+.5f)));
        };
        if(scene<=2) {
            const float y=scene==1?403.f:425.f;
            if(frame==23)at(165,372,WM_LBUTTONDOWN);
            if(frame==26)at(73,y,WM_MOUSEMOVE);
            if(frame==47)at(73,y,WM_LBUTTONUP);
        }
        if(++frame>265)throw std::runtime_error("Physics verification timed out");
    }
    bool capture(Canvas& c,const World& world) {
        if(scene!=world.sceneId)return false;
        fs::create_directories(".codex/qa");
        if(scene==1&&frame==42){
            if(!world.aiming||world.launchVelocity.x<800)throw std::runtime_error("No release vector");
            c.savePng(L".codex/qa/aim.png");aim=true;
        }
        if(scene==1 && world.detonations && ++since==11) {
            if(world.detonations<2||world.particles.size()<20)throw std::runtime_error("Missing blast");
            c.savePng(L".codex/qa/blast.png");impact=true;
        }
        if(scene==2&&frame==36)c.savePng(L".codex/qa/second.png");
        if(scene==3&&frame==24) {
            if(world.totalScore!=5||!aim||!impact)throw std::runtime_error("Incomplete demonstration");
            c.savePng(L".codex/qa/complete.png");return true;
        }
        return false;
    }
};

int run(HINSTANCE instance, const Options& options) {
    const bool smoke=options.smoke;
    FlowCheck flow;
    sky_qa::Route route;
    ruins_qa::Route expedition;expedition.story=options.dawn;
    bool bossShot=false;
    survey_qa::Route survey;
    BlastCheck blast;
    Project project;
    std::string error;
    if (!embeddedProject(project, error,true) || project.width <= 0 || project.height <= 0) {
        throw std::runtime_error(error.empty() ? "Missing or invalid embedded game project" : error);
    }

    Game game;
    if (!game.start(project, error)) throw std::runtime_error(error);
    wchar_t filename[32768]{};
    GetModuleFileNameW(nullptr,filename,32768);
    auto path=fs::path(filename);
    game.saveFolder(path.parent_path()/".codex"/"saves"/path.stem());
    Window window;
    window.create(instance, project, smoke);
    if(options.album){
        RECT bounds{0,0,1440,810};
        AdjustWindowRectExForDpi(&bounds,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForWindow(window.handle));
        SetWindowPos(window.handle,nullptr,0,0,bounds.right-bounds.left,bounds.bottom-bounds.top,
            SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
    }
    RECT client{};
    GetClientRect(window.handle, &client);
    Canvas canvas;
    canvas.open(window.handle, client.right, client.bottom);
    std::vector<float> surveyGpu;
    unsigned shadowLevels{},shadowCalls{},giProbes{},fogSamples{},pageBudget{};
    bool watchtower{},boundary{};
    unsigned maxHistory{},maxClusters{},maxTiles{};
    unsigned originShifts{},maxBounces{},maxRays{},maxTriangles{},maxNodes{};
    unsigned changes=0,releases=0,quiet=0,payload=0;
    if(options.mist)canvas.profileGpu(true);
    Stage stage;
    stage.load(project);
    const float w = float(project.width), h = float(project.height);
    window.view = Viewport::fit(client.right, client.bottom, w, h);
    if(options.summit||options.album){
#include "summit_benchmark.inl"
    }
    if(options.benchmark){
#include "quality_benchmark.inl"
    }
    std::unique_ptr<Lookbook> album;
    if(!smoke){
        // Present before waiting for focus. Explorer may launch a second app
        // behind the editor, and a white, never-painted window looks hung.
        if(canvas.begin({.025f,.044f,.064f})){
            canvas.transform(window.view.scale,window.view.dx,window.view.dy);
            canvas.text(wide(project.title),0,h*.42f,w,36,27,{.84f,.91f,.95f,1},Align::Center,true);
            canvas.text(L"正在准备场景",0,h*.52f,w,31,15,{.61f,.8f,.84f,1},Align::Center);
            canvas.end(false);
        }
        ShowWindow(window.handle,SW_SHOWNORMAL);
    }
    bool presented=false;
    int quality=-1,appliedScene=-1;
    float qualityNotice=0;

    using Timer = std::chrono::steady_clock;
    auto last = Timer::now();
    FixedClock clock(120);
    int frame = 0;
    while (!window.quit) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) window.quit = true;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (window.quit) break;
        GetClientRect(window.handle, &client);
        if (window.minimized || client.right <= 0 || client.bottom <= 0) {
            if (smoke) throw std::runtime_error("Empty smoke viewport");
            WaitMessage();
            last = Timer::now();
            continue;
        }
        window.view = Viewport::fit(client.right, client.bottom, w, h);
        canvas.resize(client.right, client.bottom);
        if (window.restart) {
            stage.stop();
            if (!game.start(project, error)) throw std::runtime_error(error);
            window.paused = window.restart = false;
            window.clearInput();
            clock.reset();
            last = Timer::now();
        }
        if(options.mistLoad&&frame==6)SendMessageW(window.handle,WM_KEYDOWN,'C',0);
        if(options.mistLoad&&frame==7)SendMessageW(window.handle,WM_KEYUP,'C',0);
        if(options.resume&&frame==7)SendMessageW(window.handle,WM_KEYDOWN,'C',0);
        if(options.resume&&frame==8)SendMessageW(window.handle,WM_KEYUP,'C',0);
        if(options.sky||options.ruins||options.arena||options.mist){
            Pad p;
            if(options.mist){
                p=survey.next(game.world());window.look.x=p.lookX;
            }else if(options.sky)p=route.next(game.world());
            else if(options.ruins)p=expedition.next(game.world());
            else{p.up=frame>=16;p.attack=frame>=30;}
            auto key=[&](int vk,bool down){
                if(window.held[vk]!=down)SendMessageW(window.handle,down?WM_KEYDOWN:WM_KEYUP,vk,0);
            };
            key(VK_LEFT,p.left);key(VK_RIGHT,p.right);key(VK_UP,p.up);key(VK_DOWN,p.down);key(VK_SPACE,p.action);key('J',p.attack);
            key(VK_SHIFT,p.sprint);key('V',p.walk);key('M',p.atlas);key('E',p.rightCam);key('Q',p.leftCam);
            key('F',p.interact);key('1',p.storm);key('2',p.ward);
        }
        if(options.blank3D&&frame==20)SendMessageW(window.handle,WM_KEYDOWN,VK_UP,0);
        if (options.flow) flow.before(window,game.world());
        if (options.reactor) blast.before(window,game.world());
        const auto now = Timer::now();
        const double seconds = smoke ? 1.0 / 60 : std::chrono::duration<double>(now - last).count();
        last = now;
        const bool background=!smoke&&GetForegroundWindow()!=window.handle;
        if(background&&presented){
            clock.reset();MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
            last=Timer::now();continue;
        }
        if(window.galleryKey){
            window.galleryKey=false;window.clearInput();
            if(album)album.reset();
            else{
                auto next=std::make_unique<Lookbook>();
                if(next->pick(project,game.world().sceneId))album=std::move(next);
            }
            window.gallery=bool(album);clock.reset();last=Timer::now();
        }
        if(album)album->input(window);
        else if (!window.paused&&!background) {
            clock.advance(seconds, [&](float dt) {
                if (game.world().phase != Phase::Playing) return;
                auto input=window.sample();
                if(window.cancelDrag && game.world().aiming) {
                    const auto& state=game.world();
                    if(auto sc=project.scene(state.sceneId)) {
                        auto pt=toScreen(state.anchor,cameraCenter(*sc,project.width,project.height,state.entities),
                            sc->zoom,project.width,project.height);
                        input.click=false;input.mx=pt.x;input.my=pt.y;
                    }
                }
                window.cancelDrag=false;
                game.tick(dt,input);
                if (!game.error().empty()) throw std::runtime_error(game.error());
                if (!smoke) for (const auto& sound : game.world().sounds) stage.play(sound);
            });
        }
        if(!smoke){
            qualityNotice=std::max(0.f,qualityNotice-float(seconds));
            auto& scene=game.world();
            if(window.qualityKey&&scene.space.lighting.enabled){
                quality=quality<0?0:(quality+1)%3;qualityNotice=2.5f;appliedScene=-1;
            }
            window.qualityKey=false;
            if(quality>=0&&scene.space.lighting.enabled&&
               (scene.sceneId!=appliedScene||scene.space.lighting.quality!=quality)){
                auto setting=lightingPreset15(quality);
                if(!quality){setting.trace=false;setting.bounces=1;}
                game.setLighting(setting);appliedScene=scene.sceneId; // runtime quality
            }
        }
        // Keep input and fixed steps at full frequency in the unattended route.
        // Subsample rendering after the intro, retaining the full simulation.
        if(options.mist&&survey.frame>120&&!survey.end&&survey.frame%36!=0&&
           (survey.boss||game.world().journal.windup<=0))continue;
        if(options.ruins&&expedition.frame>35&&expedition.frame%(options.valley?19:8)!=0&&
                (expedition.fight||game.world().expedition.hitMarker<=0))continue;
        if (!canvas.begin({.013f, .019f, .04f})) {
            if (smoke) throw std::runtime_error("Player failed to begin frame");
            continue;
        }
        const auto& view = window.view;
        canvas.transform(view.scale, view.dx, view.dy);
        canvas.clip(0, 0, w, h);
        if(album){
            if(quality>=0)album->view.lighting=game.world().space.lighting;
            album->draw(canvas,project);
        }else stage.draw(canvas, project, &game.world(), game.world().time);
        if(qualityNotice>0){
            float noticeY=album?18.f:h-46;
            canvas.rect(w*.5f-131,noticeY,262,32,{.04f,.08f,.12f,.91f},7);
            canvas.text(quality==0?L"F4   /   流畅 · 关闭光追":quality==1?L"F4   /   标准 · 三次反弹":L"F4   /   精细 · 四次反弹",
                        w*.5f-131,noticeY,262,32,15,{1,.91f,.73f,1},Align::Center,true);
        }
        if (!album&&window.paused && game.world().phase == Phase::Playing) pausedCard(canvas, w, h);
        canvas.unclip();
        bool complete=false;
        if(options.mistLoad){
            if(++frame==24){
                auto& live=game.world();
                if(live.sceneId!=2||live.score!=3||live.journal.gear!=15||live.entities.empty()||
                   live.entities.front().text.find(live.space.terrain.endless?"13 / 13":live.space.terrain.span>900?"11 / 11":"7 / 7")==std::string::npos||!stage.streaming().cells)
                    throw std::runtime_error("Lost exploration after process exit");
                canvas.savePng(L".codex/qa/resume11.png");complete=true;
            }
        }else if(options.mist){
            auto& live=game.world();auto info=stage.streaming();
            originShifts=std::max(originShifts,live.space.shifts);
            if(survey.frame==12)canvas.savePng(L".codex/qa/title11.png");
            if(survey.frame==39)canvas.savePng(L".codex/qa/intro11.png");
            if(survey.frame==79&&live.atlas&&live.expedition.destination){canvas.savePng(L".codex/qa/atlas11.png");survey.mapped=true;}
            if(survey.frame==113)canvas.savePng(L".codex/qa/meadow11.png");
            if(live.expedition.player&&!survey.lake){
                auto pos=live.space.design(live.space.find(live.expedition.player)->pos);
                if(live.space.terrain.endless){
                    if(!watchtower&&pos.z>=-706&&pos.z<-670){
                        canvas.savePng(live.space.virtualGeometry?L".codex/qa/pass20.png":originShifts?L".codex/qa/pass15.png":L".codex/qa/pass14.png");watchtower=true;
                    }
                    if(!boundary&&pos.z>=-512&&pos.z<-485){
                        canvas.savePng(live.space.virtualGeometry?L".codex/qa/edge20.png":originShifts?L".codex/qa/edge15.png":L".codex/qa/edge14.png");boundary=true;
                    }
                }
                if(std::hypot(pos.x-115,pos.z+110)<35){
                    canvas.savePng(L".codex/qa/lake11.png");survey.lake=true;
                }
            }
            if(live.expedition.player&&survey.detour==0&&live.space.terrain.span>900){
                auto pos=live.space.design(live.space.find(live.expedition.player)->pos);
                float d=std::hypot(pos.x+355,pos.z-300);
                if(d>36&&d<50)canvas.savePng(L".codex/qa/cape12.png");
            }
            if(live.journal.windup>0&&!survey.boss){
                canvas.savePng(L".codex/qa/boss11.png");survey.boss=true;
            }
            if(survey.end){
                if(live.totalScore!=3||!survey.boss||!survey.mapped||!survey.lake||
                   info.built<65||info.retired<40||info.cellImports<3||info.cellDrops<2)
                    throw std::runtime_error("Incomplete open-world smoke route");
                std::fprintf(stderr,"Survey passed. %u built, %u retired, %u imports, %u drops.\n",
                             info.built,info.retired,info.cellImports,info.cellDrops);
                canvas.savePng(L".codex/qa/harbor11.png");complete=true;
            }
        }else if(options.resume){
            if(++frame==35){
                auto& wld=game.world();
                if(wld.sceneId!=6||wld.expedition.kills!=1||wld.journal.gear!=15||wld.totalScore!=6)
                    throw std::runtime_error("Saved journey did not survive process exit");
                canvas.savePng(L".codex/qa/resume10.png");complete=true;
            }
        }else if(options.ruins){
            auto& result=game.world();
            if(options.dawn&&expedition.scene==result.sceneId){
                if(result.sceneId==2&&expedition.frame==133)canvas.savePng(L".codex/qa/field10.png");
                if(result.sceneId==3&&expedition.frame==114)canvas.savePng(L".codex/qa/sunset10.png");
                if(result.sceneId==6&&!bossShot&&result.journal.windup>0){
                    canvas.savePng(L".codex/qa/boss10.png");bossShot=true;
                }
            }
            if(expedition.frame==24&&expedition.scene==game.world().sceneId){
                fs::create_directories(".codex/qa");
                canvas.savePng((options.dawn?L".codex/qa/dawn":options.valley?L".codex/qa/vale":L".codex/qa/ruins")+std::to_wstring(expedition.scene)+L".png");
                if(expedition.scene==4){
                    if(game.world().totalScore!=6||expedition.defeated!=(options.dawn?10:options.valley?9:7)||(options.dawn&&!bossShot)||!expedition.fight)
                        throw std::runtime_error("Ruins final score or combat mismatch");
                    complete=true;
                }
            }
            if(!expedition.fight&&game.world().expedition.hitMarker>0){
                canvas.savePng(options.dawn?L".codex/qa/fight10.png":options.valley?L".codex/qa/fight9.png":L".codex/qa/fight8.png");expedition.fight=true;
            }
        }else if(options.arena){
            if(++frame>550)throw std::runtime_error("Adventure from scratch timed out");
            if(game.world().phase!=Phase::Playing){
                if(game.world().phase!=Phase::Won||game.world().score!=1||game.world().expedition.kills!=1)
                    throw std::runtime_error("Unexpected arena result");
                fs::create_directories(".codex/qa");canvas.savePng(L".codex/qa/player.png");complete=true;
            }
        }else if(options.blank3D){
            if(++frame>380)throw std::runtime_error("Blank 3D project did not finish");
            if(game.world().phase!=Phase::Playing){
                if(game.world().phase!=Phase::Won||game.world().score!=3)throw std::runtime_error("Blank 3D score");
                fs::create_directories(".codex/qa");
                canvas.savePng(L".codex/qa/player.png");
                complete=true;
            }
        }else if(options.sky){
            if(route.frame==19&&route.scene==game.world().sceneId){
                fs::create_directories(".codex/qa");
                canvas.savePng(L".codex/qa/sky"+std::to_wstring(route.scene)+L".png");
                if(route.scene==5){
                    if(game.world().totalScore!=9)throw std::runtime_error("Skyway incorrect score");
                    complete=true;
                }
            }
        }else if (options.flow) complete=flow.capture(canvas,game.world());
        else if(options.reactor)complete=blast.capture(canvas,game.world());
        else if (smoke && ++frame == 60) {
            complete=true;
            fs::create_directories(".codex/qa");
            canvas.savePng(L".codex/qa/player.png");
        }
        canvas.end(!smoke);presented=true;
        if(options.mist){
            for(auto& v:canvas.resolvedTimings())if(v.status==GpuStatus::Valid&&v.terrainPages){
                surveyGpu.push_back(v.totalMs);changes+=v.pageUploads;releases+=v.pageReleases;
                quiet+=!v.pageUploads;payload=std::max(payload,v.terrainBytes);
                shadowLevels=std::max(shadowLevels,v.shadowCascades);
                shadowCalls=std::max(shadowCalls,v.shadowDraws);
                giProbes=std::max(giProbes,v.probeCount);
                fogSamples=std::max(fogSamples,v.fogSteps);
                pageBudget=std::max(pageBudget,v.terrainPages);
                maxHistory=std::max(maxHistory,v.historyFrames);
                maxClusters=std::max(maxClusters,v.clusterVisible);
                maxTiles=std::max(maxTiles,v.virtualPages);
                maxBounces=std::max(maxBounces,v.giBounces);maxRays=std::max(maxRays,v.traceRays);
                maxTriangles=std::max(maxTriangles,v.traceTriangles);maxNodes=std::max(maxNodes,v.traceNodes);
            }
            if(complete&&!surveyGpu.empty()){
                if(boundary){
                    std::fprintf(stderr,"Wilds lighting: %u cascades, %u shadow draws, %u GI probes, %u fog steps, %u peak terrain pages.\n",
                                 shadowLevels,shadowCalls,giProbes,fogSamples,pageBudget);
                    if(shadowLevels!=3||!shadowCalls||!giProbes||!fogSamples||!watchtower||pageBudget!=81)
                        throw std::runtime_error("Missing live world or lighting pass");
                }
                if(originShifts){
                    std::fprintf(stderr,"%s: %u origin shifts, %u bounces, %u rays, %u triangles, %u BVH nodes.\n",
                                 project.space.temporal?"Summit":"Frost",originShifts,maxBounces,maxRays,maxTriangles,maxNodes);
                    if(originShifts<8||maxBounces<2||!maxRays||!maxTriangles||!maxNodes)
                        throw std::runtime_error("Missing floating world or ray trace");
                }
                if(project.space.temporal&&project.space.virtualGeometry&&project.space.virtualTextures){
                    std::fprintf(stderr,"Streaming peaks %u history frames, %u visible clusters, %u texture pages.\n",
                                 maxHistory,maxClusters,maxTiles);
                    if(maxHistory<3||!maxClusters||!maxTiles)throw std::runtime_error("Missing Summit render passes");
                }
                std::sort(surveyGpu.begin(),surveyGpu.end());
                auto n=surveyGpu.size();
                std::fprintf(stderr,"Terrain GPU %ld x %ld, %zu samples, P50 %.3f ms P95 %.3f ms, peak %u bytes, %u uploads %u retired, %u stable frames.\n",
                    client.right,client.bottom,n,surveyGpu[n/2],surveyGpu[(n-1)*95/100],payload,changes,releases,quiet);
            }
        }
        if (complete) return 0;
    }
    return smoke ? 3 : 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const Options options;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int result = 1;
    try {
        if (FAILED(com)) throw std::runtime_error("COM initialization failed");
        result = run(instance, options);
    } catch (const std::exception& error) {
        const auto message = wide(error.what());
        if (options.smoke) {
            std::fprintf(stderr, "Fuya player: %s\n", error.what());
            OutputDebugStringW(message.c_str());
        } else {
            MessageBoxW(nullptr, message.c_str(), L"Fuya Engine", MB_OK | MB_ICONERROR);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
