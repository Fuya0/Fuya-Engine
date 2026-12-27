// Part of regions.inl. Positions, slopes and masks at shared edges are always
// sampled on the original lattice even when the neighbouring page is coarser.
constexpr int pageSide=32;
using LandPtr=std::shared_ptr<const TerrainPage>;
LandPtr triangulate(const Terrain& t,int x,int z,int level,bool lake){
    auto page=std::make_shared<TerrainPage>();
    page->x=x;page->z=z;page->level=level;
    int left=x*pageSide,top=z*pageSide;
    int right=std::min(t.n-1,left+pageSide),bottom=std::min(t.n-1,top+pageSide);
    const int stride=1<<level;
    std::array<int,(pageSide+1)*(pageSide+1)> lookup;
    lookup.fill(-1);
    auto vertex=[&](int i)->unsigned{
        int u=i%t.n,v=i/t.n;
        auto& slot=lookup[(v-top)*(pageSide+1)+u-left];
        if(slot>=0)return unsigned(slot);
        slot=int(page->vertices.size());
        auto dx=t.point(std::min(u+1,t.n-1),v)-t.point(std::max(0,u-1),v);
        auto dz=t.point(u,std::min(v+1,t.n-1))-t.point(u,std::max(0,v-1));
        V3 n{-dx.y/dx.x,1,-dz.y/dz.z};
        n=n*(1.f/std::sqrt(n.x*n.x+1+n.z*n.z));
        page->vertices.push_back({t.point(u,v),n,t.paint[i]/255.f});
        return unsigned(slot);
    };
    auto tri=[&](int a,int b,int c){
        bool wet=lake&&std::min({t.heights[a],t.heights[b],t.heights[c]})<=.5f;
        for(int i:{a,b,c}){
            auto k=vertex(i);
            page->indices.push_back(k);
            if(wet)page->water.push_back(k);
        }
    };
    for(int v=top;v<bottom;v+=stride)for(int u=left;u<right;u+=stride){
        int i=v*t.n+u,d=stride*t.n;
        if(!level||(u>left&&v>top&&u+stride<right&&v+stride<bottom)){
            tri(i,i+d,i+stride);tri(i+stride,i+d,i+d+stride);
        }else{
            int centre=i+(d+stride)/2;
            auto fan=[&](int start,int step,bool boundary){
                int inc=boundary?1:stride;
                for(int k=0;k<stride;k+=inc)tri(centre,start+k*step,start+(k+inc)*step);
            };
            fan(i,t.n,u==left);fan(i+d,1,v+stride==bottom);
            fan(i+d+stride,-t.n,u+stride==right);fan(i+stride,-1,v==top);
        }
    }
    return page;
}
TerrainView makeLand(const Atlas& a,int cx,int cz,const TerrainView& old){
    if(!a.paging)return {};
    const Terrain& t=a.ground;
    auto next=std::make_shared<std::vector<LandPtr>>();
    int width=(t.n-2)/pageSide+1;
    next->reserve(width*width);
    float side=pageSide*t.step();
    auto distance=[&](int cell,int page){
        float position=(cell+.5f)*cellSize+t.span*.5f;
        return position-std::clamp(position,page*side,(page+1)*side);
    };
    for(int z=0;z<width;++z)for(int x=0;x<width;++x){
        float d=std::hypot(distance(cx,x),distance(cz,z));
        int level=d<a.range?0:d<2.4f*a.range?1:2;
        // Arbitrary image imports may have a partial last strip.
        if((x+1)*pageSide>=t.n||(z+1)*pageSide>=t.n)level=0;
        auto k=next->size();
        if(old&&k<old->size()&&(*old)[k]&&(*old)[k]->level==level)next->push_back((*old)[k]);
        else next->push_back(triangulate(t,x,z,level,a.settings.lake));
    }
    return next;
}
TerrainView cleanLand(const Terrain& t,const Terrain* previous,TerrainView pages){
    if(!pages||!previous||!previous->valid()||t.n!=previous->n||t.span!=previous->span)return {};
    if(t.heights==previous->heights&&t.paint==previous->paint)return pages;
    auto keep=std::make_shared<std::vector<LandPtr>>(*pages);
    for(auto& page:*keep)if(page){
        // Include a one-sample halo: central differences cross page edges.
        int u=page->x*pageSide,v=page->z*pageSide;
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
    unsigned kept=0;
    if(view)for(size_t i=0;i<view->size();++i){
        auto& p=(*view)[i];
        ++stats.levels[p->level];
        stats.terrainBytes+=p->vertices.size()*sizeof(LandVertex)+(p->indices.size()+p->water.size())*sizeof(unsigned);
        if(old&&i<old->size()&&p==(*old)[i])++kept;
        else ++stats.terrainIn;
    }
    stats.terrainReused+=kept;
    if(old)stats.terrainOut+=unsigned(old->size())-kept;
}
