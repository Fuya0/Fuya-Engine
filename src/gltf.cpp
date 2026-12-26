#include "fuya/gltf.hpp"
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
// glTF matrices are column-major. Reading the bytes as row-major DirectX
// matrices transposes them, so a local-to-parent matrix multiplies on the left.
template<class Vertex>
void sample(const GltfModel& model,std::string_view clip,float time,std::vector<Vertex>& out,bool loop){
    out.clear();
    if(!model.pose)return;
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
    std::vector<XMMATRIX> world(pose.size());
    for(auto i:data.order){
        auto& n=pose[i];
        auto m=n.fixed?XMLoadFloat4x4(&n.matrix):XMMatrixScalingFromVector(XMLoadFloat4(&n.s))*
            XMMatrixRotationQuaternion(unit(XMLoadFloat4(&n.q)))*XMMatrixTranslationFromVector(XMLoadFloat4(&n.t));
        world[i]=n.parent<0?m:m*world[n.parent];
    }
    struct Palette {XMMATRIX position,normal;};
    std::vector<Palette> palette;
    palette.reserve(data.bones.size());
    for(auto& b:data.bones){
        auto m=XMLoadFloat4x4(&b.inverseBind)*world[b.node];
        if(XMMatrixIsNaN(m)||XMMatrixIsInfinite(m)){out.clear();return;}
        auto inv=std::abs(XMVectorGetX(XMMatrixDeterminant(m)))>1e-10f?
            XMMatrixTranspose(XMMatrixInverse(nullptr,m)):m;
        palette.push_back({m,inv});
    }
    std::vector<GltfVertex> transformed;
    transformed.reserve(data.points.size());
    for(auto& p:data.points){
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
        if(!finite(x.x)||!finite(x.y)||!finite(x.z)||!finite(y.x)||!finite(y.y)||!finite(y.z))return;
        vertex.pos=(V3{x.x,x.y,-x.z}-data.centre)*data.scale;
        vertex.normal={y.x,y.y,-y.z};
        transformed.push_back(vertex);
    }
    out.reserve(data.indices.size());
    for(size_t i=0;i<data.indices.size();i+=3){
        auto a=transformed[data.indices[i]],b=transformed[data.indices[i+1]],c=transformed[data.indices[i+2]];
        if(a.normal==V3{}){
            auto u=b.pos-a.pos,v=c.pos-a.pos;
            V3 n{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
            float len=std::hypot(n.x,n.y,n.z);
            a.normal=b.normal=c.normal=len>1e-9f?n*(1/len):V3{0,1,0};
        }
        for(auto& v:{a,b,c}){
            if constexpr(std::is_same_v<Vertex,Vertex3D>)out.push_back({v.pos,v.normal});
            else out.push_back(v);
        }
    }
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
              std::string_view(d.extensions_required[i])=="KHR_mesh_quantization","包含暂不支持的必需 glTF 扩展");
    size_t sum=0;
    for(size_t i=0;i<d.buffers_count;++i){
        auto& b=d.buffers[i];
        check(b.size&&b.size<=16*1024*1024-sum,"glTF 缓冲区过大");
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
        check(size&&align&&a.buffer_view&&!a.is_sparse&&a.count&&a.count<=600000&&a.stride>=size&&a.stride<=252&&
              a.offset<=a.buffer_view->size&&size+(a.count-1)*a.stride<=a.buffer_view->size-a.offset&&
              (a.buffer_view->offset+a.offset)%align==0&&a.stride%align==0,"glTF 属性越界或使用稀疏数据");
    }
    check(cgltf_load_buffers(&options,&d,nullptr)==cgltf_result_success&&
          cgltf_validate(&d)==cgltf_result_success,"glTF 结构、索引或数据无效");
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
            auto attr=[&](cgltf_attribute_type type){
                for(size_t j=0;j<mesh.attributes_count;++j)
                    if(mesh.attributes[j].type==type&&mesh.attributes[j].index==0)return mesh.attributes[j].data;
                return static_cast<cgltf_accessor*>(nullptr);
            };
            auto pos=attr(cgltf_attribute_type_position),norm=attr(cgltf_attribute_type_normal);
            auto joints=attr(cgltf_attribute_type_joints),weights=attr(cgltf_attribute_type_weights);
            auto color=attr(cgltf_attribute_type_color);
            check(pos&&pos->count+data.points.size()<=300000,"glTF 顶点不存在或超过 30 万个");
            V3 base{1,1,1};
            GltfPart m;
            if(auto* mat=mesh.material){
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
            m.color=rgb(base);
            unsigned first=unsigned(data.points.size());
            for(size_t j=0;j<pos->count;++j){
                Point point;
                auto p=readVector(pos,j,3);
                auto n=norm?readVector(norm,j,3):F4{};
                auto c=color?readVector(color,j,color->type==cgltf_type_vec3?3:4):F4{1,1,1,1};
                point.vertex={{p.x,p.y,p.z},{n.x,n.y,n.z},rgb(base,c),m.metallic,m.roughness,m.glow};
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
            check(count%3==0&&data.indices.size()+count<=300000,"glTF 三角面不完整或超过 10 万个");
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
    sample(model,"",0,vertices,false);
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
    model.extent=size*data.scale;
}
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
        check(!bytes.empty()&&bytes.size()<=16*1024*1024,"glTF 文件为空或超过 16 MiB");
        std::size_t remaining=64*1024*1024;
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
        parse(*parsed,imported);
        model=std::move(imported);
        return true;
    }catch(const std::exception& ex){error=ex.what();return false;}
}
void sampleGltf(const GltfModel& m,std::string_view clip,float t,std::vector<Vertex3D>& out,bool loop){
    sample(m,clip,t,out,loop);
}
void sampleGltf(const GltfModel& m,std::string_view clip,float t,std::vector<GltfVertex>& out,bool loop){
    sample(m,clip,t,out,loop);
}
} // namespace fuya::studio
