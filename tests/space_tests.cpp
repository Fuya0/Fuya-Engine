#include "session.hpp"
#include "sky_route.hpp"
#include <windows.h>
#include <objbase.h>
#include <iostream>
#include <limits>
using namespace studio;
namespace {
void test(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void exercise(){
    std::string err;
    std::vector<Vertex3D> verts;
    test(parseObj("v 1 1 0\nv 2 1 0\nv 2 2 0\nv 1 2 0\nf -4/1 -3/2 -2/3 -1/4",verts,err)&&verts.size()==6,"OBJ polygon");
    test(!parseObj("v 0 0 0\nf 0 1 4",verts,err)&&verts.empty(),"OBJ invalid index");
    test(!parseObj("v 0 0 0\nf 1 1 1",verts,err),"OBJ degenerate");
    fs::path base=fs::current_path()/".codex"/"qa"/("space-"+std::to_string(GetTickCount64()));
    fs::path doc=base/"demo"/"cloud.fuya";
    Session s;
    if(!s.skyway(doc))throw std::runtime_error(utf8(s.message));
    Project p;
    test(loadProject(p,doc,err)&&p.space==s.project.space&&p.graph==s.project.graph&&p.scenes==s.project.scenes,"space and graph round trip");
    test(!s.removeResource(4)&&!s.removeResource(1),"protect graph and model references");
    p.space.objects[0].size.x=std::numeric_limits<float>::quiet_NaN();
    test(!saveProject(p,doc,err),"reject NaN");
    p=s.project;p.space.objects[0].mesh="missing.obj";p.space.objects[0].shape=Mesh3D::Model;
    test(!saveProject(p,doc,err),"reject missing mesh");
    p=s.project;p.space.objects.push_back(p.space.objects.front());
    test(!saveProject(p,doc,err),"reject duplicate id");
    Game g;test(g.start(s.project,err),"start");
    sky_qa::Route route;
    for(int i=0;i<1600&&g.world().sceneId!=5;++i){
        auto input=route.next(g.world());
        g.tick(1/60.f,input);
        auto& w=g.world();
        if(i%30==0&&w.sceneId>=2&&w.sceneId<=4){
            auto v=w.space.find(1)->pos;
            std::cout<<w.sceneId<<"  "<<v.x<<", "<<v.y<<", "<<v.z<<"  +"<<w.score<<std::endl;
        }
    }
    test(g.world().sceneId==5&&g.world().totalScore==9,"complete 3 levels");
    g.tick(.1f,{});g.tick(.02f,{.action=true});
    test(g.world().sceneId==2&&g.world().totalScore==0,"restart");
    g.tick(.1f,{});
    g.tick(1,{.left=true});g.tick(1,{.left=true});
    test(g.world().sceneId==6,"fall");
    g.tick(.025f,{.action=true});test(g.world().sceneId==2,"retry level");
    g.tick(.45f,{.up=true});test(g.world().score==1&&g.world().graph.sequence>=2,"pickup graph");
    auto pos=g.world().space.find(1)->pos;
    test(g.reload(s.project,err)&&g.world().space.find(1)->pos==pos&&g.world().score==1,"hot reload");
    s.project.graph.find(2)->value=4;
    test(g.start(s.project,err,true),"restart from level");
    g.tick(.45f,{.up=true});test(g.world().score==4&&g.world().sceneId==2&&g.world().space.unlocked,"custom graph");
    test(s.skyway(base/"blank"/"blank.fuya",true)&&s.project.space.enabled&&s.project.space.objects.empty(),"blank");
    test(s.addScene("3D")&&s.project.space.enabled,"new spatial scene");
    test(s.save()&&s.open(s.document),"persist blank");
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try{exercise();}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
    CoUninitialize();return 0;
}
