#include "fuya/stream.hpp"

#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <chrono>
#include <future>
#include <stop_token>
#include <set>
#include <stdexcept>
#include <utility>

namespace fuya::studio {

// Shares the importer's validation, COM initialization and format limits.
void prepareStreamAsset(Asset&, std::size_t& remaining,bool borrowMapped);

namespace {

using Names = std::set<std::string, std::less<>>;
using Batch = std::vector<Asset>;

std::size_t sizeOf(const Asset& a) {
    return a.payload().size();
}

Names references(const Scene& scene) {
    Names names;
    auto add=[&](const std::string& name) {
        if (!name.empty() && !names.contains(name)) names.insert(name);
    };
    for (const auto& e : scene.entities) add(e.image);
    if (scene.space.enabled) {
        add(scene.space.terrain.grass);
        add(scene.space.terrain.rock);
        if(scene.space.frontier.enabled)add(scene.space.frontier.canopy);
        for (const auto& o : scene.space.objects) {
            if(scene.space.frontier.enabled&&o.streamed&&o.role==Role3D::Decor)continue;
            add(o.mesh);add(o.body.source);
            add(o.albedoMap);
            add(o.normalMap);
            add(o.metalRoughMap);
            add(o.aoMap);
            add(o.emissiveMap);
        }
    }
    return names;
}

const Scene* predict(const Project& p, const Scene& current) {
    if(current.space.frontier.enabled)return nullptr;
    const auto follow=[&](int id) -> const Scene* {
        return id && id != current.sceneId ? p.scene(id) : nullptr;
    };
    if (auto* s=follow(current.onWin)) return s;
    for (auto& e : current.entities)
        if (e.visible && e.shape==Shape::Button)
            if (auto* s=follow(e.target)) return s;
    return follow(current.onLose);
}

std::size_t pixels(const Asset& a) {
    return a.decoded ? a.decoded->rgba.size() : 0;
}

bool matches(const Project& p,const Asset& asset) {
    const auto* src=p.asset(asset.name);
    if(!src||src->kind!=asset.kind)return false;
    if(asset.mappedRevision)return src->originalMapping()&&src->mappedRevision==asset.mappedRevision;
    return src->payload()==asset.payload();
}

Asset snapshot(const Project& p, const std::string& name) {
    const auto* a=p.asset(name);
    if (!a || (a->kind!=Kind::Image && a->kind!=Kind::Mesh))
        throw std::runtime_error("Missing visual asset: " + name);
    // Own a snapshot of editable bytes before handing it to the worker.
    // The EXE path instead copies only its process-lifetime mapped view.
    Asset result{a->name,a->kind,{}};
    if(a->originalMapping()){
        result.mapped=a->mapped;
        result.mappedRevision=a->mappedRevision;
    }else result.data.assign(a->payload()); // detach before queuing work
    return result;
}

// Reserve optional RGBA bytes in canonical resource order, before workers
// race to decode. IHDR is a cost hint only. The importer still validates the
// entire PNG, checks actual WIC dimensions and enforces each asset's ticket.
std::size_t reservePixels(const Asset& asset,std::size_t& budget) {
    const std::string_view data=asset.mapped.empty()?std::string_view(asset.data):asset.mapped;
    if(asset.kind!=Kind::Image || data.size()<24 || data.substr(12,4)!="IHDR")return 0;
    auto read=[&](std::size_t p){
        unsigned result=0;
        for(std::size_t i=0;i<4;++i)result=(result<<8)|static_cast<unsigned char>(data[p+i]);
        return result;
    };
    unsigned w=read(16),h=read(20);
    if(!w||!h||w>4096||h>4096)return 0;
    const std::size_t bytes=std::size_t(w)*h*4;
    if(bytes>budget)return 0;
    budget-=bytes;
    return bytes;
}

// Each worker owns a distinct slot. Only the owner publishes completed
// assets. Queued callbacks hold a weak reference so discarded batches do
// not accumulate behind unrelated work in the shared pool.
struct DecodeBatch {
    struct Slot {
        std::size_t allowance{};
        std::exception_ptr error;
        bool background{};
    };
    Batch assets;
    std::vector<Slot> slots;
    std::vector<std::size_t> order;
    std::atomic<std::size_t> cursor{},outstanding{};
    std::size_t compressed{},reserved{};
    bool borrowMapped{};

    void plan(std::size_t budget) {
        slots.resize(assets.size());
        order.reserve(assets.size());
        for(std::size_t i=0;i<assets.size();++i){
            compressed+=sizeOf(assets[i]);
            slots[i].allowance=reservePixels(assets[i],budget);
            reserved+=slots[i].allowance;
            order.push_back(i);
        }
        // Start larger imports first without changing publication order.
        std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){
            return sizeOf(assets[a])>sizeOf(assets[b]);
        });
        outstanding.store(order.size());
    }

    void run(bool background) noexcept {
        MemoryScope scope(MemoryTag::Streaming);
        for(;;){
            const auto n=cursor.fetch_add(1);
            if(n>=order.size())return;
            const auto i=order[n];
            auto& slot=slots[i];
            slot.background=background;
            try {
                // WIC and its COM scope are constructed in this importer
                // call, never moved between threads. No graphics calls here.
                prepareStreamAsset(assets[i],slot.allowance,borrowMapped);
            } catch (...) {slot.error=std::current_exception();}
            if(outstanding.fetch_sub(1)==1)outstanding.notify_all();
        }
    }

    void finish(bool discard) noexcept {
        if(discard){
            const auto claimed=cursor.exchange(order.size());
            if(claimed<order.size())outstanding.fetch_sub(order.size()-claimed);
        }else{
            // Take work still in the queue instead of waiting for the whole
            // pool. Also works if the binding thread is itself a worker.
            run(false);
        }
        while(auto count=outstanding.load())outstanding.wait(count);
    }

    void demand(std::size_t budget) {
        if(assets.empty())return;
        plan(budget);
        // Bound live parser scratch independently of the global core count.
        taskPool().parallelFor(std::min<std::size_t>(3,assets.size()),1,
            [&](std::size_t,std::size_t){run(false);},TaskPriority::Normal);
        // Report the first authored failure consistently, even if a later
        // task finished first. All previous scene objects remain untouched.
        for(auto& slot:slots)if(slot.error)std::rethrow_exception(slot.error);
    }
};

} // namespace

#include "regions.inl"

struct SceneStream::Impl {
    std::unique_ptr<RegionStream> regions;
    Project active;
    Names current;
    StreamProfile stats;
    Batch ready;
    std::shared_ptr<DecodeBatch> job;
    const Project* owner{};
    const Scene* bound{};
    bool immutable{};

    explicit Impl(StreamBudget budget,std::uint64_t generation=0) {
        stats.budget=budget;stats.generation=generation;
    }

    void directory(const Project& p) {
        owner=&p;
        immutable=true;
        stats.sourceBytes=0;
        for(const auto& a:p.assets){
            if(a.kind!=Kind::Image&&a.kind!=Kind::Mesh)continue;
            stats.sourceBytes+=sizeOf(a);
            if(!a.originalMapping())immutable=false;
        }
        immutable=immutable&&stats.sourceBytes!=0;
    }

    ~Impl() {
        if(job)job->finish(true);
    }

    void peaks() {
        stats.peakPayloadBytes=std::max(stats.peakPayloadBytes,
            stats.residentBytes+stats.readyBytes+stats.pendingBytes);
        stats.peakDecodedBytes=std::max(stats.peakDecodedBytes,
            stats.decodedBytes+stats.readyDecodedBytes);
    }

    void poll(bool wait) {
        if(!job)return;
        if(job->outstanding.load()){
            if(!wait)return;
            const auto start=std::chrono::steady_clock::now();
            job->finish(false);
            stats.waitMs+=std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count();
        }
        // Move only complete entries in stable name order. Failed predictions
        // are retried normally if and when the caller enters that scene.
        for(std::size_t i=0;i<job->slots.size();++i){
            const auto& slot=job->slots[i];
            if(slot.error){++stats.prefetchFailures;continue;}
            auto& asset=job->assets[i];
            stats.readyBytes+=sizeOf(asset);
            stats.readyDecodedBytes+=pixels(asset);
            ++stats.prefetched;
            if(slot.background)++stats.asyncAssets;
            ready.push_back(std::move(asset));
        }
        job.reset();
        stats.pending=false;
        stats.pendingBytes=stats.pendingDecodedBytes=0;
        peaks();
    }

    void releaseReady() {
        Batch{}.swap(ready);
        stats.readyBytes=stats.readyDecodedBytes=0;
    }

    void trim() {
        if(!job&&ready.empty())return;
        if(job){
            job->finish(true);
            job.reset();
            stats.pending=false;
            stats.pendingBytes=stats.pendingDecodedBytes=0;
        }
        ++stats.cancelled;
        releaseReady();
    }

    bool queue(const Project& p,const Scene* target,bool startup=false) {
        stats.next=target?target->sceneId:0;
        if(!target||(!startup&&!stats.budget.prefetchBytes))return false;
        try {
            auto batch=std::make_shared<DecodeBatch>();
            batch->borrowMapped=stats.budget.borrowMapped;
            auto left=stats.budget.prefetchBytes;
            for(const auto& name:references(*target)){
                if(current.contains(name))continue;
                const auto* a=p.asset(name);
                if(!a||(!startup&&sizeOf(*a)>left)||(a->kind!=Kind::Image&&a->kind!=Kind::Mesh)){
                    ++stats.prefetchSkipped;
                    continue;
                }
                if(!startup)left-=sizeOf(*a);
                batch->assets.push_back(snapshot(p,name));
            }
            if(batch->assets.empty())return false;
            batch->plan(stats.budget.decodedBytes-stats.decodedBytes);
            ready.reserve(batch->assets.size());
            auto& pool=taskPool();
            const auto lanes=std::min({batch->assets.size(),pool.workerCount(),std::size_t(startup?3:2)});
            const auto priority=startup?TaskPriority::Normal:TaskPriority::Background;
            auto launch=[weak=std::weak_ptr<DecodeBatch>(batch)](){
                if(auto task=weak.lock())task->run(true);
            };
            job=std::move(batch);
            std::size_t submitted=0;
            for(;submitted<lanes;++submitted){
                if(!pool.trySubmit(launch,priority))break;
                ++stats.asyncTasks;
            }
            if(!submitted){
                // Saturation, nested submission and a single-core fallback
                // all leave mandatory imports for the next bind.
                ++stats.asyncRejected;
                job.reset();
                releaseReady();
                return false;
            }
            stats.pending=true;
            stats.pendingBytes=job->compressed;
            stats.pendingDecodedBytes=job->reserved;
            stats.peakPendingDecodedBytes=std::max(stats.peakPendingDecodedBytes,job->reserved);
            peaks();
            return true;
        }catch(const std::exception&){
            // Preparation is optional. A failed allocation or task submission
            // must not turn an already committed scene into a failed bind.
            if(job)job->finish(true);
            job.reset();
            releaseReady();
            ++stats.prefetchFailures;
            return false;
        }
    }

    const Project& bind(const Project& p,const Scene& scene,bool verify,
                        std::size_t outgoing=0,bool deferQueue=false) {
        ++stats.referenceScans;
        auto names=references(scene);
        auto* target=predict(p,scene);
        if (bound==&scene && scene.sceneId==stats.scene && names==current &&
            stats.next==(target?target->sceneId:0) && !regions &&
            (!verify||immutable||std::all_of(active.assets.begin(),active.assets.end(),
                [&](const Asset& a){return matches(p,a);}))) {
            active.width=p.width;
            active.height=p.height;
            poll(false);
            return active;
        }

        if (stats.next==scene.sceneId) poll(true);
        else trim();

        // Validate and reserve the entire destination before moving any live
        // asset or retiring region pages. Outgoing images still occupy memory
        // during this transition. Excess PNGs use the compressed fallback.
        auto remaining=stats.budget.decodedBytes;
        for(auto charge:{stats.decodedBytes,stats.readyDecodedBytes,outgoing}){
            if(charge>remaining)throw std::logic_error("Image budget accounting mismatch");
            remaining-=charge;
        }
        DecodeBatch cold;
        cold.borrowMapped=stats.budget.borrowMapped;
        Batch next;
        cold.assets.reserve(names.size());
        next.reserve(names.size());
        std::vector<Asset*> selected;
        selected.reserve(names.size());
        std::size_t payload=0,decoded=0,shared=0,mapped=0;
        unsigned reused=0,hits=0;
        {
            // String views must be retired before moving their owning assets.
            std::unordered_map<std::string_view,Asset*> held,prepared;
            // A name is not a content version. A predicted import can complete
            // after a replacement or deletion in the editable project.
            auto index=[&](auto& table,Asset& a){
                if(!immutable&&names.contains(a.name)&&!matches(p,a)){++stats.staleAssets;return;}
                table.emplace(a.name,&a);
            };
            for(auto& a:active.assets)index(held,a);
            for(auto& a:ready)index(prepared,a);
            for (const auto& name:names) {
                Asset* a;
                if (auto it=held.find(name);it!=held.end()) {
                    a=it->second;
                    ++reused;
                    shared+=sizeOf(*a);
                } else if (auto hit=prepared.find(name);hit!=prepared.end()) {
                    a=hit->second;
                    ++hits;
                } else {
                    a=&cold.assets.emplace_back(snapshot(p,name));
                }
                payload+=sizeOf(*a);
                selected.push_back(a);
            }
        }
        stats.demandJobs+=unsigned(cold.assets.size());
        cold.demand(remaining);
        for(const auto* a:selected){
            decoded+=pixels(*a);
            mapped+=a->mapped.size();
        }

        if(regions&&regions->pending)++stats.regionCancelled;
        regions.reset();
        stats.levels={};
        stats.terrainBytes=0;
        stats.streaming=false;
        stats.cells=stats.instances=stats.cellX=stats.cellZ=0;
        for (auto* a:selected) next.push_back(std::move(*a));
        stats.hits+=hits;
        stats.misses+=unsigned(cold.assets.size());
        stats.reused+=reused;
        stats.evicted+=unsigned(active.assets.size())-reused;
        stats.evictedBytes+=stats.residentBytes-shared;
        active.assets=std::move(next);
        active.width=p.width;
        active.height=p.height;
        current=std::move(names);
        bound=&scene;
        releaseReady();
        stats.residentCount=unsigned(active.assets.size());
        stats.scene=active.sceneId=scene.sceneId;
        stats.residentBytes=payload;
        stats.mappedBytes=mapped;
        stats.decodedBytes=decoded;
        peaks();
        if(!immutable)directory(p);
        if(!deferQueue)queue(p,target);
        return active;
    }
};

SceneStream::SceneStream() : SceneStream(StreamBudget{}) {}
SceneStream::SceneStream(StreamBudget budget) : impl_(std::make_unique<Impl>(budget)) {}
SceneStream::~SceneStream()=default;

void SceneStream::reset(const Project& p) {
    auto fresh=std::make_unique<Impl>(impl_->stats.budget,impl_->stats.generation+1);
    fresh->directory(p);
    impl_=std::move(fresh);
}

void SceneStream::unload() {
    if(!impl_->owner)return;
    impl_=std::make_unique<Impl>(impl_->stats.budget,impl_->stats.generation+1);
}

std::future<void> SceneStream::unloadAsync() {
    if(!impl_->owner)return {};
    auto fresh=std::make_unique<Impl>(impl_->stats.budget,impl_->stats.generation+1);
    auto retired=std::move(impl_->active.assets);
    impl_=std::move(fresh); // cancel pending jobs and detach source references here
    if(retired.empty())return {};
    return taskPool().submit([batch=std::move(retired)]() mutable {
        // Release shared decodes before the future can report completion.
        // No stream, source project, audio voice or device object is captured.
        batch.clear();
    },TaskPriority::Background);
}

bool SceneStream::beginLoad(const Project& p,const Scene& scene) {
    if(impl_->bound||impl_->job||!impl_->ready.empty())return false;
    if(impl_->owner!=&p)reset(p);
    return impl_->queue(p,&scene,true);
}

void SceneStream::trimPrefetch() {
    impl_->trim();
}

std::string SceneStream::regionError()const {
    return impl_->regions?impl_->regions->error:std::string{};
}

bool SceneStream::retryRegion(const Project& p){
    return impl_->owner==&p&&impl_->regions&&impl_->regions->retry(p);
}

const Project& SceneStream::bind(const Project& p, const Scene& scene) {
    return select(p,scene,true);
}

const Project& SceneStream::select(const Project& p,const Scene& scene,bool verify) {
    try {
        if(impl_->owner==&p)return impl_->bind(p,scene,verify);
        // Commit a new project only after every required asset has passed
        // validation. Do not invalidate the caller's active reference on error.
        auto next=std::make_unique<Impl>(impl_->stats.budget,impl_->stats.generation+1);
        next->directory(p);
        impl_->trim();
        next->bind(p,scene,true,impl_->stats.decodedBytes,true);
        impl_=std::move(next);
        impl_->queue(p,predict(p,scene));
        return impl_->active;
    } catch (...) {
        ++impl_->stats.bindFailures;
        throw;
    }
}

const Project& SceneStream::view(const Project& p,const Scene& scene,const Space& live,V3 focus) {
    const bool paged=scene.space.frontier.enabled&&scene.space.terrain.valid();
    const bool cached=impl_->owner==&p&&impl_->bound==&scene&&impl_->stats.scene==scene.sceneId&&
                      (impl_->immutable||(paged&&impl_->regions));
    std::unique_ptr<RegionStream> initial;
    if(paged&&(!cached||!impl_->regions)){
        // Snapshot the directory before retiring the last good scene. Missing
        // region sources are a bind failure, not a partially committed view.
        try{initial=std::make_unique<RegionStream>(p,scene.space,references(scene),impl_->stats.budget.borrowMapped);}
        catch(...){++impl_->stats.bindFailures;throw;}
    }
    if(cached){
        ++impl_->stats.cachedViews;
        impl_->poll(false);
    }else select(p,scene,false);
    if(paged){
        auto& pages=impl_->regions;
        if(initial)pages=std::move(initial);
        pages->update(focus,live,impl_->active.assets,impl_->stats);
        impl_->peaks();
    }else{live.scenery.reset();live.pages.reset();}
    return impl_->active;
}

StreamProfile SceneStream::profile() const {
    impl_->poll(false);
    return impl_->stats;
}

} // namespace fuya::studio
