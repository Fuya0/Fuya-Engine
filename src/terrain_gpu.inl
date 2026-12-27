// CPU pages are immutable. Identity stays valid because each resident entry
// owns the exact page until the last viewport using it relinquishes its view.
class TerrainGPU {
    struct Page {
        std::shared_ptr<const studio::TerrainPage> cpu;
        ComPtr<ID3D11Buffer> vb,ib;
        Bounds bounds,wet;
        UINT users{},bytes{};
        void upload(ID3D11Device* device,const std::shared_ptr<const studio::TerrainPage>& page){
            cpu=page;
            for(auto& v:page->vertices)bounds.include(v.pos);
            static_assert(sizeof(studio::LandVertex)==28);
            if(page->vertices.size()>65535||page->indices.size()+page->water.size()>524288)
                throw std::runtime_error("Invalid terrain page size");
            // Every 32-cell tile fits a 16 bit local index, including the
            // full-resolution edge fan. Reuse its vertex stream for water.
            std::vector<std::uint16_t> indices;
            indices.reserve(page->indices.size()+page->water.size());
            for(auto* run:{&page->indices,&page->water})for(auto i:*run){
                if(i>=page->vertices.size())throw std::runtime_error("Invalid terrain index");
                if(run==&page->water)wet.include(page->vertices[i].pos);
                indices.push_back(std::uint16_t(i));
            }
            auto create=[&](auto& buffer,const auto& data,UINT bind){
                D3D11_BUFFER_DESC desc{};
                desc.BindFlags=bind;
                desc.Usage=D3D11_USAGE_IMMUTABLE;
                desc.ByteWidth=UINT(data.size()*sizeof(data[0]));
                D3D11_SUBRESOURCE_DATA init{data.data(),0,0};
                check(device->CreateBuffer(&desc,&init,buffer.GetAddressOf()),"Page terrain into GPU");
                bytes+=desc.ByteWidth;
            };
            create(vb,page->vertices,D3D11_BIND_VERTEX_BUFFER);
            create(ib,indices,D3D11_BIND_INDEX_BUFFER);
        }
    };
    struct View {
        studio::TerrainView source;
        std::vector<Page*> order;
        std::uint64_t frame{};
    };
    std::map<const studio::TerrainPage*,Page> pool_;
    std::array<View,2> views_{};
    UINT bytes_{};
    void release(View& v){
        for(auto* p:v.order)if(!--p->users){
            bytes_-=p->bytes;
            pool_.erase(p->cpu.get());
            ++released;
        }
        v.order.clear();v.source.reset();
    }
    View* current_{};
public:
    UINT uploaded{},released{},draws{};

    void sync(ID3D11Device* device,unsigned slot,std::uint64_t frame,const studio::TerrainView& snapshot){
        uploaded=released=draws=0;
        auto& view=views_[slot%views_.size()];
        current_=&view;
        view.frame=frame;
        for(auto& it:views_)if(frame>it.frame+1&&it.source)release(it);
        if(view.source!=snapshot){
            View next;
            next.frame=frame;
            next.source=snapshot;
            try{
                if(snapshot){
                    next.order.reserve(snapshot->size());
                    for(auto& p:*snapshot){
                        if(!p||p->indices.empty())continue;
                        auto it=pool_.find(p.get());
                        if(it==pool_.end()){
                            Page data;
                            data.upload(device,p);
                            it=pool_.emplace(p.get(),std::move(data)).first;
                            bytes_+=it->second.bytes;
                            ++uploaded;
                        }
                        next.order.push_back(&it->second);
                        ++it->second.users;
                    }
                }
            }catch(...){
                release(next);
                throw;
            }
            // Retain identical pages even when the CPU snapshot itself changes.
            release(view);
            view=std::move(next);
        }
    }
    bool waterVisible(const Frustum& frustum,float amplitude) const{
        // Include all corners of wet triangles, even those above the
        // shoreline. The same conservative test gates both capture and draw.
        for(auto* p:current_->order)
            if(!p->cpu->water.empty()&&frustum.sees(p->wet.atWater(amplitude)))return true;
        return false;
    }
    void draw(ID3D11DeviceContext* dc,const Frustum& frustum,bool lake,float amplitude,
              UINT& totalDraws,UINT& triangles){
        constexpr UINT stride=sizeof(studio::LandVertex),offset=0;
        for(auto* p:current_->order){
            auto box=p->bounds;
            UINT count=UINT(p->cpu->indices.size()),start=0;
            if(lake){
                if(p->cpu->water.empty())continue;
                start=count;count=UINT(p->cpu->water.size());
                box=p->wet.atWater(amplitude);
            }
            if(!frustum.sees(box))continue;
            dc->IASetVertexBuffers(0,1,p->vb.GetAddressOf(),&stride,&offset);
            dc->IASetIndexBuffer(p->ib.Get(),DXGI_FORMAT_R16_UINT,0);
            dc->DrawIndexed(count,start,0);
            ++draws;++totalDraws;triangles+=count/3;
        }
    }
    void report(GpuQueries& timer) const{
        timer.terrain(UINT(pool_.size()),uploaded,released,bytes_,draws);
    }
};
