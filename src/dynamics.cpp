#ifdef _MSC_VER
// RP3D DefaultLogger instantiates std::transform with int to char.
#pragma warning(disable:4244)
#pragma warning(push,0)
#endif
#include <chrono>
#include <reactphysics3d/reactphysics3d.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include "fuya/dynamics.hpp"
#include <array>
#include <limits>
#include <map>
#include <numbers>
#include <queue>
#include <stdexcept>

namespace fuya::studio {
namespace {
namespace rp=reactphysics3d;
using Role=Role3D;
constexpr float rad=std::numbers::pi_v<float>/180.f;
constexpr float walkable=.68f;
constexpr float maxStep=.32f;
constexpr float missing=-std::numeric_limits<float>::infinity();
float dot(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
float length(V3 a){return std::sqrt(dot(a,a));}
bool finite(V3 a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);}
rp::Vector3 vec(V3 v){return {v.x,v.y,v.z};}
V3 position(rp::Vector3 v){return {v.x,v.y,v.z};}
bool actor(Role role){return role==Role::Player||role==Role::Enemy;}
bool ground(Role role){return role==Role::Platform||role==Role::Spring;}

// Match the renderer's roll, pitch, yaw order, including rotated slopes.
rp::Quaternion rotation(V3 e){
    e=e*(rad*.5f);
    rp::Quaternion pitch{std::sin(e.x),0,0,std::cos(e.x)};
    rp::Quaternion yaw{0,std::sin(e.y),0,std::cos(e.y)};
    rp::Quaternion roll{0,0,std::sin(e.z),std::cos(e.z)};
    return (yaw*pitch*roll).getUnit();
}
V3 angles(const rp::Quaternion& q){
    auto x=q*rp::Vector3{1,0,0},y=q*rp::Vector3{0,1,0},z=q*rp::Vector3{0,0,1};
    float pitch=std::asin(std::clamp(-z.y,-1.f,1.f));
    if(std::abs(z.y)>.999999f)return V3{pitch,std::atan2(-x.z,x.x),0}*(1/rad);
    return V3{pitch,std::atan2(z.x,z.z),std::atan2(x.y,y.y)}*(1/rad);
}

// Cached oriented boxes for camera and navigation queries. The simulation
// always owns narrow-phase contacts, mass, constraints and rigid response.
struct Box {
    Role role{};
    V3 c{},extent{};
    std::array<V3,3> axes{};
    std::array<float,3> half{};
    bool active{true};
    void update(const rp::Transform& transform){
        c=position(transform.getPosition());
        const auto& q=transform.getOrientation();
        axes={position(q*rp::Vector3{1,0,0}),position(q*rp::Vector3{0,1,0}),position(q*rp::Vector3{0,0,1})};
        extent={};
        for(int i=0;i<3;++i){
            auto p=axes[i]*half[i];
            extent=extent+V3{std::abs(p.x),std::abs(p.y),std::abs(p.z)};
        }
    }
    // Entry fraction of a segment into a box expanded for camera clearance.
    float hit(V3 a,V3 b,float radius=0) const{
        if(!active)return 1;
        float lo=0,hi=1;
        for(int i=0;i<3;++i){
            float p=dot(a-c,axes[i]),v=dot(b-a,axes[i]),r=half[i]+radius;
            if(std::abs(v)<1e-7f){if(std::abs(p)>r)return 1;continue;}
            float t=(-r-p)/v,u=(r-p)/v;
            lo=std::max(lo,std::min(t,u));hi=std::min(hi,std::max(t,u));
            if(lo>hi)return 1;
        }
        return lo;
    }
    float floorAt(float x,float z) const{
        auto n=axes[1];
        if(!active||n.y<walkable||std::abs(x-c.x)>extent.x+.0001f||std::abs(z-c.z)>extent.z+.0001f)return missing;
        float dy=(half[1]-n.x*(x-c.x)-n.z*(z-c.z))/n.y;
        V3 d{x-c.x,dy,z-c.z};
        if(std::abs(dot(d,axes[0]))>half[0]+.0001f||std::abs(dot(d,axes[2]))>half[2]+.0001f)return missing;
        return c.y+dy;
    }
};

// A bounded, single-layer height field with obstacles expanded by each
// agent's radius. Build once per radius bucket, not once per enemy or frame.
struct NavGrid {
    int w{},h{};
    float cell{},left{},nearZ{};
    std::vector<float> heights;
    int index(int x,int z) const{return z*w+x;}
    V3 point(int id) const{return {left+(id%w)*cell,heights[id],nearZ+(id/w)*cell};}
    bool valid(int x,int z) const{return x>=0&&z>=0&&x<w&&z<h&&heights[index(x,z)]!=missing;}
    bool adjacent(int a,int b) const{
        float dh=std::abs(heights[a]-heights[b]);
        return dh<=maxStep+.005f||(dh<=cell*1.1f&&cell<.6f);
    }
    bool connected(int a,int b) const{
        if(!adjacent(a,b))return false;
        // A diagonal may not clip the corner of a wall, gap or cliff.
        int x=a%w,y=a/w,u=b%w,v=b/w;
        if(x==u||y==v)return true;
        int m=index(x,v),n=index(u,y);
        return adjacent(a,m)&&adjacent(a,n)&&adjacent(b,m)&&adjacent(b,n);
    }
    void bake(const std::vector<Box>& boxes,float radius){
        float minX=-missing,maxX=missing,minZ=-missing,maxZ=missing;
        for(auto& box:boxes)if(box.active&&ground(box.role)){
            minX=std::min(minX,box.c.x-box.extent.x);maxX=std::max(maxX,box.c.x+box.extent.x);
            minZ=std::min(minZ,box.c.z-box.extent.z);maxZ=std::max(maxZ,box.c.z+box.extent.z);
        }
        if(minX>maxX)return;
        cell=std::max({.28f,(maxX-minX)/380,(maxZ-minZ)/380});
        left=minX-cell*.5f;nearZ=minZ-cell*.5f;
        w=3+int((maxX-minX)/cell);h=3+int((maxZ-minZ)/cell);
        heights.assign(size_t(w)*h,missing);
        // Rasterize only cells inside each projected AABB.
        for(bool barriers:{false,true})for(auto& box:boxes){
            if(!box.active||(barriers?box.role!=Role::Wall:!ground(box.role)))continue;
            auto offset=box.c-V3{left,0,nearZ};
            float margin=barriers?(radius+.08f)*1.74f:0;
            int x0=std::max(0,int(std::floor((offset.x-box.extent.x-margin)/cell)));
            int z0=std::max(0,int(std::floor((offset.z-box.extent.z-margin)/cell)));
            int x1=std::min(w-1,int(std::ceil((offset.x+box.extent.x+margin)/cell)));
            int z1=std::min(h-1,int(std::ceil((offset.z+box.extent.z+margin)/cell)));
            for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x){
                int id=index(x,z);auto p=point(id);
                if(!barriers)heights[id]=std::max(p.y,box.floorAt(p.x,p.z));
                else if(p.y!=missing&&box.hit(p+V3{0,radius,0},p+V3{0,std::max(1.5f,3.4f*radius),0},radius+.08f)<1)
                    heights[id]=missing;
            }
        }
    }
    int nearest(V3 p) const{
        if(!w||!finite(p)||p.x<left-cell||p.z<nearZ-cell||p.x>left+w*cell||p.z>nearZ+h*cell)return -1;
        int x=int(std::round((p.x-left)/cell)),z=int(std::round((p.z-nearZ)/cell));
        int best=-1;float bestD=cell*cell*4;
        for(int i=x-2;i<=x+2;++i)for(int j=z-2;j<=z+2;++j)if(valid(i,j)){
            int id=index(i,j);V3 d=point(id)-p;float d2=d.x*d.x+d.z*d.z;
            if(d2<bestD){best=id;bestD=d2;}
        }
        return best;
    }
    bool line(int a,int b)const{
        int x0=a%w,z0=a/w,dx=b%w-x0,dz=b/w-z0;
        int count=2*std::max(std::abs(dx),std::abs(dz));
        int previous=a;
        for(int i=1;i<=count;++i){
            float t=float(i)/count;
            int k=index(x0+int(std::round(t*dx)),z0+int(std::round(t*dz)));
            if(previous!=k&&!connected(previous,k))return false;
            previous=k;
        }
        return true;
    }
    std::vector<V3> path(V3 start,V3 goal)const{
        int src=nearest(start),dest=nearest(goal);
        if(src<0||dest<0)return {};
        goal.y=heights[dest];
        if(src==dest||line(src,dest))return {goal};
        // Octile lower bound and deterministic tie breaking.
        auto estimate=[&](int k){
            int x=std::abs(k%w-dest%w),z=std::abs(k/w-dest/w);
            return 10*std::max(x,z)+4*std::min(x,z);
        };
        struct Visit {
            int f,g,id;
            bool operator<(const Visit& b)const{return f!=b.f?f>b.f:g!=b.g?g<b.g:id>b.id;}
        };
        std::priority_queue<Visit> open;
        std::vector<int> cost(heights.size(),std::numeric_limits<int>::max()),prev(heights.size(),-1);
        cost[src]=0;open.push({estimate(src),0,src});
        while(!open.empty()){
            auto [f,g,id]=open.top();open.pop();(void)f;
            if(g!=cost[id])continue;
            if(id==dest)break;
            for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x){
                if((x==0&&z==0)||!valid(id%w+x,id/w+z))continue;
                int next=id+x+z*w,candidate=g+(x&&z?14:10);
                if(candidate>=cost[next]||!connected(id,next))continue;
                cost[next]=candidate;prev[next]=id;
                open.push({candidate+estimate(next),candidate,next});
            }
        }
        if(prev[dest]<0)return {};
        std::vector<int> reverse;
        for(int i=dest;i!=src;i=prev[i])reverse.push_back(i);
        // Pull taut over only traversable cells. Bound the look-ahead to keep
        // winding obstacle courses linear in the number of returned cells.
        std::vector<V3> result;
        int i=int(reverse.size())-1;
        while(i>=0){
            int j=std::max(0,i-36);
            while(j<i&&!line(src,reverse[j]))++j;
            src=reverse[j];result.push_back(j?point(src):goal);i=j-1;
        }
        return result;
    }
};
#include "navmesh.inl"
struct Body {
    rp::RigidBody* rb{};
    Role role{};
    size_t index{};
    int obstacle{-1};
    bool active{true},standing{};
    float mass{},radius{},halfHeight{},jump{},grace{},impact{};
    V3 wish{},normal{},support{},origin{},travel{};
    float period{};
};
}

struct Dynamics::Impl final : rp::EventListener {
    std::map<int,Body> bodies; // stable addresses used as RP3D user data
    std::vector<Box> boxes;
    std::map<int,NavGrid> grids;
    std::map<int,NavSurface> surfaces;
    Terrain terrain;
    Body terrainBody;
    float gravityY{};
    NavSurface& surface(int key){
        if(!surfaces.contains(key)&&surfaces.size()>=3)surfaces.erase(surfaces.begin());
        auto [it,fresh]=surfaces.try_emplace(key);
        if(fresh)it->second.bake(terrain,boxes,key*.05f);
        return it->second;
    }
    rp::PhysicsCommon common;
    rp::PhysicsWorld* world{};
    float clock{};
    explicit Impl(float gravity):gravityY(gravity){
        rp::PhysicsWorld::WorldSettings settings;
        settings.gravity={0,-gravity,0};
        settings.restitutionVelocityThreshold=1.4f;
        world=common.createPhysicsWorld(settings);
        world->setEventListener(this);
        world->setNbIterationsVelocitySolver(12);
        world->setNbIterationsPositionSolver(6);
    }
    ~Impl() override{
        world->setEventListener(nullptr);
        common.destroyPhysicsWorld(world);
    }
    Body* find(int id){
        auto it=bodies.find(id);
        return it==bodies.end()?nullptr:&it->second;
    }
#include "wild_physics.inl"
    bool landscape(const Terrain& t){
        if(!t.n&&t.heights.empty()&&t.paint.empty())return true;
        if(!t.valid())return false;
        for(float y:t.heights)if(!std::isfinite(y)||std::abs(y)>120)return false;
        terrain=t;
        if(t.endless)return t.step()>=1;
        std::vector<rp::Message> messages;
        auto* field=common.createHeightField(t.n,t.n,t.heights.data(),
                       rp::HeightField::HeightDataType::HEIGHT_FLOAT_TYPE,messages);
        if(!field)return false;
        auto* shape=common.createHeightFieldShape(field,{t.step(),1,t.step()});
        if(!shape)return false;
        // RP3D centres its copy around the midpoint of the min/max heights.
        auto [lo,hi]=std::minmax_element(t.heights.begin(),t.heights.end());
        auto pose=rp::Transform({0,(*lo+*hi)*.5f,0},rp::Quaternion::identity());
        auto* rb=terrainBody.rb=world->createRigidBody(pose);
        terrainBody.role=Role::Platform;
        rb->setType(rp::BodyType::STATIC);
        rb->setUserData(&terrainBody);
        auto& material=rb->addCollider(shape,rp::Transform::identity())->getMaterial();
        material.setFrictionCoefficient(.72f);
        material.setBounciness(0);
        return true;
    }
    bool add(const Object3D& o,size_t index){
        const bool capsule=actor(o.role);
        if(!o.visible||(!capsule&&!ground(o.role)&&o.role!=Role::Wall&&o.role!=Role::Crate&&o.role!=Role::Mover))return true;
        auto valid=[](float n){return n>=.01f&&n<=1000;};
        if(!finite(o.pos)||!finite(o.rotation)||!valid(o.size.x)||!valid(o.size.y)||!valid(o.size.z)||
           !std::isfinite(o.mass)||!std::isfinite(o.friction)||!std::isfinite(o.restitution)||
           !finite(o.travel)||!std::isfinite(o.period)||o.id<1||bodies.contains(o.id))return false;
        auto& b=bodies[o.id];
        b.role=o.role;b.index=index;b.mass=std::clamp(o.mass,.01f,100000.f);
        b.origin=o.pos;b.travel=o.travel;b.period=std::max(.1f,o.period);
        auto pose=rp::Transform(vec(o.pos),capsule?rp::Quaternion::identity():rotation(o.rotation));
        auto* rb=b.rb=world->createRigidBody(pose);
        rb->setUserData(&b);
        rp::CollisionShape* shape=nullptr;
        if(capsule){
            b.halfHeight=o.size.y*.5f;
            b.radius=std::min(o.size.x*.5f,b.halfHeight*.999f);
            shape=common.createCapsuleShape(b.radius,o.size.y-2*b.radius);
            rb->setAngularLockAxisFactor({0,0,0});
            rb->setIsAllowedToSleep(false);
        }else{
            b.obstacle=int(boxes.size());
            auto& box=boxes.emplace_back();
            box.role=b.role;
            box.half={o.size.x*.5f,o.size.y*.5f,o.size.z*.5f};
            box.update(pose);
            shape=common.createBoxShape(vec(o.size*.5f));
            if(o.role==Role::Mover)rb->setType(rp::BodyType::KINEMATIC);
            else if(o.role!=Role::Crate)rb->setType(rp::BodyType::STATIC);
            else{
                rb->setLinearDamping(.04f);
                rb->setAngularDamping(.24f);
            }
        }
        auto* collider=rb->addCollider(shape,rp::Transform::identity());
        auto& material=collider->getMaterial();
        material.setFrictionCoefficient(capsule?0.f:std::clamp(o.friction,0.f,3.f));
        material.setBounciness(capsule||ground(o.role)?0.f:std::clamp(o.restitution,0.f,1.f));
        if(capsule||o.role==Role::Crate){
            material.setMassDensity(b.mass/shape->getVolume());
            rb->updateMassPropertiesFromColliders();
        }
        return true;
    }
    void onContact(const rp::CollisionCallback::CallbackData& data) override{
        for(unsigned i=0;i<data.getNbContactPairs();++i){
            auto pair=data.getContactPair(i);
            if(pair.getEventType()==rp::CollisionCallback::ContactPair::EventType::ContactExit)continue;
            auto& a=*static_cast<Body*>(pair.getBody1()->getUserData());
            auto& b=*static_cast<Body*>(pair.getBody2()->getUserData());
            if(actor(a.role)==actor(b.role))continue;
            Body& rider=actor(a.role)?a:b;
            Body& tile=actor(a.role)?b:a;
            for(unsigned j=0;j<pair.getNbContactPoints();++j){
                auto n=position(pair.getContactPoint(j).getWorldNormal())*(actor(a.role)?-1.f:1.f);
                if(n.y<walkable||n.y<=rider.normal.y)continue;
                rider.normal=n;
                rider.support=tile.role==Role::Mover?position(tile.rb->getLinearVelocity()):V3{};
            }
        }
    }
    void settle(Body& b){
        auto p=position(b.rb->getTransform().getPosition());
        if(terrain.valid()&&(terrain.endless||std::max(std::abs(p.x),std::abs(p.z))<=terrain.span*.5f)){
            auto n=terrainNormal(terrain,p);
            if(n.y>=walkable&&std::abs(p.y-b.halfHeight-terrain.height(p.x,p.z))<.06f){
                b.standing=true;b.grace=.09f;b.normal=n;
            }
        }
        for(auto& box:boxes){
            if(!ground(box.role)&&box.role!=Role::Mover)continue;
            if(std::abs(p.y-b.halfHeight-box.floorAt(p.x,p.z))<.06f){
                b.standing=true;b.grace=.09f;b.normal=box.axes[1];break;
            }
        }
    }
    void stair(Body& b,V3 p,V3 v,float dt){
        const float speed=std::hypot(v.x,v.z);
        if(speed<.05f||std::abs(v.y)>.6f)return;
        V3 nearEdge=p+V3{v.x,0,v.z}*((b.radius+.02f)/speed+dt);
        float level=p.y-b.halfHeight,rise=0;
        // Step onto low ledges only. Slopes follow their contact tangent.
        for(auto& box:boxes)if(ground(box.role)&&box.axes[1].y>.999f){
            float d=box.floorAt(nearEdge.x,nearEdge.z)-level;
            if(d>.03f&&d<=maxStep+.015f)rise=std::max(rise,d);
        }
        if(rise==0)return;
        auto crown=p+V3{0,b.halfHeight-b.radius,0};
        for(auto& box:boxes)if(box.c.y>p.y&&box.hit(crown,crown+V3{0,rise+.02f,0},b.radius)<1)return;
        b.rb->setTransform(rp::Transform(vec(p+V3{0,rise+.005f,0}),rp::Quaternion::identity()));
    }
    void motor(Body& b,float dt){
        auto v=position(b.rb->getLinearVelocity());
        auto p=position(b.rb->getTransform().getPosition());
        const float responsiveness=b.impact>0?3.f:b.standing?25.f:9.f;
        float factor=1-std::exp(-dt*responsiveness);
        auto target=b.wish+b.support;
        v.x+=factor*(target.x-v.x);v.z+=factor*(target.z-v.z);
        if(b.jump>0&&b.grace>0){
            v.y=b.jump+std::max(0.f,b.support.y);
            b.grace=0;b.standing=false;
        }else if(b.standing&&b.impact<=0){
            v.y=b.support.y-(b.normal.x*(v.x-b.support.x)+b.normal.z*(v.z-b.support.z))/b.normal.y;
            stair(b,p,v,dt);
            // Counter the tangential part of gravity on terrain. The motor
            // controls movement, while contacts still support the capsule.
            if(terrain.valid()){
                auto pull=gravityY*dt*b.normal.y;
                v.x-=pull*b.normal.x;v.z-=pull*b.normal.z;
                v.y+=gravityY*dt-pull*b.normal.y;
            }
        }
        b.impact=std::max(0.f,b.impact-dt);
        b.rb->setLinearVelocity(vec(v));
        b.normal={};b.support={};b.jump=0;
    }
    void advance(float dt){
        prepareTiles();
        clock+=dt;
        for(auto& [id,b]:bodies)if(b.active){
            if(actor(b.role))motor(b,dt);
            else if(b.role==Role::Mover){
                V3 target=b.origin+b.travel*std::sin(clock*(2*std::numbers::pi_v<float>/b.period));
                auto delta=target-position(b.rb->getTransform().getPosition());
                b.rb->setLinearVelocity(vec(delta*(1/dt)));
            }
        }
        world->update(dt);
        for(auto& [id,b]:bodies)if(b.active){
            if(actor(b.role)){
                auto v=position(b.rb->getLinearVelocity());
                b.standing=b.normal.y>=walkable&&dot(v-b.support,b.normal)<.6f;
                b.grace=b.standing?.09f:std::max(0.f,b.grace-dt);
            }else if(b.role==Role::Crate||b.role==Role::Mover)boxes[b.obstacle].update(b.rb->getTransform());
        }
    }
};

Dynamics::Dynamics()=default;
Dynamics::~Dynamics()=default;
bool Dynamics::build(const Space& m,std::string& error){
    error.clear();
    if(!(m.gravity>0&&m.gravity<=120)||m.objects.size()>1024){error="3D 物理世界参数无效";return false;}
    auto scene=std::make_unique<Impl>(m.gravity);
    if(!scene->landscape(m.terrain)){error="地形尺寸或高度数据无效";return false;}
    for(size_t i=0;i<m.objects.size();++i){
        if(!scene->add(m.objects[i],i)){error="无效的 3D 碰撞体或重复编号 "+m.objects[i].name;return false;}
    }
    scene->prepareTiles();
    for(auto& [id,b]:scene->bodies)if(actor(b.role))scene->settle(b);
    // Avoid a full navigation bake on the first frame an enemy wakes up.
    if(m.frontier.enabled&&m.terrain.valid()&&!m.coordinates.enabled){
        std::vector<int> widths;
        for(auto& o:m.objects)if(o.visible&&o.role==Role::Enemy&&!o.brain.empty()){
            int key=int(std::ceil(std::clamp(o.size.x*.51f,.05f,5.f)*20));
            if(std::find(widths.begin(),widths.end(),key)!=widths.end())continue;
            scene->surface(key);
            widths.push_back(key);
            if(widths.size()==2)break;
        }
    }
    impl_=std::move(scene);
    return true;
}
void Dynamics::shiftOrigin(V3 delta){
    if(!impl_||!impl_->terrain.endless||!finite(delta))return;
    // Move existing RP3D handles together. Rebuilding the simulation here
    // would lose velocity, moving platforms' phase and the contact state.
    auto shift=[&](Body& body){
        auto pose=body.rb->getTransform();
        pose.setPosition(pose.getPosition()-vec(delta));
        body.rb->setTransform(pose);
        body.origin=body.origin-delta;
    };
    for(auto& [id,b]:impl_->bodies)shift(b);
    for(auto& [key,tile]:impl_->tiles)shift(tile.body);
    for(auto& box:impl_->boxes)box.c=box.c-delta;
    impl_->terrain.offsetX+=delta.x;impl_->terrain.offsetZ+=delta.z;
    impl_->localRoutes.clear();impl_->surfaces.clear();impl_->grids.clear();
}
void Dynamics::drive(int id,V3 desired,float jump){
    auto* b=impl_?impl_->find(id):nullptr;
    if(!b||!b->active||!actor(b->role)||!finite(desired)||!std::isfinite(jump))return;
    b->wish={std::clamp(desired.x,-70.f,70.f),0,std::clamp(desired.z,-70.f,70.f)};
    b->jump=std::clamp(jump,0.f,60.f);
}
void Dynamics::impulse(int id,V3 force){
    auto* b=impl_?impl_->find(id):nullptr;
    if(!b||!b->active||(!actor(b->role)&&b->role!=Role::Crate)||!finite(force))return;
    auto delta=force*(1/b->mass);
    float speed=length(delta);
    if(speed>70)delta=delta*(70/speed);
    b->rb->setLinearVelocity(b->rb->getLinearVelocity()+vec(delta));
    if(actor(b->role))b->impact=.11f;
}
void Dynamics::enable(int id,bool enabled){
    auto* b=impl_?impl_->find(id):nullptr;
    if(!b||b->active==enabled)return;
    b->active=enabled;b->standing=false;b->grace=0;b->wish={};b->jump=0;
    b->rb->setIsActive(enabled);
    if(b->obstacle>=0){
        impl_->boxes[b->obstacle].active=enabled;
        if(ground(b->role)||b->role==Role::Wall){impl_->grids.clear();impl_->surfaces.clear();impl_->localRoutes.clear();}
    }
}
void Dynamics::step(Space& m,float dt){
    if(!impl_||!(dt>0)||!std::isfinite(dt))return;
    dt=std::min(dt,.25f);
    int substeps=std::clamp(int(std::ceil(dt*120.f-.00001f)),1,30);
    for(int i=0;i<substeps;++i)impl_->advance(dt/substeps);
    for(auto& [id,b]:impl_->bodies){
        if(!b.active||(!actor(b.role)&&b.role!=Role::Crate&&b.role!=Role::Mover))continue;
        Object3D* o=b.index<m.objects.size()&&m.objects[b.index].id==id?&m.objects[b.index]:m.find(id);
        if(!o)continue;
        const auto& t=b.rb->getTransform();
        o->pos=position(t.getPosition());
        if(b.role==Role::Crate)o->rotation=angles(t.getOrientation());
        b.wish={};
    }
}
bool Dynamics::grounded(int id)const{
    auto* b=impl_?impl_->find(id):nullptr;
    return b&&b->active&&b->grace>0;
}
V3 Dynamics::velocity(int id)const{
    auto* b=impl_?impl_->find(id):nullptr;
    return b&&b->active?position(b->rb->getLinearVelocity()):V3{};
}
bool Dynamics::clear(V3 a,V3 b)const{
    return clear(a,b,0);
}
bool Dynamics::clear(V3 a,V3 b,int ignoreObject)const{
    if(!impl_)return true;
    if(terrainHit(impl_->terrain,a,b)<1)return false;
    const Body* ignored=ignoreObject?impl_->find(ignoreObject):nullptr;
    for(size_t i=0;i<impl_->boxes.size();++i){
        if(ignored&&ignored->obstacle==int(i))continue;
        if(impl_->boxes[i].hit(a,b)<1)return false;
    }
    return true;
}
V3 Dynamics::camera(V3 target,V3 desired,float radius)const{
    float t=1;
    if(impl_){
        radius=std::max(0.f,radius);
        for(auto& box:impl_->boxes)t=std::min(t,box.hit(target,desired,radius));
        if(impl_->terrain.valid()){
            const auto& field=impl_->terrain;
            float q=.707107f*radius;
            for(V3 offset:{V3{0,-radius,0},V3{q,-q,0},V3{-q,-q,0},V3{0,-q,q},V3{0,-q,-q}})
                t=std::min(t,terrainHit(field,target+offset,desired+offset));
        }
    }
    return target+(desired-target)*(t<1?std::max(0.f,t-.005f):1.f);
}
std::vector<V3> Dynamics::path(V3 start,V3 goal,float radius)const{
    if(!impl_||!std::isfinite(radius))return {};
    int key=int(std::ceil(std::clamp(radius,.05f,5.f)*20));
    if(impl_->terrain.endless){
        if(!finite(start)||!finite(goal))return {};
        if(impl_->terrain.offsetX||impl_->terrain.offsetZ||
           std::max({std::abs(start.x),std::abs(start.z),std::abs(goal.x),std::abs(goal.z)})>impl_->terrain.span*.5f-6)
            return impl_->wildPath(start,goal,key);
    }
    if(impl_->terrain.valid())return impl_->surface(key).path(impl_->terrain,start,goal);
    auto& grids=impl_->grids;
    if(!grids.contains(key)&&grids.size()>=4)grids.erase(grids.begin());
    auto [it,fresh]=grids.try_emplace(key);
    if(fresh)it->second.bake(impl_->boxes,key*.05f);
    return it->second.path(start,goal);
}
std::vector<V3> Dynamics::navTriangles(float radius)const{
    if(!impl_||!impl_->terrain.valid()||!std::isfinite(radius))return {};
    int key=int(std::ceil(std::clamp(radius,.05f,5.f)*20));
    if(impl_->terrain.offsetX||impl_->terrain.offsetZ){
        std::vector<V3> points;
        for(auto& patch:impl_->localRoutes)if(patch.width==key){
            V3 centre{impl_->terrain.localX(patch.x),0,impl_->terrain.localZ(patch.z)};
            for(auto p:patch.mesh.triangles())points.push_back(p+centre);
        }
        return points;
    }
    return impl_->surface(key).triangles();
}
} // namespace fuya::studio
