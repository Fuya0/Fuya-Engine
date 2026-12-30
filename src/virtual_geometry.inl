// A fixed-size vertex pool stores only the working set of fine triangles.
// A missing page always has a drawable coarse substitute. Only base-pass
// clusters use this cache; cascaded shadows use the pinned coarse mesh.
struct ClusterCache {
    static constexpr UINT slots=384,transfer=24,stride=sizeof(GltfVertex);
    static constexpr UINT extent=ClusterMesh::capacity;
    struct Tile {
        std::weak_ptr<ClusterMesh> owner;
        UINT group{},age{};
    };
    struct Hit {
        Mesh* mesh{};
        UINT cluster{},instance{};
        bool detail{};
    };
    struct Request {ClusterMesh* model;UINT index;float priority;};
    std::array<Tile,slots> pool;
    std::vector<Hit> hits;
    std::vector<Request> wants;
    ComPtr<ID3D11Buffer> buffer;
    UINT serial{},visible{},culled{},resident{},uploads{},fallbacks{},bytes{};
    // Compile visible pages to at most two draws per instance/material.
    // A camera that stays within the same visible set reuses the immutable
    // stream of vertex offsets. No per-frame gather of vertex payloads.
    ComPtr<ID3D11Buffer> order;
    std::vector<ClusterDraw> layout,batches;
    std::vector<UINT> indices;
    UINT allocation{};
    bool indexed{};
    void compact(ID3D11Device* device,ID3D11DeviceContext* gpu,const DrawList& list){
        indexed=false;
        UINT used=0,total=0;
        for(auto* m:list.batches)if(m->clusters){
            total+=UINT(m->runs.size());
            for(auto& r:m->runs){
                used+=r.count;
                if(used>2*1024*1024)return; // Bounded scratch; keep direct draws above the limit.
            }
        }
        if(!used)return;
        indexed=true;
        bool dirty=layout.size()!=total;
        if(dirty)layout.resize(total);
        UINT slot=0,at=0;
        for(auto* mesh:list.batches)if(mesh->clusters){
            auto& runs=mesh->runs;
            batches.clear();
            size_t pos=0;
            while(pos<runs.size()){
                UINT instance=runs[pos].instance;
                UINT section=runs[pos].sectionOffset;
                UINT end=mesh->vertices;
                if(!mesh->sections.empty()){
                    auto it=std::upper_bound(mesh->sections.begin(),mesh->sections.end(),section,
                         [](UINT v,const Section& s){return v<s.first;});
                    if(it!=mesh->sections.end())end=it->first;
                }
                size_t next=pos+1;
                while(next<runs.size()&&runs[next].instance==instance&&runs[next].sectionOffset<end)++next;
                for(bool fine:{true,false}){
                    UINT begin=at;
                    for(size_t j=pos;j<next;++j)if(runs[j].fine==fine){
                        auto& r=runs[j];
                        if(layout[slot]!=r){layout[slot]=r;dirty=true;}
                        ++slot;at+=r.count;
                    }
                    if(at!=begin)batches.push_back({begin,at-begin,instance,section,fine});
                }
                pos=next;
            }
            batches.swap(runs);
        }
        if(!dirty)return;
        if(allocation<used){
            D3D11_BUFFER_DESC d{};
            allocation=((used+16383u)/16384u)*16384u;
            d.ByteWidth=allocation*4;d.BindFlags=D3D11_BIND_INDEX_BUFFER;
            check(device->CreateBuffer(&d,nullptr,order.ReleaseAndGetAddressOf()),"Create virtual index cache");
        }
        indices.resize(used);auto dst=indices.data();
        for(auto& r:layout)for(UINT j=0;j<r.count;++j)*dst++=r.first+j;
        D3D11_BOX region{0,0,0,used*4,1,1};
        gpu->UpdateSubresource(order.Get(),0,&region,indices.data(),0,0);bytes+=used*4;
    }
    void reset(){
        visible=culled=resident=uploads=fallbacks=bytes=0;
        hits.clear();wants.clear();++serial;
    }
    static XMMATRIX matrix(const Instance& i){
        return XMMatrixTranspose(XMMATRIX(XMLoadFloat4(&i.x),XMLoadFloat4(&i.y),XMLoadFloat4(&i.z),XMVectorSet(0,0,0,1)));
    }
    void stage(ID3D11Device* device,ID3D11DeviceContext* gpu,const DrawList& list,const Camera& camera,
               UINT height,bool enabled){
        reset();
        // A different viewport can disable virtual geometry while another
        // viewport still owns live cluster slots. Reclaim the backing buffers
        // only after the last owner retires, and drop the matching index layout.
        if(buffer&&std::none_of(pool.begin(),pool.end(),[](const Tile& tile){return !tile.owner.expired();})){
            buffer.Reset();order.Reset();pool={};indexed=false;allocation=0;
            std::vector<ClusterDraw>().swap(layout);
            std::vector<ClusterDraw>().swap(batches);
            std::vector<UINT>().swap(indices);
        }
        if(!enabled)return;
        auto up=camera.upRay;
        const float focal=height*.5f/std::max(.03f,std::sqrt(up.x*up.x+up.y*up.y+up.z*up.z));
        for(auto* mesh:list.batches)if(mesh->clusters){
            auto& model=*mesh->clusters;
            UINT first=mesh->start+UINT(mesh->shadows.size());
            auto collect=[&](const Instance& i){
                XMMATRIX world=matrix(i);
                auto size=[](XMFLOAT4 p){return p.x*p.x+p.y*p.y+p.z*p.z;};
                float scale=std::sqrt(std::max({size(i.x),size(i.y),size(i.z)}));
                for(UINT k=0;k<model.clusters.size();++k){
                    auto& g=model.clusters[k];
                    auto b=g.bounds.transformed(world);
                    // Wind deformation is not included in static bounds.
                    if(!(i.base&0x40000000u)&&!list.eyeFrustum.sees(b)){++culled;continue;}
                    auto axis=[](float eye,float a,float z){return eye-std::clamp(eye,a,z);};
                    V3 delta{axis(camera.eyeTime.x,b.lo.x,b.hi.x),axis(camera.eyeTime.y,b.lo.y,b.hi.y),axis(camera.eyeTime.z,b.lo.z,b.hi.z)};
                    float distance=std::sqrt(ClusterMesh::scalar(delta,delta));
                    float error=focal*scale*g.error/std::max(.08f,distance);
                    bool need=error>(g.slot==ClusterMesh::absent?1.4f:1.1f);
                    if(need){
                        if(!g.priority)wants.push_back({&model,k,error});
                        g.priority=std::max(error,g.priority);
                    }
                    hits.push_back({mesh,k,first,need});++visible;
                }
                ++first;
            };
            for(auto& i:mesh->batch)collect(i);
            for(auto& i:mesh->colors)collect(i);
        }
        if(!wants.empty()&&!buffer){
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth=slots*extent*stride;desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
            check(device->CreateBuffer(&desc,nullptr,&buffer),"Create virtual geometry cache");
        }
        for(auto& item:wants){
            auto& g=item.model->clusters[item.index];
            item.priority=g.priority;g.priority=0;
        }
        std::stable_sort(wants.begin(),wants.end(),[](const auto& a,const auto& b){return a.priority>b.priority;});
        if(wants.size()>slots)wants.resize(slots);
        for(auto& item:wants){
            auto slot=item.model->clusters[item.index].slot;
            if(slot!=ClusterMesh::absent)pool[slot].age=serial;
        }
        // Preserve locality within spatially ordered runs of misses.
        std::vector<Request*> load;
        for(auto& item:wants)if(item.model->clusters[item.index].slot==ClusterMesh::absent){
            load.push_back(&item);if(load.size()>=transfer)break;
        }
        std::sort(load.begin(),load.end(),[](const Request* a,const Request* b){
            if(a->model!=b->model)return std::less<ClusterMesh*>{}(a->model,b->model);
            return a->index<b->index;
        });
        for(auto* request:load){
            UINT at=0;
            for(UINT i=1;i<slots;++i)if(pool[i].age<pool[at].age)at=i;
            auto& tile=pool[at];
            if(auto old=tile.owner.lock())old->clusters[tile.group].slot=ClusterMesh::absent;
            auto& m=*request->model;
            auto& g=m.clusters[request->index];
            g.slot=at;
            tile={m.weak_from_this(),request->index,serial};
            UINT begin=at*extent*stride;
            D3D11_BOX region{begin,0,0,begin+g.size*stride,1,1};
            gpu->UpdateSubresource(buffer.Get(),0,&region,m.source.data()+g.offset,0,0);
            bytes+=g.size*stride;++uploads;
        }
        for(auto& t:pool)if(!t.owner.expired())++resident;
        for(auto hit:hits){
            auto& g=hit.mesh->clusters->clusters[hit.cluster];
            bool fine=hit.detail&&g.slot!=ClusterMesh::absent;
            if(hit.detail&&!fine)++fallbacks;
            hit.mesh->runs.push_back({fine?g.slot*extent:g.fallback,fine?g.size:g.length,hit.instance,g.fallback,fine});
        }
        compact(device,gpu,list);
    }
    void draw(ID3D11DeviceContext* dc,Mesh& m,const Section& section,UINT& draws,UINT& triangles){
        UINT start=section.first,end=section.count?start+section.count:m.vertices;
        UINT count{},first{},index{};
        int stream=-1;
        if(indexed)dc->IASetIndexBuffer(order.Get(),DXGI_FORMAT_R32_UINT,0);
        auto emit=[&](){
            if(count){
                if(indexed)dc->DrawIndexedInstanced(count,1,first,0,index);
                else dc->DrawInstanced(count,1,first,index);
                triangles+=count/3;++draws;count=0;
            }
        };
        for(auto& r:m.runs)if(r.sectionOffset>=start&&r.sectionOffset<end){
            if(stream!=int(r.fine)||r.instance!=index||r.first!=first+count)emit();
            if(stream!=int(r.fine)){
                stream=int(r.fine);
                ID3D11Buffer* vb=r.fine?buffer.Get():m.geometry.Get();
                UINT zero=0;
                dc->IASetVertexBuffers(0,1,&vb,&stride,&zero);
            }
            if(!count){first=r.first;index=r.instance;}
            count+=r.count;
        }
        emit();
    }
};
