#pragma once

#include "fuya/project.hpp"
#include <future>

namespace fuya::studio {

// Per view. Zero disables the corresponding cache. A PNG outside the RGBA
// budget retains its validated compressed source for demand rendering.
struct StreamBudget {
    std::size_t prefetchBytes{32u * 1024 * 1024};
    std::size_t decodedBytes{64u * 1024 * 1024};
    // Opt in when consumers use Asset::payload() and accept read-only bytes
    // from the running executable. Other sources retain owning snapshots.
    bool borrowMapped{};
};

// Compressed payloads and prepared RGBA are measured separately. These
// counters exclude parser internals, staging buffers, original project bytes,
// outside shared owners, atlas snapshots and renderer allocations.
struct StreamProfile {
    int scene{}, next{};
    std::size_t residentBytes{}, readyBytes{}, sourceBytes{}, decodedBytes{};
    unsigned residentCount{}, hits{}, misses{}, evicted{}, prefetched{}, reused{};
    bool pending{};
    int cellX{},cellZ{},cells{},instances{};
    unsigned built{},retired{},cellImports{},cellDrops{};
    bool streaming{};
    std::array<int,3> levels{};
    unsigned terrainIn{},terrainOut{},terrainReused{};
    std::size_t terrainBytes{};
    StreamBudget budget{};
    std::size_t pendingBytes{}, readyDecodedBytes{};
    // Published resident + ready (+ pending compressed reservation).
    std::size_t peakPayloadBytes{}, peakDecodedBytes{}, evictedBytes{};
    unsigned referenceScans{}, cachedViews{}, prefetchFailures{}, prefetchSkipped{};
    unsigned cancelled{}, bindFailures{};
    // Queued pool lanes, worker-decoded assets and cold imports at bind.
    // The pending pixel allowance is reserved before background dispatch.
    unsigned asyncTasks{}, asyncAssets{}, demandJobs{}, asyncRejected{};
    std::size_t pendingDecodedBytes{}, peakPendingDecodedBytes{};
    std::uint64_t generation{}; // changes on project replacement, reset and unload
    unsigned staleAssets{},regionFailures{},regionCancelled{};
    double waitMs{}; // foreground time joining or helping queued imports
    std::size_t mappedBytes{}; // subset of residentBytes borrowed from the module
};

// A view owns only the visuals required by one scene. The next scene is
// speculative and never modifies the playing world. Use one stream per view.
// A successful bind, reset or unload may invalidate borrowed project/asset
// references. External shared owners may retain decoded pixels independently.
// Calls are serialized on the owning view thread. Never hold onto a source
// project across its destruction without first calling unload().
void previewRegion(Space&,V3 focus);
// Optional previous field belongs to space.pages. On a local brush edit, only
// pages whose height, slope, paint or water can change are re-triangulated.
void previewRegion(Space&,V3 focus,const Terrain* previous,bool previousLake);
class SceneStream {
public:
    SceneStream();
    explicit SceneStream(StreamBudget);
    ~SceneStream();
    void reset(const Project&);
    // Cancel queued tickets, release resident data and retain cache policy.
    // World-owned scenery and pages remain valid for other readers.
    void unload();
    // Unbind on the caller. Only CPU-owned payloads can leave the owner
    // thread. An empty future means there was no active batch to release.
    [[nodiscard]] std::future<void> unloadAsync();
    // Optional first-scene request. Call once before bind/view, for example
    // while opening the graphics device. Returns true if background work
    // was accepted. Required first-scene data bypasses the speculative
    // prefetch cap, but respects the same decoded pixel limit.
    bool beginLoad(const Project&,const Scene&);
    // Explicit bind compares mutable payloads, including same-size edits.
    // Cross-project validation failure preserves the previous active view.
    const Project& bind(const Project&, const Scene&);
    // Failed regional imports leave the last accepted page table visible.
    // Repair the broken input and request another attempt on the next view.
    std::string regionError() const;
    bool retryRegion(const Project&);
    // End speculative work and free the prepared batch without unbinding
    // active assets. Waits only for active importers, never the whole queue.
    void trimPrefetch();
    // Pass an active simulation space, where streamed decoration is excluded.
    // Mapped EXE and paged-world scene definitions are immutable during play.
    // Reset after hot reload or in-place changes to those definitions.
    const Project& view(const Project&,const Scene&,const Space& live,V3 focus);
    StreamProfile profile() const;
private:
    const Project& select(const Project&,const Scene&,bool verify);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya::studio
