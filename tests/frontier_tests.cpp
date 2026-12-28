#include "session.hpp"
#include "frontier_route.hpp"
#include "fuya/stream.hpp"
#include <windows.h>
#include <objbase.h>
#include <iostream>
#include <fstream>
#include <thread>

namespace {
using namespace studio;
void check(bool ok,const std::string& text){if(!ok)throw std::runtime_error(text);}
void verifyPages(const Space& live,const StreamProfile& stats){
    auto view=live.pages;
    check(view&&view->size()==64&&stats.levels[0]&&stats.levels[1]&&stats.levels[2],"missing terrain tiers");
    size_t triangles=0,waves=0;
    for(auto& ptr:*view){
        auto& p=*ptr;
        check(!p.indices.empty()&&p.indices.size()%3==0&&p.water.size()%3==0,"page topology");
        triangles+=p.indices.size()/3;waves+=p.water.size()/3;
        for(auto i:p.water)check(i<p.vertices.size(),"invalid water vertex");
        for(size_t j=0;j<p.indices.size();j+=3){
            auto a=p.vertices.at(p.indices[j]).pos;
            auto b=p.vertices.at(p.indices[j+1]).pos-a;
            auto c=p.vertices.at(p.indices[j+2]).pos-a;
            check(b.z*c.x>b.x*c.z,"reversed surface");
        }
        int border=0;
        for(auto& v:p.vertices){
            int x=int(std::round((v.pos.x+512)/4)),z=int(std::round((v.pos.z+512)/4));
            check(v.pos==live.terrain.point(x,z)&&v.normal.y>0,"lost terrain sample");
            if(x%32==0||z%32==0)++border;
        }
        check(border==128,"missing seam vertices");
    }
    check(triangles<2*256*256&&waves>0&&stats.terrainBytes>0,"no reduction or shore");
    std::cout<<"land "<<triangles<<" triangles, "<<waves<<" water, LOD "<<stats.levels[0]<<"/"
             <<stats.levels[1]<<"/"<<stats.levels[2]<<", payload "<<stats.terrainBytes<<" bytes\n";
}
void run(bool horizon,bool tides=false,bool wilds=false,bool frost=false,bool summit=false){
    auto dir=fs::current_path()/".codex"/"qa"/("open-"+std::to_string(GetTickCount64()));
    Session editor;
    auto file=dir/(summit?"Summit.fuya":frost?"Frost.fuya":wilds?"Wilds.fuya":tides?"Tides.fuya":horizon?"Horizon.fuya":"Mist.fuya");
    if(!editor.ruins(file,false,true,false,!horizon,horizon&&!tides,tides&&!wilds,wilds&&!frost,frost&&!summit,summit))throw std::runtime_error(utf8(editor.message));
    std::string error;
    Project p;
    if(!loadProject(p,file,error))throw std::runtime_error(error);
    check(p.space==editor.project.space&&p.story==editor.project.story,"world serialization");
    auto& m=p.space;
    check(m.frontier.enabled&&!m.find(1)->tracks.empty(),"missing world / layers");
    m.frontier.radius=6;check(!saveProject(p,file,error),"unbounded streaming radius");m.frontier.radius=2;
    if(horizon){
        check(m.post.enabled&&m.surfaces.size()==(tides?5:3)&&m.find(1)->footing.enabled&&m.terrain.span==1024,"tools");
        auto& mask=m.terrain.foliage;auto oldMask=mask;
        mask.pop_back();check(!saveProject(p,file,error),"partial coverage mask");mask=oldMask;
        mask[0]=95;check(!saveProject(p,file,error),"unknown biome");mask=oldMask;
        m.post.bloom=42;check(!saveProject(p,file,error),"invalid bloom");m.post=editor.project.space.post;
        Space patch;patch.frontier.enabled=true;patch.frontier.density=0;
        patch.terrain.n=33;patch.terrain.span=128;patch.terrain.heights.resize(1089);patch.terrain.paint.resize(1089);
        patch.terrain.foliage.assign(1089,31);previewRegion(patch,{});
        auto initial=patch.scenery;check(initial&&initial->size()>500,"density override");
        patch.terrain.foliage.assign(1089,1);previewRegion(patch,{});check(patch.scenery->empty(),"erase vegetation");
        patch.terrain.foliage.assign(1089,31);previewRegion(patch,{});check(*initial==*patch.scenery,"stable brush");
        patch.frontier.density=22;patch.terrain.foliage.clear();previewRegion(patch,{});initial=patch.scenery;
        patch.terrain.foliage.assign(1089,0);patch.terrain.foliage[0]=1;previewRegion(patch,{});
        auto eastHalf=[](const auto& v){std::vector<V3> result;for(auto& o:v)if(o.pos.x>0)result.push_back(o.pos);return result;};
        check(eastHalf(*initial)==eastHalf(*patch.scenery),"unrelated foliage unchanged");
    }
    if(wilds){
        check(m.lighting.enabled&&m.terrain.endless&&m.find(1)->matching.enabled&&!m.prototypes.empty(),"wild authoring data");
        check(m.find(1)->pos.z< -m.terrain.span*.5f,"start outside core");
        auto edits=std::make_shared<WildLayer::Grid>();
        auto& field=m.terrain;
        (*edits)[{-50,-51}]={16.5f,173,64,true};field.patches.data=edits;
        auto raised=field.point(-50,-51);
        check(raised.y==16.5f&&field.height(raised.x,raised.z)==16.5f&&field.trail(-50,-51)==173,"signed overrides");
        auto sample=dir/"mountains.fuya";
        check(saveProject(p,sample,error),"save signed overrides");
        Project painted;
        check(loadProject(painted,sample,error)&&painted.space.terrain==field,"restore signed brush edits");
        (*edits)[{0,0}]={};check(!saveProject(p,sample,error),"edits in core");field.patches={};
        Dynamics pathfinder;
        check(pathfinder.build(m,error),"outer nav build");
        auto route=pathfinder.path({0,20,-896},{0,17,-810},.5f);
        check(!route.empty()&&std::abs(route.back().z+810)<4,"outer nav");
        m.terrain.rings=15;check(!saveProject(p,file,error),"ring count");m.terrain.rings=4;
        m.lighting.cascades=6;check(!saveProject(p,file,error),"cascade bounds");m.lighting=editor.project.space.lighting;
        m.find(1)->matching.cadence=-1;check(!saveProject(p,file,error),"negative search rate");m.find(1)->matching.cadence=12;
        m.terrain.trailPins[0].y=900;check(!saveProject(p,file,error),"invalid grade");m.terrain.trailPins[0].y=22;
    }else if(tides){
        check((summit?m.marks.size()>=6:m.marks.size()==6)&&m.weather.enabled&&m.paging&&m.find(1)->body.source=="mentor.glb","coast settings");
        Space edit;edit.terrain=m.terrain;edit.frontier=m.frontier;edit.paging=true;
        previewRegion(edit,{});auto snapshot=edit.pages;Terrain before=edit.terrain;
        edit.terrain.heights[32*257+32]+=1;
        previewRegion(edit,{},&before,true);
        int dirty=0;
        for(size_t index=0;index<snapshot->size();++index)dirty+=snapshot->at(index)!=edit.pages->at(index);
        check(dirty==4,"only four neighbours changed on a corner brush");
        before=edit.terrain;snapshot=edit.pages;edit.terrain.foliage.clear();
        previewRegion(edit,{},&before,true);check(*edit.pages==*snapshot,"foliage must not re-upload terrain");
        edit.frontier.lake=false;previewRegion(edit,{},&before,true);
        for(auto& page:*edit.pages)check(page->water.empty(),"stale water on toggling lake");
        auto& rig=m.find(1)->body;rig.source="missing.glb";check(!saveProject(p,file,error),"donor");rig.source="mentor.glb";
        m.find(1)->liveSurface=15;check(!saveProject(p,file,error),"dangling graph");m.find(1)->liveSurface=0;
        m.weather.wind=9;check(!saveProject(p,file,error),"wind range");m.weather=editor.project.space.weather;
        m.pageRange=9;check(!saveProject(p,file,error),"page radius");m.pageRange=96;
        m.marks.front().camera.distance=9000;check(!saveProject(p,file,error),"camera range");m.marks=editor.project.space.marks;
    }
    auto& event=m.find(1)->tracks.front().events.front();
    auto old=event;event={.5f,3,"missing.wav"};check(!saveProject(p,file,error),"missing event audio");event=old;
    Game g;g.saveFolder(dir/"saves");
    if(!g.start(p,error,true))throw std::runtime_error(error);
    auto& live=g.world().space;
    if(summit)check(live.temporal&&live.virtualGeometry&&live.virtualTextures&&live.closeFocus&&m.marks.size()>=5,"summit rendering");
    if(frost){
        check(live.coordinates.enabled&&live.lighting.trace&&live.lighting.bounces>=2,"geodetic level");
        check(live.shifts==1&&live.terrain.offsetZ==-896&&std::abs(live.find(1)->pos.z)<1,"localised spawn");
        auto pos=live.absolute(live.find(1)->pos);
        check(pos.x==8712345678.125&&pos.z==-4532110772.875,"double anchor");
        auto next=live.local({pos.x+.001,pos.y,pos.z+.001});
        check(std::abs(next.x-.001)<2e-6&&std::abs(next.z-.001)<2e-6,"millimetre offset");
        auto& co=m.coordinates;
        co.threshold=65;check(!saveProject(p,file,error),"bad origin radius");co.threshold=256;
        m.lighting.bounces=5;check(!saveProject(p,file,error),"too many bounces");m.lighting=editor.project.space.lighting;
        {
            auto edited=p;
            auto& scene=edited.space;
            scene.camera.follow=false;
            scene.camera.target={0,3,-872};
            Object3D platform;
            platform.id=scene.nextId();platform.role=Role3D::Mover;
            platform.name="Origin test";platform.pos={26,8,-866};
            scene.objects.push_back(platform);
            Game reloaded;
            if(!reloaded.start(edited,error,true)||!reloaded.reload(edited,error))throw std::runtime_error(error);
            auto& frame=reloaded.world().space;
            check(frame.design(frame.camera.target)==scene.camera.target&&
                  frame.find(platform.id)&&frame.design(frame.find(platform.id)->pos)==platform.pos,
                  "hot reload translated fixed camera or platform twice");
        }
        auto outer=m.terrain;
        outer.offsetX=80234560.;outer.offsetZ=-69123456.;
        for(int i=-6;i<6;++i)for(int j=-6;j<6;++j){
            auto v=outer.point(int(outer.gridX(0))+i,int(outer.gridZ(0))+j);
            check(outer.height(v.x,v.z)==v.y&&std::abs(v.x)<30&&std::abs(v.z)<30,"far terrain");
        }
    }
    check(live.objects.size()<m.objects.size(),"defer region props");
    SceneStream pages;pages.reset(p);
    auto visit=[&](V3 pos){
        auto local=pos-V3{float(live.terrain.offsetX),0,float(live.terrain.offsetZ)};
        for(int i=0;i<1200;++i){
            auto& view=pages.view(p,p,live,local);
            if(wilds&&i==0){
                auto page=[&](float v){return int(std::floor((v+m.terrain.span*.5f)/(32*m.terrain.step())));};
                check(live.pages&&std::any_of(live.pages->begin(),live.pages->end(),[&](const auto& patch){
                    return patch->x==page(pos.x)&&patch->z==page(pos.z);
                }),"ground missing on landing frame");
            }
            if(!pages.profile().streaming)return &view;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("async region timeout");
    };
    auto* v=visit({-130,0,-36});
    check(v->asset("clan0.png")&&v->asset("clan0.png")->decoded&&!v->asset("clan1.png"),"cold cell texture");
    auto first=live.scenery;
    auto stat=pages.profile();check(stat.cells==25&&stat.instances>150&&stat.built==25,"fixed page budget");
    if(wilds){
        check(live.pages&&live.pages->size()==81,"bounded tile window");
        visit({-15232,0,18944});
        check(pages.profile().cellX==-476&&pages.profile().cellZ==592&&live.pages->size()==81,"distant signed coordinates");
        auto distantPages=live.pages;auto woods=live.scenery;
        visit({-15104,0,18944});
        auto count=0;
        for(auto& tile:*live.pages)count+=std::find(distantPages->begin(),distantPages->end(),tile)!=distantPages->end();
        check(count>=45,"rolling cache residency "+std::to_string(count));
        visit({-15232,0,18944});
        check(*woods==*live.scenery,"deterministic forests");
        for(size_t i=0;i<distantPages->size();++i){
            auto& a=*distantPages->at(i);auto& b=*live.pages->at(i);
            check(a.vertices.size()==b.vertices.size()&&a.indices==b.indices,"deterministic page");
            for(size_t vtx=0;vtx<a.vertices.size();++vtx){
                auto& vertex=a.vertices[vtx];
                check(vertex.pos==b.vertices[vtx].pos&&vertex.normal==b.vertices[vtx].normal&&
                    vertex.pos.y==live.terrain.height(vertex.pos.x,vertex.pos.z),"heightfield agreement");
            }
        }
        std::cout<<"WILD distant "<<distantPages->size()<<" pages, "<<count<<" reused, "<<woods->size()<<" props\n";
        visit({-130,0,-36});
        stat=pages.profile();
    }else if(tides)verifyPages(live,stat);
    else check(!live.pages&&!stat.terrainBytes,"legacy paging");
    visit({-123,0,-36});check(pages.profile().built==stat.built+5&&pages.profile().retired==stat.retired+5,"edge reuse");
    pages.view(p,p,live,{0,0,0}); // Obsolete request before it publishes.
    v=visit({127,0,34});
    if(tides)check(pages.profile().terrainOut&&pages.profile().terrainReused,"land retirement and reuse");
    check(v->asset("clan1.png")&&!v->asset("clan0.png")&&pages.profile().cellDrops>0,"evict far texture");
    visit({m.terrain.span*.5f-1,0,m.terrain.span*.5f-1});check(pages.profile().cells==(wilds?25:9),"finite world boundary");
    visit({-130,0,-36});check(*live.scenery==*first,"stable regeneration");
    g.tick(.02f,{.interact=true});g.tick(.02f,{});
    check(g.world().journal.node==2,"opening");
    auto initial=g.world().entities.front().text;
    check(initial.find(wilds?"1 / 13":horizon?"1 / 11":"1 / 7")!=std::string::npos,"Lua logbook: "+initial);
    auto strike=live.absolute(g.world().journal.target);
    bool sprint=false;
    for(int t=0;t<(wilds?2500:1600);++t){
        g.tick(1.f/120,{.left=!wilds,.up=wilds,.sprint=true});
        auto& o=*live.find(1);sprint|=o.motion==Motion3D::Sprint;
        if(t%15==0)pages.view(p,p,live,o.pos);
        check(g.world().sceneId==2&&o.pos.y>m.fall,"continuous physics");
        if(wilds?live.design(o.pos).z> (frost?-618:-660):o.pos.x< -119)break;
    }
    auto here=live.design(live.find(1)->pos);
    if(frost){
        check(live.shifts>=2&&std::abs(live.find(1)->pos.z)<48,"shift while running");
        check(strike==live.absolute(g.world().journal.target),"boss strike moved at origin change");
    }
    check((wilds?here.z> -664&&here.z< -512:here.x< -116)&&sprint,"crossed four cells in one scene");
    check(g.world().entities.front().text.find(wilds?"2 / 13":horizon?"2 / 11":"2 / 7")!=std::string::npos,"second landmark");
    if(!g.saveSlot(dir/"trip.sav",error))throw std::runtime_error(error);
    Game fresh;check(fresh.start(p,error),"restart");if(!fresh.loadSlot(dir/"trip.sav",error))throw std::runtime_error(error);
    auto& restored=fresh.world().space;
    check(restored.absolute(restored.find(1)->pos)==live.absolute(live.find(1)->pos)&&
          restored.shifts==live.shifts,"restored global position and epoch");
    if(frost){
        std::ifstream input(dir/"trip.sav",std::ios::binary);
        std::string header;
        std::getline(input,header);
        std::string body((std::istreambuf_iterator<char>(input)),{});
        auto end=body.find('\n',body.find('\n')+1);
        auto start=body.rfind(' ',end)+1;
        body.replace(start,end-start,"-1");
        unsigned checksum=2166136261u;
        for(unsigned char ch:body)checksum=(checksum^ch)*16777619u;
        std::ofstream(dir/"bad-origin.sav",std::ios::binary)<<"FUYA-SAVE-3 "<<checksum<<'\n'<<body;
        check(!fresh.loadSlot(dir/"bad-origin.sav",error)&&fresh.world().space.shifts==live.shifts,
              "negative origin serial accepted or running world changed");
    }
    fresh.tick(.01f,{});
    check(fresh.world().entities.front().text.find(wilds?"2 / 13":horizon?"2 / 11":"2 / 7")!=std::string::npos,"persistent Lua exploration");
    survey_qa::Route trip;
    Game flight;if(!flight.start(p,error))throw std::runtime_error(error);
    flight.saveFolder(dir/"journey");
    int last=-1;
    int shifts=0;
    WorldPoint prior{};
    while(!trip.end){
        auto input=trip.next(flight.world());
        flight.tick(1/120.f,input);input.lookX=0;flight.tick(1/120.f,input);
        check(flight.error().empty(),flight.error());
        auto& frame=flight.world();
        if(frost&&frame.sceneId==2){
            auto hero=frame.space.find(1)->pos;
            auto wp=frame.space.absolute(hero);
            if(shifts)check(std::hypot(prior.x-wp.x,prior.z-wp.z)<1,"discontinuous world motion");
            check(std::max(std::abs(hero.x),std::abs(hero.z))<256.f,"unbounded local coordinates");
            prior=wp;shifts=int(frame.space.shifts);
        }
        if(frame.sceneId==2&&(last!=trip.leg||trip.frame%600==0)){
            last=trip.leg;auto pos=frame.space.design(frame.space.find(1)->pos);
            std::cout<<"Leg "<<trip.leg<<" t="<<trip.frame<<" pos="<<pos.x<<","<<pos.z<<" stamps="<<frame.score
                     <<" hp="<<frame.lives<<" kills="<<frame.expedition.kills<<" "<<frame.entities.front().text<<std::endl;
        }
    }
    if(frost){
        check(shifts>=8,"not enough origin shifts");
        std::cout<<"FROST ORIGIN "<<shifts<<" shifts in one journey\n";
    }
    check(flight.world().sceneId==4&&flight.world().totalScore==3,"full survey ending");
    Game restart;check(restart.start(p,error),"restart after ending");
    restart.saveFolder(dir/"journey");restart.tick(.016f,{.resume=true});restart.tick(.016f,{});
    check(restart.world().sceneId==2&&restart.world().entities.at(0).text.find(wilds?"13 / 13":horizon?"11 / 11":"7 / 7")!=std::string::npos,"all landmarks");
    check(!restart.world().space.find(p.story.boss)->visible,"do not replay the defeated boss on restore");
    auto stat2=pages.profile();
    std::cout<<"OPEN OK "<<stat2.built<<" loaded "<<stat2.retired<<" retired, "
             <<stat2.cellImports<<" decoded "<<stat2.cellDrops<<" released, x="<<here.x<<"\n";
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{run(true,true,true,true,true);run(true,true,true,true);run(true,true,true);run(true,true);run(true);run(false);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
    CoUninitialize();
}
