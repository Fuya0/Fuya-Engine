#pragma once
#include <algorithm>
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
enum class Role3D { Decor, Platform, Player, Pickup, Exit, Hazard, Mover, Spring, Enemy, Wall, Crate, Heal, Beacon };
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
    // Per-instance playback and feedback. Excluded from serialized scenes.
    float animTime{-1},flash{},swing{};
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
struct Space {
    bool enabled{};
    bool adventure{};
    bool clearEnemies{true};
    int theme{}; // 0 daylight, 1 sunset, 2 starlight
    Camera3D camera;
    V3 sun{-.55f,.85f,-.38f}; // direction TO light
    float light{1.1f},gravity{25},speed{6.8f},jump{10.5f},fall{-7};
    std::vector<Object3D> objects;
    // Transient rendering state, never saved in the project.
    std::vector<Spark3D> sparks;
    bool unlocked{};
    bool operator==(const Space&) const=default;
    Object3D* find(int id){for(auto& o:objects)if(o.id==id)return &o;return nullptr;}
    const Object3D* find(int id) const{for(auto& o:objects)if(o.id==id)return &o;return nullptr;}
    int nextId() const{int n=1;for(auto& o:objects)n=std::max(n,o.id+1);return n;}
};
struct Vertex3D {V3 pos,normal;};
bool parseObj(std::string_view data,std::vector<Vertex3D>& triangles,std::string& error);
// Left handed, Y up, Z forwards. Yaw 0 looks along +Z, pitch looks down.
inline V3 viewForward(const Camera3D& c){
    constexpr float rad=.01745329252f;
    return {std::sin(c.yaw*rad)*std::cos(c.pitch*rad),-std::sin(c.pitch*rad),std::cos(c.yaw*rad)*std::cos(c.pitch*rad)};
}
inline V3 eyePoint(const Camera3D& c){return c.target-viewForward(c)*c.distance;}
} // namespace fuya::studio
