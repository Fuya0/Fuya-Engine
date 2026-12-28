// Part of regions.inl. Positions, slopes and masks at shared edges are always
// sampled on the original lattice even when the neighbouring page is coarser.
constexpr int pageSide=32;
using LandPtr=std::shared_ptr<const TerrainPage>;
LandPtr triangulate(const Terrain& t,int x,int z,int level,bool lake,V3 offset){
    auto page=std::make_shared<TerrainPage>();
    page->x=x;page->z=z;page->level=level;
    // Local indices remain small and non-negative, including on the negative
    // side of the world. Both incident pages evaluate the exact same integer
    // sample for the outer row, with one extra ring for the shared normals.
    constexpr int pitch=pageSide+1,halo=pitch+2;
    int ox=x*pageSide,oz=z*pageSide;
    int left=0,top=0;
    int right=t.endless?pageSide:std::min(t.n-1-ox,pageSide);
    int bottom=t.endless?pageSide:std::min(t.n-1-oz,pageSide);
    int stride=1<<level;
    std::array<int,pitch*pitch> lookup;
    lookup.fill(-1);
    std::array<float,halo*halo> field;
    auto H=[&](int u,int v)->float&{return field[(v+1)*halo+u+1];};
    for(int v=-1;v<=bottom+1;++v)for(int u=-1;u<=right+1;++u)H(u,v)=t.sample(ox+u,oz+v);
    auto vertex=[&](int i)->unsigned{
        auto& slot=lookup[i];
        if(slot>=0)return unsigned(slot);
        int u=i%pitch,v=i/pitch,ix=u+ox,iz=v+oz;
        slot=int(page->vertices.size());
        float dx=(t.endless||(ix&&ix<t.n-1)?2:1)*t.step();
        float dz=(t.endless||(iz&&iz<t.n-1)?2:1)*t.step();
        V3 n{(H(u-1,v)-H(u+1,v))/dx,1,(H(u,v-1)-H(u,v+1))/dz};
        n=n*(1.f/std::sqrt(n.x*n.x+1+n.z*n.z));
        V3 pos{float(double(ix)*t.step()-t.span*.5-offset.x),H(u,v),float(double(iz)*t.step()-t.span*.5-offset.z)};
        page->vertices.push_back({pos,n,t.trail(ix,iz)/255.f});
        return unsigned(slot);
    };
    auto tri=[&](int a,int b,int c){
        auto value=[&](int i){return H(i%pitch,i/pitch);};
        bool wet=lake&&std::min({value(a),value(b),value(c)})<=.5f;
        for(int i:{a,b,c}){
            auto k=vertex(i);
            page->indices.push_back(k);
            if(wet)page->water.push_back(k);
        }
    };
    for(int v=top;v<bottom;v+=stride)for(int u=left;u<right;u+=stride){
        int i=v*pitch+u,d=stride*pitch;
        if(!level||(u>left&&v>top&&u+stride<right&&v+stride<bottom)){
            tri(i,i+d,i+stride);tri(i+stride,i+d,i+d+stride);
        }else{
            int centre=i+(d+stride)/2;
            auto fan=[&](int start,int step,bool boundary){
                int inc=boundary?1:stride;
                for(int k=0;k<stride;k+=inc)tri(centre,start+k*step,start+(k+inc)*step);
            };
            fan(i,pitch,u==left);fan(i+d,1,v+stride==bottom);
            fan(i+d+stride,-pitch,u+stride==right);fan(i+stride,-1,v==top);
        }
    }
    return page;
}
TerrainView makeLand(const Atlas& a,int cx,int cz,const TerrainView& old,bool landing=false,V3 offset={}){
    if(!a.paging)return {};
    const Terrain& t=a.ground;
    auto next=std::make_shared<std::vector<LandPtr>>();
    int width=(t.n-2)/pageSide+1;
    float side=pageSide*t.step();
    auto centre=[&](int c){return int(std::floor(((c+.5)*cellSize+t.span*.5)/side));};
    int startX=0,startZ=0;
    if(t.endless){
        int radius=landing?1:t.rings;
        width=2*radius+1;
        startX=centre(cx)-radius;startZ=centre(cz)-radius;
    }
    std::map<std::pair<int,int>,LandPtr> resident;
    if(old)for(auto& p:*old)if(p)resident.emplace(std::pair{p->x,p->z},p);
    next->reserve(width*width);
    auto distance=[&](int cell,int page){
        double position=(cell+.5)*cellSize+t.span*.5;
        double start=double(page)*side;
        return float(position-std::clamp(position,start,start+side));
    };
    for(int z=startZ;z<startZ+width;++z)for(int x=startX;x<startX+width;++x){
        float d=std::hypot(distance(cx,x),distance(cz,z));
        int level=d<a.range?0:d<2.4f*a.range?1:2;
        // Arbitrary image imports may have a partial last strip.
        if(!t.endless&&((x+1)*pageSide>=t.n||(z+1)*pageSide>=t.n))level=0;
        auto it=resident.find({x,z});
        if(it!=resident.end()&&it->second->level==level)next->push_back(it->second);
        else next->push_back(triangulate(t,x,z,level,a.settings.lake,offset));
    }
    return next;
}
TerrainView cleanLand(const Terrain& t,const Terrain* previous,TerrainView pages){
    if(!pages||!previous||!previous->valid()||t.n!=previous->n||t.span!=previous->span)return {};
    if(t.endless!=previous->endless||t.wildSeed!=previous->wildSeed||t.relief!=previous->relief||
       t.trailPins!=previous->trailPins||t.trailWidth!=previous->trailWidth)return {};
    bool coreChanged=t.heights!=previous->heights||t.paint!=previous->paint;
    bool edits=t.endless&&t.patches.data!=previous->patches.data;
    if(!coreChanged&&!edits)return pages;
    auto keep=std::make_shared<std::vector<LandPtr>>(*pages);
    for(auto& page:*keep)if(page){
        // Include a one-sample halo: central differences cross page edges.
        int u=page->x*pageSide,v=page->z*pageSide;
        if(edits&&(u<=0||v<=0||u+pageSide>=t.n-1||v+pageSide>=t.n-1)){
            // Compare only vertices inside this tile and its normal halo.
            auto changed=[&](const WildLayer& a,const WildLayer& b){
                if(!a.data)return false;
                auto it=a.data->lower_bound({u-1,-2000001});
                for(;it!=a.data->end()&&it->first.first<=u+pageSide+1;++it){
                    auto [x,z]=it->first;
                    if(z<v-1||z>v+pageSide+1)continue;
                    auto* old=b.find(x,z);
                    if(!old||*old!=it->second)return true;
                }
                return false;
            };
            if(changed(t.patches,previous->patches)||changed(previous->patches,t.patches)){
                page.reset();continue;
            }
        }
        if(!coreChanged)continue;
        if(t.endless&&(u<=0||v<=0||u+pageSide>=t.n-1||v+pageSide>=t.n-1)){
            // Procedural slopes inherit the nearest hand-painted boundary.
            page.reset();continue;
        }
        int x0=std::max(0,u-1),x1=std::min(t.n,u+pageSide+2);
        int z0=std::max(0,v-1),z1=std::min(t.n,v+pageSide+2);
        for(int z=z0;z<z1;z++){
            int i=z*t.n+x0,j=z*t.n+x1;
            if(!std::equal(t.heights.begin()+i,t.heights.begin()+j,previous->heights.begin()+i)||
               !std::equal(t.paint.begin()+i,t.paint.begin()+j,previous->paint.begin()+i)){
                page.reset();break;
            }
        }
    }
    return keep;
}
void recordLand(StreamProfile& stats,const TerrainView& old,const TerrainView& view){
    stats.levels={};stats.terrainBytes=0;
    std::set<const TerrainPage*> resident;
    if(old)for(auto& p:*old)resident.insert(p.get());
    unsigned kept=0;
    if(view)for(size_t i=0;i<view->size();++i){
        auto& p=(*view)[i];
        ++stats.levels[p->level];
        stats.terrainBytes+=p->vertices.size()*sizeof(LandVertex)+(p->indices.size()+p->water.size())*sizeof(unsigned);
        if(resident.contains(p.get()))++kept;
        else ++stats.terrainIn;
    }
    stats.terrainReused+=kept;
    if(old)stats.terrainOut+=unsigned(old->size())-kept;
}
