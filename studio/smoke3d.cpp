#include "editor.hpp"
#include "imgui.h"
#include <fstream>
#include <stdexcept>

namespace studio {
void App::smoke3D(const fs::path& dir){
    auto test=[&](bool ok,const char* action){if(!ok)throw std::runtime_error(std::string(action)+" / "+utf8(s.message));};
    auto frame=[&](int n){for(int i=0;i<n;++i){current.frame=16.67f;artClock+=.01667f;paint();}};
    fs::path projectRoot=dir/("3D-"+std::to_string(GetTickCount64()));
    logChoice=-1;messages.clear();samples.clear(); // Separate this run from intentional 2D error tests.
    test(s.skyway(projectRoot/"empty"/"empty.fuya",true),"new 3D");
    defaults();setup=0;frame(4);
    auto& host=tools.host;
    auto island=std::find_if(host.plugins.begin(),host.plugins.end(),[](auto& plug){return plug.file.filename()=="islands.lua";});
    test(island!=host.plugins.end()&&island->enabled&&executePlugin(*island,2,s,object3D),"island plug-in");
    go(Op::PlayHere);
    for(int i=0;i<600&&s.game.world().phase==Phase::Playing;++i){pad.up=true;tick();}
    test(s.game.world().phase==Phase::Won&&s.game.world().score==3,"play plugin level");
    go(Op::Stop);
    go(Op::Export);test(!s.exported.empty()&&fs::exists(s.exported),"export generated level");
    fs::copy_file(s.exported,dir/"Blank3D.exe",fs::copy_options::overwrite_existing);
    go(Op::Undo);
    test(s.project.space.objects.empty(),"undo generated level");
    spaceAdd(1);spaceAdd(2);spaceAdd(3);spaceAdd(4);
    test(s.project.space.objects.size()==4&&object3D==4,"add from blank");
    go(Op::Duplicate);test(s.project.space.objects.size()==5,"clone gate");
    go(Op::Delete);go(Op::Undo);test(s.project.space.objects.size()==5,"undo delete 3D");
    go(Op::Redo);test(s.project.space.objects.size()==4,"redo 3D");
    test(s.save(),"save blank scene");
    go(Op::Export);test(!s.exported.empty()&&fs::exists(s.exported),"export 3D scene without any 2D objects");
    auto doc=projectRoot/"cloud"/"cloud.fuya";
    test(s.skyway(doc),"create 3D game");defaults();setup=0;collect=true;frame(6);
    test(tools.host.plugins.size()>=3&&tools.catalog.entries.size()>=5&&fs::exists(tools.catalog.db),"plugins & database");
    test(s.project.space.objects.size()>20&&s.project.graph.nodes.size()>=10,"design");
    auto mouse3=[&](Vec2 pt,int button=-1){
        ImGui::GetIO().AddMousePosEvent(pt.x,pt.y);
        if(button>=0)ImGui::GetIO().AddMouseButtonEvent(0,button!=0);
        frame(1);
    };
    select3D(0);frame(2);
    Vec2 pilot{sceneArea.x+sceneArea.w*.41f,sceneArea.y+sceneArea.h*.688f};
    mouse3(pilot);mouse3(pilot,1);mouse3(pilot,0);
    test(object3D==1,"ray pick in Scene");
    Vec2 axisAt=pilot+Vec2{44,15}*scale;
    mouse3(axisAt);mouse3(axisAt,1);
    mouse3(axisAt+Vec2{55,17}*scale);mouse3(axisAt+Vec2{55,17}*scale,0);
    test(s.project.space.find(1)->pos.x>.05f,"drag X gizmo");
    go(Op::Undo);
    test(s.project.space.find(1)->pos.x==0,"undo X gizmo");
    select3D(1);frame(4);paint(dir/"studio7.png");
    revealPanel(Catalog);frame(4);paint(dir/"catalog7.png");
    revealPanel(Plugins);frame(4);paint(dir/"plugins7.png");
    setup=3;frame(6);revealPanel(GraphView);frame(4);paint(dir/"logic7.png");
    setup=0;frame(5);go(Op::Play);frame(5);
    test(s.running&&s.game.world().sceneId==1,"entry");
    for(int i=0;i<48;++i)tick();
    paint(dir/"menu7.png");go(Op::Stop);
    go(Op::PlayHere);frame(6);
    test(s.running&&s.game.world().sceneId==2,"play level");
    for(int i=0;i<55;++i){pad.up=true;tick();}
    test(s.game.world().score>0,"collect crystal");
    samples.clear();setup=2;frame(64);paint(dir/"gpu7.png");
    std::ofstream results(dir/"timings7.txt");
    bool measured=false;
    for(auto& v:samples)if(v.gpu.passes&&v.gpu.status==fuya::GpuStatus::Valid){
        results<<v.gpu.frame<<" "<<v.gpu.totalMs<<" "<<v.gpu.spatialMs<<" "<<v.gpu.draws<<" "<<v.gpu.triangles<<"\n";
        measured|=v.gpu.totalMs>0&&v.gpu.spatialMs>0&&v.gpu.triangles>0;
    }
    if(!measured)results<<"No hardware sample available\n";
    go(Op::Stop);go(Op::Export);
    test(!s.exported.empty()&&fs::exists(s.exported),"export Skyway");
    fs::copy_file(s.exported,dir/"Skyway.exe",fs::copy_options::overwrite_existing);
}
}
