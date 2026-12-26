#include "fuya/gltf.hpp"
#include "fuya/stream.hpp"
#include <windows.h>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
using namespace fuya::studio;
using namespace std::chrono_literals;

void check(bool ok,const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}

// A 1 x 1 RGBA fixture shared with project_tests.
constexpr unsigned char blue[]{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,
    8,6,0,0,0,31,21,196,137,0,0,0,16,73,68,65,84,120,1,1,5,0,250,255,
    0,112,170,255,255,6,192,3,25,143,29,36,42,0,0,0,0,73,69,78,68,174,66,96,130
};

Project sample() {
    Project p;
    std::string png(reinterpret_cast<const char*>(blue),sizeof(blue));
    p.assets={{"title.png",Kind::Image,png},
              {"ranger.glb",Kind::Mesh,heroGlb(false)},
              {"ruin.obj",Kind::Mesh,"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"},
              {"mask.png",Kind::Image,png},
              {"unused.png",Kind::Image,png},
              {"logic.lua",Kind::Lua,"function start() end"}};
    Entity cover;cover.id=1;cover.name="Cover";cover.shape=Shape::Sprite;cover.image="title.png";
    Entity button;button.id=2;button.name="Play";button.shape=Shape::Button;button.target=2;
    p.entities={cover,button};
    Scene field;field.sceneId=2;field.space.enabled=true;field.onWin=3;
    Object3D hero;hero.id=1;hero.name="Hero";hero.shape=Mesh3D::Model;hero.mesh="ranger.glb";
    hero.normalMap="mask.png";hero.aoMap="mask.png";
    field.space.objects.push_back(hero);
    Scene fort=field;fort.sceneId=3;fort.onWin=0;
    auto pillar=hero;pillar.id=2;pillar.mesh="ruin.obj";pillar.name="Column";
    fort.space.objects.push_back(pillar);
    p.scenes={field,fort};
    return p;
}

void test(const Project& p) {
    SceneStream stream;
    stream.reset(p);
    const auto& splash=stream.bind(p,p);
    auto* img=splash.asset("title.png");
    check(splash.assets.size()==1 && img && img->decoded && img->decoded->width==1 &&
          img->decoded->rgba==std::vector<unsigned char>{112,170,255,255},"decode title sprite");
    std::weak_ptr<const ImagePixels> lifetime=img->decoded;
    const auto deadline=std::chrono::steady_clock::now()+10s;
    while (stream.profile().pending && std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(1ms);
    auto stats=stream.profile();
    check(stats.scene==1 && stats.next==2 && stats.residentCount==1 && stats.prefetched==2 &&
          stats.readyBytes>0 && stats.residentBytes+stats.readyBytes<stats.sourceBytes,
          "ready without entering predicted scene, avoid unrelated assets");
    auto& field=stream.bind(p,*p.scene(2));
    auto* ranger=field.asset("ranger.glb");
    check(lifetime.expired() && field.assets.size()==2 && ranger && ranger->parsedGltf &&
          ranger->parsedGltf->joints && !ranger->data.empty() && ranger->mapped.empty(),
          "promote mapped GLB, release previous scene");
    auto model=ranger->parsedGltf;
    auto& fort=stream.bind(p,*p.scene(3));
    auto* rock=fort.asset("ruin.obj");
    check(rock && rock->parsedObj && rock->parsedObj->size()==3 &&
          fort.asset("ranger.glb")->parsedGltf==model,"OBJ precompute and shared model handoff");
    stats=stream.profile();
    check(stats.hits==3 && stats.evicted==1 && stats.reused==2 && stats.misses==1 &&
          stats.residentCount==3 && stats.decodedBytes==4 && !stats.next,
          "accounting for deduplication, eviction and hits");
    stream.bind(p,p);
    auto& skip=stream.bind(p,*p.scene(3));
    check(skip.assets.size()==3 && stream.profile().evicted==5, "out-of-order jump");
    stream.bind(p,p);
    stream.reset(p);
    check(!stream.profile().scene && !stream.profile().pending, "reset during speculative work");
}

void testBrokenBranch() {
    auto p=sample();
    p.assets[1].data="broken model";
    p.assets[4].data="unreferenced image";
    SceneStream stream;
    stream.reset(p);
    stream.bind(p,p);
    bool failed=false;
    try {stream.bind(p,*p.scene(2));} catch (const std::runtime_error&) {failed=true;}
    check(failed && stream.profile().scene==1 && stream.bind(p,p).asset("title.png"),
          "defer and isolate malformed branch");
}

void exported(const Project& p) {
    std::wstring self(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,self.data(),DWORD(self.size()));
    check(n && n<self.size(),"locate stream tests");
    self.resize(n);
    auto out=fs::current_path()/".codex"/"stream10"/std::to_string(GetTickCount64());
    fs::create_directories(out);
    auto exe=out/L"Stream.exe";
    std::string error;
    if (!exportGame(p,self,exe,error)) throw std::runtime_error(error);
    std::wstring args=L"\""+exe.wstring()+L"\" --embedded";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION proc{};
    check(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
          nullptr,out.c_str(),&startup,&proc)!=FALSE,"launch isolated stream test");
    CloseHandle(proc.hThread);
    DWORD code=1;
    const auto done=WaitForSingleObject(proc.hProcess,30000);
    GetExitCodeProcess(proc.hProcess,&code);
    CloseHandle(proc.hProcess);
    check(done==WAIT_OBJECT_0 && code==0,"streaming from a single EXE");
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--embedded") {
            Project p;std::string error;
            if (!embeddedProject(p,error,true)) throw std::runtime_error(error);
            test(p);
            for (auto& a : p.assets) {
                if (a.kind==Kind::Lua) check(!a.data.empty() && a.mapped.empty(),"global Lua");
                else check(a.data.empty() && !a.mapped.empty(),"source remains mapped");
            }
        } else {
            auto p=sample();
            test(p);testBrokenBranch();exported(p);
            std::cout<<"Scene streaming passed: editor, mapped EXE, prefetch, reuse, eviction, error isolation\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';return 1;
    }
}
