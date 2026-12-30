#pragma once
#include "fuya/project.hpp"
#include <utility>
#include <functional>

namespace fuya::studio::rigid {

inline constexpr std::size_t maxBodies=256, maxParticles=2048;
using Pair=std::pair<std::size_t,std::size_t>;

// All persistent solver state belongs to the playing scene. A copy is also
// sufficient to rewind a tick if a hot-reloaded Lua callback fails.
struct State {
    struct Fuse {int id; float delay;};
    struct Command {int id; int amount;}; // amount -1 triggers an explosion
    std::vector<Fuse> fuses;
    std::vector<Command> pending;
    unsigned seed{0xc542fc99u};
    int launcher{};
    bool pressed{}, action{};
    float flight{}, rest{};
};
struct Result {
    std::vector<Pair> touching;
    std::vector<int> impacts,bursts;
    int points{};
    bool outOfShots{};
};

void initialize(State&,World&);
Result advance(State&,World&,const Scene&,int width,int height,const Pad&,Vec2 cursor,float dt,
               const std::function<void(Result&)>& sharedSolve={});
} // namespace fuya::studio::rigid

#include <array>
#include <map>
#include <set>

namespace fuya::studio::physics {

inline constexpr std::size_t maxBodies=1024,maxColliders=4096;
// Use the same limits for authoring, runtime and direct solver clients.
// Hidden objects count too, so enabling them later cannot exhaust a scene.
template<class Level>
bool checkCapacity(const Level& scene,std::string& error){
    std::size_t bodies=0,colliders=0;
    auto count=[&](const auto& objects){
        for(const auto& o:objects)for(const auto& c:o.behaviors)if(c.enabled){
            if(c.kind==ComponentKind::Body&&++bodies>maxBodies){
                error="每场景最多 "+std::to_string(maxBodies)+" 个组件物理体";return false;
            }
            if(c.kind==ComponentKind::Collider&&++colliders>maxColliders){
                error="每场景最多 "+std::to_string(maxColliders)+" 个子碰撞体";return false;
            }
        }
        return true;
    };
    // The editor can retain the scripted 3D layer when switching to 2D.
    // Check dormant authored objects, then validate the active list on its
    // own budget, just as Simulation::sync selects it.
    if(scene.space.scripted&&!count(scene.space.objects))return false;
    if(scene.space.enabled)return true;
    bodies=colliders=0;
    if(!count(scene.entities))return false;
    if(bodies)for(const auto& e:scene.entities)if(e.rigid!=Rigid::Off&&++bodies>maxBodies){
        error="混合二维场景最多 "+std::to_string(maxBodies)+" 个刚体";return false;
    }
    return true;
}
// The component solver shares stable entity handles and rigid dynamics in both
// dimensions. Queries use the last synchronized world. Copying this value also
// saves velocities and edge-triggered contact state for rollback.
inline std::vector<HullPoint> wedgePoints(bool spatial){
    if(!spatial)return {{-.5f,.5f,0},{.5f,-.5f,0},{.5f,.5f,0}};
    return {{-.5f,-.5f,-.5f},{.5f,-.5f,-.5f},{-.5f,-.5f,.5f},
            {.5f,-.5f,.5f},{-.5f,.5f,.5f},{.5f,.5f,.5f}};
}
struct BodyPose {
    V3 center{},angles{},right{},up{},forward{},velocity{},angularVelocity{};
    float mass{};
    bool dynamic{};
};
struct RayHit {
    int id{};
    V3 point{},normal{}; // world-space intersection, outward surface normal
    float distance{};
};
// Object IDs are positive. A terrain contact has no Object3D slot.
inline constexpr int terrainSupport=-1;
struct SoilSample {
    bool hit{};
    V3 normal{0,1,0};
    float height{},mud{},sink{},wet{},grip{1},drag{};
};
SoilSample soilSample(const Terrain&,V3 point);

// Soil is part of the world snapshot. The solver retains only the sparse
// active set and queued footprints, so copying it does not alias another run.
struct SoilSolver {
    bool prepare(Terrain&);
    // Width and length are full contact-patch dimensions in metres. Normal
    // load is in newtons, slip is the tread/ground speed difference in m/s.
    void press(V3 point,V3 forward,float width,float length,float load,float slip,float dt);
    void advance(Terrain&,float dt);
    std::size_t activeCount()const{return active_.size();}
private:
    struct Stamp {V3 point,forward;float width,length,load,slip,dt;};
    std::vector<Stamp> queued_;
    std::vector<unsigned> active_;
    std::vector<unsigned char> marked_;
    void wake(unsigned index);
};
struct WheelHit {
    RayHit tread{},wall{}; // distance = compression / side penetration, in metres
};
using Cable=::fuya::studio::Cable3D;
struct Contact {
    int a{}, b{};
    bool began{};
    V3 point{},normal{}; // World coordinates, normal points from a to b.
    float impulse{},fraction{1}; // Normal impulse, fraction of this fixed tick.
};

namespace detail {
struct Geometry;
struct Hull;
struct Quaternion { V3 v{}; float w{1}; };
struct CablePin {
    int support{};
    V3 edgeA{},edgeB{},point{};
    V3 center{},angles{},half{};
    std::shared_ptr<const Geometry> geometry;
};
struct Joint {
    int owner{},target{},kind{};
    bool limit{},collide{};
    V3 localA{},localB{},axisA{},axisB{},refA{},refB{};
    Quaternion relative{};
    float length{},low{},high{},motorSpeed{},torque{},motorImpulse{};
    float stiffness{},damping{},axialImpulse{};
    V3 anchorImpulse{},priorGap{},angularImpulse{};
    float previousStep{};
    int slot{};
    bool wrap{},winch{},attached{true};
    float minLength{},maxLength{},reel{},pull{},action{},tension{};
    std::vector<CablePin> pins;
};
struct Body {
    int id{}, mode{};
    std::size_t index{};
    bool sphere{}, grounded{}, driven{};
    V3 center{}, half{}, bounds{}, speed{};
    std::array<V3,3> axes{};
    Quaternion orientation{};
    V3 angles{},momentum{},invInertia{};
    float angularDrag{};
    bool rotate{},ccd{};
    std::shared_ptr<const Geometry> geometry;
    const Hull* hull{}; // Only set on temporary child shapes. Owned by geometry.
    float invMass{}, gravity{}, friction{}, bounce{}, radius{};
    float driveSpeed{}, acceleration{}, jump{}, queuedJump{}, groundGrace{};
    bool asleep{},activeDrive{},disturbed{};
    int island{};
    float quiet{};
};
struct Support {
    V3 normal{},point{},tangent{};
    float impulse{},dt{};
    V3 moment{};
};
}

struct Simulation {
    void reset(const World&);
    void step(World&,const Pad&,float dt);
    // Use while Body parameter maps are immutable (including mass, shape
    // and drag). Poses, removals, visibility, collider edits, per-ID gravity
    // and drive settings are still synchronized. For live edits call step()
    // once with the new settings, or reset() on scene replacement.
    void stepBound(World&,const Pad&,float dt);
    bool sleeping(int id) const;
    void allowSleep(bool);
    const SolverStats& stats()const{return stats_;}
    // Explicitly opt in on the simulation being investigated. No clock or
    // thread-cycle queries are made on the default path.
    void setStepTracing(bool enabled){traceSteps_=enabled;}
    // 0 = automatic. The calling thread participates. This is an upper
    // bound, never a requirement for making forward progress.
    void setWorkers(unsigned limit){workerLimit_=std::min(limit,8u);workerCooldown_=workerBackoff_=0;}
    unsigned workerLimit()const{return workerLimit_;}
    const auto& touching()const{return contacts_;}
    bool impulse(int id,V3 momentum);
    bool impulseAt(int id,V3 momentum,V3 worldPoint);
    bool torqueImpulse(int id,V3 angularMomentum);
    // Public angular velocities and motor speeds are in degrees per second.
    // Torque and angular momentum use radians. Planar spin is about +Z.
    bool angularVelocity(int id,V3 degreesPerSecond);
    V3 angularVelocity(int id) const;
    bool motor(int owner,float speedDeg,float maxTorque);
    // First winch on owner. -2 detach, -1 pay out, 0 stop, +1 reel in, +2 attach.
    bool winch(int owner,float action);
    std::vector<Cable> cables() const;
    bool releaseJoint(int owner);
    bool gravity(int owner,float y);
    bool velocity(int id,V3 speed);
    V3 velocity(int id) const;
    bool grounded(int id) const;
    bool pose(int id,BodyPose& out) const;
    V3 pointVelocity(int id,V3 worldPoint) const;
    float inverseMassAt(int id,V3 worldPoint,V3 unitDirection) const;
    // Reports the nearest surface. Sensor bodies are skipped unless requested.
    bool raycastHit(V3 origin,V3 direction,float range,RayHit& out,int ignore=0,bool sensors=false) const;
    // Direction need not be normalized. A miss returns zero. Overlap results
    // are ordered by object ID. Both queries include non-blocking triggers.
    int raycast(V3 origin,V3 direction,float range,int ignore=0) const;
    std::vector<int> overlap(V3 center,float radius,int ignore=0) const;
    std::vector<Contact> events;
private:
    bool spatial_{},jumpHeld_{},canSleep_{true},traceSteps_{};
    SolverStats stats_{};
    unsigned workerLimit_{};
    unsigned workerCooldown_{},workerBackoff_{};
    // Value semantics are deliberate. Rewind must restore the same impulses,
    // sleep timers and connectivity as the original simulation.
    using Key=std::pair<int,int>;
    std::vector<std::pair<Key,detail::Support>> supports_;
    void wake(detail::Body&);
    void updateSleep(float dt);
    std::vector<detail::Body> bodies_,scratch_;
    std::vector<Key> contacts_;
    std::vector<detail::Joint> joints_;
    std::map<int,float> gravity_;
    void sync(const World&,bool includeHidden=false,bool boundParameters=false);
    void stepImpl(World&,const Pad&,float dt,bool boundParameters);
    SoilSolver soil_;
    WheelHit wheelContact(const Terrain&,int ignore,V3 mount,V3 axle,V3 up,float radius,float width,float rest,float travel,float h) const;
    void tireTerrain(const Terrain&,Wheel3D&) const;
    void imprintTerrain(Terrain&,const Wheel3D&,V3 forward,float radius,float width,float h);
    void vehicleImpact(World&,const detail::Body&,const detail::Body&,V3 point,V3 normal,float impulse);
    void driveVehicles(World&,const Pad&,float h);
};
} // namespace fuya::studio::physics
