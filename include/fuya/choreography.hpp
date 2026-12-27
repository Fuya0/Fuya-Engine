#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace fuya::studio {
// Sparse per-state animation layers. Times are normalized to the base clip,
// so changing the state speed moves effects and pose keys together.
struct BlendKey {
    float phase{},weight{};
    std::array<float,3> rotation{}; // unwrapped Euler offsets, local mask root, degrees
    bool operator==(const BlendKey&) const=default;
};
struct PoseEvent {
    float phase{};
    int kind{}; // footfall, arc, burst, audio
    std::string sound;
    bool operator==(const PoseEvent&) const=default;
};
struct ChoreoTrack {
    int state{},root{-1}; // glTF scene node; -1 affects the whole skeleton
    std::string layer;
    float duration{1},speed{1};
    int easing{}; // smooth, linear, ease in, ease out
    std::vector<BlendKey> keys;
    std::vector<PoseEvent> events;
    bool operator==(const ChoreoTrack&) const=default;
};
inline const ChoreoTrack* stateTrack(const std::vector<ChoreoTrack>& tracks,int index){
    for(auto& track:tracks)if(track.state==index)return &track;
    return nullptr;
}
inline float easePose(float u,int kind){
    if(kind==1)return u;
    if(kind==2)return u*u;
    if(kind==3)return u*(2-u);
    return u*u*(3-2*u);
}
inline BlendKey poseKey(const ChoreoTrack& tr,float phase){
    if(tr.keys.empty())return {phase,1};
    const BlendKey* a=&tr.keys.front();
    if(phase<=a->phase)return {phase,a->weight,a->rotation};
    for(auto& b:tr.keys){
        if(b.phase>phase){
            float w=easePose((phase-a->phase)/(b.phase-a->phase),tr.easing);
            BlendKey result{phase,a->weight+(b.weight-a->weight)*w};
            for(int i=0;i<3;++i)result.rotation[i]=a->rotation[i]+(b.rotation[i]-a->rotation[i])*w;
            return result;
        }
        a=&b;
    }
    return {phase,a->weight,a->rotation};
}
inline float poseWeight(const ChoreoTrack& tr,float phase){return poseKey(tr,phase).weight;}
// Fire on (from,to], including phase zero only on entry or a wrap.
// A suspended task catches up by at most one emission per authored marker.
template<class Emit>
void dispatchPoseEvents(const ChoreoTrack& tr,float from,float to,bool loop,Emit emit){
    if(to<=from||tr.duration<=0)return;
    for(auto& e:tr.events){
        float time=e.phase*tr.duration;
        if(to<time)continue;
        if(from<time||(loop&&std::floor((from-time)/tr.duration)<std::floor((to-time)/tr.duration)))emit(e);
    }
}
inline bool validTracks(const std::vector<ChoreoTrack>& tracks){
    unsigned mask=0;
    for(auto& t:tracks){
        if(unsigned(t.state)>7||(mask&(1u<<t.state))||t.root < -1||t.root>=2048||unsigned(t.easing)>3||
           !(t.duration>=.001f&&t.duration<=3600&&t.speed>=0&&t.speed<=8)||
           t.layer.size()>1024||t.layer.find('\0')!=std::string::npos||t.keys.size()>32||t.events.size()>32)return false;
        mask|=1u<<t.state;
        float prior=-1;
        for(auto& k:t.keys){
            if(!(k.phase>=0&&k.phase<=1&&k.phase>prior&&k.weight>=0&&k.weight<=1))return false;
            for(float angle:k.rotation)if(!(angle>=-360&&angle<=360))return false;
            prior=k.phase;
        }
        for(auto& e:t.events)if(!(e.phase>=0&&e.phase<1)||unsigned(e.kind)>3||
            e.sound.size()>1024||e.sound.find('\0')!=std::string::npos||(e.kind==3)==e.sound.empty())return false;
    }
    return true;
}
template<class Writer>
void writeTracks(Writer& out,const std::vector<ChoreoTrack>& tracks){
    out.word(unsigned(tracks.size()));
    for(auto& t:tracks){
        out.word(t.state);out.word(t.root+1);out.blob(t.layer);
        // Bit 2 announces XYZ curves. Weight-only tracks keep the compact layout.
        bool pose=std::any_of(t.keys.begin(),t.keys.end(),[](auto& k){return k.rotation!=std::array<float,3>{};});
        out.real(t.duration);out.real(t.speed);out.word(t.easing|(pose?4:0));
        out.word(unsigned(t.keys.size()));
        for(auto& k:t.keys){
            out.real(k.phase);out.real(k.weight);
            if(pose)for(float v:k.rotation)out.real(v);
        }
        out.word(unsigned(t.events.size()));
        for(auto& e:t.events){out.real(e.phase);out.word(e.kind);out.blob(e.sound);}
    }
}
template<class Reader>
void readTracks(Reader& in,std::vector<ChoreoTrack>& tracks){
    tracks.resize(in.count(8));
    for(auto& t:tracks){
        t.state=int(in.count(7));t.root=int(in.count(2048))-1;t.layer=in.blob(1024);
        t.duration=in.real();t.speed=in.real();int flags=int(in.count(7));t.easing=flags&3;
        t.keys.resize(in.count(32));
        for(auto& k:t.keys){
            k.phase=in.real();k.weight=in.real();k.rotation={};
            if(flags&4)for(auto& v:k.rotation)v=in.real();
        }
        t.events.resize(in.count(32));
        for(auto& e:t.events){e.phase=in.real();e.kind=int(in.count(3));e.sound=in.blob(1024);}
    }
}
// Ranger GLB node 1 is the Spine. Keep lower-body locomotion while
// layering a second arm / torso pose. Attack timings stay combat-owned.
template<class ActorObject>
void applyTrailPreset(ActorObject& o){
    o.states[5].name="sprint";o.states[6].name="jump";o.states[7].name="dash";
    o.tracks={
        {1,1,"sprint",.66f,1,0,{{0,.2f},{.25f,.61f,{2,4,-3}},{.5f,.2f},{.75f,.61f,{2,-4,3}},{1,.2f}},
            {{.22f,0,{}},{.72f,0,{}}}},
        {5,1,"run",.63f,1,3,{{0,.16f},{.5f,.32f},{1,.16f}},{{.21f,0,{}},{.71f,0,{}}}},
        {2,1,{},.60f,1,3,{},{{.35f,1,{}}}},
        {7,1,"jump",.395f,1,0,{{0,0},{.5f,.26f,{-7,-9,4}},{1,0}},{{.16f,2,{}}}}
    };
}
} // namespace fuya::studio
