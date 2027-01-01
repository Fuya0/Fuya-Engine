// The copy timeline has one producer. The direct queue joins the batch
// before its first reader; the frame fence retires both queues and all
// backing allocations. No render-thread wait is required for an upload.
struct TransferQueue {
    static constexpr UINT count=UINT(std::tuple_size_v<decltype(DxBridge::pool)>);
    struct Lane {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> commands;
        UINT64 pending{};
    };
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready;
    std::array<Lane,count> lanes;
    UINT64 serial{};
    std::array<ComPtr<Resource>,2> fixed;
    Heap staticViews;
    struct Field {
        ComPtr<Resource> image;
        std::vector<BYTE> data;
        bool valid{};
    };
    // Frame slots may be reading an earlier version. Reuse a matching
    // version unconditionally, but only overwrite unpinned versions.
    std::array<std::array<std::shared_ptr<Field>,count>,2> fields;
    List* begin(DxBridge& dx,Lane& lane){
        auto* d=dx.device.Get();
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_COPY;
        if(!ready){
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type=type;
            check(d->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)),"Create texture and geometry queue");
            check(d->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&ready)),"Create upload timeline");
        }
        if(!lane.allocator){
            check(d->CreateCommandAllocator(type,IID_PPV_ARGS(&lane.allocator)),"Create upload allocator");
        }else{
            if(lane.pending&&ready->GetCompletedValue()<lane.pending)
                throw GraphicsError("Unretired copy allocator",DXGI_ERROR_INVALID_CALL);
            check(lane.allocator->Reset(),"Reuse upload allocator");
        }
        if(!lane.commands)check(d->CreateCommandList(0,type,lane.allocator.Get(),nullptr,
            IID_PPV_ARGS(&lane.commands)),"Create upload commands");
        else check(lane.commands->Reset(lane.allocator.Get(),nullptr),"Reset upload commands");
        return lane.commands.Get();
    }
};

struct UploadBatch {
    DxBridge& dx;
    DxBridge::Slot& slot;
    TransferQueue& source;
    TransferQueue::Lane& lane;
    List* list{};
    std::array<TransferQueue::Field*,2> dirty{};
    std::vector<NativeMesh*> staged;
    bool closed{},sent{};
    UploadBatch(DxBridge& bridge,TransferQueue& state):dx(bridge),slot(*dx.slot),
        source(state),lane(state.lanes[&slot-dx.pool.data()]){}
    List* commands(){
        if(!list)list=source.begin(dx,lane);
        return list;
    }
    void mesh(NativeMesh& shape,ID3D11Buffer* vertices,ID3D11Buffer* indices){
        if(shape.resource)return;
        const auto& data=shape.source;
        if(data.empty()){
            // A mesh previously drawn in an editor preview has no staged
            // upload. Import its GPU data without a readback.
            shape.prepare(dx,vertices,indices);
            return;
        }
        const auto bytes=data.size();
        auto dst=DxBridge::buffer(dx.device.Get(),bytes);
        auto tmp=DxBridge::buffer(dx.device.Get(),bytes,true);
        D3D12_RANGE none{};
        void* ptr{};
        check(tmp->Map(0,&none,&ptr),"Map immutable geometry");
        std::memcpy(ptr,data.data(),bytes);
        tmp->Unmap(0,nullptr);
        slot.retained.emplace_back(tmp);
        slot.retained.emplace_back(dst);
        commands()->CopyBufferRegion(dst.Get(),0,tmp.Get(),0,bytes);
        staged.push_back(&shape);
        shape.resource=std::move(dst);
        ++dx.pacing.copyRegions;
        ++dx.pacing.nativeMeshUploads;
        dx.pacing.copyBytes+=bytes;
    }
    std::array<bool,2> created{};
    template<class Generate>
    void constantImage(UINT id,DXGI_FORMAT format,UINT extent,UINT depth,UINT rowBytes,Generate generate){
        auto& image=source.fixed[id];
        if(image)return;
        auto* d=dx.device.Get();
        if(!source.staticViews.heap)source.staticViews.init(d,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,2);
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=depth>1?D3D12_RESOURCE_DIMENSION_TEXTURE3D:D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=desc.Height=extent;desc.DepthOrArraySize=UINT16(depth);desc.MipLevels=1;
        desc.SampleDesc.Count=1;desc.Format=format;
        check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,nullptr,
              IID_PPV_ARGS(&image)),"Create procedural field");
        created[id]=true;
        d->CreateShaderResourceView(image.Get(),nullptr,source.staticViews.at(id));
        D3D12_TEXTURE_COPY_LOCATION src{},out{};
        src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        UINT64 size{};
        d->GetCopyableFootprints(&desc,0,1,0,&src.PlacedFootprint,nullptr,nullptr,&size);
        auto tmp=DxBridge::buffer(d,size,true);
        const auto bytes=generate();
        const UINT rows=extent*depth;
        if(bytes.size()!=size_t(rows)*rowBytes)throw GraphicsError("Procedural field dimensions",E_INVALIDARG);
        D3D12_RANGE none{};
        BYTE* ptr{};
        check(tmp->Map(0,&none,reinterpret_cast<void**>(&ptr)),"Map procedural field");
        for(UINT i=0;i<rows;++i)
            std::memcpy(ptr+size_t(i)*src.PlacedFootprint.Footprint.RowPitch,bytes.data()+size_t(i)*rowBytes,rowBytes);
        tmp->Unmap(0,nullptr);
        slot.retained.emplace_back(tmp);
        src.pResource=tmp.Get();out.pResource=image.Get();out.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        commands()->CopyTextureRegion(&out,0,0,0,&src,nullptr);
        ++dx.pacing.copyRegions;
        dx.pacing.copyBytes+=bytes.size();
    }
    std::vector<MapPool::Texture*> images;
    void image(MapPool::Texture& t){
        auto* d=dx.device.Get();
        auto state=std::make_unique<MapPool::Resident>();
        auto& dst=state->texture;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=t.width;desc.Height=t.height;
        desc.DepthOrArraySize=1;desc.MipLevels=0;
        desc.SampleDesc.Count=1;desc.Format=t.format;
        const bool mask=t.cutoff>0&&t.cutoff<=1;
        if(!mask)desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,nullptr,
              IID_PPV_ARGS(&dst)),"Create native material");
        desc=dst->GetDesc();
        D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,1};
        check(d->CreateDescriptorHeap(&views,IID_PPV_ARGS(&state->table)),"Create material SRV");
        d->CreateShaderResourceView(dst.Get(),nullptr,state->table->GetCPUDescriptorHandleForHeapStart());
        const UINT levels=mask?desc.MipLevels:1;
        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT,16> layout{};
        if(levels>layout.size())throw GraphicsError("Texture mip levels",E_INVALIDARG);
        UINT64 bytes{};
        d->GetCopyableFootprints(&desc,0,levels,0,layout.data(),nullptr,nullptr,&bytes);
        auto staging=DxBridge::buffer(d,bytes,true);
        D3D12_RANGE none{};
        BYTE* ptr{};
        check(staging->Map(0,&none,reinterpret_cast<void**>(&ptr)),"Map texture batch");
        ColorSource::Coverage coverage(t.staging.data(),t.width,t.height,t.cutoff);
        std::vector<BYTE> mip;
        for(UINT level=0;level<levels;++level){
            const auto& src=layout[level];
            const auto w=src.Footprint.Width,h=src.Footprint.Height;
            auto* pixels=level?mip.data():t.staging.data();
            // Preserve authored alpha coverage without feeding the
            // corrected values into the next reduction.
            std::vector<BYTE> next;
            if(level+1<levels)next=ColorSource::reduce(pixels,w,h,true);
            if(level)coverage.preserve(mip);
            for(UINT y=0;y<h;++y)
                std::memcpy(ptr+src.Offset+size_t(y)*src.Footprint.RowPitch,pixels+size_t(y)*w*4,w*4);
            mip=std::move(next);
            dx.pacing.copyBytes+=size_t(w)*h*4;
        }
        staging->Unmap(0,nullptr);
        slot.retained.emplace_back(staging);
        slot.retained.emplace_back(dst);
        for(UINT level=0;level<levels;++level){
            D3D12_TEXTURE_COPY_LOCATION src{},out{};
            src.pResource=staging.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint=layout[level];
            out.pResource=dst.Get();out.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            out.SubresourceIndex=level;
            commands()->CopyTextureRegion(&out,0,0,0,&src,nullptr);
        }
        images.push_back(&t);
        t.resident=std::move(state);
        dx.pacing.copyRegions+=levels;
        ++dx.pacing.nativeTextureUploads;
    }
    Resource* field(List* graphics,UINT id,DXGI_FORMAT format,UINT side,const void* data,UINT rowBytes){
        const size_t bytes=size_t(side)*rowBytes;
        auto& versions=source.fields[id];
        std::shared_ptr<TransferQueue::Field>* idle=nullptr;
        for(auto& item:versions){
            if(item&&item->valid&&item->data.size()==bytes&&!std::memcmp(data,item->data.data(),bytes)){
                slot.owners.emplace_back(item);
                ++dx.pacing.fieldReuse;
                return item->image.Get();
            }
            if(!idle&&item.use_count()<=1)idle=&item;
        }
        // At most count-1 earlier submissions can still have owners.
        if(!idle)throw GraphicsError("Camera upload slots",DXGI_ERROR_INVALID_CALL);
        if(!*idle)*idle=std::make_shared<TransferQueue::Field>();
        auto& item=**idle;
        // Work against this idle version's last published image. A newer
        // frame may have written a different slot; it is not a valid base.
        const auto* input=static_cast<const BYTE*>(data);
        const UINT pixel=rowBytes/side;
        UINT left=0,top=0,right=side,bottom=side;
        if(item.valid&&item.data.size()==bytes){
            left=top=side;right=bottom=0;
            for(UINT y=0;y<side;++y){
                const auto* a=input+y*rowBytes;
                const auto* b=item.data.data()+y*rowBytes;
                if(!std::memcmp(a,b,rowBytes))continue;
                top=std::min(top,y);bottom=y+1;
                // Once a column is included, no later row needs to scan it.
                UINT x=0;
                while(x<left&&!std::memcmp(a+x*pixel,b+x*pixel,pixel))++x;
                left=x;
                x=side;
                while(x>right&&!std::memcmp(a+(x-1)*pixel,b+(x-1)*pixel,pixel))--x;
                right=x;
            }
            // The exact-hit path above has already rejected equal images.
            if(left>=right||top>=bottom)throw GraphicsError("Camera field bounds",E_INVALIDARG);
        }
        item.valid=false;
        slot.owners.emplace_back(*idle);
        dirty[id]=&item;
        if(!item.image){
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width=desc.Height=side;
            desc.DepthOrArraySize=desc.MipLevels=1;
            desc.SampleDesc.Count=1;desc.Format=format;
            check(dx.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,nullptr,
                IID_PPV_ARGS(&item.image)),"Create camera upload version");
        }
        item.data.resize(bytes);
        const UINT width=right-left,height=bottom-top,line=width*pixel;
        const UINT changed=height*line;
        constexpr UINT pitch=D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
        const UINT stride=(line+pitch-1)&~(pitch-1);
        const UINT offset=slot.reserveUpload(size_t(stride)*height,D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        for(UINT row=0;row<height;++row){
            const UINT at=(top+row)*rowBytes+left*pixel;
            std::memcpy(item.data.data()+at,input+at,line);
            std::memcpy(slot.cpu+offset+row*stride,input+at,line);
        }
        D3D12_TEXTURE_COPY_LOCATION src{},out{};
        src.pResource=slot.upload.Get();
        src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint={offset,{format,width,height,1,stride}};
        out.pResource=item.image.Get();
        out.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        // This version is owned exclusively by this submission. Avoid a
        // separate empty-to-small COPY packet for immediate consumption.
        if(RenderLoad::directField(dx.uma==1,dx.load.competition.shared||dx.load.saturated,list!=nullptr,changed)){
            barrier(graphics,item.image.Get(),common,D3D12_RESOURCE_STATE_COPY_DEST);
            graphics->CopyTextureRegion(&out,left,top,0,&src,nullptr);
            barrier(graphics,item.image.Get(),D3D12_RESOURCE_STATE_COPY_DEST,common);
            ++dx.pacing.directFields;
            dx.pacing.directFieldBytes+=changed;
        }else{
            // COPY promotion decays to COMMON on completion.
            commands()->CopyTextureRegion(&out,left,top,0,&src,nullptr);
            ++dx.pacing.copyRegions;
            dx.pacing.copyBytes+=changed;
        }
        ++dx.pacing.fieldCopies;
        return item.image.Get();
    }
    void finish(){
        if(!list)return;
        check(list->Close(),"Close copy batch");
        closed=true;
    }
    void submit(){
        if(!list)return;
        ID3D12CommandList* work[]{list};
        source.queue->ExecuteCommandLists(1,work);
        sent=true;
        lane.pending=++source.serial;
        check(source.queue->Signal(source.ready.Get(),lane.pending),"Publish copy batch");
        ++dx.pacing.copyBatches;
        for(auto* shape:staged)std::vector<BYTE>{}.swap(shape->source);
        for(auto* image:images)std::vector<BYTE>{}.swap(image->staging);
    }
    // Both paths are visible after the consuming direct submission.
    // A recorded list that was discarded must not mark a version valid.
    void publishFields(){
        for(auto* field:dirty)if(field)field->valid=true;
    }
    void join(){
        if(!sent)return;
        if(source.ready->GetCompletedValue()<lane.pending){
            check(dx.queue->Wait(source.ready.Get(),lane.pending),"Consume copy batch");
            ++dx.pacing.copyWaits;
        }
    }
    ~UploadBatch(){
        if(sent)return;
        for(UINT i=0;i<created.size();++i)if(created[i])source.fixed[i].Reset();
        if(!list)return;
        if(!closed)lane.commands.Reset();
        // A fallback before submission cannot reuse an uninitialized buffer.
        for(auto* shape:staged)shape->resource.Reset();
        for(auto* image:images)image->resident.reset();
    }
};
