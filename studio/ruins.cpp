#include "session.hpp"
#include <cstring>
#include <windows.h>
#include <sstream>
#include "surface_tiles.hpp"
#include "fuya/gltf.hpp"
#include "fuya/prefab3d.hpp"
#include <array>
#include <cmath>

namespace studio {
namespace {
using R=Role3D;using M=Mesh3D;
// One-shot synthetic effects, stored as ordinary PCM assets in the project.
std::string foley(int type){
    unsigned n=type<4?8100:13800;
    std::string bytes="RIFF";
    auto put=[&](unsigned v,int count){while(count--){bytes+=char(v&255);v>>=8;}};
    put(36+2*n,4);bytes+="WAVEfmt ";put(16,4);put(1,2);put(1,2);put(24000,4);put(48000,4);
    put(2,2);put(16,2);bytes+="data";put(n*2,4);
    unsigned seed=5345;double wind=0,low=0;
    for(unsigned i=0;i<n;++i){
        double t=i/24000.,u=i/double(n);
        seed=1664525*seed+1013904223;
        double noise=(seed>>8)/8388608.-1;
        wind+=(noise-wind)*(.15+.39*(1-u));low+=(wind-low)*.066;
        double s;
        switch(type){
        case 0:s=(wind-low)*std::exp(-155*(t-.116)*(t-.116))+.18*std::sin(t*(4000-7300*t))*std::sin(u*3.14);break;
        case 1:s=(1.6*low+.47*noise+.75*std::sin(t*445)) *std::exp(-19*t)+.32*std::sin(t*7481)*std::exp(-10*t);break;
        case 2:s=(2.7*low+.7*std::sin(570*t-420*t*t))*std::exp(-8*t);break;
        case 3:s=(wind+.25*std::sin(t*(950+1850*t)))*std::exp(-10*t);break;
        case 4:s=(1.7*low+.29*noise)*std::exp(-5*t)+.47*wind*std::exp(-50*std::abs(t-.18));break;
        case 5:s=(.45*std::sin(7863*t)+.13*std::sin(14921*t)+.28*wind)*std::exp(-7*t);break;
        case 6:s=(wind+.26*std::sin(600*t+2300*t*t))*std::sin(3.14*u);break;
        default:s=wind*std::exp(-7*t)+.21*std::sin(1510*t+2500*t*t)*std::exp(-12*t);break;
        }
        put(unsigned(int(21600*std::tanh(s)*std::min(1.,i/55.)*(1-u))),2);
    }
    return bytes;
}
struct Valley {
    Scene& s;
    Object3D& add(R role,M shape,std::string name,V3 pos,V3 size,unsigned rgb,float glow=0){
        auto& m=s.space;
        Object3D o;o.id=m.nextId();o.role=role;o.shape=shape;o.pos=pos;o.size=size;o.color=rgb;
        o.name=std::move(name);o.glow=glow;
        return m.objects.emplace_back(std::move(o));
    }
    void actor(float x,float z,bool enemy,bool display=false,float yaw=180,float scale=1.f){
        auto& actor=add(display?R::Decor:enemy?R::Enemy:R::Player,M::Model,enemy?"岩甲守卫":"归风旅者",
            {x,(enemy?1.06f:.96f)*scale,z},(enemy?V3{.96f,2.1f,.96f}:V3{.84f,1.9f,.84f})*scale,0xffffff);
        actor.mesh=enemy?"guardian.glb":"ranger.glb";
        actor.rotation.y=yaw;actor.clip="idle";actor.mass=enemy?85.f:70.f;actor.roughness=.58f;
        actor.health=enemy?(s.sceneId==3?90:62):125;actor.damage=enemy?(s.sceneId==3?19:13):34;
        actor.pace=enemy?2.48f:5.4f;actor.awareness=enemy?11.f:12.f;actor.reach=enemy?2.18f:2.96f;
    }
    void land(float x,float z,float w,float depth,float h=0){
        add(R::Platform,M::Box,"风化岩台",{x,h-1,z},{w,2,depth},0xcfbf95);
    }
    void wall(float x,float z,float w,float d,float h=2.65f){
        add(R::Wall,M::Box,"遗迹石墙",{x,h*.5f,z},{w,h,d},0xcdbd9e);
    }
    void pillar(float x,float z,float h,float radius=.98f){
        add(R::Wall,M::Cylinder,"断柱",{x,h*.5f,z},{radius,h,radius},0xdaccab);
    }
    void relic(float x,float z){
        add(R::Pickup,M::Crystal,"风之符石",{x,1.18f,z},{.68f,1.28f,.68f},0xffbb2e,.42f);
    }
    void crate(float x,float z,float height=0){
        auto& o=add(R::Crate,M::Box,"可搬运木箱",{x,height+.57f,z},{1.1f,1.1f,1.1f},0xab6839);
        o.mass=11;o.friction=.55f;o.restitution=.18f;
    }
    void fire(float x,float z){
        add(R::Beacon,M::Cylinder,"回春篝火",{x,.75f,z},{1.12f,1.5f,1.12f},0xf57836,.27f);
    }
    void grove(float x,float z,float size){
        add(R::Decor,M::Cylinder,"树干",{x,.45f*size,z},{.22f*size,size,.22f*size},0x805136);
        for(int j=0;j<3;++j){
            float w=(1.32f-j*.28f)*size;
            add(R::Decor,M::Pyramid,"山松",{x,(1.03f+.43f*j)*size,z},{w,w*1.25f,w},j==2?0x60a882:j?0x378775:0x20675c).rotation.y=22.f*j;
        }
    }
    void portal(float z){
        add(R::Exit,M::Ring,"风塔传送门",{0,1.85f,z},{3.62f,3.62f,.88f},0xffca68,.24f);
        for(float sign:{-1.f,1.f}){
            pillar(sign*2.74f,z+.3f,4.9f,1.25f);
            add(R::Decor,M::Crystal,"金顶",{sign*2.74f,5.94f,z+.3f},{.68f,1.35f,.68f},0xffbd57,.6f);
        }
        add(R::Decor,M::Box,"门楣",{0,4.6f,z+.32f},{5.65f,.46f,.75f},0xd9bc89);
    }
    void initialize(){
        auto& m=s.space;
        m.enabled=m.adventure=true;
        m.light=1.43f;m.gravity=25;m.jump=8.25f;m.speed=5.5f;m.fall=-6;
        m.sun={.48f,.82f,-.45f};m.camera={{0,.52f,0},0,15,5.15f,56,true};
        s.lives=125;s.hud=true;
    }
    void region(int index){
        initialize();s.goal=3;s.space.theme=index-1;
        s.graph.nodes={{1,GraphOp::Enter,0,0,0,"",2},
            {2,GraphOp::Message,210,0,0,index==1?"寻回三枚符石，击败遗迹守卫":"穿过石阵，解除风塔封印"},
            {3,GraphOp::Pickup,0,106,0,"",4},{4,GraphOp::AddScore,210,106,1,"",5},
            {5,GraphOp::Sound,420,106,0,"crystal.wav"},
            {6,GraphOp::Portal,0,212,0,"",7},{7,GraphOp::Sound,210,212,0,"portal.wav",8},
            {8,GraphOp::Win,420,212,0,""},{9,GraphOp::Danger,0,318,0,"",10},{10,GraphOp::Lose,210,318,0,""}};
        actor(0,0,false,false,0);land(0,14,26,40);
        if(index==1){
            actor(.5f,7.4f,true);actor(7.4f,15.1f,true);actor(-3.5f,25.6f,true);
            relic(-7,7);relic(7,17.8f);relic(0,26.5f);
            wall(-4,10.7f,10,1.1f);wall(5.45f,11.8f,5.7f,1.1f,2.1f);
            wall(-3.9f,17.6f,1.3f,7.4f);wall(5.9f,22,7.4f,1.25f);
            pillar(-3.55f,3.2f,3.4f);pillar(4.25f,5.6f,5.3f);
            crate(2.45f,2.95f);crate(3.6f,2.96f);crate(3.02f,2.97f,1.15f);
            crate(-6,14.6f);crate(-7.14f,14.6f);
            fire(-2.9f,6.9f);fire(.75f,19.2f);
        }else{
            actor(-4.3f,6.9f,true);actor(4.7f,10,true);actor(-6.8f,19.6f,true);actor(3,28,true);
            relic(7,6);relic(-7.2f,16);relic(6.5f,25.8f);
            wall(0,5.7f,5.2f,1.2f);wall(-7,11.5f,7.2f,1.1f);wall(4.25f,13.9f,1.25f,4.9f);
            wall(.5f,20.5f,9.1f,1.3f);wall(-5.4f,25.6f,1.1f,5.4f);
            fire(7.1f,10);fire(-7.65f,22.9f);
            crate(-2.4f,8);crate(7.55f,15);crate(7.55f,15,1.14f);crate(1.4f,24.5f);
            auto& thorns=add(R::Hazard,M::Box,"焰纹封印",{-.8f,.14f,14.5f},{4,.28f,2},0xff593b,.45f);
            thorns.roughness=.8f;
        }
        for(float sign:{-1.f,1.f}){
            for(int i=0;i<6;++i){
                float z=1+5.9f*i;
                pillar(sign*(i%2?10.3f:10.86f),z,2.7f+1.2f*(i%3),1.15f);
                if(i%2==0)grove(sign*11.65f,z+2.1f,2.5f+i*.22f);
            }
            pillar(sign*6.4f,29,3.6f);
            add(R::Heal,M::Crystal,"回春草",{sign*8.45f,.5f,sign<0?5.f:20.1f},{.86f,1,.86f},0x58ffae,.32f);
        }
        portal(31.1f);
    }
    void card(int id){
        initialize();s.hud=false;
        bool start=id==1,win=id==4;
        auto& m=s.space;m.theme=start?0:win?1:2;
        m.camera={{-1.12f,1.66f,0},12,7,6.1f,46,false};
        land(0,3,19,15);actor(.78f,-.2f,false,true,204,1.52f);
        actor(-4.2f,4.4f,true,true,166,1.24f);
        pillar(3.68f,1.6f,4.56f);pillar(-4,2,3.4f);grove(5.96f,5,2.9f);
        fire(2.68f,.45f);portal(7);
        auto ui=[&](Shape shape,const char* text,float y,float w,float h,unsigned color,int link=0){
            Entity e;e.id=int(s.entities.size())+1;e.ui=true;e.shape=shape;e.x=229;e.y=y;
            e.name=*text?text:"深蓝底板";e.text=text;e.w=w;e.h=h;e.color=color;e.target=link;
            e.resetRun=start||win||link==1;if(link)e.sound="portal.wav";
            s.entities.push_back(e);
        };
        ui(Shape::Panel,"",270,382,408,0x101d29);
        ui(Shape::Label,start?"R U I N S    O F    T H E    G A L E":win?"T H E    S P I R E    /    C L E A R":"F A L L E N    /    R E T R Y",128,315,19,0xf3c378);
        ui(Shape::Label,start?"风塔遗迹":win?"风塔重明":"旅途暂歇",187,320,82,0xfff5d9);
        ui(Shape::Label,start?"寻找符石，唤醒沉睡的天穹之门":win?"符石   {score}      /      用时  {time} 秒":"避开红色预警，再近身反击",248,328,24,0xcbdeda);
        ui(Shape::Button,start?"启程":win?"再次出发":"重试当前区域",318,254,54,0xffcf7c,start||win?2:id-3);
        if(start){
            ui(Shape::Label,"W A S D   移动     ·     空格   跳跃     ·     Shift   疾跑",386,349,19,0xf8f5e8);
            ui(Shape::Label,"左键 / J   挥剑     ·     K   闪避     ·     右键   镜头",420,348,19,0xb4d6df);
        }else ui(Shape::Button,"返回标题",389,254,44,0x2f495d,1);
    }
};
#include "highlands.inl"
#include "dawn.inl"
#include "wilds.inl"
#include "frost_art.inl"
#include "frontier.inl"
#include "summit.inl"
}

bool Session::ruins(const fs::path& path,bool blank,bool highlands,bool dawn,bool frontier,bool horizon,bool tides,bool wilds,bool frost,bool summit){
    frost=frost||summit;
    wilds=wilds||frost;
    if(fs::exists(path))return say(L"项目已存在，请选择其他名称",true);
    Project p;p.title=blank?utf8(path.stem().wstring()):"风塔遗迹";p.sceneName=blank?"冒险场景":"序章";
    p.assets.push_back({"ranger.glb",Kind::Mesh,summit?sentinelGlb20():frost?sentinelGlb():wilds?travellerGlb():heroGlb(false)});
    p.assets.push_back({"guardian.glb",Kind::Mesh,heroGlb(true)});
    int index=0;
    for(auto* sound:{"slash.wav","impact.wav","hurt.wav","dash.wav","shatter.wav","crystal.wav","portal.wav","jump.wav"})
        p.assets.push_back({sound,Kind::Audio,foley(index++)});
    if(highlands||dawn||frontier||horizon||tides||wilds){
        p.title="长风谷";
        p.assets.push_back({"spruce.obj",Kind::Mesh,mountainMesh(true)});
        p.assets.push_back({"crag.obj",Kind::Mesh,mountainMesh(false)});
        for(int k=0;k<7;++k)p.assets.push_back({mapNames[k],Kind::Image,tile(k)});
        if(frontier||horizon||tides||wilds)frontierGame(p,horizon||tides||wilds,tides||wilds,wilds,frost);
        else if(dawn)dawnGame(p);
        else{
        Highlands(p,1).card(1);
        for(int id=2;id<=6;++id){
            auto& zone=p.scenes.emplace_back();zone.sceneId=id;
            if(id<=3){
                zone.sceneName=id==2?"01   风铃原野":"02   落日哨站";zone.onWin=id+1;zone.onLose=id+3;
                Highlands(zone,id-1).region();
            }else{
                zone.sceneName=id==4?"终章":id==5?"重试原野":"重试哨站";
                Highlands(zone,2).card(id);
            }
        }
        p.activate(2);
        }
    }else if(blank){Valley{p}.initialize();}
    else{
        Valley{p}.card(1);
        for(int id=2;id<=6;++id){
            auto& s=p.scenes.emplace_back();s.sceneId=id;
            if(id<4){
                s.sceneName=id==2?"01   风起庭院":"02   暮光回廊";s.onWin=id+1;s.onLose=id+3;
                Valley{s}.region(id-1);
            }else{
                s.sceneName=id==4?"终章":id==5?"重试庭院":"重试回廊";
                Valley{s}.card(id);
            }
        }
        p.activate(2);
    }
    std::error_code ec;fs::create_directories(path.parent_path(),ec);std::string error;
    if(summit&&!summitPass(p,error))return say(L"扫描资产导入失败  "+wide(error),true);
    if(ec||!saveProject(p,path,error))return say(L"冒险工程创建失败  "+wide(error),true);
    project=std::move(p);initDocument(path);selection=0;
    return say(L"F6 试玩本区    ·    右键转镜头    ·    J 挥剑    ·    K 闪避    ·    F 营火治疗");
}
}
