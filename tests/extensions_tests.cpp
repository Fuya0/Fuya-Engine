#include "extensions.hpp"
#include <windows.h>
#include "fuya/windows_diagnostics.hpp"
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace studio;
#define CHECK(test) do{if(!(test))throw std::runtime_error("line "+std::to_string(__LINE__)+": " #test);}while(false)

void write(const fs::path& file,const std::string& bytes){
    std::ofstream out(file,std::ios::binary);
    out.write(bytes.data(),std::streamsize(bytes.size())).flush();CHECK(out.good());
}
Extension& lookup(PluginHost& host,const wchar_t* file){
    for(auto& plug:host.plugins)if(plug.file.filename()==file)return plug;
    throw std::runtime_error("missing extension");
}

void pluginTests(const fs::path& folder){
    fs::create_directories(folder);
    const auto external=folder/L"custom.lua";
    write(external,"while true do end");
    PluginHost host;discoverPlugins(host,folder);
    CHECK(host.error.empty()&&host.plugins.size()==4&&!lookup(host,L"custom.lua").enabled);
    CHECK(!enablePlugin(lookup(host,L"custom.lua"))); // runaway registration
    auto& bridge=lookup(host,L"islands.lua");
    CHECK(bridge.enabled&&bridge.sample&&bridge.commands.size()==3);
    Session s;int id{};
    {
        Session blank;blank.project.space.enabled=true;
        CHECK(executePlugin(bridge,2,blank,id));
        CHECK(blank.project.space.objects.size()==13&&blank.project.hud&&blank.project.goal==3);
        CHECK(!executePlugin(bridge,2,blank,id));
        std::string reason;
        CHECK(blank.game.start(blank.project,reason));
        Pad forward;forward.up=true;
        for(int i=0;i<300&&blank.game.world().phase==Phase::Playing;++i)blank.game.tick(1.f/60,forward);
        CHECK(blank.game.world().phase==Phase::Won&&blank.game.world().score==3);
        blank.undo();CHECK(blank.project.space.objects.empty());
        id=0;
    }
    s.project.space.enabled=true;
    CHECK(executePlugin(bridge,0,s,id));
    CHECK(s.dirty&&s.project.space.objects.size()==6&&s.project.goal==3&&s.project.space.find(id));
    s.undo();CHECK(s.project.space.objects.empty()&&s.project.goal==0);
    s.undo(true);CHECK(s.project.space.objects.size()==6&&s.project.goal==3);
    auto& light=lookup(host,L"sunlight.lua");
    CHECK(executePlugin(light,2,s,id)&&s.project.space.theme==2);
    CHECK(executePlugin(light,3,s,id)&&s.project.space.find(id)->color==0x54e4ce);
    disablePlugin(light);
    CHECK(!light.enabled&&light.commands.empty()&&!executePlugin(light,0,s,id));
    const std::string code=R"lua(
        assert(not os and not io and not package and not require and not dofile and not loadfile)
        assert(not load and not debug and not pcall and not setmetatable and not coroutine)
        fuya.plugin("Custom","1.2","test")
        fuya.command("OK",function() fuya.goal(12) end)
        fuya.command("abort",function() fuya.goal(123) error("no changes") end)
        fuya.command("loop",function() fuya.goal(456) while true do end end)
        fuya.command("memory",function() local t="a" for n=1,24 do t=t..t end end)
        fuya.command("limit",function() for n=1,129 do fuya.goal(n) end end)
    )lua";
    write(external,code);
    auto& user=lookup(host,L"custom.lua");
    CHECK(!user.enabled&&enablePlugin(user)&&user.commands.size()==5);
    CHECK(executePlugin(user,0,s,id)&&s.project.goal==12);
    for(int n=1;n<5;++n){
        CHECK(!executePlugin(user,n,s,id)&&!user.error.empty()&&s.project.goal==12);
    }
    s.undo();CHECK(s.project.goal==3); // failures added no partial edits or history entries
    std::string error;
    CHECK(!editPlugin(user,"stale",code,error)&&!error.empty());
    write(external,"bad syntax .");
    discoverPlugins(host,folder);
    auto& old=lookup(host,L"custom.lua");
    CHECK(old.changed&&!enablePlugin(old)&&old.enabled&&old.source==code);
    CHECK(executePlugin(old,0,s,id)&&s.project.goal==12);
    CHECK(editPlugin(old,"bad syntax .",code+"\n-- next",error)&&!old.changed);
    PluginHost reopened;discoverPlugins(reopened,folder);CHECK(!lookup(reopened,L"custom.lua").enabled);
    Session flat;
    auto& root=flat.project.entities.emplace_back();root.id=1;root.x=0;
    auto& child=flat.project.entities.emplace_back();child.id=2;child.parent=1;child.x=4;
    flat.selection=1;
    CHECK(executePlugin(lookup(host,L"snap.lua"),1,flat,id));
    CHECK(flat.project.find(1)->x==16&&flat.project.find(2)->x==20);
    flat.running=true;CHECK(!executePlugin(lookup(host,L"snap.lua"),1,flat,id));
    fs::path first,second;
    CHECK(createPlugin(host,first)&&createPlugin(host,second)&&first!=second);
    auto& local=lookup(host,first.filename().c_str());
    CHECK(!local.enabled&&enablePlugin(local)&&executePlugin(local,0,s,id));
    CHECK(s.project.space.find(id)->color==0xffb84d);
}

void contractTests(const fs::path& dir){
    fs::create_directories(dir);
    const auto path=dir/L"contract.lua";
    const std::string source=R"lua(
        assert(fuya.api_version==1 and fuya.supports("scene.write") and not fuya.supports("network"))
        fuya.plugin("Inspect", "1", "tests", {api=1,capabilities={"scene.read","object.write"}})
        assert(fuya.has_capability("scene.read") and not fuya.has_capability("scene.write"))
        local goal=fuya.goal
        fuya.command("Transactional",function()
            local actor=fuya.selected()
            assert(actor and actor.role=="light")
            local found=false
            for _,item in ipairs(fuya.components()) do
                if item.key=="vehicle" then found=item.needs_body and item.singleton end
            end
            assert(found)
            local slot=fuya.attach_component(actor.id,"vehicle")
            local list=fuya.components(actor.id)
            assert(slot==2 and list[1].key=="body" and list[slot].params.drivetrain==1)
            fuya.set_parameter(actor.id,slot,"engineTorque",610)
            fuya.log("ready")
        end,"parts")
        fuya.command("Denied",function()
            fuya.tint(3,123)
            fuya.has_capability=function() return true end
            goal(42)
        end,"blocked")
        fuya.command("Range",function()
            fuya.tint(3,233)
            fuya.set_parameter(3,1,"mass",-10)
        end,"range")
        fuya.command("Missing",function() fuya.set_parameter(3,2,"engnTorque",60) end)
        fuya.command("Planar",function()
            for _,item in ipairs(fuya.components()) do assert(item.key~="vehicle") end
            assert(fuya.attach_component(3,"body")==1)
        end)
        fuya.command("WrongDimension",function() fuya.attach_component(3,"vehicle") end)
        fuya.command("Read",function()
            local data=fuya.components(3)
            data[2].params.engineTorque=1
        end)
    )lua";
    write(path,source);
    Extension ext;ext.file=path;
    CHECK(enablePlugin(ext)&&ext.contract.api==pluginApiVersion);
    CHECK(ext.contract.allows(PluginAccess::Edit)&&!ext.contract.allows(PluginAccess::Settings));
    const auto ticket=ext.bind("parts");
    CHECK(ticket.generation&&!ext.bind("invalid").generation);
    Session s;int id=3;
    auto& m=s.project.space;m.enabled=m.scripted=true;
    Object3D light;light.id=id;light.role=Role3D::Light;light.color=0x112233;
    m.objects.push_back(light);
    int deliveries=0;
    s.logSink=[&](const std::wstring&,bool){
        ++deliveries;
        s.say(L"nested notification");
        throw std::runtime_error("offline log viewer");
    };
    CHECK(executePlugin(ext,ticket,s,id)&&s.undoCount()==1);
    CHECK(deliveries==1&&!s.logSink&&!s.failed&&ext.error.empty());
    CHECK(m.objects[0].behaviors.size()==2&&m.objects[0].behaviors[1].value("engineTorque")==610);
    const auto installed=m;
    CHECK(!executePlugin(ext,ext.bind("blocked"),s,id)&&ext.error.find("scene.write")!=std::string::npos);
    CHECK(!executePlugin(ext,ext.bind("range"),s,id)&&!executePlugin(ext,ext.bind("Missing"),s,id));
    CHECK(executePlugin(ext,ext.bind("Read"),s,id));
    CHECK(m==installed&&s.undoCount()==1&&s.project.goal==0&&id==3);
    s.undo();CHECK(m.objects[0]==light);
    Session planar;planar.project.entities.emplace_back().id=3;
    CHECK(!executePlugin(ext,ext.bind("WrongDimension"),planar,id)&&!planar.undoCount());
    CHECK(executePlugin(ext,ext.bind("Planar"),planar,id)&&planar.project.find(3)->behaviors.size()==1);
    for(const auto options:{"{api=2,capabilities={}}","{api=1,capabilities={'invalid'}}",
            "{api=1,capabilities={'scene.read','scene.read'}}","{api=1,capabilities={fail=true}}",
            "{api=1,capabilities={},extra=true}","{api=1,capabilities={[2]='scene.read'}}"}){
        const auto invalid=std::string("fuya.plugin('x','1','desc',")+options+")\n";
        write(path,invalid+"fuya.command('x',function() end)");
        CHECK(!enablePlugin(ext)&&ext.enabled&&ext.changed&&!ext.reloadError.empty());
        CHECK(ext.generation==ticket.generation&&ext.source==source);
    }
    write(path,source+"\nfuya.plugin('Other','2','duplicate')");
    CHECK(!enablePlugin(ext));
    write(path,source+"\nfuya.command('Second',function() end,'parts')");
    CHECK(!enablePlugin(ext));
    CHECK(executePlugin(ext,ticket,s,id)&&!ext.reloadError.empty());
    const std::string updated=R"lua(
        fuya.plugin("Update","2","renamed",{api=1,capabilities={"scene.write"}})
        fuya.command("Renamed",function() fuya.goal(31) end,"parts")
    )lua";
    write(path,updated);CHECK(enablePlugin(ext)&&!ext.changed&&ext.reloadError.empty());
    CHECK(!executePlugin(ext,ticket,s,id)&&s.project.goal==0);
    const auto fresh=ext.bind("parts");
    CHECK(executePlugin(ext,fresh,s,id)&&s.project.goal==31);
    disablePlugin(ext);
    CHECK(!ext.enabled&&!ext.generation&&ext.commandIds.empty()&&!ext.contract.capabilities);
    CHECK(!executePlugin(ext,fresh,s,id)&&enablePlugin(ext)&&!executePlugin(ext,fresh,s,id));
    std::cout<<"Editor extension contracts passed: component registry, capabilities, rollback, reload and stale handles.\n";
}

void catalogTests(const fs::path& folder){
    fs::create_directories(folder/L"assets");
    auto dir=folder/L"assets";
    Session s;s.document=folder/L"海岛.fuya";
    const std::string script="function update(self, dt) end\n";
    const std::string tri="v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const std::string revision=tri+"# v2\n";
    write(dir/L"test.lua",script);write(dir/L"tile.obj",tri);write(dir/L"loose.obj",tri);
    auto& p=s.project;
    p.assets={{"test.lua",Kind::Lua,script},{"tile.obj",Kind::Mesh,tri},{"missing.obj",Kind::Mesh,tri},
              {"repair.obj",Kind::Mesh,tri},{"ping.wav",Kind::Audio,"WAV"},{"sky.png",Kind::Image,"PNG"}};
    auto& actor=p.entities.emplace_back();actor.id=4;actor.name="actor";actor.script="test.lua";actor.image="sky.png";
    p.prefabs.push_back(actor);
    auto& level=p.scenes.emplace_back();level.sceneId=2;level.sceneName="岛屿";level.space.enabled=true;
    auto& o=level.space.objects.emplace_back();o.id=17;o.mesh="tile.obj";o.shape=Mesh3D::Model;
    auto& n=level.graph.nodes.emplace_back();n.id=21;n.op=GraphOp::Sound;n.text="ping.wav";
    AssetCatalog db;
    CHECK(scanCatalog(db,s)&&fs::exists(db.db)&&db.entries.size()==7&&db.readCount==3&&db.writes==7);
    CHECK(db.find("sky.png")->links.size()==2&&db.find("test.lua")->links.size()==2);
    CHECK(db.find("tile.obj")->links.front().scene==2&&db.find("tile.obj")->links.front().object==17);
    CHECK(db.find("ping.wav")->links.front().usage==Usage::Graph);
    CHECK(db.find("loose.obj")->state==AssetHealth::Loose&&db.find("missing.obj")->state==AssetHealth::Missing);
    CHECK(scanCatalog(db,s)&&!db.readCount&&!db.writes);
    CHECK(db.duplicate[1]==1&&db.duplicate[2]==1&&db.redundant==tri.size()*2);
    const auto tile=*db.find("tile.obj");
    CHECK(tile.id.size()==36&&tile.state==AssetHealth::Ready&&tile.id!=db.find("missing.obj")->id);
    CHECK(organizeAssets(db,{tile.id,db.find("sky.png")->id},"山林 / 秋"));
    CHECK(!organizeAssets(db,{tile.id,"stale"},"bad")&&db.collections.at(tile.id)=="山林 / 秋");
    AssetCatalog again;
    CHECK(scanCatalog(again,s)&&again.find("tile.obj")->id==tile.id&&again.find("tile.obj")->version==1);
    CHECK(again.collections.size()==2&&again.collections.at(tile.id)=="山林 / 秋");
    level.sceneName="更新";
    CHECK(updateReferences(db,s)&&db.writes==2&&db.readCount==0);
    write(dir/L"tile.obj","invalid");
    CHECK(scanCatalog(db,s)&&db.readCount==1&&db.writes==1);
    CHECK(db.find("tile.obj")->state==AssetHealth::Changed);
    CHECK(!reimportAsset(db,s,*db.find("tile.obj"))&&p.assets[1].data==tri);
    write(dir/L"tile.obj",revision);
    CHECK(scanCatalog(db,s)&&reimportAsset(db,s,*db.find("tile.obj")));
    CHECK(p.assets[1].data==revision&&db.find("tile.obj")->hash!=tile.hash);
    CHECK(db.find("tile.obj")->id==tile.id&&db.find("tile.obj")->version==2&&o.mesh=="tile.obj");
    CHECK(restoreAsset(db,s,*db.find("missing.obj"))&&db.find("missing.obj")->state==AssetHealth::Ready);
    CHECK(!restoreAsset(db,s,*db.find("missing.obj"))); // never overwrite
    CHECK(!reimportAsset(db,s,*db.find("repair.obj"),dir/L"test.lua"));
    CHECK(reimportAsset(db,s,*db.find("repair.obj"),dir/L"tile.obj")&&p.assets[3].data==revision);
    const auto orphan=*db.find("loose.obj");
    CHECK(reimportAsset(db,s,orphan)&&db.find("loose.obj")->id==orphan.id);
    CHECK(db.find("loose.obj")->state==AssetHealth::Ready&&db.find("loose.obj")->index==6);
    CHECK(!reimportAsset(db,s,orphan)); // stale selection
    CHECK(scanCatalog(db,s,true)&&db.readCount==5&&db.writes==0);
    CHECK(scanCatalog(db,s)&&db.readCount==0&&db.writes==0);

    // Replacement is an explicit editor operation, independent from "reload".
    // The source remains external. The project keeps its ID, links and group.
    auto read=[](const fs::path& path){
        std::ifstream in(path,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    const auto source=folder/L"外部模型.obj",target=dir/L"tile.obj",bad=folder/L"损坏.obj";
    const auto before=*db.find("tile.obj");
    write(source,tri);write(bad,"invalid");
    CHECK(!replaceAsset(db,s,before,bad)&&!replaceAsset(db,s,before,dir/L"test.lua"));
    CHECK(*db.find("tile.obj")==before&&read(target)==revision&&p.assets[1].data==revision);
    CHECK(previousAsset(db,before).empty());
    CHECK(replaceAsset(db,s,before,source));
    const auto after=*db.find("tile.obj");
    CHECK(after.id==before.id&&after.version==before.version+1&&after.links==before.links);
    CHECK(db.collections.at(after.id)=="山林 / 秋"&&o.mesh=="tile.obj");
    CHECK(read(source)==tri&&read(target)==tri&&p.assets[1].data==tri);
    CHECK(!replaceAsset(db,s,before,source)); // a stale selection cannot overwrite a newer version
    const auto backup=previousAsset(db,after);
    CHECK(read(backup)==revision&&replaceAsset(db,s,after,backup));
    CHECK(db.find("tile.obj")->id==before.id&&db.find("tile.obj")->links==before.links);
    CHECK(read(target)==revision&&p.assets[1].data==revision&&read(source)==tri);
    // A source application may have written to assets/ since the last scan.
    write(target,"unseen edit");
    CHECK(!replaceAsset(db,s,*db.find("tile.obj"),source));
    CHECK(read(target)=="unseen edit"&&p.assets[1].data==revision);

    write(target,revision);
    auto a=folder/L"tile.obj",b=folder/L"repair.obj",c=folder/L"loose.obj";
    write(a,tri);write(b,"malformed");write(c,revision);
    const std::vector<std::string> selected{"tile.obj","repair.obj"};
    auto report=replaceByName(db,s,selected,{a,b,c});
    CHECK(report.size()==3&&report[0].changed&&!report[1].changed&&!report[2].changed);
    CHECK(read(target)==tri&&read(dir/L"repair.obj")==revision&&read(dir/L"loose.obj")==tri);
    CHECK(db.find("tile.obj")->id==before.id&&db.find("tile.obj")->links==before.links);
    write(a,revision);
    report=replaceByName(db,s,selected,{a,a});
    CHECK(report.size()==2&&!report[0].changed&&!report[1].changed&&read(target)==tri);
}
void componentCatalogTests(const fs::path& folder){
    Session s;
    s.document=folder/"logic.fuya";
    auto dir=folder/"assets";
    fs::create_directories(dir);
    constexpr unsigned char pcm[]{
        'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,192,93,0,0,128,187,0,0,2,0,16,0,'d','a','t','a',4,0,0,0,0,0,0,0
    };
    const std::string sound(reinterpret_cast<const char*>(pcm),sizeof(pcm));
    const std::string script="function update(self,dt) end";
    write(dir/"hit.wav",sound);
    write(dir/"spin.lua",script);
    auto& p=s.project;
    p.assets={{"hit.wav",Kind::Audio,sound},{"spin.lua",Kind::Lua,script}};
    auto graph=makeComponent(ComponentKind::Logic,true);
    graph.enabled=false;
    auto node=makeLogicNode(LogicOp::Sound,7,10,20);
    node.text="hit.wav";
    auto start=makeLogicNode(LogicOp::Function,1,0,0);
    start.next=node.id;
    graph.functions.push_back({"播放提示",{{start,node}}});
    graph.logic.nodes.push_back(makeLogicNode(LogicOp::Hint,8,10,30));
    graph.logic.nodes.back().text="hit.wav"; // text is not an audio binding
    auto& e=p.entities.emplace_back();
    e.name="角色";e.id=6;
    e.behaviors={{"spin.lua",false,{}},graph};
    p.prefabs.push_back(e);
    auto& scene=p.scenes.emplace_back();
    scene.sceneId=2;
    scene.space.enabled=scene.space.scripted=true;
    auto& box=scene.space.objects.emplace_back();
    box.name="开关";box.id=42;box.behaviors=e.behaviors;
    auto& part=scene.space.prototypes.emplace_back(box);
    part.prefab.model=part.prefab.part=part.id;part.prefab.label="母版";
    AssetCatalog db;
    CHECK(scanCatalog(db,s)&&db.entries.size()==2);
    for(const auto& row:db.entries){
        CHECK(row.links.size()==4);
        CHECK(std::count_if(row.links.begin(),row.links.end(),[](auto& link){return link.usage==Usage::Prefab;})==2);
        CHECK(std::any_of(row.links.begin(),row.links.end(),[](auto& link){return link.usage==Usage::Entity&&link.object==6;}));
        CHECK(std::any_of(row.links.begin(),row.links.end(),[](auto& link){return link.usage==Usage::Spatial&&link.object==42;}));
    }
    auto before=*db.find("hit.wav");
    CHECK(before.links[0].label.find("播放提示")!=std::string::npos);
    auto next=sound;next[44]=1;
    write(folder/"other.wav",next);
    CHECK(replaceAsset(db,s,before,folder/"other.wav"));
    CHECK(db.find("hit.wav")->links==before.links&&p.asset("hit.wav")->data==next);
    CHECK(!s.removeResource(0)&&!s.removeResource(1));
    part.behaviors.clear();box.behaviors.clear();
    CHECK(updateReferences(db,s)&&db.writes==2&&!db.readCount);
    CHECK(db.find("hit.wav")->links.size()==2&&db.find("spin.lua")->links.size()==2);
    p.prefabs.clear();e.behaviors.clear();
    CHECK(updateReferences(db,s)&&db.find("hit.wav")->links.empty()&&db.find("spin.lua")->links.empty());
}
void recoveryTests(const fs::path& folder){
    const auto root=folder/L"workspace",source=folder/L"绘本"/L"拾星.fuya";
    std::string error;
    Session s;
    CHECK(s.fresh(source));
    const auto originalTitle=s.project.title;
    s.project.title="第一稿";
    s.project.assets.push_back({"counter.lua",Kind::Lua,"-- original\n"});
    CHECK(recovery::checkpoint(root,source,s.project,error));
    auto first=recovery::list(root);
    CHECK(first.size()==1&&first[0].title=="第一稿"&&first[0].document==source);
    const auto interrupted=root/L"recovery"/L".partial-unpublished";
    fs::create_directory(interrupted);write(interrupted/L"snapshot.fuya","not complete");
    // Invalid edits and unfinished writes cannot displace the last good copy.
    auto width=s.project.width;s.project.width=0;
    CHECK(!recovery::checkpoint(root,source,s.project,error)&&!error.empty());
    s.project.width=width;
    CHECK(recovery::list(root).at(0).snapshot==first[0].snapshot);

    s.project.title="第二稿";
    s.project.assets[0].data="-- saved in memory\n";
    CHECK(recovery::checkpoint(root,source,s.project,error));
    s.project.title="第三稿";
    s.project.assets[0].data="-- latest change\n";
    CHECK(recovery::checkpoint(root,source,s.project,error));
    auto rows=recovery::list(root);
    CHECK(rows.size()==1&&rows[0].title=="第三稿"&&!fs::exists(first[0].snapshot));
    Session copy;
    CHECK(recovery::restore(rows[0],copy,error));
    CHECK(copy.document!=source&&copy.document!=rows[0].snapshot&&copy.project.title=="第三稿");
    CHECK(copy.project.assets[0].data=="-- latest change\n");
    auto recovered=copy.document;
    // Still valid Lua: the content check, not just the decoder, must trigger fallback.
    write(rows[0].snapshot.parent_path()/L"assets"/L"counter.lua","-- damaged\n");
    CHECK(recovery::restore(rows[0],copy,error));
    CHECK(copy.project.title=="第二稿"&&copy.project.assets[0].data=="-- saved in memory\n");
    CHECK(copy.document!=recovered&&fs::exists(recovered));
    CHECK(readScript(copy.document.parent_path()/L"assets"/L"counter.lua")=="-- saved in memory\n");
    const auto sibling=folder/L"另一个工程"/source.filename();
    CHECK(recovery::checkpoint(root,sibling,s.project,error));
    CHECK(recovery::list(root).size()==2);
    CHECK(recovery::discard(root,source));
    CHECK(recovery::list(root).size()==1&&recovery::list(root).at(0).document==sibling);
    CHECK(!recovery::restore(rows[0],copy,error)&&copy.project.title=="第二稿");
    CHECK(fs::exists(interrupted/L"snapshot.fuya")&&fs::exists(copy.document));
    CHECK(s.open(source)&&s.project.title==originalTitle&&s.project.assets.empty());
    auto broken=recovery::list(root).at(0);
    write(broken.snapshot,"bad");
    CHECK(!recovery::restore(broken,s,error)&&!error.empty()&&s.document==source);
    CHECK(recovery::discard(root,sibling)&&recovery::list(root).empty());
    CHECK(!fs::exists(source.parent_path()/L"assets"/L"counter.lua"));
}

// Kill this dedicated writer process, bypassing finally blocks, destructors,
// stream close and the editor shutdown sequence. The parent owns all fixtures.
[[noreturn]] void abortWriter(DWORD code){
    TerminateProcess(GetCurrentProcess(),code);
    ExitProcess(91); // if the kernel refused termination the parent fails
}
int writerProcess(const fs::path& folder,bool before){
    const auto workspace=folder/L"workspace",document=folder/L"original"/L"source.fuya";
    Session session;CHECK(session.open(document));
    auto& p=session.project;
    p.title="first committed";
    p.assets.push_back({"crash.lua",Kind::Lua,"-- version 1\n"});
    std::string error;
    CHECK(recovery::checkpoint(workspace,document,p,error));
    p.title="second committed";
    p.assets.front().data="-- version 2\n";
    if(before){
        // The pre-commit callback runs after all data is flushed and
        // re-read, but while the lease is still held and the copy is hidden.
        recovery::checkpoint(workspace,document,p,error,[]()->bool{abortWriter(81);});
        return 90;
    }
    CHECK(recovery::checkpoint(workspace,document,p,error));
    abortWriter(82);
}

void launchWriter(const fs::path& folder,bool before){
    std::wstring exe(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    CHECK(n>0&&n<exe.size());exe.resize(n);
    auto args=L"\""+exe+L"\" --recovery-child "+(before?L"before":L"after")+L" \""+folder.wstring()+L"\"";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION child{};
    CHECK(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                         folder.c_str(),&startup,&child));
    CloseHandle(child.hThread);
    const auto wait=WaitForSingleObject(child.hProcess,30000);
    DWORD code=0;
    if(wait==WAIT_TIMEOUT)TerminateProcess(child.hProcess,92);
    const BOOL read=GetExitCodeProcess(child.hProcess,&code);
    CloseHandle(child.hProcess);
    CHECK(wait==WAIT_OBJECT_0&&read&&code==(before?81u:82u));
}

void interruptionTests(const fs::path& folder){
    for(bool before:{true,false}){
        const auto dir=folder/(before?L"before":L"after");
        const auto workspace=dir/L"workspace";
        const auto document=dir/L"original"/L"source.fuya";
        Session s;CHECK(s.fresh(document));
        const auto original=s.project.title;
        launchWriter(dir,before);
        auto rows=recovery::list(workspace);
        CHECK(rows.size()==1&&!recovery::owned(rows[0])&&rows[0].sequence==(before?1:2));
        auto interrupted=rows[0];
        auto pending=[&]{
            size_t count=0;
            for(auto& e:fs::directory_iterator(workspace/L"recovery"))
                count+=e.path().filename().native().starts_with(L".partial-");
            return count;
        };
        CHECK(pending()==(before?1:0));
        Session copy;std::string error;
        CHECK(recovery::restore(interrupted,copy,error)&&error.empty());
        CHECK(copy.project.title==(before?"first committed":"second committed"));
        CHECK(copy.project.assets.front().data==(before?"-- version 1\n":"-- version 2\n"));
        CHECK(copy.document!=document&&copy.document.parent_path().parent_path()==workspace/L"recovered");
        // Reopening the same source in another editor must not erase an
        // unreviewed branch. Saving the local branch retires only that one.
        s.project.title="live editor";
        CHECK(recovery::checkpoint(workspace,document,s.project,error));
        CHECK(pending()==0);
        CHECK(recovery::list(workspace).size()==2&&recovery::discard(workspace,document));
        rows=recovery::list(workspace);
        CHECK(rows.size()==1&&rows.front().snapshot==interrupted.snapshot);
        CHECK(recovery::discard(workspace,interrupted)&&recovery::list(workspace).empty());
        CHECK(s.open(document)&&s.project.title==original&&s.project.assets.empty());
        CHECK(fs::exists(copy.document)&&!fs::exists(document.parent_path()/L"assets"/L"crash.lua"));
    }
    std::cout<<"Recovery process termination passed before and after publication.\n";
}

void generationTests(const fs::path& dir){
    const auto workspace=dir/L"workspace",document=dir/L"source.fuya";
    Session session,copy;CHECK(session.fresh(document));
    std::string error;
    auto save=[&](const char* title){
        session.project.title=title;
        CHECK(recovery::checkpoint(workspace,document,session.project,error));
        auto list=recovery::list(workspace);
        CHECK(list.size()==1&&list.front().title==title);
        return list.front();
    };
    auto marker=[](const auto& e){return e.snapshot.parent_path()/L"origin.dat";};
    auto first=save("alpha");
    // Filesystem timestamps may be coarse or move backwards.
    fs::last_write_time(marker(first),first.time+std::chrono::hours(24));
    const auto locked=CreateFileW((workspace/L"recovery"/L".write.lock").c_str(),
        GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    CHECK(locked!=INVALID_HANDLE_VALUE);
    const bool denied=!recovery::checkpoint(workspace,document,session.project,error)&&
                      !recovery::discard(workspace,document);
    CloseHandle(locked);
    CHECK(denied&&recovery::list(workspace).at(0).snapshot==first.snapshot);
    auto second=save("beta");
    CHECK(second.sequence>first.sequence&&!second.writer.empty());
    CHECK(!recovery::checkpoint(workspace,document,session.project,error,[]{return false;}));
    CHECK(recovery::list(workspace).front().snapshot==second.snapshot);
    write(second.snapshot,"truncated");
    auto third=save("gamma");
    CHECK(fs::exists(first.snapshot)&&!fs::exists(second.snapshot));
    // A damaged marker must fall back even if the launcher is already open.
    auto index=readScript(marker(third));
    CHECK(index.starts_with("FYRC2\n"));
    std::string damaged=index;
    damaged.back()^=1;
    write(marker(third),damaged);
    CHECK(recovery::restore(third,copy,error)&&copy.project.title=="alpha");
    CHECK(recovery::list(workspace).front().snapshot==first.snapshot);
    write(marker(third),"FYRC2\n");
    CHECK(recovery::restore(third,copy,error)&&copy.project.title=="alpha");
    write(marker(third),index);
    CHECK(recovery::discard(workspace,first));
    CHECK(!fs::exists(first.snapshot)&&fs::exists(third.snapshot));
    CHECK(!recovery::restore(first,copy,error)&&copy.project.title=="alpha");
    // A previous-version FYRC1 index remains readable.
    std::string v1="FYRC1\n"+index.substr(22,16)+utf8(document.wstring())+'\0'+third.title;
    write(marker(third),v1);
    auto legacy=recovery::list(workspace);
    CHECK(legacy.size()==1&&legacy.front().writer.empty()&&!legacy.front().sequence);
    CHECK(recovery::restore(legacy.front(),copy,error)&&copy.project.title=="gamma");
    CHECK(recovery::discard(workspace,legacy.front())&&recovery::list(workspace).empty());
    // Include non-ASCII filenames in unsorted order. Verification must
    // not depend on directory enumeration or on the writer's asset order.
    session.project.assets.push_back({"z.lua",Kind::Lua,"-- version A\n"});
    session.project.assets.push_back({"星.lua",Kind::Lua,"-- version B\n"});
    session.project.assets.push_back({"a.lua",Kind::Lua,"-- version C\n"});
    auto inventory=save("asset inventory");
    CHECK(recovery::restore(inventory,copy,error)&&copy.project.assets.size()==3);
    CHECK(copy.project.assets[1].data=="-- version B\n");
    CHECK(recovery::discard(workspace,inventory));
    // Two independently damaged payloads must leave the current session intact.
    auto a=save("draft 1"),b=save("draft 2");
    write(a.snapshot,"x");write(b.snapshot,"y");
    auto active=copy.document;
    CHECK(!recovery::restore(b,copy,error)&&!error.empty()&&copy.document==active&&copy.project.title=="asset inventory");
    CHECK(recovery::discard(workspace,b));
    auto newer=save("reopened");
    CHECK(recovery::discard(workspace,b)&&fs::exists(newer.snapshot));
    auto extra=newer.snapshot.parent_path()/L"manual-note.keep";
    write(extra,"preserve");
    CHECK(!recovery::discard(workspace,newer)&&fs::exists(newer.snapshot)&&fs::exists(extra));
    CHECK(recovery::restore(newer,copy,error)&&copy.project.title=="reopened");
    std::cout<<"Recovery sequence, payload, metadata, cancellation and legacy checks passed.\n";
}

// Real unhandled exceptions are raised only in these disposable children.
// The editor/player do not expose a fault injection command. Installing
// handlers first also proves that the recorder chains its predecessors.
constexpr DWORD diagnosticCode=0xe0465951u;
LONG WINAPI finishDiagnostic(EXCEPTION_POINTERS* fault){
    ExitProcess(fault->ExceptionRecord->ExceptionCode==diagnosticCode?71u:97u);
}
int diagnosticChild(std::wstring_view mode,const fs::path& folder){
    using namespace fuya::diagnostics;
    SetErrorMode(SEM_NOGPFAULTERRORBOX|SEM_FAILCRITICALERRORS);
    SetUnhandledExceptionFilter(finishDiagnostic);
    std::set_terminate([]{ExitProcess(72);});
    const bool dump=mode==L"dump"||mode==L"occupied";
    CHECK(SetEnvironmentVariableW(L"FUYA_MINIDUMP",dump?L"1":L"0"));
    auto host=mode==L"player"?Host::Player:Host::Editor;
    CHECK(install(host,folder)==(mode!=L"unwritable"));
    if(mode==L"normal")return 0;
    if(mode==L"occupied")write(fuya::diagnostics::detail::state.dumpPath,"untouched");
    if(mode==L"collision")write(fuya::diagnostics::detail::state.reportPath,"untouched");
    if(mode==L"terminate")std::terminate();
    RaiseException(diagnosticCode,EXCEPTION_NONCONTINUABLE,0,nullptr);
    return 98;
}
void runDiagnostic(const fs::path& folder,std::wstring_view mode){
    std::wstring exe(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    CHECK(n>0&&n<exe.size());exe.resize(n);
    auto args=L"\""+exe+L"\" --diagnostic-child "+std::wstring(mode)+L" \""+folder.wstring()+L"\" --test-private-argument";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION child{};
    CHECK(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                         folder.parent_path().c_str(),&startup,&child));
    CloseHandle(child.hThread);
    const auto wait=WaitForSingleObject(child.hProcess,20000);
    if(wait==WAIT_TIMEOUT)TerminateProcess(child.hProcess,93);
    DWORD code{};
    const auto read=GetExitCodeProcess(child.hProcess,&code);
    CloseHandle(child.hProcess);
    CHECK(wait==WAIT_OBJECT_0&&read&&code==(mode==L"normal"?0u:mode==L"terminate"?72u:71u));
}

void inspectDump(const fs::path& file){
    std::ifstream input(file,std::ios::binary);
    MINIDUMP_HEADER header{};
    CHECK(input.read(reinterpret_cast<char*>(&header),sizeof(header)));
    CHECK(header.Signature==MINIDUMP_SIGNATURE&&header.NumberOfStreams>0&&header.NumberOfStreams<100);
    input.seekg(header.StreamDirectoryRva);
    for(ULONG n=0;n<header.NumberOfStreams;++n){
        MINIDUMP_DIRECTORY entry{};
        CHECK(input.read(reinterpret_cast<char*>(&entry),sizeof(entry)));
        if(entry.StreamType!=ExceptionStream)continue;
        MINIDUMP_EXCEPTION_STREAM fault{};
        input.seekg(entry.Location.Rva);
        CHECK(input.read(reinterpret_cast<char*>(&fault),sizeof(fault)));
        CHECK(fault.ExceptionRecord.ExceptionCode==diagnosticCode&&fault.ThreadId);
        return;
    }
    throw std::runtime_error("no minidump exception stream");
}
void diagnosticTests(const fs::path& folder){
    using fuya::diagnostics::latest;
    fs::create_directories(folder);
    const auto root=folder/L"diagnostics-private-path";
    runDiagnostic(root,L"normal");CHECK(fs::is_empty(root));
    runDiagnostic(root,L"player");
    const auto summary=latest(root);
    CHECK(!summary.file.empty()&&summary.text.starts_with("format=FYCR1\nhost=player"));
    CHECK(summary.text.find("engine="+std::string(fuya::diagnostics::version)+"\n")!=std::string::npos);
    CHECK(summary.text.find("exception=0xE0465951\n")!=std::string::npos);
    CHECK(summary.text.find("\nrva=0x")!=std::string::npos&&summary.text.ends_with("dump=off\n"));
    CHECK(summary.text.find("private")==std::string::npos&&summary.text.find('\\')==std::string::npos);
    CHECK(!fs::exists(fs::path(summary.file).replace_extension(L".dmp")));
    runDiagnostic(root,L"dump");
    const auto report=latest(root);
    CHECK(report.file!=summary.file&&report.text.starts_with("format=FYCR1\nhost=editor"));
    CHECK(report.text.ends_with("dump=ready\n"));
    inspectDump(fs::path(report.file).replace_extension(L".dmp"));
    CHECK(readScript(summary.file)==summary.text);
    write(root/L"fuya-editor-broken.txt","format=FYCR1\n");
    write(root/L"fuya-editor-too-long.txt",std::string(4096,'-'));
    CHECK(latest(root).file==report.file);
    const auto blocked=folder/L"blocked";
    write(blocked,"untouched");
    runDiagnostic(blocked,L"unwritable");CHECK(readScript(blocked)=="untouched");
    const auto collision=folder/L"collision";
    runDiagnostic(collision,L"collision");
    CHECK(latest(collision).file.empty()&&readScript(fs::directory_iterator(collision)->path())=="untouched");
    const auto occupied=folder/L"occupied";
    runDiagnostic(occupied,L"occupied");
    const auto failed=latest(occupied);
    CHECK(failed.text.ends_with("dump=failed\n"));
    CHECK(readScript(fs::path(failed.file).replace_extension(L".dmp"))=="untouched");
    const auto terminated=folder/L"terminate";
    runDiagnostic(terminated,L"terminate");
    CHECK(latest(terminated).text.find("exception=0xE0465954")!=std::string::npos);
    std::cout<<"Diagnostics passed: clean exit, SEH, terminate, private summary, minidump exception stream, "
                 "chaining, discovery, unavailable folder, collision and dump failure.\n";
}

void scaleTests(const fs::path& folder){
    Session session;
    session.document=folder/L"scale.fuya";
    auto& p=session.project;
    const std::string body="-- staged asset\n";
    for(int i=0;i<4096;++i)p.assets.push_back({"test"+std::to_string(i)+".lua",Kind::Lua,body});
    p.space.adventure=true;p.space.objects.emplace_back().role=Role3D::Player;
    p.assets[100].name="slash.wav";p.assets[100].kind=Kind::Audio;
    p.space.frontier.canopy=p.assets[3000].name;
    auto& track=p.space.objects.emplace_back().tracks.emplace_back();
    track.events.push_back({.5f,3,p.assets.back().name});
    AssetCatalog catalog;
    CHECK(scanCatalog(catalog,session)&&catalog.entries.size()==4096&&catalog.writes==4096);
    CHECK(catalog.find("slash.wav")->links.size()==1);
    CHECK(catalog.redundant==body.size()*4095&&catalog.find("test3000.lua")->links.size()==1);
    CHECK(catalog.find("test4095.lua")->links.size()==1&&catalog.find("test3001.lua")->links.empty());
    CHECK(scanCatalog(catalog,session)&&!catalog.readCount&&!catalog.writes);
    std::vector<std::string> ids;
    for(auto& row:catalog.entries)ids.push_back(row.id);
    CHECK(organizeAssets(catalog,ids,"World")&&catalog.collections.size()==4096);
    CHECK(organizeAssets(catalog,ids,"")&&catalog.collections.empty());
    std::cout<<"4096 records indexed, "<<catalog.redundant<<" duplicate bytes, no rescan writes.\n";
}
} // namespace

int wmain(int argc,wchar_t** argv){
    try{
        if(argc==5&&std::wstring_view(argv[1])==L"--diagnostic-child")
            return diagnosticChild(argv[2],argv[3]);
        if(argc==2&&std::wstring_view(argv[1])==L"--crash-diagnostics"){
            auto path=fs::absolute(__FILE__).parent_path().parent_path()/L".codex"/L"phase37"/L"crash"/
                (L"test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
            diagnosticTests(path);
            return 0;
        }
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
    const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try{
        if(argc==4&&std::wstring_view(argv[1])==L"--recovery-child")
            return writerProcess(argv[3],std::wstring_view(argv[2])==L"before");
        const bool recoveryOnly=argc==2&&std::wstring_view(argv[1])==L"--recovery-only";
        CHECK(argc==1||recoveryOnly);
        auto path=fs::absolute(__FILE__).parent_path().parent_path()/L".codex"/L"phase36"/L"recovery"/
            (L"test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        if(!recoveryOnly){
            pluginTests(path/L"plugins");contractTests(path/L"contracts");
            catalogTests(path/L"catalog");scaleTests(path/L"scale");
            componentCatalogTests(path/L"component-catalog");
            std::cout<<"Extension host and SQLite catalog checks passed.\n";
        }
        recoveryTests(path/L"recovery");
        generationTests(path/L"generations");
        interruptionTests(path/L"interrupted");
    }catch(const std::exception& e){
        std::cerr<<e.what()<<'\n';
        if(SUCCEEDED(co))CoUninitialize();return 1;
    }
    if(SUCCEEDED(co))CoUninitialize();
    return 0;
}
