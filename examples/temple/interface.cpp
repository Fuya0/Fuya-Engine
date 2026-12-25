#include "scene.hpp"
#include <algorithm>
#include <format>

namespace temple {
namespace {
using enum Align;
constexpr Color ivory=tint(0xffefc4),gold=tint(0xffd782),dim=tint(0xd7cc9f),mint=tint(0x8feed1);
constexpr Color ink=tint(0x100e05,.84f);

void label(Canvas& c,std::wstring_view s,Box b,float size,Color color=ivory,
           Align align=Center,bool bold=true,bool shadow=true) {
    if(shadow) c.text(s,b.x+1,b.y+1.8f,b.w,b.h,size,ink,align,bold);
    c.text(s,b.x,b.y,b.w,b.h,size,color,align,bold);
}
void gem(Canvas& c,Vec2 p,float r,Color color) {
    const std::array<Vec2,4> vertices{{{p.x,p.y-r},{p.x+r,p.y},{p.x,p.y+r},{p.x-r,p.y}}};
    c.fillPath(vertices,color);
}
void bevel(Canvas& c,Box b,Color face,Color rim,float radius=6) {
    c.rect(b.x-1,b.y+1,b.w+2,b.h+2,ink,radius);
    c.rect(b.x,b.y,b.w,b.h,face,radius);
    c.outline(b.x,b.y,b.w,b.h,rim,1.35f,radius);
    c.outline(b.x+2.6f,b.y+2.6f,b.w-5.2f,b.h-5.2f,tint(0xffcd72,.24f),.85f,radius*.73f);
    c.line(b.x+radius,b.y+1,b.x+b.w-radius,b.y+1,tint(0xffebb2,.42f));
}
void button(Canvas& c,Vec2 p,Box b,std::wstring_view s,bool main=false,bool muted=false,float size=16) {
    const bool hover=b.hit(p);
    const auto face=main ? (hover?0x996027:0x734015) : (hover?0x365b42:0x142f25);
    bevel(c,b,tint(face,.97f),hover?ivory:(main?gold:tint(0xb99a61)));
    label(c,s,b,size,muted?tint(0xb2a883):(main?gold:ivory));
}
void rule(Canvas& c,float x,float y,float w) {
    c.line(x,y,x+w,y,tint(0xd2ad68,.6f),1);
    gem(c,{x,y},3.5f,gold);gem(c,{x+w,y},3.5f,gold);
}
void strip(Canvas& c,const std::wstring& path,float y,float h) {
    c.rect(offset.x,y,1000,h,tint(0x102419));
    c.sprite(path,offset.x,y,1000,h,0,.37f,{0,100,900,h*.9f});
    c.rect(offset.x,y,1000,h,tint(0x07241c,.58f));
    c.line(160,y,1160,y,tint(0xe0b678),2);
    c.line(160,y+h,1160,y+h,tint(0xe6bb78),2);
}
} // namespace

void Temple::frame(Canvas& c,const Display& d) {
    const auto mouse=d.pointer;
    const Game& g=preview_?*preview_:game_;
    const auto frieze=asset(L"temple-frieze.png");
    // Carved solar seal and local controls remain outside the play surface.
    for (int i=0;i<12;++i) {
        const auto v=direction(i*pi/6);
        const Vec2 p=Vec2{183,25}+v*16;
        gem(c,p,3.6f,gold);
    }
    c.circle(183,25,14,tint(0x193925));c.ring(183,25,14,gold,1.7f);
    c.ring(183,25,10,gold);gem(c,{183,25},8,gold);gem(c,{183,25},4,tint(0x1a4828));
    label(c,L"神庙祖玛",{211,0,178,48},31,ivory,Left);
    c.line(363,14,363,36,tint(0xd4ae6e,.72f));
    label(c,L"FUYA  ENGINE",{380,2,211,46},14,dim,Left);
    if (preview_) {
        label(c,L"轨道编辑器",{594,5,124,39},18,mint);
        button(c,mouse,tools,L"退出编辑");
    } else {
        button(c,mouse,maps,L"关卡地图");
        button(c,mouse,tools,L"编辑轨道");
    }
    if(!preview_) button(c,mouse,guide,L"玩法指南");
    button(c,mouse,music,music_?L"音乐":L"音乐关",false,!music_);
    button(c,mouse,speaker,sound_?L"音效":L"音效关",false,!sound_);
    button(c,mouse,full,d.fullscreen?L"窗口":L"全屏");
    strip(c,frieze,52,46);
    strip(c,frieze,758,51);
    if(preview_) {
        label(c,L"拖动金色锚点改变路线，绿色手柄调整弧度，石蛙中心可移动",
            {180,54,710,41},17,ivory,Left);
        label(c,std::format(L"{}  /  {:.0f} px",g.level.name,g.length),{823,54,314,41},17,gold,Right);
        button(c,mouse,undoBox,L"撤销");
        button(c,mouse,redoBox,L"重做");
        button(c,mouse,original,L"原始路线");
        button(c,mouse,reloadBox,L"读取存档");
        button(c,mouse,slower,L"−");
        label(c,std::format(L"速度  {:.0f} px/s",editor_.value().speed),{608,765,152,37},16,ivory);
        button(c,mouse,faster,L"+");
        button(c,mouse,leave,L"取消修改");
        button(c,mouse,useRoute,L"保存并试玩",true);
    } else {
        label(c,L"得分",{178,51,54,47},17,dim,Left);
        label(c,std::format(L"{:06}",g.score),{230,51,165,47},26,gold,Left);
        label(c,L"本关最高",{360,52,101,22},13,dim);
        label(c,std::format(L"{:06}",best_[index_]),{360,71,101,22},15,ivory);
        for(float x:{477.f,846.f}) {
            gem(c,{x,75},9,tint(0x976c3d));gem(c,{x,75},6,gold);gem(c,{x,75},3,tint(0x27543a));
        }
        label(c,L"清除进度",{502,51,144,27},14,dim,Left);
        label(c,std::format(L"{:.0f}%",g.progress()*100),{742,51,80,27},15,ivory,Right);
        c.rect(503,79,318,10,tint(0x09140f),3);
        c.outline(503,79,318,10,tint(0xddbb7c),1,3);
        c.rect(505,81,314*static_cast<float>(g.progress()),6,tint(0xffbc44),2);
        for(int i=1;i<10;++i) c.line(505+31.4f*i,81,505+31.4f*i,87,tint(0xc29b64,.43f));
        label(c,custom_ ? L"自定义" : std::format(L"第 {:02} 关",index_+1),{860,52,90,45},16,dim);
        label(c,g.level.name,{953,51,132,46},20,ivory);
        button(c,mouse,pauseBox,L"");
        c.rect(1120,66,4,15,ivory,1);c.rect(1128,66,4,15,ivory,1);

        if (swapBox.hit(mouse)) c.rect(172,765,192,37,tint(0xfac463,.16f),7);
        jewel(c,{194,783},g.current,16.6f);jewel(c,{253,783},g.next,13.2f);
        label(c,L"⇄",{208,762,31,39},18,gold);
        label(c,L"空格换珠",{276,764,96,38},16);
        std::wstring hint=L"左键发射     ·     右键换珠     ·     P 暂停";
        if (g.state==State::Ready && index_==0 && !custom_) hint=L"瞄准右上方的两颗红珠，试试三连锁";
        if (g.freezeTime>0) hint=std::format(L"冰封   {:.1f} 秒",g.freezeTime);
        else if (g.slowTime>0) hint=std::format(L"流沙减速   {:.1f} 秒",g.slowTime);
        if (comboTimer_>0 && g.combo>=2) hint=std::format(L"{} 连锁    ·    漂亮！",g.combo);
        rule(c,415,783,48);rule(c,858,783,48);
        label(c,hint,{467,761,388,43},17,comboTimer_>0?gold:ivory);
        const bool available=g.charge>=1 && g.slowTime<=0 && g.freezeTime<=0;
        button(c,mouse,slowBox,available?L"流沙咒   F":std::format(L"蓄能  {:.0f}%",g.charge*100),available);
    }
    if(toastTime_>0) {
        bevel(c,{422,114,476,42},tint(0x163126,.97f),gold);
        label(c,toast_,{422,114,476,42},16);
    }
}

void Temple::modal(Canvas& c,Vec2 p) {
    c.rect(0,0,width,height,tint(0x030f0c,.63f));
    if (dialog_==Dialog::Map) {
        bevel(c,{295,154,730,512},tint(0x122e22),gold,12);
        label(c,L"关卡地图",{355,168,610,56},28,gold);
        button(c,p,pickerClose,L"×",false,false,21);
        const wchar_t* floors[]={L"temple-court.png",L"temple-river.png",L"temple-sun.png"};
        for(int i=0;i<3;++i) {
            const auto b=choice(i);
            c.sprite(asset(floors[i]),b.x,b.y,b.w,b.h,0,1,{0,68.f+300*i,1536,227});
            c.rect(b.x,b.y,b.w,b.h,tint(0x0e2118,b.hit(p)?.33f:.62f));
            c.outline(b.x,b.y,b.w,b.h,b.hit(p)?ivory:gold,b.hit(p)?3:1.5f);
            label(c,std::format(L"{:02}",i+1),{b.x+15,b.y,62,b.h},31,gold);
            label(c,levels()[i].name,{b.x+99,b.y+9,255,45},23,ivory,Left);
            label(c,std::format(L"{} 颗彩珠   ·   {:.0f} px/s",levels()[i].supply,levels()[i].speed),
                    {b.x+100,b.y+50,309,34},15,ivory,Left);
            label(c,std::format(L"最高分   {:06}",best_[i]),{b.x+363,b.y+9,270,b.h-18},17,ivory,Right);
        }
        label(c,L"选择庭院，从第一颗珠子开始挑战",{310,591,700,45},17,dim);
        return;
    }
    bevel(c,{371,210,578,385},tint(0x132f25),gold,12);
    button(c,p,closeBox,L"×",false,false,22);
    const bool won=dialog_==Dialog::Won,lost=dialog_==Dialog::Lost,help=dialog_==Dialog::Guide;
    const auto title=help ? L"玩法指南" : won ? L"神庙守护成功" : lost ? L"彩珠落入骷髅口" : L"游戏暂停";
    label(c,title,{433,232,454,65},30,gold);
    rule(c,427,309,466);
    if (help) {
        label(c,L"左键发射，右键或空格换珠，三颗同色相连就能消除。",{384,325,552,37},16);
        label(c,L"断开的同色珠链会回吸。让它们再次消除，触发连锁。",{384,363,552,37},16);
        label(c,L"穿过缺口再消除，可额外获得 300 分。",{384,402,552,37},16);
        jewel(c,{464,463},1,16,Power::Freeze);jewel(c,{630,463},3,16,Power::Blast);
        label(c,L"冰封 4 秒",{490,443,101,38},16);
        label(c,L"爆炸",{655,443,64,38},16);
        label(c,L"F  流沙减速",{731,443,142,38},16);
        button(c,p,{495,508,329,45},L"知道了",true);
        return;
    }
    label(c,game_.level.name,{399,326,522,36},20,dim);
    label(c,std::format(L"{:06}",game_.score),{397,362,526,76},46,ivory);
    label(c,std::format(L"最佳连锁  {}   ·   已清除  {} / {}",maxChain_,game_.cleared,game_.total),
          {399,439,522,37},18,dim);
    button(c,p,again,L"重新挑战");
    button(c,p,proceed,won?(index_==2?L"再战首关":L"下一关"):lost?L"关卡地图":L"继续游戏",true);
}
} // namespace temple
