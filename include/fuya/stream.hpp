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
};

// A view owns only the visuals required by one scene. The next scene is
// speculative and never modifies the playing world. Use one stream per view.
// A reset is required when a visual's bytes change, not when a scene changes.
class SceneStream {
public:
    SceneStream();
    ~SceneStream();
    void reset(const Project&);
    const Project& bind(const Project&, const Scene&);
    StreamProfile profile() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya::studio
