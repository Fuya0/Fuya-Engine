#include "session.hpp"
#include <cmath>
#include <numbers>
#include <algorithm>

namespace studio {
namespace {
// Short mono noise transients. Stored as normal editable PCM assets.
std::string transient(bool explosion) {
    const int samples=explosion?21600:6800;
    std::string wav="RIFF";
    auto put=[&](unsigned v,int n){while(n-->0){wav.push_back(char(v&255));v>>=8;}};
    put(samples*2+36,4);wav+="WAVEfmt ";put(16,4);put(1,2);put(1,2);put(24000,4);put(48000,4);
    put(2,2);put(16,2);wav+="data";put(samples*2,4);
    unsigned seed=715;
    double low=0;
    for(int i=0;i<samples;i++) {
        const double t=i/24000.;
        seed=1664525u*seed+1013904223u;
        const double noise=(seed>>8)/8388608.-1;
        low+=.065*(noise-low);
        const double sound=explosion?
            (1.8*low+.27*std::sin(6.283185*(43*t+3*(1-std::exp(-27*t)))))*std::exp(-5*t)
              +.53*noise*std::exp(-48*t)
              +.15*noise*std::exp(-28*std::abs(t-.138)):
            .33*std::sin(6.283185*(540*t-902*t*t))*std::exp(-14*t)+.63*low*std::exp(-8*t);
        put(unsigned(int(20200*std::tanh(sound)*std::min(1.,i/26.))),2);
    }
    return wav;
}

Entity preset(int type) {
    Entity e;
    e.rigid=Rigid::Dynamic;e.color=0x7792b6;e.surface=Surface::Alloy;e.restitution=.14f;
    e.w=76;e.h=44;e.mass=2.4f;
    switch(type){
    case 0:
        e.name="静态地台";e.rigid=Rigid::Static;e.w=320;e.h=28;e.color=0x45566b;break;
    case 1:e.name="合金梁";break;
    case 2:
        e.name="弹射器";e.launcher=true;e.w=e.h=38;e.shape=Shape::Ball;
        e.mass=3.5f;e.restitution=.42f;e.friction=.32f;e.surface=Surface::Plasma;
        e.emission=1.44f;e.color=0x39dfff;break;
    case 3:
        e.name="反应堆";e.explosive=true;e.w=e.h=58;e.surface=Surface::Reactor;
        e.color=0xff6223;e.mass=1.4f;e.blast=1360;e.radius=195;e.threshold=116;
        e.emitter=Emitter::Fire;e.emission=1.35f;e.burst=121;e.lifetime=1.05f;e.spread=455;
        e.particleColor=0xff9a39;break;
    case 4:
        e.name="玻璃支柱";e.surface=Surface::Glass;e.w=27;e.h=88;e.mass=.9f;
        e.roughness=.18f;e.color=0x58d9ef;break;
    case 5:
        e.name="火花源";e.rigid=Rigid::Off;e.shape=Shape::Ball;e.surface=Surface::Plasma;
        e.w=e.h=12;e.emitter=Emitter::Sparks;e.rate=45;e.lifetime=.66f;e.spread=138;
        e.color=e.particleColor=0xffbc54;break;
    }
    return e;
}
}

bool Session::device(int type) {
    if(running||type<0||type>5)return false;
    auto& list=project.entities;
    if(type==2&&std::any_of(list.begin(),list.end(),[](auto& e){return e.launcher;}))
        return say(L"每个场景只支持一个弹射器",true);
    auto item=preset(type);
    if(item.rigid!=Rigid::Off&&std::count_if(list.begin(),list.end(),[](auto& e){return e.rigid!=Rigid::Off;})>=256)
        return say(L"每个场景最多 256 个刚体",true);
    mark();
    item.id=selection=nextId();item.name+=" "+std::to_string(item.id);
    item.x=project.width*(type==2?.18f:.5f);item.y=project.height*(type==0?.88f:type==2?.69f:.5f);
    // Place a new charge on the first support below the insertion point.
    // Avoid detonating an unedited charge during the initial gravity step.
    if(type==3) {
        float floor=float(project.height);
        for(auto& support:list) {
            const float y=support.y-support.h*.5f;
            if(support.visible&&support.rigid!=Rigid::Off&&!support.launcher&&support.angle==0&&
               std::abs(support.x-item.x)<support.w*.5f&&y>=item.y&&y<floor)floor=y;
        }
        if(floor<project.height)item.y=floor-item.h*.5f;
    }
    if(type==2&&project.asset("launch.wav"))item.sound="launch.wav";
    if(type==3&&project.asset("blast.wav"))item.sound="blast.wav";
    list.push_back(std::move(item));
    return say(L"已添加组件对象，拖动画布中的坐标轴可沿单轴移动");
}

// This sample is authored with the same object records as a blank project.
// Only the generated .fuya and two effects are passed to the exported game.
bool Session::demolition(const fs::path& path) {
    if(fs::exists(path))return say(L"项目已存在，请换一个名称",true);
    Project p;
    p.title=utf8(path.stem().wstring());
    p.assets.push_back({"launch.wav",Kind::Audio,transient(false)});
    p.assets.push_back({"blast.wav",Kind::Audio,transient(true)});
    for(int kind:{1,3,4}) {
        auto model=preset(kind);model.id=kind;
        if(kind==3)model.sound="blast.wav";
        p.prefabs.push_back(std::move(model));
    }
    auto add=[](Scene& sc,Entity e,float x,float y,std::string name)->Entity&{
        e.id=int(sc.entities.size())+1;e.x=x;e.y=y;e.name=std::move(name);
        return sc.entities.emplace_back(std::move(e));
    };
    auto ui=[&](Scene& sc,Shape shape,const std::string& text,float x,float y,float w,float h,unsigned color,int target=0) {
        Entity e;e.shape=shape;e.ui=true;e.color=color;e.text=text;e.w=w;e.h=h;
        e.target=target;e.resetRun=target!=0;add(sc,e,x,y,text);
    };
    for(int i=1;i<=2;++i) {
        Scene& sc=i==1?static_cast<Scene&>(p):p.scenes.emplace_back();
        sc.sceneId=i;sc.sceneName=i==1?"冷却基站":"空中熔炉";
        sc.industrial=sc.hud=true;sc.background=0x101c2b;sc.lives=0;
        sc.ammo=i==1?5:6;sc.goal=i==1?2:3;sc.onWin=i+1;sc.onLose=i+3;
        auto& launch=add(sc,preset(2),165,372,"脉冲弹射器");
        launch.sound="launch.wav";
        auto block=[&](int kind,float x,float y,float w,float h,std::string name)->Entity&{
            auto e=preset(kind);e.w=w;e.h=h;
            if(kind==3){e.prefab=3;e.sound="blast.wav";}
            return add(sc,e,x,y,std::move(name));
        };
        block(0,480,513,960,54,"基岩平台");
        if(i==1) {
            block(3,656,368,58,58,"主反应堆");
            block(3,776,368,58,58,"副反应堆");
            block(1,718,409,224,24,"承重横梁");
            block(4,642,453.5f,33,65,"左支柱");
            block(4,794,453.5f,33,65,"右支柱");
            const int plate=block(1,777,326,107,26,"防护板").id;
            block(4,751,282,23,62,"散热管 A").parent=plate;
            block(4,803,282,23,62,"散热管 B").parent=plate;
            block(1,777,241,104,20,"顶部护栏").parent=plate;
            block(1,876,462,42,48,"配重箱 A");
            block(1,876,414,42,48,"配重箱 B");
        } else {
            block(3,620,275,58,58,"高位反应堆");
            block(3,711,275,58,58,"联动反应堆");
            block(3,854,412,58,58,"备用反应堆");
            block(1,662,315,194,22,"反应堆底座");
            block(4,600,406,32,160,"冷凝管 A");
            block(4,724,406,32,160,"冷凝管 B");
            block(1,854,463.5f,81,45,"备用基座");
            const int counterweight=block(1,711,236,106,20,"顶部配重").id;
            block(1,711,206,51,40,"金属箱").parent=counterweight;
        }
        ui(sc,Shape::Panel,i==1?"01    /    冷却基站":"02    /    空中熔炉",480,33,197,34,0x152538);
    }
    for(int id=3;id<=5;++id) {
        auto& sc=p.scenes.emplace_back();sc.sceneId=id;
        const bool win=id==3;
        sc.industrial=true;sc.lives=0;sc.sceneName=win?"任务完成":"弹药耗尽 "+std::to_string(id-3);
        ui(sc,Shape::Panel,"",480,257,568,348,0x0a1626);
        ui(sc,Shape::Label,win?"R E A C T O R   /   C L E A R":"R E A C T O R   /   R E T R Y",480,143,350,25,0x86c6f7);
        ui(sc,Shape::Label,win?"核心已摧毁":"弹药耗尽",480,210,395,79,win?0x57f1ee:0xff9857);
        ui(sc,Shape::Label,"引爆  {score}    /    用时  {time} 秒",480,279,406,34,0xe4f1ff);
        ui(sc,Shape::Button,win?"再次挑战":"重新挑战",480,353,215,56,0x64e8f0,win?1:id-3);
    }
    std::error_code ec;
    fs::create_directories(path.parent_path(),ec);
    std::string err;
    if(ec||!saveProject(p,path,err))return say(L"项目创建失败  "+wide(err),true);
    project=std::move(p);initDocument(path);selection=3;
    return say(L"F5 试玩    拖住蓝球向左下方拉，松手发射    ·    F8 物理调试    ·    滚轮缩放，中键平移");
}
} // namespace studio
