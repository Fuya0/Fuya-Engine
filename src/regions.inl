// CPU-only pages. Static world data is immutable; only a completed generation
// is published, and only on the rendering thread. Physics never waits for it.
namespace {
using Props=std::vector<Object3D>;
using Page=std::shared_ptr<const Props>;
using Cell=std::pair<int,int>;
using Cells=std::map<Cell,Page>;
constexpr float cellSize=32.f;
int cellAt(double coordinate){
    return int(std::floor(std::clamp(coordinate,-1.e8,1.e8)/cellSize));
}
unsigned cellKey(int x,int z){
    if(x>=-64&&x<64&&z>=-64&&z<64)return unsigned((z+64)*256+x+64);
    return wild::mix(unsigned(x),unsigned(z),12347);
}
struct Atlas {
    Terrain ground;
    Frontier settings;
    std::map<Cell,Props> authored;
    std::map<std::string,Asset> files;
    std::vector<V3> clearings;
    int edge{};
    bool paging{},relative{};
    float range{};
    explicit Atlas(const Space& s):ground(s.terrain),settings(s.frontier),edge(int(std::ceil(ground.span/(2*cellSize)))){
        if(ground.endless)edge=4000000;
        relative=s.coordinates.enabled;
        paging=s.paging;range=float(s.pageRange);
        for(auto& o:s.objects){
            if(o.streamed&&o.role==Role3D::Decor&&o.visible)
                authored[{index(o.pos.x),index(o.pos.z)}].push_back(o);
            if(o.role==Role3D::Player||o.role==Role3D::Pickup||o.role==Role3D::Exit||o.role==Role3D::Beacon)
                clearings.push_back(o.pos);
        }
    }
    int index(double x) const{return std::clamp(cellAt(x),-edge,edge-1);}
    Props scatter(int cx,int cz) const{
        unsigned rng=unsigned(cellKey(cx,cz))*2654435761u+unsigned(settings.seed)*9973u;
        auto noise=[&](){rng=rng*1664525u+1013904223u;return float(rng>>8)/16777216.f;};
        Props props;
        constexpr unsigned pine[]{0x1c6056,0x207563,0x44985e,0x91b94a};
        constexpr unsigned ember[]{0x983e30,0xc25630,0xe68129,0xf5b542};
        constexpr unsigned mist[]{0x294769,0x246884,0x4595a3,0x75c0bb};
        // The authored layer has its own candidate stream. A brush stroke must
        // never reroll trees outside the stamp, even within the same cell.
        bool painted=(!ground.foliage.empty()&&ground.foliage.size()==ground.heights.size());
        bool extended=ground.endless&&ground.patches.size()>0;
        unsigned detailSeed=rng^0x9581918bu;
        for(int i=0;i<settings.density+((painted||extended)?48:0);++i){
            bool extra=i>=settings.density;
            if(extra)rng=detailSeed+unsigned(i-settings.density)*2246822519u;
            float dx=noise(),dz=noise();
            double x=relative?(double(cx)+dx)*cellSize:(cx+dx)*cellSize;
            double z=relative?(double(cz)+dz)*cellSize:(cz+dz)*cellSize;
            bool outside=std::max(std::abs(x),std::abs(z))>=ground.span*.5f;
            if(outside&&!ground.endless)continue;
            if(extra&&!(outside?extended:painted))continue;
            float y=ground.elevation(x,z);
            if(settings.lake&&y<.17f)continue;
            int ix=int(std::round((x+ground.span*.5f)/ground.step()));
            int iz=int(std::round((z+ground.span*.5f)/ground.step()));
            int vertex=std::clamp(iz,0,ground.n-1)*ground.n+std::clamp(ix,0,ground.n-1);
            unsigned mask=painted&&!outside?ground.foliage[vertex]:0;
            if(outside&&extended)if(auto* patch=ground.patches.find(ix,iz))mask=patch->flora;
            if(ground.trail(ix,iz)>38)continue;
            if(extra&&(mask<16||noise()*16>=(mask&15)+1))continue;
            if(std::any_of(clearings.begin(),clearings.end(),[&](V3 p){return (x-p.x)*(x-p.x)+(z-p.z)*(z-p.z)<20;}))continue;
            size_t checkpoint=props.size();
            float yaw=noise()*360,seed=noise();
            if(extra)seed=mask>=64?1.f:0.f;
            auto prop=[&](Mesh3D shape,V3 size,float shift,unsigned color)->Object3D&{
                auto& o=props.emplace_back();
                o.id=-int(cellKey(cx,cz)&0x3fffffu)*512-int(props.size());o.shape=shape;o.pos={relative?dx*cellSize:float(x),y+shift,relative?dz*cellSize:float(z)};
                o.size=size;o.color=color;o.rotation.y=yaw;
                return o;
            };
            if(seed<.42f){
                float h=3.5f+noise()*5.2f,width=h*(.55f+noise()*.21f);
                auto* colors=extra?(mask<32?pine:mask<48?ember:mist):
                    outside?(wild::noise(x/95.f,z/95.f,ground.wildSeed)>.14f?ember:y>23?mist:pine):
                    x<-44?ember:z>64?mist:pine;
                int k=int(noise()*3);
                prop(Mesh3D::Cylinder,{h*.078f,.49f*h,h*.078f},.15f*h,0x714331);
                auto& crown=prop(settings.canopy.empty()?Mesh3D::Pyramid:Mesh3D::Model,
                    {width,.83f*h,width},.57f*h,colors[k]);
                crown.mesh=settings.canopy;
                if(h>5.2f){
                    auto& top=prop(settings.canopy.empty()?Mesh3D::Pyramid:Mesh3D::Model,
                        {width*.72f,.57f*h,width*.72f},.82f*h,colors[k+1]);
                    top.mesh=settings.canopy;top.rotation.y+=38;
                }
            }else if(seed<.70f){
                float w=.63f+noise()*2.16f;
                auto& rock=prop(Mesh3D::Crystal,{w,w*.85f,w*.76f},w*.074f,noise()>.5f?0x76808a:0x858e90);
                rock.rotation.x=48;rock.rotation.z=noise()*62;
            }else{
                float h=.3f+noise()*.56f;
                auto& bud=prop(Mesh3D::Crystal,{.32f,h,.25f},.4f*h,noise()<.5f?0xffb057:0x79f3db);
                bud.rotation.z=noise()*35;bud.glow=.38f;
            }
            if(!extra&&mask)props.resize(checkpoint);
        }
        return props;
    }
};
#include "terrain_pages.inl"
struct Region {
    V3 offset{};
    TerrainView pages;
    int x{},z{};
    Cells cells;
    Page flat;
    Names needed;
    Batch imports;
    unsigned added{},removed{};
};
using Sizes=std::map<std::string,std::size_t>;
Region buildRegion(const Atlas& atlas,int x,int z,const Cells& previous,const Sizes& have,const TerrainView& oldPages={},V3 offset={}){
    Region next;next.x=x;next.z=z;next.offset=offset;
    next.pages=makeLand(atlas,x,z,oldPages,false,offset);
    const int r=atlas.settings.radius;
    auto draw=std::make_shared<Props>();
    for(int j=std::max(-atlas.edge,z-r);j<=std::min(atlas.edge-1,z+r);++j)
    for(int i=std::max(-atlas.edge,x-r);i<=std::min(atlas.edge-1,x+r);++i){
        Cell k{i,j};
        auto& page=next.cells[k];
        if(auto it=previous.find(k);it!=previous.end())page=it->second;
        else{
            auto items=atlas.scatter(i,j);
            if(auto authored=atlas.authored.find(k);authored!=atlas.authored.end())
                items.insert(items.end(),authored->second.begin(),authored->second.end());
            page=std::make_shared<Props>(std::move(items));++next.added;
        }
        for(const auto& o:*page)if(o.id>0)
            for(auto* name:{&o.mesh,&o.body.source,&o.albedoMap,&o.normalMap,&o.metalRoughMap,&o.aoMap,&o.emissiveMap})
                if(!name->empty()&&atlas.files.contains(*name))next.needed.insert(*name);
        size_t begin=draw->size();
        draw->insert(draw->end(),page->begin(),page->end());
        if(atlas.relative){
            V3 base{float(double(i)*cellSize-offset.x),0,float(double(j)*cellSize-offset.z)};
            for(size_t n=begin;n<draw->size();++n){
                auto& o=(*draw)[n];
                o.pos=o.id<0?o.pos+base:o.pos-offset;
            }
        }
    }
    next.removed=unsigned(previous.size())+next.added-unsigned(next.cells.size());
    next.flat=std::move(draw);
    auto left=pixelBudget;
    for(const auto& [key,size]:have)if(!atlas.files.contains(key)||next.needed.contains(key)){
        if(size>left)throw std::runtime_error("分区图像超过解码预算");
        left-=size;
    }
    for(const auto& name:next.needed)if(!have.contains(name)){
        auto asset=atlas.files.at(name);
        prepareStreamAsset(asset,left);
        next.imports.push_back(std::move(asset));
    }
    return next;
}
struct RegionStream {
    std::shared_ptr<Atlas> atlas;
    Region current;
    TerrainView landing;
    std::future<Region> task;
    RegionStream(const Project& p,const Space& s,const Names& base):atlas(std::make_shared<Atlas>(s)){
        for(auto& [key,items]:atlas->authored)for(auto& o:items)
            for(auto* name:{&o.mesh,&o.body.source,&o.albedoMap,&o.normalMap,&o.metalRoughMap,&o.aoMap,&o.emissiveMap})
                if(!name->empty()&&!base.contains(*name)&&!atlas->files.contains(*name))
                    atlas->files.emplace(*name,snapshot(p,*name));
    }
    void publish(Region result,Batch& batch,StreamProfile& stats){
        auto dropped=std::erase_if(batch,[&](const Asset& a){return atlas->files.contains(a.name)&&!result.needed.contains(a.name);});
        stats.cellDrops+=unsigned(dropped);stats.evicted+=unsigned(dropped);
        stats.cellImports+=unsigned(result.imports.size());
        for(auto& a:result.imports)batch.emplace_back(std::move(a));
        result.imports.clear();
        stats.residentCount=unsigned(batch.size());stats.decodedBytes=stats.residentBytes=0;
        for(auto& a:batch){
            stats.residentBytes+=sizeOf(a);
            if(a.decoded)stats.decodedBytes+=a.decoded->rgba.size();
        }
        stats.built+=result.added;stats.retired+=result.removed;
        stats.cells=int(result.cells.size());stats.instances=int(result.flat->size());
        stats.cellX=result.x;stats.cellZ=result.z;
        recordLand(stats,current.pages,result.pages);
        current=std::move(result);
    }
    // Immutable pages can still be referenced by another rendering view or
    // an outstanding job. Publish a translated snapshot exactly once per shift.
    void relocate(Region& view,V3 offset){
        if(view.offset==offset)return;
        V3 delta=offset-view.offset;view.offset=offset;
        if(view.flat){
            auto moved=std::make_shared<Props>(*view.flat);
            for(auto& o:*moved)o.pos=o.pos-delta;
            view.flat=std::move(moved);
        }
        if(view.pages){
            auto moved=std::make_shared<std::vector<LandPtr>>();
            moved->reserve(view.pages->size());
            for(auto& src:*view.pages){
                auto page=std::make_shared<TerrainPage>(*src);
                for(auto& v:page->vertices)v.pos=v.pos-delta;
                moved->push_back(std::move(page));
            }
            view.pages=std::move(moved);
        }
    }
    void update(V3 focus,const Space& live,Batch& batch,StreamProfile& stats){
        V3 offset{float(live.terrain.offsetX),0,float(live.terrain.offsetZ)};
        int x=atlas->index(live.terrain.offsetX+focus.x),z=atlas->index(live.terrain.offsetZ+focus.z);
        if(current.offset!=offset){landing.reset();relocate(current,offset);}
        if(task.valid()&&task.wait_for(std::chrono::seconds(0))==std::future_status::ready){
            auto result=task.get();
            // Teleports, restoring a save and rapid reversals may obsolete a job.
            bool local=atlas->ground.endless&&std::max(std::abs(result.x-x),std::abs(result.z-z))<=1;
            if(local||(result.x==x&&result.z==z)){
                relocate(result,offset);publish(std::move(result),batch,stats);
            }
        }
        // Wait for the asynchronous decoration/texture batch on a small
        // resident patch, including the very first frame after a distant load.
        if(atlas->ground.endless&&atlas->paging){
            const auto& field=atlas->ground;
            auto index=[&](int cell){
                return int(std::floor(((cell+.5)*cellSize+field.span*.5)/(pageSide*field.step())));
            };
            int u=index(x),v=index(z);
            auto covers=[&](const TerrainView& view){
                return view&&!view->empty()&&u>=view->front()->x&&v>=view->front()->z&&
                       u<=view->back()->x&&v<=view->back()->z;
            };
            if(covers(current.pages))landing.reset();
            else if(!covers(landing))landing=makeLand(*atlas,x,z,{},true,offset);
        }
        if(!task.valid()&&(!current.flat||x!=current.x||z!=current.z)){
            Sizes have;
            for(auto& a:batch)have.emplace(a.name,a.decoded?a.decoded->rgba.size():0);
            auto work=[data=atlas,x,z,offset,old=current.cells,pages=landing?landing:current.pages,have=std::move(have)](){
                return buildRegion(*data,x,z,old,have,pages,offset);
            };
            try{task=std::async(std::launch::async,work);}
            catch(const std::system_error&){publish(work(),batch,stats);}
        }
        stats.streaming=task.valid();
        live.scenery=landing?nullptr:current.flat;
        live.pages=landing?landing:current.pages;
    }
};
} // namespace

void previewRegion(Space& space,V3 focus){
    previewRegion(space,focus,nullptr,false);
}
void previewRegion(Space& space,V3 focus,const Terrain* previous,bool previousLake){
    if(!space.frontier.enabled||!space.terrain.valid()){space.scenery.reset();space.pages.reset();return;}
    Atlas a(space);
    // Authored decoration is already in the editor's selectable object list.
    a.authored.clear();
    auto clean=previousLake==space.frontier.lake&&space.paging?
        cleanLand(space.terrain,previous,space.pages):TerrainView{};
    auto view=buildRegion(a,a.index(focus.x),a.index(focus.z),{},{},clean);
    space.scenery=std::move(view.flat);space.pages=std::move(view.pages);
}
