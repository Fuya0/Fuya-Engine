#include "fuya/gltf.hpp"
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
}
// OBJ geometry, optional UV and authored normals. Material paths never access
// the filesystem. Separate indices preserve hard edges and texture seams.
bool parseObj(std::string_view data,std::vector<Vertex3D>& triangles,std::string& error){
    triangles.clear();error.clear();
    auto fail=[&](const char* reason){error=reason;triangles.clear();return false;};
    if(data.size()>32*1024*1024||data.find('\0')!=data.npos)return fail("OBJ 超过 32 MiB 或含二进制数据");
    if(data.starts_with("\xef\xbb\xbf"))data.remove_prefix(3);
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
