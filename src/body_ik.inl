// Semantic maps are cached at import. Only the explicitly assigned action
// reads the motion donor, and both roles use immutable source skeletons.
namespace body {
using foot::xyz;
using foot::point;
using foot::length;
using foot::dot;
using foot::direction;
using foot::up;
using foot::forward;
JointMap infer(const GltfModel& m,const GltfPoseData& data){
    JointMap nodes=inferJoints;
    std::copy(data.legNodes.begin(),data.legNodes.end(),nodes.begin()+9);
    for(int i=0;i<int(m.nodeNames.size());++i){
        std::string_view label=m.nodeNames[i];
        label.remove_prefix(label.find_last_of("|:/")+1);
        std::string id;
        for(unsigned char c:label)if(std::isalnum(c))id+=char(std::tolower(c));
        for(auto prefix:{"mixamorig","jbip","bip001","bip01","def"})
            if(id.starts_with(prefix))id.erase(0,std::strlen(prefix));
        if(id=="hips"||id=="pelvis"||(id=="root"&&nodes[0]<0))nodes[0]=i;
        else if(id=="spine"||((id=="spine01"||id=="chest")&&nodes[1]<0))nodes[1]=i;
        else if(id=="head"||id=="helmet")nodes[2]=i;
        for(int s=0;s<2;++s){
            std::string side=s?"right":"left",letter=s?"r":"l";
            auto is=[&](const std::string& n){
                return id==side+n||id==n+side||id==letter+n||id==n+letter;
            };
            int j=3+s*3;
            if(is("upper")||is("arm")||is("upperarm"))nodes[j]=i;
            else if(is("fore")||is("forearm")||is("lowerarm")||is("elbow"))nodes[j+1]=i;
            else if(is("hand")||is("wrist"))nodes[j+2]=i;
        }
    }
    return nodes;
}
bool descendant(const GltfPoseData& data,int child,int parent){
    if(parent<0)return false;
    for(int i=child;i>=0;i=data.nodes[i].parent)if(i==parent)return true;
    return false;
}
JointMap resolve(const GltfPoseData& data,const JointMap& overrideMap){
    auto nodes=data.humanoid;
    for(int i=0;i<15;++i){
        if(overrideMap[i]>=0)nodes[i]=overrideMap[i];
        if(nodes[i]>=int(data.nodes.size()))nodes[i]=-1;
        if(nodes[i]>=0)for(int j=0;j<i;++j)if(nodes[j]==nodes[i])nodes[i]=-1;
    }
    // Reject unrelated joints while permitting intermediary twist bones.
    for(int j=0;j<15;j+=3)for(int n=j+1;n<j+3;++n)
        if(nodes[n-1]>=0&&!descendant(data,nodes[n],nodes[n-1]))nodes[n]=-1;
    return nodes;
}
XMMATRIX normalizeFrame(const GltfPoseData& data){
    auto c=data.centre;
    return XMMatrixScaling(1,1,-1)*XMMatrixTranslation(-c.x,-c.y,-c.z)*XMMatrixScaling(data.scale,data.scale,data.scale);
}
void readPose(const std::vector<XMMATRIX>& world,const JointMap& ids,const XMMATRIX& transform,std::array<V3,15>& out){
    for(int i=0;i<15;++i)if(ids[i]>=0)out[i]=point(XMVector3TransformCoord(world[ids[i]].r[3],transform));
}
// World-space pivots handle different hierarchy depths. Local rest lengths
// survive unchanged even if the driver carries additional helper joints.
struct Chain {
    const GltfPoseData& data;
    std::vector<XMMATRIX>& world;
    const JointMap& map;
    void rotate(int root,XMVECTOR q) const{
        auto pivot=world[root].r[3];
        auto r=XMMatrixTranslationFromVector(-pivot)*XMMatrixRotationQuaternion(q)*XMMatrixTranslationFromVector(pivot);
        std::array<unsigned char,2048> affected;
        for(unsigned i:data.order){
            int parent=data.nodes[i].parent;
            affected[i]=int(i)==root||(parent>=0&&affected[parent]);
            if(affected[i])world[i]=world[i]*r;
        }
    }
    XMVECTOR pos(int id) const{return world[map[id]].r[3];}
    bool valid(int root) const{return map[root]>=0&&map[root+1]>=0&&map[root+2]>=0;}
    void aim(int id,XMVECTOR axis,XMVECTOR v,float weight,float limit=XM_PI) const{
        if(weight<=0||length(v)<1e-6f||length(axis)<1e-6f)return;
        auto a=direction(axis,up()),b=direction(v,up());
        float angle=std::acos(std::clamp(dot(a,b),-1.f,1.f));
        if(angle<.00001f)return;
        rotate(map[id],foot::turn(a,b,weight*std::min(1.f,limit/angle)));
    }
    bool limb(int j,XMVECTOR target,XMVECTOR pole,float weight) const{
        if(weight<=0||!valid(j))return false;
        auto h=pos(j),k=pos(j+1),endpoint=pos(j+2);
        float a=length(k-h),b=length(endpoint-k);
        if(a<1e-6f||b<1e-6f)return false;
        auto axis=direction(target-h,direction(endpoint-h,-up()));
        float dist=std::clamp(length(target-h),std::abs(a-b)+a*1e-6f,a+b);
        float along=(a*a-b*b+dist*dist)/(2*dist);
        float lateral=std::sqrt(std::max(0.f,a*a-along*along));
        auto orthogonal=pole-axis*dot(pole,axis);
        auto alt=XMVector3Cross(axis,std::abs(dot(axis,up()))>.9f?forward():up());
        auto desired=axis*along+direction(orthogonal,direction(alt,forward()))*lateral;
        aim(j,k-h,desired,weight);
        auto elbow=pos(j+1);
        aim(j+1,pos(j+2)-elbow,h+axis*dist-elbow,weight);
        return true;
    }
};
float active(const Object3D& o){
    int slot=o.body.state;
    float f=o.previousClip.empty()?1.f:std::clamp(o.blend,0.f,1.f);
    if(!o.body.enabled)return 0;
    if(int(o.motion)==slot)return f;
    return int(o.lastMotion)==slot?1-f:0;
}
XMMATRIX rotationOnly(XMMATRIX m){
    XMVECTOR scale,q,t;
    if(!XMMatrixDecompose(&scale,&q,&t,m))return XMMatrixIdentity();
    return XMMatrixRotationQuaternion(unit(q));
}
void transfer(const Chain& target,const GltfBlend& state,BodyReport& result,float amount){
    auto* donor=state.donor;
    if(!donor||!donor->pose||donor->pose->rest.empty()||target.data.rest.empty())return;
    auto& rig=state.actor->body;
    auto& source=*donor->pose;
    auto& src=result.source;
    src=resolve(source,rig.sourceMap);
    auto& dst=result.target;
    for(int j=0;j<15;++j)if(dst[j]>=0&&src[j]>=0)++result.matched;
    auto clip=std::find_if(donor->clips.begin(),donor->clips.end(),[&](auto& c){return rig.clip.empty()||c.name==rig.clip;});
    if(clip==donor->clips.end()||result.matched<3)return;
    bool current=int(state.actor->motion)==rig.state;
    float seconds=current?state.time:state.previousTime;
    auto sample=worldPose(source,localPose(*donor,clip->name,seconds,current?state.loop:state.previousLoop));
    if(state.bodyReport)readPose(sample,src,normalizeFrame(source),result.reference);
    float weight=rig.mix*amount;
    if(weight<=0)return;
    // For row vectors the global rest-relative rotation is inv(Bs)*Ps.
    // Applying Bt before that delta cancels source bind-axis offsets. Child
    // pivots follow the target parents, never donor bone translations.
    if(dst[0]>=0&&src[0]>=0){
        auto srcDelta=sample[src[0]].r[3]-XMLoadFloat4x4(&source.rest[src[0]]).r[3];
        auto desired=XMLoadFloat4x4(&target.data.rest[dst[0]]).r[3]+srcDelta*(source.scale/target.data.scale);
        auto offset=(desired-target.pos(0))*weight;
        for(auto& joint:target.world)joint.r[3]+=offset;
    }
    std::array<Mat,15> goals;
    for(int j=0;j<15;++j)if(dst[j]>=0&&src[j]>=0){
        auto b=rotationOnly(XMLoadFloat4x4(&source.rest[src[j]]));
        auto r=rotationOnly(sample[src[j]]);
        auto goal=rotationOnly(XMLoadFloat4x4(&target.data.rest[dst[j]]))*XMMatrixTranspose(b)*r;
        auto parent=rotationOnly(target.world[dst[j]]);
        auto q=XMQuaternionSlerp(unit(XMQuaternionRotationMatrix(parent)),unit(XMQuaternionRotationMatrix(goal)),weight);
        XMStoreFloat4x4(&goals[j],XMMatrixRotationQuaternion(q));
    }
    for(unsigned n:target.data.order){
        for(int j=0;j<15;++j)if(dst[j]==int(n)&&src[j]>=0){
            auto currentPose=rotationOnly(target.world[n]);
            auto delta=XMMatrixTranspose(currentPose)*XMLoadFloat4x4(&goals[j]);
            target.rotate(dst[j],unit(XMQuaternionRotationMatrix(delta)));
            result.transferred=true;
            break;
        }
    }
}
void evaluate(const GltfPoseData& data,const GltfBlend& state,std::vector<XMMATRIX>& world,const XMMATRIX& frame){
    auto& actor=*state.actor;
    auto& rig=actor.body;
    float amount=active(actor);
    if(!state.bodyReport&&amount<=0){
        foot::solve(data,state,world,frame);return;
    }
    BodyReport temp;
    auto& out=state.bodyReport?*state.bodyReport:temp;
    out={};out.target=resolve(data,rig.targetMap);
    auto& ids=out.target;
    Chain body{data,world,ids};
    transfer(body,state,out,amount);
    foot::solve(data,state,world,frame);
    if(state.bodyReport)readPose(world,ids,frame,out.before);
    auto inv=XMMatrixInverse(nullptr,frame);
    auto goal=[&](int k){
        auto& g=rig.goals[k];
        return XMVector3TransformCoord(XMVectorSet(g.x,g.y,g.z,1),inv);
    };
    auto weight=[&](int k){return rig.goals[k].weight*rig.strength*amount;};
    // The spine shares the hand reach error with both shoulders. Steer the
    // chest first, then aim the head and solve limbs in the updated frame.
    if(!data.rest.empty()&&ids[1]>=0&&ids[2]>=0&&descendant(data,ids[2],ids[1])){
        auto spine=body.pos(1);
        XMVECTOR pull=XMVectorZero();
        for(int i=1;i<=2;++i)if(weight(i)>0&&body.valid(i*3))
            pull+=(goal(i)-body.pos(i*3+2))*weight(i);
        auto neck=body.pos(2)-spine;
        body.aim(1,neck,neck+pull,rig.reach,.36f);
        if(weight(0)>0){
            auto facing=[&](int id){
                auto rest=XMLoadFloat4x4(&data.rest[ids[id]]);
                return XMVector3TransformNormal(-forward(),XMMatrixTranspose(rotationOnly(rest))*rotationOnly(world[ids[id]]));
            };
            body.aim(1,facing(1),goal(0)-body.pos(2),weight(0)*.36f,.72f);
            body.aim(2,facing(2),goal(0)-body.pos(2),weight(0),1.14f);
            out.solved[0]=true;
        }
    }
    for(int i=1;i<5;++i){
        if(weight(i)<=0||!body.valid(i*3))continue;
        float side=i%2?-1.f:1.f;
        auto pole=i<3?XMVectorSet(.44f*side,-.6f,.72f,0):XMVectorSet(.035f*side,0,-1,0);
        auto oldEnd=rotationOnly(world[ids[i*3+2]]);
        out.solved[i]=body.limb(i*3,goal(i),pole,weight(i));
        // Explicit ankle goals override procedural placement while keeping
        // the foot tilt just computed by the terrain solver.
        if(i>=3&&out.solved[i]){
            int id=ids[i*3+2];
            auto delta=XMMatrixTranspose(rotationOnly(world[id]))*oldEnd;
            body.rotate(id,unit(XMQuaternionRotationMatrix(delta)));
        }
    }
    if(state.bodyReport)readPose(world,ids,frame,out.after);
}
} // namespace body
