#pragma once
#include "fuya/space.hpp"
#include <array>
#include <memory>
namespace fuya::studio {
struct GltfVertex {
    V3 pos,normal;
    unsigned color{0xffffff}; // sRGB
    float metallic{},roughness{1},emission{};
    float u{},v{};
};
struct GltfSkinVertex {
    GltfVertex vertex;
    std::array<unsigned,4> joints{};
    std::array<float,4> weights{};
};
// Row-major matrices. Apply to row vectors, including the asset-to-engine
// coordinate conversion and the normalization of model height.
struct GltfBone {float position[16]{},normal[16]{};};
struct FootContact {
    bool found{};
    float weight{},sole{},beforeError{},afterError{}; // signed normal distance
    V3 ground{},normal{},up{};
    std::array<V3,3> before{},after{}; // thigh, knee, ankle in world space
};
struct FootReport {
    bool mapped{};
    float pelvisShift{};
    std::array<int,6> nodes{-1,-1,-1,-1,-1,-1};
    std::array<FootContact,2> legs;
};
struct GltfModel;
struct Project;
struct BodyReport {
    JointMap target{inferJoints},source{inferJoints};
    std::array<V3,15> before{},after{},reference{}; // normalized per character
    std::array<bool,5> solved{};
    bool transferred{};
    unsigned matched{};
};
struct GltfBlend {
    std::string_view clip;
    float time{};
    bool loop{true};
    std::string_view previous;
    float previousTime{};
    bool previousLoop{true};
    float blend{1}; // 0 = previous pose, 1 = current
    const ChoreoTrack* track{};
    const ChoreoTrack* previousTrack{};
    const Object3D* actor{};
    const Space* ground{};
    FootReport* footReport{};
    const GltfModel* donor{};
    BodyReport* bodyReport{};
};
inline void bindFooting(GltfBlend& state,const Object3D& actor,const Space& space,FootReport* report=nullptr){
    state.actor=&actor;state.ground=&space;state.footReport=report;
}
inline void bindTracks(GltfBlend& state,const Object3D& item){
    if(item.animTime<0)return;
    state.track=stateTrack(item.tracks,int(item.motion));
    state.previousTrack=stateTrack(item.tracks,int(item.lastMotion));
    if(!state.previous.empty())state.previousLoop=item.lastMotion!=Motion3D::Attack&&
        item.lastMotion!=Motion3D::Death&&item.lastMotion!=Motion3D::Hit;
}
struct GltfClip {
    std::string name;
    float duration{};
};
struct GltfPart {
    unsigned first{},count{},color{0xffffff}; // non-indexed output vertex range
    float metallic{},roughness{1},glow{};
    std::array<int,5> maps{-1,-1,-1,-1,-1}; // base, normal, metallic-roughness, AO, emissive
    float normalScale{1},occlusion{1},alphaCutoff{};
};
struct DetailMesh {
    std::vector<GltfVertex> vertices;
    std::vector<std::pair<unsigned,unsigned>> sections;
    // Maximum vertex motion from the bind mesh in its own coordinate
    // system. Negative when a collapsed group vanished completely.
    float maxDisplacement{-1};
};
std::vector<GltfVertex> detailVertices(const std::vector<Vertex3D>&);
DetailMesh makeDetailMesh(const std::vector<GltfVertex>&,const std::vector<GltfPart>&,int level);
struct GltfPoseData;
struct GltfModel {
    unsigned triangles{},joints{},vertices{};
    V3 extent{};
    std::vector<GltfClip> clips;
    std::vector<std::string> nodeNames; // glTF scene index used for subtree masks
    std::vector<GltfPart> parts;
    std::shared_ptr<const GltfPoseData> pose;
    std::vector<std::string> images; // compressed, self-contained PNG or JPEG
};
const GltfClip* resolvedClip(const GltfModel&,std::string_view);
bool gltfName(std::string_view filename);
bool parseGltf(std::string_view bytes,GltfModel& model,std::string& error);
// Animated triangle list, bind-pose centre at 0 and height 1. The empty
// clip name samples the bind pose. Models share immutable skeleton data.
void sampleGltf(const GltfModel&,std::string_view clip,float seconds,std::vector<GltfVertex>& output,bool loop=true);
void sampleGltf(const GltfModel&,std::string_view clip,float seconds,std::vector<Vertex3D>& output,bool loop=true);
// The same palette drives CPU deformation and both GPU passes. The vertex
// stream is a non-indexed triangle list, in the same order as GltfPart.
void gltfSkin(const GltfModel&,std::vector<GltfSkinVertex>&);
bool gltfPalette(const GltfModel&,const GltfBlend&,std::vector<GltfBone>&);
void sampleGltf(const GltfModel&,const GltfBlend&,std::vector<GltfVertex>&);
// Motion features use actor-local coordinates normalized by stature. The three
// look-ahead samples encode lateral/forward travel and a facing angle.
struct MotionFrame {
    std::array<V3,4> pose{}; // L/R ankles and knees, relative to hips
    std::array<V3,2> velocity{};
    std::array<V3,3> path{};
};
struct MotionTake {
    std::string name;
    Motion3D motion{};
    float duration{},speed{},yawRate{};
    std::vector<MotionFrame> frames;
};
struct MotionBank {
    std::array<MotionTake,6> takes;
    unsigned frames{};
};
struct World;
std::shared_ptr<const MotionBank> sampleMotionBank(const GltfModel&,const Object3D&);
void prepareMotion(World&,const Project&);
bool advanceMatching(Object3D&,MotionPlayback&,Motion3D requested,float dt,
                     float& fadeTime,float& previousRate,float& eventFrom,float& eventTo);
std::string travellerGlb();
std::string sentinelGlb();
std::string sentinelGlb20();
std::string heroGlb(bool enemy);
std::string bossGlb();
std::string mentorGlb();
void bindRetarget(GltfBlend&,const Object3D&,const Project&);
}
