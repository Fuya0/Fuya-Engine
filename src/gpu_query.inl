// The primary render path records the scene, composition and frame-end
// timestamps directly on the graphics queue. Its submission fence protects
// the readback slot. Mixed editor views keep the D3D11 query envelope.
class NativeStamps {
    static constexpr UINT count=12, marks=8;
    static constexpr UINT stride=marks+1;
    using Ticks=std::array<UINT64,stride>;
    // A delayed readback must keep the calibration used at submission.
    struct Slot {std::uint64_t serial{};UINT next{};GpuClockSample calibration{};};
    std::array<Slot,count> slots_{};
    UINT active_=count,cursor_{};
    UINT64 frequency_{};
    GpuClockSample correlation_{};
    std::uint64_t refreshAt_{};
    void calibrate() {
        LARGE_INTEGER now{},freq{};
        if(!QueryPerformanceCounter(&now)||std::uint64_t(now.QuadPart)<refreshAt_)return;
        correlation_={};
        if(!QueryPerformanceFrequency(&freq)||freq.QuadPart<=0)return;
        refreshAt_=std::uint64_t(now.QuadPart+freq.QuadPart/2);
        UINT64 gpu{},cpu{};
        if(SUCCEEDED(queue_->GetClockCalibration(&gpu,&cpu))&&cpu)
            correlation_={gpu,cpu,frequency_,std::uint64_t(freq.QuadPart)};
    }
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12QueryHeap> queries_;
    ComPtr<ID3D12Resource> results_;

    bool init(ID3D12Device* device,ID3D12CommandQueue* queue){
        if(device_.Get()==device&&queue_.Get()==queue)return results_!=nullptr;
        for(auto& slot:slots_)if(slot.serial)return false;
        device_=device;queue_=queue;correlation_={};refreshAt_=0;
        queries_.Reset();results_.Reset();
        if(queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT||
           FAILED(queue->GetTimestampFrequency(&frequency_))||!frequency_)return false;
        D3D12_QUERY_HEAP_DESC h{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,count*stride,0};
        if(FAILED(device->CreateQueryHeap(&h,IID_PPV_ARGS(&queries_))))return false;
        D3D12_HEAP_PROPERTIES mem{};
        mem.Type=D3D12_HEAP_TYPE_READBACK;
        mem.CreationNodeMask=mem.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=count*sizeof(Ticks);desc.Height=1;
        desc.DepthOrArraySize=desc.MipLevels=1;
        desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return SUCCEEDED(device->CreateCommittedResource(&mem,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&results_)));
    }
public:
    bool start(ID3D12Device* device,ID3D12CommandQueue* queue,std::uint64_t serial){
        if(!device||!queue||!serial||active_!=count||!init(device,queue))return false;
        for(auto& s:slots_)if(s.serial==serial)return false;
        for(UINT i=0;i<count;++i){
            UINT slot=(cursor_+i)%count;
            if(slots_[slot].serial)continue;
            calibrate();
            slots_[slot]={serial,0,correlation_};active_=slot;cursor_=(slot+1)%count;
            return true;
        }
        return false;
    }
    void mark(ID3D12GraphicsCommandList* list,UINT index){
        if(active_==count)return;
        auto& s=slots_[active_];
        // Resolving a partially initialized query range is invalid. Retain
        // any issued queries until the enclosing frame retires.
        if(!list||index!=s.next||index>=marks){s.next=stride+1;return;}
        list->EndQuery(queries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,active_*stride+index);
        if(++s.next==marks)
            list->ResolveQueryData(queries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,active_*stride,
                                   marks,results_.Get(),active_*sizeof(Ticks));
    }
    void frameEnd(ID3D12GraphicsCommandList* list){
        if(active_==count||slots_[active_].next!=marks||!list)return;
        // This list is submitted after any HUD flush, before the slot fence.
        // Never resolve an uninitialized query if recording was interrupted.
        const UINT index=active_*stride+marks;
        list->EndQuery(queries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,index);
        list->ResolveQueryData(queries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,index,1,
                               results_.Get(),SIZE_T(index)*sizeof(UINT64));
        ++slots_[active_].next;
    }
    void cancel(){ // Only when the owning list is discarded before submission.
        if(active_!=count)slots_[active_]={};
        seal();
    }
    void seal(){active_=count;}
    void retire(std::uint64_t serial){
        for(auto& s:slots_)if(s.serial==serial){s={};return;}
    }
    bool durations(std::uint64_t serial,std::array<float,marks-1>& phases,float* full=nullptr,GpuTiming* details=nullptr) const{
        for(UINT i=0;i<count;++i){
            auto& slot=slots_[i];
            const UINT n=full?stride:marks;
            if(slot.serial!=serial||slot.next!=n)continue;
            D3D12_RANGE range{i*sizeof(Ticks),i*sizeof(Ticks)+n*sizeof(UINT64)};
            void* memory{};
            if(FAILED(results_->Map(0,&range,&memory)))return false;
            Ticks t{};
            std::memcpy(t.data(),static_cast<const unsigned char*>(memory)+range.Begin,n*sizeof(UINT64));
            D3D12_RANGE empty{};
            results_->Unmap(0,&empty);
            if(t[marks-1]<=t.front()||!std::is_sorted(t.begin(),t.begin()+n))return false;
            if(details){
                // Match the actual query markers, not the time the host
                // observed their fence. No wait is introduced for telemetry.
                const auto& sample=slot.calibration;
                const auto start=sample.toQpc(t.front()),end=sample.toQpc(t[n-1]);
                if(start&&end>=start){
                    details->gpuStartQpc=start;
                    details->gpuEndQpc=end;
                    details->calibratedQpc=sample.cpu;
                }
            }
            if(full)*full=float(double(t.back()-t.front())*1000./double(frequency_));
            for(UINT j=0;j<marks-1;++j)
                phases[j]=float(double(t[j+1]-t[j])*1000./double(frequency_));
            return true;
        }
        return false;
    }
};

// Hardware counters are snapshots, not timings of an individual frame. Resolve
// against the actual rendering adapter (including on hybrid PCs). The render
// thread never waits for DXGI, a kernel counter, or a contended snapshot lock.
class GpuMonitor {
    using Clock=std::chrono::steady_clock;
    struct Snapshot {GpuHealth health;Clock::time_point at;};
    SRWLOCK lock_=SRWLOCK_INIT;
    Snapshot published_{},last_{};
    HANDLE stop_{};
    std::thread worker_;
    std::atomic<bool> enabled_{false};

    static void memory(IDXGIAdapter3* adapter,DXGI_MEMORY_SEGMENT_GROUP group,
                       float& used,float& budget) noexcept {
        DXGI_QUERY_VIDEO_MEMORY_INFO v{};
        if(adapter&&SUCCEEDED(adapter->QueryVideoMemoryInfo(0,group,&v))){
            used=float(double(v.CurrentUsage)/1048576.);
            budget=float(double(v.Budget)/1048576.);
        }
    }
#ifdef _D3DKMTHK_H_
    struct Nodes {
        // RunningTime uses the WDDM scheduler's 100 ns clock. Keep per-node
        // deltas; adding concurrent graphics/copy/video engines can exceed 100%.
        struct Times {LONGLONG all{-1},app{-1};ULONG switches{},client{};};
        std::uint64_t lastQpc{};
        std::array<Times,64> prev{};
        Clock::time_point at{};
        LUID luid{};
        unsigned count{};
        HMODULE module{};
        PFND3DKMT_QUERYSTATISTICS query{};

        explicit Nodes(LUID id) noexcept:luid(id) {
            module=LoadLibraryExW(L"gdi32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!module)return;
            auto entry=GetProcAddress(module,"D3DKMTQueryStatistics");
            static_assert(sizeof(entry)==sizeof(query));
            std::memcpy(&query,&entry,sizeof(query));
            D3DKMT_QUERYSTATISTICS a{};
            a.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;a.AdapterLuid=luid;
            if(query&&query(&a)>=0)
                count=std::min<unsigned>(a.QueryResult.AdapterInformation.NodeCount,unsigned(prev.size()));
        }
        ~Nodes(){if(module)FreeLibrary(module);}
        Nodes(const Nodes&)=delete;
        Nodes& operator=(const Nodes&)=delete;
        static float percent(LONGLONG old,LONGLONG now,double ticks) noexcept {
            if(old<0||now<old||ticks<=0)return -1;
            return float(std::min(100.,100.*double(now-old)/ticks));
        }
        void sample(GpuHealth& h) noexcept {
            if(!count)return;
            auto now=Clock::now();
            double ticks=std::chrono::duration<double>(now-at).count()*1e7;
            at=now;
            LARGE_INTEGER stamp{};QueryPerformanceCounter(&stamp);
            h.windowStart=lastQpc;lastQpc=h.windowEnd=std::uint64_t(stamp.QuadPart);
            LONGLONG best=0;
            for(unsigned i=0;i<count;++i){
                D3DKMT_QUERYSTATISTICS node{};
                node.Type=D3DKMT_QUERYSTATISTICS_NODE;
                node.AdapterLuid=luid;node.QueryNode.NodeId=i;
                if(query(&node)<0){prev[i]={};continue;}
                const auto& n=node.QueryResult.NodeInformation;
                Times t;
                t.all=n.GlobalInformation.RunningTime.QuadPart;
                D3DKMT_QUERYSTATISTICS app{};
                app.Type=D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
                app.AdapterLuid=luid;app.QueryProcessNode.NodeId=i;app.hProcess=GetCurrentProcess();
                t.switches=n.GlobalInformation.ContextSwitch;
                if(query(&app)>=0){
                    t.app=app.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
                    t.client=app.QueryResult.ProcessNodeInformation.ContextSwitch;
                }
                const float busy=percent(prev[i].all,t.all,ticks);
                if(busy>h.busyPct){
                    h.busyPct=busy;
                    h.processBusyPct=percent(prev[i].app,t.app,ticks);
                }
                if(busy>=0&&prev[i].app>=0&&t.app>=prev[i].app&&t.app-prev[i].app>best){
                    best=t.app-prev[i].app;
                    h.appNode=int(i);h.nodeBusyPct=busy;
                    h.nodeProcessPct=percent(prev[i].app,t.app,ticks);
                    h.nodeSwitches=t.switches>=prev[i].switches?int(t.switches-prev[i].switches):-1;
                    h.appSwitches=t.client>=prev[i].client?int(t.client-prev[i].client):-1;
                }
                prev[i]=t;
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM2_4) && DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_4
                // The driver may not expose a clock or sensor. Never substitute
                // the nominal clock, a neighbouring GPU, or a cached reading.
                const auto hz=n.NodePerfData.Frequency;
                if(i==0&&hz&&hz<100000000000ull)h.clockMHz=float(double(hz)*1e-6);
#endif
            }
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM2_4) && DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_4
            D3DKMT_QUERYSTATISTICS phys{};
            phys.Type=D3DKMT_QUERYSTATISTICS_PHYSICAL_ADAPTER;
            phys.AdapterLuid=luid;
            if(query(&phys)>=0){
                auto temp=phys.QueryResult.PhysAdapterInformation.AdapterPerfData.Temperature;
                if(temp&&temp<2000)h.temperatureC=float(temp)*.1f;
            }
#endif
        }
    };
#endif
    void run(IDXGIAdapter* adapter) noexcept {
        DXGI_ADAPTER_DESC desc{};
        if(FAILED(adapter->GetDesc(&desc)))return;
        ComPtr<IDXGIAdapter3> memoryAdapter;
        (void)adapter->QueryInterface(IID_PPV_ARGS(&memoryAdapter));
#ifdef _D3DKMTHK_H_
        Nodes nodes(desc.AdapterLuid);
#endif
        unsigned sequence=0;
        do{
            if(!enabled_.load(std::memory_order_relaxed)){
#ifdef _D3DKMTHK_H_
                nodes.prev={}; // Don't average over a disabled interval.
#endif
                continue;
            }
            Snapshot next{};
            auto& h=next.health;
            h.vendor=desc.VendorId;h.device=desc.DeviceId;h.sample=++sequence;
            memory(memoryAdapter.Get(),DXGI_MEMORY_SEGMENT_GROUP_LOCAL,h.localUsedMiB,h.localBudgetMiB);
            memory(memoryAdapter.Get(),DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,h.nonLocalUsedMiB,h.nonLocalBudgetMiB);
#ifdef _D3DKMTHK_H_
            nodes.sample(h);
#endif
            next.at=Clock::now();
            AcquireSRWLockExclusive(&lock_);
            published_=next;
            ReleaseSRWLockExclusive(&lock_);
        }while(WaitForSingleObject(stop_,250)==WAIT_TIMEOUT);
    }
public:
    void attach(IDXGIAdapter* adapter) noexcept {
        if(!adapter||stop_)return;
        stop_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!stop_)return;
        try{
            worker_=std::thread([this,owner=ComPtr<IDXGIAdapter>(adapter)]{run(owner.Get());});
        }catch(...){CloseHandle(stop_);stop_=nullptr;} // Optional diagnostics.
    }
    ~GpuMonitor(){
        if(stop_){SetEvent(stop_);worker_.join();CloseHandle(stop_);}
    }
    GpuHealth read(bool enabled) noexcept {
        if(!stop_)return {};
        enabled_.store(enabled,std::memory_order_relaxed);
        if(!enabled)return {};
        if(TryAcquireSRWLockShared(&lock_)){
            last_=published_;
            ReleaseSRWLockShared(&lock_);
        }
        auto h=last_.health;
        if(!h.sample)return {};
        h.ageMs=std::chrono::duration<float,std::milli>(Clock::now()-last_.at).count();
        return h.ageMs>1500.f?GpuHealth{}:h;
    }
};

// D3D11 timestamp intervals. The UI keeps the frame serial, so a delayed
// response still maps to its original CPU sample instead of a later frame.
// Never flush, poll in a loop, or overwrite a slot while its GPU work is live.
class GpuQueries {
    static constexpr unsigned ring=8, maxPasses=2, stampsPerPass=8;
    static constexpr unsigned queryCount=4+stampsPerPass*maxPasses;
    // Each spatial pass brackets the scheduled command lists with two immediate
    // timestamps. The interior boundaries execute on the scene context.
    static constexpr unsigned offset(unsigned pass){return 4+pass*stampsPerPass;}
    struct Record {
        GpuTiming value;
        ComPtr<ID3D11Query> interval;
        std::array<ComPtr<ID3D11Query>,queryCount> stamp;
        unsigned recorded{};
        bool live{},hasUI{};
        UINT64 directFence{};
    };
    std::array<Record,ring> pool_{};
    std::array<GpuTiming,ring> completed_{};
    GpuTiming current_{};
    Record* active_{};
    unsigned count_{};
    bool unsupported_{},deferred_{},direct_{};

    static bool init(ID3D11Device* device, Record& r) {
        if(r.interval)return true;
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if(FAILED(device->CreateQuery(&desc,&r.interval)))return false;
        desc.Query=D3D11_QUERY_TIMESTAMP;
        for(auto& q:r.stamp)if(FAILED(device->CreateQuery(&desc,&q)))return false;
        return true;
    }
    bool resolve(ID3D11DeviceContext* gpu,Record& r,UINT64 completed) {
        if(r.directFence){
            if(completed<r.directFence)return false;
            auto& value=r.value;
            std::array<float,7> phases{};
            if(completed==UINT64_MAX||!native.durations(value.frame,phases,&value.totalMs,&value)){
                value.status=GpuStatus::Disjoint;
                return true;
            }
            value.status=GpuStatus::Valid;
            value.spatialMs=0;
            for(float part:phases)value.spatialMs+=part;
            // A second compatibility view after a direct primary frame
            // shares the tail with the HUD. Never bill that work as UI.
            value.viewMs=value.passes==1?value.spatialMs:value.totalMs;
            if(value.passes==1)value.uiMs=std::max(0.f,value.totalMs-value.spatialMs);
            value.prepareMs=phases[0];value.shadowMs=phases[1];
            value.solidMs=phases[2];value.occlusionMs=phases[3];
            value.foliageMs=phases[4];value.overlayMs=phases[5];
            value.opaqueMs=phases[2]+phases[3]+phases[4]+phases[5];value.postMs=phases[6];
            return true;
        }
        constexpr auto async=D3D11_ASYNC_GETDATA_DONOTFLUSH;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info{};
        auto hr=gpu->GetData(r.interval.Get(),&info,sizeof(info),async);
        if(hr==S_FALSE)return false;
        auto& value=r.value;
        if(FAILED(hr)||info.Disjoint||!info.Frequency){
            value.status=GpuStatus::Disjoint;
            return true;
        }
        std::array<UINT64,queryCount> t{};
        for(unsigned i=0;i<offset(std::min(maxPasses,value.passes));++i) {
            if((r.recorded&(1u<<i))==0)continue;
            hr=gpu->GetData(r.stamp[i].Get(),&t[i],sizeof(UINT64),async);
            if(hr==S_FALSE)return false;
            if(FAILED(hr)){value.status=GpuStatus::Disjoint;return true;}
        }
        auto duration=[&](int a,int b){
            return t[b]<t[a]?-1.f:float(double(t[b]-t[a])*1000./double(info.Frequency));
        };
        value.totalMs=duration(0,3);
        if(value.totalMs<0){value.status=GpuStatus::Disjoint;return true;}
        value.status=GpuStatus::Valid;
        value.viewMs=r.hasUI?duration(0,1):value.totalMs;
        if(r.hasUI)value.uiMs=duration(1,2);
        if(value.passes>0&&value.passes<=maxPasses){
            value.spatialMs=0;
            std::array<float,stampsPerPass-1> phases{};
            bool complete=true;
            for(unsigned i=0;i<value.passes;++i){
                const auto first=offset(i);
                const auto mask=((1u<<stampsPerPass)-1)<<first;
                if(!(r.recorded&(1u<<(first+stampsPerPass-1)))||!(r.recorded&(1u<<first))){
                    value.spatialMs=-1;complete=false;break;
                }
                auto dt=duration(first,first+stampsPerPass-1);
                if(dt<0){value.spatialMs=-1;complete=false;break;}
                value.spatialMs+=dt;
                if((r.recorded&mask)!=mask){
                    // Only view zero may use native markers. For a mixed
                    // Scene/Game pair the second view adds its own D3D11 deltas.
                    complete=complete&&i==0&&native.durations(value.frame,phases);
                    if(complete){
                        // The interop envelope also includes direct queue hand-off
                        // and resolve cost on either side of the native markers.
                        float inside=0;for(float part:phases)inside+=part;
                        if(dt+.001f<inside){value.status=GpuStatus::Disjoint;return true;}
                        phases[0]+=std::max(0.f,dt-inside);
                    }
                    continue;
                }
                for(unsigned j=0;j<phases.size();++j){
                    auto ms=duration(first+j,first+j+1);
                    complete&=ms>=0;
                    phases[j]+=ms;
                }
            }
            if(complete){
                value.prepareMs=phases[0];value.shadowMs=phases[1];
                value.solidMs=phases[2];value.occlusionMs=phases[3];
                value.foliageMs=phases[4];value.overlayMs=phases[5];
                value.opaqueMs=phases[2]+phases[3]+phases[4]+phases[5];value.postMs=phases[6];
            }
        }
        return true;
    }
public:
    GpuMonitor monitor;
    NativeStamps native;
    GpuTiming current() const{return current_;}
    std::span<const GpuTiming> results() const{return {completed_.data(),count_};}
    void begin(ID3D11Device* device,ID3D11DeviceContext* gpu,std::uint64_t serial,bool enabled,bool software,
               bool defer=false,UINT64 completed=0) {
        count_=0;active_=nullptr;current_={};current_.frame=serial;
        direct_=false;deferred_=defer;
        current_.health=monitor.read(enabled&&!software);
        for(auto& r:pool_)if(r.live&&resolve(gpu,r,completed)){
            native.retire(r.value.frame);
            completed_[count_++]=r.value;
            r.live=false;
        }
        if(!enabled)return;
        if(software){current_.status=GpuStatus::Software;return;}
        for(auto& r:pool_)if(!r.live){
            current_.status=GpuStatus::Pending;
            r.hasUI=false;r.recorded=0;r.directFence=0;active_=&r;
            if(!defer)compatibility(gpu,device);
            return;
        }
        current_.status=GpuStatus::Busy;
    }
    // Pick the timer when the first actual pass is known. A 2D or editor
    // frame still has the complete compatibility query set available.
    void compatibility(ID3D11DeviceContext* gpu,ID3D11Device* device=nullptr){
        if(!active_||direct_||active_->recorded)return;
        deferred_=false;
        ComPtr<ID3D11Device> owner;
        if(!device&&!active_->interval){gpu->GetDevice(&owner);device=owner.Get();}
        if(unsupported_||!init(device,*active_)){
            unsupported_=true;active_=nullptr;
            current_.status=GpuStatus::Unsupported;
            return;
        }
        active_->recorded=9u;
        gpu->Begin(active_->interval.Get());
        gpu->End(active_->stamp[0].Get());
    }
    bool direct(){
        if(!deferred_||!active_)return false;
        direct_=true;deferred_=false;
        return true;
    }
    bool directActive()const{return direct_&&active_;}
    void temporal(unsigned age,unsigned edge,unsigned taps){
        current_.reconstructedEdge=std::max(current_.reconstructedEdge,edge);
        current_.ambientSamples=std::max(current_.ambientSamples,taps);
        current_.temporalViews++;
        current_.historyFrames=std::max(current_.historyFrames,age);
    }
    void geometry(unsigned instances,unsigned reused,unsigned bytes,unsigned postPasses){
        current_.instances+=instances;
        current_.cachedInstances+=reused;
        current_.instanceBytes+=bytes;
        current_.postPasses+=postPasses;
    }
    void pathLighting(unsigned steps,unsigned rays,unsigned triangles,unsigned nodes){
        current_.giBounces=std::max(current_.giBounces,steps);
        current_.traceRays+=rays;current_.traceTriangles+=triangles;current_.traceNodes+=nodes;
    }
    void virtualStats(unsigned visible,unsigned culled,unsigned resident,unsigned transfers,unsigned fallbacks,
                      unsigned geoBytes,unsigned pages,unsigned uploads,unsigned misses,unsigned pageBytes){
        current_.clusterVisible+=visible;current_.clusterCulled+=culled;
        current_.clusterResident=std::max(current_.clusterResident,resident);
        current_.clusterUploads+=transfers;current_.clusterFallbacks+=fallbacks;current_.clusterBytes+=geoBytes;
        current_.virtualPages=std::max(current_.virtualPages,pages);
        current_.virtualUploads+=uploads;current_.virtualMisses+=misses;
        current_.virtualBytes=std::max(current_.virtualBytes,pageBytes);
    }
    void illumination(unsigned cascades,unsigned draws,unsigned probes,unsigned fog){
        current_.shadowCascades+=cascades;current_.shadowDraws+=draws;
        current_.probeCount+=probes;current_.fogSteps+=fog;
    }
    void terrain(unsigned pages,unsigned uploads,unsigned releases,unsigned bytes,unsigned draws){
        current_.terrainPages=pages;
        current_.pageUploads+=uploads;
        current_.pageReleases+=releases;
        current_.terrainBytes=bytes;
        current_.pageDraws+=draws;
    }
    void targets(const RenderPlan& plan){current_.viewTargetBytes+=plan.targetBytes();}
    void schedule(const RenderWork& w){
        auto& sum=current_.work;
        sum.candidates+=w.candidates;sum.rejected+=w.rejected;sum.groups+=w.groups;sum.jobs+=w.jobs;
        sum.graphPasses+=w.graphPasses;sum.commandLists+=w.commandLists;sum.workerLists+=w.workerLists;
        sum.indirectDraws+=w.indirectDraws;sum.occlusionCandidates+=w.occlusionCandidates;
        sum.hiZLevels=std::max(sum.hiZLevels,w.hiZLevels);sum.hiZTexels+=w.hiZTexels;
        sum.lodTests+=w.lodTests;sum.lodReduced+=w.lodReduced;sum.lodTrianglesSaved+=w.lodTrianglesSaved;
        sum.mergedDraws+=w.mergedDraws;sum.mergedShadows+=w.mergedShadows;sum.bindsSkipped+=w.bindsSkipped;
    }
    void cache(const RenderCacheStats& stats){current_.cache=stats;}
    void stamp(ID3D11DeviceContext* gpu,unsigned index){
        if(direct_)return;
        active_->recorded|=1u<<index;
        gpu->End(active_->stamp[index].Get());
    }
    // D3D11 records interior markers before submission. D3D11On12 writes
    // them directly between the two outer timestamps. Keep the pass index
    // stable until the final marker has been issued in either mode.
    void mark(ID3D11DeviceContext* scene,unsigned boundary){
        if(active_&&current_.passes<maxPasses&&boundary<stampsPerPass-2)
            stamp(scene,offset(current_.passes)+1+boundary);
    }
    void beginSpatial(ID3D11DeviceContext* gpu) {
        compatibility(gpu);
        if(active_&&current_.passes<maxPasses)stamp(gpu,offset(current_.passes));
    }
    void endSpatial(ID3D11DeviceContext* gpu,unsigned draws,unsigned triangles) {
        current_.draws+=draws;current_.triangles+=triangles;
        if(active_&&current_.passes<maxPasses)stamp(gpu,offset(current_.passes+1)-1);
        ++current_.passes;
    }
    void ui(ID3D11DeviceContext* gpu,bool start) {
        if(!active_)return;
        active_->hasUI=true;
        stamp(gpu,start?1:2);
    }
    void end(ID3D11DeviceContext* gpu,ID3D12GraphicsCommandList* tail=nullptr,UINT64 ready=0) {
        if(!active_)return;
        if(direct_){
            if(!tail||!ready)throw std::logic_error("Missing native timestamp retirement");
            native.frameEnd(tail);
            active_->directFence=ready;
        }else{
            compatibility(gpu);
            if(!active_)return;
            gpu->End(active_->stamp[3].Get());
            gpu->End(active_->interval.Get());
        }
        native.seal();
        active_->value=current_;active_->live=true;active_=nullptr;
    }
};
