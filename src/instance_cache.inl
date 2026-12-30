// Only instance data, the current depth buffer and fixed-size draw packets
// cross this boundary. Never map GPU visibility results on the render thread.
constexpr char indirectSource[]=R"cs(
struct Batch {
    float3 center; uint start;
    float3 extent; uint size;
    uint firstDraw,drawCount,destination,padding;
};
cbuffer CullView : register(b0) {
    row_major float4x4 vp;
    uint2 pixels; uint gusts; uint hizRows;
    Batch batches[16];
    uint4 draws[64];
#ifdef FUYA_MATERIAL_COMMAND
    uint4 surfaces[64]; // Root CBV address as two DWORDs, 256-byte aligned.
#endif
};
Texture2D<float> sceneDepth : register(t0);
ByteAddressBuffer records : register(t1);
SamplerState clampDepth : register(s0);
RWByteAddressBuffer visible : register(u0);
RWByteAddressBuffer indirect : register(u1);

// R32 depth, standard LESS comparison, clear depth = 1. Each lane
// reduces a 4x4 tile including its border. The sampler repeats the last
// valid texel when a tile or a thread group straddles the right/bottom
// edge. Duplicate samples do not change the maximum.
Texture2D<float> hierarchy : register(t2);
RWTexture2D<float> buildTarget : register(u2);
groupshared float tiles[64];
[numthreads(8,8,1)]
void buildHiZ(uint3 thread:SV_DispatchThreadID,uint lane:SV_GroupIndex){
    uint2 tile=thread.xy;
    float2 scale=1./float2(pixels);
    float2 p=float2(tile*4+1);
    float4 z=max(sceneDepth.GatherRed(clampDepth,p*scale),
                 sceneDepth.GatherRed(clampDepth,(p+float2(2,0))*scale));
    z=max(z,sceneDepth.GatherRed(clampDepth,(p+float2(0,2))*scale));
    z=max(z,sceneDepth.GatherRed(clampDepth,(p+float2(2,2))*scale));
    float farthest=max(max(z.x,z.y),max(z.z,z.w));
    tiles[lane]=farthest;
    if(all(tile*4<pixels))buildTarget[tile]=farthest;
    GroupMemoryBarrierWithGroupSync();
    // The 16x16 tiles start at aligned 4x4 lane blocks. No lane may
    // return before the barrier, even for a partial group.
    if(all((tile&3)==0)&&all(tile*4<pixels)){
        [unroll]for(uint y=0;y<4;++y){
            [unroll]for(uint x=0;x<4;++x)
                farthest=max(farthest,tiles[lane+8*y+x]);
        }
        buildTarget[(tile>>2)+uint2(0,hizRows)]=farthest;
    }
}

// Testing *all* touched tiles at a level may retain a partly obscured
// instance, never reject it because of sparse sampling inside the box.
bool covered(int2 first,int2 last,float nearest){
    uint shift=any(last-first>=16)?4:2;
    int row=(shift==4)?int(hizRows):0;
    int2 low=first>>shift,high=last>>shift;
    [loop]for(int y=low.y;y<=high.y;++y){
        [loop]for(int x=low.x;x<=high.x;++x){
            if(!(hierarchy.Load(int3(x,y+row,0))<nearest))return false;
        }
    }
    return true;
}

// A box can only be rejected if *every* pixel it overlaps has a strictly
// nearer occluder this frame. Treat large rectangles, the near plane and
// degenerate projections as visible. Jitter is already baked into vp.
bool hidden(Batch b,uint at) {
    float4 x=asfloat(records.Load4(at));
    float4 y=asfloat(records.Load4(at+16));
    float4 z=asfloat(records.Load4(at+32));
    float3x3 world=float3x3(x.xyz,y.xyz,z.xyz);
    float3 center=mul(world,b.center)+float3(x.w,y.w,z.w);
    float3 extent=mul(abs(world),b.extent);
    uint tag=records.Load(at+48)>>24;
    if((tag&64)!=0){
        // Bound worldPos() independently of wind phase, including flutter.
        bool tree=(tag&63)!=15;
        float height=max(0.,center.y+extent.y-y.w+(tree?.48*length(y.xyz):0.));
        extent.xz+=height*(gusts?(tree?.065:.44):(tree?.015:.15));
    }
    float4 clip=mul(float4(center,1.),vp);
    float4 a=vp[0]*extent.x,c=vp[1]*extent.y,d=vp[2]*extent.z;
    float4 reach=abs(a)+abs(c)+abs(d);
    if(clip.w<=reach.w+.001||clip.z<=reach.z+.001)return false;
    float3 lo=1.e20,hi=-1.e20;
    [unroll]for(uint k=0;k<8;k++){
        float4 p=clip+((k&1)?a:-a)+((k&2)?c:-c)+((k&4)?d:-d);
        float3 ndc=p.xyz/p.w;
        lo=min(lo,ndc);hi=max(hi,ndc);
    }
    if(!all(lo<=hi)||lo.z>1.||lo.z<=0.)return false;
    float2 s=(float2(lo.x,-hi.y)*.5+.5)*pixels;
    float2 t=(float2(hi.x,-lo.y)*.5+.5)*pixels;
    if(any(t-s>(hizRows?72.:30.))||any(s>=float2(pixels))||any(t<0.))return false;
    int2 first=max(int2(floor(s))-1,int2(0,0));
    int2 last=min(int2(ceil(t)),int2(pixels)-1);
    float nearest=lo.z-.00001;
    // Most instances pass this one-sample early out. No sparse testing
    // is allowed for a final rejection, even for subpixel vegetation.
    if(sceneDepth.Load(int3((first+last)>>1,0))>=nearest)return false;
    [branch]if(hizRows>0)return covered(first,last,nearest);
    if(sceneDepth.Load(int3(first,0))>=nearest||sceneDepth.Load(int3(last,0))>=nearest)return false;
    float2 texel=1./float2(pixels);
    [loop]for(int v=first.y;v<=last.y;v+=2){
        [loop]for(int u=first.x;u<=last.x;u+=2){
            float4 z4=sceneDepth.GatherRed(clampDepth,float2(u+1,v+1)*texel);
            if(any(z4>=nearest))return false;
        }
    }
    return true;
}

// One group owns one mesh and all its material sections. Compact in source
// order via eight 32-bit ballots. Cover a dense patch in fewer rounds
// without relying on wave width or unordered append counters.
groupshared uint keep[8];
[numthreads(256,1,1)]
void cullInstances(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    Batch b=batches[group.x];
    uint total=0;
    [loop]for(uint base=0;base<b.size;base+=256){
        if(lane<8)keep[lane]=0;
        GroupMemoryBarrierWithGroupSync();
        uint at=(b.start+base+lane)*80;
        bool shown=false;
        if(base+lane<b.size)shown=!hidden(b,at);
        uint bit=1u<<(lane&31);
        if(shown)InterlockedOr(keep[lane>>5],bit);
        GroupMemoryBarrierWithGroupSync();
        uint batchSize=0,rank=countbits(keep[lane>>5]&(bit-1));
        [unroll]for(uint k=0;k<8;k++){
            uint votes=countbits(keep[k]);
            rank+=k<(lane>>5)?votes:0;
            batchSize+=votes;
        }
        if(shown){
            uint dst=(b.destination+total+rank)*80;
            [unroll]for(uint j=0;j<80;j+=16)visible.Store4(dst+j,records.Load4(at+j));
        }
        total+=batchSize;
        GroupMemoryBarrierWithGroupSync();
    }
    if(lane<b.drawCount){
        uint id=b.firstDraw+lane;
        uint4 command=draws[id];
        // D3D11_DRAW[_INDEXED]_INSTANCED_INDIRECT_ARGS. Non-indexed draws
        // consume four DWORDs and indexed draws consume all five.
#ifdef FUYA_MATERIAL_COMMAND
        uint offset=id*32;
        indirect.Store2(offset,surfaces[id].xy);
        offset+=8;
#else
        uint offset=id*20;
#endif
        indirect.Store4(offset,uint4(command.x,total,command.y,command.z?0:b.destination));
        indirect.Store(offset+16,b.destination);
    }
}
)cs";
#ifndef FUYA_HLSL_ONLY
// Per-viewport persistence. Group small draws in one buffer; isolate large
// instance groups so changes in one do not invalidate the others. A page owns
// its previous packed records, never references to a scene, material or mesh.
struct InstanceCache {
    // Group sizable repeat meshes in one shader-readable page. Their
    // shadow and demand ranges continue to use the untouched source records.
    static bool candidate(const Mesh& m){
        const auto n=m.batch.size()+m.colors.size();
        return !m.skin&&!m.clusters&&n>=12&&(n>=64||m.vertices>=192);
    }
    UINT sharedPage{UINT(-1)};
    struct Page {
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11ShaderResourceView> input;
        bool raw{};
        std::vector<Instance> records;
        UINT capacity{},used{},first{},last{},quiet{};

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
        UINT prepare(ID3D11Device* device,bool readable){
            // Camera movement around the small/large grouping boundary
            // should not recreate a page on every other render.
            constexpr UINT grace=8;
            if(!used){
                if(capacity&&++quiet>=grace)*this={};
                return 0;
            }
            quiet=capacity>std::max(512u,4*used)?quiet+1:0;
            if(capacity<used||quiet>=grace||(readable&&!raw)){
                quiet=0;
                D3D11_BUFFER_DESC desc{};
                UINT size=std::max(128u,used+used/2);
                desc.ByteWidth=size*UINT(sizeof(Instance));
                desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                desc.Usage=D3D11_USAGE_DEFAULT;
                input.Reset();raw=readable;
                if(raw){
                    desc.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
                    desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
                    if(SUCCEEDED(device->CreateBuffer(&desc,nullptr,buffer.ReleaseAndGetAddressOf()))){
                        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
                        view.Format=DXGI_FORMAT_R32_TYPELESS;
                        view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
                        view.BufferEx.NumElements=desc.ByteWidth/4;
                        view.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
                        // A missing SRV leaves the ordinary vertex path usable.
                        if(FAILED(device->CreateShaderResourceView(buffer.Get(),&view,&input)))input.Reset();
                    }
                }
                if(!raw||!buffer){
                    desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                    desc.MiscFlags=0;
                    check(device->CreateBuffer(&desc,nullptr,buffer.ReleaseAndGetAddressOf()),
                          "Create persistent instance page");
                }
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
    bool stale{};
    void onNative(){stale=true;}
    void synchronize(){
        if(!stale)return;
        updated=0;
        for(auto& page:pages){
            // Do not leave an uninitialized tail that compares equal when a
            // previously absent batch becomes visible again.
            page.records.resize(page.used);
            page.first=0;page.last=page.used;
            updated+=page.used;
        }
        stale=false;
    }
    void stage(ID3D11Device* device,const std::vector<Mesh*>& batches){
        if(pages.empty())pages.emplace_back();
        for(auto& page:pages)page.reset();
        UINT needed=1;
        sharedPage=UINT(-1);
        bool compute=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0;
        for(auto* m:batches){
            size_t n=m->shadows.size()+m->batch.size()+m->colors.size();
            if(compute&&candidate(*m)){
                if(sharedPage==UINT(-1))sharedPage=needed++;
                m->page=sharedPage;
            }else m->page=n>=64?needed++:0;
            if(needed>pages.size())pages.emplace_back();
            auto& page=pages[m->page];
            m->start=page.used;
            page.append(m->shadows);page.append(m->batch);page.append(m->colors);
        }
        // Native views consume the CPU spans directly from the slot
        // uploader. Never require a legacy GPU buffer or SRV to cull them.
        updated=0;
        while(pages.size()>needed&&!pages.back().capacity)pages.pop_back();
    }
    void prepareCompatibility(ID3D11Device* device){
        for(UINT i=0;i<pages.size();++i)updated+=pages[i].prepare(device,i==sharedPage);
        synchronize();
    }
    size_t gpuBytes() const{
        size_t bytes=0;
        for(auto& page:pages)bytes+=page.capacity*sizeof(Instance);
        return bytes;
    }
    void submit(ID3D11DeviceContext* gpu) const{
        for(auto& page:pages)page.submit(gpu);
    }
};

// One queue per viewport. Only the opaque depth at this point in the SAME
// camera is trusted. Shadows, skinning, MSAA and virtual clusters always
// keep their existing draws. Everything is optional on older D3D devices.
struct IndirectQueue {
    static constexpr UINT maxBatches=16,maxDraws=64,argStride=20;
    struct Batch {
        XMFLOAT3 center;UINT start;
        XMFLOAT3 extent;UINT size;
        UINT firstDraw,drawCount,destination,padding;
    };
    struct Packet {
        XMFLOAT4X4 vp;
        UINT width,height,gusts,hizRows;
        Batch batches[maxBatches];
        struct Command {UINT count,first,indexed,pad;} commands[maxDraws];
    };
    static_assert(sizeof(Batch)==48&&sizeof(Packet)==80+48*maxBatches+16*maxDraws);
    static_assert(sizeof(Instance)==80&&offsetof(Instance,base)==48);
    static_assert(sizeof(D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS)==argStride);
    ComPtr<ID3D11Buffer> constants,compact,arguments;
    ComPtr<ID3D11UnorderedAccessView> output,commands;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11SamplerState> clampDepth;
    ComPtr<ID3D11DepthStencilView> depthOwner;
    ComPtr<ID3D11ShaderResourceView> depth;
    // Optional hierarchy. Only keep one atlas per viewport; it never
    // reuses visibility from a previous frame, camera or viewport size.
    ComPtr<ID3D11ComputeShader> buildShader;
    ComPtr<ID3D11UnorderedAccessView> atlasWrite;
    ComPtr<ID3D11ShaderResourceView> atlasRead;
    HiZPlan atlas{};
    UINT hiZTexels{};
    bool noAtlas{};
    void resetAtlas(){
        atlasWrite.Reset();atlasRead.Reset();atlas={};hiZTexels=0;
    }
    struct Run {const Mesh* mesh{};UINT first{};};
    std::array<Run,maxBatches> runs{};
    UINT capacity{},used{},draws{},candidates{},quiet{};
    bool unavailable{};

    static bool late(const Mesh& m){
        if(!InstanceCache::candidate(m)||m.batch.size()+m.colors.size()<64)return false;
        const auto& first=m.batch.empty()?m.colors.front():m.batch.front();
        // Keep buildings and large solid props in the early occluder pass.
        return ((first.base>>24)&127u)==(64u|15u);
    }
    size_t gpuBytes() const{
        return size_t(atlas.width)*atlas.height()*sizeof(float)+capacity*sizeof(Instance)+(arguments?maxDraws*argStride:0)+(constants?sizeof(Packet):0);
    }
    static bool target(ID3D11Device* d,UINT bytes,bool args,
                       ComPtr<ID3D11Buffer>& buffer,ComPtr<ID3D11UnorderedAccessView>& write){
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=bytes;
        b.BindFlags=D3D11_BIND_UNORDERED_ACCESS|(args?0u:UINT(D3D11_BIND_VERTEX_BUFFER));
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS|
                    (args?UINT(D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS):0u);
        if(FAILED(d->CreateBuffer(&b,nullptr,&buffer)))return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format=DXGI_FORMAT_R32_TYPELESS;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=bytes/4;u.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
        return SUCCEEDED(d->CreateUnorderedAccessView(buffer.Get(),&u,&write));
    }
    static bool kernel(ID3D11Device* d,const char* name,ComPtr<ID3D11ComputeShader>& outputShader){
        ComPtr<ID3DBlob> code;
#ifdef FUYA_COMPILED_SCENE
        if(!bakedProgram(name,"cs_5_0",false,code))
#endif
        {
            if(FAILED(D3DCompile(indirectSource,sizeof(indirectSource)-1,"FuyaCull",nullptr,nullptr,
                name,"cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,
                0,&code,nullptr)))return false;
        }
        return SUCCEEDED(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&outputShader));
    }
    bool hierarchy(ID3D11Device* d,HiZPlan plan){
        if(!plan.rows||noAtlas)return false;
        if(plan.width==atlas.width&&plan.height()==atlas.height())return true;
        resetAtlas();
        noAtlas=true;
        if(!buildShader&&!kernel(d,"buildHiZ",buildShader))return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=plan.width;desc.Height=plan.height();desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R32_FLOAT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11UnorderedAccessView> write;
        if(FAILED(d->CreateTexture2D(&desc,nullptr,&texture))||
           FAILED(d->CreateUnorderedAccessView(texture.Get(),nullptr,&write))||
           FAILED(d->CreateShaderResourceView(texture.Get(),nullptr,&atlasRead)))return false;
        atlasWrite=std::move(write);
        atlas=plan;
        noAtlas=false;
        return true;
    }
    bool init(ID3D11Device* d){
        if(unavailable)return false;
        if(shader)return true;
        unavailable=true;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(Packet);desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC samp{};
        samp.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
        samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        samp.ComparisonFunc=D3D11_COMPARISON_NEVER;samp.MaxAnisotropy=1;
        if(!kernel(d,"cullInstances",shader)||
           FAILED(d->CreateBuffer(&desc,nullptr,&constants))||
           FAILED(d->CreateSamplerState(&samp,&clampDepth))||
           !target(d,maxDraws*argStride,true,arguments,commands))return false;
        unavailable=false;
        return true;
    }
    bool ensure(ID3D11Device* d,ID3D11DepthStencilView* z,UINT n){
        if(!init(d))return false;
        if(!depth){
            ComPtr<ID3D11Resource> texture;
            z->GetResource(&texture);
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format=DXGI_FORMAT_R32_FLOAT;v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
            v.Texture2D.MipLevels=1;
            if(FAILED(d->CreateShaderResourceView(texture.Get(),&v,&depth)))return false;
            depthOwner=z;
        }
        if(n>capacity||quiet>=30){
            UINT size=std::max(128u,n+n/2);
            ComPtr<ID3D11Buffer> next;
            ComPtr<ID3D11UnorderedAccessView> write;
            if(!target(d,size*UINT(sizeof(Instance)),false,next,write)){
                unavailable=true;
                return false;
            }
            compact=std::move(next);output=std::move(write);capacity=size;
        }
        quiet=capacity>std::max(512u,4*n)?quiet+1:0;
        return true;
    }
    void idle(){
        used=draws=candidates=hiZTexels=0;
        if(capacity&&++quiet>=30){compact.Reset();output.Reset();capacity=quiet=0;resetAtlas();}
    }
    // Both APIs use identical batch eligibility, offsets and source order.
    // Leave packet.hizRows at zero until a writable atlas actually exists.
    UINT makePacket(Packet& packet,UINT w,UINT h,const Camera& camera,
                    const InstanceCache& cache,const std::vector<Mesh*>& queue){
        used=draws=candidates=hiZTexels=0;
        packet={};
        if(!w||!h||cache.sharedPage>=cache.pages.size())return 0;
        packet.vp=camera.viewProj;packet.width=w;packet.height=h;
        packet.gusts=camera.windData.z>0;
        UINT groups=0,count=0,n=0;
        for(auto* m:queue){
            if(groups==maxBatches||count==maxDraws)break;
            if(m->page!=cache.sharedPage||!InstanceCache::candidate(*m))continue;
            UINT size=UINT(m->batch.size()+m->colors.size());
            if(m->sections.size()>maxDraws-count)continue;
            auto center=(m->bounds.lo+m->bounds.hi)*.5f;
            auto extent=(m->bounds.hi-m->bounds.lo)*.5f;
            if(!(extent.x>=0&&extent.y>=0&&extent.z>=0))continue;
            UINT first=count;
            auto append=[&](const Section& s){
                packet.commands[count++]={s.count?s.count:m->vertices,s.first,m->indexBuffer?1u:0u,0};
            };
            if(m->sections.empty())append({});
            else for(auto& s:m->sections)append(s);
            runs[groups]={m,first};
            packet.batches[groups++]={{center.x,center.y,center.z},m->start+UINT(m->shadows.size()),
                {extent.x,extent.y,extent.z},size,first,count-first,n,0};
            n+=size;
        }
        used=groups;
        candidates=n;
        return n;
    }
    void record(ID3D11Device* d,ID3D11DeviceContext* dc,ID3D11DepthStencilView* z,
                ID3D11RenderTargetView* color,UINT w,UINT h,UINT samples,const Camera& camera,
                const InstanceCache& cache,const std::vector<Mesh*>& queue){
        used=draws=candidates=hiZTexels=0;
        if(depthOwner.Get()!=z){depth.Reset();depthOwner.Reset();}
        if(samples!=1||!z||cache.sharedPage>=cache.pages.size()||queue.empty()||unavailable){
            idle();return;
        }
        auto* input=cache.pages[cache.sharedPage].input.Get();
        if(!input)return;
        Packet packet;
        const UINT n=makePacket(packet,w,h,camera,cache,queue);
        if(!n||!ensure(d,z,n)){used=candidates=0;return;}
        const auto plan=HiZPlan::choose(w,h,n);
        if(hierarchy(d,plan)){
            packet.hizRows=plan.rows;
            hiZTexels=plan.texels();
        }
        // No depth alias between the output merger and the compute pass.
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        dc->UpdateSubresource(constants.Get(),0,nullptr,&packet,0,0);
        dc->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        dc->CSSetSamplers(0,1,clampDepth.GetAddressOf());
        if(packet.hizRows){
            dc->CSSetShader(buildShader.Get(),nullptr,0);
            dc->CSSetShaderResources(0,1,depth.GetAddressOf());
            dc->CSSetUnorderedAccessViews(2,1,atlasWrite.GetAddressOf(),nullptr);
            dc->Dispatch((w+31)/32,(h+31)/32,1);
            ID3D11UnorderedAccessView* clear=nullptr;
            dc->CSSetUnorderedAccessViews(2,1,&clear,nullptr);
        }
        dc->CSSetShader(shader.Get(),nullptr,0);
        ID3D11ShaderResourceView* reads[]{depth.Get(),input,packet.hizRows?atlasRead.Get():nullptr};
        ID3D11UnorderedAccessView* writes[]{output.Get(),commands.Get()};
        dc->CSSetShaderResources(0,3,reads);
        dc->CSSetUnorderedAccessViews(0,2,writes,nullptr);
        dc->Dispatch(used,1,1);
        reads[0]=reads[1]=reads[2]=nullptr;writes[0]=writes[1]=nullptr;
        dc->CSSetUnorderedAccessViews(0,2,writes,nullptr);
        dc->CSSetShaderResources(0,3,reads);
        dc->CSSetShader(nullptr,nullptr,0);
        ID3D11Buffer* clearBuffer=nullptr;
        ID3D11SamplerState* clearSampler=nullptr;
        dc->CSSetConstantBuffers(0,1,&clearBuffer);
        dc->CSSetSamplers(0,1,&clearSampler);
        dc->OMSetRenderTargets(1,&color,z);
    }
    bool draw(ID3D11DeviceContext* dc,const Mesh& m,const Section& s){
        for(UINT i=0;i<used;++i)if(runs[i].mesh==&m){
            UINT part=m.sections.empty()?0u:UINT(&s-m.sections.data());
            UINT offset=(runs[i].first+part)*argStride;
            constexpr UINT stride=sizeof(Instance),zero=0;
            dc->IASetVertexBuffers(1,1,compact.GetAddressOf(),&stride,&zero);
            if(m.indexBuffer){
                dc->IASetIndexBuffer(m.indexBuffer.Get(),m.indexFormat,0);
                dc->DrawIndexedInstancedIndirect(arguments.Get(),offset);
            }else dc->DrawInstancedIndirect(arguments.Get(),offset);
            ++draws;
            return true;
        }
        return false;
    }
};
#endif
