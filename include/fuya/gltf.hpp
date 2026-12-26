#pragma once
#include "fuya/space.hpp"
#include <memory>
namespace fuya::studio {
struct GltfVertex {
    V3 pos,normal;
    unsigned color{0xffffff}; // sRGB
    float metallic{},roughness{1},emission{};
};
struct GltfClip {
    std::string name;
    float duration{};
};
struct GltfPart {
    unsigned first{},count{},color{0xffffff}; // non-indexed output vertex range
    float metallic{},roughness{1},glow{};
};
struct GltfPoseData;
struct GltfModel {
    unsigned triangles{},joints{},vertices{};
    V3 extent{};
    std::vector<GltfClip> clips;
    std::vector<GltfPart> parts;
    std::shared_ptr<const GltfPoseData> pose;
};
bool gltfName(std::string_view filename);
bool parseGltf(std::string_view bytes,GltfModel& model,std::string& error);
// Animated triangle list, bind-pose centre at 0 and height 1. The empty
// clip name samples the bind pose. Models share immutable skeleton data.
void sampleGltf(const GltfModel&,std::string_view clip,float seconds,std::vector<GltfVertex>& output,bool loop=true);
void sampleGltf(const GltfModel&,std::string_view clip,float seconds,std::vector<Vertex3D>& output,bool loop=true);
std::string heroGlb(bool enemy);
}
