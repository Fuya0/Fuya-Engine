// Virtual base-colour textures. The encoded asset remains in the project.
// High mips reside on the CPU, a 256px mip tail stays GPU-resident and an
// LRU array holds 192 shared, guttered 128px pages. Only feedback from the
// rasterizer can request pages. A stalled readback skips work without waiting.
struct ColorSource {
    std::array<std::vector<BYTE>,4> data;
    std::array<UINT,32*64> slots{};
    std::array<UINT,32*64> frequency{};
    ComPtr<ID3D11Texture2D> table;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT levels{},id{};
    bool dirty{};
    static UINT position(UINT level,UINT x,UINT y,UINT depth){
        return x+32*(y+64-(4u<<(depth-level)));
    }
    // Average sRGB samples in linear space. Alpha values stay linear.
    static std::vector<BYTE> reduce(const BYTE* src,UINT edge){
        static const auto linear=[](){
            std::array<UINT,256> lut{};
            for(UINT i=0;i<256;++i){
                float x=i/255.f;
                lut[i]=UINT((x<=.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f))*4095+.5f);
            }
            return lut;
        }();
        static const auto srgb=[](){
            std::array<BYTE,4096> lut{};
            for(UINT i=0;i<4096;++i){
                float x=i/4095.f;
                lut[i]=BYTE(std::min(255.f,255.f*(x<=.0031308f?x*12.92f:1.055f*std::pow(x,1.f/2.4f)-.055f)+.5f));
            }
            return lut;
        }();
        std::vector<BYTE> out(size_t(edge)*edge);
        for(UINT y=0;y<edge/2;++y){
            auto* a=src+y*edge*8;
            auto* b=a+edge*4;
            BYTE* dst=out.data()+y*edge*2;
            for(UINT x=0;x<edge/2;++x,a+=8,b+=8,dst+=4){
                for(UINT k=0;k<3;++k)
                    dst[k]=srgb[(linear[a[k]]+linear[a[k+4]]+linear[b[k]]+linear[b[k+4]]+2)/4];
                dst[3]=BYTE((UINT(a[3])+a[7]+b[3]+b[7]+2)/4);
            }
        }
        return out;
    }
    void create(ID3D11Device* device,UINT number,const BYTE* pixels,UINT edge,std::vector<BYTE>& tail){
        id=number;
        data[0].assign(pixels,pixels+edge*edge*4);
        while(edge>256){
            auto mip=reduce(data[levels].data(),edge);
            ++levels;edge/=2;
            if(edge==256)tail=std::move(mip);
            else data[levels]=std::move(mip);
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=32;desc.Height=64;desc.Format=DXGI_FORMAT_R32_UINT;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{slots.data(),32*4,0};
        check(device->CreateTexture2D(&desc,&initial,&table),"Create virtual texture page table");
        check(device->CreateShaderResourceView(table.Get(),nullptr,&view),"Bind virtual texture page table");
    }
};
struct ColorCache {
    static constexpr UINT slots=192,transfer=20,tile=128,guttered=tile+2;
    struct Page{
        std::weak_ptr<ColorSource> owner;
        UINT position{},time{};
    };
    struct Request{
        ColorSource* owner;
        UINT level{},x{},y{},position{};
    };
    struct Readback{
        ComPtr<ID3D11Texture2D> texture;
        UINT w{},h{},serial{};
    };
    std::array<Page,slots> pages;
    std::array<Readback,4> copies;
    std::map<UINT,std::weak_ptr<ColorSource>> sources;
    std::map<ID3D11ShaderResourceView*,std::weak_ptr<ColorSource>> views;
    std::vector<Request> wanted;
    std::vector<BYTE> staging;
    ComPtr<ID3D11Texture2D> atlas,feedback;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    UINT sequence{},serial{},width{},height{},resident{},uploads{},misses{},bytes{};
    bool enabled{};
    void begin(bool use){
        ++serial;resident=uploads=misses=bytes=0;enabled=use;
        std::erase_if(views,[](const auto& node){return node.second.expired();});
        std::erase_if(sources,[](const auto& node){return node.second.expired();});
        if(!enabled&&atlas&&sources.empty())*this={};
    }
    void add(ID3D11ShaderResourceView* srv,const std::shared_ptr<ColorSource>& data){
        views[srv]=data;sources[data->id]=data;
    }
    UINT id(){
        do{sequence=(sequence+1)&0xfffffu;}while(sequence==0||sources.contains(sequence));
        return sequence;
    }
    ColorSource* find(ID3D11ShaderResourceView* srv){
        if(!enabled||!srv)return nullptr;
        auto it=views.find(srv);return it==views.end()?nullptr:it->second.lock().get();
    }
    void prepare(ID3D11Device* device,UINT w,UINT h){
        if(!atlas){
            D3D11_TEXTURE2D_DESC a{};
            a.Width=a.Height=guttered;
            a.ArraySize=slots;a.MipLevels=a.SampleDesc.Count=1;
            a.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;a.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(device->CreateTexture2D(&a,nullptr,&atlas),"Create physical texture array");
            check(device->CreateShaderResourceView(atlas.Get(),nullptr,&view),"Bind physical texture array");
            staging.resize(guttered*guttered*4);
        }
        w=(w+7)/8;h=(h+7)/8;
        if(width==w&&height==h)return;
        width=w;height=h;
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_UINT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        check(device->CreateTexture2D(&d,nullptr,feedback.ReleaseAndGetAddressOf()),"Create feedback surface");
        check(device->CreateRenderTargetView(feedback.Get(),nullptr,target.ReleaseAndGetAddressOf()),"Bind feedback surface");
        d.Format=DXGI_FORMAT_D32_FLOAT;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z;
        check(device->CreateTexture2D(&d,nullptr,&z),"Create feedback depth");
        check(device->CreateDepthStencilView(z.Get(),nullptr,depth.ReleaseAndGetAddressOf()),"Bind feedback depth");
    }
    bool start(ID3D11DeviceContext* dc){
        auto& copy=copies[serial%copies.size()];
        if(copy.serial)return false;
        D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};
        dc->RSSetViewports(1,&viewport);
        constexpr float zero[4]{};
        dc->ClearRenderTargetView(target.Get(),zero);
        dc->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH,1,0);
        dc->OMSetRenderTargets(1,target.GetAddressOf(),depth.Get());
        return true;
    }
    void finish(ID3D11Device* device,ID3D11DeviceContext* dc){
        auto& copy=copies[serial%copies.size()];
        if(copy.w!=width||copy.h!=height){
            D3D11_TEXTURE2D_DESC d{};feedback->GetDesc(&d);
            d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&d,nullptr,copy.texture.ReleaseAndGetAddressOf()),"Create asynchronous VT feedback");
            copy.w=width;copy.h=height;
        }
        copy.serial=serial;
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        dc->CopyResource(copy.texture.Get(),feedback.Get());
    }
    void demand(UINT packed){
        if(!packed)return;
        auto it=sources.find(packed>>12);
        if(it==sources.end())return;
        auto owner=it->second.lock();
        if(!owner)return;
        UINT x=packed&31,y=(packed>>5)&31;
        for(UINT level=(packed>>10)&3;level<owner->levels;++level){
            UINT pos=ColorSource::position(level,x,y,owner->levels);
            if(pos>=owner->slots.size())return;
            if(!owner->frequency[pos]++)wanted.push_back({owner.get(),level,x,y,pos});
            x/=2;y/=2;
        }
    }
    void upload(ID3D11DeviceContext* gpu,Request r){
        UINT index=0;
        for(UINT i=1;i<slots;++i)if(pages[i].time<pages[index].time)index=i;
        auto& page=pages[index];
        if(auto old=page.owner.lock()){
            old->slots[page.position]=0;old->dirty=true;
        }
        auto& map=*r.owner;
        map.slots[r.position]=index+1;map.dirty=true;
        page={sources.at(map.id),r.position,serial};
        UINT edge=256u<<(map.levels-r.level);
        auto* pixels=map.data[r.level].data();
        for(UINT j=0;j<guttered;++j){
            // One wrapped texel on every edge keeps bilinear filtering valid.
            UINT y=(r.y*tile+j+edge-1)%edge;
            auto* row=pixels+y*edge*4;
            auto* line=staging.data()+j*guttered*4;
            UINT x=r.x*tile;
            std::memcpy(line,row+((x+edge-1)%edge)*4,4);
            std::memcpy(line+4,row+x*4,tile*4);
            std::memcpy(line+4+tile*4,row+((x+tile)%edge)*4,4);
        }
        gpu->UpdateSubresource(atlas.Get(),index,nullptr,staging.data(),guttered*4,0);
        ++uploads;
    }
    void resolve(ID3D11DeviceContext* gpu){
        wanted.clear();
        for(auto& copy:copies)if(copy.serial){
            D3D11_MAPPED_SUBRESOURCE map{};
            auto hr=gpu->Map(copy.texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)continue;
            check(hr,"Read virtual texture demand");
            for(UINT y=0;y<copy.h;++y){
                auto* row=reinterpret_cast<const UINT*>(static_cast<BYTE*>(map.pData)+y*map.RowPitch);
                for(UINT x=0;x<copy.w;++x)demand(row[x]);
            }
            gpu->Unmap(copy.texture.Get(),0);copy.serial=0;
        }
        // Favour densely sampled pages and their immediate parents. When
        // oversubscribed, pin the highest priority set to avoid LRU chatter.
        std::sort(wanted.begin(),wanted.end(),[](const Request& a,const Request& b){
            UINT u=a.owner->frequency[a.position],v=b.owner->frequency[b.position];
            if(u!=v)return u>v;
            if(a.level!=b.level)return a.level>b.level;
            if(a.owner->id!=b.owner->id)return a.owner->id<b.owner->id;
            return a.position<b.position;
        });
        for(auto& q:wanted)q.owner->frequency[q.position]=0;
        if(wanted.size()>slots){misses+=UINT(wanted.size())-slots;wanted.resize(slots);}
        for(auto r:wanted){
            UINT i=r.owner->slots[r.position];
            if(i)pages[i-1].time=serial;
            else ++misses;
        }
        for(auto r:wanted)if(!r.owner->slots[r.position]&&uploads<transfer)upload(gpu,r);
        for(auto& e:sources)if(auto owner=e.second.lock();owner&&owner->dirty){
            gpu->UpdateSubresource(owner->table.Get(),0,nullptr,owner->slots.data(),32*4,0);
            owner->dirty=false;
        }
        for(auto& page:pages)if(!page.owner.expired())++resident;
        bytes=resident*guttered*guttered*4;
    }
};
