#include "fuya/gltf.hpp"
#include <ufbx.h>
#include <memory>
#include <stdexcept>
#include <charconv>
#include <array>
#include <algorithm>
#include <cmath>

namespace fuya::studio {
namespace {
float dot3(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross3(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
std::string_view field(std::string_view& line){
    line.remove_prefix(std::min(line.find_first_not_of(" \t\r"),line.size()));
    auto n=std::min(line.find_first_of(" \t\r"),line.size());
    auto token=line.substr(0,n);line.remove_prefix(n);
    return token;
}
bool number(std::string_view& line,float& value){
    auto word=field(line);
    if(word.starts_with('+'))word.remove_prefix(1);
    if(word.empty())return false;
    auto end=word.data()+word.size();
    auto parsed=std::from_chars(word.data(),end,value);
    return parsed.ec==std::errc{}&&parsed.ptr==end&&std::isfinite(value)&&std::abs(value)<=1.e6f;
}
bool reference(std::string_view word,int n,int& result){
    if(word.empty())return false;
    int value=0;
    auto end=word.data()+word.size();
    auto parsed=std::from_chars(word.data(),end,value);
    if(parsed.ec!=std::errc{}||parsed.ptr!=end||!value)return false;
    result=value<0?n+value:value-1;
    return result>=0&&result<n;
}
struct Corner {int pos{-1},tex{-1},normal{-1};};
// Existing OBJ assets use independent unit extents for compatibility. Imported
// assemblies need one common scale so their original proportions survive.
constexpr std::string_view fbxHeader="# Fuya FBX static\n";
constexpr std::size_t objLimit=32U*1024*1024;

class StaticObj {
    std::string out{fbxHeader};
    std::size_t positions{},textures{},normals{},triangles{};
    std::vector<uint32_t> indices;
    void checkSize() const {
        if(out.size()>objLimit)throw std::runtime_error("FBX 转换后的 OBJ 超过 32 MiB，请精简网格");
    }
    void scalar(ufbx_real x) {
        if(!std::isfinite(x)||std::abs(x)>1.e6)
            throw std::runtime_error("FBX 顶点、UV 或法线数值无效");
        char buf[48];
        const auto end=std::to_chars(buf,buf+sizeof(buf),static_cast<float>(x));
        out.append(buf,end.ptr);
    }
    void triple(ufbx_vec3 point) {
        scalar(point.x);out+=' ';scalar(point.y);out+=' ';scalar(point.z);out+='\n';
        checkSize();
    }
    void index(std::size_t base,uint32_t local) {
        char buf[24];
        const auto end=std::to_chars(buf,buf+sizeof(buf),base+local+1);
        out.append(buf,end.ptr);
    }
public:
    void add(const ufbx_node& node) {
        if(!node.visible||!node.mesh||!node.mesh->num_triangles)return;
        const auto& mesh=*node.mesh;
        const auto& pos=mesh.vertex_position;
        const auto& uv=mesh.vertex_uv;
        const auto& normal=mesh.vertex_normal;
        if(mesh.num_triangles>500000-triangles || pos.values.count>600000-positions ||
           uv.values.count>1500000-textures || normal.values.count>1500000-normals)
            throw std::runtime_error("FBX 合并实例后超过 60 万顶点或 50 万三角面，请拆分模型");
        if(mesh.max_face_triangles>8192)
            throw std::runtime_error("FBX 单个多边形过大，请先在建模软件中三角化");
        const auto& world=node.geometry_to_world;
        const auto normalMatrix=ufbx_matrix_for_normals(&world);
        const bool mirrored=ufbx_matrix_determinant(&world)<0;
        for(auto point:pos.values) {
            out+="v ";triple(ufbx_transform_position(&world,point));
        }
        for(auto tex:uv.values) {
            out+="vt ";scalar(tex.x);out+=' ';scalar(tex.y);out+='\n';checkSize();
        }
        for(auto n:normal.values) {
            out+="vn ";triple(ufbx_vec3_normalize(ufbx_transform_direction(&normalMatrix,n)));
        }
        indices.resize(3*mesh.max_face_triangles);
        for(auto face:mesh.faces){
            if(face.num_indices<3)continue;
            const auto count=ufbx_triangulate_face(indices.data(),indices.size(),&mesh,face);
            if(count!=face.num_indices-2)throw std::runtime_error("无法三角化 FBX 多边形");
            for(uint32_t i=0;i<count;++i){
                if(mirrored)std::swap(indices[i*3+1],indices[i*3+2]);
                out+='f';
                for(unsigned j=0;j<3;++j){
                    const auto corner=indices[i*3+j];
                    out+=' ';index(positions,pos.indices[corner]);
                    if(uv.exists||normal.exists)out+='/';
                    if(uv.exists)index(textures,uv.indices[corner]);
                    if(normal.exists){out+='/';index(normals,normal.indices[corner]);}
                }
                out+='\n';checkSize();
            }
        }
        positions+=pos.values.count;textures+=uv.values.count;
        normals+=normal.values.count;triangles+=mesh.num_triangles;
    }
    std::string finish() {
        if(!triangles)throw std::runtime_error("FBX 没有可见网格，请选择包含几何体的文件");
        return std::move(out);
    }
};
}

// FBX is imported once as static geometry. Each instance has a world-space
// transform, while split indices retain UV seams and hard normals.
std::string fbxToObj(std::string_view bytes){
    if(bytes.empty()||bytes.size()>objLimit)throw std::runtime_error("FBX 为空或超过 32 MiB");
    ufbx_load_opts opts{};
    opts.file_format=UFBX_FILE_FORMAT_FBX;
    opts.load_external_files=false;
    opts.ignore_embedded=true;
    opts.ignore_animation=true;
    opts.skip_skin_vertices=true;
    opts.skip_mesh_parts=true;
    opts.node_depth_limit=128;
    opts.temp_allocator.memory_limit=128U*1024*1024;
    opts.result_allocator.memory_limit=256U*1024*1024;
    opts.index_error_handling=UFBX_INDEX_ERROR_HANDLING_ABORT_LOADING;
    opts.target_axes=ufbx_axes_left_handed_y_up;
    opts.target_unit_meters=1;
    opts.generate_missing_normals=true;
    ufbx_error error{};
    std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)> scene(
        ufbx_load_memory(bytes.data(),bytes.size(),&opts,&error),&ufbx_free_scene);
    if(!scene){
        if(error.type==UFBX_ERROR_MEMORY_LIMIT||error.type==UFBX_ERROR_NODE_DEPTH_LIMIT)
            throw std::runtime_error("FBX 层级或内存超限，请简化层级或分批导出");
        throw std::runtime_error("无法解析 FBX，请检查文件版本、完整性和网格索引");
    }
    if(scene->nodes.count>65536)throw std::runtime_error("FBX 节点过多，请拆分场景");
    StaticObj output;
    for(auto* node:scene->nodes)output.add(*node);
    return output.finish();
}

// OBJ geometry, optional UV and authored normals. Material paths never access
// the filesystem. Separate indices preserve hard edges and texture seams.
bool parseObj(std::string_view data,std::vector<Vertex3D>& triangles,std::string& error){
    triangles.clear();error.clear();
    auto fail=[&](const char* reason){error=reason;triangles.clear();return false;};
    if(data.size()>32*1024*1024||data.find('\0')!=data.npos)return fail("OBJ 超过 32 MiB 或含二进制数据");
    if(data.starts_with("\xef\xbb\xbf"))data.remove_prefix(3);
    const bool uniformScale=data.starts_with(fbxHeader);
    std::vector<V3> vertices,normals;
    std::vector<std::array<float,2>> uvs;
    std::vector<std::array<Corner,3>> faces;
    V3 a{1e7f,1e7f,1e7f},b=a*(-1);
    while(!data.empty()){
        auto n=std::min(data.find('\n'),data.size());
        auto row=data.substr(0,n);data.remove_prefix(std::min(data.size(),n+1));
        if(row.size()>65536)return fail("OBJ 行过长");
        row=row.substr(0,row.find('#'));
        auto token=field(row);
        if(token=="v"||token=="vn"){
            V3 v;
            if(!number(row,v.x)||!number(row,v.y)||!number(row,v.z))return fail("OBJ 坐标无效");
            if(token=="vn"){
                if(normals.size()>=1500000)return fail("OBJ 法线过多");
                normals.push_back(v);continue;
            }
            if(vertices.size()>=600000)return fail("OBJ 顶点超过 60 万");
            a={std::min(a.x,v.x),std::min(a.y,v.y),std::min(a.z,v.z)};
            b={std::max(b.x,v.x),std::max(b.y,v.y),std::max(b.z,v.z)};
            vertices.push_back(v);
        }else if(token=="vt"){
            float u=0,v=0;
            if(!number(row,u)||(row.find_first_not_of(" \t\r")!=row.npos&&!number(row,v))||uvs.size()>=1500000)
                return fail("OBJ 纹理坐标无效或过多");
            uvs.push_back({u,1-v});
        }else if(token=="f"){
            Corner first,prev;int count=0;
            while(!(token=field(row)).empty()){
                Corner c;
                auto sep=token.find('/');
                if(!reference(token.substr(0,sep),int(vertices.size()),c.pos))return fail("OBJ 面引用不存在的顶点");
                if(sep!=token.npos){
                    token.remove_prefix(sep+1);auto slash=token.find('/');
                    auto t=token.substr(0,slash);
                    // Legacy exports may carry placeholder indices but no vt/vn arrays.
                    if(!t.empty()&&!uvs.empty()&&!reference(t,int(uvs.size()),c.tex))return fail("OBJ 纹理坐标索引无效");
                    if(slash!=token.npos&&!normals.empty()&&!reference(token.substr(slash+1),int(normals.size()),c.normal))
                        return fail("OBJ 法线索引无效");
                }
                if(!count)first=c;
                if(count>=2){
                    if(faces.size()>=500000)return fail("OBJ 超过 50 万三角面");
                    faces.push_back({first,prev,c});
                }
                prev=c;++count;
            }
            if(count<3)return fail("OBJ 面不足三个顶点");
        }
    }
    auto span=b-a,center=(a+b)*.5f;
    if(uniformScale){
        const auto longest=std::max({span.x,span.y,span.z});
        span={longest,longest,longest};
    }
    for(auto& v:vertices){
        v=v-center;
        v={v.x/std::max(span.x,1e-8f),v.y/std::max(span.y,1e-8f),v.z/std::max(span.z,1e-8f)};
    }
    triangles.reserve(faces.size()*3);
    for(auto& face:faces){
        auto v=vertices[face[0].pos],u=vertices[face[1].pos]-v,w=vertices[face[2].pos]-v;
        auto normal=cross3(u,w);
        float len=std::sqrt(dot3(normal,normal));
        if(len<1.e-10f)continue;
        bool mapped=face[0].tex>=0&&face[1].tex>=0&&face[2].tex>=0;
        for(auto& c:face){
            Vertex3D out{vertices[c.pos],normal*(1/len)};
            if(mapped){out.authoredUV=true;out.u=uvs[c.tex][0];out.v=uvs[c.tex][1];}
            if(c.normal>=0){
                auto authored=normals[c.normal];
                authored={authored.x*std::max(span.x,1.e-8f),authored.y*std::max(span.y,1.e-8f),authored.z*std::max(span.z,1.e-8f)};
                float l=std::sqrt(dot3(authored,authored));
                if(l>1.e-12f)out.normal=authored*(1/l);
            }
            triangles.push_back(out);
        }
    }
    return !triangles.empty()||fail("OBJ 没有可用三角面");
}
std::vector<GltfVertex> detailVertices(const std::vector<Vertex3D>& vertices){
    std::vector<GltfVertex> out;out.reserve(vertices.size());
    for(auto& v:vertices){
        auto n=v.normal,p=v.pos;
        GltfVertex dst{p,n};
        dst.u=v.authoredUV?v.u:.5f+(std::abs(n.x)>.707f?-p.z:p.x);
        dst.v=v.authoredUV?v.v:.5f+(std::abs(n.y)>.707f?p.z:-p.y);
        out.push_back(dst);
    }
    return out;
}
#include "model_detail.inl"
}
