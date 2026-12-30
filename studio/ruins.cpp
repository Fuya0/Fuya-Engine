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


// Both sides are ordinary editable scenes. Object IDs, physics, lights and
// camera bookmarks match so a single toggle can keep the current lens.
bool Session::gallery(const fs::path& path){
    if(fs::exists(path))return say(L"项目已存在，请选择其他名称",true);
    std::wstring exe(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!n||n>=exe.size())return say(L"未找到引擎素材目录",true);
    exe.resize(n);
    const auto assets=fs::path(exe).parent_path()/L"assets";
    Project p;
    p.title="暮光石庭";p.width=1440;p.height=810;
    std::string error;
    for(auto* file:{"wanderer.glb","fort.glb","arch.glb","arch-base.glb","statue.glb","pine.glb","blossom.glb","fern_02.glb",
                    "ground.png","paving.png","stone_Diffuse.png","stone_nor_gl.png","stone_arm.png"}){
        if(!importAsset(p,assets/"gallery"/file,error))
            return say(L"请检查 assets/gallery 素材包   "+wide(error),true);
    }
    for(auto* file:{"boulder_01.glb","rock_moss_set_01.glb"})
        if(!importAsset(p,assets/"scan"/file,error))return say(wide(error),true);
    for(int i=1;i<=5;++i){
        auto image=assets/"gallery"/("reference_"+std::to_string(i)+".png");
        if(fs::is_regular_file(image)&&!importAsset(p,image,error))return say(wide(error),true);
    }
    p.assets.push_back({"pilot.glb",Kind::Mesh,sentinelGlb20()});
    p.assets.push_back({"fir.obj",Kind::Mesh,mountainMesh(true)});
    p.assets.push_back({"stone.obj",Kind::Mesh,mountainMesh(false)});
    p.assets.push_back({"old-field.png",Kind::Image,tile(0)});
    p.assets.push_back({"old-road.png",Kind::Image,tile(1)});
    int sample=0;
    for(auto* sound:{"slash.wav","impact.wav","hurt.wav","dash.wav","shatter.wav","crystal.wav","portal.wav","jump.wav"})
        p.assets.push_back({sound,Kind::Audio,foley(sample++)});
    p.scenes.emplace_back().sceneId=2;
    auto compose=[&](Scene& level,bool detailed){
        Valley v{level};v.initialize();
        level.sceneName=detailed?"石庭  /  外部素材":"石庭  /  内置素材";
        level.goal=3;
        level.graph.nodes={{1,GraphOp::Enter,0,0,0,"",2},
            {2,GraphOp::Message,225,0,0,"沿石路收集三枚风印，穿过星门    ·    F3 帧率    F7 画面对照"}};
        auto& m=level.space;
        m.camera={{.78f,.54f,.5f},0,3,5.93f,52,true};
        m.sun={-.51f,.53f,1.f};m.light=1.98f;m.speed=4.5f;m.theme=1;
        m.weather.enabled=true;m.weather.turbidity=2.45f;m.weather.cloudCover=.37f;m.weather.mist=.58f;
        m.lighting=lightingPreset(1);m.lighting.extinction=3.8f;m.lighting.indirect=.84f;
        m.lighting.reach=46;m.lighting.bounces=2;m.lighting.scatter=.22f;
        m.lighting.cascades=2;m.lighting.samples=5;m.lighting.occlusion=.95f;
        m.post={true,.10f,-.19f,1.045f,.91f,.18f,.42f};
        m.temporal=true;
        auto& t=m.terrain;t.n=97;t.span=96;
        m.frontier.canopy=detailed?"pine.glb":"fir.obj";
        t.grass=detailed?"ground.png":"old-field.png";
        t.rock=detailed?"paving.png":"old-road.png";
        for(int j=0;j<t.n;++j)for(int i=0;i<t.n;++i){
            float x=float(i-48),z=float(j-48),side=std::abs(x);
            float relief=std::clamp((side-3.f)*.17f,0.f,1.f);
            float y=relief*(.74f+.31f*std::sin(.5f*x+.4f*z)+.29f*std::cos(.64f*x-.23f*z));
            y+=std::max(0.f,side-9)*(.185f+.059f*std::sin(.28f*z+.4f*x));
            t.heights.push_back(y);
            t.paint.push_back((unsigned char)std::clamp(255.f*(2.28f-std::abs(x-.31f*std::sin(.76f*z))),0.f,255.f));
        }
        auto model=[&](std::string label,const char* file,V3 pos,float h,float yaw){
            auto& o=v.add(R::Decor,M::Model,label,pos,{h,h,h},0xffffff);
            o.mesh=file;o.rotation.y=yaw;o.authoredMaterial=true;
            if(std::string_view(file)=="fort.glb"){
                // Keep the full survey on the ridge, simplify its distant silhouette in the courtyard.
                o.detail.nearRatio=1.08f;o.detail.farRatio=1.62f;
                o.color=0xc6c3bf;
            }else if(std::string_view(file)=="rock_moss_set_01.glb"||std::string_view(file)=="boulder_01.glb"){
                o.detail.nearRatio=2.1f;o.detail.farRatio=5.45f;
            }else if(std::string_view(file)=="statue.glb"){
                o.detail.nearRatio=5.8f;o.detail.farRatio=9.f;
            }else if(std::string_view(file)=="fern_02.glb"||std::string_view(file)=="blossom.glb"){
                o.detail.nearRatio=3.6f;o.detail.farRatio=7.2f;
            }
        };
        auto proxy=[&](float x,float z,float width,float depth,float height){
            auto& wall=v.add(R::Wall,M::Box,"碰撞边界",{x,height*.5f,z},{width,height,depth},0x93816a);
            wall.lightMarker=false;
        };
        auto stone=[&](float x,float z,float w,float depth,float h){
            auto& o=v.add(R::Wall,M::Box,"砂岩矮墙",{x,h*.5f,z},{w,h,depth},detailed?0xdbd5c1:0xbba489);
            if(detailed){
                o.albedoMap="stone_Diffuse.png";o.normalMap="stone_nor_gl.png";
                o.metalRoughMap="stone_arm.png";o.aoMap=o.metalRoughMap;o.uvScale=1.45f;
                o.roughness=1.f;o.metallic=0;
            }
        };
        auto& hero=v.add(R::Player,M::Model,"游侠",{0,.93f,0},{.81f,1.84f,.81f},0xffffff);
        hero.mesh=detailed?"wanderer.glb":"pilot.glb";
        hero.clip="idle";hero.pace=4.5f;hero.health=125;hero.mass=72;
        if(detailed){
            hero.states[1].name="run";hero.states[5].name="sprint";hero.states[7].name="roll";
            hero.states[2].name="attack";
        }
        if(detailed)model("阿尔阿马城堡  /  实景扫描","fort.glb",{-25,5,56},29,154);
        else{
            auto& base=v.add(R::Decor,M::Model,"旧版山岩",{-25,1.7f,56},{53,28,54},0x8f887b);
            base.mesh="stone.obj";
            for(int k=-2;k<=2;++k){
                float h=k==0?7.2f:4.f;
                v.add(R::Decor,M::Box,"山城塔楼",{-25.f+4*k,13+h*.5f,53.f+std::abs(k)},{4.4f,h,6},0xb4a486);
            }
        }
        auto& fill=v.add(R::Light,M::Sphere,"石阶反光",{1.24f,2.65f,-1.92f},{.12f,.12f,.12f},0xffe3bd);
        fill.lightMarker=false;fill.intensity=1.37f;fill.radius=5.5f;
        for(int j=0;j<2;++j){
            float z=12.f+14.9f*j;
            model("拱廊  /  拱券",detailed?"arch.glb":"arch-base.glb",{0,3.38f,z},6.98f,0);
            for(float side:{-1.f,1.f}){
                proxy(2.72f*side,z,1.34f,1.3f,4);
                auto& sconce=v.add(R::Light,M::Sphere,"琥珀灯",{side*2.39f,2.08f,z-.85f},{.17f,.17f,.17f},0xffa338);
                sconce.intensity=1.14f;sconce.radius=2.7f;sconce.pulse=.28f;
            }
        }
        for(float sign:{-1.f,1.f}){
            for(int i=0;i<10;++i){
                float z=-3.8f+3.79f*i;
                stone(4.37f*sign,z,1.12f,3.75f,.94f+.36f*std::cos(z*.48f+sign));
                float x=(6.79f+.87f*std::cos(i*3.f+sign))*sign;
                float h=4.88f+1.66f*std::sin(i*4.f+sign)+.42f*(i%3);
                if(sign<0&&i>=3&&i<=6)h*=.58f;
                auto& tree=v.add(R::Decor,M::Model,"山松",{x,h*.49f+t.height(x,z),z},
                      detailed?V3{h,h,h}:V3{.63f*h,h,.63f*h},detailed?0xffffff:0x497954);
                tree.mesh=detailed?"pine.glb":"fir.obj";tree.rotation.y=100.f*i*sign;
                tree.authoredMaterial=detailed;tree.detail.enabled=!detailed;
                tree.detail.nearRatio=2.6f;tree.detail.farRatio=5.8f;
            }
            for(int i=0;i<15;++i){
                float z=-2.2f+2.08f*i+sign*.25f;
                float x=sign*(3.06f+.42f*std::sin(2.6f*i+sign));
                float h=.82f+.28f*std::cos(i*.73f);
                if(i%3==1)model("风蚀岩",detailed?"rock_moss_set_01.glb":"stone.obj",{x,.29f*h,z},h*1.24f,66.f*i);
                if(detailed){
                    model("羽蕨","fern_02.glb",{x,h*.44f,z+.17f},h,45.f*i);
                    model("长春花","blossom.glb",{x*.82f,.235f,z-.46f},.62f,98.f*i);
                    model("花径","blossom.glb",{x*.88f,.20f,z-.27f},.51f,172.f*i+sign*37);
                    if(i<8)model("蕨丛","fern_02.glb",{x*1.12f,.32f,z-.53f},.72f,69.f*i);
                }else{
                    v.add(R::Decor,M::Pyramid,"草簇",{x,h*.43f,z+.17f},{h,h,h},0x619454);
                    v.add(R::Decor,M::Sphere,"花丛",{x*.82f,.2f,z-.46f},{.39f,.4f,.43f},0x568341);
                }
            }
            for(int k=0;k<2;++k){
                float z=4.84f+13.7f*k+.69f*sign;
                float x=3.16f*sign;
                stone(x,z,1.59f,1.73f,.89f);
                if(detailed)model("石雕","statue.glb",{x,1.87f,z},2.02f,sign*33);
                else v.add(R::Decor,M::Cylinder,"方尖碑",{x,1.87f,z},{1,2,1},0xbcb5ab);
            }
            for(int i=0;i<5;++i){
                float x=sign*(9.8f+float(i%3)),z=i*7.9f-5;
                float h=2.42f+1.19f*std::sin(i*1.6f+sign);
                model("崖石",detailed?(i==1?"boulder_01.glb":"rock_moss_set_01.glb"):"stone.obj",{x,t.height(x,z)-.13f,z},h,i*46.f);
            }
        }
        proxy(0,31,10,.7f,4);proxy(0,-6,10,.8f,4);
        for(float z:{6.8f,15.f,22.f}){
            auto& gem=v.add(R::Pickup,M::Crystal,"风印",{z==15?-.83f:.83f,.92f,z},{.32f,.61f,.32f},0xffb545,.27f);
            gem.metallic=.54f;
        }
        v.add(R::Exit,M::Ring,"星门",{0,1.66f,27.f},{3.18f,3.18f,.65f},0xf6b752,.23f);
        m.marks={
            {"石庭远眺",{{.78f,1.47f,.50f},0,3,5.93f,52,false}},
            {"游侠",{{0,1.47f,0},-151,3,1.83f,34,false}},
            {"城堡山脊",{{-22,14.5f,56},-20,9,35,38,false}},
            {"石雕与拱券",{{-3.16f,1.68f,4.15f},-29,3,3.51f,46,false}},
            {"林下长春花",{{2.45f,.34f,1.75f},26,14,1.6f,39,false}}
        };
    };
    compose(p,true);compose(p.scenes.front(),false);
    if(!saveProject(p,path,error))return say(L"石庭创建失败  "+wide(error),true);
    project=std::move(p);initDocument(path);selection=0;
    return say(L"已创建暮光石庭   F5 试玩   ·   导出后按 F7 对比素材");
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
    return say(L"已创建项目  "+path.stem().wstring());
}
}
