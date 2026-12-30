#include "fuya/gltf.hpp"
#if FUYA_SCAN_TESTS
#include "../studio/detail_maps.hpp"
#endif
#include "fuya/project.hpp"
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
V3 mul(V3 v,const float* m,float w){
    return {v.x*m[0]+v.y*m[4]+v.z*m[8]+w*m[12],
            v.x*m[1]+v.y*m[5]+v.z*m[9]+w*m[13],
            v.x*m[2]+v.y*m[6]+v.z*m[10]+w*m[14]};
}

// Exercise the published GPU layout independently of the DirectXMath CPU path.
void verifyPalette(const GltfModel& m,const GltfBlend& state){
    std::vector<GltfBone> bones;
    std::vector<GltfSkinVertex> bind;
    std::vector<GltfVertex> sample;
    gltfSkin(m,bind);
    sampleGltf(m,state,sample);
    check(gltfPalette(m,state,bones)&&bind.size()==sample.size()&&bind.size()==m.triangles*3,"palette");
    for(size_t i=0;i<bind.size();++i){
        auto& v=bind[i];
        V3 p{},n{};float total=0;
        for(int j=0;j<4;++j){
            float w=v.weights[j];
            if(!w)continue;
            auto& b=bones.at(v.joints[j]);total+=w;
            p=p+mul(v.vertex.pos,b.position,1)*w;
            n=n+mul(v.vertex.normal,b.normal,0)*w;
        }
        n=n*float(1/distance(n,{}));
        check(std::abs(total-1)<.0001f&&distance(p,sample[i].pos)<.0001&&distance(n,sample[i].normal)<.0001,"skin results");
        check(v.vertex.u==sample[i].u&&v.vertex.v==sample[i].v,"skin UV");
    }
}

std::string sceneBlob(std::string json){
    // Triangle, UVs, sample times, translation and quaternion keys, then a 1x1 RGBA PNG.
    const float values[]={0,0,0, 1,0,0, 0,1,0, 0,0, 1,0, 0,1,
                          0,1, 0,0,0, 3,0,0, 0,0,0,1, 0,0,.70710678f,.70710678f};
    const unsigned char png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,16,73,68,65,84,120,1,1,5,0,250,255,0,11,152,75,150,3,37,1,133,7,218,6,92,0,0,0,0,73,69,78,68,174,66,96,130};
    static_assert(sizeof(values)==124&&sizeof(png)==73);
    std::string bin(reinterpret_cast<const char*>(values),sizeof(values));
    bin.append(reinterpret_cast<const char*>(png),sizeof(png));
    while(json.size()%4)json+=' ';
    while(bin.size()%4)bin+='\0';
    std::string out="glTF";
    auto word=[&](unsigned v){out.append(reinterpret_cast<const char*>(&v),4);};
    word(2);word(28+unsigned(json.size()+bin.size()));
    word(unsigned(json.size()));out+="JSON";out+=json;
    word(unsigned(bin.size()));out.append("BIN\0",4);out+=bin;
    return out;
}

void texturesAndMix(){
    std::string json=R"({
        "asset":{"version":"2.0"},"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
        "buffers":[{"byteLength":197}],
        "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},
            {"buffer":0,"byteOffset":60,"byteLength":8},{"buffer":0,"byteOffset":68,"byteLength":24},
            {"buffer":0,"byteOffset":92,"byteLength":32},{"buffer":0,"byteOffset":124,"byteLength":73}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"},
            {"bufferView":2,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},
            {"bufferView":3,"componentType":5126,"count":2,"type":"VEC3"},
            {"bufferView":4,"componentType":5126,"count":2,"type":"VEC4"}],
        "images":[{"bufferView":5,"mimeType":"image/png"},{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAEElEQVR4AQEFAPr/AAuYS5YDJQGFB9oGXAAAAABJRU5ErkJggg=="}],
        "textures":[{"source":0},{"source":1}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},
            "alphaMode":"MASK","alphaCutoff":0.4,"normalTexture":{"index":0,"scale":0.75},
            "occlusionTexture":{"index":1,"strength":0.3},"emissiveTexture":{"index":0}}],
        "animations":[{"name":"slide","samplers":[{"input":2,"output":3}],
            "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},
            {"name":"turn","samplers":[{"input":2,"output":4}],
            "channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}}]}]
    })";
    std::string error;
    GltfModel m;
    check(parseGltf(sceneBlob(json),m,error),error);
    check(m.images.size()==2&&m.images[0]==m.images[1]&&m.images[0].size()==73,"image bufferView / URI");
    auto& p=m.parts.at(0);
    check(p.maps==std::array<int,5>{0,0,1,1,0}&&p.normalScale==.75f&&p.occlusion==.3f&&p.alphaCutoff==.4f,"texture roles");
    GltfBlend blend{"turn",1,false,"slide",1,false,.5f};
    verifyPalette(m,blend);
    std::vector<GltfVertex> a;
    sampleGltf(m,blend,a);
    check(a.size()==3&&a[2].u==1&&a[1].v==1,"UVs follow reversed winding");
    // Lerp(translation, 0) and Slerp(identity, 90 degrees) must preserve edge length.
    check(distance(a[2].pos,{1.7071068f,.2071068f,0})<.0001,"local pose blend");
    blend.blend=0;sampleGltf(m,blend,a);
    check(distance(a[2].pos,{3.5f,-.5f,0})<.0001,"previous endpoint");
    blend.blend=1;sampleGltf(m,blend,a);
    check(distance(a[2].pos,{-.5f,.5f,0})<.0001,"current endpoint");
    auto transformed=json;
    for(size_t pos=0;(pos=transformed.find("\"index\":",pos))!=std::string::npos;){
        pos=transformed.find('}',pos);
        std::string ext=R"(,"extensions":{"KHR_texture_transform":{"offset":[1,2],"scale":[3,4]}})";
        transformed.insert(pos,ext);pos+=ext.size();
    }
    check(parseGltf(sceneBlob(transformed),m,error),error);
    sampleGltf(m,blend,a);
    check(a[2].u==4&&a[1].v==6,"UV transform");
    auto invalid=json;
    invalid.replace(invalid.find("data:image/png;base64,"),22,"file:///");
    check(!parseGltf(sceneBlob(invalid),m,error)&&!m.pose&&m.images.empty(),"external texture must not load");
    invalid=json;invalid.replace(invalid.find("TEXCOORD_0"),10,"TEXCOORD_1");
    check(!parseGltf(sceneBlob(invalid),m,error),"missing texture coordinates");
    std::vector<GltfBone> bones(1);
    check(!gltfPalette(m,blend,bones)&&bones.empty(),"empty model palette");
}
void skin(bool enemy){
    auto blob=heroGlb(enemy);
    std::string error;GltfModel m;
    check(blob.starts_with("glTF"),"GLB signature");
    check(parseGltf(blob,m,error),error);
    check(m.clips.size()==(enemy?5u:8u)&&m.joints>=12&&m.parts.size()>=6&&m.triangles>=256,"incomplete character");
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
    for(float mix:{0.f,.31f,.76f,1.f})
        verifyPalette(m,{"attack",.24f,false,"run",.37f,true,mix});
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
void layered(){
    Object3D ranger;
    applyTrailPreset(ranger);
    check(validTracks(ranger.tracks),"preset validates");
    auto& tr=ranger.tracks.front();
    check(stateTrack(ranger.tracks,1)==&tr&&stateTrack(ranger.tracks,6)==nullptr,"sparse per-state tracks");
    check(poseWeight(tr,0)==.2f&&poseWeight(tr,.25f)==.61f&&
          std::abs(poseWeight(tr,.125f)-.405f)<1e-5f,"normalized smooth keys");
    auto dup=ranger.tracks;dup.push_back(tr);
    check(!validTracks(dup),"duplicate states");
    dup=ranger.tracks;dup[0].keys[1].phase=0;
    check(!validTracks(dup),"time collisions");
    dup=ranger.tracks;dup[0].events[0].phase=1;
    check(!validTracks(dup),"loop boundary");
    dup=ranger.tracks;dup[0].events[0].kind=3;
    check(!validTracks(dup),"missing cue");
    std::vector<int> events;
    auto marker=[&](const PoseEvent& e){events.push_back(e.kind);};
    ChoreoTrack action;action.events={{0,1,{}},{.125f,2,{}},{.75f,3,"crystal.wav"}};
    dispatchPoseEvents(action,-1,.125f,true,marker);
    dispatchPoseEvents(action,.125f,.125f,true,marker);
    dispatchPoseEvents(action,.125f,.99f,true,marker);
    dispatchPoseEvents(action,.99f,1.f,true,marker);
    dispatchPoseEvents(action,1,1.19f,false,marker);
    check(events==std::vector<int>{1,2,3,1},"event crossing, pause, wrap and one-shot");
    GltfModel m;std::string why;
    check(parseGltf(heroGlb(false),m,why),why);
    check(m.nodeNames.size()>10&&m.nodeNames[1]=="Spine"&&m.nodeNames[7]=="R.thigh","node map");
    check(resolvedClip(m,"sprint")->name=="sprint","clip resolver");
    GltfBlend state{"run",.165f,true};
    ranger.motion=Motion3D::Run;ranger.animTime=state.time;
    std::vector<GltfBone> a,b;
    check(gltfPalette(m,state,a),"unmasked");
    bindTracks(state,ranger);check(state.track==&tr&&gltfPalette(m,state,b),"masked");
    // The first palette maps glTF scene nodes before the inverse-bind matrices.
    auto delta=[&](int i){
        float sum=0;
        for(int k=0;k<16;++k)sum+=std::abs(a.at(i).position[k]-b.at(i).position[k]);
        return sum;
    };
    check(delta(7)<1e-6f&&delta(0)<1e-6f&&delta(4)>.0001f,"spine changes forearm, preserves hip and thigh");
    // Non-destructive pose correction must also work without a second clip.
    auto copy=tr;
    tr.layer.clear();tr.keys={{0,0},{.5f,0,{36,-18,7}},{1,0}};
    check(poseKey(tr,.25f).rotation[0]==18,"interpolated local offset");
    check(gltfPalette(m,state,b)&&delta(7)<1e-6f&&delta(4)>.001f,"FK mask rotation reaches forearm only");
    tr.keys[1].rotation[0]=361;
    check(!validTracks(ranger.tracks),"reject excessive pose channels");
    tr=copy;check(gltfPalette(m,state,b),"restore layered pose");
    verifyPalette(m,state);
    GltfBlend fading{"attack",.09f,false,"run",.165f,true,0};
    ranger.lastMotion=ranger.motion;ranger.motion=Motion3D::Attack;
    bindTracks(fading,ranger);
    check(gltfPalette(m,fading,a)&&delta(4)<1e-6f,"outgoing mask persists during fade");
    fading.blend=.47f;
    verifyPalette(m,fading);
    std::cout<<"Layered motion: mask / curves / events / fade / CPU and GPU palette OK\n";
}
void footholds(){
    GltfModel m;std::string why;
    check(parseGltf(heroGlb(false),m,why),why);
    Object3D hero;hero.mesh="ranger.glb";hero.size={.8f,1.9f,.8f};hero.role=Role3D::Player;hero.pos.y=.95f;
    hero.footing.enabled=true;hero.footing.offset=0;
    Space scene;auto& t=scene.terrain;
    t.n=17;t.span=16;t.heights.resize(289);t.paint.resize(289);
    GltfBlend state{"idle",0,true};
    std::vector<GltfBone> bones;FootReport report;
    bindFooting(state,hero,scene,&report);
    auto sample=[&](const char* name){
        check(gltfPalette(m,state,bones)&&report.mapped,"auto-map leg joints");
        std::cout<<name<<"  pelvis "<<report.pelvisShift<<"  residual m";
        for(auto& leg:report.legs)std::cout<<"  "<<leg.beforeError<<" -> "<<leg.afterError;
        std::cout<<"\n";
        for(auto& leg:report.legs){
            check(leg.found&&leg.weight==1&&std::abs(leg.afterError)<.002f,"ground contact failed");
            check(distance(leg.up,leg.normal)<.002f,"ankle slope alignment");
            for(int k:{0,1})check(std::abs(distance(leg.before[k],leg.before[k+1])-
                distance(leg.after[k],leg.after[k+1]))<.0001,"unstretched leg");
        }
        verifyPalette(m,state);
    };
    sample("level");
    state.time=.65f;sample("breathing");
    for(int j=0;j<t.n*t.n;++j)t.heights[j]=(j%17-8)*.55f;
    sample("slope");hero.rotation.y=37;sample("turned");hero.rotation.y=0;
    check(report.pelvisShift<-.015f,"pelvis compensation");
    std::fill(t.heights.begin(),t.heights.end(),0.f);
    auto& step=scene.objects.emplace_back();step.role=Role3D::Platform;step.pos={.35f,.1f,0};step.size={.7f,.2f,3};
    sample("20 cm step");
    auto& right=report.legs[1];
    check(right.beforeError<-.16f&&distance(right.before[1],right.after[1])>.05f,"raised knee");
    hero.footing.joints=report.nodes;
    sample("explicit rig");
    hero.footing.joints[1]=hero.footing.joints[3];
    check(gltfPalette(m,state,bones)&&!report.mapped,"invalid mapping falls back to original pose");
    hero.footing.joints.fill(-1);hero.footing.strength=0;
    check(gltfPalette(m,state,bones)&&distance(right.before[2],right.after[2])<1e-6,"weight zero");
    hero.footing.strength=1;hero.motion=Motion3D::Jump;
    check(gltfPalette(m,state,bones)&&!right.found,"airborne bypass");
    hero.motion=Motion3D::Run;state.clip="run";state.time=.165f;
    check(gltfPalette(m,state,bones)&&std::min(right.weight,report.legs[0].weight)<.5f,"running swing preserved");
    step.pos.y=3;hero.motion=Motion3D::Idle;state.clip="idle";state.time=0;
    sample("overhead ignored");
    hero.footing.tilt=80;check(!validFootRig(hero.footing),"invalid limits");
}
void bodyRig(){
    GltfModel avatar,donor;std::string why;
    check(parseGltf(heroGlb(false),avatar,why),why);
    check(parseGltf(mentorGlb(),donor,why),why);
    check(donor.nodeNames!=avatar.nodeNames&&avatar.nodeNames.size()!=donor.nodeNames.size(),"different hierarchy");
    Object3D hero;hero.role=Role3D::Player;hero.size.y=1.9f;hero.pos.y=.95f;
    Space room;auto& terrain=room.terrain;terrain.n=17;terrain.span=16;
    terrain.heights.resize(289);terrain.paint.resize(289);
    hero.footing.enabled=true;
    BodyReport report;FootReport ground;
    auto& cfg=hero.body;applyBodyPreset(cfg);
    GltfBlend state{"idle",.42f,true};state.donor=&donor;state.bodyReport=&report;
    bindFooting(state,hero,room,&ground);
    std::vector<GltfBone> bones;
    auto sample=[&](){check(gltfPalette(avatar,state,bones),"full body palette");};
    sample();check(report.matched==15&&report.transferred,"humanoid mapping and transfer");
    check(ground.mapped&&ground.legs[0].found&&std::abs(ground.legs[0].afterError)<.001,"ground retained");
    check(report.solved[0]&&report.solved[1]&&report.solved[2],"torso and arms");
    auto wrist=report.before[5];
    cfg.mix=0;sample();
    check(distance(wrist,report.before[5])>.03,"driver changes wrist");
    cfg.mix=1;cfg.strength=0;sample();
    auto lengths=[](auto& p,int i){return distance(p[i],p[i+1]);};
    auto reference=report.before;
    check(std::abs(lengths(reference,3)-lengths(report.reference,3))>.01,"distinct upper arm lengths");
    for(int j=0;j<15;++j)check(distance(report.after[j],report.before[j])<1e-6,"zero weight");
    cfg.strength=1;
    cfg.goals[1]={-.19f,.035f,.16f,1};cfg.goals[2]={.19f,.03f,.155f,1};
    cfg.goals[3]={-.079f,-.306f,.05f,1};cfg.goals[4]={.075f,-.32f,.029f,1};
    sample();
    check(distance(report.before[2],report.after[2])>.001,"spine follows gaze and reach");
    double worst=0;
    for(int i=1;i<5;++i){
        auto g=cfg.goals[i];int j=i*3;
        worst=std::max(worst,distance({g.x,g.y,g.z},report.after[j+2]));
        check(report.solved[i],"limb solved");
        for(int k:{j,j+1})check(std::abs(lengths(reference,k)-lengths(report.after,k))<.0001,
            "no limb stretching across different body proportions");
    }
    std::cout<<"Full body: "<<report.matched<<" matched, 4 endpoint max error "<<worst<<" heights\n";
    check(worst<.001,"reachable whole body targets");verifyPalette(avatar,state);
    cfg.goals[2]={1,1,1,1};sample();
    check(distance(report.after[6],report.after[8])<=lengths(reference,6)+lengths(reference,7)+.0001,
       "unreachable hand clamped to reach");
    hero.motion=Motion3D::Attack;sample();check(!report.transferred&&!report.solved[2],"idle does not lock attack");
    hero.motion=Motion3D::Idle;cfg.targetMap[4]=999;sample();
    check(!report.solved[1],"invalid elbow ignored");
    cfg.targetMap[4]=2048;check(!validBodyRig(cfg),"out of range map rejected");
}
void locomotion(){
    GltfModel model;std::string why;
    auto bytes=travellerGlb();
    check(parseGltf(bytes,model,why)&&model.clips.size()==11,"locomotion GLB "+why);
    Object3D o;o.id=1;o.mesh="traveller.glb";o.role=Role3D::Player;
    applyTrailPreset(o);o.matching.enabled=true;
    auto bank=sampleMotionBank(model,o);
    check(bank&&bank->frames>=180,"feature library");
    for(auto& take:bank->takes){
        check(!take.frames.empty(),"all six locomotion takes");
        for(auto& f:take.frames)for(auto& path:f.path)
            check(std::isfinite(path.x+path.y+path.z),"finite trajectory");
    }
    auto& run=bank->takes[2];
    check(distance(run.frames.front().pose[0],run.frames[4].pose[0])>.04&&
          distance(run.frames.front().velocity[0],run.frames[4].velocity[0])>.04,"sampled positions and velocities");
    check(bank->takes[4].frames[0].path[2].x<0&&bank->takes[5].frames[0].path[2].x>0,"curved trajectories");
    Project project;project.assets.push_back({"traveller.glb",Kind::Mesh,bytes});
    World w;w.space.objects={o,o};w.space.objects[1].id=2;
    for(int id:{1,2}){auto& actor=w.expedition.actors.emplace_back();actor.id=id;}
    prepareMotion(w,project);
    auto& state=w.expedition.actors.front().matcher;
    auto& other=w.expedition.actors.back().matcher;
    check(state.bank&&state.bank==other.bank,"share immutable profile");
    float age{},prior{},from{},to{};
    constexpr float dt=1.f/120;
    auto step=[&](float speed,float turn){
        state.vz=state.baseSpeed*speed;
        o.rotation.y=std::remainder(o.rotation.y+dt*turn,360.f);
        check(advanceMatching(o,state,Motion3D::Run,dt,age,prior,from,to),"motion selection");
        check(from<=to&&o.blend>0&&o.blend<=1,"blend and event clock");
    };
    auto drive=[&](float speed,float turn,int lane){
        bool fade=false;
        for(int tick=0;tick<80;++tick){
            step(speed,turn);
            if(o.blend<1&&!o.previousClip.empty())fade=true;
        }
        check(state.current==lane&&o.clip==bank->takes[lane].name&&o.blend==1,
              "wrong motion for "+bank->takes[lane].name+" = "+o.clip);
        if(state.switches>1)check(fade,"clip change should crossfade");
    };
    drive(0,0,0);drive(.38f,0,1);drive(1,0,2);drive(1,-140,4);drive(1,140,5);
    drive(1.48f,0,3);drive(0,0,0);
    check(other.searches==0&&state.searches>25&&state.searches<80&&state.switches<14,"independent timed search");
    for(auto special:{Motion3D::Attack,Motion3D::Hit,Motion3D::Death,Motion3D::Jump,Motion3D::Dash})
        check(!advanceMatching(o,state,special,dt,age,prior,from,to)&&state.current==-1,"do not override special actions");
    // Game::start snapshots only simulation assets. Check that a packed GLB
    // survives the snapshot and input reaches the matcher through physics.
    project.assets[0].mapped=bytes;project.assets[0].data.clear();
    auto& space=project.space;space.enabled=space.adventure=true;
    auto& t=space.terrain;t.n=65;t.span=256;t.heights.assign(t.n*t.n,0);t.paint.assign(t.n*t.n,0);
    auto& hero=space.objects.emplace_back();hero.id=1;hero.name="Scout";
    hero.role=Role3D::Player;hero.shape=Mesh3D::Model;hero.mesh="traveller.glb";
    hero.size={.84f,1.9f,.84f};hero.pos={0,1.08f,0};hero.clip="idle";
    applyTrailPreset(hero);hero.matching.enabled=true;
    Game game;check(game.start(project,why),"game motion preparation "+why);
    auto travel=[&](const Pad& input,int expected,int ticks=120){
        for(int i=0;i<ticks;++i)game.tick(dt,input);
        auto& live=game.world().expedition.actors.front().matcher;
        check(live.bank&&live.current==expected,"game match lane "+std::to_string(expected));
    };
    travel({},0);travel({.up=true,.walk=true},1);travel({.up=true},2);
    travel({.up=true,.leftCam=true},4);travel({.up=true,.rightCam=true},5);
    travel({.up=true,.sprint=true},3);travel({.attack=true},-1,30);travel({},0);
    o.matching.extra[2]=-2;
    check(sampleMotionBank(model,o)->takes[5].frames.empty(),"disabled turn clip");
    o.matching.extra[2]=2048;check(!validMatcher(o.matching),"bad motion source");
    o.matching={};o.matching.transition=0;check(!validMatcher(o.matching),"invalid crossfade");
    o.matching={};o.body.targetMap[11]=2047;check(!sampleMotionBank(model,o),"missing foot fallback");
    std::cout<<"Motion bank "<<bank->frames<<" samples, "<<state.searches<<" queries, "
             <<state.switches<<" selections over 560 fixed ticks\n";
}
void detailGeometry(){
    DetailPolicy settings;
    check(validDetail(settings)&&detailIndex(settings,25,1)==0&&detailIndex(settings,160,1)==1&&
          detailIndex(settings,625,1)==2,"model distance selection");
    settings.preview=1;check(detailIndex(settings,0,4)==1,"fixed model override");
    settings.farRatio=.5f;check(!validDetail(settings),"reversed model thresholds");
    std::vector<Vertex3D> obj;
    std::string error;
    auto triangle="v 0 0 0\nv 2 0 0\nv 0 1 0\nvt .1 .2\nvt 1 .3\nvt 0 1\nvn 0 0 -1\nf -3/-3/-1 -2/-2/-1 -1/-1/-1";
    check(parseObj(triangle,obj,error),error);
    auto packed=detailVertices(obj);
    check(packed.size()==3&&std::abs(packed[0].u-.1f)<1.e-6f&&std::abs(packed[0].v-.8f)<1.e-6f&&
          packed[1].normal.z<-.99f,"OBJ independent UV and normals");
    check(!parseObj(std::string(triangle)+"\nf 1/4 2/2 3/1",obj,error)&&obj.empty(),"missing OBJ UV");
    constexpr unsigned n=324,pointCount=(n+1)*(n+1),indices=n*n*6;
    constexpr unsigned offset=pointCount*12,size=offset+indices*4;
    std::string json=R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],"buffers":[{"byteLength":)"+std::to_string(size)+
        R"(}],"bufferViews":[{"buffer":0,"byteLength":)"+std::to_string(offset)+
        R"(},{"buffer":0,"byteOffset":)"+std::to_string(offset)+R"(,"byteLength":)"+std::to_string(indices*4)+
        R"(}],"accessors":[{"bufferView":0,"componentType":5126,"count":)"+std::to_string(pointCount)+
        R"(,"type":"VEC3","min":[0,0,0],"max":[324,324,0]},{"bufferView":1,"componentType":5125,"count":)"+std::to_string(indices)+R"(,"type":"SCALAR"}]})";
    while(json.size()%4)json+=' ';
    std::string glb="glTF";
    auto word=[&](unsigned value){glb.append(reinterpret_cast<const char*>(&value),4);};
    word(2);word(28+unsigned(json.size())+size);
    word(unsigned(json.size()));glb+="JSON";glb+=json;word(size);glb.append("BIN\0",4);
    for(unsigned y=0;y<=n;++y)for(unsigned x=0;x<=n;++x){
        float xyz[]={float(x),float(y),0};
        glb.append(reinterpret_cast<const char*>(xyz),sizeof(xyz));
    }
    for(unsigned y=0;y<n;++y)for(unsigned x=0;x<n;++x){
        unsigned i=y*(n+1)+x;
        word(i);word(i+1);word(i+n+1);word(i+n+1);word(i+1);word(i+n+2);
    }
    GltfModel model;
    check(parseGltf(glb,model,error),error);
    check(model.triangles==indices/3&&model.triangles>200000,"over 600k indices");
    sampleGltf(model,{},0,packed);
    GltfPart a,b;
    a.count=b.count=b.first=unsigned(packed.size()/2);
    auto mid=makeDetailMesh(packed,{a,b},1);
    auto farMesh=makeDetailMesh(packed,{a,b},2);
    check(!farMesh.vertices.empty()&&farMesh.vertices.size()<mid.vertices.size()&&mid.vertices.size()<packed.size(),"lod reduction");
    check(mid.maxDisplacement>0&&mid.maxDisplacement<farMesh.maxDisplacement,"measured LOD error");
    for(auto* reduced:{&mid,&farMesh}){
        auto& sections=reduced->sections;
        check(sections.size()==2&&sections[0].first==0&&sections[1].first==sections[0].second&&
              sections[1].first+sections[1].second==reduced->vertices.size(),"material boundaries");
        for(auto& v:reduced->vertices)check(std::isfinite(v.pos.x)&&std::abs(v.normal.z)>.99f,"finite proxy");
    }
    auto island=packed;
    for(int i=0;i<3;++i){
        auto v=packed.front();v.pos.z=.5f+i*.000001f;
        island.push_back(v);
    }
    auto vanished=makeDetailMesh(island,{},1);
    check(!vanished.vertices.empty()&&vanished.maxDisplacement<0,"orphaned LOD island");
    std::cout<<"Static model triangles "<<model.triangles<<" / "<<mid.vertices.size()/3<<" / "<<farMesh.vertices.size()/3<<"\n";
}
#if FUYA_SCAN_TESTS
void scanChannels(){
    check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)),"WIC worker init");
    struct ComScope {~ComScope(){CoUninitialize();}} scope;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))),"WIC available");
    std::vector<BYTE> source(64*64*3);
    for(unsigned i=0;i<4096;++i)source[3*i+2]=BYTE(4*(i%64));
    ::studio::ScanMaps scan;
    scan.edge=128;scan.layers[0]=::studio::pngTile(*factory.Get(),source,64);
    scan.layers[1]=scan.layers[0];scan.layers[2]=scan.layers[0];scan.gloss=true;scan.metallic=.5f;
    auto encoded=::studio::scan::bake(scan);
    auto red=::studio::scan::decode(*factory.Get(),encoded[0],scan.edge);
    check(red[64]<32768&&red[0]>32768,"normal slope and seamless wrap");
    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    check(SUCCEEDED(factory->CreateStream(&stream))&&SUCCEEDED(stream->InitializeFromMemory((BYTE*)encoded[1].data(),DWORD(encoded[1].size())))&&
          SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))&&SUCCEEDED(decoder->GetFrame(0,&frame))&&
          SUCCEEDED(factory->CreateFormatConverter(&converter))&&SUCCEEDED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)),"decoded ORM");
    BYTE pixel[4]{};WICRect at{37,22,1,1};
    check(SUCCEEDED(converter->CopyPixels(&at,4,4,pixel))&&pixel[0]>30&&pixel[0]<100&&pixel[0]+pixel[1]==255&&pixel[2]==128,"ORM packing");
}
#endif
void rangerMaterials(){
    GltfModel model;
    std::string why;
    check(parseGltf(sentinelGlb20(),model,why),why);
    check(model.joints==19&&model.clips.size()==11,"ranger rig and locomotion set");
    std::vector<GltfSkinVertex> bind;
    gltfSkin(model,bind);
    std::array<unsigned,6> grouped{};
    for(auto& v:bind){
        auto tag=v.vertex.color>>24;
        check(tag<grouped.size()&&std::isfinite(v.vertex.u)&&std::isfinite(v.vertex.v),"ranger surface attributes");
        ++grouped[tag];
    }
    for(auto n:grouped)check(n>0,"missing glTF finish");
    verifyPalette(model,{"attack",.24f,false,"run",.37f,true,.61f});
    check(parseGltf(sentinelGlb(),model,why),why);
    gltfSkin(model,bind);
    for(auto& v:bind)check((v.vertex.color>>24)==0,"legacy model changed finish");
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
    try{rangerMaterials();detailGeometry();
#if FUYA_SCAN_TESTS
        scanChannels();
#endif
        locomotion();basic();texturesAndMix();layered();footholds();bodyRig();skin(false);skin(true);return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
