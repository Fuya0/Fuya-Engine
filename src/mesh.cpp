#include "fuya/space.hpp"
#include <charconv>
#include <sstream>
#include <array>
#include <locale>

namespace fuya::studio {
// Only geometry is imported. OBJ material paths are never opened.
bool parseObj(std::string_view data,std::vector<Vertex3D>& triangles,std::string& error){
    triangles.clear();error.clear();
    auto fail=[&](const char* reason){error=reason;triangles.clear();return false;};
    if(data.size()>8*1024*1024||data.find('\0')!=data.npos)return fail("OBJ 超过 8 MiB 或含二进制数据");
    if(data.starts_with("\xef\xbb\xbf"))data.remove_prefix(3);
    std::istringstream input{std::string(data)};
    std::vector<V3> vertices;
    std::vector<std::array<int,3>> faces;
    V3 a{1e7f,1e7f,1e7f},b=a*(-1);
    std::string line,token;
    while(std::getline(input,line)){
        if(line.size()>65536)return fail("OBJ 行过长");
        line.resize(std::min(line.size(),line.find('#')));
        std::istringstream row(line);row.imbue(std::locale::classic());
        if(!(row>>token))continue;
        if(token=="v"){
            V3 v;
            if(!(row>>v.x>>v.y>>v.z)||vertices.size()>=200000)return fail("OBJ 顶点无效或超过 20 万");
            for(float f:{v.x,v.y,v.z})if(!std::isfinite(f)||std::abs(f)>1e6f)return fail("OBJ 坐标越界");
            a={std::min(a.x,v.x),std::min(a.y,v.y),std::min(a.z,v.z)};
            b={std::max(b.x,v.x),std::max(b.y,v.y),std::max(b.z,v.z)};
            vertices.push_back(v);
        }else if(token=="f"){
            int first=0,prev=0,n=0;
            while(row>>token){
                int index=0;
                auto end=token.data()+std::min(token.size(),token.find('/'));
                auto result=std::from_chars(token.data(),end,index);
                if(result.ec!=std::errc{}||result.ptr!=end||!index)return fail("OBJ 面索引无效");
                index=index<0?int(vertices.size())+index:index-1;
                if(index<0||index>=int(vertices.size()))return fail("OBJ 面引用不存在的顶点");
                if(!n)first=index;
                if(n>=2){
                    if(faces.size()>=100000)return fail("OBJ 超过 10 万三角面");
                    faces.push_back({first,prev,index});
                }
                prev=index;++n;
            }
            if(n<3)return fail("OBJ 面不足三个顶点");
        }
    }
    auto span=b-a,center=(a+b)*.5f;
    for(auto& v:vertices){
        v=v-center;
        v={v.x/std::max(span.x,1e-8f),v.y/std::max(span.y,1e-8f),v.z/std::max(span.z,1e-8f)};
    }
    for(auto& face:faces){
        auto v=vertices[face[0]],u=vertices[face[1]]-v,w=vertices[face[2]]-v;
        V3 n{u.y*w.z-u.z*w.y,u.z*w.x-u.x*w.z,u.x*w.y-u.y*w.x};
        float length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if(length<1e-10f)continue;
        for(int i:face)triangles.push_back({vertices[i],n*(1/length)});
    }
    return !triangles.empty()||fail("OBJ 没有可用三角面");
}
}
