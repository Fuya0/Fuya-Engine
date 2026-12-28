// Part of Dynamics::Impl. Collision must not depend on the asynchronous
// render queue. Keep complete lattice tiles near each actor / movable crate.
using Patch=std::pair<int,int>;
struct ColliderTile {
    Body body;
    rp::HeightField* field{};
    rp::HeightFieldShape* shape{};
    unsigned touched{};
};
std::map<Patch,ColliderTile> tiles;
unsigned stamp{};

Terrain slice(int x,int z,int cells) const{
    Terrain t;
    t.n=cells+1;t.span=cells*terrain.step();
    t.heights.resize(t.n*t.n);
    for(int j=0;j<t.n;++j)for(int i=0;i<t.n;++i)
        t.heights[j*t.n+i]=terrain.sample(x+i,z+j);
    return t;
}
void prepareTiles(){
    if(!terrain.endless)return;
    constexpr int cells=32;
    float half=.5f*terrain.span,side=cells*terrain.step();
    auto at=[&](double v){return int(std::floor((std::clamp(v,-1.e8,1.e8)+half)/side));};
    ++stamp;
    for(auto& [id,b]:bodies)if(b.active&&(actor(b.role)||b.role==Role::Crate)){
        V3 p=position(b.rb->getTransform().getPosition());
        // A substep travels <=0.59 m under the character motor. Preload the
        // neighbouring contact surface well before a capsule straddles it.
        float r=std::min(.5f*side,5.f+(actor(b.role)?b.radius:length(boxes[b.obstacle].extent)));
        double ax=terrain.offsetX+p.x,az=terrain.offsetZ+p.z;
        int x0=at(ax-r),x1=at(ax+r),z0=at(az-r),z1=at(az+r);
        for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x){
            auto [it,fresh]=tiles.try_emplace(Patch{x,z});
            auto& tile=it->second;tile.touched=stamp;
            if(!fresh)continue;
            auto t=slice(x*cells,z*cells,cells);
            std::vector<rp::Message> messages;
            tile.field=common.createHeightField(t.n,t.n,t.heights.data(),
                       rp::HeightField::HeightDataType::HEIGHT_FLOAT_TYPE,messages);
            if(!tile.field)throw std::runtime_error("Cannot sample terrain collider");
            tile.shape=common.createHeightFieldShape(tile.field,{terrain.step(),1,terrain.step()});
            if(!tile.shape)throw std::runtime_error("Cannot allocate terrain collider");
            auto [lo,hi]=std::minmax_element(t.heights.begin(),t.heights.end());
            auto pose=rp::Transform({float((x+.5)*side-half-terrain.offsetX),(*lo+*hi)*.5f,float((z+.5)*side-half-terrain.offsetZ)},rp::Quaternion::identity());
            auto* rb=tile.body.rb=world->createRigidBody(pose);tile.body.role=Role::Platform;
            rb->setType(rp::BodyType::STATIC);rb->setUserData(&tile.body);
            auto& mat=rb->addCollider(tile.shape,rp::Transform::identity())->getMaterial();
            mat.setFrictionCoefficient(.72f);mat.setBounciness(0);
        }
    }
    for(auto it=tiles.begin();it!=tiles.end();){
        auto& tile=it->second;
        if(stamp-tile.touched<90){++it;continue;}
        world->destroyRigidBody(tile.body.rb);
        common.destroyHeightFieldShape(tile.shape);
        common.destroyHeightField(tile.field);
        it=tiles.erase(it);
    }
}

// A local navigation bake uses the same obstacle geometry in translated
// coordinates. Long journeys advance to the edge and request the next leg.
struct LocalRoute {
    int x{},z{},width{};
    Terrain field;
    NavSurface mesh;
};
std::vector<LocalRoute> localRoutes;
std::vector<V3> wildPath(V3 start,V3 goal,int key){
    float step=terrain.step();
    auto tile=[](double index){return 16*int(std::round(index/16));};
    int u=tile(terrain.gridX(start.x)),v=tile(terrain.gridZ(start.z));
    V3 origin{terrain.localX(u),0,terrain.localZ(v)};
    auto it=std::find_if(localRoutes.begin(),localRoutes.end(),[&](auto& p){return p.x==u&&p.z==v&&p.width==key;});
    if(it==localRoutes.end()){
        if(localRoutes.size()>=4)localRoutes.erase(localRoutes.begin());
        auto& patch=localRoutes.emplace_back();
        patch.x=u;patch.z=v;patch.width=key;
        patch.field=slice(u-32,v-32,64);
        patch.field.paint.resize(patch.field.heights.size());
        auto local=boxes;
        for(auto& b:local)b.c=b.c-origin;
        patch.mesh.bake(patch.field,local,key*.05f);
        it=std::prev(localRoutes.end());
    }
    auto a=start-origin,b=goal-origin;
    float limit=it->field.span*.5f-std::max(2*step,6.f);
    float scale=1;
    auto clip=[&](float s,float g){
        if(std::abs(g)>limit)scale=std::min(scale,(std::copysign(limit,g)-s)/(g-s));
    };
    clip(a.x,b.x);clip(a.z,b.z);
    b=a+(b-a)*scale;b.y=it->field.height(b.x,b.z);
    auto path=it->mesh.path(it->field,a,b);
    for(auto& p:path)p=p+origin;
    return path;
}
