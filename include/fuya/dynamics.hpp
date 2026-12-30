#pragma once
#include "fuya/space.hpp"
#include <memory>

namespace fuya::studio {

struct PhysicsBody;
struct PhysicsEvent;

// Adventure gameplay owns heroes, enemies and scripted movers. Plain Body
// components can instead share their RP3D world. Reject ambiguous owners or
// unsupported features at authoring and load time, including inactive levels.
inline const Component* adventureBody(const Object3D& object){
    for(auto& part:object.behaviors)if(part.enabled&&part.kind==ComponentKind::Body)return &part;
    return nullptr;
}
inline bool validateAdventureBody(const Object3D& object,std::string& error){
    const auto* body=adventureBody(object);
    if(!body)return true;
    if(!validateComponents(object.behaviors,error,3))return false;
    const auto mode=body->value("mode");
    if(mode==2||body->value("water")||object.streamed){
        error="冒险场景的物理体支持常驻静态或动态物体，不支持触发区";return false;
    }
    if(object.role!=Role3D::Decor&&!(object.role==Role3D::Crate&&mode==1)&&
        !(mode==0&&(object.role==Role3D::Platform||object.role==Role3D::Wall))){
        error="冒险物理体使用普通物件、动态箱或静态墙面和平台，不能接管角色或移动机关";return false;
    }
    for(auto& part:object.behaviors)if(part.enabled&&part.kind!=ComponentKind::Body){
        error="冒险场景支持单个箱形或球形物理体，组合碰撞体、关节和行为组件请用自由 3D 场景";return false;
    }
    return true;
}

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
    void clearEvents();
    const std::vector<PhysicsEvent>& events() const;
    bool grounded(int id) const;
    V3 velocity(int id) const;
    bool setVelocity(int id,V3 velocity);
    bool physicsBody(int id,PhysicsBody& out) const;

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
