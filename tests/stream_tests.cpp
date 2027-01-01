#include "fuya/gltf.hpp"
#include "fuya/stream.hpp"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
using namespace fuya::studio;
using namespace std::chrono_literals;

void check(bool ok,const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}

// A 1 x 1 RGBA fixture shared with project_tests.
constexpr unsigned char blue[]{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,
    8,6,0,0,0,31,21,196,137,0,0,0,16,73,68,65,84,120,1,1,5,0,250,255,
    0,112,170,255,255,6,192,3,25,143,29,36,42,0,0,0,0,73,69,78,68,174,66,96,130
};

Project sample() {
    Project p;
    std::string png(reinterpret_cast<const char*>(blue),sizeof(blue));
    p.assets={{"title.png",Kind::Image,png},
              {"ranger.glb",Kind::Mesh,heroGlb(false)},
              {"ruin.obj",Kind::Mesh,"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"},
              {"mask.png",Kind::Image,png},
              {"unused.png",Kind::Image,png},
              {"logic.lua",Kind::Lua,"function start() end"}};
    Entity cover;cover.id=1;cover.name="Cover";cover.shape=Shape::Sprite;cover.image="title.png";
    Entity button;button.id=2;button.name="Play";button.shape=Shape::Button;button.target=2;
    p.entities={cover,button};
    Scene field;field.sceneId=2;field.space.enabled=true;field.onWin=3;
    Object3D hero;hero.id=1;hero.name="Hero";hero.shape=Mesh3D::Model;hero.mesh="ranger.glb";
    hero.normalMap="mask.png";hero.aoMap="mask.png";
    field.space.objects.push_back(hero);
    Scene fort=field;fort.sceneId=3;fort.onWin=0;
    auto pillar=hero;pillar.id=2;pillar.mesh="ruin.obj";pillar.name="Column";
    fort.space.objects.push_back(pillar);
    p.scenes={field,fort};
    return p;
}

StreamProfile settled(SceneStream& stream) {
    const auto until=std::chrono::steady_clock::now()+10s;
    while (stream.profile().pending && std::chrono::steady_clock::now()<until)
        std::this_thread::sleep_for(1ms);
    auto stats=stream.profile();
    check(!stats.pending && !stats.pendingBytes,"prefetch worker did not settle");
    return stats;
}

void test(const Project& p) {
    SceneStream stream;
    stream.reset(p);
    const auto& splash=stream.bind(p,p);
    auto* img=splash.asset("title.png");
    check(splash.assets.size()==1 && img && img->decoded && img->decoded->width==1 &&
          img->decoded->rgba==std::vector<unsigned char>{112,170,255,255},"decode title sprite");
    std::weak_ptr<const ImagePixels> lifetime=img->decoded;
    auto stats=settled(stream);
    check(stats.readyDecodedBytes==4 && stats.peakDecodedBytes==8 &&
          stats.peakPayloadBytes==stats.residentBytes+stats.readyBytes,"prefetch memory high water");
    check(stats.scene==1 && stats.next==2 && stats.residentCount==1 && stats.prefetched==2 &&
          stats.readyBytes>0 && stats.residentBytes+stats.readyBytes<stats.sourceBytes,
          "ready without entering predicted scene, avoid unrelated assets");
    Space live;
    for (int n=0;n<120;++n)
        check(&stream.view(p,p,live,{})==&splash,"stable view keeps active project");
    stats=stream.profile();
    if (!p.asset("title.png")->mapped.empty())
        check(stats.cachedViews==120 && stats.referenceScans==1,"mapped view rebuilt its reference set");
    auto& field=stream.bind(p,*p.scene(2));
    auto* ranger=field.asset("ranger.glb");
    check(lifetime.expired() && field.assets.size()==2 && ranger && ranger->parsedGltf &&
          ranger->parsedGltf->joints && !ranger->data.empty() && ranger->mapped.empty(),
          "promote mapped GLB, release previous scene");
    auto model=ranger->parsedGltf;
    auto& fort=stream.bind(p,*p.scene(3));
    auto* rock=fort.asset("ruin.obj");
    check(rock && rock->parsedObj && rock->parsedObj->size()==3 &&
          fort.asset("ranger.glb")->parsedGltf==model,"OBJ precompute and shared model handoff");
    stats=stream.profile();
    check(stats.evictedBytes==sizeof(blue) && !stats.readyDecodedBytes && !stats.readyBytes,
          "promoted payload and retired bytes");
    check(stats.hits==3 && stats.evicted==1 && stats.reused==2 && stats.misses==1 &&
          stats.residentCount==3 && stats.decodedBytes==4 && !stats.next,
          "accounting for deduplication, eviction and hits");
    stream.bind(p,p);
    auto& skip=stream.bind(p,*p.scene(3));
    check(skip.assets.size()==3 && stream.profile().evicted==5, "out-of-order jump");
    stream.bind(p,p);
    stream.reset(p);
    check(!stream.profile().scene && !stream.profile().pending, "reset during speculative work");
}

void testBrokenBranch() {
    auto p=sample();
    p.assets[1].data="broken model";
    p.assets[4].data="unreferenced image";
    SceneStream stream;
    stream.reset(p);
    stream.bind(p,p);
    bool failed=false;
    try {stream.bind(p,*p.scene(2));} catch (const std::runtime_error&) {failed=true;}
    auto stats=stream.profile();
    check(failed && stats.scene==1 && stats.prefetchFailures==1 && stats.bindFailures==1 &&
          stream.bind(p,p).asset("title.png"),"defer and isolate malformed branch");
    stream.trimPrefetch();
    check(!stream.profile().readyBytes && !stream.profile().readyDecodedBytes,
          "free prepared assets after failed jump");
}

void budgetAndReclaim(const Project& p) {
    SceneStream stream(StreamBudget{sizeof(blue),4});
    stream.reset(p);
    auto& splash=stream.bind(p,p);
    auto stats=settled(stream);
    check(stats.prefetchSkipped==1 && stats.readyBytes==sizeof(blue) &&
          !stats.readyDecodedBytes && stats.peakDecodedBytes==4 &&
          stats.peakPayloadBytes==2*sizeof(blue),"compressed and decoded budgets are independent");
    auto title=splash.asset("title.png")->decoded;
    stream.trimPrefetch();
    stream.trimPrefetch();
    stats=stream.profile();
    check(stats.cancelled==1 && !stats.pending && !stats.readyBytes && !stats.pendingBytes &&
          title && splash.asset("title.png")->decoded==title,"trim is idempotent and preserves visible assets");
    auto& field=stream.bind(p,*p.scene(2));
    auto* mask=field.asset("mask.png");
    check(mask && !mask->decoded && mask->data.size()==sizeof(blue) && !stream.profile().hits,
          "transition charges outgoing pixels and preserves compressed fallback");
    check(title->rgba.size()==4,"external reference invalidated by eviction");

    SceneStream disabled(StreamBudget{0,0});
    for(int n=0;n<12;++n){
        const auto& current=disabled.bind(p,p);
        check(!current.asset("title.png")->decoded,"zero cache retained image");
        disabled.bind(p,*p.scene(2));
        disabled.bind(p,*p.scene(3));
    }
    stats=disabled.profile();
    check(!stats.peakDecodedBytes && !stats.pending && !stats.prefetched && stats.evictedBytes>0 &&
          stats.peakPayloadBytes==stats.residentBytes,"bounded repeated transitions with caches disabled");
    disabled.reset(p);
    stats=disabled.profile();
    check(!stats.peakPayloadBytes && !stats.evictedBytes && !stats.budget.prefetchBytes &&
          !stats.budget.decodedBytes,"reset preserves policy but clears lifetime counters");
}

void invalidation() {
    auto p=sample();
    Space live;
    SceneStream stream;
    stream.view(p,p,live,{});
    p.entities[0].image="unused.png";
    auto& active=stream.view(p,p,live,{});
    check(active.asset("unused.png") && !active.asset("title.png"),"mutable scene reused stale references");
    auto width=active.width;
    auto old=active.asset("unused.png")->decoded;
    p.width+=16;
    p.entities[0].image="missing.png";
    bool failed=false;
    try { stream.view(p,p,live,{}); } catch (const std::runtime_error&) { failed=true; }
    auto stats=stream.profile();
    check(failed && active.width==width && active.asset("unused.png")->decoded==old &&
          stats.bindFailures==1 && !stats.readyBytes && !stats.pendingBytes && !stats.readyDecodedBytes,
          "failed branch changed the active view or left stale speculative byte counters");
    auto q=sample();
    q.entities[0].image="unused.png";
    auto& another=stream.view(q,q,live,{});
    check(another.asset("unused.png")->decoded!=old && !stream.profile().bindFailures,
          "same scene ID across projects reused stale resources");
}

void startup(const Project& project) {
    SceneStream stream(StreamBudget{0,4});
    const auto& fort=*project.scene(3);
    const bool queued=stream.beginLoad(project,fort);
    check(queued==(fuya::taskPool().workerCount()!=0),"first scene dispatch");
    if(queued){
        check(!stream.beginLoad(project,fort),"duplicate first scene request");
        auto ready=settled(stream);
        check(!ready.scene&&ready.asyncTasks&&ready.asyncAssets==3&&ready.readyDecodedBytes==4&&
              ready.peakPendingDecodedBytes==4&&!ready.pendingDecodedBytes&&ready.readyBytes>0,
              "first scene readiness or reserved PNG bytes");
    }
    const auto& scene=stream.bind(project,fort);
    const auto stats=stream.profile();
    check(scene.assets.size()==3&&scene.asset("mask.png")->decoded&&
          scene.asset("ranger.glb")->parsedGltf&&scene.asset("ruin.obj")->parsedObj&&
          stats.referenceScans==1&&stats.decodedBytes==4&&stats.waitMs>=0&&
          stats.demandJobs==(queued?0u:3u)&&!stream.beginLoad(project,fort),
          "first-scene handoff, including immutable mapped bytes");
}

void deterministicBatch() {
    Project p;
    for(int i=31;i>=0;--i){
        std::string name="image"+std::to_string(100+i)+".png";
        p.assets.push_back({name,Kind::Image,std::string(reinterpret_cast<const char*>(blue),sizeof(blue))});
        Entity sprite;sprite.image=name;p.entities.push_back(std::move(sprite));
    }
    SceneStream stream(StreamBudget{0,12});
    for(int n=0;n<16;++n){
        stream.reset(p);
        if(n%2)stream.beginLoad(p,p);
        const auto& active=stream.bind(p,p);
        check(active.assets.size()==p.assets.size(),"lost parallel batch asset");
        for(std::size_t i=0;i<active.assets.size();++i){
            auto& a=active.assets[i];
            check(a.name==p.assets[p.assets.size()-1-i].name&&bool(a.decoded)==(i<3),
                  "worker completion order changed publication or decoded allowance");
        }
        auto stats=stream.profile();
        check(stats.peakDecodedBytes==12&&stats.decodedBytes==12&&!stats.pending&&!stats.pendingBytes&&
              !stats.readyBytes&&!stats.pendingDecodedBytes,
              "RGBA reservation escaped its per-view limit");
    }
    p.assets[1].data="bad";p.assets[4].data="malformed";
    stream.reset(p);
    stream.beginLoad(p,p);
    bool reported=false;
    try{stream.bind(p,p);}catch(const std::runtime_error& e){
        reported=std::string_view(e.what()).find(p.assets[4].name)!=std::string_view::npos;
    }
    auto stats=stream.profile();
    check(reported&&!stats.scene&&!stats.residentCount&&stats.bindFailures==1,
          "failed parallel bind must diagnose the first invalid name in canonical order");
}

void queuePressure(const Project& p) {
    auto& pool=fuya::taskPool();
    if(!pool.workerCount())return;
    pool.waitIdle();
    // Occupy every worker. A request must still return immediately. Cancellation
    // may not wait for queued callbacks and a mandatory bind can help its own batch.
    std::promise<void> unblock;
    auto gate=unblock.get_future().share();
    std::vector<std::future<void>> blockers;
    for(std::size_t i=0;i<pool.workerCount();++i)
        blockers.push_back(pool.submit([gate]{gate.wait_for(5s);},fuya::TaskPriority::Render));
    const auto until=std::chrono::steady_clock::now()+2s;
    while(pool.stats().running<pool.workerCount()&&std::chrono::steady_clock::now()<until)
        std::this_thread::yield();
    SceneStream stream;
    auto& scene=*p.scene(3);
    const bool first=stream.beginLoad(p,scene);
    auto pending=stream.profile();
    stream.trimPrefetch();
    auto cleared=stream.profile();
    const bool second=stream.beginLoad(p,scene);
    auto& active=stream.bind(p,scene);
    unblock.set_value();
    for(auto& block:blockers)block.get();
    pool.waitIdle();
    check(first&&pending.pending&&pending.pendingDecodedBytes==4&&pending.pendingBytes&&
          !cleared.pending&&!cleared.pendingDecodedBytes&&!cleared.pendingBytes&&cleared.cancelled==1,
          "discard queued loads before worker availability");
    check(second&&active.assets.size()==3&&stream.profile().hits==3&&!stream.profile().asyncAssets,
          "owner should claim queued work without waiting on unrelated jobs");
    auto inside=pool.submit([&]{
        SceneStream nested;
        auto& requested=*p.scene(3);
        bool rejected=!nested.beginLoad(p,requested);
        auto& loaded=nested.bind(p,requested);
        return rejected&&nested.profile().asyncRejected==1&&nested.profile().demandJobs==3&&loaded.assets.size()==3;
    });
    check(inside.get(),"nested worker submission should fall back without deadlock");
}

void regionLifetime(){
    auto& pool=fuya::taskPool();
    if(!pool.workerCount())return;
    Project p;
    p.space.enabled=p.space.paging=p.space.frontier.enabled=true;
    p.space.frontier.radius=1;
    p.space.terrain.n=33;p.space.terrain.span=128;
    p.space.terrain.heights.resize(1089);p.space.terrain.paint.resize(1089);
    SceneStream stream;
    Space live;
    stream.view(p,p,live,{});
    pool.waitIdle();
    stream.view(p,p,live,{});
    check(live.pages&&!live.pages->empty()&&!stream.profile().streaming,"initial region published");
    std::weak_ptr previous(live.pages);

    // The pool owns queued callbacks while every worker is paused. Unloading
    // must release the old page table without waiting for an unrelated worker.
    std::promise<void> release;
    auto gate=release.get_future().share();
    std::vector<std::future<void>> blockers;
    for(std::size_t i=0;i<pool.workerCount();++i){
        std::promise<void> started;
        auto ready=started.get_future();
        blockers.push_back(pool.submit([gate,start=std::move(started)]() mutable {
            start.set_value();gate.wait();
        },fuya::TaskPriority::Render));
        ready.get();
    }
    stream.view(p,p,live,{33,0,0});
    const bool queued=stream.profile().streaming;
    live.pages.reset();
    stream.reset(p);
    const bool retired=previous.expired();
    // Queue a new generation behind the discarded request before unblocking.
    stream.view(p,p,live,{-33,0,0});
    const bool replacement=stream.profile().streaming;
    release.set_value();
    for(auto& blocker:blockers)blocker.get();
    pool.waitIdle();
    stream.view(p,p,live,{-33,0,0});
    const auto stats=stream.profile();
    check(queued&&retired,"discarded task retained old terrain pages");
    check(replacement&&!stats.streaming&&stats.cellX==-2&&stats.built&&live.pages&&!live.pages->empty(),
          "replacement region lost its result or published stale pages");
}

void projectTransactions() {
    auto good=sample(),bad=sample();
    good.entities.resize(1);bad.entities.resize(1);
    SceneStream stream({sizeof(blue),8});
    const auto& old=stream.bind(good,good);
    auto pixels=old.asset("title.png")->decoded;
    const auto first=stream.profile();
    bad.assets[0].data="invalid";
    check(!stream.beginLoad(bad,bad),"startup discarded an active project");
    bool rejected=false;
    try{stream.bind(bad,bad);}catch(const std::runtime_error&){rejected=true;}
    auto failed=stream.profile();
    check(rejected&&failed.generation==first.generation&&failed.bindFailures==1&&
          failed.residentBytes==sizeof(blue)&&failed.decodedBytes==4&&
          old.asset("title.png")->decoded==pixels,"cross-project failure retired live data");

    // A missing paged resource must be diagnosed before the old view is replaced.
    bad.assets[0].data=good.assets[0].data;
    bad.space.enabled=bad.space.paging=bad.space.frontier.enabled=true;
    bad.space.terrain.n=33;bad.space.terrain.span=256;
    bad.space.terrain.heights.resize(1089);bad.space.terrain.paint.resize(1089);
    auto& prop=bad.space.objects.emplace_back();
    prop.id=1;prop.streamed=true;prop.role=Role3D::Decor;prop.mesh="absent.obj";
    Space live;
    rejected=false;
    try{stream.view(bad,bad,live,{});}catch(const std::runtime_error&){rejected=true;}
    check(rejected&&stream.profile().bindFailures==2&&old.asset("title.png")->decoded==pixels,
          "missing atlas file replaced active project");
    bad.space={};
    const auto& replacement=stream.bind(bad,bad);
    auto stats=stream.profile();
    check(stats.generation==first.generation+1&&!stats.bindFailures&&
          replacement.asset("title.png")->decoded!=pixels&&pixels->rgba.size()==4,
          "repaired project leaked old ownership");
    std::weak_ptr<const ImagePixels> weak=replacement.asset("title.png")->decoded;
    stream.unload();
    auto empty=stream.profile();
    stream.unload();
    check(weak.expired()&&empty.generation==stats.generation+1&&
          stream.profile().generation==empty.generation&&!empty.residentBytes&&
          !empty.residentCount&&!empty.sourceBytes&&!empty.decodedBytes&&!empty.pending&&
          !empty.readyBytes&&!empty.terrainBytes&&empty.budget.decodedBytes==8,
          "unload not idempotent or resources retained");
    SceneStream tight({0,4});
    tight.bind(good,good);
    check(!tight.bind(bad,bad).asset("title.png")->decoded,
          "switch ignored transient outgoing PNG allowance");
}

void replacedAssets() {
    auto p=sample();
    const auto& scene=*p.scene(3);
    const std::string original=p.assets[2].data;
    SceneStream stream;
    const bool accepted=stream.beginLoad(p,scene);
    if(accepted)settled(stream);
    // Same name and byte count; a pointer, byte count or timestamp alone
    // cannot validate the delayed publication.
    p.assets[2].data.assign(original.size(),'!');
    bool rejected=false;
    try{stream.bind(p,scene);}catch(const std::runtime_error&){rejected=true;}
    check(rejected&&!stream.profile().scene&&stream.profile().bindFailures==1&&
          (!accepted||stream.profile().staleAssets==1),"stale predicted asset published");
    p.assets[2].data=original;
    const auto& old=stream.bind(p,scene);
    auto model=old.asset("ruin.obj")->parsedObj;
    check(model&&model->size()==3,"fixed asset was not retried");
    p.assets[2].data.assign(original.size(),'!');
    rejected=false;
    try{stream.bind(p,scene);}catch(const std::runtime_error&){rejected=true;}
    check(rejected&&old.asset("ruin.obj")->parsedObj==model,
          "bad same-size replacement invalidated the previous scene");
    p.assets[2].data=original;
    p.assets[2].data[original.find("v 1")+2]='2';
    const auto& next=stream.bind(p,scene);
    check(next.asset("ruin.obj")->data==p.assets[2].data&&
          next.asset("ruin.obj")->parsedObj!=model&&model->size()==3&&
          stream.profile().staleAssets>=2,"same-name replacement reused a stale mesh");
}

void regionFaults(){
    Project p;
    p.space.enabled=p.space.paging=p.space.frontier.enabled=true;
    p.space.frontier.radius=1;p.space.frontier.density=0;
    p.space.terrain.n=33;p.space.terrain.span=256;
    p.space.terrain.heights.resize(1089);p.space.terrain.paint.resize(1089);
    auto& rock=p.space.objects.emplace_back();
    rock.id=1;rock.visible=rock.streamed=true;rock.role=Role3D::Decor;
    rock.pos={82,0,0};rock.albedoMap="stone.png";
    p.assets.push_back({"stone.png",Kind::Image,"broken"});
    SceneStream stream;
    Space live;
    auto& pool=fuya::taskPool();
    auto settle=[&](float x)->const Project&{
        stream.view(p,p,live,{x,0,0});
        pool.waitIdle();
        return stream.view(p,p,live,{x,0,0});
    };
    settle(0);
    auto old=live.pages;
    check(old&&!old->empty()&&live.scenery&&live.scenery->empty(),"initial empty region lost");
    // A completed but superseded failed job cannot leak its exception
    // into the destination selected after a teleport.
    if(pool.workerCount()){
        stream.view(p,p,live,{82,0,0});
        pool.waitIdle();
        stream.view(p,p,live,{});
        check(stream.profile().regionCancelled==1&&!stream.profile().regionFailures&&
              stream.regionError().empty()&&live.pages==old,"superseded region fault published");
    }
    const auto& before=settle(82);
    const auto failed=stream.profile();
    check(failed.regionFailures==1&&!failed.streaming&&!stream.regionError().empty()&&
          !before.asset("stone.png")&&live.pages==old,"failed import retired the old generation");
    for(int n=0;n<90;++n)stream.view(p,p,live,{82,0,0});
    check(stream.profile().regionFailures==1&&stream.profile().asyncTasks==failed.asyncTasks&&
          !stream.profile().streaming,"failed cell retried every frame");
    p.assets[0].data.assign(reinterpret_cast<const char*>(blue),sizeof(blue));
    check(stream.retryRegion(p)&&!stream.retryRegion(p),"region repair ticket was not single-use");
    const auto& repaired=settle(82);
    auto stone=repaired.asset("stone.png");
    check(stone&&stone->decoded&&stream.regionError().empty()&&live.scenery&&
          live.scenery->size()==1&&stream.profile().cellX==2,"region retry did not recover");
    std::weak_ptr<const ImagePixels> image=stone->decoded;
    settle(-82);
    check(image.expired()&&stream.profile().cellDrops==1&&!stream.profile().decodedBytes,
          "evicted region retained decoded pixels");
    auto visible=live.pages;
    stream.unload();
    check(visible&&visible==live.pages&&!stream.profile().terrainBytes,
          "unload invalidated external immutable terrain or retained ownership");
}

void lifecycleCycles(){
    auto p=sample();
    p.entities.resize(1);
    SceneStream stream;
    std::uint64_t generation=0;
    unsigned replaced=0;
    for(int i=0;i<256;++i){
        stream.reset(p);
        if(i%3!=0)stream.beginLoad(p,p);
        if(i%3==1)stream.trimPrefetch();
        const auto& view=stream.bind(p,p);
        const auto* image=view.asset("title.png");
        check(image&&image->decoded,"decoded image missing in reset loop");
        std::weak_ptr<const ImagePixels> pin=image->decoded;
        auto active=stream.profile();
        check(active.generation>generation&&active.decodedBytes==4&&active.residentCount==1,
              "generation reused after reset");
        stream.unload();
        auto unloaded=stream.profile();
        generation=unloaded.generation;
        check(generation>active.generation&&pin.expired()&&!unloaded.pending&&
              !unloaded.pendingBytes&&!unloaded.pendingDecodedBytes&&!unloaded.readyBytes&&
              !unloaded.readyDecodedBytes&&!unloaded.decodedBytes&&!unloaded.residentBytes,
              "stream ownership escaped unload");
        ++replaced;
    }
    std::cout<<"Resource lifecycle: "<<replaced<<" generations, 0 retained image owners\n";
}

void mappedViews(const Project& p){
    StreamBudget policy;
    policy.borrowMapped=true;
    SceneStream first(policy),second(policy);
    first.reset(p);second.reset(p);
    const bool worker=fuya::taskPool().workerCount()!=0;
    const bool one=first.beginLoad(p,p),two=second.beginLoad(p,p);
    check(one==worker&&two==worker,"concurrent mapped asset requests");
    if(worker)check(settled(first).readyBytes==sizeof(blue)&&settled(second).readyBytes==sizeof(blue),
                    "borrowed payload accounting");
    const auto* original=p.asset("title.png");
    const auto* a=first.bind(p,p).asset("title.png");
    const auto* b=second.bind(p,p).asset("title.png");
    check(a&&b&&a->data.empty()&&a->payload().data()==original->mapped.data()&&
          a->mappedRevision==original->mappedRevision&&a->payload().data()==b->payload().data()&&
          a->decoded&&b->decoded&&a->decoded!=b->decoded&&a->decoded->rgba==b->decoded->rgba,
          "shared immutable source with independent decoded textures");
    check(first.profile().mappedBytes==sizeof(blue)&&first.profile().residentBytes==sizeof(blue),
          "mapped content must count toward logical budgets");
    std::weak_ptr<const ImagePixels> outgoing=a->decoded;
    auto retired=first.unloadAsync();
    check(retired.valid()&&!first.profile().mappedBytes,"unload held borrowed bytes");
    const auto& scene=second.bind(p,p.scenes.back());
    check(scene.asset("ranger.glb")->parsedGltf&&scene.asset("ruin.obj")->parsedObj&&
          scene.asset("ranger.glb")->data.empty()&&scene.asset("ruin.obj")->data.empty()&&
          second.profile().mappedBytes==second.profile().residentBytes,
          "mapped GLB and OBJ payloads");
    retired.get();check(outgoing.expired(),"borrowed source pinned prior images");
    // An edited copy and an unrelated temporary mapping must be detached.
    auto copy=p;
    auto& title=*std::find_if(copy.assets.begin(),copy.assets.end(),[](const auto& m){return m.name=="title.png";});
    title.data.assign(title.mapped);
    first.reset(copy);
    const auto* edit=first.bind(copy,copy).asset("title.png");
    check(edit->mapped.empty()&&!edit->mappedRevision&&!first.profile().mappedBytes&&
          edit->payload().data()!=title.data.data(),"non-owning editable asset survived promotion");
    title.data.clear();
    std::string replacement{title.mapped};
    title.mapped=replacement;
    first.reset(copy);
    const auto* tmp=first.bind(copy,copy).asset("title.png");
    check(!tmp->mappedRevision&&!tmp->data.empty()&&tmp->payload().data()!=replacement.data(),
          "transient replacement was borrowed");
    replacement[0]=0;
    check(tmp->payload()[0]!=0,"borrowed invalidated source");
    bool rejected=false;
    try{first.bind(copy,copy);}catch(const std::exception&){rejected=true;}
    check(rejected,"bad replacement silently reused previous view");
}

void immutableRevisions(const Project& p){
    SceneStream first,second;
    const auto* a=first.bind(p,p).asset("title.png");
    const auto* b=second.bind(p,p).asset("title.png");
    check(a&&b&&a->decoded&&b->decoded&&a->decoded!=b->decoded&&a->mappedRevision&&
          a->mappedRevision==b->mappedRevision,"independent decode with shared GPU revision");
    std::weak_ptr<const ImagePixels> pixels=a->decoded;
    first.unload();
    check(pixels.expired(),"GPU revision retained decoded pixels");
    first.reset(p);
    const auto* model=first.bind(p,p.scenes.front()).asset("ranger.glb");
    check(model&&model->parsedGltf&&model->mappedRevision==p.asset("ranger.glb")->mappedRevision&&
          model->mappedRevision!=b->mappedRevision,"immutable models require distinct revisions");

    std::weak_ptr<const GltfModel> oldModel=model->parsedGltf;
    auto released=first.unloadAsync();
    check(released.valid()&&!first.profile().residentBytes,"outgoing stream still bound");
    check(!first.unloadAsync().valid(),"empty stream queued for release twice");
    first.reset(p);
    check(first.bind(p,p).asset("title.png")->decoded!=nullptr,"cannot reuse retiring stream");
    released.get();
    check(oldModel.expired(),"retirement signal preceded model release");
    auto copy=p;
    auto it=std::find_if(copy.assets.begin(),copy.assets.end(),[](const Asset& a){return a.name=="title.png";});
    check(it!=copy.assets.end()&&it->mappedRevision,"mapped fixture");
    auto& image=*it;
    // Corrupt a byte without changing size. A copied token cannot outlive an edit.
    image.data.assign(image.mapped);
    image.data[0]=0;
    // Verify stale mapped bytes do not mask the invalid editable replacement.
    bool rejected=false;
    try{first.bind(copy,copy);}catch(const std::exception&){rejected=true;}
    check(rejected,"edited bytes bypassed validation");
    image.data.assign(image.mapped);
    first.reset(copy);
    check(!first.bind(copy,copy).asset("title.png")->mappedRevision,"editable data inherited mapped revision");
    image.data.clear();
    std::string replacement{image.mapped};
    image.mapped=replacement;
    first.reset(copy);
    check(!first.bind(copy,copy).asset("title.png")->mappedRevision,"replacement mapping inherited revision");
}

void exported(const Project& p) {
    std::wstring self(32768,L'\0');
    const auto n=GetModuleFileNameW(nullptr,self.data(),DWORD(self.size()));
    check(n && n<self.size(),"locate stream tests");
    self.resize(n);
    auto out=fs::current_path()/".codex"/"stream10"/std::to_string(GetTickCount64());
    fs::create_directories(out);
    auto exe=out/L"Stream.exe";
    std::string error;
    if (!exportGame(p,self,exe,error)) throw std::runtime_error(error);
    std::wstring args=L"\""+exe.wstring()+L"\" --embedded";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION proc{};
    check(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
          nullptr,out.c_str(),&startup,&proc)!=FALSE,"launch isolated stream test");
    CloseHandle(proc.hThread);
    DWORD code=1;
    const auto done=WaitForSingleObject(proc.hProcess,30000);
    GetExitCodeProcess(proc.hProcess,&code);
    CloseHandle(proc.hProcess);
    check(done==WAIT_OBJECT_0 && code==0,"streaming from a single EXE");
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--embedded") {
            Project p;std::string error;
            if (!embeddedProject(p,error,true)) throw std::runtime_error(error);
            test(p);budgetAndReclaim(p);startup(p);immutableRevisions(p);mappedViews(p);
            for (auto& a : p.assets) {
                if (a.kind==Kind::Lua) check(!a.data.empty() && a.mapped.empty(),"global Lua");
                else check(a.data.empty() && !a.mapped.empty(),"source remains mapped");
            }
        } else {
            auto p=sample();
            test(p);budgetAndReclaim(p);testBrokenBranch();invalidation();
            startup(p);deterministicBatch();queuePressure(p);regionLifetime();
            projectTransactions();replacedAssets();regionFaults();lifecycleCycles();exported(p);
            std::cout<<"Scene streaming passed: editor, mapped EXE, prefetch, reuse, eviction, error isolation, async handoff, cancellation and deterministic budgets\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';return 1;
    }
}
