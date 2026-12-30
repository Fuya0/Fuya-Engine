#include "editor.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstring>
#include <stdexcept>
#include <cmath>
#include <format>

#include <iomanip>
#include <fstream>
#include <sstream>

namespace studio {

// Replay a user-supplied authoring session. This path drives the real drag
// sources, drop targets and graph ports; it never installs compiled game rules.
// Only the initially empty, newly created project can be written.
void App::composeProject(const fs::path& source){
    const auto output=source.parent_path()/source.stem();
    auto document=output/(source.stem().wstring()+L".fuya");
    auto qa=fs::current_path()/".codex"/"qa";
    fs::create_directories(qa);
    std::ofstream log(qa/"authoring.txt");
    std::ifstream input(source);
    int line=0;
    auto check=[&](bool ok,std::string why){
        if(ok)return;
        paint(qa/"failed.png");
        throw std::runtime_error(std::to_string(line)+" / "+why+" / "+utf8(s.message)+" / "+hub.error);
    };
    if(!input||fs::exists(output))throw std::runtime_error("Choose an input file with a new project name");
    auto frame=[&](int count=1){while(count-->0){current.frame=16.67f;paint();}};
    auto center=[](Box b){return Vec2{b.x+.5f*b.w,b.y+.5f*b.h};};
    auto mouseEvent=[&](Vec2 pos,int button=-1){
        auto& io=ImGui::GetIO();
        io.AddMousePosEvent(pos.x,pos.y);
        if(button>=0)io.AddMouseButtonEvent(0,button!=0);
        frame();
    };
    auto performDrag=[&](Vec2 a,Vec2 b){
        mouseEvent(a);mouseEvent(a,1);
        mouseEvent({a.x+(b.x-a.x)*.45f,a.y+(b.y-a.y)*.45f});
        mouseEvent(b);mouseEvent(b);mouseEvent(b,0);frame();
    };
    auto& p=s.project;
    bool created=false,space=false,debugTrial=false,soilTrial=false;
    int timeTrial=0;
    std::map<std::string,int> objects;
    int host=0,slot=-1,nodeCount=0,wireCount=0,drops=0;
    auto modules=[&](int id)->std::vector<Component>&{
        return space?p.space.find(id)->behaviors:p.find(id)->behaviors;
    };
    auto idOf=[&](const std::string& name){
        if(name=="self")return 0;
        if(name=="other")return -1;
        check(objects.contains(name),"Unknown object "+name);
        return objects.at(name);
    };
    auto lookup=[&](const auto& names,const std::string& name){
        auto it=std::find(std::begin(names),std::end(names),name);
        check(it!=std::end(names),"Unknown command "+name);return int(it-std::begin(names));
    };
    std::string row;
    while(std::getline(input,row)){
        if(++line>8192)throw std::runtime_error("Authoring file too long");
        if(line==1&&row.starts_with("\xef\xbb\xbf"))row.erase(0,3);
        std::istringstream fields(row);
        std::string cmd;
        if(!(fields>>cmd)||cmd.front()=='#')continue;
        if(cmd=="new"){
            std::string dim;fields>>dim;
            check(!created&&(dim=="2D"||dim=="3D"),"Expected new 2D or new 3D");
            space=dim=="3D";
            check(createProject(space?Op::NewSpace:Op::New,document,false),"Cannot create project");
            check(p.entities.empty()&&p.space.objects.empty()&&p.assets.empty(),"Not empty");
            log<<"blank "<<dim<<" | objects=0 assets=0"<<std::endl;
            created=true;
            frame(5);paint(qa/"blank.png");continue;
        }
        check(created,"Start with new");
        auto& m=p.space;
        if(cmd=="wav"||cmd=="lua"){
            std::string name;fields>>std::quoted(name);
            const auto file=fs::path(wide(name));
            check(file==file.filename()&&file.extension()==(cmd=="lua"?".lua":".wav"),"Expected a local script or sound");
            check(s.addResource(source.parent_path()/file)&&p.asset(name),"Resource import failed");
            log<<"import "<<name<<std::endl;
        }else if(cmd=="field"){
            float span=0;int n=0;fields>>span>>n;
            check(space&&makeTestTerrain(span,n),"Terrain creation");
            soilTrial=true;frame(4);
            log<<"field n="<<m.terrain.n<<" cell="<<m.terrain.step()<<std::endl;
        }else if(cmd=="paintMud"){
            float x=0,z=0,radius=0;fields>>x>>z>>radius;
            check(focusTerrainBrush(MudPaint,x,z,radius),"Mud brush focus");
            frame(5);
            auto before=m.terrain.mud;
            auto from=center(sceneArea),to=from;to.x+=.08f*sceneArea.w;
            performDrag(from,to);
            const auto after=m.terrain.mud;
            check(before!=after,"Mouse stroke missed terrain");
            paint(qa/"brush.png");
            s.undo();check(m.terrain.mud==before,"Mud did not undo in one step");
            s.undo(true);check(m.terrain.mud==after,"Mud redo mismatch");
            log<<"mouse: paint + undo + redo OK"<<std::endl;
        }else if(cmd=="stamp"){
            std::string name;int mode=0;float x=0,z=0,r=0,value=0,yaw=0;
            fields>>std::quoted(name)>>mode>>x>>z>>r>>value>>yaw;
            int id=terrainStamp(mode,x,z,r,value,yaw);
            check(id>=0,"Terrain brush stamp "+name);
            if(id>0){
                check(objects.emplace(name,id).second,"Duplicate stamp name");
                host=id;m.find(id)->name=name;
            }
            if(mode==RiverCut){
                check(m.terrain.height(x,z)<0,"River channel failed");
                if(riverWater)check(std::any_of(m.objects.begin(),m.objects.end(),[](const auto& o){
                    return !o.behaviors.empty()&&o.behaviors.front().value("river")!=0;
                }),"No river trigger");
            }
            log<<"stamp "<<mode<<" at "<<x<<","<<z<<" object="<<id<<std::endl;
        }else if(cmd=="camera"){
            auto& cam=m.camera;
            fields>>cam.target.x>>cam.target.y>>cam.target.z>>cam.yaw>>cam.pitch>>cam.distance>>cam.fov>>m.theme;
            cam.follow=false;m.post.enabled=true;lastScene3D=-1;
        }else if(cmd=="obj"){
            std::string shape;
            Object3D o;
            fields>>std::quoted(o.name)>>shape>>o.pos.x>>o.pos.y>>o.pos.z
                  >>o.size.x>>o.size.y>>o.size.z>>o.rotation.x>>o.rotation.y>>o.rotation.z
                  >>std::hex>>o.color>>std::dec>>o.glow>>o.metallic>>o.roughness;
            constexpr std::string_view names[]{"box","sphere","cylinder","crystal","ring","model","pyramid","pilot"};
            o.shape=Mesh3D(lookup(names,shape));o.id=space?m.nextId():int(objects.size())+1;
            check(bool(fields)&&!o.name.empty()&&objects.emplace(o.name,o.id).second&&o.id<=1024,"Invalid placement");
            if(space)m.objects.push_back(o);
            else{
                auto& e=p.entities.emplace_back();e.id=o.id;e.name=o.name;e.x=o.pos.x;e.y=o.pos.y;
                e.w=o.size.x;e.h=o.size.y;e.color=o.color;e.angle=o.rotation.z;
                e.shape=o.shape==Mesh3D::Sphere?Shape::Ball:Shape::Box;
            }
        }else if(cmd=="component"){
            std::string name,kind,channel;
            fields>>std::quoted(name)>>kind>>std::quoted(channel);
            host=idOf(name);check(host>0&&fields,"Invalid component owner");
            const auto* descriptor=findComponent(kind);
            check(descriptor!=nullptr,"Unknown component "+kind);
            int selected=int(descriptor->kind);
            logicVisible=false;
            componentOpen=true;componentOwner=host;componentSpatial=space;
            if(space)object3D=host;else s.selection=host;
            frame(3);
            auto old=modules(host).size();
            auto tile=componentTile[selected];
            check(tile.w>0&&componentDrop.w>0,"Cannot see component panel");
            performDrag(center(tile),center(componentDrop));
            auto& list=modules(host);
            check(list.size()>old&&int(list.back().kind)==selected,"Component drag failed "+kind);
            ++drops;slot=int(list.size())-1;
            // Preserve the ray suspension in older authoring files lacking the explicit option.
            if(kind=="vehicle"){
                for(auto* key:{"fullWheel","towCamera","drivetrain","damage"})list.back().params[key]=0;
            }
            if(kind=="script"){
                const auto* asset=p.asset(channel);
                check(asset&&asset->kind==Kind::Lua,"Missing Lua resource");
                list.back().script=channel;
            }else list.back().channel=channel;
            std::string key;
            while(fields>>key){
                if(key=="targetName"&&kind=="joint"){
                    std::string other;fields>>std::quoted(other);
                    int target=idOf(other);check(target>0&&target!=host,"Invalid joint target");
                    list.back().params["target"]=target;continue;
                }
                double number{};
                check(bool(fields>>number)&&list.back().params.contains(key),"Unknown parameter "+key);
                list.back().params[key]=number;
            }
            fields.clear();
            std::string reason;bool valid=validateComponents(list,reason,space?3:2);
            check(valid,reason);
            log<<"drop "<<name<<" / "<<kind<<std::endl;
            if(list.back().kind==ComponentKind::Logic){
                componentOpen=false;openLogic(space,host,slot);frame(3);
            }
        }else if(cmd=="hull"){
            check(slot>=0&&modules(host)[slot].kind==ComponentKind::Collider,"Select a collider first");
            auto& shape=modules(host)[slot];shape.hull.clear();
            HullPoint v;
            while(fields>>v.x){check(bool(fields>>v.y>>v.z),"Incomplete hull point");shape.hull.push_back(v);}
            fields.clear();
            std::string reason;
            check(validateComponents(modules(host),reason,space?3:2),"Invalid hull "+reason);
            log<<"convex hull vertices="<<shape.hull.size()<<std::endl;
        }else if(cmd=="anchor"){
            check(space&&slot>=0&&modules(host)[slot].kind==ComponentKind::Joint,"Select a joint first");
            const auto old=modules(host)[slot];const auto cam=p.space.camera;
            editConstraint(host,slot);frame(5);paint(qa/"anchor.png");
            auto handle=jointAnchor;
            check(handle.w>0&&handle.h>0,"Missing scene handle");
            Vec2 from=center(handle),to=from;to.x+=32;to.y-=12;
            performDrag(from,to);
            auto changed=modules(host)[slot];
            check(old!=changed,"Anchor drag did not change local coordinates");
            paint(qa/"anchor-moved.png");
            s.undo();jointSlot=-1;frame(3);
            check(old==modules(host)[slot],"Anchor undo failed");
            p.space.camera=cam;lastScene3D=-1;
            log<<"anchor drag + undo "<<host<<" slot="<<slot<<std::endl;
        }else if(cmd=="rewind"){
            std::string driver;fields>>std::quoted(driver);timeTrial=idOf(driver);
        }else if(cmd=="copy"){
            std::string dest,from;fields>>std::quoted(dest)>>std::quoted(from);
            int id=idOf(dest),origin=idOf(from);
            check(id>0&&origin>0&&modules(id).empty(),"Expected an empty component stack");
            s.mark("复制组件");modules(id)=modules(origin);
        }else if(cmd=="function"||cmd=="select"){
            std::string name;fields>>std::quoted(name);
            check(logicVisible&&(cmd=="function"?addLogicFunction(name):selectLogicFunction(name)),"Invalid subgraph "+name);
            log<<cmd<<" "<<name<<std::endl;frame(3);
        }else if(cmd=="break"){
            int index;fields>>index;
            auto* graph=currentLogicGraph();
            check(graph&&graph->find(index),"Unknown breakpoint");
            graph->find(index)->breakpoint=true;debugTrial=true;
        }else if(cmd=="node"){
            check(logicVisible&&slot>=0,"Select a graph first");
            std::string op,caption,dest;
            float x{},y{},number{},a{},b{},zValue{};
            fields>>op>>x>>y>>std::quoted(caption)>>number>>std::quoted(dest)>>a>>b>>zValue;
            const auto* descriptor=findLogic(op);
            check(descriptor!=nullptr,"Unknown node "+op);
            int choice=int(descriptor->op);int target=idOf(dest);
            check(bool(fields),"Invalid node property");
            check(currentLogicGraph()!=nullptr,"No active graph");
            auto& graph=*currentLogicGraph();
            size_t n=graph.nodes.size();
            revealLogicOp(choice);frame(3);
            auto box=logicPalette(choice);
            check(box.w>0,"Outside palette "+op);
            Vec2 pos{logicCanvas.x+x,logicCanvas.y+y};
            check(logicCanvas.hit(pos),"Outside canvas");
            performDrag(center(box),pos);
            check(graph.nodes.size()==n+1&&int(graph.nodes.back().op)==choice,"Node drag failed "+op);
            auto& node=graph.nodes.back();
            node.value=number;node.text=caption;node.target=target;node.a=a;node.b=b;node.c=zValue;
            if(fields>>std::quoted(node.input)){
                if(node.op==LogicOp::PointImpulse)fields>>node.px>>node.py>>node.pz;
            }else fields.clear();
            ++nodeCount;log<<"node "<<node.id<<" "<<op<<std::endl;
        }else if(cmd=="wire"){
            int a{},alt{},b{};fields>>a>>alt>>b;
            check(logicVisible&&a>0&&b>0&&logicNodeBox(a).w>0&&logicNodeBox(b).w>0,"Unknown node");
            performDrag(logicPin(a,alt?2:1),logicPin(b,0));
            auto* n=currentLogicGraph()->find(a);
            check(n&&(alt?n->other:n->next)==b,"Port drag failed "+row);
            ++wireCount;log<<row<<std::endl;
        }else if(cmd=="snapshot"){
            if(logicVisible)logicFitNext=true;
            frame(3);paint(qa/("step-"+std::to_string(line)+".png"));
        }else check(false,"Unknown authoring command "+cmd);
        check(!fields.fail(),"Invalid authoring command");
    }
    check(created&&!objects.empty(),"No objects");
    componentOpen=logicVisible=sculpt=false;
    if(space){object3D=host;lastScene3D=-1;}
    frame(3);go(Op::Save);frame(2);
    check(!s.failed,"Save failed");paint(qa/"scene.png");
    auto toolbarClick=[&](Box box){
        check(box.w>0&&box.h>0,"Toolbar item missing");
        const auto pos=center(box);mouseEvent(pos);mouseEvent(pos,1);mouseEvent(pos,0);frame(2);
    };
    toolbarClick(playButton);check(s.running,"Play failed");frame(2);
    if(debugTrial){
        for(int t=0;t<120&&!s.paused;++t)tick();
        check(s.paused&&s.game.logicPaused(),"Breakpoint skipped");
        const auto pausedAt=s.game.world().time;
        auto report=[&](){
            auto& trace=s.game.world().logicTrace;
            log<<"break "<<trace.function<<" node="<<trace.node<<" arg="<<trace.argument
               <<" stack="<<trace.stack.size()<<" time="<<s.game.world().time<<std::endl;
        };
        report();frame(4);paint(qa/"break.png");
        go(Op::OneFrame);frame(3);
        check(s.paused&&s.game.logicPaused()&&pausedAt==s.game.world().time,"Single step advanced time");
        report();paint(qa/"step.png");go(Op::Pause);
        logicVisible=false;
    }
    if(timeTrial){
        pad.up=true;
        for(int i=0;i<310;++i)tick();
        pad={};const auto mark=s.game.history();
        check(mark.available&&mark.last==310,"Missing physics history");
        const auto end=*s.game.world().space.find(timeTrial);
        const auto ground=s.game.world().space.terrain;
        if(soilTrial){
            check(end.drive.initialized&&!ground.rut.empty()&&ground.heights!=p.space.terrain.heights,"No tire deformation");
            log<<"max rut (mm) "<<1000.f * *std::max_element(ground.rut.begin(),ground.rut.end())<<std::endl;
        }
        const auto variables=s.game.world().variables;
        const auto paths=s.game.world().space.cables;
        auto waitForReplay=[&](){
            for(int i=0;i<240&&s.game.history().pending>=0;i++)frame();
            check(s.game.history().pending<0,"Timed out restoring script state");
        };
        go(Op::Pause);debugPhysics=true;frame(5);
        check(timelineBack.w>0&&scrubPhysics.w>0,"Missing physics timeline");
        toolbarClick(timelineBack);waitForReplay();check(s.game.history().cursor==309,"Previous frame click");
        auto from=center(scrubPhysics),to=from;to.x-=scrubPhysics.w*.19f;
        performDrag(from,to);frame(2);waitForReplay();
        const auto at=s.game.history().cursor;
        check(at>=65&&at<=145&&s.paused,"Timeline drag missed");
        if(soilTrial)check(ground!=s.game.world().space.terrain,"Rewind left future ruts");
        paint(qa/"rewind.png");
        seekPhysics(mark.last);waitForReplay();
        check(*s.game.world().space.find(timeTrial)==end,"Suspension or body did not restore");
        seekPhysics(at);waitForReplay();
        go(Op::Pause);pad.up=true;
        for(int i=at;i<mark.last;++i)tick();
        check(*s.game.world().space.find(timeTrial)==end&&s.game.world().variables==variables&&
              s.game.world().space.cables==paths,"Vehicle, ropes or script state changed after replay");
        if(soilTrial){
            check(s.game.world().space.terrain==ground,"Soil replay mismatch");
            check(s.compareDrive(timeTrial),"Cannot compare differential");
            while(s.comparison&&s.comparison->trials[0])s.advanceComparison();
            check(s.comparison&&s.comparison->frame==size_t(mark.last),"A/B playback stopped");
            for(auto& result:s.comparison->values)
                log<<"travel="<<result.distance<<" slip="<<result.slip<<" rut="<<result.rut<<std::endl;
            check(s.game.world().space.terrain==ground&&*s.game.world().space.find(timeTrial)==end,"Comparison modified live state");
            frame(2);paint(qa/"comparison.png");
        }
        if(mark.limit)log<<"Lua replay verified variables="<<variables.size()<<" cables="<<paths.size()<<std::endl;
        seekPhysics(at);waitForReplay();go(Op::Pause);pad={};pad.action=true;
        for(int i=0;i<80;++i)tick();
        pad={};go(Op::Pause);
        auto forked=s.game.history();
        auto& changed=*s.game.world().space.find(timeTrial);
        check(forked.last==at+80&&changed.pos.z<end.pos.z,"Brake did not fork history");
        log<<"timeline "<<mark.last<<" -> "<<at<<" -> "<<forked.last<<" replay=exact forward="<<end.pos.z
           <<" brake="<<changed.pos.z<<std::endl;
        paint(qa/"branch.png");
        if(soilTrial){
            auto original=p.space;
            s.driveEdit={timeTrial,0,565};
            go(Op::Pause);tick();
            check(s.commitDrive(timeTrial),"Tuning commit");
            check(p.space.terrain==original.terrain&&p.space.find(timeTrial)->behaviors.back().value("engineTorque")==565,
                  "Vehicle tuning writeback");
            go(Op::Stop);s.undo();
            check(p.space==original,"Tuning undo changed the design");
            s.undo(true);check(p.space.find(timeTrial)->behaviors.back().value("engineTorque")==565,"Tuning redo");
            go(Op::Save);frame(2);check(!s.failed,"Save after tuning");
            log<<"tuning=565 commit/undo/redo OK; authored terrain unchanged"<<std::endl;
        }
        debugPhysics=false;
        go(soilTrial?Op::Play:Op::Replay);frame(4);
    }
    for(int t=0;t<8;++t)tick();
    frame(4);paint(qa/"game.png");
    check(s.game.error().empty(),s.game.error());go(Op::Stop);frame(2);
    toolbarClick(exportButton);frame(2);paint(qa/"published.png");
    check(!s.failed&&!s.exported.empty()&&fs::is_regular_file(s.exported),"Export failed");
    log<<"saved objects="<<objects.size()<<" drops="<<drops<<" nodes="<<nodeCount
       <<" wires="<<wireCount<<" assets="<<s.project.assets.size()<<" play=click export=click"<<std::endl;
}

// Exercise both command routing and actual Dear ImGui hit testing using the
// same render backend and frame lifecycle as an interactive project.
void App::smoke(const fs::path& dir) {
    fs::create_directories(dir);
    const auto sandbox=dir/(L"studio-"+std::to_wstring(GetTickCount64()));
    auto require=[&](bool ok,const char* action){
        if(!ok)throw std::runtime_error(std::string(action)+" / "+utf8(s.message));
    };
    auto frame=[&](int n=1){for(int i=0;i<n;++i)paint();};
    auto pos=[](Box b){return Vec2{b.x+b.w/2,b.y+b.h/2};};
    auto send=[&](Vec2 at,int state=-1) {
        ImGui::GetIO().AddMousePosEvent(at.x,at.y);
        if(state>=0)ImGui::GetIO().AddMouseButtonEvent(0,state!=0);
        paint();
    };
    auto mouseDrag=[&](Vec2 from,Vec2 to){
        send(from);send(from,1);send(to);send(to);send(to,0);
    };
    auto press=[&](Op op,int arg=0) {
        if(op==Op::Seek){preview=false;previewAt=s.selected()->period*.5f;record=s.selected()->motion==Motion::Keys;return;}
        go(op,arg);
    };
    auto travel=[&](Vec2 from,Vec2 to) {
        revealPanel(s.running?GameView:SceneView);frame(3);
        auto b=s.running?gameArea:surface();
        auto convert=[&](Vec2 pt){return Vec2{b.x,b.y}+pt*(b.w/s.project.width);};
        mouseDrag(convert(from),convert(to));
    };
    projects=sandbox;
    const auto physics=sandbox/L"裂核行动"/L"裂核行动.fuya";
    require(s.demolition(physics)&&s.open(physics),"create studio sample");
    defaults();
    frame(5);samples.clear();frame(46);paint(dir/L"studio.png");
    require(treeRows.contains(3)&&treeRows.contains(4),"docked hierarchy");
    require(sceneArea.w>300&&playButton.w>20,"scene and transport");
    auto panel=[](int id){return ImGui::FindWindowByName(panels[id]);};
    auto tabCenter=[&](int id){
        const auto& r=panel(id)->DC.DockTabItemRect;
        return Vec2{r.Min.x+20,(r.Min.y+r.Max.y)/2};
    };
    const auto gameTab=tabCenter(GameView);
    require(gameTab.y>51&&gameTab.y<87,"unobstructed Scene and Game tabs");
    mouseDrag(gameTab,gameTab);frame(2);
    require(gameVisible,"switch to Game by clicking its dock tab");
    auto sceneTab=tabCenter(SceneView);mouseDrag(sceneTab,sceneTab);frame(2);
    require(!gameVisible,"switch back to Scene");
    // Drag the first WAV asset from the project browser onto a reactor.
    Vec2 firstTile{};
    for(auto* win:ImGui::GetCurrentContext()->Windows)
        if(win->WasActive&&std::strstr(win->Name,"##tiles")){
            firstTile={win->InnerRect.Min.x+33,win->InnerRect.Min.y+35};break;
        }
    require(firstTile.x>0&&firstTile.y>0,"asset browser tiles");
    mouseDrag(firstTile,pos(treeRows.at(3)));
    require(s.project.find(3)->sound=="launch.wav","Project drag/drop to Hierarchy");
    press(Op::Undo);frame(2);
    require(s.project.find(3)->sound=="blast.wav","asset assignment undo");
    // Exercise save, tear-off and restore with real mouse events.
    auto csv=panel(Monitor);
    const auto csvAt=Vec2{csv->InnerRect.Min.x+167,csv->InnerRect.Min.y+21};
    mouseDrag(csvAt,csvAt);
    bool exportedCSV=false;
    for(auto& file:fs::directory_iterator(workspace))
        if(file.path().extension()==".csv"&&file.file_size()>200)exportedCSV=true;
    require(exportedCSV,"profile capture and CSV export");
    saveLayout(workspace/"test.ini");
    auto gameLabel=tabCenter(GameView);
    send(gameLabel);send(gameLabel,1);send({gameLabel.x+12,gameLabel.y+55});send({gameLabel.x+25,gameLabel.y+118});send({gameLabel.x+42,gameLabel.y+156});
    send({gameLabel.x+42,gameLabel.y+156},0);frame(3);
    require(!panel(GameView)->DockIsActive||panel(GameView)->DockId!=panel(SceneView)->DockId,"detach Game by dragging its tab");
    require(loadLayout(workspace/"test.ini"),"load serialized custom layout");frame(5);
    require(panel(GameView)->DockId==panel(SceneView)->DockId,"restore merged tabs");
    setup=1;frame(5);
    require(gameVisible&&gameArea.w>190&&sceneArea.w>190&&gameArea.x>=sceneArea.x+sceneArea.w-4,"dual view");
    paint(dir/L"dual.png");
    require(loadLayout(workspace/"test.ini"),"restore saved dock layout");frame(5);
    require(selectedLayout==0&&sceneArea.w>500,"restored layout");
    require(!loadLayout(workspace/"missing.ini"),"missing layout");
    // Exercise the actual menu, palette input and English panel aliases.
    mouseDrag({142,25},{142,25});frame(3);paint(dir/"file-menu.png");
    require(ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup|ImGuiPopupFlags_AnyPopupLevel),"file menu");
    mouseDrag({100,25},{100,25});frame(3);
    wantCommand=true;frame(4);paint(dir/"commands.png");
    auto& testIO=ImGui::GetIO();
    testIO.AddInputCharactersUTF8("inspector");frame(3);
    require(commands=="inspector","command search input");
    testIO.AddKeyEvent(ImGuiKey_Enter,true);frame();
    testIO.AddKeyEvent(ImGuiKey_Enter,false);frame(3);
    require(!ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup|ImGuiPopupFlags_AnyPopupLevel)&&
        panel(Properties)->DockTabIsVisible,"English alias opens Inspector");
    auto child=pos(treeRows.at(4)),parent=pos(treeRows.at(3));
    mouseDrag(child,parent);
    require(s.project.find(4)->parent==3,"drop node onto parent");
    press(Op::Select,3);
    float oldX=s.project.find(4)->x;
    travel({656,368},{633,358});
    require(s.project.find(4)->x<oldX-15,"descendant moves via scene tool");
    press(Op::Undo);require(s.project.find(4)->x==oldX,"undo parent transform");
    require(s.save()&&s.open(physics)&&s.project.find(4)->parent==3,"hierarchy round trip");
    defaults();frame(2);paint(dir/L"tree.png");
    require(s.reparent(4,0)&&s.save(),"detach node");
    mouseDrag(pos(playButton),pos(playButton));
    require(s.running,"play toolbar");
    press(Op::Pause);frame(3);require(s.paused,"pause toolbar");
    mouseDrag(pos(playButton),pos(playButton));frame(2);
    require(s.running&&!s.paused,"restart toolbar while paused");
    press(Op::Stop);frame(3);
    wantCommand=true;frame(4);
    testIO.AddInputCharactersUTF8("play");frame(2);
    testIO.AddKeyEvent(ImGuiKey_DownArrow,true);frame();
    testIO.AddKeyEvent(ImGuiKey_DownArrow,false);frame(2);
    testIO.AddKeyEvent(ImGuiKey_Enter,true);frame();
    testIO.AddKeyEvent(ImGuiKey_Enter,false);frame(2);
    require(s.running&&playHere,"down arrow selects Run Current Scene");
    press(Op::Stop);frame(3);
    press(Op::New);
    const auto blank=s.document;
    require(!blank.empty() && s.project.entities.empty() && fs::exists(blank),"new");
    paint();
    go(Op::Create,int(Shape::Ship));
    travel({480,270},{150,268});
    require(s.selected() && s.selected()->x<155,"drag ship");
    go(Op::Create,int(Shape::Gem));
    travel({480,270},{420,268});
    press(Op::Toggle,Hud);
    press(Op::Toggle,Stars);
    s.project.goal=1;
    press(Op::Save);
    require(!s.dirty && s.open(blank) && s.project.entities.size()==2,"save and open");
    press(Op::Play);frame(3);
    pad.right=true;
    for(int i=0;i<116;++i)tick();
    require(s.game.world().phase==Phase::Won,"collect and win");
    frame(3);paint(dir/L"studio-win.png");
    press(Op::Stop);
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export blank game");
    fs::copy_file(s.exported,dir/L"FromBlank.exe",fs::copy_options::overwrite_existing);
    // Build a second scene through the actual scene strip, create a
    // template, instantiate it across scenes and exercise the timeline.
    press(Op::Select,2);
    press(Op::Tab,Prefabs);press(Op::MakePrefab);
    require(s.project.prefabs.size()==1,"save template");
    press(Op::Tab,Scenes);press(Op::AddScene);
    require(s.project.sceneId==2&&s.project.entities.empty(),"create scene");
    press(Op::Tab,Prefabs);press(Op::PlacePrefab,1);
    require(s.selected()&&s.selected()->prefab==1,"place template");
    press(Op::Tab,Timeline);press(Op::MotionType,int(Motion::Bob));press(Op::Seek);
    require(previewAt>.8f && previewAt<1.2f,"scrub timeline");
    press(Op::MotionType,int(Motion::Keys));press(Op::Seek);
    travel({480,270},{572,338});
    require(s.selected()->keys.size()==3&&std::abs(pose(*s.selected(),1).x-572)<2,"record motion");
    press(Op::KeyValue,5);
    require(s.selected()->keys.size()==2,"delete key");
    press(Op::Undo);
    require(s.selected()->keys.size()==3,"undo key removal");
    press(Op::MotionType,int(Motion::Bob));
    press(Op::Rewind);press(Op::Tab,Prefabs);press(Op::SyncPrefab);
    require(s.project.scene(1)->entities[1].motion==Motion::Bob,"cross-scene update");
    go(Op::Create,int(Shape::Button));
    press(Op::Tab,Scenes);press(Op::AddScene);
    go(Op::Create,int(Shape::Label));
    press(Op::SceneSelect,2);press(Op::Select,2);
    press(Op::Destination,2);press(Op::Toggle,ResetScore);
    press(Op::Camera,1);press(Op::Toggle,Follow);
    press(Op::Save);
    require(s.open(blank)&&s.project.sceneId==2&&s.project.follow&&s.project.entities[1].target==3,"restore links");
    press(Op::PlayHere);
    require(s.game.world().sceneId==2,"preview just this scene");
    travel({480,270},{480,270});tick();
    require(s.game.world().sceneId==3,"dispatch a brief button click");
    press(Op::Stop);press(Op::Camera,0);
    const auto sample=sandbox/L"星海拾光"/L"星海拾光.fuya";
    require(s.fresh(sample,true),"create sample");
    refresh();
    press(Op::Play);
    for(int i=0;i<12;++i)tick();
    const auto time=s.game.world().time;
    press(Op::Tab,Resources);
    press(Op::PickAsset,1);
    press(Op::EditScript,-2);
    require(testEdit(L"function update(self,dt) self.angle=121 end"),"reload in script window");
    tick();
    require(s.game.world().entities.back().angle==121 && s.game.world().time>time,"live state");
    require(!testEdit(L"function update("),"reject syntax");
    tick();
    require(s.game.world().entities.back().angle==121,"preserve previous script");
    require(testEdit(L"function update(self,dt) self.angle=141 end") && closeScript(),"repair Lua in place");
    tick();
    require(s.game.world().entities.back().angle==141,"applied repaired version");
    revealPanel(Console);frame(3);paint(dir/L"console.png");
    require(std::any_of(messages.begin(),messages.end(),[](auto& msg){return msg.level==2;}),"console error record");
    press(Op::Stop);
    // Start fresh again, leaving the distributed sample untouched by the negative test.
    require(s.fresh(sandbox/L"demo"/L"星海拾光.fuya",true),"new playable sample");
    refresh();
    press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"standalone sample");
    fs::copy_file(s.exported,dir/L"StarRun.exe",fs::copy_options::overwrite_existing);
    const auto game=sandbox/L"星潮信使"/L"星潮信使.fuya";
    require(s.adventure(game)&&s.open(game),"reopen campaign");
    tab=Scenes;assetIndex=-1;refresh();
    press(Op::SceneSelect,2);
    press(Op::Camera,1);press(Op::Select,2);press(Op::Tab,Timeline);
    frame(3);paint(dir/L"animation.png");press(Op::Tab,Prefabs);frame(3);paint(dir/L"prefabs.png");
    press(Op::Tab,Scenes);press(Op::Camera,0);
    press(Op::Play);
    require(s.game.world().sceneId==1,"entry differs from currently edited scene");
    travel({184,348},{104,195});tick();
    require(s.game.world().sceneId==2,"menu start");
    pad.right=true;
    for(int i=0;i<405&&s.game.world().sceneId==2;++i)tick();
    require(s.game.world().sceneId==3,"first goal");
    pad={};pad.left=true;
    for(int i=0;i<120;++i)tick();
    pad={};pad.up=true;
    for(int i=0;i<156;++i)tick();
    pad={};pad.right=true;
    for(int i=0;i<322&&s.game.world().sceneId==3;++i)tick();
    require(s.game.world().sceneId==4&&s.game.world().totalScore==6,"results");
    frame(3);paint(dir/L"campaign-win.png");
    press(Op::Stop);
    require(s.project.sceneId==2,"restore edited scene");
    frame(3);press(Op::SceneSelect,1);press(Op::Select,2);press(Op::Tab,Timeline);
    press(Op::Seek);frame(3);paint(dir/L"keyframes.png");
    press(Op::Tab,Scenes);press(Op::SceneSelect,1);press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export full campaign");
    fs::copy_file(s.exported,dir/L"Startide.exe",fs::copy_options::overwrite_existing);
    mouse={-1,-1};assetIndex=-1;s.exported.clear();s.say(L"已打开  "+s.document.filename().wstring());
    frame(3);paint(dir/L"startide-studio.png");
    require(s.open(physics),"reopen physics project");
    defaults();refresh();setup=0;frame(5);
    require(s.selected()&&s.selected()->explosive,"select reactor");
    press(Op::Tab,Materials);frame(4);paint(dir/L"materials.png");
    press(Op::Paint,4);
    require(s.selected()->surface==Surface::Glass,"choose glass shader");
    press(Op::Paint,3);press(Op::Program,2);
    const auto good=s.selected()->shader;
    require(!good.empty()&&!applyShader("color + (")&&s.selected()->shader==good,"shader rollback");
    press(Op::Program,1);
    auto m=s.selected()->mass;
    s.mark();param(Mass,m+.5f);require(s.selected()->mass>m,"set mass");
    press(Op::Undo);require(s.selected()&&s.selected()->mass==m,"restore mass");
    press(Op::Save);require(s.open(physics),"reload material");
    defaults();refresh();setup=1;frame(4);
    press(Op::Play);frame(4);press(Op::Pause);
    auto time0=s.game.world().time;
    press(Op::OneFrame);require(s.paused&&s.game.world().time>time0,"step physics");
    press(Op::Pause);press(Op::OverlayPhysics);
    for(int i=0;i<30;++i)tick();
    require(!s.game.world().contacts.empty(),"rigid contacts");
    paint(dir/L"rigid.png");
    press(Op::OverlayPhysics);
    auto at=[&](Vec2 pt){auto b=gameArea;return Vec2{b.x,b.y}+pt*(b.w/s.project.width);};
    send(at({165,372}));send(at({165,372}),1);tick();
    send(at({73,403}));tick();
    require(s.game.world().aiming,"preview shot");
    paint(dir/L"trajectory.png");
    send(at({73,403}),0);tick();
    require(s.game.world().inFlight,"release");
    int since=0;
    for(int i=0;i<390&&s.game.world().sceneId==1;++i){
        tick();if(i%5==0)paint();
        if(s.game.world().detonations&&++since==18)paint(dir/L"impact.png");
    }
    require(since>18&&s.game.world().sceneId==2&&s.game.world().totalScore==2,"chain detonation");
    for(int i=0;i<40;++i)tick();
    setup=2;frame(5);revealPanel(Console);frame(3);paint(dir/L"profiler.png");
    require(!samples.empty()&&samples.back().resident>0,"collect working set");
    press(Op::Stop);press(Op::Export);
    require(!s.exported.empty()&&fs::exists(s.exported),"export reactor");
    fs::copy_file(s.exported,dir/L"Reactor.exe",fs::copy_options::overwrite_existing);
    smoke3D(dir);
}

void App::smokeBeginner(const fs::path& dir){
    fs::create_directories(projects);
    auto check=[&](bool ok,const char* what){
        if(!ok)throw std::runtime_error(std::string(what)+" / "+hub.error+" / "+utf8(s.message));
    };
    auto renderFrames=[&](int n=4){for(int i=0;i<n;++i){current.frame=16.67f;artClock+=.01667f;paint();}};
    auto click=[&](Box b,const char* what){
        check(b.w>0&&b.h>0,what);
        auto& input=ImGui::GetIO();
        input.AddMousePosEvent(b.x+b.w*.5f,b.y+b.h*.5f);renderFrames(2);
        input.AddMouseButtonEvent(0,true);renderFrames(1);
        input.AddMouseButtonEvent(0,false);renderFrames(4);
    };
    auto chord=[&](ImGuiKey key){
        auto& io=ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(key,true);renderFrames(2);
        io.AddKeyEvent(key,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);renderFrames(3);
    };
    showHub();renderFrames(5);
    if(testPhase==1){
        paint(dir/"launcher.png");
        auto sizeWindow=[&](int w,int h){
            RECT r{0,0,w,h};AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE);
            SetWindowPos(window,nullptr,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            renderFrames(4);
        };
        sizeWindow(1040,680);paint(dir/"launcher-small.png");
        check(hub.buttons[1].y+hub.buttons[1].h<680,"Create visible in compact window");
        sizeWindow(int(W),int(H));
        hub.name="CON";renderFrames(2);
        click(hub.buttons[1],"Invalid name");
        check(hub.visible&&!hub.error.empty()&&s.document.empty(),"Reject reserved project names");
        click(hub.buttons[0],"Choose blank 2D");
        click(hub.buttons[4],"Project name");
        ImGui::GetIO().AddInputCharactersUTF8("星潮航线");renderFrames();
        check(hub.name=="星潮航线","Name input");
        click(hub.buttons[1],"Create");
        check(!hub.visible&&s.project.entities.empty()&&s.project.assets.empty()&&fs::exists(s.document),"Start empty");
        renderFrames(6);paint(dir/"empty.png");
        click(guideButtons[0],"Player action");
        check(s.project.entities.size()==1&&s.undoCount()==1,"Player created");
        click(guideButtons[1],"Crystals action");
        check(s.project.entities.size()==4&&s.undoCount()==2,"Three pickups grouped");
        chord(ImGuiKey_Z);check(s.project.entities.size()==1&&s.redoCount()==1,"Undo pickups");
        chord(ImGuiKey_Y);check(s.project.entities.size()==4&&!s.redoCount(),"Redo pickups");
        revealPanel(History);renderFrames();paint(dir/"history.png");
        go(Op::Undo,2);renderFrames();check(!s.dirty&&s.project.entities.empty(),"Undo to saved state");
        go(Op::Redo,2);renderFrames();check(s.dirty&&s.project.entities.size()==4,"History jump");
        revealPanel(Guide);renderFrames();
        // Wait for the live debounce and background writer, without calling Save.
        auto until=Clock::now()+std::chrono::seconds(22);
        while((!protection.owned||protection.written!=s.editRevision())&&Clock::now()<until){
            Sleep(70);renderFrames(1);
        }
        check(protection.owned&&protection.written==s.editRevision(),"Crash checkpoint");
        paint(dir/"autosaved.png");
        // Simulate an abrupt close in this dedicated test process only. No WM_CLOSE,
        // destructor, shutdown handler or Save command can create the recovery data.
        ExitProcess(0);
    }
    paint(dir/"recovery.png");
    check(hub.rescues.size()==1&&hub.recent.size()==1,"Reopen and discover recovery");
    const auto source=hub.rescues[0].document;
    click(hub.buttons[2],"Restore copy");renderFrames(5);
    check(!hub.visible&&s.document!=source&&s.project.entities.size()==4,"Recovered project");
    Project disk;std::string error;
    check(loadProject(disk,source,error)&&disk.entities.empty(),"Original untouched");
    paint(dir/"resumed.png");
    click(guideButtons[2],"Mine action");
    check(s.project.entities.size()==9,"Five hazards");
    click(guideButtons[3],"Rules action");
    check(s.project.goal==3&&s.project.lives==1&&s.project.hud,"Win and loss conditions");
    paint(dir/"scene.png");
    click(guideButtons[4],"Play action");
    check(s.running&&gameVisible,"Preview opens");
    for(int i=0;i<320&&s.game.world().phase==Phase::Playing;++i){pad.right=true;tick();}
    pad={};renderFrames();
    check(s.game.world().phase==Phase::Won&&s.game.world().score==3,"Win in editor");
    paint(dir/"playing.png");
    click(guideButtons[7],"Stop action");
    check(!s.running&&guidePlayed,"Back to editor");
    click(guideButtons[5],"Export action");
    check(guideDone&&!s.dirty&&fs::is_regular_file(s.exported),"Single click export");
    paint(dir/"export.png");
    fs::create_directories(dir/"game");
    fs::copy_file(s.exported,dir/"game"/"StarRun.exe",fs::copy_options::overwrite_existing);
    check(loadProject(disk,s.document,error)&&disk.entities.size()==9,"Saved game reload");
    check(recovery::list(workspace).empty(),"Old checkpoint retired");
    showHub();renderFrames(4);paint(dir/"recent.png");
    check(hub.recent.size()==2,"Recent original and recovered copy");
    click(hub.buttons[3],"Recent project");check(!hub.visible,"Back from launcher");
    const auto restoredPath=s.document;
    check(openProject(source)&&s.project.entities.empty(),"Open untouched project");
    check(openProject(restoredPath),"Reopen saved project");renderFrames(6);
    check(openPanel[Guide]&&guideButtons[4].w>0,"Resume guide after reopening");
    check(fs::exists(restoredPath),"Saved copy present");
}
} // namespace studio
