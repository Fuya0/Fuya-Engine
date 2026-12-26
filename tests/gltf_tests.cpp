#include "fuya/gltf.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace fuya::studio;
void check(bool ok,const std::string& why){
    if(!ok)throw std::runtime_error(why);
}
double distance(V3 a,V3 b){
    auto v=a-b;return std::hypot(v.x,v.y,v.z);
}
void skin(bool enemy){
    auto blob=heroGlb(enemy);
    std::string error;GltfModel m;
    check(blob.starts_with("glTF"),"GLB signature");
    check(parseGltf(blob,m,error),error);
    check(m.clips.size()==5&&m.joints>=12&&m.parts.size()>=6&&m.triangles>=256,"incomplete character");
    check(m.extent.y>=.999f&&m.extent.y<=1.001f,"incorrect height");
    std::vector<GltfVertex> rest,frame;
    std::vector<Vertex3D> other;
    sampleGltf(m,"",0,rest);
    check(rest.size()==3*m.triangles,"bind geometry");
    bool metal=false,glowing=false;
    float minY=1,maxY=-1;
    for(auto& p:rest){
        metal|=p.metallic>.5f;
        glowing|=p.emission>.3f;
        minY=std::min(minY,p.pos.y);maxY=std::max(maxY,p.pos.y);
        check(std::abs(distance(p.normal,{})-1.)<.001,"normal length");
    }
    check(metal&&glowing&&std::abs(minY+.5f)<.001f&&std::abs(maxY-.5f)<.001f,"material and geometry scale");
    for(auto& clip:m.clips){
        check(clip.duration>0&&!clip.name.empty(),"animation metadata");
        sampleGltf(m,clip.name,clip.duration*.4f,frame);
        sampleGltf(m,clip.name,clip.duration*1.4f,other);
        check(frame.size()==rest.size()&&other.size()==rest.size(),"animated triangles");
        double maxOffset=0;
        for(size_t i=0;i<rest.size();++i){
            maxOffset=std::max(maxOffset,distance(rest[i].pos,frame[i].pos));
            check(distance(other[i].pos,frame[i].pos)<.0001,"clip loop");
        }
        check(maxOffset>.01,"clip must deform at least one vertex");
        sampleGltf(m,clip.name,clip.duration,frame,false);
        sampleGltf(m,clip.name,clip.duration*2.3f,other,false);
        for(size_t i=0;i<rest.size();++i)check(other[i].pos==frame[i].pos,"one-shot clamp");
    }
    // Clip labels from different DCC exporters should drive the same poses.
    for(auto& c:m.clips){
        if(c.name=="idle")c.name="Idle";
        else if(c.name=="run")c.name="Armature|Walk.001";
    }
    for(auto state:{"run","idle","missing"}){
        sampleGltf(m,state,.17f,frame);
        sampleGltf(m,std::string_view(state)=="run"?"Armature|Walk.001":"Idle",.17f,other);
        for(size_t i=0;i<frame.size();++i)check(frame[i].pos==other[i].pos,"clip alias");
    }
    std::cout<<(enemy?"Guardian":"Scout")<<" bytes "<<blob.size()<<"  faces "<<m.triangles
             <<"  joints "<<m.joints<<"  clips "<<m.clips.size()<<"\n";
    check(!parseGltf(std::string_view(blob).substr(0,blob.size()/2),m,error)&&!m.pose&&!error.empty(),"truncation");
}
void basic(){
    check(gltfName("a.GLB")&&gltfName("a.gltf")&&!gltfName("asset.obj"),"file type");
    auto json=[](const std::string& uri){
        return std::string(R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"buffers":[{"byteLength":36,"uri":")")+uri+
            R"("}],"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]})";
    };
    GltfModel m;std::string error;
    check(parseGltf(json("data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"),m,error),error);
    check(m.triangles==1&&m.joints==0&&m.clips.empty(),"plain triangle");
    std::vector<Vertex3D> vertices;
    sampleGltf(m,"",0,vertices);
    check(vertices.size()==3&&vertices[0].normal.z<-.99f,"face normal generation");
    for(auto uri:{"external.bin","../external.bin","data:application/octet-stream;base64,AAAA"})
        check(!parseGltf(json(uri),m,error)&&!m.pose&&!error.empty(),"bad buffer");
}
}
int main(){
    try{basic();skin(false);skin(true);return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
