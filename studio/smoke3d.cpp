#include "editor.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <fstream>
#include <stdexcept>

namespace studio {
void App::smokeGallery(const fs::path& dir){
    fs::create_directories(dir);
    const auto run=std::to_string(GetTickCount64());
    const auto folder=dir/run;
    fs::create_directories(folder);
    const auto doc=folder/L"暮光石庭"/L"暮光石庭.fuya";
    auto check=[&](bool ok,const char* action){
        if(!ok)throw std::runtime_error(std::string(action)+" / "+utf8(s.message)+" / "+hub.error);
    };
    auto draw=[&](int count){for(int i=0;i<count;++i){current.frame=16.67f;artClock+=.01667f;paint();}};
    check(createProject(Op::Gallery,doc,false),"Create castle");
    check(openProject(doc)&&s.project.scenes.size()==1,"Reopen castle");
    check(s.project.asset("wanderer.glb")&&s.project.asset("fort.glb"),"Imported models");
    check(s.project.space.marks==s.project.scenes[0].space.marks,"Matched cameras");
    setup=0;select3D(0);resetOrbit();check(recallView(0),"Camera");
    revealPanel(Resources);draw(8);paint(dir/"editor.png");
    previewProjectAsset(*this,0);draw(9);paint(dir/"preview.png");
    check(ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup),"Preview opened");
    auto& io=ImGui::GetIO();io.AddKeyEvent(ImGuiKey_Escape,true);draw(2);
    io.AddKeyEvent(ImGuiKey_Escape,false);draw(3);
    check(!ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup),"Preview closed");
    go(Op::Play);draw(4);check(s.running,"Launch");
    for(int i=0;i<88;++i){pad.up=true;tick();}
    pad={};draw(5);paint(dir/"run.png");
    check(s.game.world().space.find(1)&&s.game.world().space.find(1)->pos.z>1,"Hero moves");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::is_regular_file(s.exported),"Export");
    fs::create_directories(dir/"solo");
    fs::copy_file(s.exported,dir/"solo"/"Court.exe",fs::copy_options::overwrite_existing);
    std::ofstream(dir/"run.txt")<<run;
    auto png=home/"assets"/"gallery"/"ground.png";
    auto jpg=folder/"material.jpeg";
    std::ofstream(jpg,std::ios::binary)<<"invalid";
    auto extra=folder/L"院墙.png";
    fs::copy_file(png,extra);
    const auto original=s.project.assets.size();
    importProjectFiles(*this,{extra,jpg});draw(6);paint(dir/"report.png");
    check(s.project.assets.size()==original+1&&library.imports.size()==2,"Partial import report");
}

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
    smokeQuest(dir);
}

void App::smokeQuest(const fs::path& dir){
    auto test=[&](bool ok,const char* caption){if(!ok)throw std::runtime_error(std::string(caption)+" / "+utf8(s.message));};
    auto frames8=[&](int n){for(int i=0;i<n;++i){current.frame=16.67f;artClock+=.01667f;paint();}};
    auto root=dir/("Ruins-"+std::to_string(GetTickCount64()));
    test(s.ruins(root/"Arena"/"Arena.fuya",true),"create adventure");
    defaults();setup=0;frames8(4);
    auto& m=s.project.space;
    spaceAdd(1);m.objects.back().pos={0,-.5f,5};m.objects.back().size={10,1,20};
    spaceAdd(2);m.objects.back().pos={0,.96f,0};
    spaceAdd(9);m.objects.back().pos={0,1.06f,6};
    spaceAdd(3);m.objects.back().pos={0,1,8};s.project.goal=1;
    spaceAdd(4);m.objects.back().pos={0,1.5f,12};
    spaceAdd(11);m.objects.back().pos={3,1,2};m.objects.back().metallic=.48f;
    spaceAdd(10);m.objects.back().pos={-3,1.4f,5};m.objects.back().size={1,2.8f,3};
    test(m.objects.size()==7&&m.objects[2].role==Role3D::Enemy&&m.objects[2].mesh=="guardian.glb","add animated enemy");
    fs::copy_file(root/"Arena"/"assets"/"ranger.glb",root/"visitor.glb");
    test(s.addResource(root/"visitor.glb"),"import standalone GLB");
    go(Op::Bind,int(s.project.assets.size())-1);
    test(m.objects.size()==8&&m.objects.back().mesh=="visitor.glb","instance imported model");
    m.objects.back().pos={3,1,9};m.objects.back().clip="idle";
    go(Op::Save);test(s.open(s.document),"reopen arena");
    test(s.project.space.objects.back().mesh=="visitor.glb"&&s.project.asset("visitor.glb"),"round trip imported GLB");
    defaults();go(Op::Export);test(fs::exists(s.exported),"export arena");
    fs::copy_file(s.exported,dir/"Arena.exe",fs::copy_options::overwrite_existing);
    auto doc=root/"Ruins"/"Ruins.fuya";
    test(s.ruins(doc)&&s.open(doc),"make adventure sample");
    defaults();setup=0;collect=true;messages.clear();logChoice=-1;samples.clear();
    frames8(5);revealPanel(Resources);frames8(6);
    test(tools.catalog.find("ranger.glb")&&tools.catalog.find("guardian.glb"),"catalog glb assets");
    select3D(1);frames8(16);paint(dir/"studio8.png");
    navDebug=true;select3D(3);frames8(4);paint(dir/"navigation8.png");
    navDebug=false;select3D(1);
    go(Op::Play);frames8(5);for(int i=0;i<42;++i)tick();
    test(s.running&&s.game.world().sceneId==1,"adventure title");
    paint(dir/"title8.png");go(Op::Stop);go(Op::PlayHere);frames8(4);
    for(int i=0;i<56;++i)tick();
    auto& w=s.game.world();
    test(w.expedition.paths>0&&w.expedition.player==1&&w.expedition.rigids>=3,"live navigation");
    frames8(5);paint(dir/"play8.png");
    debugPhysics=true;frames8(2);paint(dir/"route8.png");debugPhysics=false;
    bool attackFrame=false;
    for(int i=0;i<360&&s.game.world().expedition.kills<1;++i){
        pad.up=i<49;pad.attack=i>=45;tick();
        if(!attackFrame&&s.game.world().expedition.hitMarker>0){
            frames8(2);paint(dir/"combat8.png");attackFrame=true;
        }
    }
    test(attackFrame&&s.game.world().expedition.kills>0,"first battle");
    go(Op::Pause);go(Op::OneFrame);go(Op::Pause);go(Op::Stop);
    go(Op::Export);test(!s.exported.empty()&&fs::exists(s.exported),"export Ruins");
    fs::copy_file(s.exported,dir/"Ruins.exe",fs::copy_options::overwrite_existing);
    std::ofstream data(dir/"timings8.txt");
    for(auto& v:samples)if(v.gpu.passes&&v.gpu.status==fuya::GpuStatus::Valid)
        data<<v.gpu.frame<<" "<<v.gpu.totalMs<<" "<<v.gpu.spatialMs<<" "<<v.gpu.draws<<" "<<v.gpu.triangles<<"\n";
    smokeHighlands(dir);
}

void App::smokeHighlands(const fs::path& dir){
    auto check=[&](bool ok,const char* text){if(!ok)throw std::runtime_error(std::string(text)+" / "+utf8(s.message));};
    auto draw=[&](int count){for(int i=0;i<count;++i){current.frame=16.67f;artClock+=.01667f;paint();}};
    auto root=dir/("Highlands-"+std::to_string(GetTickCount64()));
    auto path=root/"Vale"/"Vale.fuya";
    check(s.ruins(path,false,true)&&s.open(path),"create valley");
    defaults();setup=0;collect=true;messages.clear();samples.clear();logChoice=-1;
    auto& m=s.project.space;
    draw(4);revealPanel(Resources);select3D(1);draw(12);
    paint(dir/"studio9.png");
    check(c.skinnedInstances()&&c.texturedDraws()&&c.activeLights(),"GPU skin, texture, light");
    std::ofstream logFile(dir/"gpu9.txt");
    logFile<<c.skinnedInstances()<<" skins, "<<c.texturedDraws()<<" textured, "<<c.activeLights()<<" lights\n";
    navDebug=true;select3D(2);orbit.distance=24;orbit.pitch=41;draw(5);paint(dir/"navigation9.png");
    navDebug=false;select3D(0);sculpt=true;
    int k=m.terrain.n*m.terrain.n/2;
    float original=m.terrain.heights[k];
    brush=0;brushSize=5;brushRate=5;
    check(brushTerrain({0,0,0},.06f)&&brushTerrain({0,0,0},.06f),"raise terrain");
    check(m.terrain.heights[k]>original+.5f,"brush strength");
    sculptStroke=false;
    s.undo();check(m.terrain.heights[k]==original,"terrain stroke undo");
    s.undo(true);check(m.terrain.heights[k]>original+.5f,"terrain stroke redo");
    brush=5;check(brushTerrain({0,0,0},.08f),"paint terrain");
    sculptStroke=false;check(m.terrain.paint[k]<255,"surface layer");
    orbit.target={0,0,0};orbit.pitch=49;orbit.yaw=-11;orbit.distance=61;
    draw(5);paint(dir/"terrain9.png");
    spaceAdd(14);check(m.objects.back().role==Role3D::Light,"add light");
    m.objects.back().cone=28;
    check(s.save()&&s.open(path)&&m.terrain.heights[k]>original+.5f&&m.objects.back().cone==28,"save sculpted terrain and light");
    check(s.ruins(root/"Release"/"Vale.fuya",false,true),"create fresh release project");
    defaults();setup=0;draw(4);go(Op::PlayHere);draw(4);pad={};
    for(int i=0;i<67;++i)tick();
    check(s.running&&s.game.world().expedition.paths>0,"active AI");
    draw(4);paint(dir/"play9.png");debugPhysics=true;draw(3);paint(dir/"ai9.png");debugPhysics=false;
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export valley");
    fs::copy_file(s.exported,dir/"Vale.exe",fs::copy_options::overwrite_existing);
    auto adventure=root/"Dawn"/"Dawn.fuya";
    check(s.ruins(adventure,false,true,true)&&s.open(adventure),"create campaign");
    defaults();setup=0;collect=true;samples.clear();messages.clear();
    draw(4);revealPanel(Resources);select3D(1);draw(7);paint(dir/"studio10.png");
    setup=3;selectedLayout=3;draw(5);storyGraph=true;revealPanel(GraphView);draw(5);paint(dir/"story10.png");
    for(auto& o:s.project.space.objects)if(o.name=="铜嵌风纹"){select3D(o.id);break;}
    revealPanel(Materials);draw(5);paint(dir/"materials10.png");
    setup=0;selectedLayout=0;draw(5);go(Op::PlayHere);draw(3);
    for(int i=0;i<40;++i)tick();
    check(s.running&&s.game.world().journal.node==1,"intro");
    for(int i=0;i<3;++i){pad={};pad.interact=true;tick();pad={};tick();}
    check(s.game.world().journal.node==5&&s.game.world().journal.gear==1,"dialogue path");
    pad.save=true;tick();pad={};tick();
    pad.load=true;tick();pad={};tick();
    check(s.game.world().journal.notice=="旅程已恢复","editor restore");
    draw(7);paint(dir/"play10.png");go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export story");
    fs::copy_file(s.exported,dir/"Dawn.exe",fs::copy_options::overwrite_existing);
    auto world=root/"Mist"/"Mist.fuya";
    check(s.ruins(world,false,true,false,true)&&s.open(world),"create frontier");
    defaults();setup=0;selectedLayout=0;messages.clear();draw(5);select3D(0);resetOrbit();draw(6);
    paint(dir/"world11.png");
    select3D(1);orbit.target=s.project.space.find(1)->pos;orbit.pitch=8;orbit.yaw=-145;orbit.distance=3.25f;
    revealPanel(Timeline);draw(7);paint(dir/"motion11.png");
    resetOrbit();go(Op::PlayHere);draw(5);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<108;++i){pad.sprint=true;pad.up=true;tick();if(i%16==0)draw(1);}
    pad={};revealPanel(Monitor);draw(6);paint(dir/"profile11.png");
    check(s.running&&s.game.world().journal.node==2&&stage.streaming().cells>0,"live world view");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export frontier");
    fs::copy_file(s.exported,dir/"Mist.exe",fs::copy_options::overwrite_existing);
    // Script creation from the environment inspector uses this same path.
    s.selection=1;
    check(s.newScript()&&s.play(true),"author persistent Lua module");
    s.game.tick(.02f,{});
    check(s.game.world().entities.front().text=="已探索 1 个分区","authored Lua region counter");
    go(Op::Stop);
    auto landscape=root/"Horizon"/"Horizon.fuya";
    check(s.ruins(landscape,false,true,false,false,true)&&s.open(landscape),"create Horizon");
    defaults();setup=0;selectedLayout=0;messages.clear();select3D(0);resetOrbit();draw(6);
    auto& scene12=s.project.space;
    check(scene12.post.enabled&&scene12.surfaces.size()==3&&scene12.find(1)->footing.enabled,"authoring tools");
    check(s.project.asset("surface-3-orm.png")&&scene12.terrain.span==1024,"Horizon material tiles");
    paint(dir/"world12.png");
    auto masks=scene12.terrain.foliage;
    sculpt=true;brush=6;brushSize=16;floraKind=1;floraPressure=13;sculptStroke=false;
    check(brushTerrain({16,0,-38},.02f),"canopy paint");
    sculptStroke=false;check(masks!=scene12.terrain.foliage,"brush layer");
    library.focusLandscape=true;draw(6);paint(dir/"foliage12.png");
    auto fill=scene12.terrain.foliage;
    check(brushTerrain({16,0,-38},.02f,true),"clear vegetation");sculptStroke=false;
    s.undo();check(scene12.terrain.foliage==fill,"single stroke undo");
    s.undo();check(scene12.terrain.foliage==masks,"restore vegetation");
    sculpt=false;brush=0;
    auto& ranger=*scene12.find(1);
    select3D(1);orbit.target=ranger.pos+V3{0,.18f,0};orbit.pitch=7;orbit.yaw=ranger.rotation.y-135;orbit.distance=ranger.size.y*1.65f;
    showFootIK=true;revealPanel(Timeline);draw(8);paint(dir/"ik12.png");showFootIK=false;
    resetOrbit();select3D(0);revealPanel(Catalog);draw(5);paint(dir/"assets12.png");
    revealPanel(Materials);draw(6);paint(dir/"material12.png");
    go(Op::PlayHere);draw(6);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<119;++i){pad.up=true;pad.sprint=true;tick();if(i%12==0)draw(1);}
    pad={};revealPanel(Monitor);draw(9);paint(dir/"profile12.png");
    check(s.running&&s.game.world().journal.node==2&&stage.streaming().cells>0,"Horizon game");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export Horizon");
    fs::copy_file(s.exported,dir/"Horizon.exe",fs::copy_options::overwrite_existing);
    auto subject=std::find_if(scene12.objects.begin(),scene12.objects.end(),[](auto& o){return o.albedoMap=="surface-1-base.png";});
    check(subject!=scene12.objects.end(),"baked stone material");select3D(subject->id);
    revealPanel(Materials);draw(4);paint(dir/"nodes12.png");
    auto shore=root/"Tides"/"Tides.fuya";
    check(s.ruins(shore,false,true,false,false,false,true)&&s.open(shore),"create Tides");
    defaults();setup=0;selectedLayout=0;messages.clear();select3D(0);resetOrbit();draw(5);
    auto& coast=s.project.space;
    check(coast.weather.enabled&&coast.paging&&coast.marks.size()==6&&coast.surfaces.size()==5,"environment configuration");
    check(recallView(0),"coast view");revealPanel(Materials);draw(6);paint(dir/"world13.png");
    auto stamp=std::find_if(coast.objects.begin(),coast.objects.end(),[](auto& o){return o.liveSurface==4&&o.role==Role3D::Decor;});
    check(stamp!=coast.objects.end(),"live graph on coastal mesh");
    int id=stamp->id;size_t sourceCount=coast.objects.size();
    select3D(id);routeNodes={{-56,0,-100},{-112,0,-124},{-170,0,-60}};
    check(scatterPath(7,1,true)&&group3D.size()==7&&coast.objects.size()==sourceCount+7,"stamp a path");
    check(moveSet({1,2,3},30,.8f,true),"edit group");
    s.undo();s.undo();check(coast.objects.size()==sourceCount,"undo path stroke");
    select3D(id);check(scatterPath(8,0,true,true),"stamp a circle");s.undo();
    check(storeView("测试机位")&&coast.marks.size()==7,"record camera");s.undo();check(coast.marks.size()==6,"undo camera");
    select3D(id);pathMode=true;openSet=true;draw(6);paint(dir/"layout13.png");
    openSet=pathMode=false;routeNodes.clear();draw(3);
    select3D(1);auto* lead=coast.find(1);check(lead&&lead->body.enabled,"body IK");
    orbit.target=lead->pos;orbit.pitch=7;orbit.yaw=lead->rotation.y-147;orbit.distance=lead->size.y*1.53f;
    showBodyIK=true;revealPanel(Timeline);draw(9);paint(dir/"ik13.png");showBodyIK=false;
    resetOrbit();select3D(0);recallView(1);draw(6);paint(dir/"sails13.png");
    recallView(2);draw(5);paint(dir/"beacon13.png");recallView(0);
    go(Op::PlayHere);draw(6);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<146;++i){pad.up=true;pad.sprint=true;tick();if(i%12==0)draw(1);}
    pad={};revealPanel(Monitor);draw(14);paint(dir/"profile13.png");
    check(s.running&&s.game.world().journal.node==2&&stage.streaming().terrainBytes,"Tides game");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export Tides");
    fs::copy_file(s.exported,dir/"Tides.exe",fs::copy_options::overwrite_existing);
    select3D(id);revealPanel(Materials);draw(5);paint(dir/"nodes13.png");
    auto mountain=root/"Wilds"/"Wilds.fuya";
    check(s.ruins(mountain,false,true,false,false,false,false,true)&&s.open(mountain),"create Wilds");
    defaults();setup=0;selectedLayout=0;messages.clear();select3D(0);resetOrbit();draw(5);
    auto& wild=s.project.space;
    check(wild.terrain.endless&&wild.lighting.enabled&&wild.find(1)->matching.enabled&&!wild.prototypes.empty(),"Wilds systems");
    check(recallView(0),"daybreak view");revealPanel(Properties);draw(10);paint(dir/"world14.png");
    check(editPages&&editPages->size()==81,"outside the coast");
    {
        auto& land=wild.terrain;
        auto before=land.height(0,-896);
        sculpt=true;brush=0;brushSize=9;brushRate=12;sculptStroke=false;
        check(brushTerrain({0,before,-896},.06f,false)&&land.height(0,-896)>before&&land.patches.size(),"external brush");
        brush=4;check(brushTerrain({16,before,-896},.06f,false)&&land.trail(132,-96)>0,"external road");
        brush=6;check(brushTerrain({24,before,-896},.06f,false)&&land.patches.find(134,-96)&&land.patches.find(134,-96)->flora>=16,"external grove");
        draw(3);s.undo();sculptStroke=sculpt=false;
        check(!land.patches.size()&&land.height(0,-896)==before,"undo exterior stroke");
    }
    auto guide=std::find_if(wild.objects.begin(),wild.objects.end(),[](auto& o){return o.name=="潮阶 · 引航晶";});
    check(guide!=wild.objects.end()&&guide->prefab.instance,"linked instance");
    int guideId=guide->id;
    select3D(guideId);openPrefab3D=true;draw(7);paint(dir/"prefab14.png");openPrefab3D=false;draw(3);
    select3D(1);auto* hiker=wild.find(1);
    orbit.target=hiker->pos;orbit.pitch=8;orbit.yaw=hiker->rotation.y-151;orbit.distance=hiker->size.y*1.87f;
    showMatch=true;showFootIK=showBodyIK=false;revealPanel(Timeline);draw(18);paint(dir/"match14.png");showMatch=false;
    select3D(0);recallView(2);draw(8);paint(dir/"ridge14.png");recallView(0);
    go(Op::PlayHere);draw(6);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<190;++i){pad.up=true;pad.walk=i<52;pad.sprint=i>=98;tick();if(i%12==0)draw(1);}
    pad={};revealPanel(Monitor);draw(18);paint(dir/"profile14.png");
    check(s.running&&s.game.world().journal.node==2&&stage.streaming().terrainBytes,"Wilds game");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export Wilds");
    fs::copy_file(s.exported,dir/"Wilds.exe",fs::copy_options::overwrite_existing);
    select3D(guideId);revealPanel(Materials);draw(5);paint(dir/"nodes14.png");
    auto pass=root/"Frost"/"Frost.fuya";
    check(s.ruins(pass,false,true,false,false,false,false,false,true)&&s.open(pass),"create Frost");
    defaults();setup=0;selectedLayout=0;messages.clear();select3D(0);resetOrbit();draw(5);
    auto& frost=s.project.space;
    check(frost.coordinates.enabled&&frost.lighting.bounces>=2&&frost.lighting.trace,"Frost features");
    check(recallView(0),"frozen pass");revealPanel(Properties);draw(18);paint(dir/"world15.png");
    auto model=std::find_if(frost.objects.begin(),frost.objects.end(),[](auto& o){return o.mesh=="frost-sanctum.glb";});
    check(model!=frost.objects.end(),"high detail model");
    select3D(model->id);orbit.target=model->pos;orbit.yaw=14;orbit.pitch=7;
    orbit.distance=std::clamp(std::max({model->size.x,model->size.y,model->size.z})*1.22f,7.f,32.f);
    draw(10);paint(dir/"detail15.png");
    select3D(0);recallView(0);revealPanel(GameView);draw(6);paint(dir/"preview15.png");
    go(Op::PlayHere);draw(12);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<240;++i){pad.up=true;pad.sprint=i>=63;tick();if(i%15==0)draw(1);}
    pad={};revealPanel(Monitor);draw(15);paint(dir/"profile15.png");
    check(s.running&&s.game.world().journal.node==2&&s.game.world().space.shifts&&stage.streaming().terrainBytes,"Frost play");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export Frost");
    fs::copy_file(s.exported,dir/"Frost.exe",fs::copy_options::overwrite_existing);
    auto summitPath=root/"Summit"/"Summit.fuya";
    check(s.ruins(summitPath,false,true,false,false,false,false,false,false,true)&&s.open(summitPath),"create Summit");
    defaults();setup=0;selectedLayout=0;messages.clear();select3D(0);resetOrbit();draw(4);
    check(s.project.space.temporal&&s.project.space.virtualGeometry&&s.project.space.virtualTextures,"v14 fields");
    revealPanel(Properties);check(recallView(0),"summit bookmark");draw(18);paint(dir/"world20.png");
    setup=1;draw(5);
    check(gameVisible&&sceneArea.w>190&&gameArea.w>190,"3D dual view");
    paint(dir/"split-3d.png");
    setup=0;draw(5);revealPanel(Properties);
    // Switching from the catalog must reveal the correct tile even if a filter was active.
    library.folder=1;library.filter="not-a-match";
    showProjectAsset(*this,0);draw(4);
    check(library.folder==0&&library.filter==s.project.assets.front().name&&library.index==0,"catalog to Project selection");
    library.filter.clear();draw(3);
    auto* projectPanel=ImGui::FindWindowByName(panels[Resources]);
    check(projectPanel&&projectPanel->DockTabIsVisible,"project tab active");
    auto& input=ImGui::GetIO();
    // Batch and import-history actions change the position of the recipe button.
    // Confirm the actual hovered control before clicking it.
    const auto tileId=ImHashStr("制作贴图",0,projectPanel->ID);
    for(float x=150;x<410;x+=28){
        input.AddMousePosEvent(projectPanel->InnerRect.Min.x+x,projectPanel->InnerRect.Min.y+23);draw(2);
        if(ImGui::GetCurrentContext()->HoveredId==tileId)break;
    }
    check(ImGui::GetCurrentContext()->HoveredId==tileId,"Locate texture action in project toolbar");
    input.AddMouseButtonEvent(0,true);draw(1);input.AddMouseButtonEvent(0,false);draw(6);
    bool recipe=false;
    for(auto* win:ImGui::GetCurrentContext()->Windows)
        if(win->WasActive&&std::string_view(win->Name).find("##recipe")!=std::string_view::npos)recipe=true;
    check(recipe,"Project texture action opens recipe tab");
    paint(dir/"tile-editor.png");revealPanel(Resources);draw(4);
    check(recallView(1),"portrait");draw(14);paint(dir/"portrait20.png");
    check(recallView(3),"granite");draw(22);paint(dir/"detail20.png");
    recallView(0);go(Op::PlayHere);draw(6);pad={};pad.interact=true;tick();pad={};tick();
    for(int i=0;i<160;++i){pad.up=true;pad.sprint=i>35;tick();if(i%15==0)draw(1);}
    pad={};revealPanel(Monitor);draw(18);paint(dir/"profile20.png");
    check(s.running&&s.game.world().journal.node==2&&s.game.world().space.shifts&&stage.streaming().terrainBytes,"Summit play");
    go(Op::Stop);go(Op::Export);
    check(!s.exported.empty()&&fs::exists(s.exported),"export Summit");
    fs::copy_file(s.exported,dir/"Summit.exe",fs::copy_options::overwrite_existing);
    for(auto& v:samples)if(v.gpu.passes&&v.gpu.status==fuya::GpuStatus::Valid)
        logFile<<v.gpu.frame<<" "<<v.gpu.totalMs<<" "<<v.gpu.spatialMs<<" "<<v.gpu.draws<<" "<<v.gpu.triangles<<"\n";
}
}
