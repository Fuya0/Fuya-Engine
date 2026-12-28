// A static model has pinned coarse geometry and independently addressable
// full-detail clusters. Changes in resolution must not move a shared edge.
struct ClusterMesh : std::enable_shared_from_this<ClusterMesh> {
    static float scalar(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
    static constexpr UINT capacity=512*3;
    static constexpr UINT absent=UINT(-1);
    struct Cluster{
        Bounds bounds;
        UINT offset{},size{},fallback{},length{},slot{absent};
        float error{},priority{};
    };
    std::vector<Cluster> clusters;
    std::vector<GltfVertex> source;
    std::vector<std::pair<unsigned,unsigned>> ranges;

    // Split by longest axis at each median, retaining exact material ranges.
    // Morton order alone cannot guarantee compact clusters for thin meshes.
    void split(std::vector<UINT>& tris,const std::vector<GltfVertex>& vertices,UINT lo,UINT hi){
        if(hi==lo)return;
        if((hi-lo)*3>capacity){
            Bounds box;
            for(UINT i=lo;i<hi;++i)box.include(vertices[tris[i]].pos);
            V3 span=box.hi-box.lo;
            auto axis=[&](V3 p){
                return span.x>span.y&&span.x>span.z?p.x:span.y>span.z?p.y:p.z;
            };
            auto centre=[&](UINT i){return axis(vertices[i].pos+vertices[i+1].pos+vertices[i+2].pos);};
            UINT mid=lo+(hi-lo)/2;
            std::nth_element(tris.begin()+lo,tris.begin()+mid,tris.begin()+hi,[&](UINT a,UINT b){
                float x=centre(a),y=centre(b);return x==y?a<b:x<y;
            });
            split(tris,vertices,lo,mid);split(tris,vertices,mid,hi);
            return;
        }
        auto& group=clusters.emplace_back();
        group.offset=UINT(source.size());group.size=(hi-lo)*3;
        for(UINT i=lo;i<hi;++i)for(UINT k=0;k<3;++k){
            const auto& v=vertices[tris[i]+k];
            group.bounds.include(v.pos);source.push_back(v);
        }
    }
    void build(const std::vector<GltfVertex>& vertices,const std::vector<studio::GltfPart>& parts,
               std::vector<GltfVertex>& fallback){
        std::vector<UINT> triangles(vertices.size()/3);
        for(UINT i=0;i<triangles.size();++i)triangles[i]=i*3;
        source.reserve(vertices.size());
        if(parts.empty())split(triangles,vertices,0,UINT(triangles.size()));
        else for(auto& p:parts)split(triangles,vertices,p.first/3,(p.first+p.count)/3);

        // Lock all shared positions across clusters, including material seams.
        // Lock UV and hard-normal splits even within a single cluster.
        struct Owner {UINT cluster{},vertex{};};
        std::vector<Owner> sorted;sorted.reserve(source.size());
        for(UINT k=0;k<clusters.size();++k){
            auto& g=clusters[k];
            for(UINT i=0;i<g.size;++i)sorted.push_back({k,g.offset+i});
        }
        std::sort(sorted.begin(),sorted.end(),[&](Owner a,Owner b){
            auto x=source[a.vertex].pos,y=source[b.vertex].pos;
            return x.x!=y.x?x.x<y.x:x.y!=y.y?x.y<y.y:x.z<y.z;
        });
        std::vector<BYTE> locked(source.size());
        for(size_t i=0;i<sorted.size();){
            size_t j=i+1;
            const auto& first=source[sorted[i].vertex];
            bool border=false;
            for(;j<sorted.size();++j){
                const auto& v=source[sorted[j].vertex];
                if(v.pos!=first.pos)break;
                border|=sorted[i].cluster!=sorted[j].cluster||v.u!=first.u||v.v!=first.v||
                    scalar(v.normal,first.normal)<.8f;
            }
            if(border)for(size_t k=i;k<j;++k)locked[sorted[k].vertex]=1;
            i=j;
        }
        fallback.reserve(source.size()/2);
        size_t section=0;UINT start=0;
        for(auto& g:clusters){
            g.fallback=UINT(fallback.size());
            V3 span=g.bounds.hi-g.bounds.lo;
            auto scale=6.f/std::max({span.x,span.y,span.z,1.e-8f});
            std::array<UINT,343> representative{};
            float maximum=0;
            for(UINT i=g.offset;i<g.offset+g.size;i+=3){
                GltfVertex corners[3];
                for(UINT k=0;k<3;++k){
                    const auto& src=source[i+k];
                    corners[k]=src;
                    if(!locked[i+k]){
                        auto p=(src.pos-g.bounds.lo)*scale;
                        auto cell=[](float a){return std::clamp(int(a+.5f),0,6);};
                        auto& key=representative[cell(p.x)+7*cell(p.y)+49*cell(p.z)];
                        if(!key)key=i+k+1;
                        auto& dst=source[key-1];
                        // Preserve chart discontinuities. A cluster can span
                        // many disconnected pieces in a scanned model.
                        if(scalar(dst.normal,src.normal)>.72f&&
                           std::abs(dst.u-src.u)<.12f&&std::abs(dst.v-src.v)<.12f){
                            V3 diff=dst.pos-src.pos;
                            maximum=std::max(maximum,scalar(diff,diff));
                            corners[k]=dst;
                        }
                    }
                }
                if(corners[0].pos==corners[1].pos||corners[0].pos==corners[2].pos||corners[1].pos==corners[2].pos)continue;
                fallback.insert(fallback.end(),corners,corners+3);
            }
            if(fallback.size()==g.fallback||fallback.size()-g.fallback>=g.size){
                fallback.resize(g.fallback);
                fallback.insert(fallback.end(),source.begin()+g.offset,source.begin()+g.offset+g.size);
                maximum=0;
            }
            g.error=std::sqrt(maximum);g.length=UINT(fallback.size())-g.fallback;
            if(section<parts.size()&&g.offset+g.size==parts[section].first+parts[section].count){
                ranges.emplace_back(start,UINT(fallback.size())-start);start=UINT(fallback.size());++section;
            }
        }
    }
};
struct ClusterDraw {
    UINT first{},count{},instance{},sectionOffset{};
    bool fine{};
    bool operator==(const ClusterDraw&)const=default;
};
