#pragma once

#include "fuya/project.hpp"

namespace fuya::studio {

// Byte counters track compressed image / model payloads. Pixel cache and
// renderer-side GPU allocations have their own budgets.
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
};

// A view owns only the visuals required by one scene. The next scene is
// speculative and never modifies the playing world. Use one stream per view.
// A reset is required when a visual's bytes change, not when a scene changes.
void previewRegion(Space&,V3 focus);
// Optional previous field belongs to space.pages. On a local brush edit, only
// pages whose height, slope, paint or water can change are re-triangulated.
void previewRegion(Space&,V3 focus,const Terrain* previous,bool previousLake);
class SceneStream {
public:
    SceneStream();
    ~SceneStream();
    void reset(const Project&);
    const Project& bind(const Project&, const Scene&);
    // Pass an active simulation space, where streamed decoration is excluded.
    const Project& view(const Project&,const Scene&,const Space& live,V3 focus);
    StreamProfile profile() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya::studio
