#include "session.hpp"
#include <array>

namespace studio {
namespace {
using R=Role3D;
using M=Mesh3D;
std::string effect(int kind){
    // PCM transients: jet, glass, gate air and falling wind.
    unsigned count=std::array{5100u,8700u,15400u,14900u}[kind];
    std::string wav="RIFF";
    auto put=[&](unsigned n,int size){while(size--){wav+=char(n&255u);n>>=8;}};
    put(count*2+36,4);wav+="WAVEfmt ";put(16,4);put(1,2);put(1,2);put(24000,4);
    put(48000,4);put(2,2);put(16,2);wav+="data";put(count*2,4);
    unsigned seed=121u;
    double wind=0;
    for(unsigned i=0;i<count;++i){
        double t=i/24000.,u=double(i)/count;
        seed=1664525u*seed+1013904223u;
        wind+=.23*((seed>>8)/8388608.-1-wind);
        double s=kind==0?.38*std::sin(6.283*(220*t+940*t*t))+.2*wind:
            kind==1?.37*std::sin(9002*t)+.16*std::sin(21340*t)+.36*wind*std::exp(-144*t):
            kind==2?wind+.32*std::sin(6.283*(76*t+270*t*t)):.21*std::sin(6.283*(340*t-244*t*t))+wind;
        double envelope=std::min(1.,i/55.)*(1-u)*std::exp(-(kind==1?4.:1.1)*u);
        put(unsigned(int(21500*s*envelope)),2);
    }
    return wav;
}
constexpr auto spire=R"(# hand built six-sided beacon
v 0 1 0
v -1 0 0
v -0.5 0 -0.86
v 0.5 0 -0.86
v 1 0 0
v 0.5 0 0.86
v -0.5 0 0.86
v 0 -0.36 0
f 1 3 2
f 1 4 3
f 1 5 4
f 1 6 5
f 1 7 6
f 1 2 7
f 8 2 3
f 8 3 4
f 8 4 5
f 8 5 6
f 8 6 7
f 8 7 2
)";

struct Course{
    Scene& sc;
    Object3D& add(std::string name,R role,M shape,V3 pos,V3 size,unsigned color,float glow=0){
        Object3D o;
        o.id=sc.space.nextId();o.name=std::move(name);o.role=role;o.shape=shape;
        o.size=size;o.pos=pos;o.color=color;o.glow=glow;
        return sc.space.objects.emplace_back(std::move(o));
    }
    void island(float x,float z,float w,float d,float y=0){
        add("浮岛  "+std::to_string(sc.space.nextId()),R::Platform,M::Box,{x,y-.54f,z},{w,1.08f,d},
            std::array{0x49dfb4u,0x7bdcceu,0x68b7eau}[sc.space.theme]);
    }
    void crystal(float x,float z,float altitude=1){
        add("日光晶体",R::Pickup,M::Crystal,{x,altitude,z},{.81f,1.18f,.81f},0xffb429,.32f);
    }
    void gate(float z){
        add("星门",R::Exit,M::Ring,{0,1.49f,z},{3,3,1.16f},0xffdb88,.25f);
        for(float sign:{-1.f,1.f}){
            add("星门立柱",R::Decor,M::Cylinder,{sign*2,1.28f,z+.6f},{.48f,2.56f,.48f},0xe6f6ff);
            add("黄铜柱冠",R::Decor,M::Cylinder,{sign*2,2.59f,z+.6f},{.64f,.2f,.64f},0xffbd58);
            add("星门灯",R::Decor,M::Crystal,{sign*2,3.04f,z+.6f},{.4f,.62f,.4f},0xffc05e,.5f);
        }
    }
    void grove(float x,float z,float y,float k){
        add("云松岛",R::Platform,M::Box,{x,y-.55f,z},{3.7f,1.1f,3.4f},0x54d6b2);
        for(int i=0;i<3;++i){
            float px=x+(i-1)*1.02f,pz=z+(i==1?.42f:-.44f);
            float h=k*(i==1?1.24f:i==0?.83f:.66f);
            add("树干",R::Decor,M::Cylinder,{px,y+.44f*h,pz},{.24f,.95f*h,.24f},0xa36a48);
            for(int j=0;j<2;++j){
                float s=h*(1.32f-j*.35f);
                add("云松",R::Decor,M::Model,{px,y+h*(1.f+.57f*j),pz},{s,s*1.27f,s},
                    j?0x97f097:0x15a577).mesh="pine.obj";
            }
        }
    }
    void build(int level){
        auto& m=sc.space;
        m.theme=level-1;m.enabled=true;m.camera={{0,.18f,3.2f},0,31,12.2f,52,true};
        sc.hud=true;sc.goal=3;sc.lives=1;sc.graph=gameGraph();
        add("巡航球  /  Pilot",R::Player,M::Sphere,{0,.56f,0},{1.1f,1.1f,1.1f},0xf8ffff).roughness=.23f;
        if(level==1){
            island(0,1,5.8f,6);island(0,6.1f,3.9f,4.2f);
            island(0,10.2f,4.4f,4);island(0,14.55f,6,4.7f);
            crystal(0,2.35f);crystal(0,6.35f);crystal(0,10.35f);gate(14.5f);
            grove(-5.9f,4.9f,-.8f,1.56f);grove(5.7f,9.4f,.3f,1.9f);
        }else if(level==2){
            sc.graph.find(12)->text="沿右侧转弯，跳过断桥";
            island(0,1.1f,4,6.2f);island(2,4.7f,8,2.5f);
            island(4,9.9f,4,4.4f);island(0,13.6f,5.4f,7);
            crystal(0,4.2f);crystal(4,4.6f);crystal(4,10.9f);gate(15);
            grove(-5.4f,6,-1.1f,1.7f);grove(8,13,.7f,2.3f);
        }else{
            sc.graph.find(12)->text="两次起跳，越过红色屏障";
            island(0,1,5.8f,6);
            auto& raft=add("横移浮台",R::Mover,M::Box,{0,-.45f,7.8f},{4.3f,.9f,4.7f},0x98dcff);
            raft.travel={1.32f,0,0};raft.period=4;
            island(0,14.45f,5.6f,7.5f);
            add("能量栅",R::Hazard,M::Box,{0,.24f,11.17f},{5.48f,.48f,.8f},0xff4857,.52f);
            crystal(0,2);crystal(0,7.85f);crystal(0,14.2f);gate(16.4f);
            grove(-5.8f,9,-1.1f,2.2f);grove(6.42f,3.6f,-.5f,1.65f);
        }
    }
    void overlay(int id){
        auto& m=sc.space;
        bool title=id==1,won=id==5;
        m.enabled=true;m.theme=title?0:won?2:1;m.camera={{-2.3f,1.34f,1},-26,18,9.5f,47,false};
        island(0,0,4.6f,4.5f);island(0,3.72f,3,3);island(0,7.3f,5.7f,4.2f);
        gate(7.2f);crystal(0,3.7f);crystal(1.36f,1.1f,1.76f);crystal(-1.41f,1.52f,1.36f);
        // Keep the pilot in the title diorama purely decorative.
        add("云端向导",R::Decor,M::Pilot,{0,.93f,0},{1.86f,1.86f,1.86f},0xeffcff).rotation.y=-26;
        grove(4.5f,6.6f,-1,1.9f);
        auto ui=[&](Shape shape,const char* text,float y,float w,float h,unsigned color,int target=0){
            Entity e;e.id=int(sc.entities.size())+1;e.shape=shape;e.name=*text?text:"面板";
            e.text=text;e.ui=true;e.x=241;e.y=y;e.w=w;e.h=h;e.color=color;e.target=target;
            e.resetRun=target==1||title||won;
            if(target)e.sound="jump.wav";
            sc.entities.push_back(e);
        };
        ui(Shape::Panel,"",270,386,392,0x0b2139);
        ui(Shape::Label,title?"C L O U D    /    R E L A Y":won?"C O U R S E    /    C L E A R":"O F F    /    C O U R S E",131,300,24,0x67efd2);
        ui(Shape::Label,title?"云端回路":won?"穿越云海":"坠出航线",194,320,79,0xffffff);
        ui(Shape::Label,title?"收集晶体，穿过三座星门":won?"晶体  {score}    /    用时  {time} 秒":"重新出发  ·  本关进度重置",258,318,24,0xc1d8ee);
        ui(Shape::Button,title?"开始旅程":won?"再玩一次":"重试本关",333,245,54,0x72f4d6,title||won?2:id-4);
        if(!title)ui(Shape::Button,"返回主菜单",400,245,43,0x254465,1);
        else ui(Shape::Label,"W A S D   移动     /     空格   跳跃",405,315,20,0xe2edff);
    }
};
}
bool Session::skyway(const fs::path& path,bool blank,bool scripted){
    if(fs::exists(path))return say(L"项目已存在，请选择其他名称",true);
    Project p;p.title=blank?utf8(path.stem().wstring()):"云端回路";p.space.enabled=true;
    p.sceneName=blank?"主场景":"出发大厅";
    if(blank&&scripted){
        p.width=1280;p.height=720;p.hud=false;p.goal=0;
        p.space.scripted=true;p.space.camera={{0,.5f,0},-25,22,6.4f,48,false};
    }
    if(!blank){
        int k=0;
        for(auto name:{"jump.wav","crystal.wav","portal.wav","fall.wav"})p.assets.push_back({name,Kind::Audio,effect(k++)});
        p.assets.push_back({"pine.obj",Kind::Mesh,spire});
        Course{p}.overlay(1);
        for(int id=2;id<=8;++id){
            Scene& sc=p.scenes.emplace_back();sc.sceneId=id;
            if(id<=4){
                sc.sceneName=std::array{"01    云松群岛","02    夕照断桥","03    星夜航道"}[id-2];
                sc.onWin=id+1;sc.onLose=id+4;
                Course{sc}.build(id-1);
            }else{
                sc.sceneName=id==5?"终点站":"重试  /  0"+std::to_string(id-5);
                Course{sc}.overlay(id);
            }
        }
        p.activate(2);
    }
    std::error_code ec;fs::create_directories(path.parent_path(),ec);
    std::string err;
    if(ec||!saveProject(p,path,err))return say(L"无法创建 3D 项目  "+wide(err),true);
    project=std::move(p);initDocument(path);selection=0;
    return say(L"已创建项目  "+path.stem().wstring());
}
}
