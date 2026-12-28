#include "fuya/gltf.hpp"
#include <DirectXMath.h>
#include <array>
#include <bit>
#include <format>
#include <map>
#include <numbers>

namespace fuya::studio {
namespace {
// The stock characters are ordinary skinned GLBs. No runtime geometry
// code depends on their bone names or on the construction helpers below.
using namespace DirectX;
constexpr float tau=2*std::numbers::pi_v<float>;
enum Part { Hip,Body,Head,ArmR,HandR,ArmL,HandL,LegR,FootR,LegL,FootL,Cape,Hem,Blade,Crest,AnkleR,AnkleL,WristR,WristL,Total };
enum Finish { Ink,Cloth,Steel,Gold,Ivory,Sash,Light,Shade,Flash,
    SkinTone,Lips,Sclera,Iris,Hair,Obsidian,Glint,Patina,Lining,FinishCount };
struct Paint {unsigned color;float metal,rough,emission;};
struct Slice {float y,rx,rz,dx{},dz{};};
struct Bone {const char* name;int parent;V3 pivot;};
struct MeshPoint {V3 p,n;unsigned char joint[4]{};float weight[4]{1,0,0,0};V3 shade{1,1,1};float u{},v{};};
struct Actor {
    bool guard{},mentor{},regalia{};
    std::array<Bone,Total> bones;
    std::array<Paint,FinishCount> palette;
    std::array<std::vector<MeshPoint>,FinishCount> faces;
    explicit Actor(bool enemy):guard(enemy){
        palette={{
            {0x1b2039,.12f,.56f,0},{0x244e85,.18f,.6f,0},{0x7d98b7,.77f,.32f,0},
            {0xffc253,.72f,.25f,0},{0xe8f4ff,.32f,.32f,0},{0xf43b26,.08f,.65f,0},
            {0x4af9ff,.34f,.26f,.56f},{0x8a1228,.06f,.72f,0},{0xffed9a,.35f,.32f,.26f}
        }};
        if(enemy)palette={{
            {0x151025,.10f,.7f,0},{0x362940,.09f,.78f,0},{0x594764,.24f,.43f,0},
            {0xb47249,.62f,.4f,0},{0x95718b,.07f,.62f,0},{0xe95222,.16f,.4f,.16f},
            {0xff721f,.13f,.26f,.74f},{0x591b32,.16f,.4f,0},{0xffcb56,.12f,.35f,.88f}
        }};
        float ax=enemy?.52f:.315f,lx=enemy?.245f:.143f,hand=enemy?.68f:.405f;
        bones={{
            {"Root",-1,{0,.87f,0}},{"Spine",Hip,{0,1,0}},{"Helmet",Body,{0,1.43f,.015f}},
            {"R.upper",Body,{ax,1.31f,0}},{"R.fore",ArmR,{hand,1.04f,.01f}},
            {"L.upper",Body,{-ax,1.31f,0}},{"L.fore",ArmL,{-hand,1.04f,.01f}},
            {"R.thigh",Hip,{lx,.83f,0}},{"R.knee",LegR,{lx,.45f,.02f}},
            {"L.thigh",Hip,{-lx,.83f,0}},{"L.knee",LegL,{-lx,.45f,.02f}},
            {"Mantle",Body,{0,1.36f,-.18f}},{"Train",Cape,{0,.91f,-.31f}},
            {"Weapon",WristR,{hand,.79f,.14f}},{"Crest",Head,{0,1.85f,-.08f}},
            {"R.ankle",FootR,{lx,.152f,0}},{"L.ankle",FootL,{-lx,.152f,0}},
            {"R.hand",HandR,{hand,enemy?.615f:.792f,.14f}},{"L.hand",HandL,{-hand,enemy?.615f:.792f,.14f}}
        }};
        torso();limbs();
        if(!guard){cloak();sword();}
    }
    void tri(int joint,int material,V3 a,V3 b,V3 c){
        auto u=b-a,v=c-a;
        V3 n{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
        auto len=std::hypot(n.x,n.y,n.z);
        if(len<=1e-6f)return;
        n=n*(1/len);
        // Mirror Z and winding into glTF's right-handed space.
        for(auto p:{a,c,b}){
            MeshPoint vtx{{p.x,p.y,-p.z},{n.x,n.y,-n.z}};
            vtx.joint[0]=static_cast<unsigned char>(joint);
            if(joint==Cape){
                float bend=std::clamp((1.08f-p.y)*3.6f,0.f,1.f);
                vtx.joint[1]=Hem;vtx.weight[0]=1-bend;vtx.weight[1]=bend;
            }
            faces[material].push_back(vtx);
        }
    }
    void quad(int j,int m,V3 a,V3 b,V3 c,V3 d){tri(j,m,a,b,c);tri(j,m,a,c,d);}
    void loft(int j,int m,float x,float z,int sides,std::initializer_list<Slice> profile){
        auto pt=[&](Slice s,int i){
            auto phi=tau*(i+.5f)/sides;
            return V3{x+s.dx+s.rx*std::sin(phi),s.y,z+s.dz+s.rz*std::cos(phi)};
        };
        for(int i=0;i<sides;++i){
            auto prev=*profile.begin();
            tri(j,m,{x+prev.dx,prev.y,z+prev.dz},pt(prev,i+1),pt(prev,i));
            for(auto it=profile.begin()+1;it!=profile.end();++it){
                quad(j,m,pt(prev,i),pt(prev,i+1),pt(*it,i+1),pt(*it,i));
                prev=*it;
            }
            tri(j,m,{x+prev.dx,prev.y,z+prev.dz},pt(prev,i),pt(prev,i+1));
        }
    }
    void band(int j,int m,float x,float z,float y,float w,float d,float h,int sides=8){
        loft(j,m,x,z,sides,{{y-h*.5f,w,d},{y+h*.5f,w,d}});
    }
    void shard(int j,int m,V3 p,V3 r,float lean=0,float pitch=0){
        loft(j,m,p.x,p.z,5,{{p.y-r.y,0,0},{p.y,r.x,r.z},{p.y+r.y,0,0,lean,pitch}});
    }
#include "sentinel.inl"
#include "ranger.inl"
    void torso(){
        if(guard){
            loft(Hip,Cloth,0,0,7,{{.63f,.27f,.22f},{.82f,.39f,.31f},{1,.34f,.27f}});
            band(Hip,Gold,0,0,.87f,.38f,.32f,.095f);
            loft(Body,Ink,0,0,7,{{.89f,.31f,.23f},{1.2f,.52f,.4f},{1.46f,.46f,.32f}});
            for(int s:{-1,1}){
                float d=float(s);
                loft(Body,Steel,d*.275f,0,6,{{.96f,.14f,.19f},{1.24f,.27f,.35f},
                    {1.5f,.245f,.29f,d*.07f},{1.57f,.12f,.17f,d*.105f}});
                shard(Body,Sash,{.35f*d,1.57f,-.19f},{.16f,.31f,.16f},d*.08f,-.17f);
                shard(Body,Steel,{.28f*d,1.52f,-.29f},{.17f,.41f,.19f},d*.12f,-.17f);
                shard(Body,Light,{.3f*d,1.19f,.319f},{.028f,.14f,.045f},d*.045f);
            }
            shard(Body,Sash,{0,1.18f,.375f},{.18f,.225f,.09f});
            shard(Body,Flash,{0,1.19f,.445f},{.083f,.144f,.057f});
            shard(Body,Light,{0,1.23f,-.385f},{.17f,.21f,.076f});
            loft(Head,Ink,0,.14f,8,{{1.395f,.18f,.22f},{1.61f,.285f,.27f},{1.82f,.23f,.23f}});
            band(Head,Light,0,.16f,1.63f,.282f,.271f,.072f);
            shard(Head,Flash,{0,1.635f,.426f},{.083f,.101f,.04f});
            loft(Head,Steel,0,.12f,8,{{1.66f,.325f,.327f},{1.85f,.302f,.31f},{1.94f,.18f,.19f}});
            band(Head,Gold,0,.12f,1.69f,.331f,.335f,.036f);
            for(float d:{-1.f,1.f}){
                shard(Head,Gold,{d*.218f,1.57f,.29f},{.078f,.16f,.094f},d*.011f);
                shard(Head,Cloth,{d*.24f,1.83f,.13f},{.099f,.241f,.11f},d*.132f,-.017f);
            }
            return;
        }
        loft(Hip,Cloth,0,0,9,{{.67f,.305f,.205f},{.82f,.265f,.18f},{1,.215f,.138f}});
        band(Hip,Gold,0,0,.69f,.304f,.212f,.035f,9);
        loft(Body,Cloth,0,0,10,{{.88f,.19f,.138f},{1.27f,.321f,.215f},{1.44f,.24f,.184f}});
        band(Hip,Ink,0,0,.925f,.258f,.178f,.1f);
        band(Hip,Gold,0,.169f,.938f,.086f,.045f,.087f,6);
        loft(Body,Ivory,0,.044f,8,{{1.021f,.163f,.152f},{1.22f,.327f,.227f},{1.409f,.285f,.17f}});
        shard(Body,Gold,{0,1.224f,.253f},{.099f,.16f,.047f});
        shard(Body,Light,{0,1.244f,.287f},{.055f,.091f,.032f});
        loft(Body,Sash,0,0,10,{{1.318f,.258f,.237f},{1.425f,.344f,.25f},{1.512f,.228f,.221f}});
        // Dark visor under a flared kettle helm with a raised centre ridge.
        loft(Head,Ink,0,.04f,12,{{1.425f,.162f,.181f},{1.56f,.26f,.268f},{1.755f,.263f,.251f}});
        for(float d:{-1.f,1.f}){
            shard(Head,Light,{d*.096f,1.603f,.292f},{.027f,.055f,.025f});
            loft(Head,Steel,d*.221f,.04f,6,{{1.421f,.071f,.121f},{1.695f,.103f,.218f}});
            shard(Head,Gold,{d*.292f,1.669f,.014f},{.043f,.162f,.076f},d*.083f,-.121f);
        }
        loft(Head,Ivory,0,0,12,{{1.65f,.322f,.347f},{1.768f,.297f,.315f},{1.895f,.202f,.214f},{1.943f,.088f,.082f}});
        band(Head,Gold,0,.006f,1.668f,.334f,.356f,.045f,12);
        loft(Head,Gold,0,0,8,{{1.58f,.01f,.01f,0,.348f},{1.694f,.056f,.04f,0,.326f},
            {1.83f,.041f,.038f,0,.274f},{1.973f,.048f,.056f}});
        shard(Head,Light,{0,1.711f,.361f},{.035f,.059f,.024f});
        loft(Crest,Sash,0,0,7,{{1.86f,.038f,.034f,0,-.401f},{2.029f,.087f,.21f,0,-.19f},
            {2.126f,.068f,.123f,0,-.171f},{2.159f,.031f,.061f,0,-.177f}});
        band(Head,Gold,0,0,1.962f,.083f,.091f,.047f);
    }
    void limbs(){
        for(float d:{-1.f,1.f}){
            int arm=d>0?ArmR:ArmL,hand=arm+1,thigh=d>0?LegR:LegL,foot=thigh+1;
            int ankle=d>0?AnkleR:AnkleL,wrist=d>0?WristR:WristL;
            float x=bones[arm].pivot.x,h=bones[hand].pivot.x,l=bones[thigh].pivot.x;
            if(guard){
                loft(arm,Steel,x,0,7,{{.94f,.151f,.168f,d*.136f},{1.34f,.251f,.274f}});
                loft(arm,Cloth,x,0,7,{{1.152f,.261f,.33f},{1.45f,.327f,.342f},{1.624f,.174f,.163f}});
                shard(arm,Ivory,{x+d*.135f,1.483f,0},{.154f,.323f,.211f},.143f*d,-.085f);
                band(hand,Light,h,0,1.032f,.177f,.212f,.113f);
                loft(hand,Steel,h,.11f,7,{{.49f,.182f,.215f},{.69f,.26f,.315f},{.951f,.224f,.228f}});
                band(hand,Gold,h,.11f,.91f,.263f,.255f,.103f);
                band(hand,Light,h,.111f,.66f,.255f,.301f,.048f,7);
                for(int k=-1;k<=1;++k)shard(wrist,Cloth,{h+k*.126f,.596f,.349f},{.083f,.143f,.082f});
                band(thigh,Cloth,l,0,.635f,.195f,.192f,.45f,6);
                band(foot,Sash,l,0,.427f,.199f,.202f,.065f);
                loft(ankle,Steel,l,.051f,7,{{0,.237f,.312f},{.139f,.25f,.321f},{.212f,.222f,.269f}});
                loft(foot,Steel,l,.025f,7,{{.127f,.222f,.243f},{.37f,.215f,.23f}});
                band(foot,Gold,l,.059f,.34f,.225f,.251f,.054f);
                continue;
            }
            band(thigh,Ink,l,0,.663f,.119f,.134f,.404f);
            band(foot,Steel,l,.018f,.325f,.137f,.157f,.326f);
            band(foot,Gold,l,.025f,.421f,.143f,.169f,.053f);
            loft(ankle,Ink,l,.044f,8,{{0,.135f,.21f},{.096f,.145f,.227f},{.216f,.108f,.124f}});
            band(ankle,Steel,l,.155f,.101f,.126f,.125f,.086f);
            loft(arm,Ink,x,0,8,{{.963f,.084f,.089f,.084f*d},{1.357f,.133f,.143f}});
            loft(arm,Gold,x,0,8,{{1.195f,.181f,.227f},{1.292f,.18f,.227f}});
            loft(arm,Ivory,x,0,8,{{1.248f,.186f,.23f},{1.387f,.172f,.196f},{1.438f,.071f,.115f}});
            loft(hand,Steel,h,0,8,{{.812f,.089f,.089f,0,.134f},{1.052f,.125f,.126f}});
            band(hand,Gold,h,.098f,.887f,.107f,.114f,.047f);
            band(wrist,Ink,h,.142f,.789f,.106f,.116f,.136f);
            if(d<0){
                // Forearm buckler.
                loft(hand,Gold,h-.072f,.12f,8,{{.66f,.036f,.033f},{.843f,.057f,.211f},{1.086f,.048f,.174f}});
                shard(hand,Light,{h-.129f,.91f,.121f},{.026f,.101f,.076f});
            }
        }
    }
    void eclipse(){
        // The eclipse regalia fits the guard rig. The rear half of the
        // silhouette stays on the spine so the striking arms remain free.
        palette={{
            {0x100e22,.19f,.46f,0},{0x301738,.37f,.48f,0},{0x353051,.61f,.32f,0},
            {0xffb848,.76f,.27f,.065f},{0xf5d8a7,.51f,.32f,0},{0xec341a,.24f,.42f,.25f},
            {0xff4809,.27f,.26f,.92f},{0x8c1237,.14f,.6f,0},{0xffdf6d,.26f,.27f,.97f}
        }};
        // A broken solar corona and an inset eclipse on the breastplate.
        auto arc=[&](int mat,float y,float z,float inner,float outer,float from,float to,int steps){
            auto vertex=[&](float t,float r){return V3{r*std::sin(t),y+r*std::cos(t),z};};
            for(int i=0;i<steps;++i){
                float a=from+(to-from)*i/steps,b=from+(to-from)*(i+1)/steps;
                quad(Body,mat,vertex(a,outer),vertex(a,inner),vertex(b,inner),vertex(b,outer));
            }
        };
        for(int i=-3;i<=3;++i){
            float a=i*tau/16;
            arc(Gold,1.581f,-.475f,.602f,.681f,a-.176f,a+.176f,6);
            arc(Flash,1.581f,-.47f,.62f,.645f,a-.174f,a+.174f,6);
        }
        loft(Body,Ink,0,.376f,8,{{.94f,.085f,.054f},{1.186f,.244f,.118f},{1.425f,.187f,.042f}});
        arc(Gold,1.204f,.496f,.159f,.187f,0,tau,24);
        arc(Light,1.204f,.498f,.12f,.155f,0,tau,24);
        shard(Body,Flash,{0,1.204f,.502f},{.042f,.109f,.025f});
        band(Head,Gold,0,.119f,1.806f,.324f,.334f,.058f,10);
        shard(Head,Gold,{0,1.893f,.385f},{.119f,.225f,.066f});
        shard(Head,Light,{0,1.879f,.449f},{.058f,.121f,.037f});
        for(float d:{-1.f,1.f}){
            // Swept horns with a hot seam at the horn socket.
            loft(Head,Gold,.239f*d,.147f,7,{{1.732f,.103f,.138f},
                {1.88f,.139f,.12f,.103f*d},{1.962f,.104f,.093f,.179f*d}});
            loft(Head,Ivory,.411f*d,.147f,7,{{1.936f,.098f,.084f},
                {2.047f,.076f,.069f,.051f*d},{2.168f,0,0,-.004f*d,-.084f}});
            band(Head,Light,.411f*d,.147f,1.946f,.107f,.095f,.039f);
            shard(Head,Gold,{.155f*d,1.864f,.334f},{.072f,.155f,.051f},.028f*d);
            shard(Head,Flash,{.141f*d,1.651f,.386f},{.087f,.026f,.032f},.078f*d);

            int arm=d>0?ArmR:ArmL,hand=arm+1;
            float x=bones[arm].pivot.x,h=bones[hand].pivot.x;
            band(arm,Gold,x,0,1.376f,.335f,.367f,.085f);
            loft(arm,Steel,x,0,8,{{1.389f,.35f,.367f},{1.546f,.291f,.321f,.075f*d},
                {1.647f,.201f,.238f,.085f*d}});
            shard(arm,Gold,{x+.18f*d,1.58f,.045f},{.157f,.272f,.212f},.224f*d,-.072f);
            shard(arm,Light,{x+.12f*d,1.509f,.28f},{.094f,.119f,.063f},.115f*d);
            shard(arm,Gold,{x,1.352f,.342f},{.138f,.185f,.048f});
            shard(arm,Flash,{x,1.356f,.392f},{.057f,.095f,.028f});

            // Ember fissures trace from each wrist into three gilded knuckles.
            for(int k=-1;k<=1;++k){
                float u=h+k*.13f;
                shard(hand,Gold,{u,.621f,.381f},{.077f,.147f,.092f});
                shard(hand,Light,{u,.645f,.462f},{.029f,.09f,.017f});
            }
            shard(hand,Gold,{h+d*.21f,.737f,.094f},{.123f,.187f,.189f},d*.057f,-.042f);
            shard(hand,Light,{h+d*.309f,.751f,.117f},{.042f,.137f,.08f},d*.045f);
            quad(Body,Light,{d*.134f,1.265f,.468f},{d*.175f,1.184f,.446f},
                 {d*.34f,1.324f,.327f},{d*.33f,1.373f,.306f});

            // Three blackened pinions define a compact, folded wing.
            for(int i=0;i<3;++i){
                float x0=d*(.51f+.13f*i),y0=1.398f-.116f*i;
                shard(Body,Shade,{x0,y0,-.438f},{.198f,.596f,.141f},d*.332f,-.096f);
                shard(Body,Gold,{x0+.087f*d,y0,-.36f},{.111f,.511f,.064f},d*.237f,-.098f);
                shard(Body,Light,{x0+.095f*d,y0,-.296f},{.052f,.453f,.046f},d*.216f,-.104f);
            }
        }
        // A pleated scarlet train shares the original two bending cloak joints.
        auto train=[](float u,float t){
            return V3{u*(.442f+.19f*t),1.388f-t*(1.167f-.193f*std::abs(u)),
                -.438f-.173f*t+.04f*std::cos(u*3*tau)+.109f*u*u};
        };
        for(int i=0;i<12;++i)for(int j=0;j<5;++j){
            float u=i/6.f-1,v=(i+1)/6.f-1,a=j*.2f,b=(j+1)*.2f;
            int finish=i==0||i==11||j==4?Gold:i==5||i==6?Sash:Shade;
            quad(Cape,finish,train(u,a),train(v,a),train(v,b),train(u,b));
        }
    }
    void sword(){
        float x=bones[Blade].pivot.x;
        band(Blade,Ink,x,.14f,.791f,.038f,.041f,.411f);
        shard(Blade,Gold,{x,.591f,.14f},{.066f,.074f,.076f});
        loft(Blade,Gold,x,.14f,8,{{.934f,.135f,.034f},{.957f,.206f,.054f},{1.012f,.214f,.039f}});
        shard(Blade,Light,{x,.976f,.14f},{.056f,.098f,.077f});
        loft(Blade,Ivory,x,.14f,4,{{.996f,.084f,.04f},{1.119f,.109f,.053f},{1.776f,.073f,.041f},{1.974f,0,0}});
        loft(Blade,Light,x,.14f,4,{{1.012f,.01f,.049f},{1.113f,.037f,.068f},{1.729f,.018f,.059f},{1.827f,0,0}});
    }
    void cloak(){
        // Two-sided scalloped mantle. Vertices blend between two joints.
        auto pt=[](float x,float t,float offset=0.f){
            float width=.296f+.095f*t;
            float valley=.102f*std::abs(x)+.025f*std::cos(3*tau*x);
            return V3{x*width,1.423f+(.46f-1.423f+valley)*t,
                -.243f-.193f*t-.022f*std::cos(x*tau*2)+.105f*x*x-offset};
        };
        auto patch=[&](int mat,V3 a,V3 b,V3 c,V3 d){
            // Back-facing outward normals; duplicated coplanar reverse faces
            // create alternating highlights in depth-equal shadow passes.
            if((b.x-a.x)*(c.y-a.y)<(b.y-a.y)*(c.x-a.x))quad(Cape,mat,a,b,c,d);
            else quad(Cape,mat,d,c,b,a);
        };
        for(int i=0;i<14;++i){
            float x=-1+i/7.f,y=x+1/7.f;
            for(int j=0;j<6;++j){
                float u=j/6.f,v=(j+1)/6.f;
                patch((i%7==0||i%7==6)?Shade:Sash,pt(x,u),pt(y,u),pt(y,v),pt(x,v));
            }
            patch(Gold,pt(x,.909f,.007f),pt(y,.909f,.007f),pt(y,.955f,.007f),pt(x,.955f,.007f));
        }
        for(float side:{-1.f,1.f}){
            patch(Flash,pt(0,.153f,.019f),pt(.42f*side,.353f,.077f),pt(.281f*side,.355f,.078f),pt(0,.25f,.019f));
            patch(Gold,pt(.42f*side,.353f,.077f),pt(0,.656f,.021f),pt(0,.531f,.021f),pt(.281f*side,.355f,.078f));
        }
        shard(Cape,Light,{0,1.081f,-.367f},{.048f,.103f,.028f});
    }
};

using std::format;
std::string array(const std::vector<std::string>& parts){
    std::string out="[";
    for(auto& p:parts){if(out.size()>1)out+=',';out+=p;}
    return out+']';
}

struct Writer {
    std::string binary;
    std::vector<std::string> views,accessors,nodes,materials,meshes,clips;
    int blob(const void* p,size_t size){
        auto n=views.size();
        views.push_back(format(R"({{"buffer":0,"byteOffset":{},"byteLength":{}}})",binary.size(),size));
        binary.append(static_cast<const char*>(p),size);
        while(binary.size()%4)binary+='\0';
        return int(n);
    }
    template<class T>
    int attr(const std::vector<T>& v,const char* type,const std::string& extra={},int formatId=5126){
        auto n=accessors.size();
        auto view=blob(v.data(),v.size()*sizeof(T));
        accessors.push_back(format(R"({{"bufferView":{},"componentType":{},"count":{},"type":"{}"{}}})",
            view,formatId,v.size(),type,extra));
        return int(n);
    }
    static std::string bounds(const std::vector<V3>& p){
        auto a=p.front(),b=a;
        for(auto v:p){
            a={std::min(a.x,v.x),std::min(a.y,v.y),std::min(a.z,v.z)};
            b={std::max(b.x,v.x),std::max(b.y,v.y),std::max(b.z,v.z)};
        }
        return format(R"(,"min":[{},{},{}],"max":[{},{},{}])",a.x,a.y,a.z,b.x,b.y,b.z);
    }
    // Preserve colour seams, normal splits and weight transitions exactly.
    // Colour and UV are standard glTF attributes; a viewer without Fuya's
    // optional profiles can still display the original PBR artwork.
    void detailedPrimitive(int material,const std::vector<MeshPoint>& faces){
        constexpr const char* label[FinishCount]={"Fuya.Wool","Fuya.Wool","Fuya.Alloy","Fuya.Alloy","Fuya.Alloy",
            "Fuya.Wool","Beryl","Leather","Fuya.Alloy","Fuya.Skin","Fuya.Skin","Fuya.Iris","Fuya.Iris","Fuya.Hair",
            "Carbon","Wet","Fuya.Alloy","Fuya.Wool"};
        auto& mat=materials.back();
        mat.insert(1,format(R"("name":"{}",)",label[material]));
        using Bits=std::array<std::uint32_t,sizeof(MeshPoint)/sizeof(std::uint32_t)>;
        std::map<Bits,unsigned> unique;
        std::vector<unsigned> index;
        std::vector<V3> p,n,dye;
        std::vector<std::array<unsigned char,4>> joints;
        std::vector<XMFLOAT4> weights;
        std::vector<XMFLOAT2> uv;
        index.reserve(faces.size());
        for(auto& v:faces){
            auto [found,inserted]=unique.emplace(std::bit_cast<Bits>(v),unsigned(p.size()));
            index.push_back(found->second);
            if(!inserted)continue;
            p.push_back(v.p);n.push_back(v.n);
            dye.push_back({std::clamp(v.shade.x,0.f,1.f),std::clamp(v.shade.y,0.f,1.f),std::clamp(v.shade.z,0.f,1.f)});
            joints.push_back({v.joint[0],v.joint[1],0,0});
            weights.emplace_back(v.weight);uv.emplace_back(v.u,v.v);
        }
        auto xyz=attr(p,"VEC3",bounds(p)),normal=attr(n,"VEC3"),color=attr(dye,"VEC3");
        auto bind=attr(joints,"VEC4","",5121),influence=attr(weights,"VEC4");
        auto tex=attr(uv,"VEC2"),order=attr(index,"SCALAR","",5125);
        meshes.push_back(format(R"({{"attributes":{{"POSITION":{},"NORMAL":{},"COLOR_0":{},"JOINTS_0":{},"WEIGHTS_0":{},"TEXCOORD_0":{}}},"indices":{},"material":{}}})",
            xyz,normal,color,bind,influence,tex,order,materials.size()-1));
    }
    void mesh(const Actor& actor){
        for(unsigned i=0;i<actor.faces.size();++i){
            auto& faces=actor.faces[i];
            if(faces.empty())continue;
            auto material=actor.palette[i];
            auto c=[&](int n){
                float x=((material.color>>n)&255)/255.f;
                return x<=.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f);
            };
            float e=material.emission;
            materials.push_back(format(R"({{"doubleSided":true,"pbrMetallicRoughness":{{"baseColorFactor":[{},{},{},1],"metallicFactor":{},"roughnessFactor":{}}},"emissiveFactor":[{},{},{}]}})",
                c(16),c(8),c(0),material.metal,material.rough,c(16)*e,c(8)*e,c(0)*e));
            if(actor.regalia){detailedPrimitive(int(i),faces);continue;}
            std::vector<V3> p,n;
            std::vector<std::array<unsigned char,4>> b;
            std::vector<XMFLOAT4> w;
            for(auto& v:faces){
                p.push_back(v.p);n.push_back(v.n);
                b.push_back({v.joint[0],v.joint[1],0,0});
                w.emplace_back(v.weight);
            }
            auto xyz=attr(p,"VEC3",bounds(p)),dir=attr(n,"VEC3");
            auto indices=attr(b,"VEC4","",5121),weights=attr(w,"VEC4");
            meshes.push_back(format(R"({{"attributes":{{"POSITION":{},"NORMAL":{},"JOINTS_0":{},"WEIGHTS_0":{}}},"material":{}}})",
                xyz,dir,indices,weights,materials.size()-1));
        }
    }
    std::string skeleton(const Actor& actor){
        std::vector<std::string> joints;
        std::vector<XMFLOAT4X4> inv;
        for(int j=0;j<Total;++j){
            auto bone=actor.bones[j];
            auto p=bone.pivot;
            XMFLOAT4X4 m;XMStoreFloat4x4(&m,XMMatrixTranslation(-p.x,-p.y,p.z));
            inv.push_back(m);
            auto t=bone.parent<0?p:p-actor.bones[bone.parent].pivot;
            std::vector<std::string> kids;
            for(int k=0;k<Total;++k)if(actor.bones[k].parent==j){
                if(actor.mentor&&(k==ArmR||k==ArmL))continue;
                kids.push_back(std::to_string(k));
            }
            if(actor.mentor&&j==Body)kids.push_back(std::to_string(int(Total)+1));
            std::string children=kids.empty()?"":R"(,"children":)"+array(kids);
            nodes.push_back(format(R"({{"name":"{}","translation":[{},{},{}]{}}})",bone.name,t.x,t.y,-t.z,children));
            joints.push_back(std::to_string(j));
        }
        nodes.push_back(R"({"mesh":0,"skin":0,"name":"BodyMesh"})");
        // An extra chest control between spine and upper arms exercises
        // transfers across different hierarchies as well as different sizes.
        if(actor.mentor)nodes.push_back(format(R"({{"name":"ChestControl","children":[{},{}]}})",int(ArmR),int(ArmL)));
        return format(R"({{"inverseBindMatrices":{},"skeleton":0,"joints":{}}})",attr(inv,"MAT4"),array(joints));
    }
    void motion(const Actor& actor,int index){
        constexpr const char* names[]{"idle","run","attack","hit","death","sprint","jump","dash","walk","bank_left","bank_right"};
        float duration=std::array{2.4f,.66f,.6f,.35f,.9f,.63f,.44f,.395f,1.04f,.66f,.66f}[index];
        constexpr int steps=20;
        std::vector<float> time;
        std::vector<V3> hips;
        std::array<std::vector<XMFLOAT4>,Total> rotations;
        for(int frame=0;frame<=steps;++frame){
            float t=float(frame)/steps,phase=t*tau;
            bool guard=actor.guard;
            float breath=std::sin(phase);
            auto shift=actor.bones[Hip].pivot;
            std::array<V3,Total> r{};
            r[ArmR]={-7,0,9};r[ArmL]={-11,0,-9};
            r[HandR]={-15,0,0};r[HandL]={-12,0,0};
            r[Blade]={57,6,-17};
            if(index==0){
                shift.y+=.009f*breath;
                r[Body]={2+2*breath,5*breath,0};r[Head]={-2,6*std::sin(phase*2),2*breath};
                r[Cape]={6+3*breath,0,0};r[Hem]={3+5*std::sin(phase-.5f),0,1.6f*breath};
                r[Crest]={-6*breath,0,0};
            }
            if(index==1||index==9||index==10){
                shift.y+=.068f*std::abs(breath);
                r[Body]={11,12*breath,4*breath};r[Head]={-7,-7*breath,0};
                for(int side:{-1,1}){
                    float v=breath*side;
                    auto leg=side>0?LegR:LegL,arm=side>0?ArmR:ArmL;
                    r[leg]={-15+42*v,0,0};
                    r[leg+1]={13+48*std::max(0.f,-std::cos(phase)*side),0,0};
                    r[arm]={-2-(guard?37.f:31.f)*v,0,9.f*side};
                    r[arm+1]={-34+14*v,0,0};
                }
                r[Blade]={68+11*breath,0,-29};
                r[Cape]={31+8*std::sin(phase*2),0,0};
                r[Hem]={14+10*std::sin(phase*2-.82f),0,0};
                r[Crest]={-12*std::cos(phase*2),0,0};
            }
            if(index==8){
                // Short, planted strides with one arm stabilizing the blade.
                shift.y+=.026f*std::abs(breath);
                shift.x+=.021f*std::cos(phase);
                r[Body]={4,6*breath,1.5f*breath};r[Head]={-3,-4*breath,0};
                for(int side:{-1,1}){
                    auto leg=side>0?LegR:LegL,arm=side>0?ArmR:ArmL;
                    r[leg]={-7+24*breath*side,0,0};
                    r[leg+1]={8+26*std::max(0.f,-std::cos(phase)*side),0,0};
                    r[arm]={-5-17*breath*side,0,8.f*side};
                    r[arm+1]={-18+6*breath*side,0,0};
                }
                r[Blade]={60+6*breath,0,-20};
                r[Cape]={15+3*std::sin(phase*2),0,0};
                r[Hem]={9+4*std::sin(phase*2-.7f),0,0};
            }
            if(index==9||index==10){
                // Bank into a curved path. The outside leg lengthens its step,
                // the inside knee bends further, the head anticipates the turn.
                float lean=index==9?-1.f:1.f;
                shift.x+=.056f*lean;
                r[Body].z-=13*lean;r[Body].y+=10*lean;
                r[Head].y+=15*lean;r[Head].z+=5*lean;
                for(int side:{-1,1}){
                    auto leg=side>0?LegR:LegL,arm=side>0?ArmR:ArmL;
                    r[leg].x-=9*lean*breath;r[leg].z-=5*lean;
                    r[arm].z-=10*lean;
                    if(side*lean>0)r[leg+1].x+=7;
                }
                r[Cape].z+=21*lean;r[Hem].z+=9*lean;
            }
            if(index==2){
                // Wind-up, sweeping strike and recovery. The attack event
                // occurs at 40% of the clip, when the blade crosses +Z.
                auto window=[&](float a,float b){return std::clamp((t-a)/(b-a),0.f,1.f);};
                float wind=window(0,.21f)-window(.21f,.4f);
                float slash=window(.21f,.38f)-window(.54f,.98f);
                float sweep=window(.36f,.6f)-window(.6f,1);
                shift.y-=.058f*slash;shift.z+=.12f*slash;
                r[Body]={-13*wind+17*slash,43*wind-52*sweep-10*slash,7*wind-8*slash};
                r[Head]={-r[Body].x*.66f,-r[Body].y*.72f,0};
                r[ArmR]={-7-105*slash-63*wind,-24*sweep,9+44*wind+9*slash};
                r[HandR]={-15-54*wind+9*slash,0,0};
                r[ArmL]={-11+47*slash,0,-9-33*slash};
                r[Blade]={57+92*wind+127*slash,20*wind-31*sweep,-17-21*wind+8*slash};
                r[Cape]={8+13*slash,29*sweep-22*wind,0};
                r[LegL]={-11*slash,0,0};r[FootL]={20*slash,0,0};
            }
            if(index==3){
                float recoil=std::sin(std::sqrt(t)*std::numbers::pi_v<float>);
                shift.z-=.11f*recoil;r[Body]={-21*recoil,14*recoil,8*recoil};
                r[Head]={-12*recoil,0,0};r[ArmL].z-=41*recoil;r[ArmR].z+=41*recoil;
            }
            if(index==4){
                float fall=std::min(1.f,t*1.28f);fall=fall*fall*(3-2*fall);
                shift.y-=fall*(guard?.54f:.632f);shift.z-=.28f*fall;
                r[Hip]={-87*fall,9*fall,4*fall};r[Head]={-6*fall,0,0};
                r[ArmR].z+=51*fall;r[ArmL].z-=43*fall;r[Blade].z-=45*fall;
            }
            if(index==5){
                // Deep forward lean and wider leg separation on a sprint.
                shift.y+=.086f*std::abs(breath)-.04f;
                r[Body]={23,15*breath,6*breath};r[Head]={-13,-9*breath,0};
                for(int side:{-1,1}){
                    float v=side*breath;
                    int leg=side>0?LegR:LegL,arm=side>0?ArmR:ArmL;
                    r[leg]={-21+59*v,0,0};
                    r[leg+1]={21+60*std::max(0.f,-std::cos(phase)*side),0,0};
                    r[arm]={-8-46*v,0,14.f*side};
                    r[arm+1]={-51+14*v,0,0};
                }
                r[Cape]={52+6*std::sin(phase*2),0,0};
                r[Hem]={21+7*std::sin(phase*2-.84f),0,0};
                r[Blade]={56+12*breath,0,-38};r[Crest]={-18*breath,0,0};
            }
            if(index==6){
                // Flight stays in-place. The rigid body supplies the ballistic arc.
                float tuck=std::sin(t*std::numbers::pi_v<float>);
                r[LegR]={-42-25*tuck,0,4};r[FootR]={57+11*tuck,0,0};
                r[LegL]={10-20*tuck,0,-4};r[FootL]={35+25*tuck,0,0};
                r[Body]={13-12*tuck,18,0};r[Head]={-7,-11,0};
                r[ArmL]={-58-21*tuck,0,-40};r[ArmR]={20,12,32+26*tuck};
                r[Cape]={43-16*breath,0,5};r[Hem]={13-14*breath,0,0};
            }
            if(index==7){
                float lean=std::sin(t*std::numbers::pi_v<float>);
                shift.y-=.18f+.09f*lean;
                r[Body]={39+14*lean,-21,11};r[Head]={-30,20,-12};
                r[LegR]={19,0,3};r[FootR]={27,0,0};r[LegL]={-76,0,-7};r[FootL]={83,0,0};
                r[ArmR]={34,11,37};r[ArmL]={-90,0,-22};
                r[Cape]={37+12*lean,0,-6};r[Hem]={11,0,0};r[Blade]={43,-12,-42};
            }
            if(actor.mentor&&index==0){
                // Scan the horizon with a relaxed, raised left forearm.
                r[Body]={3+2*breath,-5+9*breath,2};
                r[Head]={-3+3*std::cos(phase),-11+14*breath,-3};
                r[ArmL]={-17+5*breath,-9,-18};
                r[HandL]={-50+9*breath,19,-18};
                r[WristL]={0,7,9*breath};
                r[ArmR]={-8,0,13};r[HandR]={-18+3*breath,0,5};
                shift.x+=.027f*breath;
            }
            time.push_back(t*duration);
            hips.push_back({shift.x,shift.y,-shift.z});
            for(int j=0;j<Total;++j){
                auto v=r[j]*(tau/360.f);
                auto q=XMQuaternionRotationRollPitchYaw(-v.x,-v.y,v.z);
                XMFLOAT4 o;XMStoreFloat4(&o,q);rotations[j].push_back(o);
            }
        }
        auto axis=attr(time,"SCALAR",format(R"(,"min":[0],"max":[{}])",duration));
        std::vector<std::string> samplers,channels;
        auto channel=[&](int joint,int buffer,const char* path){
            channels.push_back(format(R"({{"sampler":{},"target":{{"node":{},"path":"{}"}}}})",samplers.size(),joint,path));
            samplers.push_back(format(R"({{"input":{},"output":{}}})",axis,buffer));
        };
        channel(Hip,attr(hips,"VEC3"),"translation");
        for(int j=0;j<Total;++j)channel(j,attr(rotations[j],"VEC4"),"rotation");
        clips.push_back(format(R"({{"name":"{}","samplers":{},"channels":{}}})",actor.mentor?(index?"March":"Watch"):names[index],array(samplers),array(channels)));
    }
    std::string build(const Actor& actor,bool locomotion=false){
        mesh(actor);
        auto bones=skeleton(actor);
        for(int i=0;i<(actor.mentor?2:actor.guard?5:locomotion?11:8);++i)motion(actor,i);
        auto json=format(R"({{"asset":{{"version":"2.0","generator":"Fuya Forge"}},"scene":0,"scenes":[{{"nodes":[0,{}]}}],"nodes":{},"skins":[{}],"animations":{},"materials":{},"meshes":[{{"primitives":{}}}],"buffers":[{{"byteLength":{}}}],"bufferViews":{},"accessors":{}}})",
            int(Total),array(nodes),bones,array(clips),array(materials),array(meshes),binary.size(),array(views),array(accessors));
        while(json.size()%4)json+=' ';
        std::string file="glTF";
        auto word=[&](unsigned n){file.append(reinterpret_cast<const char*>(&n),4);};
        word(2);word(unsigned(json.size()+binary.size()+28));
        word(unsigned(json.size()));file+="JSON";file+=json;
        word(unsigned(binary.size()));word(0x004e4942);file+=binary;
        return file;
    }
};
}
std::string sentinelGlb20(){
    Actor hiker(false);hiker.ranger();
    return Writer{}.build(hiker,true);
}
std::string sentinelGlb(){
    Actor hiker(false);hiker.sentinel();
    return Writer{}.build(hiker,true);
}
std::string travellerGlb(){return Writer{}.build(Actor(false),true);}
std::string heroGlb(bool enemy){return Writer{}.build(Actor(enemy));}
std::string mentorGlb(){
    Actor guide(true);guide.mentor=true;
    constexpr const char* names[]{"Hips","Spine","Head","RightArm","RightForeArm","LeftArm","LeftForeArm",
        "RightUpLeg","RightLeg","LeftUpLeg","LeftLeg","Cloak","Tail","Sword","Crown",
        "RightFoot","LeftFoot","RightHand","LeftHand"};
    // Fit the broader guard model to a shorter, heavier build. Bind pivots
    // and mesh positions share this transform. GLB inverse binds are rebuilt.
    for(int i=0;i<Total;++i){
        auto& bone=guide.bones[i];bone.name=names[i];bone.pivot.y*=.85f;
    }
    for(auto& part:guide.faces)for(auto& v:part){
        v.p.y*=.85f;
        v.n.y/=.85f;
        v.n=v.n*(1/std::max(1e-5f,std::hypot(v.n.x,v.n.y,v.n.z)));
    }
    return Writer{}.build(guide);
}
std::string bossGlb(){
    Actor king(true);
    king.eclipse();
    return Writer{}.build(king);
}
} // namespace fuya::studio
