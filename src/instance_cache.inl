// Per-viewport persistence. Group small draws in one buffer; isolate large
// instance groups so changes in one do not invalidate the others. A page owns
// its previous packed records, never references to a scene, material or mesh.
struct InstanceCache {
    struct Page {
        ComPtr<ID3D11Buffer> buffer;
        std::vector<Instance> records;
        UINT capacity{},used{},first{},last{};

        void reset(){
            used=last=0;
            first=UINT(-1);
        }
        void append(const std::vector<Instance>& data){
            if(data.empty())return;
            UINT n=UINT(data.size());
            UINT prior=UINT(records.size());
            UINT common=used<prior?std::min(n,prior-used):0;
            if(used+n>prior)records.resize(used+n);
            auto* dst=records.data()+used;
            auto* src=data.data();
            // Trim identical runs at both ends. A single dirty interval per
            // page bounds API traffic even with thousands of moving objects.
            if(common!=n||std::memcmp(dst,src,n*sizeof(Instance))!=0){
                UINT l=0,r=n;
                while(l<common&&std::memcmp(dst+l,src+l,sizeof(Instance))==0)++l;
                if(common==n)
                    while(l<r&&std::memcmp(dst+r-1,src+r-1,sizeof(Instance))==0)--r;
                if(l<r){
                    std::memcpy(dst+l,src+l,(r-l)*sizeof(Instance));
                    first=std::min(first,used+l);
                    last=std::max(last,used+r);
                }
            }
            used+=n;
        }
        UINT prepare(ID3D11Device* device){
            if(!used)return 0;
            if(capacity<used||capacity>std::max(512u,4*used)){
                D3D11_BUFFER_DESC desc{};
                UINT size=std::max(128u,used+used/2);
                desc.ByteWidth=size*UINT(sizeof(Instance));
                desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                desc.Usage=D3D11_USAGE_DEFAULT;
                check(device->CreateBuffer(&desc,nullptr,buffer.ReleaseAndGetAddressOf()),
                      "Create persistent instance page");
                capacity=size;
                first=0;last=used;
                // Truncate any stale tail when the device allocation changes.
                records.resize(used);
                if(records.capacity()>4*capacity)records.shrink_to_fit();
            }
            return last?last-first:0;
        }
        void submit(ID3D11DeviceContext* gpu) const{
            if(!last)return;
            constexpr UINT stride=sizeof(Instance);
            D3D11_BOX box{first*stride,0,0,last*stride,1,1};
            // Partial updates on the immediate context avoid deferred-context
            // destination-offset quirks on drivers emulating command lists.
            gpu->UpdateSubresource(buffer.Get(),0,&box,records.data()+first,0,0);
        }
    };
    std::vector<Page> pages;
    UINT updated{};
    void stage(ID3D11Device* device,const std::vector<Mesh*>& batches){
        if(pages.empty())pages.emplace_back();
        for(auto& page:pages)page.reset();
        UINT needed=1;
        for(auto* m:batches){
            size_t n=m->shadows.size()+m->batch.size()+m->colors.size();
            m->page=n>=64?needed++:0;
            if(needed>pages.size())pages.emplace_back();
            auto& page=pages[m->page];
            m->start=page.used;
            page.append(m->shadows);page.append(m->batch);page.append(m->colors);
        }
        pages.resize(needed);
        updated=0;
        for(auto& page:pages)updated+=page.prepare(device);
    }
    void submit(ID3D11DeviceContext* gpu) const{
        for(auto& page:pages)page.submit(gpu);
    }
};
