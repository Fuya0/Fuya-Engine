#include "fuya/stage.hpp"
#include "fuya/stream.hpp"

// QA builds add automated routes. A player built outside CMake defaults
// to the shipping path, including only generic smoke and input replay.
#ifndef FUYA_TEST_ROUTES
#define FUYA_TEST_ROUTES 0
#endif
#if FUYA_TEST_ROUTES
#include "../tests/sky_route.hpp"
#include "../tests/ruins_route.hpp"
#include "../tests/frontier_route.hpp"
#endif

#include <windows.h>
#include "fuya/windows_diagnostics.hpp"
#include <imm.h>
#include <windowsx.h>
#if FUYA_TEST_ROUTES
#include <psapi.h>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <cstring>
#include <exception>
#include <mutex>
#include <thread>
#endif
#include <objbase.h>
#include <shellapi.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if FUYA_TEST_ROUTES
#include "runtime_trace.inl"
#endif

#if defined(FUYA_ALLOCATION_AUDIT) && FUYA_TEST_ROUTES
// Only linked into the optional QA executable. No process-wide hooks in the
// editor or shipping player. A block keeps its tag across worker transfers.
#include <cstdlib>
#include <new>
namespace {
struct AuditBlock {
    void* storage;
    std::size_t bytes;
    fuya::MemoryTag owner;
};
void* allocateTracked(std::size_t bytes,std::size_t alignment) {
    alignment=(std::max)(alignment,alignof(AuditBlock));
    auto owner=fuya::MemoryScope::current();
    auto& stats=fuya::MemoryScope::ledger(owner);
    const auto extra=sizeof(AuditBlock)+alignment-1;
    const auto payload=(std::max)(bytes,std::size_t{1});
    if(payload>SIZE_MAX-extra){stats.fail();throw std::bad_alloc();}
    for(;;){
        if(void* raw=std::malloc(payload+extra)){
            auto addr=reinterpret_cast<std::uintptr_t>(raw)+extra;
            auto* out=reinterpret_cast<void*>(addr&~(alignment-1));
            ::new (static_cast<unsigned char*>(out)-sizeof(AuditBlock)) AuditBlock{raw,bytes,owner};
            stats.acquire(bytes);
            return out;
        }
        auto onFailure=std::get_new_handler();
        if(!onFailure){stats.fail();throw std::bad_alloc();}
        onFailure();
    }
}
void freeTracked(void* p) noexcept {
    if(!p)return;
    auto* block=reinterpret_cast<AuditBlock*>(static_cast<unsigned char*>(p)-sizeof(AuditBlock));
    fuya::MemoryScope::ledger(block->owner).release(block->bytes);
    std::free(block->storage);
}
}
void* operator new(std::size_t n){return allocateTracked(n,__STDCPP_DEFAULT_NEW_ALIGNMENT__);}
void* operator new[](std::size_t n){return ::operator new(n);}
void* operator new(std::size_t n,std::align_val_t a){return allocateTracked(n,static_cast<std::size_t>(a));}
void* operator new[](std::size_t n,std::align_val_t a){return ::operator new(n,a);}
void operator delete(void* p) noexcept {freeTracked(p);}
void operator delete[](void* p) noexcept {freeTracked(p);}
void operator delete(void* p,std::size_t) noexcept {freeTracked(p);}
void operator delete[](void* p,std::size_t) noexcept {freeTracked(p);}
void operator delete(void* p,std::align_val_t) noexcept {freeTracked(p);}
void operator delete[](void* p,std::align_val_t) noexcept {freeTracked(p);}
void operator delete(void* p,std::size_t,std::align_val_t) noexcept {freeTracked(p);}
void operator delete[](void* p,std::size_t,std::align_val_t) noexcept {freeTracked(p);}
#endif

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

// One normal scheduling level for interactive 3D playback. Never modify
// process priority, the worker pool, an externally tuned thread, or power
// settings. Restore the original level when paused, unfocused or exiting.
class FramePriority {
    int original_=GetThreadPriority(GetCurrentThread());
    bool raised_{};
    bool available_=original_==THREAD_PRIORITY_NORMAL;
public:
    FramePriority(){
        wchar_t value[2]{};
        if(GetEnvironmentVariableW(L"FUYA_FRAME_PRIORITY",value,2)==1&&value[0]==L'0')
            available_=false;
    }
    void active(bool run){
        if(!available_||raised_==run)return;
        const auto thread=GetCurrentThread();
        if(GetThreadPriority(thread)!=(raised_?THREAD_PRIORITY_ABOVE_NORMAL:original_)){
            available_=false;
            return;
        }
        if(SetThreadPriority(thread,run?THREAD_PRIORITY_ABOVE_NORMAL:original_))raised_=run;
        else if(run)available_=false;
    }
    ~FramePriority(){active(false);}
};

// Short process-local sleeps can split a long idle interval. Never spin,
// change the machine's timer resolution or make resource reuse timer-based.
class InputPacer {
    HANDLE timer_{};
    double previous_{};
public:
    InputPacer(){
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
        timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                      SYNCHRONIZE|TIMER_MODIFY_STATE);
#endif
    }
    InputPacer(const InputPacer&)=delete;
    InputPacer& operator=(const InputPacer&)=delete;
    ~InputPacer(){if(timer_)CloseHandle(timer_);}
    double wait(const FramePacing& last,double renderMs,int pending){
        using Timer=std::chrono::steady_clock;
        const auto part=last.beforeInputMs(previous_,renderMs,pending);
        previous_=0;
        if(!timer_||part==0)return 0;
        LARGE_INTEGER due{};
        due.QuadPart=-static_cast<LONGLONG>(10000*part);
        const auto start=Timer::now();
        if(!SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE))return 0;
        const auto result=MsgWaitForMultipleObjectsEx(1,&timer_,4,QS_INPUT|QS_POSTMESSAGE,MWMO_INPUTAVAILABLE);
        const auto elapsed=std::chrono::duration<double,std::milli>(Timer::now()-start).count();
        if(result==WAIT_OBJECT_0)previous_=std::min(part,elapsed);
        else CancelWaitableTimer(timer_);
        return elapsed;
    }
};

struct Options {
    bool replay{},smoke{},invalid{};
    bool compare{},walk{},adaptiveWalk{},poolWalk{};
#if FUYA_TEST_ROUTES
    unsigned soakSeconds{},runtimeSeconds{};
    bool stress{},benchmark{},summit{},album{},study{},firstWin{},firstLoss{};
    bool flow{},reactor{},sky{},blank3D{},ruins{},arena{},valley{},dawn{},resume{},mist{},mistLoad{};
#else
    bool unsupported{};
#endif
    Options() {
        int count{};
        auto** args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return;
        for (int i=1;i<count;++i) {
            const std::wstring_view arg=args[i];
            if(arg==L"--replay"){replay=true;continue;}
            if(arg==L"--smoke"){smoke=true;continue;}
#if FUYA_TEST_ROUTES
            if(arg==L"--stress-runtime"){
                if(count!=3||i!=1){invalid=true;continue;}
                const std::wstring_view value=args[++i];
                if(value.empty()||value.size()>4||value.find_first_not_of(L"0123456789")!=value.npos)
                    {invalid=true;continue;}
                runtimeSeconds=unsigned(std::stoul(std::wstring(value)));
                if(!runtimeSeconds||runtimeSeconds>7200)invalid=true;
                walk=true;
                continue;
            }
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
            firstWin |= arg==L"--first-win";
            firstLoss |= arg==L"--first-loss";
            study |= arg==L"--study-court";
            compare |= study||arg==L"--smoke-gallery";
            adaptiveWalk |= arg==L"--bench-court-auto";
            poolWalk |= arg==L"--bench-court-pool";
            stress |= arg==L"--stress-court";
            if(arg.starts_with(L"--soak-court=")){
                const auto value=arg.substr(13);
                if(value.empty()||value.size()>4||value.find_first_not_of(L"0123456789")!=value.npos)
                    {invalid=true;continue;}
                soakSeconds=unsigned(std::stoul(std::wstring(value)));
                if(!soakSeconds||soakSeconds>1800)invalid=true;
            }
            walk |= adaptiveWalk||poolWalk||stress||soakSeconds||arg==L"--bench-court";
#else
            unsupported |= arg.starts_with(L"--");
#endif
        }
        LocalFree(args);
        smoke |= replay;
#if FUYA_TEST_ROUTES
        smoke |= firstWin||firstLoss||compare||walk||benchmark||mist||mistLoad||resume||ruins||arena||blank3D||sky||flow||reactor;
#endif
    }
};

// replay.txt rows: zero-based frame, held keys (or -), capture flag, logical x and y.
// Key and pointer state persist. Capture and result records belong to the exact row.
struct InputReplay {
    struct Instruction {
        int frame{};
        Pad pad{};
        bool capture{};
    };
    std::vector<Instruction> rows;
    std::size_t next{};
    std::ofstream result,drive;
    Pad held{};
    bool capture{}, changed{};

    void record(int frame, const World& world, std::string_view error = {}) {
        result << "frame=" << frame << " score=" << world.score
               << " objects=" << (world.space.enabled ? world.space.objects.size() : world.entities.size())
               << " phase=" << (world.phase == Phase::Won ? "Won" : world.phase == Phase::Lost ? "Lost" : "Playing")
               << " error=" << error << '\n';
        for(const auto& car:world.space.objects)if(car.drive.initialized){
            if(!drive.is_open()){
                drive.open(".codex/qa/drive.csv",std::ios::trunc);
                drive<<"frame,id,x,z,gear,low,locked,rpm,peakNm,rutMm,engine,suspension,steering\n";
            }
            float rut=0;
            for(float depth:world.space.terrain.rut)rut=std::max(depth,rut);
            double torque=0;
            for(auto& c:car.behaviors)if(c.kind==ComponentKind::Vehicle)torque=c.value("engineTorque",420);
            const auto& d=car.drive;
            drive<<frame<<','<<car.id<<','<<car.pos.x<<','<<car.pos.z<<','<<d.gear<<','<<d.low<<','
                 <<d.locked<<','<<d.rpm<<','<<torque<<','<<rut*1000<<','<<d.engine<<','<<d.suspension<<','<<d.steering<<'\n';
            drive.flush();
            if(!drive)throw std::runtime_error("Cannot write drive.csv");
        }
        result.flush();
        if (!result) throw std::runtime_error("Cannot write replay-result.txt");
    }

    void open([[maybe_unused]] const Options& options) {
        fs::create_directories(".codex/qa");
        result.open(".codex/qa/replay-result.txt", std::ios::trunc);
        if (!result) throw std::runtime_error("Cannot open replay-result.txt");
        auto fail = [&](const std::string& reason) {
            record(0, World{}, reason);
            throw std::runtime_error(reason);
        };
#if FUYA_TEST_ROUTES
        if (options.benchmark || options.mist || options.mistLoad || options.resume || options.ruins ||
            options.arena || options.blank3D || options.sky || options.flow || options.reactor ||
            options.firstWin || options.firstLoss || options.compare || options.walk)
            fail("Use --replay separately from other test routes");
#endif
        std::ifstream file(".codex/qa/replay.txt", std::ios::binary | std::ios::ate);
        if (!file || file.tellg() > std::streamoff(1024 * 1024)) fail("Missing or oversized replay.txt");
        file.seekg(0);
        int number = 0;
        for (std::string line; std::getline(file, line);) {
            if (++number == 1 && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            std::istringstream fields(line);
            Instruction row;
            std::string keys, extra;
            int snap{};
            Pad& pad = row.pad;
            if (!(fields >> row.frame >> keys >> snap >> pad.mx >> pad.my) || fields >> extra ||
                row.frame < 0 || row.frame >= 5400 || (!rows.empty() && row.frame <= rows.back().frame) ||
                (snap != 0 && snap != 1) || !std::isfinite(pad.mx) || !std::isfinite(pad.my) ||
                (keys != "-" && keys.find_first_not_of("WASDJKQECXFLB") != std::string::npos))
                fail("Invalid replay.txt line " + std::to_string(number));
            row.capture = snap != 0;
            const auto down = [&](char key) { return keys.find(key) != std::string::npos; };
            pad.up = down('W'); pad.left = down('A'); pad.down = down('S'); pad.right = down('D');
            pad.attack = down('J'); pad.dodge = down('K'); pad.leftCam = down('Q'); pad.rightCam = down('E');
            pad.toggleLock=down('L');pad.toggleLow=down('B');
            pad.click = down('C'); pad.action = down('X'); pad.interact = down('F');
            rows.push_back(row);
        }
        if (file.bad() || rows.empty()) fail("Unreadable or empty replay.txt");
    }

    void begin(int frame) {
        changed = next < rows.size() && rows[next].frame == frame;
        capture = changed && rows[next].capture;
        if (changed) held = rows[next++].pad;
    }
    bool done() const { return next == rows.size(); }
};

struct PictureMenu {
    using Values=std::array<int,7>;
    static constexpr Values counts{10,6,4,5,4,3,4};
    static constexpr unsigned edges[]{0,0,672,864,960,1056,1152,1280,1600,1920};
    static constexpr unsigned floors[]{672,864,960,1056,1152,1280};
    static constexpr unsigned shadows[]{0,640,1024,1280,2048};
    Values defaults{0,2,0,0,0,0,0},live{},draft{};
    fs::path path;
    bool enabled{},open{},submitted{},saved{};
    int row{};
    float notice{};

    void init(const fs::path& exe,bool court){
        enabled=true;
        if(court){defaults[0]=1;defaults[2]=1;}
        live=defaults;
        path=exe.parent_path()/".codex"/"graphics"/(exe.stem().wstring()+L".cfg");
        std::ifstream file(path);
        int version{};
        if(!(file>>version)||version!=1)return;
        Values values{};
        for(size_t i=0;i<values.size();++i)
            if(!(file>>values[i])||values[i]<0||values[i]>=counts[i])return;
        if(values[5]==2&&values[4]!=3)return;
        live=values;
    }
    bool save() const {
        std::error_code ec;
        fs::create_directories(path.parent_path(),ec);
        if(ec)return false;
        auto tmp=path;
        tmp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
        std::ofstream file(tmp,std::ios::trunc);
        if(!file)return false;
        file<<1;
        for(auto value:live)file<<' '<<value;
        file<<'\n';
        file.close();
        if(file&&MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
        fs::remove(tmp,ec);
        return false;
    }
    SpatialOptions options() const {
        return {shadows[live[3]],SpatialOptions::AA(live[4]),SpatialOptions::Upscale(live[5]),
            SpatialOptions::AO(live[6]),true};
    }
    void key(WPARAM code){
        if(!open){open=true;draft=live;row=0;return;}
        if(code==VK_ESCAPE||code==VK_F8){open=false;return;}
        if(code==VK_RETURN){
            live=draft;submitted=true;open=false;saved=save();notice=3.f;return;
        }
        if(code==VK_HOME)draft=defaults;
        if(code==VK_UP||code==VK_DOWN)row=(row+(code==VK_UP?6:1))%7;
        if(code==VK_LEFT||code==VK_RIGHT){
            auto n=counts[row];
            draft[row]=(draft[row]+(code==VK_LEFT?n-1:1))%n;
            if(row==5&&draft[5]==2)draft[4]=3;
            if(row==4&&draft[4]!=3&&draft[5]==2)draft[5]=1;
        }
    }
    void draw(Canvas& canvas,float w,float h,bool lighting) const {
        const float s=std::min(w/520.f,h/465.f);
        const float x=(w-470*s)*.5f,y=(h-420*s)*.5f;
        const Color white{.93f,.96f,1},muted{.64f,.72f,.79f},accent{.45f,.94f,.83f};
        auto label=[&](std::wstring_view text,float left,float top,float width,float size,Color color,Align a=Align::Left,bool bold=false){
            canvas.text(text,x+left*s,y+top*s,width*s,32*s,size*s,color,a,bold);
        };
        canvas.rect(0,0,w,h,{.01f,.02f,.03f,.52f});
        canvas.rect(x,y,470*s,420*s,{.045f,.075f,.104f,.985f},14*s);
        label(L"画面设置",26,16,200,22,white,Align::Left,true);
        auto edge=canvas.spatialResolution(),out=canvas.reconstructedResolution();
        std::wstring readout=edge?std::to_wstring(edge)+(out>edge?L" → "+std::to_wstring(out):L"")+L" px":L"3D";
        label(readout,220,16,224,14,accent,Align::Right);
        constexpr const wchar_t* names[]{L"3D 渲染长边",L"自动下限",L"光照",L"阴影贴图",L"抗锯齿",L"时域超分",L"环境光遮蔽"};
        constexpr const wchar_t* items[][4]{
            {L"场景默认",L"流畅",L"标准",L"精细"},{},
            {L"场景默认",L"关闭",L"快速边缘平滑",L"TAA"},
            {L"场景默认",L"关闭",L"开启 · TAA"},
            {L"场景默认",L"关闭",L"中 · 8 采样",L"高 · 16 采样"}};
        for(int i=0;i<7;++i){
            const int value=draft[i];
            const float top=60+38.f*i;
            const bool active=i==row;
            auto color=active?accent:muted;
            if(active)canvas.rect(x+16*s,y+top*s,438*s,32*s,{.085f,.21f,.24f},6*s);
            label(names[i],28,top,185,15,active?white:muted);
            std::wstring valueText;
            if(i==0)valueText=value==0?L"场景默认":value==1?L"自动":std::to_wstring(edges[value])+L" px";
            else if(i==1)valueText=std::to_wstring(floors[value])+L" px";
            else if(i==3)valueText=value?std::to_wstring(shadows[value])+L" px":L"跟随光照";
            else valueText=items[i-2][value];
            label(valueText,232,top,184,15,color,Align::Center,active);
            if(active){
                label(L"‹",215,top,20,20,accent,Align::Center);
                label(L"›",415,top,20,20,accent,Align::Center);
            }
        }
        constexpr const wchar_t* hints[]{L"按窗口可见区域限制渲染尺寸，界面保持原分辨率。",L"仅在渲染长边设为自动时生效。",L"调整间接光、阴影级数与体积雾采样。",L"每级阴影贴图的边长，越大越精细。",L"TAA 使用前几帧的信息平滑边缘。",L"开启时启用 TAA，渲染尺寸不足时重建至窗口大小。",L"提高采样数可以改善物体接触处的阴影。"};
        label((row==2||row==3)&&!lighting?L"当前场景未启用动态光照。":hints[row],26,332,420,13,muted);
        label(L"↑ ↓ 选择    ← → 调整    Enter 保存    Home 默认    Esc 取消",26,373,418,13,white,Align::Center);
    }
};

struct Window {
    PictureMenu menu;
    HWND handle{};
    WINDOWPLACEMENT previous{sizeof(WINDOWPLACEMENT)};
    bool qualityKey{},galleryKey{},gallery{},meter{};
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
        state.toggleLock=down('L');state.toggleLow=down('B');
        state.leftCam=down('Q');state.rightCam=down('E');state.interact=down('F');
        state.atlas=down('M');state.gear=down('I');state.choice=down('G');state.storm=down('1');state.ward=down('2');
        state.save=down(VK_F2);state.load=down(VK_F9);state.resume=down('C');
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
        if(self.menu.open&&msg>=WM_MOUSEFIRST&&msg<=WM_MOUSELAST)return 0;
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
            if(self.menu.open||(key==VK_F8&&self.menu.enabled&&!self.gallery&&!self.galleryKey)){
                self.clearInput();self.cancelDrag=true;
                if(GetCapture()==hwnd)ReleaseCapture();
                self.menu.key(key);
                return 0;
            }
            if(key==VK_F7||(self.gallery&&key==VK_ESCAPE))self.galleryKey=true;
            else if (key == VK_ESCAPE) self.quit = true;
            else if (key == VK_F3) self.meter=!self.meter;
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

#if FUYA_TEST_ROUTES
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
#endif

// The HUD reports unfiltered frame time. Automatic sizing uses only completed
// GPU samples from the active view and never changes a fixed quality preset.
struct FrameBudget {
    std::array<double,60> samples{};
    unsigned index{},count{};
    ResolutionController controller;
    int adaptiveScene{-1};
    double mean{},tail{};
    void add(double dt){
        if(!std::isfinite(dt)||dt<=0||dt>1)return;
        samples[index]=dt*1000;
        count=std::min(unsigned(samples.size()),count+1);
        index=(index+1)%unsigned(samples.size());
        if(count<8||index%4)return;
        auto ordered=samples;
        const auto stats=summarizeFrames(std::span<double>(ordered).first(count));
        mean=stats.mean;
        tail=stats.p95;
    }
    void draw(Canvas& canvas,float w,bool adaptive){
        if(mean<=0)return;
        auto format=[](double d){return std::to_wstring(int(d+.5));};
        std::wstring label=format(1000/mean)+L" FPS    P95 "+format(tail)+L" ms    "+
            (canvas.d3d12()?L"D3D12":L"D3D11");
        auto edge=canvas.spatialResolution();
        if(edge)label+=(adaptive?L"    自动 ":L"    3D ")+std::to_wstring(edge);
        auto output=canvas.reconstructedResolution();
        if(output>edge)label+=L" → "+std::to_wstring(output);
        if(edge){
            label+=L" px";
            if(adaptive&&controller.predictedMs>0)
                label+=L"    GPU 预测 "+format(controller.predictedMs)+L" ms";
            label+=L"    F8 设置";
        }
        const auto span=std::min(w,adaptive?600.f:480.f);
        canvas.rect((w-span)*.5f,16,span,34,{.02f,.035f,.06f,.87f},7);
        canvas.text(label,(w-span)*.5f,16,span,34,15,{.76f,.944f,.90f,1},Align::Center,true);
    }
};

#if FUYA_TEST_ROUTES
// Test instrumentation must not stall Present on writes to a busy disk.
// The consumer never touches the scene, renderer or live sample streams.
class RuntimeLog {
    using Batch=std::array<std::string,5>;
    std::array<std::ofstream,5> files_;
    std::mutex lock_;
    std::condition_variable changed_;
    std::deque<Batch> queue_;
    std::exception_ptr failure_;
    bool closing_{};
    std::thread writer_;
    // A marker designates a completed frame. The writer collects the
    // process heap on its own clock and publishes the actual sample QPC.
    // This API can lock a heap briefly; never walk other threads' heaps or
    // hold the log queue mutex during the call.
public:
    struct HeapSample {
        std::uint64_t frame{},qpc{};
        SIZE_T allocated{},committed{},reserved{},backlog{};
        double micros{};
        DWORD error{ERROR_IO_PENDING};
    };
private:
    HeapSample heap_{};
    std::uint64_t request_{};
    std::chrono::steady_clock::time_point due_{};
    SIZE_T backlog_{};
    static SIZE_T sizeOf(const Batch& batch){
        SIZE_T bytes=0;
        for(const auto& text:batch)bytes+=text.size();
        return bytes;
    }
    static HeapSample sampleHeap(std::uint64_t frame){
        using Summary=BOOL(WINAPI*)(HANDLE,DWORD,HEAP_SUMMARY*);
        static const Summary query=[]{
            const auto address=GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"HeapSummary");
            Summary fn=nullptr;
            static_assert(sizeof(address)==sizeof(fn));
            std::memcpy(&fn,&address,sizeof(fn));
            return fn;
        }();
        HeapSample result;
        result.frame=frame;
        LARGE_INTEGER stamp{};
        QueryPerformanceCounter(&stamp);
        result.qpc=stamp.QuadPart;
        auto begin=std::chrono::steady_clock::now();
        HEAP_SUMMARY summary{};
        summary.cb=sizeof(summary);
        if(!query)result.error=ERROR_PROC_NOT_FOUND;
        else if(!query(GetProcessHeap(),0,&summary)){
            const auto code=GetLastError();
            result.error=code?code:ERROR_NOT_SUPPORTED;
        }else{
            result.error=ERROR_SUCCESS;
            result.allocated=summary.cbAllocated;
            result.committed=summary.cbCommitted;
            result.reserved=summary.cbReserved;
        }
        result.micros=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
        return result;
    }
    void consume() noexcept {
        try{
            for(;;){
                Batch batch;
                {
                    std::unique_lock guard(lock_);
                    changed_.wait(guard,[this]{return closing_||!queue_.empty();});
                    if(queue_.empty())break;
                    batch=std::move(queue_.front());
                    queue_.pop_front();
                }
                auto start=std::chrono::steady_clock::now();
                for(size_t i=0;i<batch.size();++i){
                    files_[i].write(batch[i].data(),std::streamsize(batch[i].size()));
                    files_[i].flush();
                }
                double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                longestMs=std::max(longestMs,ms);
                const auto finished=std::chrono::steady_clock::now();
                std::uint64_t request=0;
                {
                    std::lock_guard guard(lock_);
                    backlog_-=sizeOf(batch);
                    if(!closing_&&queue_.empty()&&finished>=due_){
                        request=request_;
                        request_=0;
                    }
                }
                if(request){
                    const auto heap=sampleHeap(request);
                    std::lock_guard guard(lock_);
                    heap_=heap;
                    // Back off on large heaps; failed or unavailable counters
                    // must not turn into an unbounded retry loop.
                    const auto interval=heap.error?120:heap.micros>2000?60:heap.micros>250?15:5;
                    due_=finished+std::chrono::seconds(interval);
                }
            }
            for(auto& file:files_)file.close();
        }catch(...){
            std::lock_guard guard(lock_);
            failure_=std::current_exception();
        }
    }
    void stop(){
        if(!writer_.joinable())return;
        {
            std::lock_guard guard(lock_);
            closing_=true;
        }
        changed_.notify_one();
        writer_.join();
    }
public:
    HeapSample memory(std::uint64_t request){
        std::lock_guard guard(lock_);
        request_=request;
        auto sample=heap_;
        sample.backlog=backlog_;
        return sample;
    }
    // Read these only after finish() joins the writer.
    double longestMs{};
    size_t highWater{};
    void start(const fs::path& dir){
        constexpr const char* names[]{"frames.csv","gpu.csv","physics.csv","memory.csv","stalls.csv"};
        for(size_t i=0;i<files_.size();++i){
            files_[i].exceptions(std::ios::failbit|std::ios::badbit);
            files_[i].open(dir/names[i],std::ios::binary|std::ios::trunc);
        }
        writer_=std::thread([this]{consume();});
    }
    void push(std::string frames,std::string gpu,std::string steps,std::string memory,std::string stalls){
        {
            std::lock_guard guard(lock_);
            if(failure_)std::rethrow_exception(failure_);
            if(queue_.size()>=32)throw std::runtime_error("Trace writer exceeded its bounded backlog");
            queue_.push_back({std::move(frames),std::move(gpu),std::move(steps),std::move(memory),std::move(stalls)});
            backlog_+=sizeOf(queue_.back());
            highWater=std::max(highWater,queue_.size());
        }
        changed_.notify_one();
    }
    void finish(){
        stop();
        if(failure_)std::rethrow_exception(failure_);
    }
    ~RuntimeLog(){stop();}
};

// The exported scene runs through the regular player loop, including the
// 120 Hz clock, Stage, real swap chain and device timing queries. CSV rows
// own no game, stream or GPU resources. Memory usage stays bounded on soaks.
// Use the closed trace for exact percentiles. Growing an array of every
// duration during a soak would contaminate the private-memory trend.
FrameTimeStats runtimeDurations(std::size_t expected){
    std::ifstream trace(".codex/qa/runtime/frames.csv");
    std::string row;
    if(!std::getline(trace,row)||!row.starts_with("frame,qpc_begin,qpc_end,qpc_freq,thread_id,wall_ms,")||
       !std::getline(trace,row))
        throw std::runtime_error("Missing frame trace header or startup frame");
    std::vector<double> samples;
    samples.reserve(expected);
    while(std::getline(trace,row)){
        std::size_t pos=0;
        for(unsigned k=0;k<5;++k){
            auto end=row.find(',',pos);
            if(end==std::string::npos)throw std::runtime_error("Incomplete runtime frame");
            pos=end+1;
        }
        double ms=0.;
        auto result=std::from_chars(row.data()+pos,row.data()+row.size(),ms);
        if(result.ec!=std::errc{}||result.ptr==row.data()+row.size()||*result.ptr!=',')
            throw std::runtime_error("Invalid runtime duration");
        samples.push_back(ms);
    }
    auto stats=summarizeFrames(samples);
    if(!trace.eof()||!expected||stats.invalid||stats.count!=expected)
        throw std::runtime_error("Frame timing coverage mismatch");
    return stats;
}

struct RuntimeTrace {
    RuntimeStress load;
    RuntimeLog log;
    fuya::diagnostics::EtwCapture etw;
    struct PipelineCounters {
        std::array<std::uint64_t,14> values{};
        std::uint64_t activeOnly{},hud{},segmented{},hotFlushes{};
        static void emit(std::ostream& out,const std::array<std::uint64_t,14>& row){
            for(size_t i=0;i<row.size();++i){
                if(i)out<<',';
                out<<row[i];
            }
        }
        void append(std::ostream& out,const FramePacing& p,bool hot){
            const std::array<std::uint64_t,14> row{
                p.nativeOnly(),p.nativeHudDraws,p.nativeHudItems,p.nativeHudBytes,p.nativeHudLabels,
                p.copyBatches,p.copyRegions,p.copyWaits,p.copyBytes,p.gpuSegments,p.nativeMeshUploads,p.fieldReuse,
                p.nativeTextureUploads,p.mipDraws};
            emit(out,row);
            for(size_t i=0;i<row.size();++i)values[i]+=row[i];
            if(hot){
                activeOnly+=p.nativeOnly();
                hotFlushes+=p.bridgeFlushes;
                hud+=p.nativeHudDraws!=0;
                segmented+=p.gpuSegments>=2;
            }
        }
        void print(std::ostream& out) const {emit(out,values);}
    } pipeline;
    std::ostringstream frames,gpu,memory,stalls;
    // A fence can reference an older submission. Never borrow timings from
    // the same-numbered CPU frame or wait for a not-yet-ready query.
    std::array<GpuTiming,16> recentGpu{};
#ifdef FUYA_ALLOCATION_AUDIT
    static constexpr bool auditing=true;
#else
    static constexpr bool auditing=false;
#endif
    std::ofstream summary;
    const unsigned requested;
    using Stamp=std::int64_t;
    static Stamp now(){
        LARGE_INTEGER value{};
        QueryPerformanceCounter(&value);
        return value.QuadPart;
    }
    static ULONG64 cycles(){
        ULONG64 value{};
        if(!QueryThreadCycleTime(GetCurrentThread(),&value))
            throw std::runtime_error("Cannot query main thread cycles");
        return value;
    }
    static Stamp frequency(){
        LARGE_INTEGER value{};
        if(!QueryPerformanceFrequency(&value)||value.QuadPart<=0)
            throw std::runtime_error("No performance clock");
        return value.QuadPart;
    }
    const Stamp freq=frequency();
    const DWORD thread=GetCurrentThreadId();
    Stamp origin{},firstPresent{},simulationAt{},previous{},input{},assets{},update{},draw{},record{},present{},nextLoad{},queued{},nextStats{};
    ULONG64 cycleBegin{},cycleUpdate{},cycleDraw{},cyclePresent{};
    std::uint64_t count{},valid{},wins{},reloads{},requests{},loaded{},totalTicks{},totalSteps{},calls{},rpSteps{};
    std::uint64_t nativeFrames{},temporaryTextures{},fieldCopies{},fieldReuses{},bridgeLists{},deferred{},overruns{};
    std::uint64_t nativeOutput{},nativeTiming{},bridged{},flushes{},over50{},over100{},runtimeDelays{};
    unsigned adapterIndex{~0u},renderEdge{},resolveEdge{},lowEdge{};
    bool adaptive{};
    std::uint64_t sharedFrames{},directFields{},directFieldBytes{};
    std::unique_ptr<Stage> incoming;
    bool swapped{},started{};
    double elapsed{},dropped{},lastDropped{},waitBefore{},loadMs{};
    double startupWaitMs{},firstTenMs{},queueSubmitMs{},paceMs{};
    std::uint64_t debtFrames{},sceneSubmits{};
    unsigned prepared{};
    SIZE_T privateBytes{},workingBytes{};
    DWORD handles{};
    double ms(Stamp interval)const{return 1000.*double(interval)/double(freq);}
    explicit RuntimeTrace(unsigned seconds):requested(seconds){
        wchar_t mode[2]{};
        adaptive=GetEnvironmentVariableW(L"FUYA_ADAPTIVE",mode,2)==1&&mode[0]==L'1';
        const fs::path dir=".codex/qa/runtime";
        fs::create_directories(dir);
        auto format=[](std::ostream& f){
            f.exceptions(std::ios::failbit|std::ios::badbit);
            f.setf(std::ios::fixed,std::ios::floatfield);
            f.precision(6);
        };
        format(summary);format(frames);format(gpu);format(memory);format(stalls);
        stalls<<"frame,wall_ms,update_ms,physics_ms,begin_ms,record_ms,present_ms,fence_ms,deferrals,source_frame,"
                "source_valid,source_ms,solid_ms,foliage_ms,post_ms,queued,helpers,assist_yields,thread_cycles,reload\n";
        memory<<"frame,active_s,tag,live_bytes,peak_bytes,growth_bytes,allocations,frees,failures,cpp_audit,private_bytes,handles,"
                "mapped_bytes,owned_payload_bytes,decoded_bytes,stream_pending,trace_backlog_bytes,"
                "heap_frame,heap_qpc,heap_allocated,heap_committed,heap_reserved,heap_elapsed_us,heap_error\n";
        summary.open(dir/"summary.csv",std::ios::trunc);
        log.start(dir);
        etw.start(dir);
        frames<<"frame,qpc_begin,qpc_end,qpc_freq,thread_id,wall_ms,elapsed_s,"
                "qpc_input,qpc_assets,qpc_update,qpc_draw,qpc_record,qpc_present,"
                "cycle_begin,cycle_update,cycle_draw,cycle_present,cycle_end,"
                "logging_ms,input_ms,asset_ms,update_ms,begin_ms,record_ms,present_ms,"
                "physics_ms,rp_ms,adventure_ms,script_ms,ticks,physics_steps,rp_steps,bodies,contacts,"
                "barriers,reclaimed,lua_calls,lua_updates,script_count,lua_bytes,dropped_ms,"
                "draws,triangles,render_edge,resolve_edge,backend,software,gpu_status,"
                "fence_ms,acquire_ms,allocator_ms,queue_depth,native_draws,command_lists,"
                "request,reload,load_ms,async_assets,async_jobs,pending_bytes,decoded_bytes,resident_bytes,"
                "asset_wait_ms,texture_uploads,model_uploads,texture_bytes,mesh_bytes,target_bytes,"
                "memory_sample,private_bytes,working_bytes,handles,win,tour,scene,score,"
                "cold,active_s,texture_hits,model_hits,pipeline_init_ms,shader_hits,shader_misses,pso_hits,pso_misses,thread_priority,temporary_textures,field_copies,"
                "fence_target,fence_before,fence_after,fence_source,fence_deferrals,fence_progress,fence_reason,fence_max_gap_ms,fence_overshoots,bridge_lists,prepass_draws,prepass_triangles,"
                "native_output,native_timing,bridge_targets,bridge_flushes,adapter_index,task_active,task_pending,"
                "helpers,assists,assist_denied,assist_yields,local_slices,"
                "native_only,native_hud_draws,native_hud_items,native_hud_bytes,native_hud_labels,copy_batches,copy_regions,copy_waits,copy_bytes,gpu_segments,native_mesh_uploads,field_reuse,native_texture_uploads,mip_draws,wait_start_qpc,wait_end_qpc,direct_fields,direct_field_bytes,gpu_shared,other_gpu_pct,adaptive,scale_changes,scale_undo,queue_limit,startup_wait_ms,queue_submit_ms,scene_submits,bridge_scopes,pending_tick,pace_ms\n";
        gpu<<"frame,observed_frame,status,gpu_ms,spatial_ms,prepare_ms,shadow_ms,opaque_ms,post_ms,"
             "gpu_busy_pct,gpu_clock_mhz,gpu_temp_c,local_used_mib,local_budget_mib,solid_ms,visibility_ms,foliage_ms,overlay_ms,gpu_process_pct,gpu_age_ms,health_sample,gpu_start_qpc,gpu_end_qpc,calibration_qpc,ui_ms,health_start_qpc,health_end_qpc,app_node,node_busy_pct,node_process_pct,node_switches,app_switches\n";
    }
    void start(){
        previous=origin=now();
    }
    double simulationDelta(){
        // Start play at the first real image. CPU/GPU startup is retained
        // as a separate full frame, never charged as missed simulation.
        if(!firstPresent)return 0.;
        const auto sample=now();
        const double delta=ms(sample-simulationAt)*.001;
        simulationAt=sample;
        return delta;
    }
    void begin(){
        input=now();
        cycleBegin=cycles();
        load.beginRuntimeSample();
    }
    void service(Stage& stage,const Project& p,int scene){
        MemoryScope streaming(MemoryTag::Streaming);
        assets=now();
        swapped=started=false;
        loadMs=0;
        prepared=0;
        if(firstPresent&&!incoming&&assets>=nextLoad){
            // A separate stream owns the pending decodes. Keep displaying
            // the old stage until its replacement is ready to be consumed.
            queued=assets;
            incoming=std::make_unique<Stage>();
            incoming->load(p);
            if(!incoming->beginLoad(p,scene))
                throw std::runtime_error("Runtime stream refused background work");
            ++requests;started=true;
            nextLoad=queued+10*freq;
        }
        if(incoming){
            const auto state=incoming->streaming();
            if(!state.pending){
                if(state.prefetchFailures||!state.asyncTasks||!state.asyncAssets||
                   !state.readyBytes||!state.readyDecodedBytes||state.next!=scene)
                    throw std::runtime_error("Incomplete runtime import");
                if(stage.tryAdopt(*incoming)){
                    prepared=state.asyncAssets;
                    loadMs=ms(now()-queued);
                    incoming.reset();
                    swapped=true;
                    ++reloads;loaded+=prepared;
                }else if(assets-queued>30*freq)throw std::runtime_error("Asset retirement timeout");
            }else if(assets-queued>30*freq)throw std::runtime_error("Runtime import stalled");
        }
        waitBefore=stage.streaming().waitMs;
        cycleUpdate=cycles();update=now();
    }
    void render(){cycleDraw=cycles();draw=now();}
    void submit(){cyclePresent=cycles();present=now();}
    bool finishFrame(const Canvas& canvas,const Stage& stage,const Game& game,const FixedClock& clock,const ResolutionController& policy){
        const Stamp end=now();
        MemoryScope telemetry(MemoryTag::Telemetry);
        const auto cycleEnd=cycles();
        const auto t=canvas.gpuTiming();
        const auto pacing=canvas.framePacing();
        const auto tasks=taskPool().stats();
        if(!count){
            adapterIndex=pacing.adapterIndex;
            lowEdge=renderEdge=canvas.spatialResolution();
            resolveEdge=t.reconstructedEdge;
        }else{
            const auto edge=canvas.spatialResolution();
            lowEdge=std::min(lowEdge,edge);
            const bool validSize=adaptive?(edge>=800&&edge<=864&&edge%32==0):edge==renderEdge;
            if(adapterIndex!=pacing.adapterIndex||!validSize||resolveEdge!=t.reconstructedEdge)
                throw std::runtime_error("Runtime adapter or render dimensions changed");
            const auto duration=ms(end-previous);
            over50+=duration>50.;
            over100+=duration>100.;
            runtimeDelays+=pacing.fenceMs>=50.;
        }
        sharedFrames+=pacing.sharedGpu;
        queueSubmitMs+=pacing.queueSubmitMs;
        sceneSubmits+=pacing.sceneSubmits;
        if(clock.pending())++debtFrames;
        directFields+=pacing.directFields;
        directFieldBytes+=pacing.directFieldBytes;
        nativeOutput+=pacing.nativePresent!=0;
        nativeTiming+=pacing.nativeTiming!=0;
        bridged+=pacing.bridgeTargets;
        flushes+=pacing.bridgeFlushes;
        nativeFrames+=pacing.nativeDraws!=0;
        temporaryTextures+=pacing.temporaryTextures;
        fieldCopies+=pacing.fieldCopies;
        fieldReuses+=pacing.fieldReuse;
        bridgeLists+=pacing.bridgeLists;
        deferred+=pacing.fenceDeferrals;
        overruns+=pacing.fenceOvershoots;
        if(pacing.fenceAfter<pacing.fenceTarget)
            throw std::runtime_error("Frame reused an incomplete fence");
        const auto stream=stage.streaming();
        const auto& world=game.world();
        if(t.frame!=count+1||!t.passes||!t.draws||!t.triangles||!canvas.spatialResolution())
            throw std::runtime_error("Missing 3D submission or lost graphics device");
        if(stream.scene!=world.sceneId||!stream.residentBytes||!stream.decodedBytes||
           stream.peakDecodedBytes>stream.budget.decodedBytes||stream.bindFailures||stream.prefetchFailures)
            throw std::runtime_error("Incomplete streaming view");
        const bool win=world.phase==Phase::Won;
        if((win&&world.score!=3)||world.phase==Phase::Lost||world.time>30.f)
            throw std::runtime_error("Runtime court route diverged");
        ++count;
        if(count<=10)firstTenMs=ms(end-origin);
        if(win)++wins;
        load.endRuntimeSample(t.frame);
        const auto& s=load.runtimeSample();
        totalTicks+=s.ticks;totalSteps+=s.physicsSteps;calls+=s.luaCalls;rpSteps+=s.rpSteps;
        if(s.ticks>4||s.luaUpdates!=s.luaCalls)
            throw std::runtime_error("Runtime step or script count mismatch");
        const auto skip=(clock.dropped()-lastDropped)*1000.;
        lastDropped=clock.dropped();
        dropped+=skip;
        if(count==1){
            firstPresent=simulationAt=end;
            nextLoad=firstPresent+2*freq;
        }
        elapsed=ms(end-firstPresent)*.001;
        const bool sample=end>=nextStats;
        if(sample){
            PROCESS_MEMORY_COUNTERS_EX mem{};
            if(!K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem))||
               !GetProcessHandleCount(GetCurrentProcess(),&handles))
                throw std::runtime_error("Cannot sample runtime memory");
            privateBytes=mem.PrivateUsage;
            workingBytes=mem.WorkingSetSize;
            nextStats=end+freq;
            const bool unstable=incoming||stream.pending||!firstPresent||elapsed<1.||
                                (queued&&end-queued<freq);
            const auto heap=log.memory(unstable?0:count);
            if(stream.mappedBytes>stream.residentBytes)throw std::runtime_error("Invalid mapped stream accounting");
            constexpr const char* tags[]{"general","scene","game","physics","lua","stream","graphics","telemetry"};
            static_assert(std::size(tags)==memoryByTag.size());
            for(std::size_t i=0;i<std::size(tags);++i){
                if constexpr(!auditing){if(i!=static_cast<unsigned>(MemoryTag::Script))continue;}
                auto totals=memoryByTag[i].snapshot();
                memory<<count<<','<<elapsed<<','<<tags[i]<<','<<totals.live<<','<<totals.peak<<','
                      <<totals.traffic<<','<<totals.allocations<<','<<totals.frees<<','<<totals.failures<<','<<auditing<<','<<privateBytes<<','<<handles<<','
                      <<stream.mappedBytes<<','<<stream.residentBytes-stream.mappedBytes<<','<<stream.decodedBytes<<','
                      <<unstable<<','<<heap.backlog<<','<<heap.frame<<','<<heap.qpc<<','<<heap.allocated<<','
                      <<heap.committed<<','<<heap.reserved<<','<<heap.micros<<','<<heap.error<<'\n';
            }
        }
        // Query completion is asynchronous. Use the GPU's submission ID,
        // never the current frame or a zero substituted for a missing value.
        for(const auto& v:canvas.resolvedTimings()){
            if(v.status==GpuStatus::Valid&&v.passes&&v.totalMs>0){
                ++valid;
                recentGpu[v.frame%recentGpu.size()]=v;
            }
            gpu<<v.frame<<','<<t.frame<<','<<int(v.status)<<','<<v.totalMs<<','<<v.spatialMs<<','
               <<v.prepareMs<<','<<v.shadowMs<<','<<v.opaqueMs<<','<<v.postMs<<','
               <<v.health.busyPct<<','<<v.health.clockMHz<<','<<v.health.temperatureC<<','
               <<v.health.localUsedMiB<<','<<v.health.localBudgetMiB<<','
               <<v.solidMs<<','<<v.occlusionMs<<','<<v.foliageMs<<','<<v.overlayMs<<','
               <<v.health.processBusyPct<<','<<v.health.ageMs<<','<<v.health.sample<<','
               <<v.gpuStartQpc<<','<<v.gpuEndQpc<<','<<v.calibratedQpc<<','<<v.uiMs<<','
               <<v.health.windowStart<<','<<v.health.windowEnd<<','<<v.health.appNode<<','
               <<v.health.nodeBusyPct<<','<<v.health.nodeProcessPct<<','
               <<v.health.nodeSwitches<<','<<v.health.appSwitches<<'\n';
        }
        if(count>1&&ms(end-previous)>50.){
            const auto source=pacing.fenceReason?pacing.fenceFrame:0;
            const auto& prior=recentGpu[source%recentGpu.size()];
            const bool matched=source&&prior.frame==source&&source<t.frame;
            stalls<<t.frame<<','<<ms(end-previous)<<','<<ms(draw-update)<<','<<s.componentMs<<','
                  <<ms(record-draw)<<','<<ms(present-record)<<','<<ms(end-present)<<','<<pacing.fenceMs<<','
                  <<pacing.fenceDeferrals<<','<<source<<','<<matched<<',';
            if(matched)stalls<<prior.totalMs<<','<<prior.solidMs<<','<<prior.foliageMs<<','<<prior.postMs;
            else stalls<<",,,";
            stalls<<','<<tasks.queued<<','<<tasks.helpers<<','<<tasks.assistYields<<','
                  <<cycleEnd-cycleBegin<<','<<swapped<<'\n';
        }
        etw.frame(t.frame,previous,update,draw,record,present,end,pacing.fenceFrame,pacing.fenceMs,cycleEnd-cycleBegin);
        const auto pending=incoming?incoming->streaming().pendingBytes:0;
        // Frame boundaries include instrumentation. On the cold frame,
        // startup_wait_ms is a subset of present_ms, not additive.
        // Each column from logging_ms to present_ms is disjoint. The
        // physics/script details are nested in update_ms; fence_ms is
        // nested in GPU submission and is not additive either.
        frames<<t.frame<<','<<previous<<','<<end<<','<<freq<<','<<thread<<','<<ms(end-previous)<<','<<ms(end-origin)*.001<<','
              <<input<<','<<assets<<','<<update<<','<<draw<<','<<record<<','<<present<<','
              <<cycleBegin<<','<<cycleUpdate<<','<<cycleDraw<<','<<cyclePresent<<','<<cycleEnd<<','
              <<ms(input-previous)<<','<<ms(assets-input)<<','<<ms(update-assets)<<','<<ms(draw-update)<<','
              <<ms(record-draw)<<','<<ms(present-record)<<','<<ms(end-present)<<','
              <<s.componentMs<<','<<s.rpMs<<','<<s.physicsMs<<','<<s.scriptMs<<','<<s.ticks<<','
              <<s.physicsSteps<<','<<s.rpSteps<<','<<s.bodies<<','<<s.contacts<<','<<s.barriers<<','
              <<s.reclaimed<<','<<s.luaCalls<<','<<s.luaUpdates<<','<<s.scriptCount<<','<<s.luaBytes<<','<<skip<<','
              <<t.draws<<','<<t.triangles<<','<<canvas.spatialResolution()<<','<<t.reconstructedEdge<<','
              <<(canvas.d3d12()?12:11)<<','<<canvas.software()<<','<<int(t.status)<<','
              <<pacing.fenceMs<<','<<pacing.acquireMs<<','<<pacing.allocatorMs<<','<<pacing.depth<<','
              <<pacing.nativeDraws<<','<<t.work.commandLists<<','<<started<<','<<swapped<<','<<loadMs<<','
              <<prepared<<','<<(swapped?stream.asyncTasks:0)<<','<<pending<<','<<stream.decodedBytes<<','
              <<stream.residentBytes<<','<<stream.waitMs-waitBefore<<','<<t.cache.textureUploads<<','
              <<t.cache.modelUploads<<','<<t.cache.textureGpuBytes<<','<<t.cache.meshGpuBytes<<','
              <<t.viewTargetBytes<<','<<sample<<','<<privateBytes<<','<<workingBytes<<','<<handles<<','
              <<win<<','<<wins+!win<<','<<world.sceneId<<','<<world.score<<','
              <<(count==1)<<','<<elapsed<<','<<t.cache.textureHits<<','<<t.cache.modelHits<<','
              <<pacing.pipelineInitMs<<','<<pacing.shaderHits<<','<<pacing.shaderMisses<<','
              <<pacing.psoHits<<','<<pacing.psoMisses<<','<<GetThreadPriority(GetCurrentThread())<<','
              <<pacing.temporaryTextures<<','<<pacing.fieldCopies<<','
              <<pacing.fenceTarget<<','<<pacing.fenceBefore<<','<<pacing.fenceAfter<<','<<pacing.fenceFrame<<','
              <<pacing.fenceDeferrals<<','<<pacing.fenceProgress<<','<<pacing.fenceReason<<','
              <<pacing.fenceMaxGapMs<<','<<pacing.fenceOvershoots<<','<<pacing.bridgeLists<<','
              <<pacing.prepassDraws<<','<<pacing.prepassTriangles<<','
              <<pacing.nativePresent<<','<<pacing.nativeTiming<<','<<pacing.bridgeTargets<<','<<pacing.bridgeFlushes<<','
              <<adapterIndex<<','<<tasks.running<<','<<tasks.queued<<','<<tasks.helpers<<','<<tasks.assists<<','
              <<tasks.assistDenied<<','<<tasks.assistYields<<','<<tasks.assistedLocally<<',';
        pipeline.append(frames,pacing,count>1);
        frames<<','<<pacing.waitStartQpc<<','<<pacing.waitEndQpc<<','
              <<pacing.directFields<<','<<pacing.directFieldBytes<<','<<unsigned(pacing.sharedGpu)<<','
              <<pacing.externalGpuPct<<','<<unsigned(adaptive)<<','<<policy.changes<<','<<policy.ineffective
              <<','<<pacing.limit<<','<<(count==1?startupWaitMs:0.)<<','<<pacing.queueSubmitMs
              <<','<<pacing.sceneSubmits<<','<<pacing.bridgeScopes<<','<<clock.pending()<<','<<paceMs<<'\n';
        if(sample||count%128==0||elapsed>=requested)
            log.push(std::move(frames).str(),std::move(gpu).str(),load.takeRuntimeRows(),std::move(memory).str(),std::move(stalls).str());
        previous=end;
        if(elapsed<requested)return false;
        load.finishRuntimeSamples();
        log.finish();
        const auto distribution=runtimeDurations(count-1);
        if(!totalTicks||!calls||!rpSteps||(requested>=10&&!reloads)||(requested>=60&&!wins))
            throw std::runtime_error("Runtime coverage incomplete");
        summary<<"seconds,frames,ticks,physics_steps,rp_steps,lua_calls,wins,requests,reloads,async_assets,"
                 "gpu_valid,dropped_ms,qpc_freq,thread_id,backend,software,active_frames,startup_ms,total_seconds,native_frames,temporary_textures,field_copies,writer_peak,writer_max_ms,cpp_audit,fence_deferrals,fence_overshoots,bridge_lists,mean_fps,p99_ms,low_fps,over_60,bursts_60,longest_60,peak_ms,"
                 "render_edge,resolve_edge,adapter_index,gpu_vendor,gpu_device,uma,dedicated_mib,native_output,native_timing,"
                 "bridge_targets,bridge_flushes,over50,over100,fences50,workers,helper_limit,peak_helpers,assists,assist_denied,assist_yields,local_slices,"
                 "native_only,native_hud_draws,native_hud_items,native_hud_bytes,native_hud_labels,copy_batches,copy_regions,copy_waits,copy_bytes,gpu_segments,native_mesh_uploads,field_reuse,native_texture_uploads,mip_draws,active_native_only,hud_frames,segmented_frames,active_bridge_flushes,direct_fields,direct_field_bytes,shared_frames,adaptive,low_edge,scale_changes,scale_undo,startup_wait_ms,first_ten_ms,first_ten_frames,queue_submit_ms,scene_submits,pending_frames,pending_tick\n"
               <<elapsed<<','<<count<<','<<totalTicks<<','<<totalSteps<<','<<rpSteps<<','<<calls<<','
               <<wins<<','<<requests<<','<<reloads<<','<<loaded<<','<<valid<<','<<dropped<<','
               <<freq<<','<<thread<<','<<(canvas.d3d12()?12:11)<<','<<canvas.software()<<','
               <<count-1<<','<<ms(firstPresent-origin)<<','<<ms(end-origin)*.001<<','
               <<nativeFrames<<','<<temporaryTextures<<','<<fieldCopies<<','<<log.highWater<<','<<log.longestMs<<','<<auditing<<','<<deferred<<','<<overruns<<','<<bridgeLists<<','
               <<1000./distribution.mean<<','<<distribution.p99<<','<<distribution.lowFps<<','
               <<distribution.overBudget<<','<<distribution.bursts<<','<<distribution.longest<<','<<distribution.peak<<','
               <<renderEdge<<','<<resolveEdge<<','<<adapterIndex<<','<<pacing.adapterVendor<<','<<pacing.adapterDevice<<','
               <<pacing.uma<<','<<pacing.dedicatedMiB<<','<<nativeOutput<<','<<nativeTiming<<','<<bridged<<','<<flushes<<','
               <<over50<<','<<over100<<','<<runtimeDelays<<','<<tasks.workers<<','<<tasks.helperLimit<<','<<tasks.peakHelpers<<','
               <<tasks.assists<<','<<tasks.assistDenied<<','<<tasks.assistYields<<','<<tasks.assistedLocally<<',';
        pipeline.print(summary);
        summary<<','<<pipeline.activeOnly<<','<<pipeline.hud<<','<<pipeline.segmented<<','<<pipeline.hotFlushes<<','
               <<directFields<<','<<directFieldBytes<<','<<sharedFrames<<','<<unsigned(adaptive)<<','
               <<lowEdge<<','<<policy.changes<<','<<policy.ineffective<<','
               <<startupWaitMs<<','<<firstTenMs<<','<<(std::min)(count,std::uint64_t{10})<<','
               <<queueSubmitMs<<','<<sceneSubmits<<','<<debtFrames<<','<<clock.pending()<<'\n';
        summary.close();
        // The contact field can come from a completed, byte-identical cached image.
        // Repeated short checkouts accumulate return-fence work in 11on12.
        // Respect the explicit nonresident mode used for A/B profiling.
        wchar_t mode[2]{};
        const bool transient=GetEnvironmentVariableW(L"FUYA_RESIDENT",mode,2)==1&&mode[0]==L'0';
        if(canvas.d3d12()&&bridgeLists)
            throw std::runtime_error("Unbounded compatibility command list churn");
        if(nativeFrames&&(fieldCopies+fieldReuses<nativeFrames||(!transient&&temporaryTextures)))
            throw std::runtime_error("Court native field upload or residency regression");
        return true;
    }
};
#endif

int run(HINSTANCE instance, const Options& options) {
    const bool smoke=options.smoke;
    InputReplay replay;
    if (options.replay) replay.open(options);
#if FUYA_TEST_ROUTES
    FlowCheck flow;
    sky_qa::Route route;
    ruins_qa::Route expedition;expedition.story=options.dawn;
    bool bossShot=false;
    survey_qa::Route survey;
    BlastCheck blast;
#endif
    MemoryScope sceneScope(MemoryTag::Scene);
    Project project;
    std::string error;
    if (!embeddedProject(project, error,true) || project.width <= 0 || project.height <= 0) {
        throw std::runtime_error(error.empty() ? "Missing or invalid embedded game project" : error);
    }

#if FUYA_TEST_ROUTES
    std::unique_ptr<RuntimeTrace> trace;
    if(options.runtimeSeconds){
        fs::create_directories(".codex/qa/runtime");
        prepareRuntimeStress(project);
        trace=std::make_unique<RuntimeTrace>(options.runtimeSeconds);
    }
#endif
    Game game;
    if (!game.start(project, error)) {
        if (options.replay) replay.record(0, World{}, error);
        throw std::runtime_error(error);
    }
    wchar_t filename[32768]{};
    GetModuleFileNameW(nullptr,filename,32768);
    auto path=fs::path(filename);
    if (!options.replay) game.saveFolder(path.parent_path()/".codex"/"saves"/path.stem());
    Window window;
    window.create(instance, project, smoke);
#if FUYA_TEST_ROUTES
    if(options.album){
        RECT bounds{0,0,1440,810};
        AdjustWindowRectExForDpi(&bounds,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForWindow(window.handle));
        SetWindowPos(window.handle,nullptr,0,0,bounds.right-bounds.left,bounds.bottom-bounds.top,
            SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
    }
#endif
    RECT client{};
    GetClientRect(window.handle, &client);
    Stage stage;
    stage.load(project);
    // Work on immutable CPU assets while the graphics device opens. The
    // first view joins only the unfinished imports for this scene.
    stage.beginLoad(project,game.world().sceneId);
    Canvas canvas;
    canvas.open(window.handle, client.right, client.bottom);
#if FUYA_TEST_ROUTES
    std::vector<float> surveyGpu;
    unsigned shadowLevels{},shadowCalls{},giProbes{},fogSamples{},pageBudget{};
    bool watchtower{},boundary{};
    unsigned maxHistory{},maxClusters{},maxTiles{};
    unsigned originShifts{},maxBounces{},maxRays{},maxTriangles{},maxNodes{};
    unsigned changes=0,releases=0,quiet=0,payload=0;
    if(options.mist||options.compare||options.walk)canvas.profileGpu(true);
#endif
    const float w = float(project.width), h = float(project.height);
    window.view = Viewport::fit(client.right, client.bottom, w, h);
#if FUYA_TEST_ROUTES
    if(options.summit||options.album){
#include "summit_benchmark.inl"
    }
    if(options.benchmark){
#include "quality_benchmark.inl"
    }
#endif
    std::unique_ptr<Lookbook> album;
#if FUYA_TEST_ROUTES
    std::array<std::vector<float>,5> comparison;
    if(options.compare)fs::create_directories(".codex/qa");
#endif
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
    const bool paired=project.scenes.size()==1&&Lookbook{}.matchingPair(project,project.scenes.front());
    bool automatic=paired&&!smoke&&project.space.lighting.enabled;
    FrameBudget budget;
    bool boundedTest=false;
#if FUYA_TEST_ROUTES
    boundedTest=trace&&trace->adaptive;
    if(boundedTest)budget.controller.range(800,864);
#endif
    auto& menu=window.menu;
    auto configure=[&]{
        automatic=menu.live[0]==1;
        quality=menu.live[2]-1;
        budget=FrameBudget{};
        budget.controller.reset(PictureMenu::floors[menu.live[1]]);
        budget.controller.maximum=std::max(1152u,budget.controller.minimum);
        appliedScene=-1;
    };
    if(!smoke&&(project.space.enabled||std::any_of(project.scenes.begin(),project.scenes.end(),
        [](const auto& sc){return sc.space.enabled;}))){
        menu.init(path,automatic);
        configure();
    }
#if FUYA_TEST_ROUTES
    // QA-only optional floor. The shipping preset and fixed A/B route are unchanged.
    if(options.adaptiveWalk){
        wchar_t floorValue[16]{};
        if(GetEnvironmentVariableW(L"FUYA_AUTO_MIN",floorValue,DWORD(std::size(floorValue)))==3&&
           std::wstring_view(floorValue)==L"864")budget.controller.reset(864);
    }
    unsigned studyEdge=0;
    if(options.study){
        wchar_t value[12]{};
        const auto size=GetEnvironmentVariableW(L"FUYA_STUDY_EDGE",value,DWORD(std::size(value)));
        if(size){
            if(size>=std::size(value))throw std::runtime_error("Invalid study resolution");
            const std::wstring_view tier(value);
            if(tier==L"800")studyEdge=800;
            else if(tier==L"832")studyEdge=832;
            else if(tier==L"864")studyEdge=864;
            else throw std::runtime_error("Invalid study resolution");
        }
    }
    double soakMs=0;
    unsigned completedTours=0;
    std::vector<unsigned> routeWidths;
    std::vector<double> wallMs;
    std::vector<GpuTiming> routeGpu;
    struct Submission {
        double updateMs,renderMs,presentMs,beginMs,sceneMs;
        StreamProfile stream;
        GpuTiming counters;
        FramePacing pacing;
        double predictedMs{-1};
        unsigned changes{},pressure{};
    };
    std::vector<Submission> submissions;
    std::ofstream stressLog;
    void* stressLayer=nullptr;
    if(options.walk){
        if(options.poolWalk&&(options.soakSeconds||options.stress||options.adaptiveWalk||options.compare))
            throw std::runtime_error("Run the resolution pool probe separately");
        if(options.soakSeconds&&(options.stress||options.adaptiveWalk||options.compare))
            throw std::runtime_error("Cannot mix court tests");
        const auto reserve=std::max(400u,options.soakSeconds*60);
        submissions.reserve(reserve);routeGpu.reserve(reserve);wallMs.reserve(reserve);routeWidths.reserve(reserve);
        if(options.stress){
            fs::create_directories(".codex/qa");
            stressLog.open(".codex/qa/residency.csv");
            stressLog<<"cycle,private_bytes,working_bytes,material_bytes,texture_bytes,mesh_bytes,instance_bytes,target_bytes,source_copies,stream_decoded,index_saved,scans,reused_views,sprite_count,sprite_bytes,local_used_mib,local_budget_mib,nonlocal_used_mib,gpu_sample,gpu_age_ms\n";
        }
    }
    if(options.walk&&(!paired||options.compare))throw std::runtime_error("Expected paired court scene");
#endif
    float qualityNotice=0;

    using Timer = std::chrono::steady_clock;
    auto last = Timer::now();
    auto measuredAt=last;
#if FUYA_TEST_ROUTES
    auto previousEnd=last;
    if(trace)trace->start();
    FixedClock clock=trace?FixedClock(120,4):FixedClock(120);
#else
    FixedClock clock(120);
#endif
    int frame = 0;
    FramePriority scheduling;
    InputPacer pacer;
    double lastRenderCpuMs{};
    bool interactive=!smoke;
#if FUYA_TEST_ROUTES
    interactive=interactive||bool(trace);
#endif
    while (!window.quit) {
        MemoryScope activeFrame(MemoryTag::Game);
#if FUYA_TEST_ROUTES
        if(trace)trace->begin();
#endif
        const bool pace=interactive&&presented&&!window.paused&&!window.minimized&&!menu.open&&
                        !album&&game.world().space.enabled&&(smoke||GetForegroundWindow()==window.handle);
        [[maybe_unused]] const double pacedMs=pace?pacer.wait(canvas.framePacing(),lastRenderCpuMs,clock.pending()):0.;
#if FUYA_TEST_ROUTES
        if(trace)trace->paceMs=pacedMs;
#endif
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
#if FUYA_TEST_ROUTES
            // Count every re-entry in the wall-clock simulation debt.
            if(!trace)
#endif
            {
                clock.reset();
                last = Timer::now();
            }
        }
#if FUYA_TEST_ROUTES
        if(trace)trace->service(stage,project,game.world().sceneId);
        if(options.compare){
            auto tap=[&](WPARAM key){
                SendMessageW(window.handle,WM_KEYDOWN,key,0);
                SendMessageW(window.handle,WM_KEYUP,key,0);
            };
            if(options.study){
                // Change one setting at a time, after streaming and the eight
                // phase lattice have settled. No camera or simulation motion.
                if(frame==5)tap(VK_F7);
                if(frame==7)tap('H');
                if(frame==8)tap('4');
                if(frame==36||frame==96)tap('O');
                if(frame==52)tap('1');
                if(frame==53||frame==68||frame==82)tap('T');
            }else{
                if(frame==5||frame==187)tap(VK_F7);
                if(frame==7)tap('H');
                if(frame==37||frame==101)tap(VK_TAB);
                if(frame==69||frame==133)tap('L');
                if(project.asset("reference_1.png")){
                    if(frame==134||frame==136){tap('H');tap('B');}
                    if(frame==135){
                        LPARAM point=MAKELPARAM(client.right*45/100,client.bottom/2);
                        SendMessageW(window.handle,WM_LBUTTONDOWN,MK_LBUTTON,point);
                        SendMessageW(window.handle,WM_LBUTTONUP,0,point);
                    }
                }
                if(frame==137)tap('2');
                if(frame==150)tap('3');
                if(frame==163)tap('4');
                if(frame==175)tap('5');
                if(frame>=219&&frame<=222)tap(VK_F4);
                if(frame==224||frame==229)tap(VK_F3);
                if(frame==220)SendMessageW(window.handle,WM_KEYDOWN,'W',0);
            }
        }
        if(options.walk&&!trace&&!options.stress&&frame==36)SendMessageW(window.handle,WM_KEYDOWN,'W',0);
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
        if((options.firstWin||options.firstLoss)&&frame==6)
            SendMessageW(window.handle,WM_KEYDOWN,options.firstWin?VK_RIGHT:VK_UP,0);
        if(options.blank3D&&frame==20)SendMessageW(window.handle,WM_KEYDOWN,VK_UP,0);
        if (options.flow) flow.before(window,game.world());
        if (options.reactor) blast.before(window,game.world());
#endif
        const auto now = Timer::now();
        if (options.replay) replay.begin(frame);
        const double seconds =
#if FUYA_TEST_ROUTES
            trace ? trace->simulationDelta() :
#endif
            (options.walk || options.replay) ? 1.0/30 : smoke ? 1.0 / 60 : std::chrono::duration<double>(now - last).count();
        last = now;
        const bool background=!smoke&&GetForegroundWindow()!=window.handle;
        scheduling.active(interactive&&!background&&!window.paused&&!menu.open&&
                          game.world().space.enabled&&presented);
        if(background&&presented){
            clock.reset();MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
            last=Timer::now();continue;
        }
        if(menu.submitted){
            menu.submitted=false;
            configure();
            if(quality<0)if(auto sc=project.scene(game.world().sceneId))game.setLighting(sc->space.lighting);
            clock.reset();window.qualityKey=false;qualityNotice=0;
        }
        const auto frameMs=std::chrono::duration<double,std::milli>(now-measuredAt).count();
        if((!smoke||options.adaptiveWalk||options.compare)&&!window.paused&&!background&&!menu.open)
            budget.add(frameMs*.001);
        measuredAt=now;
        if(window.galleryKey){
            window.galleryKey=false;window.clearInput();
            if(album)album.reset();
            else{
                auto next=std::make_unique<Lookbook>();
                if(next->pick(project,game.world().sceneId))album=std::move(next);
            }
            window.gallery=bool(album);clock.reset();last=Timer::now();
        }
        if(album)album->input(window,project);
        else if (!window.paused&&!background&&!menu.open) {
            const bool budgetTicks=interactive&&presented&&game.world().space.enabled;
            const auto stepStart=Timer::now();
            clock.advanceBudgeted(seconds, [&](float dt) {
                if (game.world().phase != Phase::Playing) return;
                auto input = options.replay ? replay.held : window.sample();
                if(!options.replay && window.cancelDrag && game.world().aiming) {
                    const auto& state=game.world();
                    if(auto sc=project.scene(state.sceneId)) {
                        auto pt=toScreen(state.anchor,cameraCenter(*sc,project.width,project.height,state.entities),
                            sc->zoom,project.width,project.height);
                        input.click=false;input.mx=pt.x;input.my=pt.y;
                    }
                }
                window.cancelDrag=false;
#if FUYA_TEST_ROUTES
                if(trace){
                    input.up=game.world().time>=1.2f;
                    trace->load.tick(game,dt,input);
                }else
#endif
                game.tick(dt,input);
                if (const auto failure = game.error(); !failure.empty()) {
                    if (options.replay) replay.record(frame, game.world(), failure);
                    throw std::runtime_error(failure);
                }
                if (!smoke) for (const auto& sound : game.world().sounds) stage.play(sound);
            },[&](int done){
                if(!budgetTicks||game.world().phase!=Phase::Playing)return false;
                const double spent=std::chrono::duration<double,std::milli>(Timer::now()-stepStart).count();
                // Reserve recent CPU recording and present cost only, never
                // fence time: simulation can overlap a queued GPU frame.
                constexpr double budget=1000./60;
                return spent+spent/done+std::min(lastRenderCpuMs,budget*.60)>budget;
            },FixedClock::Carry::Two);
        }
        if (options.replay && !replay.capture) {
            if (replay.changed) replay.record(frame, game.world());
            if (replay.done()) return 0;
            ++frame;
            continue;
        }
#if FUYA_TEST_ROUTES
        // The comparison camera always uses the original project resolution.
        // Benchmarks use the same low-cost lighting as adaptive play at a fixed resolution.
        if(smoke&&paired&&!album&&quality<0&&!window.paused&&game.world().space.lighting.enabled){
            if((options.compare&&frame==187)||options.walk){
                quality=0;automatic=true;qualityNotice=smoke?0.f:2.5f;
            }
        }
#endif
        if(!smoke||options.compare||options.walk){
            qualityNotice=std::max(0.f,qualityNotice-float(seconds));
            auto& scene=game.world();
            if(window.qualityKey&&(!album||!album->other)&&scene.space.lighting.enabled){
                if(paired&&automatic){automatic=false;quality=0;}
                else if(paired&&quality==2){automatic=true;quality=0;budget=FrameBudget{};}
                else{automatic=false;quality=quality<0?0:(quality+1)%3;}
                if(menu.enabled){
                    menu.live[2]=quality+1;
                    if(paired)menu.live[0]=automatic?1:0;
                    configure();
                }
                qualityNotice=smoke?0.f:2.5f;appliedScene=-1;
            }
            window.qualityKey=false;
            if(quality>=0&&scene.space.lighting.enabled&&
               (scene.sceneId!=appliedScene||scene.space.lighting.quality!=quality)){
                auto setting=lightingPreset15(quality);
                if(paired){
                    const auto* authored=project.scene(scene.sceneId);
                    setting=authored?authored->space.lighting:scene.space.lighting;
                    if(quality==2){
                        setting.quality=2;setting.bounces=3;setting.samples=8;setting.cascades=3;
                    }
                }
                if(paired&&quality==0){
                    setting.quality=0;setting.cascades=1;setting.samples=3;
                    setting.reach=std::min(34.f,setting.reach);
                }
                if(!quality){setting.trace=false;setting.bounces=1;}
                game.setLighting(setting);appliedScene=scene.sceneId; // runtime quality
            }
        }
#if FUYA_TEST_ROUTES
        // Keep input and fixed steps at full frequency in the unattended route.
        // Subsample rendering after the intro, retaining the full simulation.
        if(options.mist&&survey.frame>120&&!survey.end&&survey.frame%36!=0&&
           (survey.boss||game.world().journal.windup<=0))continue;
        if(options.ruins&&expedition.frame>35&&expedition.frame%(options.valley?19:8)!=0&&
                (expedition.fight||game.world().expedition.hitMarker<=0))continue;
        if(options.compare&&frame>240&&game.world().phase==Phase::Playing){
            if(++frame>680)throw std::runtime_error("Stone court walk timed out");
            if(frame%18)continue;
        }
#endif
#if FUYA_TEST_ROUTES
        if(trace)trace->render();
        const auto startDraw=options.walk?Timer::now():previousEnd;
        if(options.stress&&frame%12==0){
            const auto device=canvas.device();
            const auto resolution=canvas.spatialResolution();
            canvas.trimDrawingCache();
            if(canvas.spriteCount()||canvas.spriteCacheBytes()||canvas.device()!=device||
               canvas.spatialResolution()!=resolution)
                throw std::runtime_error("2D cache trim leaked sprites or invalidated the active view");
            canvas.trimSpatialCache();stage.load(project);
            if(canvas.spatialResolution())throw std::runtime_error("View retained after trim");
        }
#endif
        if(!smoke)canvas.profileGpu(automatic&&!album);
        MemoryScope rendering(MemoryTag::Graphics);
        // Retry the same pending frame. Keep the clock, input and simulation
        // single-stepped. Queue completion, not a timeout, permits slot reuse.
        FrameStart ready;
        do {
            ready=canvas.tryBegin({.013f, .019f, .04f},16);
            if(ready!=FrameStart::Deferred)break;
            for(unsigned n=0;n<64&&PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++n){
                if(message.message==WM_QUIT){window.quit=true;break;}
                TranslateMessage(&message);
                DispatchMessageW(&message);
                if(window.quit)break;
            }
            if(window.quit)break;
            GetClientRect(window.handle,&client);
            if(window.minimized||(!smoke&&GetForegroundWindow()!=window.handle))scheduling.active(false);
            if(window.minimized||client.right<=0||client.bottom<=0){
                canvas.resize(0,0);
            }else{
                window.view=Viewport::fit(client.right,client.bottom,w,h);
                canvas.resize(client.right,client.bottom);
            }
        }while(!window.quit);
        if(window.quit)break;
        if (ready!=FrameStart::Ready) {
            if (smoke) throw std::runtime_error("Player failed to begin frame");
            continue;
        }
#if FUYA_TEST_ROUTES
        if(trace)trace->record=RuntimeTrace::now();
        const auto afterBegin=options.walk?Timer::now():previousEnd;
#endif
        const auto recordStart=Timer::now();
        const bool adapting=boundedTest||(automatic&&!album&&(!smoke||options.adaptiveWalk));
        const bool custom=!album&&menu.enabled;
        auto& controller=budget.controller;
        if(adapting&&!menu.open&&!window.paused&&!background&&game.world().space.enabled){
            if(game.world().sceneId!=budget.adaptiveScene){
                const unsigned ceiling=controller.maximum;
                if(boundedTest)controller.range(800,864);
                else {controller.reset(controller.minimum);controller.maximum=ceiling;}
                budget.adaptiveScene=game.world().sceneId;
            }
            const unsigned viewport=unsigned(std::max(0.f,std::max(w,h)*window.view.scale));
            controller.update(canvas.gpuTiming().frame,canvas.resolvedTimings(),frameMs,viewport);
        }else controller.suspend();
        canvas.spatialBudget(adapting?controller.width:custom?PictureMenu::edges[menu.live[0]]:0);
        auto spatialOptions=custom||options.adaptiveWalk?menu.options():SpatialOptions{};
        if(boundedTest)spatialOptions.reconstructionBase=864;
#if FUYA_TEST_ROUTES
        if(studyEdge&&album&&album->preview==1){
            canvas.spatialBudget(studyEdge);
            spatialOptions.reconstructionBase=864;
        }
#endif
        canvas.spatialOptions(spatialOptions);
#if FUYA_TEST_ROUTES
        if(options.poolWalk)canvas.spatialBudget((frame/40)%2?864:960);
        if(options.stress&&frame%12==0){
            // Keep the same layer across eviction. Exercise a real texture
            // upload without changing the benchmark image or window.
            auto* layer=canvas.renderLayer(0,2,2,{0,0,0,0},[&]{
                const ImageView sprite{~std::uint64_t{},std::string_view("\xff\xff\xff\xff",4),1,1};
                canvas.sprite(sprite,0,0,1,1);
                canvas.sprite(sprite,1,1,1,1);
            });
            if(!layer||(stressLayer&&stressLayer!=layer)||canvas.spriteCount()!=1||canvas.spriteCacheBytes()!=4)
                throw std::runtime_error("Layer retention or sprite re-upload failed");
            stressLayer=layer;
            bool protectedFrame=false;
            try{canvas.trimDrawingCache();}catch(const std::logic_error&){protectedFrame=true;}
            if(!protectedFrame||canvas.spriteCount()!=1)
                throw std::runtime_error("In-frame sprite eviction was not rejected");
            SpatialOptions pressure;pressure.materialBudgetMiB=1;
            canvas.spatialOptions(pressure);
        }
#endif
        const auto& view = window.view;
        canvas.transform(view.scale, view.dx, view.dy);
        canvas.clip(0, 0, w, h);
        if(album){
            if(quality>=0&&!album->other)album->view.lighting=game.world().space.lighting;
            album->draw(canvas,project);
        }else stage.draw(canvas, project, &game.world(), game.world().time);
        if(qualityNotice>0&&(!album||!album->other)){
            float noticeY=album?18.f:h-46;
            canvas.rect(w*.5f-131,noticeY,262,32,{.04f,.08f,.12f,.91f},7);
            auto tierText=automatic?L"自动画质   /   F3 帧率   F4 切换":
                paired?(quality==0?L"F4   /   流畅":quality==1?L"F4   /   场景原画质":L"F4   /   精细"):
                quality==0?L"F4   /   流畅 · 关闭光追":quality==1?L"F4   /   标准 · 三次反弹":L"F4   /   精细 · 四次反弹";
            canvas.text(tierText,
                        w*.5f-131,noticeY,262,32,15,{1,.91f,.73f,1},Align::Center,true);
        }
        if(window.meter)budget.draw(canvas,w,adapting);
        if (!album&&window.paused && game.world().phase == Phase::Playing) pausedCard(canvas, w, h);
        if(custom&&menu.open)menu.draw(canvas,w,h,game.world().space.lighting.enabled);
        else if(custom&&menu.notice>0){
            menu.notice=std::max(0.f,menu.notice-float(seconds));
            canvas.rect(w*.5f-150,58,300,34,{.025f,.044f,.06f,.93f},8);
            canvas.text(menu.saved?L"画面设置已保存":L"设置已应用，目录不可写，未能保存",
                w*.5f-150,58,300,34,15,{.85f,.95f,.92f},Align::Center);
        }else if(custom&&game.world().space.enabled&&game.world().time<4&&!window.meter&&!window.paused){
            canvas.rect(w-148,h-44,132,30,{.03f,.05f,.08f,.82f},7);
            canvas.text(L"F8   画面设置",w-148,h-44,132,30,14,{.8f,.93f,.9f},Align::Center);
        }
        canvas.unclip();
        bool complete=false;
        if (options.replay) {
            canvas.savePng(L".codex/qa/frame" + std::to_wstring(frame) + L".png");
            replay.record(frame, game.world());
            complete = replay.done();
            ++frame;
        }
#if FUYA_TEST_ROUTES
        else if(options.study){
            if(frame>=8&&(!album||!album->hidden||!album->view.temporal))throw std::runtime_error("Expected a temporal gallery");
            if(frame==35||frame==51||frame==67||frame==81||frame==95||frame==110){
                const bool ao=frame==35||frame==110;
                const int preview=frame==67?1:frame==81?2:0;
                if(studyEdge&&preview==1&&(canvas.spatialResolution()!=studyEdge||canvas.reconstructedResolution()!=1248))
                    throw std::runtime_error("Adaptive tier dimensions mismatch");
                if(ao==album->noOcclusion||preview!=album->preview)throw std::runtime_error("Lighting inspection shortcut");
                if(preview&&canvas.spatialResolution()==864&&((canvas.reconstructedResolution()>864)!=(preview==1)))
                    throw std::runtime_error("Reconstruction grid mismatch");
                const auto* name=frame==35?L"detail-ao":frame==51?L"detail-flat":frame==67?L"temporal":
                    frame==81?L"spatial":frame==95?L"court-flat":L"court-ao";
                canvas.savePng(std::wstring(L".codex/qa/")+name+L".png");
            }
            complete=frame++>=110;
        }else if(options.compare){
            auto shot=[&](const wchar_t* label){canvas.savePng(std::wstring(L".codex/qa/")+label+L".png");};
            if(frame==4)shot(L"game");
            if(frame==6)shot(L"controls");
            if(frame>=8&&frame<134){
                if(!album||!album->other||!album->hidden)throw std::runtime_error("Comparison not active");
                if(album->scene->sceneId!=(frame>=37&&frame<101?2:1)||
                   album->baseLight!=(frame>=69&&frame<133))
                    throw std::runtime_error("Comparison shortcut failed");
            }
            if(frame==36)shot(L"external");
            if(frame==68)shot(L"internal");
            if(frame==100)shot(L"internal-base");
            if(frame==132)shot(L"external-base");
            if(frame==135&&project.asset("reference_1.png")){
                if(!album||!album->split||std::abs(album->divider-.45f)>.01f)
                    throw std::runtime_error("Reference divider input");
                shot(L"reference");
            }
            if(frame==149)shot(L"actor");
            if(frame==162)shot(L"fort");
            if(frame==174)shot(L"statue");
            if(frame==186)shot(L"flowers");
            if(frame==218){
                if(!automatic||game.world().space.lighting.quality!=0)throw std::runtime_error("Adaptive preset");
                if(project.space.temporal&&canvas.spatialResolution()==864&&canvas.reconstructedResolution()<=864)
                    throw std::runtime_error("Court reconstruction inactive");
                shot(L"economy");
            }
            if(frame>=219&&frame<=222){
                int expected=(frame-219)%3;
                if(automatic!=(frame==222)||quality!=expected||game.world().space.lighting.quality!=expected)
                    throw std::runtime_error("Quality preset cycle");
            }
            if(frame>=224&&frame<=229&&window.meter!=(frame<229))throw std::runtime_error("Frame meter key");
            if(frame==240)shot(L"moving");
            if(game.world().phase!=Phase::Playing){
                if(game.world().phase!=Phase::Won||game.world().score!=3||album)
                    throw std::runtime_error("Stone court walk failed");
                shot(L"finish");complete=true;
            }
            if(frame<=240)++frame;
        }else if(options.mistLoad){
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
        else if(options.firstWin||options.firstLoss){
            if(++frame>400)throw std::runtime_error("First game failed to reach a result");
            if(game.world().phase!=Phase::Playing){
                const bool win=options.firstWin;
                if(game.world().phase!=(win?Phase::Won:Phase::Lost)||(win&&game.world().score!=3))
                    throw std::runtime_error("First game unexpected outcome");
                fs::create_directories(".codex/qa");
                canvas.savePng(win?L".codex/qa/win.png":L".codex/qa/loss.png");
                complete=true;
            }
        }
        else if(options.stress){
            const auto state=canvas.gpuTiming();
            const auto& c=state.cache;
            const auto phase=frame%12;
            if(c.materialBytes>c.materialBudgetBytes||!state.viewTargetBytes)
                throw std::runtime_error("Target or cache accounting failure");
            if(!phase&&(c.materialBudgetBytes!=1048576||!c.denied||!c.modelUploads))
                throw std::runtime_error("Cache pressure did not reach the admission limit");
            if(phase==1&&(!c.textureUploads||c.denied))
                throw std::runtime_error("Texture cache did not recover");
            if(phase==11){
                const auto info=stage.streaming();
                if(c.textureUploads||c.modelUploads||!c.textures||!c.models||c.denied||
                   !info.cachedViews||info.peakDecodedBytes>info.budget.decodedBytes)
                    throw std::runtime_error("Residency did not settle");
                PROCESS_MEMORY_COUNTERS_EX memory{};
                if(!K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)))
                    throw std::runtime_error("Process memory counters unavailable");
                stressLog<<frame/12+1<<','<<memory.PrivateUsage<<','<<memory.WorkingSetSize<<','
                         <<c.materialBytes<<','<<c.textureGpuBytes<<','<<c.meshGpuBytes<<','<<c.instanceGpuBytes<<','
                         <<state.viewTargetBytes<<','<<c.sourceCopyBytes<<','<<info.decodedBytes<<','<<c.indexBytesSaved
                         <<','<<info.referenceScans<<','<<info.cachedViews<<','<<canvas.spriteCount()
                         <<','<<canvas.spriteCacheBytes()<<','<<state.health.localUsedMiB<<','<<state.health.localBudgetMiB
                         <<','<<state.health.nonLocalUsedMiB<<','<<state.health.sample<<','<<state.health.ageMs<<std::endl;
                if(!stressLog)throw std::runtime_error("Residency log failure");
            }
            complete=++frame==72;
        }
        else if(trace){
            ++frame;
        }
        else if(options.walk){
            if(++frame>400)throw std::runtime_error("Court route timeout");
            complete=game.world().phase!=Phase::Playing;
        }
#endif
        else if (smoke && ++frame == 60) {
            complete=true;
            fs::create_directories(".codex/qa");
            canvas.savePng(L".codex/qa/player.png");
        }
#if FUYA_TEST_ROUTES
        if(trace)trace->submit();
        const auto startPresent=options.walk?Timer::now():previousEnd;
#endif
        canvas.end(!smoke);
        lastRenderCpuMs=std::chrono::duration<double,std::milli>(Timer::now()-recordStart).count();
        if(!presented&&interactive&&canvas.framePacing().needsStartup(presented)){
            // Present once, then let the first image become GPU-ready before
            // starting play. Do not render a hidden duplicate, tick scripts,
            // or advance the simulation while its immutable assets are built.
            const auto waiting=Timer::now();
            while(!canvas.finishStartup()){
                for(unsigned n=0;n<64&&PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++n){
                    if(message.message==WM_QUIT){window.quit=true;break;}
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                    if(window.quit)break;
                }
                if(window.quit)break;
                if(Timer::now()-waiting>=std::chrono::milliseconds(FramePacing::timeoutMs)&&!canvas.finishStartup(0))
                    throw std::runtime_error("GPU startup fence timeout");
            }
            if(window.quit)break;
            last=Timer::now();
#if FUYA_TEST_ROUTES
            if(trace)trace->startupWaitMs=std::chrono::duration<double,std::milli>(last-waiting).count();
#endif
        }
        presented=true;
#if FUYA_TEST_ROUTES
        if(trace){
            complete=trace->finishFrame(canvas,stage,game,clock,controller);
            if(!complete&&game.world().phase==Phase::Won){
                frame=0;window.restart=true;appliedScene=-1;
            }
        }else if(options.walk&&!options.stress){
            // Wall time is separate from the synthetic fixed input clock. Do not
            // skip draws, read back screenshots, or force an idle GPU on this path.
            auto done=Timer::now();
            if(frame>36||completedTours){
                auto ms=[](auto elapsed){return std::chrono::duration<double,std::milli>(elapsed).count();};
                submissions.push_back({ms(startDraw-previousEnd),ms(startPresent-startDraw),ms(done-startPresent),
                                       ms(afterBegin-startDraw),ms(startPresent-afterBegin),
                                       stage.streaming(),canvas.gpuTiming(),canvas.framePacing(),
                                       controller.predictedMs,controller.changes,controller.pressure});
                routeWidths.push_back(canvas.spatialResolution());
                wallMs.push_back(std::chrono::duration<double,std::milli>(done-previousEnd).count());
                soakMs+=wallMs.back();
                for(auto& timing:canvas.resolvedTimings())if(timing.status==GpuStatus::Valid&&timing.passes&&timing.frame>36)
                    routeGpu.push_back(timing);
            }
            previousEnd=done;
            if(complete){
                if(game.world().phase!=Phase::Won||game.world().score!=3||wallMs.size()<90)
                    throw std::runtime_error("Court route did not finish");
                // Keep the window, graphics device and monotonically increasing frame IDs.
                // Re-entry, camera reset and the 36 stationary frames count on later laps.
                if(options.soakSeconds&&soakMs<options.soakSeconds*1000.0){
                    ++completedTours;frame=0;window.restart=true;appliedScene=-1;complete=false;
                }
            }
            if(complete){
                fs::create_directories(".codex/qa");
                std::FILE* report=nullptr;
                if(fopen_s(&report,options.adaptiveWalk?".codex/qa/auto.csv":".codex/qa/walk.csv","w"))throw std::runtime_error("Court timing file");
                std::fprintf(report,"sample,wall_ms,gpu_frame,gpu_ms,spatial_ms,triangles,draws,shadows,backend,width,height,render_edge,resolve_edge,history_frames,ao_samples,"
                    "update_ms,render_cpu_ms,present_ms,prepare_gpu_ms,shadow_gpu_ms,world_gpu_ms,post_gpu_ms,"
                    "material_bytes,texture_bytes,mesh_bytes,instance_bytes,target_bytes,source_copies,stream_decoded,"
                    "texture_uploads,model_uploads,denied,evictions,index_saved,scans,reused_views,"
                    "merged_draws,merged_shadows,cull_candidates,cull_rejected,cull_groups,render_jobs,"
                    "binds_skipped,async_assets,async_jobs,asset_wait_ms,workers,graph_passes,command_lists,worker_lists,indirect_draws,occlusion_candidates,lod_tests,lod_reduced,lod_triangles_saved,begin_ms,record_ms,solid_ms,visibility_ms,foliage_ms,overlay_ms,fence_ms,acquire_ms,allocator_ms,queue_depth,native_draws,async_dispatches,pso_hits,pso_misses,hiz_levels,hiz_texels,queue_limit,queue_after,queue_changes,native_resident_bytes,texture_reuse,texture_imports,gpu_busy_pct,gpu_clock_mhz,gpu_temp_c,local_used_mib,local_budget_mib,nonlocal_used_mib,nonlocal_budget_mib,gpu_age_ms,health_sample,gpu_vendor,gpu_device,gpu_process_pct,gpu_uma,gpu_dedicated_mib,prepass_draws,prepass_triangles,early_draws,vrs_tier,vrs_draws,gpu_materials,material_tables,table_reuse,pool_hits,pool_bytes,prediction_ms,resolution_changes,resolution_state\n");
                std::sort(routeGpu.begin(),routeGpu.end(),[](const auto& a,const auto& b){return a.frame<b.frame;});
                size_t j=0;
                auto it=routeGpu.begin();
                for(double dt:wallMs){
                    while(it!=routeGpu.end()&&it->frame<j+37)++it;
                    GpuTiming t=it!=routeGpu.end()&&it->frame==j+37?*it:GpuTiming{};
                    std::fprintf(report,"%zu,%.4f,%llu,%.4f,%.4f,%u,%u,%u,%d,%ld,%ld,%u,%u,%u,%u",j+1,dt,
                        static_cast<unsigned long long>(t.frame),t.totalMs,t.spatialMs,t.triangles,t.draws,
                        t.shadowDraws,canvas.d3d12()?12:11,client.right,client.bottom,routeWidths[j],
                        t.reconstructedEdge,t.historyFrames,t.ambientSamples);
                    // CPU data and resources are available even for the final frames whose
                    // GPU queries are still in flight. Never force a drain to fill the CSV.
                    const auto& row=submissions[j];
                    const auto& c=row.counters.cache;
                    std::fprintf(report,",%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,"
                        "%llu,%llu,%llu,%llu,%llu,%llu,%zu,%u,%u,%u,%u,%llu,%u,%u",
                        row.updateMs,row.renderMs,row.presentMs,t.prepareMs,t.shadowMs,t.opaqueMs,t.postMs,
                        c.materialBytes,c.textureGpuBytes,c.meshGpuBytes,c.instanceGpuBytes,
                        row.counters.viewTargetBytes,c.sourceCopyBytes,row.stream.decodedBytes,
                        c.textureUploads,c.modelUploads,c.denied,c.evictions,c.indexBytesSaved,
                        row.stream.referenceScans,row.stream.cachedViews);
                    const auto& work=row.counters.work;
                    std::fprintf(report,",%u,%u,%u,%u,%u,%u,%u,%u,%u,%.4f,%zu,%u,%u,%u,%u,%u,%u,%u,%u,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f",
                        t.work.mergedDraws,t.work.mergedShadows,work.candidates,work.rejected,
                        work.groups,work.jobs,work.bindsSkipped,row.stream.asyncAssets,
                        row.stream.asyncTasks,row.stream.waitMs,taskPool().workerCount(),
                        work.graphPasses,work.commandLists,work.workerLists,work.indirectDraws,
                        work.occlusionCandidates,work.lodTests,work.lodReduced,t.work.lodTrianglesSaved,row.beginMs,row.sceneMs,
                        t.solidMs,t.occlusionMs,t.foliageMs,t.overlayMs);
                    const auto& p=row.pacing;
                    std::fprintf(report,",%.5f,%.5f,%.5f,%u,%u,%u,%u,%u,%u,%u",
                        p.fenceMs,p.acquireMs,p.allocatorMs,p.depth,p.nativeDraws,p.asyncDispatches,
                        p.psoHits,p.psoMisses,work.hiZLevels,work.hiZTexels);
                    const auto& health=t.health;
                    std::fprintf(report,",%u,%u,%u,%llu,%u,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%u,%u,%u,%.3f",
                        p.limit,p.after,p.changes,static_cast<unsigned long long>(p.nativeResidentBytes),p.textureReuse,p.textureImports,
                        health.busyPct,health.clockMHz,health.temperatureC,health.localUsedMiB,health.localBudgetMiB,health.nonLocalUsedMiB,health.nonLocalBudgetMiB,
                        health.ageMs,health.sample,health.vendor,health.device,health.processBusyPct);
                    std::fprintf(report,",%d,%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%.4f,%u,%u\n",
                        p.uma,p.dedicatedMiB,p.prepassDraws,p.prepassTriangles,p.earlyDraws,p.vrsTier,p.vrsDraws,
                        p.gpuMaterials,p.materialTables,p.tableReuse,p.poolHits,static_cast<unsigned long long>(p.poolBytes),
                        row.predictedMs,row.changes,row.pressure);
                    ++j;
                }
                std::fclose(report);
            }
        }
        if(options.compare&&!options.study){
            // Queries resolve asynchronously. Assign by submitted frame,
            // never by the frame when the driver returned the sample.
            for(const auto& timing:canvas.resolvedTimings()){
                if(timing.status!=GpuStatus::Valid||!timing.passes)continue;
                if(timing.frame>=199&&timing.frame<=218)comparison[4].push_back(timing.totalMs);
                if(timing.frame<6||timing.frame>133)continue;
                const auto offset=timing.frame-6;
                if(offset%32>=11&&offset%32<31)comparison[size_t(offset/32)].push_back(timing.totalMs);
            }
            if(complete){
                std::FILE* report=nullptr;
                if(!fopen_s(&report,".codex/qa/gpu.csv","w")){
                    std::fprintf(report,"mode,width,height,samples,median_ms,p95_ms\n");
                    int group=0;
                    for(auto& times:comparison){
                        const auto mode=std::array{"external","internal","internal-base","external-base","game-economy"}[size_t(group++)];
                        if(times.empty())continue;
                        std::sort(times.begin(),times.end());
                        std::fprintf(report,"%s,%ld,%ld,%zu,%.3f,%.3f\n",mode,client.right,client.bottom,
                                     times.size(),(times[times.size()/2]+times[(times.size()-1)/2])*.5,times[(times.size()*95+99)/100-1]);
                    }
                    std::fclose(report);
                }
            }
        }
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
#endif
        if (complete) return 0;
    }
    return smoke ? 3 : 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int) {
    fuya::diagnostics::install(fuya::diagnostics::Host::Player);
#if FUYA_TEST_ROUTES
    if(arguments&&std::wstring_view(arguments)==L"--probe-adapters"){
        try{
            std::filesystem::create_directories(".codex/qa");
            std::ofstream out(".codex/qa/adapters.csv");
            out<<"index,vendor,device,subsystem,revision,dedicated_mib,software,dx12\n";
            for(auto a:fuya::Canvas::adapters())
                out<<a.index<<','<<a.vendor<<','<<a.device<<','<<a.subsystem<<','<<a.revision<<','
                   <<a.dedicatedMiB<<','<<a.software<<','<<a.dx12<<'\n';
            out.close();
            return out?0:1;
        }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
    }
#else
    (void)arguments;
#endif
    const Options options;
    if(options.invalid){std::fputs("Invalid route arguments (court 1..1800 s, runtime 1..7200 s).\n",stderr);return 2;}
#if !FUYA_TEST_ROUTES
    if(options.unsupported){
        constexpr auto message="Unsupported player option. This build only accepts --smoke and --replay.\n";
        std::fputs(message,stderr);
        OutputDebugStringA(message);
        return 2;
    }
#endif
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
