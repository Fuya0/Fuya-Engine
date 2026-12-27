#include "fuya/stream.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <set>
#include <stdexcept>
#include <utility>

namespace fuya::studio {

// Shares the importer's validation, COM initialization and format limits.
void prepareStreamAsset(Asset&, std::size_t& remaining);

namespace {

using Names = std::set<std::string, std::less<>>;
using Batch = std::vector<Asset>;
constexpr std::size_t pixelBudget = 64u * 1024 * 1024;
constexpr std::size_t prefetchBudget = 32u * 1024 * 1024;

std::size_t sizeOf(const Asset& a) {
    return a.mapped.empty() ? a.data.size() : a.mapped.size();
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

Asset* find(Batch& batch, const std::string& name) {
    for (auto& a : batch) if (a.name==name) return &a;
    return nullptr;
}

Asset snapshot(const Project& p, const std::string& name) {
    const auto* a=p.asset(name);
    if (!a || (a->kind!=Kind::Image && a->kind!=Kind::Mesh))
        throw std::runtime_error("Missing visual asset: " + name);
    // Own a snapshot of editable bytes before handing it to the worker.
    // The EXE path instead copies only its process-lifetime mapped view.
    return {a->name, a->kind, a->data, a->mapped};
}

} // namespace

#include "regions.inl"

struct SceneStream::Impl {
    std::unique_ptr<RegionStream> regions;
    Project active;
    Names current;
    StreamProfile stats;
    Batch ready;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::future<Batch> job;

    ~Impl() {
        if (cancel) cancel->store(true);
        if (job.valid()) job.wait();
    }

    void poll(bool wait) {
        if (!job.valid()) return;
        if (!wait && job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        stats.pending=false;
        ready=job.get();
        stats.prefetched+=unsigned(ready.size());
        for (const auto& a : ready) stats.readyBytes+=sizeOf(a);
    }

    void queue(const Project& p, const Scene* target) {
        stats.next=target ? target->sceneId : 0;
        if (!target) return;
        Batch extra;
        std::size_t left=prefetchBudget;
        for (const auto& name : references(*target)) {
            if (current.contains(name)) continue;
            const auto* a=p.asset(name);
            if (!a || sizeOf(*a)>left || (a->kind!=Kind::Image && a->kind!=Kind::Mesh)) continue;
            left-=sizeOf(*a);
            extra.push_back(snapshot(p,name));
        }
        if (extra.empty()) return;
        cancel=std::make_shared<std::atomic<bool>>(false);
        // A single speculative job owns its bytes and never accesses the
        // project, the simulation, the D3D context, or any ImGui state.
        try {
            job=std::async(std::launch::async,[stop=cancel, data=std::move(extra),
                            remaining=pixelBudget-stats.decodedBytes]() mutable {
                Batch result;
                for (auto& asset : data) {
                    if (stop->load()) break;
                    try {
                        prepareStreamAsset(asset,remaining);
                        result.push_back(std::move(asset));
                    } catch (const std::exception&) {
                        // A broken optional branch must not interrupt play.
                        // Retry normally and diagnose if actually entered.
                    }
                }
                return result;
            });
            stats.pending=true;
        } catch (const std::system_error&) {
            // No worker slot available. The normal demand path stays valid.
        }
    }

    const Project& bind(const Project& p, const Scene& scene) {
        auto names=references(scene);
        auto* target=predict(p,scene);
        active.width=p.width;
        active.height=p.height;
        if (scene.sceneId==stats.scene && names==current && stats.next==(target?target->sceneId:0)) {
            poll(false);
            return active;
        }

        regions.reset();stats.levels={};stats.terrainBytes=0;stats.streaming=false;stats.cells=stats.instances=0;
        const bool predicted=stats.next==scene.sceneId;
        if (!predicted && cancel) cancel->store(true);
        poll(true);
        if (!predicted) ready.clear();

        // Validate the entire destination before displacing a working scene.
        // Shared images / rigs are moved, never decoded a second time.
        std::size_t remaining=pixelBudget;
        for (const auto& name : names) {
            const auto* a=find(active.assets,name);
            if (!a) a=find(ready,name);
            if (a && a->decoded) remaining-=a->decoded->rgba.size();
        }
        Batch cold;
        for (const auto& name : names) {
            if (find(active.assets,name) || find(ready,name)) continue;
            auto a=snapshot(p,name);
            prepareStreamAsset(a,remaining);
            cold.push_back(std::move(a));
        }
        Batch next;
        next.reserve(names.size());
        stats.residentBytes=0;
        unsigned reused=0;
        for (const auto& name : names) {
            Asset* a=find(active.assets,name);
            if (a) ++reused;
            else if ((a=find(ready,name))) ++stats.hits;
            else {a=find(cold,name); ++stats.misses;}
            stats.residentBytes+=sizeOf(*a);
            next.push_back(std::move(*a));
        }
        stats.reused+=reused;
        stats.evicted+=unsigned(active.assets.size())-reused;
        active.assets=std::move(next);
        current=std::move(names);
        ready.clear();
        stats.readyBytes=0;
        stats.residentCount=unsigned(active.assets.size());
        stats.scene=active.sceneId=scene.sceneId;
        stats.decodedBytes=pixelBudget-remaining;
        queue(p,target);
        return active;
    }
};

SceneStream::SceneStream() : impl_(std::make_unique<Impl>()) {}
SceneStream::~SceneStream()=default;

void SceneStream::reset(const Project& p) {
    impl_=std::make_unique<Impl>();
    for (const auto& a : p.assets) {
        if (a.kind==Kind::Image || a.kind==Kind::Mesh) impl_->stats.sourceBytes+=sizeOf(a);
    }
}

const Project& SceneStream::bind(const Project& p, const Scene& scene) {
    return impl_->bind(p,scene);
}

const Project& SceneStream::view(const Project& p,const Scene& scene,const Space& live,V3 focus) {
    // Scene definitions are immutable during play. Avoid rebuilding the full
    // mesh and texture name set at frame rate while walking within this map.
    const auto& assets=impl_->regions&&impl_->stats.scene==scene.sceneId&&scene.space.frontier.enabled?
        impl_->active:impl_->bind(p,scene);
    if(scene.space.frontier.enabled&&scene.space.terrain.valid()){
        auto& pages=impl_->regions;
        if(!pages)pages=std::make_unique<RegionStream>(p,scene.space,impl_->current);
        pages->update(focus,live,impl_->active.assets,impl_->stats);
    }else{live.scenery.reset();live.pages.reset();}
    return assets;
}

StreamProfile SceneStream::profile() const {
    impl_->poll(false);
    return impl_->stats;
}

} // namespace fuya::studio
