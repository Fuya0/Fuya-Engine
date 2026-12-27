// World-space two-link IK, evaluated after masked layers and cross-fades.
// Correct only the bone palette. Physics and the authored GLB stay untouched.
namespace foot {
using Legs=std::array<int,6>;
Legs autoMap(const std::vector<std::string>& names){
    Legs out{-1,-1,-1,-1,-1,-1};
    for(int i=0;i<int(names.size());++i){
        std::string_view label=names[i];
        label.remove_prefix(label.find_last_of("|:/")+1);
        std::string key;
        for(unsigned char c:label)if(std::isalnum(c))key+=char(std::tolower(c));
        for(auto prefix:{"mixamorig","jbip","bip001","bip01","def"})
            if(key.starts_with(prefix))key.erase(0,std::strlen(prefix));
        for(int s=0;s<2;++s){
            const std::string side=s?"right":"left",letter=s?"r":"l";
            auto is=[&](const std::string& n){
                return key==side+n||key==n+side||key==letter+n||key==n+letter;
            };
            int k=3*s;
            if(is("thigh")||is("upperleg")||is("upleg"))out[k]=i;
            else if(is("knee")||is("leg")||is("lowerleg")||is("calf")||is("shin"))out[k+1]=i;
            else if(is("ankle")||is("foot"))out[k+2]=i;
        }
    }
    return out;
}
bool mapLegs(const GltfPoseData& data,const FootRig& rig,Legs& ids){
    ids=data.legNodes;
    for(int i=0;i<6;++i){
        if(rig.joints[i]>=0)ids[i]=rig.joints[i];
        if(ids[i]<0||ids[i]>=int(data.nodes.size()))return false;
        for(int j=0;j<i;++j)if(ids[j]==ids[i])return false;
    }
    auto child=[&](int a,int b){
        for(int i=data.nodes[b].parent;i>=0;i=data.nodes[i].parent)if(i==a)return true;
        return false;
    };
    for(int s:{0,3})if(!child(ids[s],ids[s+1])||!child(ids[s+1],ids[s+2])||child(ids[s],ids[3-s]))return false;
    return true;
}
XMVECTOR xyz(V3 p){return XMVectorSet(p.x,p.y,p.z,0);}
V3 point(XMVECTOR v){return {XMVectorGetX(v),XMVectorGetY(v),XMVectorGetZ(v)};}
float dot(XMVECTOR a,XMVECTOR b){return XMVectorGetX(XMVector3Dot(a,b));}
float length(XMVECTOR a){return std::sqrt(std::max(0.f,dot(a,a)));}
XMVECTOR direction(XMVECTOR v,XMVECTOR fallback){
    float l=length(v);return l>1e-6f?v/l:fallback;
}
XMMATRIX rotation(V3 angles){
    return XMMatrixRotationRollPitchYaw(XMConvertToRadians(angles.x),XMConvertToRadians(angles.y),XMConvertToRadians(angles.z));
}
XMVECTOR up(){return XMVectorSet(0,1,0,0);}
XMVECTOR forward(){return XMVectorSet(0,0,1,0);}
XMVECTOR turn(XMVECTOR a,XMVECTOR b,float weight){
    float cosine=std::clamp(dot(a,b),-1.f,1.f);
    auto axis=XMVector3Cross(a,b);
    if(length(axis)<1e-6f){
        if(cosine>=0)return XMQuaternionIdentity();
        axis=XMVector3Cross(a,std::abs(XMVectorGetY(a))<.9f?up():forward());
    }
    return XMQuaternionRotationAxis(axis,std::acos(cosine)*weight);
}
// Highest reachable support at the animated foot. Horizontal probes avoid
// pulling the foot up onto high walls or over the edge of a nearby step.
bool probe(const Space& space,const Object3D& actor,V3 ankle,FootContact& result){
    float floor=actor.pos.y-actor.size.y*.5f;
    const float low=floor-actor.footing.step,high=floor+actor.footing.step;
    float ground=low-.01f;
    auto& t=space.terrain;
    if(t.valid()&&std::max(std::abs(ankle.x),std::abs(ankle.z))<=.5f*t.span){
        float x=ankle.x,z=ankle.z,h=t.height(x,z);
        if(h>=low&&h<=high){
            ground=h;
            constexpr float span=.065f;
            XMVECTOR n=XMVectorSet(t.height(x-span,z)-t.height(x+span,z),2*span,
                t.height(x,z-span)-t.height(x,z+span),0);
            result.normal=point(direction(n,up()));
        }
    }
    for(auto& o:space.objects){
        using R=Role3D;
        if(!o.visible||o.shape!=Mesh3D::Box||
           (o.role!=R::Platform&&o.role!=R::Mover&&o.role!=R::Wall&&o.role!=R::Spring&&o.role!=R::Crate))continue;
        float radius=(o.size.x+o.size.z+o.size.y)*.5f;
        if(std::abs(ankle.x-o.pos.x)>radius||std::abs(ankle.z-o.pos.z)>radius)continue;
        auto basis=rotation(o.rotation);
        auto n=point(basis.r[1]);
        if(n.y<.35f)continue;
        auto top=o.pos+n*(o.size.y*.5f);
        float h=top.y-((ankle.x-top.x)*n.x+(ankle.z-top.z)*n.z)/n.y;
        if(h<=ground||h>high||h<low)continue;
        auto relative=xyz(V3{ankle.x,h,ankle.z}-o.pos);
        if(std::abs(dot(relative,basis.r[0]))>o.size.x*.5f||std::abs(dot(relative,basis.r[2]))>o.size.z*.5f)continue;
        ground=h;result.normal=n;
    }
    result.ground={ankle.x,ground,ankle.z};
    return ground>=low;
}
void solve(const GltfPoseData& data,const GltfBlend& state,std::vector<XMMATRIX>& world,const XMMATRIX& normalization){
    if(!state.actor||!state.ground)return;
    auto& actor=*state.actor;
    auto& rig=actor.footing;
    if(!rig.enabled||actor.size.y<=0)return;
    if(!state.footReport&&actor.role!=Role3D::Player){
        auto v=actor.pos-state.ground->camera.target;
        if(v.x*v.x+v.z*v.z>48.f*48.f)return;
    }
    FootReport scratch;
    auto& report=state.footReport?*state.footReport:scratch;
    report={};
    auto& ids=report.nodes;
    report.mapped=!data.rest.empty()&&mapLegs(data,rig,ids);
    if(!report.mapped||actor.motion==Motion3D::Death||actor.motion==Motion3D::Jump||actor.motion==Motion3D::Dash)return;
    float height=actor.size.y;
    auto basis=rotation(actor.rotation);
    auto avatar=normalization*XMMatrixScaling(height,height,height)*basis*XMMatrixTranslationFromVector(xyz(actor.pos));
    auto inverse=XMMatrixInverse(nullptr,avatar);
    auto position=[&](int k){return XMVector3TransformCoord(world[ids[k]].r[3],avatar);};
    auto local=[&](XMVECTOR v){return XMVector3TransformNormal(v,inverse);};
    auto footUp=[&](int k){
        auto ref=XMLoadFloat4x4(&data.rest[ids[k]]);
        auto dir=XMVector3TransformNormal(up(),XMMatrixInverse(nullptr,ref)*world[ids[k]]*avatar);
        return direction(dir,up());
    };
    const bool stride=actor.motion==Motion3D::Run||actor.motion==Motion3D::Sprint;
    auto& legs=report.legs;
    float lift=rig.pelvis;
    bool active=false;
    for(int sideIndex=0;sideIndex<2;++sideIndex){
        int k=3*sideIndex;
        auto& leg=legs[sideIndex];
        for(int j=0;j<3;++j)leg.after[j]=leg.before[j]=point(position(k+j));
        auto& v=leg.before;
        if(!probe(*state.ground,actor,v[2],leg))continue;
        leg.found=true;
        float sole=(data.rest[ids[k+2]]._42-data.centre.y)*data.scale+.5f;
        leg.sole=std::clamp(sole,0.f,.23f)*height+rig.offset;
        leg.beforeError=leg.afterError=dot(xyz(v[2]-leg.ground),xyz(leg.normal))-leg.sole;
        float airborne=v[2].y-(actor.pos.y-height*.5f+sole*height);
        float swing=stride?std::clamp((airborne/height-.017f)/.075f,0.f,1.f):0.f;
        leg.weight=rig.strength*(1-easePose(swing,0));
        leg.up=point(footUp(k+2));
        if(leg.weight<=0)continue;
        active=true;
        // Lower the hips only as far as required to reach the lowest stance
        // target. The other leg can fold at its knee without stretching.
        float reach=length(xyz(v[0]-v[1]))+length(xyz(v[1]-v[2]));
        auto dxz=v[0]-v[2];dxz.y=0;
        float vertical=std::sqrt(std::max(0.f,reach*reach-dot(xyz(dxz),xyz(dxz))));
        float need=vertical+leg.ground.y+leg.sole/std::max(.35f,leg.normal.y)-v[0].y;
        // Avoid raising an already crouched character to maximum extension.
        lift=std::min(lift,std::min(need,std::max(0.f,-leg.beforeError))*leg.weight);
    }
    if(!active)return;
    report.pelvisShift=std::clamp(lift,-rig.pelvis,rig.pelvis);
    auto shift=local(up()*report.pelvisShift);
    for(auto& bone:world)bone.r[3]=XMVectorAdd(bone.r[3],shift);
    // A swing leg inherits the same pelvis shift. The two stance chains
    // solve independently, including any twist nodes between mapped joints.
    std::array<unsigned char,2048> affected;
    auto aim=[&](int k,XMVECTOR a,XMVECTOR b,float weight){
        auto origin=world[ids[k]].r[3];
        auto q=turn(direction(local(a),forward()),direction(local(b),forward()),weight);
        auto rot=XMMatrixTranslationFromVector(-origin)*XMMatrixRotationQuaternion(q)*XMMatrixTranslationFromVector(origin);
        for(auto i:data.order){
            auto parent=data.nodes[i].parent;
            affected[i]=int(i)==ids[k]||(parent>=0&&affected[parent]!=0);
            if(affected[i])world[i]=world[i]*rot;
        }
    };
    for(int sideIndex=0;sideIndex<2;++sideIndex){
        auto& leg=legs[sideIndex];int k=3*sideIndex;
        if(leg.weight>0){
            auto h=position(k),knee=position(k+1),foot=position(k+2);
            auto goal=xyz(leg.ground)+up()*(leg.sole/std::max(.35f,leg.normal.y));
            float a=length(knee-h),b=length(foot-knee);
            if(a>1e-5f&&b>1e-5f){
                auto axis=direction(goal-h,-up());
                float dist=std::clamp(length(goal-h),std::abs(a-b)+1e-6f,a+b-1e-6f);
                float along=(a*a-b*b+dist*dist)/(2*dist);
                float bend=std::sqrt(std::max(0.f,a*a-along*along));
                auto pole=basis.r[2]-axis*dot(basis.r[2],axis);
                auto support=direction(pole,basis.r[0]);
                auto targetKnee=h+axis*along+support*bend;
                aim(k,knee-h,targetKnee-h,leg.weight);
                auto actual=position(k+1);
                aim(k+1,position(k+2)-actual,h+axis*dist-actual,leg.weight);
                auto normal=xyz(leg.normal);
                float slope=std::acos(std::clamp(leg.normal.y,-1.f,1.f));
                float blend=slope>0?std::min(1.f,XMConvertToRadians(rig.tilt)/slope):0.f;
                auto upright=XMVector3Rotate(up(),turn(up(),normal,blend));
                aim(k+2,footUp(k+2),upright,leg.weight);
            }
        }
        if(state.footReport){
            for(int j=0;j<3;++j)leg.after[j]=point(position(k+j));
            leg.up=point(footUp(k+2));
            if(leg.found)leg.afterError=dot(xyz(leg.after[2]-leg.ground),xyz(leg.normal))-leg.sole;
        }
    }
}
} // namespace foot
