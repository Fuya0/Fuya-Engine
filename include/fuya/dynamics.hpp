#pragma once
#include "fuya/space.hpp"
#include <memory>

namespace fuya::studio {

// One isolated physics scene. All public vectors are in world space, in
// metres. The caller owns presentation and submits drive commands per tick.
class Dynamics {
public:
    Dynamics();
    ~Dynamics();
    Dynamics(const Dynamics&)=delete;
    Dynamics& operator=(const Dynamics&)=delete;

    // Transactional: the last valid scene survives a failed rebuild.
    bool build(const Space&,std::string& error);
    void drive(int id,V3 horizontalVelocity,float jumpSpeed=0);
    void impulse(int id,V3 impulse);
    void enable(int id,bool enabled);
    void step(Space&,float dt);
    void shiftOrigin(V3 delta);
    bool grounded(int id) const;
    V3 velocity(int id) const;

    // Visibility and camera boom ignore avatars, include dynamic crates.
    bool clear(V3 a,V3 b) const;
    bool clear(V3 a,V3 b,int ignoreObject) const;
    V3 camera(V3 target,V3 desired,float radius=.22f) const;

    // A* on the authored walkable surfaces. Coordinates supplied are actor
    // centres. Returned waypoints exclude start, include goal, and sit on
    // the ground. An empty result means there is no navigable route.
    std::vector<V3> path(V3 start,V3 goal,float radius=.42f) const;
    // World-space triangles of the terrain NavMesh, including radius erosion.
    // Legacy platform-only scenes have no terrain mesh.
    std::vector<V3> navTriangles(float radius=.42f) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace fuya::studio
