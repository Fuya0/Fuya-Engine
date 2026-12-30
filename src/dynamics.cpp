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
#include "fuya/rigid.hpp"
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
    int obstacle{-1},id{};
    bool active{true},standing{},component{},sweep{};
    float gravity{},feature{};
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
    bool mixed{};
    float fraction{};
    std::vector<PhysicsEvent> events;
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
    bool add(const Object3D& o,size_t index,const Component* body){
        // One native RP3D handle per ID. An adapted Body participates in
        // exactly the same islands as capsules, movers, crates and terrain.
        const auto role=body?(body->value("mode")==1?Role::Crate:Role::Platform):o.role;
        const bool capsule=actor(role);
        const bool sphere=body&&body->value("shape")==1;
        if(!o.visible||(!capsule&&!ground(role)&&role!=Role::Wall&&role!=Role::Crate&&role!=Role::Mover))return true;
        auto valid=[](float n){return n>=.01f&&n<=1000;};
        if(!finite(o.pos)||!finite(o.rotation)||!valid(o.size.x)||!valid(o.size.y)||!valid(o.size.z)||
           !std::isfinite(o.mass)||!std::isfinite(o.friction)||!std::isfinite(o.restitution)||
           !finite(o.travel)||!std::isfinite(o.period)||o.id<1||bodies.contains(o.id))return false;
        auto& b=bodies[o.id];
        b.role=role;b.index=index;b.id=o.id;
        b.mass=std::clamp(body?float(body->value("mass",1)):o.mass,.01f,100000.f);
        b.component=body!=nullptr;
        b.feature=std::min({o.size.x,o.size.y,o.size.z});
        mixed|=b.component;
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
            if(sphere){
                b.radius=b.feature*.5f;
                box.half.fill(b.radius);
                box.update(pose);
                shape=common.createSphereShape(b.radius);
            }else shape=common.createBoxShape(vec(o.size*.5f));
            if(role==Role::Mover)rb->setType(rp::BodyType::KINEMATIC);
            else if(role!=Role::Crate)rb->setType(rp::BodyType::STATIC);
            else if(body){
                // Component gravity is signed acceleration, distinct from
                // the positive, downward magnitude in an adventure scene.
                b.gravity=std::clamp(float(body->value("gravity")),-100000.f,100000.f);
                b.sweep=body->value("ccd",sphere?1:0)!=0;
                rb->enableGravity(false);
                rb->setAngularDamping(std::clamp(float(body->value("angularDrag",.05)),0.f,10000.f));
                auto speed=[&](const char* key,float limit){return std::clamp(float(body->value(key)),-limit,limit);};
                rb->setLinearVelocity({speed("vx",10000),speed("vy",10000),speed("vz",10000)});
                if(!body->value("rotate"))rb->setAngularLockAxisFactor({0,0,0});
                else rb->setAngularVelocity({speed("wx",9000)*rad,speed("wy",9000)*rad,speed("wz",9000)*rad});
            }else{
                rb->setLinearDamping(.04f);
                rb->setAngularDamping(.24f);
            }
        }
        auto* collider=rb->addCollider(shape,rp::Transform::identity());
        auto& material=collider->getMaterial();
        material.setFrictionCoefficient(body?float(body->value("friction",.2)):capsule?0.f:std::clamp(o.friction,0.f,3.f));
        material.setBounciness(body?float(body->value("bounce",.1)):capsule||ground(role)?0.f:std::clamp(o.restitution,0.f,1.f));
        if(capsule||role==Role::Crate){
            material.setMassDensity(b.mass/shape->getVolume());
            rb->updateMassPropertiesFromColliders();
        }
        return true;
    }
    void onContact(const rp::CollisionCallback::CallbackData& data) override{
        for(unsigned i=0;i<data.getNbContactPairs();++i){
            auto pair=data.getContactPair(i);
            using Event=rp::CollisionCallback::ContactPair::EventType;
            const bool ended=pair.getEventType()==Event::ContactExit;
            if(ended&&!mixed)continue;
            auto* left=pair.getBody1();auto* right=pair.getBody2();
            if(!left||!right||!left->getUserData()||!right->getUserData())continue;
            auto& a=*static_cast<Body*>(left->getUserData());
            auto& b=*static_cast<Body*>(right->getUserData());
            if((a.component||b.component)&&pair.getEventType()!=Event::ContactStay){
                // RP3D exposes the contact before solving. No measured
                // normal impulse is available here, so it stays zero.
                const int first=a.id?a.id:physics::terrainSupport;
                const int second=b.id?b.id:physics::terrainSupport;
                PhysicsEvent event{std::min(first,second),std::max(first,second),!ended,0,fraction};
                if(!ended&&pair.getNbContactPoints()){
                    auto contact=pair.getContactPoint(0);
                    event.point=position(a.rb->getTransform()*contact.getLocalPointOnCollider1());
                    event.normal=position(contact.getWorldNormal())*(first<second?1.f:-1.f);
                }
                events.push_back(event);
            }
            if(ended)continue;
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
            if(b.component&&b.role==Role::Crate&&b.gravity!=0&&!b.rb->isSleeping())
                b.rb->applyWorldForceAtCenterOfMass({0,b.mass*b.gravity,0});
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
    if(!(m.gravity>0&&m.gravity<=120)||m.objects.size()>physics::maxBodies){error="3D 物理世界参数无效";return false;}
    auto scene=std::make_unique<Impl>(m.gravity);
    if(!scene->landscape(m.terrain)){error="地形尺寸或高度数据无效";return false;}
    // Stable insertion order keeps broad-phase and island ordering independent
    // of outliner order. Keep the authored index for writeback.
    std::vector<size_t> order(m.objects.size());
    for(size_t i=0;i<order.size();++i)order[i]=i;
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){
        return m.objects[a].id<m.objects[b].id;
    });
    for(size_t i:order){
        const auto& object=m.objects[i];
        if(m.adventure&&!validateAdventureBody(object,error)){error=object.name+" • "+error;return false;}
        if(!scene->add(object,i,m.adventure?adventureBody(object):nullptr)){error="无效的 3D 碰撞体或重复编号 "+m.objects[i].name;return false;}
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
bool Dynamics::setVelocity(int id,V3 speed){
    auto* b=impl_?impl_->find(id):nullptr;
    if(!b||!b->active||(!actor(b->role)&&b->role!=Role::Crate)||!finite(speed))return false;
    const float norm=length(speed);
    if(!std::isfinite(norm))return false;
    if(norm>70)speed=speed*(70/norm);
    b->rb->setLinearVelocity(vec(speed));
    if(actor(b->role))b->impact=.11f;
    return true;
}
bool Dynamics::physicsBody(int id,PhysicsBody& out)const{
    out={};
    auto* b=impl_?impl_->find(id):nullptr;
    if(!b||!b->active)return false;
    out.handle.owner=id;
    out.handle.backend=b->component?PhysicsBackend::Component3D:PhysicsBackend::Adventure3D;
    out.center=position(b->rb->getTransform().getPosition());
    out.velocity=velocity(id);
    out.angularVelocity=position(b->rb->getAngularVelocity())*(1/rad);
    out.dynamic=actor(b->role)||b->role==Role::Crate;
    out.mass=out.dynamic?b->mass:0;
    out.canSleep=b->role==Role::Crate;
    out.sleeping=out.canSleep&&b->rb->isSleeping();
    out.canReportGround=actor(b->role);
    out.grounded=grounded(id);
    return true;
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
void Dynamics::clearEvents(){if(impl_)impl_->events.clear();}
const std::vector<PhysicsEvent>& Dynamics::events()const{
    static const std::vector<PhysicsEvent> empty;
    return impl_?impl_->events:empty;
}
void Dynamics::step(Space& m,float dt){
    clearEvents();
    if(!impl_||!(dt>0)||!std::isfinite(dt))return;
    dt=std::min(dt,.25f);
    int substeps=std::clamp(int(std::ceil(dt*120.f-.00001f)),1,30);
    if(impl_->mixed){
        // RP3D has no swept Body casts. Bound travel using adaptive substeps
        // on the common world rather than integrating one side separately.
        for(auto& [id,b]:impl_->bodies)if(b.active&&b.sweep){
            const float travel=(length(position(b.rb->getLinearVelocity()))+std::abs(b.gravity)*dt)*dt;
            substeps=std::max(substeps,int(std::ceil(std::min(32.f,travel*2/b.feature))));
        }
    }
    for(int i=0;i<substeps;++i){
        impl_->fraction=float(i+1)/float(substeps);
        impl_->advance(dt/substeps);
    }
    if(impl_->events.size()>1)
        std::stable_sort(impl_->events.begin(),impl_->events.end(),[](const auto& a,const auto& b){
            if(a.fraction!=b.fraction)return a.fraction<b.fraction;
            return a.a!=b.a?a.a<b.a:a.b<b.b;
        });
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

namespace fuya::studio::physics {
namespace {
// One contact row per wheel. Impulses are accumulated within a microstep
// only, so landing on a different plank never reuses the previous load.
struct TireContact {
    RayHit hit,wall;
    bool coupled{};
    float traction{};
    V3 forward{},side{};
    float spring{},damper{},invNormal{},invSide{},invDrive{};
    float goal{},limit{},driveSoftness{},sideSoftness{},friction{};
    float normalImpulse{},sideImpulse{},driveImpulse{};
    float invWall{},wallImpulse{},wallTarget{},invRim{},rollingDrag{},dragImpulse{};
};
V3 tireRight(V3 n,V3 forward){
    V3 right{n.y*forward.z-n.z*forward.y,n.z*forward.x-n.x*forward.z,n.x*forward.y-n.y*forward.x};
    return right*(1.f/length(right));
}

void tireSurface(Wheel3D& wheel,const Object3D& object){
    // Coefficients multiply the dry grip. Extra rolling resistance is in
    // m/s^2 at nominal corner load and is separate from the friction circle.
    static constexpr float grip[]{1,.46f,.29f,1.09f,.085f};
    static constexpr float drag[]{0,2.4f,3.7f,.45f,.05f};
    for(const auto& body:object.behaviors)if(body.kind==ComponentKind::Body&&body.enabled){
        auto value=[&](const char* key,float preset,float high){
            const double v=body.value(key,preset);
            return std::isfinite(v)?float(std::clamp(v,0.,double(high))):preset;
        };
        wheel.surface=int(value("surface",0,4));
        wheel.grip*=grip[wheel.surface]*value("gripScale",1,4);
        wheel.drag=drag[wheel.surface]+value("drag",0,30);
        break;
    }
}

void freeRim(TireContact& tire,float rim,float quarterMass,float h){
    tire.invRim=1.f/(.075f*quarterMass);
    tire.goal=rim;
    tire.driveSoftness=tire.invRim+1.f/(quarterMass*h*65);
    tire.limit=quarterMass*h*100;
}

struct Transmission {
    bool front{},rear{},braking{};
    float impulse{},rimLimit{};
    bool driven(size_t index)const{return index<2?front:rear;}
};

Transmission transmission(Drive3D& drive,const std::array<Wheel3D,4>& wheels,int layout,
                          float speed,float radius,float throttle,float target,bool handbrake,
                          float engineTorque,float finalDrive,float lowRatio,float h){
    // Gear selection follows chassis speed so lifting a wheel cannot provoke
    // an upshift. Engine speed follows the mean driven shaft speed instead.
    constexpr float gears[]{0,4.4f,3.1f,2.3f,1.65f};
    const float rpmScale=60.f/(2*std::numbers::pi_v<float>*radius);
    const float roadRpm=std::abs(speed)*rpmScale*finalDrive;
    const bool braking=throttle*speed<-.35f;
    if(throttle<0&&!braking)drive.gear=-1;
    else if(drive.gear!=-1||(throttle>0&&!braking)){
        int gear=std::clamp(drive.gear,1,4);
        if(drive.low)gear=1;
        else if(gear<4&&roadRpm*gears[gear]>2850)++gear;
        else if(gear>1&&roadRpm*gears[gear]<1450)--gear;
        drive.gear=gear;
    }
    const float ratio=finalDrive*(drive.gear<0?4.1f:gears[drive.gear])*(drive.low?lowRatio:1.f);
    Transmission box{layout!=2,layout!=1,braking};
    const int count=layout==0?4:2;
    float shaft=0;
    for(size_t i=0;i<wheels.size();++i)if(box.driven(i))
        shaft+=wheels[i].local==V3{}?speed*rpmScale:wheels[i].rpm;
    const float crank=std::abs(shaft/count)*ratio;
    drive.rpm=std::clamp(crank,850.f,4250.f);
    const auto unit=[](float x){return std::clamp(x,0.f,1.f);};
    const float curve=(.74f+.26f*unit((drive.rpm-850)/900))*(1-.25f*unit((drive.rpm-2350)/1550));
    const float governor=unit((4200-crank)/420)*unit((std::abs(target)-std::abs(speed))*1.8f);
    drive.torque=braking||handbrake||throttle==0?0:engineTorque*curve*governor;
    // 91% transmission efficiency. Convert shaft torque to tangential
    // impulse at the contact radius, independent of chassis mass.
    box.impulse=throttle*drive.torque*ratio*.91f*h/(radius*count);
    box.rimLimit=4200/(rpmScale*ratio);
    return box;
}

// Open differentials deliver equal shaft torque. The weaker wheel can
// absorb a transient excess while it spins up, but once it reaches redline
// the opposite wheel can only receive the weaker contact's reaction torque.
// Locking couples the two inertias into one angular degree of freedom.
void distributeTorque(TireContact& a,TireContact& b,const Transmission& box,bool locked,float h){
    if(locked){
        const float mean=.5f*(a.goal+b.goal);
        // The engine cannot spin an unloaded, locked axle through redline
        // in one step. Externally imposed overspeed is left to the tires.
        const float limit=std::max(std::abs(mean),box.rimLimit);
        const float shared=std::clamp(mean+box.impulse*a.invRim,-limit,limit);
        for(auto* t:{&a,&b}){
            t->goal=shared;
            t->invRim*=.5f;
            t->driveSoftness-=t->invRim;
            t->coupled=true;
        }
    }else if(box.impulse!=0){
        auto capacity=[&](const TireContact& t){
            const float room=std::max(0.f,box.rimLimit-std::abs(t.goal));
            return t.traction+room*(1-std::exp(-4*h))/t.invRim;
        };
        const float limit=std::min(capacity(a),capacity(b));
        const float impulse=std::clamp(box.impulse,-limit,limit);
        a.goal+=impulse*a.invRim;
        b.goal+=impulse*b.invRim;
    }
}

void wear(float& damage,float amount){
    damage=std::clamp(damage+amount,0.f,1.f);
}

void vehicleWear(Drive3D& drive,const std::array<Wheel3D,4>& wheels,float quarterMass,
                 float fragility,bool loaded,float speed,float h){
    float slip=0;int supported=0;
    for(size_t i=0;i<wheels.size();++i){
        const auto& wheel=wheels[i];
        const float shock=std::max(0.f,wheel.load/quarterMass-65.f);
        const float strike=std::max(0.f,wheel.sideLoad*h/quarterMass-4.f);
        wear(drive.suspension,fragility*(shock*h*.012f+strike*.009f));
        if(i<2)wear(drive.steering,fragility*strike*.027f);
        if(wheel.load>0){
            slip+=.25f*std::abs(wheel.longitudinalSlip);
            ++supported;
        }
    }
    // Heat accumulates during sustained wheelspin or a stalled, loaded
    // drivetrain. Airborne free revving does not count as ground overload.
    const bool stalled=supported>=2&&std::abs(speed)<.5f&&drive.torque>0;
    const float stress=loaded?std::clamp(stalled?1.f:slip*.3f,0.f,1.f):0;
    drive.heat=std::clamp(drive.heat+h*(stress*(drive.low?.20f:.26f)-.08f),0.f,1.f);
    wear(drive.engine,fragility*h*.35f*stress*std::max(0.f,drive.heat-.8f));
}

// The rim speed is a dynamic degree of freedom, expressed in m/s at the
// tread. I/r² is the effective mass of a driven wheel and reflected gearing.
// Apply the motor/brake impulse first. The contact solver then subtracts the
// opposing tire impulse, so wheelspin is a result of limited ground grip.
void driveRim(TireContact& tire,float rim,float target,float throttle,bool handbrake,bool rear,
              float acceleration,float brake,float quarterMass,float h){
    const float mass=.075f*quarterMass;
    if(handbrake&&rear&&brake>0){
        tire.limit=quarterMass*h*brake*1.5f;
        return;
    }
    const float power=throttle*rim<-.1f?brake:acceleration;
    const float resistance=handbrake?.5f*brake:1.1f+.085f*std::abs(rim);
    const float limit=handbrake||throttle==0?resistance:power;
    const float demand=handbrake||throttle==0?0:target;
    const float gain=handbrake||throttle==0?mass:std::min(mass,quarterMass*h*5);
    const float impulse=std::clamp((demand-rim)*gain,-quarterMass*h*limit,quarterMass*h*limit);
    freeRim(tire,rim,quarterMass,h);
    tire.goal+=impulse*tire.invRim;
}
}

void Simulation::vehicleImpact(World& world,const detail::Body& a,const detail::Body& b,
                               V3 point,V3 normal,float impulse){
    auto strike=[&](const detail::Body& car,V3 outward){
        if(car.id<=0||car.mode!=1||car.index>=world.space.objects.size())return;
        const float change=impulse*car.invMass;
        if(change<2.8f)return;
        auto& object=world.space.objects[car.index];
        for(const auto& c:object.behaviors)if(c.enabled&&c.kind==ComponentKind::Vehicle&&c.value("damage",0)!=0){
            auto& drive=object.drive;
            drive.impact=std::max(drive.impact,change);
            const float fragility=float(std::clamp(c.value("fragility",1),0.,10.));
            const float severity=std::min(1.f,(change-2.8f)*.075f*fragility);
            const float frontal=std::max(0.f,dot(outward,car.axes[2]));
            const float side=std::abs(dot(outward,car.axes[0]));
            const float frontAxle=dot(point-car.center,car.axes[2])>0?1.f:.25f;
            wear(drive.engine,severity*(.13f+.87f*frontal));
            wear(drive.suspension,severity*(.27f+.73f*std::abs(dot(outward,car.axes[1]))));
            wear(drive.steering,severity*frontAxle*(.15f+.75f*side+.27f*frontal));
            break;
        }
    };
    strike(a,normal);strike(b,normal*(-1.f));
}

void Simulation::driveVehicles(World& world,const Pad& pad,float h){
    if(!spatial_||!world.space.scripted)return;
    const float throttle=static_cast<float>(pad.up)-static_cast<float>(pad.down);
    const float turn=static_cast<float>(pad.right)-static_cast<float>(pad.left);
    for(auto& car:bodies_){
        if(car.mode!=1)continue;
        auto& object=world.space.objects[car.index];
        auto component=std::find_if(object.behaviors.begin(),object.behaviors.end(),[](const Component& c){
            return c.enabled&&c.kind==ComponentKind::Vehicle;
        });
        auto& wheels=object.wheels;
        if(component==object.behaviors.end()){
            if(wheels.front().local.x!=0)wheels={};
            continue;
        }
        auto setting=[&](const char* key,float fallback,float low,float high){
            const double value=component->value(key,fallback);
            return std::isfinite(value)?float(std::clamp(value,double(low),double(high))):fallback;
        };
        const bool mechanical=component->value("drivetrain",0)!=0;
        const bool damage=component->value("damage",0)!=0;
        auto& drive=object.drive;
        if((mechanical||damage)&&!drive.initialized){
            drive.low=component->value("low",0)!=0;
            drive.locked=component->value("diffLock",0)!=0;
            drive.gear=1;drive.rpm=850;drive.initialized=true;
        }
        const float fragility=damage?setting("fragility",1,0,10):0;
        const float engine=damage?1-.92f*drive.engine:1;
        const float chassis=damage?drive.suspension:0;
        const float steering=damage?drive.steering:0;
        if(damage)drive.impact*=std::exp(-h*2.5f);
        auto& terrain=world.space.terrain;
        const bool fullWheel=mechanical||component->value("fullWheel",0)!=0||(terrain.deformable&&terrain.valid());
        const float width=setting("wheelWidth",.32f,.01f,5);
        const float track=setting("track",1.78f,.1f,20);
        const float wheelbase=setting("wheelbase",2.56f,.1f,20);
        const float radius=setting("radius",.39f,.05f,5);
        const float rpmScale=60.f/(2*std::numbers::pi_v<float>*radius);
        const float rest=setting("rest",.53f,.05f,5);
        const float travel=setting("travel",.36f,.01f,rest);
        const float spring=setting("spring",36000,0,1e6f)*(1-.42f*chassis);
        const float damping=setting("damping",4400,0,1e5f)*(1-.82f*chassis);
        const float grip=setting("grip",1.18f,0,4)*(1-.35f*chassis);
        const float acceleration=setting("accel",10,0,100)*engine;
        const float brake=setting("brake",16,0,100);
        const float target=throttle*(throttle<0?setting("reverse",6,0,100):setting("speed",14,0,100));
        const float quarterMass=.25f/car.invMass;
        const V3 right=car.axes[0],up=car.axes[1],front=car.axes[2];
        const float speed=dot(car.speed,front);
        Transmission box;
        if(mechanical)box=transmission(drive,wheels,int(setting("layout",0,0,2)),speed,radius,throttle,target,
            pad.action,setting("engineTorque",420,0,5000)*engine,setting("finalDrive",4.1f,.1f,20),
            setting("lowRatio",2.6f,1,10),h);

        // Smooth keyboard input and reduce curvature at speed. Each front
        // wheel turns about a common centre on the extended rear axle.
        const float lock=std::tan(setting("steer",30,0,65)*rad*(1-.78f*steering));
        const float curvature=turn*lock/(wheelbase+lock*speed*speed/16.f);
        const float response=1-std::exp(-h*(turn==0?15.f:9.f)*(1-.5f*steering));
        std::array<TireContact,4> tires{};
        auto relative=[&](const RayHit& hit){
            return pointVelocity(car.id,hit.point)-pointVelocity(hit.id,hit.point);
        };
        bool supported=false;
        for(size_t i=0;i<wheels.size();++i){
            auto& wheel=wheels[i];
            const bool rear=i>=2;
            const float x=(i%2?.5f:-.5f)*track,z=(rear?-.5f:.5f)*wheelbase;
            const float angle=rear?0:std::atan(wheelbase*curvature/std::max(.2f,1-x*curvature))/rad;
            const bool initialized=wheel.local!=V3{};
            const float rim=initialized?wheel.rpm/rpmScale:speed;
            const float steer=std::lerp(wheel.steer,angle,response),spin=wheel.spin;
            wheel={};
            wheel.local={x,-rest,z};wheel.steer=steer;wheel.spin=spin;

            auto& tire=tires[i];
            auto& hit=tire.hit;
            const V3 mount=car.center+right*x+front*z;
            float depth{};
            if(fullWheel){
                if(!mechanical)driveRim(tire,rim,target,throttle,pad.action,rear,acceleration,brake,quarterMass,h);
                else if(box.braking&&!pad.action)driveRim(tire,rim,0,throttle,false,rear,brake,brake,quarterMass,h);
                else if(box.driven(i)&&throttle!=0&&!pad.action)freeRim(tire,rim,quarterMass,h);
                else driveRim(tire,rim,0,0,pad.action,rear,0,brake,quarterMass,h);
                const V3 axle=right*std::cos(steer*rad)-front*std::sin(steer*rad);
                const auto contacts=wheelContact(terrain,car.id,mount,axle,up,radius,width,rest,travel,h);
                tire.wall=contacts.wall;
                if(const auto& wall=tire.wall;wall.id){
                    wheel.sidePoint=wall.point;wheel.sideNormal=wall.normal;wheel.sideHit=wall.id;
                    tire.invWall=inverseMassAt(car.id,wall.point,wall.normal)+inverseMassAt(wall.id,wall.point,wall.normal);
                    tire.wallTarget=std::min(4.f,wall.distance*(wall.distance>0?.2f:1.f)/h);
                    supported=true;
                }
                hit=contacts.tread;
                if(!hit.id){
                    if(mechanical)continue; // The other wheel can still spin this shaft.
                    wheel.rpm=tire.goal*rpmScale;
                    wheel.spin=std::remainder(wheel.spin+tire.goal*h/(radius*rad),360.f);
                    continue;
                }
                depth=hit.distance;
            }else{
                // Keep the original single-ray model for existing scenes.
                constexpr float minAlignment=.5f;
                if(up.y<.25f||!raycastHit(mount,up*(-1.f),rest+radius/minAlignment,hit,car.id))continue;
                const float cosine=dot(hit.normal,up);
                if(cosine<minAlignment||hit.normal.y<.2f)continue;
                depth=rest+radius/cosine-hit.distance;
                if(depth<0)continue;
            }
            const float alignment=dot(hit.normal,up);
            wheel.point=hit.point;wheel.normal=hit.normal;
            wheel.compression=std::min(depth,travel);
            wheel.local.y+=wheel.compression;
            wheel.support=hit.id;
            supported=true;

            V3 aim=front*std::cos(wheel.steer*rad)+right*std::sin(wheel.steer*rad);
            aim=aim-hit.normal*dot(aim,hit.normal);
            tire.forward=aim*(1.f/length(aim));
            tire.side=tireRight(hit.normal,tire.forward);
            auto inverse=[&](V3 axis){
                return inverseMassAt(car.id,hit.point,axis)+inverseMassAt(hit.id,hit.point,axis);
            };
            tire.invNormal=inverse(hit.normal);
            tire.invDrive=inverse(tire.forward);
            tire.invSide=inverse(tire.side);
            // Implicit spring-damper: use end-of-step relative velocity
            // for both the damping and the change in compression. A bump
            // stop adds stiffness only after consuming the normal travel.
            const float stop=depth>travel?3*spring:0;
            tire.spring=h*(spring*depth+stop*(depth-wheel.compression))/alignment;
            tire.damper=h*(damping+h*(spring+stop))/(alignment*alignment);
            const auto floor=std::lower_bound(bodies_.begin(),bodies_.end(),hit.id,
                [](const detail::Body& b,int id){return b.id<id;});
            // Body's default .2 surface represents dry pavement.
            const float friction=floor!=bodies_.end()&&floor->id==hit.id?floor->friction:.2f;
            tire.friction=grip*std::sqrt(std::clamp(friction/.2f,0.f,1.5f));
            wheel.grip=tire.friction;
            const float rolling=dot(relative(hit),tire.forward);
            tire.sideSoftness=1.f/(quarterMass*h*(pad.action&&rear?5.f:30.f));
            if(fullWheel){
                if(hit.id==terrainSupport)tireTerrain(terrain,wheel);
                else if(floor!=bodies_.end()&&floor->id==hit.id)tireSurface(wheel,world.space.objects[floor->index]);
                tire.friction=wheel.grip;
                tire.rollingDrag=quarterMass*h*wheel.drag;
                tire.sideSoftness/=std::clamp(tire.friction,.12f,1.3f);
            }else if(pad.action){
                // Rear wheels lock. The front axle retains steering grip.
                tire.limit=quarterMass*h*brake*(rear?1.5f:.5f);
            }else if(throttle!=0){
                const bool reversing=rolling*throttle<-.1f;
                tire.goal=target;
                tire.limit=quarterMass*h*(reversing?brake:acceleration);
                tire.driveSoftness=1.f/(quarterMass*h*5.f);
            }else{
                tire.limit=quarterMass*h*(1.1f+.085f*std::abs(rolling));
            }
        }
        if(!supported&&!mechanical)continue;

        // The two ends of an anti-roll bar exchange load while both tires
        // have support. An unsupported axle cannot right the vehicle in air.
        for(size_t i:{0u,2u})if(wheels[i].support&&wheels[i+1].support){
            const float bar=h*.24f*spring*(wheels[i].compression-wheels[i+1].compression);
            tires[i].spring+=bar;
            tires[i+1].spring-=bar;
        }
        if(mechanical&&!pad.action){
            for(auto& t:tires)if(t.hit.id){
                const float rate=dot(relative(t.hit),t.hit.normal);
                const float normal=(t.spring-t.damper*rate)/(1+t.damper*t.invNormal);
                t.traction=std::clamp(normal,0.f,quarterMass*h*100.f)*t.friction;
            }
            for(size_t i:{0u,2u})if(box.driven(i))distributeTorque(tires[i],tires[i+1],box,drive.locked,h);
        }
        auto shaft=[&](size_t i){
            const auto& t=tires[i];
            return t.coupled?t.goal-t.invRim*tires[i^1].driveImpulse:t.goal;
        };
        // Solve the coupled wheel loads and tire forces. Alternating order
        // avoids preferentially loading one side of a narrow moving deck.
        for(size_t pass=0;pass<6;++pass)for(size_t k=0;k<tires.size();++k){
            const size_t i=pass%2?tires.size()-1-k:k;
            auto& t=tires[i];
            if(t.wall.id&&t.invWall>0){
                const float closing=t.wallTarget-dot(relative(t.wall),t.wall.normal);
                const float impulse=std::max(0.f,t.wallImpulse+closing/t.invWall);
                const V3 delta=t.wall.normal*(impulse-t.wallImpulse);
                impulseAt(car.id,delta,t.wall.point);
                impulseAt(t.wall.id,delta*(-1.f),t.wall.point);
                t.wallImpulse=impulse;
                wheels[i].sideLoad=impulse/h;
            }
            if(!wheels[i].support)continue;
            const auto& hit=t.hit;
            auto apply=[&](V3 j){
                impulseAt(car.id,j,hit.point);
                impulseAt(hit.id,j*(-1.f),hit.point);
            };
            const float rate=dot(relative(hit),hit.normal);
            const float delta=(t.spring-t.damper*rate-t.normalImpulse)/(1+t.damper*t.invNormal);
            const float normal=std::clamp(t.normalImpulse+delta,0.f,quarterMass*h*100.f);
            apply(hit.normal*(normal-t.normalImpulse));
            t.normalImpulse=normal;
            if(t.rollingDrag>0&&t.invDrive>0){
                const float drag=std::min(t.rollingDrag,normal*wheels[i].drag/std::max(1.f,std::abs(car.gravity)));
                const float v=dot(relative(hit),t.forward);
                const float impulse=std::clamp(t.dragImpulse-v/t.invDrive,-drag,drag);
                apply(t.forward*(impulse-t.dragImpulse));
                t.dragImpulse=impulse;
            }
            const V3 v=relative(hit);
            float forwardImpulse=t.driveImpulse+(shaft(i)-dot(v,t.forward)-t.driveSoftness*t.driveImpulse)/
                                      (t.invDrive+t.driveSoftness);
            forwardImpulse=std::clamp(forwardImpulse,-t.limit,t.limit);
            float side=t.sideImpulse-(dot(v,t.side)+t.sideSoftness*t.sideImpulse)/(t.invSide+t.sideSoftness);
            // A single friction circle shares the available traction between
            // acceleration, braking and cornering at this actual contact.
            const float magnitude=std::hypot(forwardImpulse,side),capacity=normal*t.friction;
            if(magnitude>capacity){forwardImpulse*=capacity/magnitude;side*=capacity/magnitude;}
            apply(t.forward*(forwardImpulse-t.driveImpulse)+t.side*(side-t.sideImpulse));
            t.sideImpulse=side;
            t.driveImpulse=forwardImpulse;
        }
        for(size_t i=0;i<wheels.size();++i){
            auto& wheel=wheels[i];
            if(!wheel.support){
                if(mechanical){
                    wheel.rpm=shaft(i)*rpmScale;
                    wheel.spin=std::remainder(wheel.spin+shaft(i)*h/(radius*rad),360.f);
                }
                continue;
            }
            const auto& t=tires[i];
            wheel.load=t.normalImpulse/h;
            if(wheel.load>0)car.grounded=true;
            const V3 v=relative(t.hit);
            const float rolling=dot(v,t.forward);
            const bool locked=pad.action&&i>=2;
            const float rim=fullWheel?shaft(i)-t.invRim*t.driveImpulse:(locked?0:rolling);
            wheel.rpm=rim*rpmScale;
            wheel.lateralSlip=dot(v,t.side);
            wheel.longitudinalSlip=rim-rolling;
            wheel.slip=std::hypot(wheel.lateralSlip,wheel.longitudinalSlip);
            if(fullWheel||!locked)wheel.spin=std::remainder(wheel.spin+rim*h/(radius*rad),360.f);
            if(wheel.support==terrainSupport)imprintTerrain(terrain,wheel,t.forward,radius,width,h);
        }
        if(damage)vehicleWear(drive,wheels,quarterMass,fragility,throttle!=0&&!pad.action,speed,h);
    }
}
} // namespace fuya::studio::physics
