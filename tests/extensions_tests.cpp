#include "extensions.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <iostream>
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

int main(){
    const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try{
        auto path=fs::absolute(__FILE__).parent_path().parent_path()/L".codex"/L"tools7"/
            (L"test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        pluginTests(path/L"plugins");catalogTests(path/L"catalog");scaleTests(path/L"scale");
        std::cout<<"Extension host and SQLite catalog checks passed.\n";
    }catch(const std::exception& e){
        std::cerr<<e.what()<<'\n';
        if(SUCCEEDED(co))CoUninitialize();return 1;
    }
    if(SUCCEEDED(co))CoUninitialize();
    return 0;
}
