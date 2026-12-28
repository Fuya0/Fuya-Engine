#include "fuya/gltf.hpp"
#include "fuya/project.hpp"
#include <DirectXMath.h>
#include <array>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <type_traits>

#ifdef _MSC_VER
#pragma warning(push,0)
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace fuya::studio {
namespace {
using namespace DirectX;
using DirectX::operator*; // Do not hide SIMD overloads behind fuya::Vec2.
using F4=XMFLOAT4;
using Mat=XMFLOAT4X4;
struct Node {
    int parent{-1};
    bool fixed{};
    Mat matrix{};
    F4 t{},q{0,0,0,1},s{1,1,1,0};
};
struct Bone {unsigned node{};Mat inverseBind{};};
struct Point {
    GltfVertex vertex;
    std::array<unsigned,4> joints{};
    std::array<float,4> weights{1,0,0,0};
};
struct Track {
    unsigned node{};
    cgltf_animation_path_type path{};
    cgltf_interpolation_type method{};
    std::vector<float> times;
    std::vector<F4> values;
};

void check(bool valid,const char* text){
    if(!valid)throw std::runtime_error(text);
}
bool finite(float f){return std::isfinite(f)&&std::abs(f)<=1e7f;}
void numbers(const float* a,size_t count){
    for(size_t j=0;j<count;++j)check(finite(a[j]),"glTF 数值无效或过大");
}
F4 readVector(const cgltf_accessor* a,size_t index,int n){
    std::array<float,4> v{};
    check(a&&cgltf_num_components(a->type)==size_t(n)&&index<a->count&&
          cgltf_accessor_read_float(a,index,v.data(),4),"glTF 属性格式不正确");
    numbers(v.data(),n);
    return {v[0],v[1],v[2],v[3]};
}
unsigned srgb(float x){
    x=std::clamp(x,0.f,1.f);
    return unsigned(255*(x<=.0031308f?x*12.92f:1.055f*std::pow(x,1/2.4f)-.055f)+.5f);
}
unsigned rgb(V3 base,F4 v={1,1,1,1}){
    return (srgb(base.x*v.x)<<16)|(srgb(base.y*v.y)<<8)|srgb(base.z*v.z);
}
XMVECTOR unit(XMVECTOR q){
    auto l=XMVectorGetX(XMVector4LengthSq(q));
    return (l>1e-10f&&std::isfinite(l))?XMQuaternionNormalize(q):XMQuaternionIdentity();
}
F4 sampleTrack(const Track& t,float seconds){
    auto it=std::upper_bound(t.times.begin(),t.times.end(),seconds);
    bool cubic=t.method==cgltf_interpolation_type_cubic_spline;
    auto idx=[&](size_t i){return cubic?i*3+1:i;};
    if(it==t.times.end())return t.values[idx(t.times.size()-1)];
    if(it==t.times.begin())return t.values[idx(0)];
    auto i=size_t(it-t.times.begin())-1;
    auto first=idx(i),second=idx(i+1);
    if(t.method==cgltf_interpolation_type_step)return t.values[first];
    float span=t.times[i+1]-t.times[i],s=(seconds-t.times[i])/span;
    auto a=XMLoadFloat4(&t.values[first]),b=XMLoadFloat4(&t.values[second]);
    XMVECTOR v;
    if(cubic)v=XMVectorHermite(a,XMVectorScale(XMLoadFloat4(&t.values[first+1]),span),
                               b,XMVectorScale(XMLoadFloat4(&t.values[second-1]),span),s);
    else if(t.path==cgltf_animation_path_type_rotation)v=XMQuaternionSlerp(unit(a),unit(b),s);
    else v=XMVectorLerp(a,b,s);
    F4 out;
    XMStoreFloat4(&out,v);
    return out;
}
}
struct GltfPoseData {
    std::vector<Node> nodes;
    std::vector<Mat> rest;
    std::array<int,6> legNodes{};
    JointMap humanoid{inferJoints};
    std::vector<unsigned> order,indices;
    std::vector<Bone> bones;
    std::vector<Point> points;
    std::vector<std::vector<Track>> animations;
    V3 centre{};
    float scale{1};
};
namespace {
// Resolve state names from common exports such as "Armature|Walk".
// A blank request explicitly samples the rest pose during import.
std::string_view resolveMotion(const GltfModel& m,std::string_view request){
    if(request.empty()||m.clips.empty())return {};
    for(auto& clip:m.clips)if(clip.name==request)return request;
    auto shortName=[](std::string_view name){
        name.remove_prefix(name.find_last_of("|:/")+1);
        auto end=name.find_first_of(" ._-");
        std::string key(name.substr(0,end));
        for(char& c:key)c=char(std::tolower(static_cast<unsigned char>(c)));
        return key;
    };
    auto key=shortName(request);
    std::string_view idle,alternate;
    for(auto& clip:m.clips){
        auto name=shortName(clip.name);
        if(name==key)return clip.name;
        if(name=="idle"||name=="stand"||name=="待机")idle=clip.name;
        if((key=="run"&&(name=="walk"||name=="running"||name=="jog"||name=="跑步"))||
           (key=="attack"&&(name=="slash"||name=="strike"||name=="攻击"))||
           (key=="death"&&(name=="die"||name=="dead"||name=="死亡"))||
           (key=="hit"&&(name=="hurt"||name=="damage"||name=="受击")))alternate=clip.name;
    }
    if(!alternate.empty())return alternate;
    return idle.empty()?std::string_view(m.clips.front().name):idle;
}
std::vector<Node> localPose(const GltfModel& model,std::string_view clip,float time,bool loop){
    const auto& data=*model.pose;
    auto pose=data.nodes;
    clip=resolveMotion(model,clip);
    for(size_t i=0;!clip.empty()&&i<model.clips.size();++i)if(model.clips[i].name==clip){
        float duration=model.clips[i].duration;
        if(!std::isfinite(time))time=0;
        time=std::max(0.f,time);
        if(loop&&duration>0)time=std::fmod(time,duration);
        for(auto& t:data.animations[i]){
            auto& n=pose[t.node];
            auto v=sampleTrack(t,time);
            if(t.path==cgltf_animation_path_type_rotation)n.q=v;
            else if(t.path==cgltf_animation_path_type_translation)n.t=v;
            else n.s=v;
        }
        break;
    }
    return pose;
}

void mixNode(Node& n,const Node& a,float w){
    if(n.fixed)return;
    XMStoreFloat4(&n.t,XMVectorLerp(XMLoadFloat4(&a.t),XMLoadFloat4(&n.t),w));
    XMStoreFloat4(&n.s,XMVectorLerp(XMLoadFloat4(&a.s),XMLoadFloat4(&n.s),w));
    XMStoreFloat4(&n.q,XMQuaternionSlerp(unit(XMLoadFloat4(&a.q)),unit(XMLoadFloat4(&n.q)),w));
}
std::vector<Node> layerPose(const GltfModel& m,std::string_view clip,float time,bool loop,const ChoreoTrack* tr){
    auto pose=localPose(m,clip,time,loop);
    if(!tr||tr->root < -1||tr->root>=int(pose.size())||
       !(tr->duration>0)||!std::isfinite(time))return pose;
    float phase=std::max(0.f,time)/tr->duration;
    phase=loop?phase-std::floor(phase):std::min(1.f,phase);
    auto key=poseKey(*tr,phase);
    float w=key.weight;
    if(w>0&&!tr->layer.empty())for(auto& layer:m.clips)if(layer.name==tr->layer){
        // Cycle-match the overlay even when the clip lengths differ.
        float clock=std::max(0.f,time)/tr->duration*tr->speed*layer.duration;
        auto extra=localPose(m,layer.name,clock,loop);
        std::vector<bool> mask(pose.size());
        for(unsigned index:m.pose->order){
            auto& base=pose[index];
            mask[index]=tr->root==-1||int(index)==tr->root||(base.parent>=0&&mask[base.parent]);
            if(mask[index])mixNode(base,extra[index],1-std::min(1.f,w));
        }
        break;
    }
    // Offset the selected joint in its local frame before propagating FK.
    // Coordinate conversion matches the Z reflection in the skin palette.
    if(tr->root>=0&&!pose[tr->root].fixed&&key.rotation!=std::array<float,3>{}){
        auto& joint=pose[tr->root];
        auto& v=key.rotation;
        constexpr float rad=.01745329252f;
        auto offset=XMQuaternionRotationRollPitchYaw(-v[0]*rad,-v[1]*rad,v[2]*rad);
        XMStoreFloat4(&joint.q,unit(XMQuaternionMultiply(offset,unit(XMLoadFloat4(&joint.q)))));
    }
    return pose;
}
std::vector<Node> mixedPose(const GltfModel& model,const GltfBlend& state){
    const float mix=std::isfinite(state.blend)?std::clamp(state.blend,0.f,1.f):1.f;
    if(mix==0)return layerPose(model,state.previous,state.previousTime,state.previousLoop,state.previousTrack);
    auto pose=layerPose(model,state.clip,state.time,state.loop,state.track);
    if(mix==1)return pose;
    auto from=layerPose(model,state.previous,state.previousTime,state.previousLoop,state.previousTrack);
    // Blend the complete masked states in parent space, including the outgoing
    // overlay. Dropping it at the start of a transition would pop the arms.
    for(size_t i=0;i<pose.size();++i)mixNode(pose[i],from[i],mix);
    return pose;
}

#include "foot_ik.inl"
std::vector<XMMATRIX> worldPose(const GltfPoseData& data,const std::vector<Node>& pose){
    std::vector<XMMATRIX> world(pose.size());
    for(auto i:data.order){
        auto& n=pose[i];
        auto m=n.fixed?XMLoadFloat4x4(&n.matrix):XMMatrixScalingFromVector(XMLoadFloat4(&n.s))*
            XMMatrixRotationQuaternion(unit(XMLoadFloat4(&n.q)))*XMMatrixTranslationFromVector(XMLoadFloat4(&n.t));
        world[i]=n.parent<0?m:m*world[n.parent];
    }
    return world;
}
#include "body_ik.inl"
// glTF matrices are column-major. Reading the bytes as row-major DirectX
// matrices transposes them, so a local-to-parent matrix multiplies on the left.
struct PoseBone {XMMATRIX position,normal;};
bool matrices(const GltfModel& model,const GltfBlend& state,std::vector<PoseBone>& palette){
    if(!model.pose)return false;
    auto& data=*model.pose;
    auto pose=mixedPose(model,state);
    auto world=worldPose(data,pose);
    auto flip=XMMatrixScaling(1,1,-1);
    auto centre=data.centre;
    auto normalize=flip*XMMatrixTranslation(-centre.x,-centre.y,-centre.z)*
                   XMMatrixScaling(data.scale,data.scale,data.scale);
    if(state.actor)body::evaluate(data,state,world,normalize);
    palette.reserve(data.bones.size());
    for(auto& b:data.bones){
        auto m=XMLoadFloat4x4(&b.inverseBind)*world[b.node];
        auto inv=std::abs(XMVectorGetX(XMMatrixDeterminant(m)))>1e-10f?
            XMMatrixTranspose(XMMatrixInverse(nullptr,m)):m;
        auto p=m*normalize,n=inv*flip;
        if(XMMatrixIsNaN(p)||XMMatrixIsInfinite(p)||XMMatrixIsNaN(n)||XMMatrixIsInfinite(n))return false;
        palette.push_back({p,n});
    }
    return !palette.empty();
}

// The source stream must not point into the transient cgltf document. Emit
// independent corners to retain UV seams and flat shading on missing normals.
template<class Visitor>
bool corners(const GltfPoseData& data,Visitor emit){
    for(size_t i=0;i<data.indices.size();i+=3){
        Point a=data.points[data.indices[i]],b=data.points[data.indices[i+1]],c=data.points[data.indices[i+2]];
        if(a.vertex.normal==V3{}||b.vertex.normal==V3{}||c.vertex.normal==V3{}){
            // Index order is already reversed but these positions are still RH.
            auto u=c.vertex.pos-a.vertex.pos,v=b.vertex.pos-a.vertex.pos;
            V3 n{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
            float len=std::hypot(n.x,n.y,n.z);
            n=len>1e-9f?n*(1/len):V3{0,1,0};
            for(auto p:{&a,&b,&c})if(p->vertex.normal==V3{})p->vertex.normal=n;
        }
        if(!emit(a)||!emit(b)||!emit(c))return false;
    }
    return true;
}

template<class Vertex>
void sample(const GltfModel& model,const GltfBlend& state,std::vector<Vertex>& out){
    out.clear();
    std::vector<PoseBone> palette;
    if(!matrices(model,state,palette))return;
    auto& data=*model.pose;
    out.reserve(data.indices.size());
    bool valid=corners(data,[&](const Point& p){
        auto vertex=p.vertex;
        auto src=vertex.pos,dir=vertex.normal;
        auto pos=XMVectorSet(src.x,src.y,src.z,1),normal=XMVectorSet(dir.x,dir.y,dir.z,0);
        auto a=XMVectorZero(),b=XMVectorZero();
        for(int j=0;j<4;++j)if(p.weights[j]>0){
            auto& bone=palette[p.joints[j]];
            auto w=XMVectorReplicate(p.weights[j]);
            a=XMVectorMultiplyAdd(w,XMVector3Transform(pos,bone.position),a);
            b=XMVectorMultiplyAdd(w,XMVector3TransformNormal(normal,bone.normal),b);
        }
        XMFLOAT3 x,y;
        XMStoreFloat3(&x,a);XMStoreFloat3(&y,XMVector3Normalize(b));
        if(!finite(x.x)||!finite(x.y)||!finite(x.z)||!finite(y.x)||!finite(y.y)||!finite(y.z))return false;
        vertex.pos={x.x,x.y,x.z};
        vertex.normal={y.x,y.y,y.z};
        if constexpr(std::is_same_v<Vertex,Vertex3D>)out.push_back({vertex.pos,vertex.normal});
        else out.push_back(vertex);
        return true;
    });
    if(!valid)out.clear();
}

// Embedded data only. No disk callbacks and no source path are passed to cgltf.
void loadChecked(cgltf_data& d,const cgltf_options& options){
    auto embedded=[](const char* uri){
        std::string_view text(uri);
        auto start=text.find(',');
        check(text.starts_with("data:")&&start!=text.npos&&text.substr(0,start).ends_with(";base64"),
              "仅支持自包含 glTF，外部依赖请先打包到 GLB");
        return text.substr(start+1);
    };
    check(d.asset.version&&std::string_view(d.asset.version)=="2.0","需要 glTF 2.0");
    check(d.nodes_count&&d.nodes_count<=2048&&d.meshes_count<=1024&&d.skins_count<=128&&
          d.animations_count<=128&&d.accessors_count<=16384&&d.buffers_count<=256,
          "glTF 结构超出场景限制");
    for(size_t i=0;i<d.extensions_required_count;++i)
        check(std::string_view(d.extensions_required[i])=="KHR_materials_emissive_strength"||
              std::string_view(d.extensions_required[i])=="KHR_texture_transform"||
              std::string_view(d.extensions_required[i])=="KHR_mesh_quantization","包含暂不支持的必需 glTF 扩展");
    size_t sum=0;
    for(size_t i=0;i<d.buffers_count;++i){
        auto& b=d.buffers[i];
        check(b.size&&b.size<=32*1024*1024-sum,"glTF 缓冲区过大");
        sum+=b.size;
        if(b.uri){
            auto data=embedded(b.uri);
            check(data.size()==4*((b.size+2)/3),"glTF base64 缓冲区长度无效");
        }else check(!i&&d.bin&&d.bin_size>=b.size,"GLB 缓冲区数据不完整");
    }
    for(size_t i=0;i<d.images_count;++i)if(d.images[i].uri)embedded(d.images[i].uri);
    for(size_t i=0;i<d.buffer_views_count;++i){
        auto& v=d.buffer_views[i];
        check(!v.has_meshopt_compression&&v.buffer&&v.offset<=v.buffer->size&&v.size<=v.buffer->size-v.offset&&
              v.stride<=252,"glTF 缓冲区视图越界或使用压缩格式");
    }
    for(size_t i=0;i<d.accessors_count;++i){
        auto& a=d.accessors[i];
        auto size=cgltf_calc_size(a.type,a.component_type),align=cgltf_component_size(a.component_type);
        // An indexed mesh has three scalar indices per triangle, separate
        // from the limit on positions, UVs, bones and animation tracks.
        const bool indexType=a.type==cgltf_type_scalar&&(a.component_type==cgltf_component_type_r_8u||
            a.component_type==cgltf_component_type_r_16u||a.component_type==cgltf_component_type_r_32u);
        check(size&&align&&a.buffer_view&&!a.is_sparse&&a.count&&a.count<=(indexType?1500000u:600000u)&&
              a.stride>=size&&a.stride<=252&&
              a.offset<=a.buffer_view->size&&size+(a.count-1)*a.stride<=a.buffer_view->size-a.offset&&
              (a.buffer_view->offset+a.offset)%align==0&&a.stride%align==0,"glTF 属性越界或使用稀疏数据");
    }
    check(cgltf_load_buffers(&options,&d,nullptr)==cgltf_result_success&&
          cgltf_validate(&d)==cgltf_result_success,"glTF 结构、索引或数据无效");
}
// Decode base64 within cgltf's allocation budget. Only accept embedded images
// here: the viewer and exported game never resolve a filename from the model.
void extractImages(const cgltf_data& d,const cgltf_options& options,GltfModel& model){
    check(d.images_count<=128,"glTF 图片过多");
    size_t remaining=32*1024*1024;
    model.images.reserve(d.images_count);
    for(size_t i=0;i<d.images_count;++i){
        const auto& src=d.images[i];
        check(bool(src.buffer_view)!=bool(src.uri),"glTF 贴图需要一份内嵌数据");
        auto& bytes=model.images.emplace_back();
        if(src.buffer_view){
            auto view=src.buffer_view;
            auto start=cgltf_buffer_view_data(view);
            check(view->size&&start&&view->size<=remaining,"glTF 贴图缓冲区无效或过大");
            bytes.assign(reinterpret_cast<const char*>(start),view->size);
        }else{
            // loadChecked() already verified data: and the ;base64, prefix.
            std::string_view encoded(src.uri);
            encoded.remove_prefix(encoded.find(',')+1);
            check(!encoded.empty()&&encoded.size()%4==0,"glTF 贴图编码长度无效");
            size_t n=(encoded.size()/4)*3-int(encoded.ends_with('='))-int(encoded.ends_with("=="));
            check(n<=remaining,"glTF 贴图超过 32 MiB");
            void* decoded=nullptr;
            check(cgltf_load_buffer_base64(&options,n,encoded.data(),&decoded)==cgltf_result_success,
                  "glTF 贴图编码无效");
            auto release=[&](void* p){options.memory.free_func(options.memory.user_data,p);};
            std::unique_ptr<void,decltype(release)> guard(decoded,release);
            bytes.assign(static_cast<const char*>(decoded),n);
        }
        remaining-=bytes.size();
        // WIC decodes validated image containers only when the GPU needs them.
        auto isPng=bytes.size()>=45&&bytes.starts_with("\x89PNG\r\n\x1a\n")&&bytes.compare(12,4,"IHDR")==0;
        auto isJpeg=bytes.size()>=16&&bytes.starts_with("\xff\xd8\xff");
        check(isPng||isJpeg,"glTF 贴图必须为内嵌 PNG 或 JPEG");
        if(src.mime_type)check(std::string_view(src.mime_type)==(isPng?"image/png":"image/jpeg"),
                               "glTF 贴图类型和数据不一致");
        if(isPng){
            auto read=[&](size_t at){
                unsigned n=0;
                for(size_t j=0;j<4;++j)n=n*256+static_cast<unsigned char>(bytes[at+j]);
                return n;
            };
            auto w=read(16),h=read(20);
            check(w&&h&&w<=4096&&h<=4096,"glTF 贴图尺寸须在 1 至 4096 之间");
        }
    }
}

struct UV {
    int set{};
    float x{},y{},sx{1},sy{1},angle{};
    bool operator==(const UV&) const=default;
};
UV textureViews(const cgltf_data& d,const cgltf_material& mat,GltfPart& part){
    UV shared;
    const auto& p=mat.pbr_metallic_roughness;
    const cgltf_texture_view* slots[]{&p.base_color_texture,&mat.normal_texture,&p.metallic_roughness_texture,
                                      &mat.occlusion_texture,&mat.emissive_texture};
    bool used=false;
    for(size_t i=0;i<part.maps.size();++i){
        const auto& v=*slots[i];
        if(!v.texture)continue;
        auto image=v.texture->image;
        check(image,"glTF 贴图缺少 PNG/JPEG 图像");
        part.maps[i]=int(image-d.images);
        UV mapping;
        mapping.set=v.texcoord;
        if(v.has_transform){
            const auto& t=v.transform;
            numbers(t.offset,2);numbers(t.scale,2);numbers(&t.rotation,1);
            mapping={t.has_texcoord?t.texcoord:v.texcoord,t.offset[0],t.offset[1],t.scale[0],t.scale[1],t.rotation};
        }
        check(mapping.set>=0&&(!used||shared==mapping),"每个 glTF 材质的贴图请使用同一套 UV 坐标和变换");
        shared=mapping;used=true;
    }
    if(mat.normal_texture.texture){
        numbers(&mat.normal_texture.scale,1);part.normalScale=mat.normal_texture.scale;
    }
    if(mat.occlusion_texture.texture){
        numbers(&mat.occlusion_texture.scale,1);part.occlusion=std::clamp(mat.occlusion_texture.scale,0.f,1.f);
    }
    if(mat.alpha_mode==cgltf_alpha_mode_mask){
        numbers(&mat.alpha_cutoff,1);
        float alpha=mat.has_pbr_metallic_roughness?p.base_color_factor[3]:1;
        part.alphaCutoff=std::clamp(mat.alpha_cutoff/std::max(1e-6f,alpha),0.f,1.001f);
    }
    return shared;
}
void parse(const cgltf_data& d,GltfModel& model){
    auto pose=std::make_shared<GltfPoseData>();
    model.pose=pose;
    auto& data=*pose;
    auto id=[&](const cgltf_node* n){check(n,"glTF 节点不存在");return unsigned(n-d.nodes);};
    auto bind=[&](const cgltf_node* n,const float* values){
        Bone bone;bone.node=id(n);
        if(values){numbers(values,16);bone.inverseBind=Mat(values);}
        else XMStoreFloat4x4(&bone.inverseBind,XMMatrixIdentity());
        data.bones.push_back(bone);
    };
    data.nodes.resize(d.nodes_count);
    for(unsigned i=0;i<d.nodes_count;++i){
        auto& node=d.nodes[i];
        model.nodeNames.emplace_back(node.name&&node.name[0]?node.name:"Node");
        auto& n=data.nodes[i];
        n.parent=node.parent?int(id(node.parent)):-1;
        n.fixed=node.has_matrix!=0;
        if(n.fixed){numbers(node.matrix,16);n.matrix=Mat(node.matrix);}
        else{
            numbers(node.rotation,4);numbers(node.translation,3);numbers(node.scale,3);
            n.q=F4(node.rotation);
            n.t={node.translation[0],node.translation[1],node.translation[2],0};
            n.s={node.scale[0],node.scale[1],node.scale[2],0};
        }
        if(!node.parent)data.order.push_back(i);
        bind(&node,nullptr);
    }
    std::vector<bool> active(d.nodes_count,d.scene==nullptr&&d.scenes_count==0);
    const auto* scene=d.scene?d.scene:d.scenes_count?d.scenes:nullptr;
    if(scene)for(size_t i=0;i<scene->nodes_count;++i)active[id(scene->nodes[i])]=true;
    for(size_t i=0;i<data.order.size();++i){
        unsigned index=data.order[i];
        auto& node=d.nodes[index];
        check(data.order.size()+node.children_count<=d.nodes_count,"glTF 节点重复或出现环路");
        for(size_t j=0;j<node.children_count;++j){
            auto k=id(node.children[j]);
            active[k]=active[index];data.order.push_back(k);
        }
    }
    check(data.order.size()==d.nodes_count,"glTF 节点层级无效");
    std::vector<unsigned> start(d.skins_count);
    for(size_t i=0;i<d.skins_count;++i){
        auto& skin=d.skins[i];start[i]=unsigned(data.bones.size());
        auto a=skin.inverse_bind_matrices;
        check(skin.joints_count&&skin.joints_count<=512&&model.joints+skin.joints_count<=4096&&
              (!a||(a->count==skin.joints_count&&a->type==cgltf_type_mat4)),"glTF 关节或绑定矩阵无效");
        model.joints+=unsigned(skin.joints_count);
        for(size_t j=0;j<skin.joints_count;++j){
            float v[16]{};
            if(a)check(cgltf_accessor_read_float(a,j,v,16),"无法读取 glTF 绑定矩阵");
            bind(skin.joints[j],a?v:nullptr);
        }
    }
    for(unsigned k=0;k<d.nodes_count;++k){
        auto& node=d.nodes[k];
        if(!active[k]||!node.mesh)continue;
        for(size_t i=0;i<node.mesh->primitives_count;++i){
            auto& mesh=node.mesh->primitives[i];
            check(mesh.type==cgltf_primitive_type_triangles&&!mesh.has_draco_mesh_compression&&
                  !mesh.targets_count&&!node.has_mesh_gpu_instancing,"支持非压缩三角网格与骨骼动画");
            auto attr=[&](cgltf_attribute_type type,int set=0){
                for(size_t j=0;j<mesh.attributes_count;++j)
                    if(mesh.attributes[j].type==type&&mesh.attributes[j].index==set)return mesh.attributes[j].data;
                return static_cast<cgltf_accessor*>(nullptr);
            };
            auto pos=attr(cgltf_attribute_type_position),norm=attr(cgltf_attribute_type_normal);
            auto joints=attr(cgltf_attribute_type_joints),weights=attr(cgltf_attribute_type_weights);
            auto color=attr(cgltf_attribute_type_color);
            check(pos&&pos->count+data.points.size()<=600000,"glTF 顶点不存在或超过 60 万个");
            V3 base{1,1,1};
            GltfPart m;
            UV uv;
            unsigned finish=0;
            if(auto* mat=mesh.material){
                // Pack the optional finish in the unused high byte of RGB.
                // Keep named glTF materials portable to other PBR viewers.
                if(mat->name){
                    constexpr std::string_view profiles[]{"Fuya.Skin","Fuya.Alloy","Fuya.Wool","Fuya.Iris","Fuya.Hair"};
                    for(unsigned profile=0;profile<std::size(profiles);++profile)if(profiles[profile]==mat->name)finish=(profile+1)<<24;
                }
                uv=textureViews(d,*mat,m);
                if(mat->has_pbr_metallic_roughness){
                    auto& p=mat->pbr_metallic_roughness;
                    auto c=p.base_color_factor;numbers(c,4);numbers(&p.metallic_factor,1);numbers(&p.roughness_factor,1);
                    base={c[0],c[1],c[2]};
                    m.metallic=std::clamp(p.metallic_factor,0.f,1.f);
                    m.roughness=std::clamp(p.roughness_factor,0.f,1.f);
                }
                auto f=mat->emissive_factor;numbers(f,3);
                auto power=mat->has_emissive_strength?mat->emissive_strength.emissive_strength:1.f;
                numbers(&power,1);m.glow=std::clamp(std::max({f[0],f[1],f[2]})*power,0.f,4.f);
            }
            auto coords=attr(cgltf_attribute_type_texcoord,uv.set);
            bool textured=std::any_of(m.maps.begin(),m.maps.end(),[](int j){return j>=0;});
            check(coords||!textured,"glTF 材质引用的 UV 坐标不存在");
            float c0=std::cos(uv.angle),s0=std::sin(uv.angle);
            m.color=rgb(base);
            unsigned first=unsigned(data.points.size());
            for(size_t j=0;j<pos->count;++j){
                Point point;
                auto p=readVector(pos,j,3);
                auto n=norm?readVector(norm,j,3):F4{};
                auto c=color?readVector(color,j,color->type==cgltf_type_vec3?3:4):F4{1,1,1,1};
                point.vertex={{p.x,p.y,p.z},{n.x,n.y,n.z},rgb(base,c)|finish,m.metallic,m.roughness,m.glow};
                if(coords){
                    auto t=readVector(coords,j,2);
                    point.vertex.u=uv.x+uv.sx*t.x*c0-uv.sy*t.y*s0;
                    point.vertex.v=uv.y+uv.sx*t.x*s0+uv.sy*t.y*c0;
                    check(finite(point.vertex.u)&&finite(point.vertex.v),"glTF UV 坐标无效");
                }
                if(node.skin){
                    auto bones=readVector(joints,j,4),w=readVector(weights,j,4);
                    std::array<float,4> a{bones.x,bones.y,bones.z,bones.w};
                    point.weights={w.x,w.y,w.z,w.w};
                    float total=w.x+w.y+w.z+w.w;
                    check(total>1e-8f,"glTF 顶点蒙皮总权重不能为零");
                    for(size_t r=0;r<4;++r){
                        check(a[r]>=0&&a[r]<float(node.skin->joints_count)&&a[r]==std::floor(a[r])&&point.weights[r]>=0,
                              "glTF 顶点蒙皮指向无效关节");
                        point.joints[r]=start[node.skin-d.skins]+unsigned(a[r]);
                        point.weights[r]/=total;
                    }
                }else point.joints[0]=k;
                data.points.push_back(point);
            }
            auto count=mesh.indices?mesh.indices->count:pos->count;
            check(count%3==0&&data.indices.size()+count<=1500000,"glTF 三角面不完整或超过 50 万个");
            m.first=unsigned(data.indices.size());m.count=unsigned(count);
            model.parts.push_back(m);
            for(size_t j=0;j<count;++j){
                // Flipping Z to left-handed space reverses winding.
                size_t at=j%3==0?j:j%3==1?j+1:j-1;
                auto u=mesh.indices?cgltf_accessor_read_index(mesh.indices,at):at;
                check(u<pos->count,"glTF 索引越界");
                data.indices.push_back(first+unsigned(u));
            }
        }
    }
    check(!data.indices.empty(),"glTF 默认场景没有三角面");
    model.triangles=unsigned(data.indices.size()/3);model.vertices=unsigned(data.points.size());
    size_t keys=0;
    for(size_t i=0;i<d.animations_count;++i){
        auto& anim=d.animations[i];
        std::string name=anim.name?anim.name:"";
        check(name.size()<=255,"动画名称超过 255 字节");
        if(name.empty())name="clip"+std::to_string(i);
        while(std::any_of(model.clips.begin(),model.clips.end(),[&](auto& c){return c.name==name;}))name+="_";
        auto& clip=model.clips.emplace_back(GltfClip{name,0});
        auto& channels=data.animations.emplace_back();
        for(size_t j=0;j<anim.channels_count;++j){
            auto& channel=anim.channels[j];auto src=channel.sampler;
            auto& t=channels.emplace_back();
            t.node=id(channel.target_node);
            t.path=channel.target_path;t.method=src->interpolation;
            check(!data.nodes[t.node].fixed&&t.path>=cgltf_animation_path_type_translation&&
                  t.path<=cgltf_animation_path_type_scale,"glTF 动画仅支持 TRS 通道");
            size_t n=src->input->count;
            keys+=n;
            check(keys<=250000&&src->output->count==n*(t.method==cgltf_interpolation_type_cubic_spline?3:1),
                  "glTF 关键帧数量无效");
            for(size_t q=0;q<n;++q){
                float time=readVector(src->input,q,1).x;
                check(time>=0&&(q==0||time>t.times.back()),"glTF 关键帧时间必须递增");
                t.times.push_back(time);
            }
            clip.duration=std::max(clip.duration,t.times.back());
            for(size_t q=0;q<src->output->count;++q)
                t.values.push_back(readVector(src->output,q,t.path==cgltf_animation_path_type_rotation?4:3));
        }
    }
    std::vector<Vertex3D> vertices;
    sample(model,GltfBlend{},vertices);
    check(!vertices.empty(),"模型姿势无效");
    V3 low=vertices.front().pos,high=low;
    for(auto& v:vertices){
        auto p=v.pos;
        low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
        high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
    }
    V3 size=high-low;
    float span=size.y>1e-6f?size.y:std::max(size.x,size.z);
    check(span>1e-6f,"glTF 缺少有效尺寸");
    data.scale=1/span;
    data.centre=(high+low)*.5f;
    data.legNodes=foot::autoMap(model.nodeNames);
    data.humanoid=body::infer(model,data);
    if(model.joints){
        auto rest=worldPose(data,data.nodes);
        data.rest.resize(rest.size());
        for(size_t i=0;i<rest.size();++i)XMStoreFloat4x4(&data.rest[i],rest[i]);
    }
    model.extent=size*data.scale;
}
}
#include "motion_match.inl"
void bindRetarget(GltfBlend& state,const Object3D& actor,const Project& project){
    state.actor=&actor;state.donor=nullptr;
    auto& key=actor.body.source;
    if(key.empty()||(!state.bodyReport&&!body::active(actor)))return;
    auto* file=project.asset(key);
    if(!file||file->kind!=Kind::Mesh)return;
    if(file->parsedGltf){state.donor=file->parsedGltf.get();return;}
    // Studio may hold only the source bytes. The renderer consumes the
    // borrowed pointer immediately, before preparing the next actor.
    thread_local std::string previous;
    thread_local GltfModel parsed;
    auto bytes=file->mapped.empty()?std::string_view(file->data):file->mapped;
    if(bytes.empty())return;
    if(previous!=bytes){
        std::string why;
        previous=bytes;
        parseGltf(bytes,parsed,why);
    }
    if(parsed.pose)state.donor=&parsed;
}
const GltfClip* resolvedClip(const GltfModel& m,std::string_view request){
    auto name=resolveMotion(m,request);
    for(auto& clip:m.clips)if(clip.name==name)return &clip;
    return nullptr;
}
bool gltfName(std::string_view file){
    auto dot=file.rfind('.');
    if(dot==file.npos||file.size()-dot>5)return false;
    std::string ext(file.substr(dot));
    for(char& ch:ext)ch=char(std::tolower(static_cast<unsigned char>(ch)));
    return ext==".gltf"||ext==".glb";
}
bool parseGltf(std::string_view bytes,GltfModel& model,std::string& error){
    model={};error.clear();
    try{
        check(!bytes.empty()&&bytes.size()<=32*1024*1024,"glTF 文件为空或超过 32 MiB");
        std::size_t remaining=128*1024*1024;
        cgltf_options options{};
        options.memory.user_data=&remaining;
        options.memory.alloc_func=[](void* context,size_t n)->void*{
            auto& left=*static_cast<size_t*>(context);
            if(n>left)return nullptr;
            left-=n;return std::malloc(std::max(n,size_t(1)));
        };
        options.memory.free_func=[](void*,void* p){std::free(p);};
        cgltf_data* parsed=nullptr;
        auto result=cgltf_parse(&options,bytes.data(),bytes.size(),&parsed);
        std::unique_ptr<cgltf_data,decltype(&cgltf_free)> owner(parsed,cgltf_free);
        check(result==cgltf_result_success&&parsed,"无法解析 glTF 2.0 文件");
        loadChecked(*parsed,options);
        GltfModel imported;
        extractImages(*parsed,options,imported);
        parse(*parsed,imported);
        model=std::move(imported);
        return true;
    }catch(const std::exception& ex){error=ex.what();return false;}
}
void sampleGltf(const GltfModel& m,std::string_view clip,float t,std::vector<Vertex3D>& out,bool loop){
    sample(m,GltfBlend{clip,t,loop},out);
}
void sampleGltf(const GltfModel& m,std::string_view clip,float t,std::vector<GltfVertex>& out,bool loop){
    sample(m,GltfBlend{clip,t,loop},out);
}
void gltfSkin(const GltfModel& model,std::vector<GltfSkinVertex>& out){
    out.clear();
    if(!model.pose)return;
    out.reserve(model.pose->indices.size());
    corners(*model.pose,[&](const Point& p){
        out.push_back({p.vertex,p.joints,p.weights});return true;
    });
}
bool gltfPalette(const GltfModel& model,const GltfBlend& state,std::vector<GltfBone>& out){
    out.clear();
    std::vector<PoseBone> palette;
    if(!matrices(model,state,palette))return false;
    out.resize(palette.size());
    for(size_t i=0;i<palette.size();++i){
        Mat p,n;
        XMStoreFloat4x4(&p,palette[i].position);XMStoreFloat4x4(&n,palette[i].normal);
        std::memcpy(out[i].position,&p,sizeof(p));
        std::memcpy(out[i].normal,&n,sizeof(n));
    }
    return true;
}
void sampleGltf(const GltfModel& m,const GltfBlend& state,std::vector<GltfVertex>& out){
    sample(m,state,out);
}
} // namespace fuya::studio
