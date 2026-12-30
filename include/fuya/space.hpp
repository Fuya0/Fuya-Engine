#pragma once
#include "fuya/graph.hpp"
#include "fuya/choreography.hpp"
#include "fuya/footing.hpp"
#include "fuya/body_rig.hpp"
#include "fuya/lighting.hpp"
#include "fuya/coordinates.hpp"
#include "fuya/detail.hpp"
#include "fuya/motion_match.hpp"
#include "fuya/prefab_link.hpp"
#include "fuya/surface_graph.hpp"
#include <memory>
#include <map>
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace fuya::studio {
struct V3 {
    float x{},y{},z{};
    bool operator==(const V3&) const=default;
    V3 operator+(V3 v) const{return {x+v.x,y+v.y,z+v.z};}
    V3 operator-(V3 v) const{return {x-v.x,y-v.y,z-v.z};}
    V3 operator*(float s) const{return {x*s,y*s,z*s};}
};
enum class Mesh3D { Box, Sphere, Cylinder, Crystal, Ring, Model, Pyramid, Pilot };
enum class Role3D { Decor, Platform, Player, Pickup, Exit, Hazard, Mover, Spring, Enemy, Wall, Crate, Heal, Beacon, Light };
// Sparse, immutable snapshots. The async builder and undo history can retain
// the previous edit layer while the editor publishes the next brush stroke.
struct WildVertex {
    float height{};
    int road{-1},flora{};
    bool raised{};
    bool operator==(const WildVertex&) const=default;
};
struct WildLayer {
    using Grid=std::map<std::pair<int,int>,WildVertex>;
    static constexpr int limit=65536;
    std::shared_ptr<const Grid> data;
    size_t size()const{return data?data->size():0;}
    const WildVertex* find(int x,int z)const{
        if(!data)return nullptr;
        auto it=data->find({x,z});
        return it==data->end()?nullptr:&it->second;
    }
    bool operator==(const WildLayer& b)const{
        return data==b.data||(size()==b.size()&&(!size()||*data==*b.data));
    }
};
struct Terrain {
    int n{};
    float span{160};
    std::vector<float> heights;
    std::vector<unsigned char> paint;
    std::string grass,rock;
    std::vector<unsigned char> foliage; // empty or one brush mask per vertex
    bool endless{};
    int wildSeed{48821},rings{4};
    float relief{1},trailWidth{4};
    std::vector<V3> trailPins; // x/z and graded road elevation outside the authored core
    WildLayer patches;
    // Runtime translation relative to the immutable design grid.
    double offsetX{},offsetZ{};
    double gridX(float x)const{return (offsetX+x+span*.5)/step();}
    double gridZ(float z)const{return (offsetZ+z+span*.5)/step();}
    float localX(int i)const{return float(double(i)*step()-span*.5-offsetX);}
    float localZ(int i)const{return float(double(i)*step()-span*.5-offsetZ);}
    // Authored soil is independent of the trail and vegetation layers. Deformation
    // belongs to the living world only. A positive rut lowers the rendered height.
    bool deformable{};
    std::vector<unsigned char> mud;
    float softness{1},maxRut{.34f},flow{.14f};
    std::vector<float> rut,wet;
    bool operator==(const Terrain&) const=default;
    bool valid() const{return n>=2&&n<=257&&span>=16&&span<=2048&&heights.size()==size_t(n*n)&&paint.size()==heights.size();}
    float step() const{return n>1?span/(n-1):0;}
    float sample(int x,int z) const;
    unsigned char trail(int x,int z) const;
    V3 point(int x,int z) const{return {localX(x),sample(x,z),localZ(z)};}
    float height(float x,float z) const{return elevation(offsetX+x,offsetZ+z);}
    float elevation(double px,double pz)const{
        if(!valid()||!std::isfinite(px)||!std::isfinite(pz))return 0;
        float x=float(px),z=float(pz);
        if(endless&&std::max(std::abs(px),std::abs(pz))>span*.5){
            double gx=std::clamp((px+span*.5)/step(),-1.e9,1.e9),gz=std::clamp((pz+span*.5)/step(),-1.e9,1.e9);
            int u=int(std::floor(gx)),v=int(std::floor(gz));x=float(gx-u);z=float(gz-v);
            float b=sample(u+1,v),c=sample(u,v+1);
            return x+z<=1?sample(u,v)*(1-x-z)+b*x+c*z:sample(u+1,v+1)*(x+z-1)+b*(1-z)+c*(1-x);
        }
        x=std::clamp((x+span*.5f)/step(),0.f,float(n-1));
        z=std::clamp((z+span*.5f)/step(),0.f,float(n-1));
        int ix=std::min(n-2,int(x)),iz=std::min(n-2,int(z)),k=iz*n+ix;
        x-=ix;z-=iz;
        return x+z<=1?heights[k]*(1-x-z)+heights[k+1]*x+heights[k+n]*z:
            heights[k+n+1]*(x+z-1)+heights[k+1]*(1-z)+heights[k+n]*(1-x);
    }
};
#include "fuya/wild_field.inl"
enum class Condition3D {Always, InReach, Sees, Alerted, Wounded, Lost, FarHome, Close};
enum class Task3D {Guard, Patrol, Pursue, Attack, Investigate, Return, Flank, Retreat};
struct Branch3D {
    Condition3D when{};
    Task3D task{};
    bool operator==(const Branch3D&) const=default;
};
enum class Motion3D {Idle, Run, Attack, Hit, Death, Sprint, Jump, Dash};
struct State3D {
    std::string name;
    float fade{.12f},rate{1};
    bool operator==(const State3D&) const=default;
};
inline constexpr const char* defaultClips[]{"idle","run","attack","hit","death","run","run","run"};
inline std::vector<Branch3D> sentryTree(){
    using C=Condition3D;using T=Task3D;
    return {{C::InReach,T::Attack},{C::Sees,T::Pursue},{C::Alerted,T::Investigate},
        {C::FarHome,T::Return},{C::Always,T::Patrol}};
}

// Transient suspension telemetry in chassis space. LF, RF, LR, RR.
struct Wheel3D {
    V3 local{};
    int support{};
    float compression{},steer{},spin{},load{},slip{};
    V3 point{},normal{},sidePoint{},sideNormal{}; // World-space tread and side contacts.
    int surface{},sideHit{};
    float longitudinalSlip{},lateralSlip{},grip{},drag{},sideLoad{},rpm{};
    float sink{},mud{};
    bool operator==(const Wheel3D&) const=default;
};
struct Drive3D {
    bool low{},locked{},initialized{};
    int gear{};
    float rpm{},torque{},engine{},suspension{},steering{},impact{},heat{};
    bool operator==(const Drive3D&) const=default;
};
struct Object3D {
    int id{};
    std::string name;
    Mesh3D shape{Mesh3D::Box};
    Role3D role{Role3D::Decor};
    V3 pos{},size{1,1,1},rotation{}; // centre, full extents, XYZ degrees
    unsigned color{0x5caaff};
    float glow{},roughness{.46f};
    bool visible{true};
    std::string mesh; // project asset name for Model
    V3 travel{2,0,0}; // sine amplitude for moving platforms
    float period{4};
    float metallic{},mass{5},friction{.62f},restitution{.1f};
    int health{100},damage{28};
    float pace{2.7f},awareness{12},reach{2.55f};
    std::string clip;
    float animationSpeed{1};
    bool authoredMaterial{true}; // use imported glTF factors in addition to tint
    std::string albedoMap,normalMap,metalRoughMap,aoMap,emissiveMap;
    float uvScale{1},intensity{5},radius{9},cone{},pulse{};
    std::array<State3D,8> states{};
    std::vector<Branch3D> brain;
    float patrol{4},memory{5},vision{160};
    bool streamed{}; // Optional cell-local decoration. Interactive objects remain authoritative.
    std::vector<ChoreoTrack> tracks;
    FootRig footing;
    BodyRig body;
    PrefabLink prefab;
    MotionMatcher matching;
    DetailPolicy detail{};
    bool lightMarker{true}; // Hide the visible lamp or wall proxy without disabling light / collision.
    unsigned liveSurface{};
    Motion3D lastMotion{Motion3D::Idle};
    // Transient pose of the two playing clips.
    std::string previousClip;
    float previousTime{},blend{1};
    Motion3D motion{Motion3D::Idle};
    // Per-instance playback and feedback. Excluded from serialized scenes.
    float animTime{-1},flash{},swing{};
    std::vector<Behavior3D> behaviors;
    std::array<Wheel3D,4> wheels{};
    Drive3D drive{};
    bool operator==(const Object3D&) const=default;
};
struct Camera3D {
    V3 target{0,0,4};
    float yaw{},pitch{37},distance{16},fov{50};
    bool follow{true};
    bool operator==(const Camera3D&) const=default;
};
struct Spark3D {
    V3 pos{},velocity{};
    float life{},radius{};
    unsigned color{};
    bool operator==(const Spark3D&) const=default;
};
struct Frontier {
    bool enabled{};
    int seed{43},density{26},radius{2};
    std::string canopy;
    bool lake{};
    bool operator==(const Frontier&) const=default;
};
struct PostFX {
    bool enabled{};
    float bloom{.26f}, exposure{0.f}, contrast{1.04f}, saturation{1.08f}, vignette{.16f}, antialias{.4f};
    bool operator==(const PostFX&) const=default;
};
struct Weather3D {
    bool enabled{};
    float turbidity{2.6f},cloudCover{.52f},mist{1.f},wind{1.f},waveHeight{.13f},clarity{.7f};
    bool operator==(const Weather3D&) const=default;
};
struct LandVertex {V3 pos,normal;float paint{};};
struct TerrainPage {
    int x{},z{},level{};
    std::vector<LandVertex> vertices;
    std::vector<unsigned> indices,water;
};
using TerrainView=std::shared_ptr<const std::vector<std::shared_ptr<const TerrainPage>>>;
struct ViewMark {
    std::string name;
    Camera3D camera;
    bool operator==(const ViewMark&) const=default;
};
// Transient solver output for the scene renderer and the physics debugger.
struct Cable3D {
    int owner{},slot{};
    std::vector<V3> points;
    float length{},distance{},tension{};
    bool winch{},attached{},wrapped{};
    bool operator==(const Cable3D&) const=default;
};
struct Space {
    bool enabled{};
    bool adventure{};
    bool clearEnemies{true};
    int theme{}; // 0 daylight, 1 sunset, 2 starlight
    Camera3D camera;
    V3 sun{-.55f,.85f,-.38f}; // direction TO light
    float light{1.1f},gravity{25},speed{6.8f},jump{10.5f},fall{-7};
    Terrain terrain;
    std::vector<Object3D> objects;
    std::vector<Object3D> prototypes;
    std::vector<Cable3D> cables;
    Frontier frontier;
    PostFX post;
    Weather3D weather;
    Lighting3D lighting;
    Coordinates coordinates;
    bool virtualGeometry{},virtualTextures{},temporal{},closeFocus{};
    unsigned shifts{};
    WorldPoint origin()const{
        auto a=coordinates.enabled?coordinates.anchor:WorldPoint{};
        return {a.x+terrain.offsetX,a.y,a.z+terrain.offsetZ};
    }
    WorldPoint absolute(V3 p)const{
        auto a=origin();
        return {a.x+p.x,a.y+p.y,a.z+p.z};
    }
    V3 local(WorldPoint p)const{
        auto a=origin();
        return {float(p.x-a.x),float(p.y-a.y),float(p.z-a.z)};
    }
    V3 design(V3 p)const{return {float(p.x+terrain.offsetX),p.y,float(p.z+terrain.offsetZ)};}
    bool paging{};
    int pageRange{96};
    std::vector<ViewMark> marks;
    std::vector<SurfaceGraph> surfaces;
    // Transient rendering state, never saved in the project.
    mutable TerrainView pages;
    mutable std::shared_ptr<const std::vector<Object3D>> scenery;
    std::vector<Spark3D> sparks;
    bool unlocked{};
    bool studioBackdrop{}; // isolated material/model inspector, outside game scenes
    bool scripted{};
    bool operator==(const Space&) const=default;
    Object3D* find(int id){for(auto& o:objects)if(o.id==id)return &o;return nullptr;}
    const Object3D* find(int id) const{for(auto& o:objects)if(o.id==id)return &o;return nullptr;}
    int nextId() const{int n=1;for(auto& o:objects)n=std::max(n,o.id+1);return n;}
};
struct Vertex3D {V3 pos,normal;float u{},v{};bool authoredUV{};};
bool parseObj(std::string_view data,std::vector<Vertex3D>& triangles,std::string& error);
// Left handed, Y up, Z forwards. Yaw 0 looks along +Z, pitch looks down.
inline V3 viewForward(const Camera3D& c){
    constexpr float rad=.01745329252f;
    return {std::sin(c.yaw*rad)*std::cos(c.pitch*rad),-std::sin(c.pitch*rad),std::cos(c.yaw*rad)*std::cos(c.pitch*rad)};
}
inline V3 eyePoint(const Camera3D& c){return c.target-viewForward(c)*c.distance;}
} // namespace fuya::studio
