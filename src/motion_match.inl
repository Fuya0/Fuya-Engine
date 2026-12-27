// Included by gltf.cpp. Build the search data once, using the same glTF
// interpolation and joint mapping as the CPU and GPU skinning paths.
namespace motion_search {
constexpr float rad=.01745329252f;
constexpr float horizons[]{.15f,.32f,.55f};
float norm2(V3 d){return d.x*d.x+d.y*d.y+d.z*d.z;}
V3 predict(float speed,float turn,float time){
    float angle=turn*time;
    if(std::abs(turn)<.0001f)return {0,speed*time,angle};
    return {(1-std::cos(angle))*speed/turn,std::sin(angle)*speed/turn,angle};
}
const GltfClip* candidate(const GltfModel& model,const Object3D& o,int lane){
    if(lane==0||lane==2||lane==3){
        int state=lane==0?0:lane==2?1:5;
        auto& key=o.states[state].name;
        return resolvedClip(model,key.empty()?defaultClips[state]:std::string_view(key));
    }
    int slot=lane==1?0:lane-3;
    int id=o.matching.extra[slot];
    if(id!=-1)return id>=0&&id<int(model.clips.size())?&model.clips[id]:nullptr;
    for(auto& clip:model.clips){
        std::string_view base=clip.name;
        base.remove_prefix(base.find_last_of("|:/")+1);
        std::string name;
        for(unsigned char c:base)if(std::isalnum(c))name+=char(std::tolower(c));
        if((slot==0&&(name=="walk"||name=="walking"))||
           (slot==1&&(name=="bankleft"||name=="turnleft"||name=="runleft"))||
           (slot==2&&(name=="bankright"||name=="turnright"||name=="runright")))return &clip;
    }
    return nullptr;
}
void bakeTake(MotionTake& take,const GltfModel& model,const JointMap& ids){
    // Keep the end sample to measure net displacement. Positions in this bank
    // are root-relative, including for motion-captured, non-stationary clips.
    int n=int(std::clamp(std::ceil(take.duration*30.f),12.f,96.f));
    take.frames.resize(n);
    std::vector<V3> root(size_t(n)+1);
    auto transform=body::normalizeFrame(*model.pose);
    for(int i=0;i<=n;i++){
        float t=take.duration*(float(i)/n);
        auto world=worldPose(*model.pose,localPose(model,take.name,t,false));
        std::array<V3,15> p{};
        body::readPose(world,ids,transform,p);
        root[i]=p[0];
        if(i==n)break;
        auto& frame=take.frames[i];
        frame.pose={p[11]-p[0],p[14]-p[0],p[10]-p[0],p[13]-p[0]};
        for(auto pos:frame.pose)if(!(norm2(pos)<100)){
            take.frames.clear();return;
        }
    }
    V3 step=root.back()-root.front();
    float distance=std::hypot(step.x,step.z);
    auto sampleRoot=[&](float index){
        int cycles=int(std::floor(index/n));
        float local=index-cycles*n;
        int i=std::clamp(int(local),0,n-1);
        return root[i]+(root[i+1]-root[i])*(local-i)+step*float(cycles);
    };
    for(int i=0;i<n;i++){
        auto& frame=take.frames[i];
        for(int foot=0;foot<2;++foot){
            auto delta=take.frames[(i+1)%n].pose[foot]-take.frames[(i+n-1)%n].pose[foot];
            frame.velocity[foot]=delta*(.5f*n/take.duration);
        }
        for(int h=0;h<3;++h){
            // In-place takes have no root displacement. Their speed and turn
            // come from the authored locomotion profile in units of run speed.
            auto path=predict(take.speed,take.yawRate,horizons[h]);
            if(distance>.15f&&distance<100&&take.speed>0){
                auto d=sampleRoot(i+horizons[h]*n/take.duration)-root[i];
                float k=take.speed*take.duration/(distance*distance);
                path.x+=(d.x*step.z-d.z*step.x)*k;
                path.y+=(d.x*step.x+d.z*step.z)*k-take.speed*horizons[h];
            }
            frame.path[h]=path;
        }
    }
}
int at(const MotionTake& take,float time){
    float phase=std::fmod(std::max(0.f,time),take.duration)/take.duration;
    return std::clamp(int(phase*take.frames.size()+.5f),0,int(take.frames.size()))%int(take.frames.size());
}
int search(const Object3D& o,MotionPlayback& state){
    auto& cfg=o.matching;auto& takes=state.bank->takes;
    const MotionFrame* previous=nullptr;
    if(state.current>=0){
        auto& active=takes[state.current];
        previous=&active.frames[at(active,o.animTime*o.animationSpeed)];
    }
    std::array<V3,3> forecast;
    for(int j=0;j<3;++j)forecast[j]=predict(state.speed,state.turn,horizons[j]);
    ++state.searches;
    float best=1.e28f;int choice=-1;
    for(int lane=0;lane<6;++lane){
        auto& take=takes[lane];
        state.costs[lane]=1.e28f;state.winners[lane]=-1;
        if(take.frames.empty())continue;
        for(int i=0;i<int(take.frames.size());++i){
            auto& f=take.frames[i];
            float trajectory=0,pose=0,velocity=0;
            for(int j=0;j<3;++j){
                auto d=forecast[j]-f.path[j];
                trajectory+=d.x*d.x+d.y*d.y+.16f*d.z*d.z;
            }
            if(previous){
                for(int j=0;j<4;++j)pose+=norm2(previous->pose[j]-f.pose[j]);
                for(int j=0;j<2;++j)velocity+=norm2(previous->velocity[j]-f.velocity[j]);
            }
            // Hysteresis is measured in the same score as the other costs.
            // An unchanged clip continues in time, never re-seeks every tick.
            float cost=9*cfg.trajectory*trajectory+cfg.pose*pose+.009f*cfg.velocity*velocity;
            if(previous&&lane!=state.current)cost+=cfg.continuity;
            if(cost<state.costs[lane]){state.costs[lane]=cost;state.winners[lane]=i;}
        }
        if(state.costs[lane]<best){best=state.costs[lane];choice=lane;}
    }
    return choice;
}
} // namespace motion_search

std::shared_ptr<const MotionBank> sampleMotionBank(const GltfModel& model,const Object3D& o){
    if(!model.pose||!model.joints||model.clips.empty()||!validMatcher(o.matching))return {};
    auto ids=body::resolve(*model.pose,o.body.targetMap);
    for(int i:{0,9,10,11,12,13,14})if(ids[i]<0)return {};
    auto bank=std::make_shared<MotionBank>();
    float speeds[]{0,o.matching.walkSpeed,1,1.48f,1,1};
    for(int lane:{0,2,3,1,4,5}){
        auto* clip=motion_search::candidate(model,o,lane);
        if(!clip||!(clip->duration>=.03f&&clip->duration<=3600))continue;
        if(std::any_of(bank->takes.begin(),bank->takes.end(),[&](auto& c){return c.name==clip->name;}))continue;
        auto& take=bank->takes[lane];
        take.name=clip->name;take.duration=clip->duration;
        take.motion=lane==0?Motion3D::Idle:lane==3?Motion3D::Sprint:Motion3D::Run;
        take.speed=speeds[lane];take.yawRate=lane==4?-2.4f:lane==5?2.4f:0;
        motion_search::bakeTake(take,model,ids);
        bank->frames+=unsigned(take.frames.size());
    }
    if(bank->takes[0].frames.empty()||bank->takes[2].frames.empty())return {};
    return bank;
}
void prepareMotion(World& w,const Project& project){
    // The simulation has no dependence on a D3D device or renderer lifetime.
    // Share equivalent profiles across a crowd, but never share playback clocks.
    std::vector<std::pair<const Object3D*,std::shared_ptr<const MotionBank>>> profiles;
    for(auto& actor:w.expedition.actors){
        auto* o=w.space.find(actor.id);
        auto& state=actor.matcher;state={};
        if(!o||!o->matching.enabled||!gltfName(o->mesh))continue;
        state.baseSpeed=std::max(.1f,o->role==Role3D::Player?w.space.speed:o->pace);
        state.yaw=o->rotation.y;
        auto found=std::find_if(profiles.begin(),profiles.end(),[&](auto& entry){
            auto& other=*entry.first;
            return o->mesh==other.mesh&&o->states==other.states&&o->matching.extra==other.matching.extra&&
                o->matching.walkSpeed==other.matching.walkSpeed&&o->body.targetMap==other.body.targetMap;
        });
        if(found!=profiles.end()){state.bank=found->second;continue;}
        auto* asset=project.asset(o->mesh);if(!asset||asset->kind!=Kind::Mesh)continue;
        if(asset->parsedGltf)state.bank=sampleMotionBank(*asset->parsedGltf,*o);
        else{
            GltfModel m;std::string why;
            auto bytes=asset->mapped.empty()?std::string_view(asset->data):asset->mapped;
            if(parseGltf(bytes,m,why))state.bank=sampleMotionBank(m,*o);
        }
        profiles.emplace_back(o,state.bank);
    }
}
bool advanceMatching(Object3D& o,MotionPlayback& state,Motion3D requested,float dt,
                     float& fadeTime,float& previousRate,float& eventFrom,float& eventTo){
    if(!o.matching.enabled||!state.bank||o.animationSpeed<=0||!(dt>0)||
       (requested!=Motion3D::Idle&&requested!=Motion3D::Run&&requested!=Motion3D::Sprint)){
        state.current=-1;state.yaw=o.rotation.y;state.turn=0;return false;
    }
    auto& cfg=o.matching;
    float angular=std::remainder(o.rotation.y-state.yaw,360.f)*motion_search::rad/dt;
    state.yaw=o.rotation.y;
    state.speed=std::clamp(std::hypot(state.vx,state.vz)/state.baseSpeed,0.f,1.75f);
    state.turn+= (std::clamp(angular,-5.f,5.f)-state.turn)*(1-std::exp(-dt*18));
    if(state.speed<.15f)state.turn=0;
    state.queryClock-=dt;
    if(state.current<0||(state.queryClock<=0&&o.blend>=1)){
        int next=motion_search::search(o,state);
        if(next<0)return false;
        state.queryClock=1/cfg.cadence;
        auto& take=state.bank->takes[next];
        if(next!=state.current){
            bool resume=state.current<0&&o.clip==take.name&&o.motion==take.motion;
            if(!resume){
                o.lastMotion=o.motion;o.previousClip=o.clip;o.previousTime=std::max(0.f,o.animTime);
                previousRate=state.current>=0?state.rate:o.states[int(o.motion)].rate;
                o.motion=take.motion;o.clip=take.name;
                o.animTime=take.duration*(float(state.winners[next])/float(take.frames.size()))/o.animationSpeed;
                fadeTime=0;o.blend=o.previousClip.empty()?1.f:0.f;
            }
            state.current=next;++state.switches;
        }
    }
    auto& take=state.bank->takes[state.current];
    auto* track=stateTrack(o.tracks,int(o.motion));
    if(o.blend<1){
        o.previousTime+=dt*previousRate;fadeTime+=dt;
        o.blend=easePose(std::min(1.f,fadeTime/cfg.transition),track?track->easing:0);
        if(o.blend>=1)o.previousClip.clear();
    }
    float stride=take.speed>0?std::clamp(state.speed/take.speed,.62f,1.45f):1.f;
    state.rate=o.states[int(o.motion)].rate*stride;
    // Adapt event phase to the chosen clip. Never replay skipped cues when
    // a search enters a cycle halfway through the stride.
    float scale=o.animationSpeed*(track?track->duration/take.duration:1.f);
    eventFrom=std::max(0.f,o.animTime)*scale;
    o.animTime=std::max(0.f,o.animTime)+dt*state.rate;
    eventTo=o.animTime*scale;
    return true;
}
