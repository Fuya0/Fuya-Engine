// Native D3D12 queue and flip chain. D3D11On12 remains available for
// compatibility views, asset preparation and the ImGui editor.
#include "dx_rays.inl"

struct DxBridge {
    static bool setting(const wchar_t* key,const wchar_t* value){
        wchar_t buf[32]{};
        DWORD length=GetEnvironmentVariableW(key,buf,DWORD(std::size(buf)));
        return length>0&&length<std::size(buf)&&_wcsicmp(buf,value)==0;
    }
    struct Frame {
        ComPtr<ID3D12Resource> target12;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
        ComPtr<ID3D11Texture2D> back;
        ComPtr<ID2D1Bitmap1> target;
        ComPtr<ID3D11RenderTargetView> overlay;
    };
    // The presentation buffers are owned by DXGI. Uploads, command allocators
    // and shader-visible descriptors belong to submissions, never to a buffer index.
    // An outstanding frame retains everything referenced by its command lists.
    struct Slot {
        UINT64 pending{},frame{};
        ComPtr<ID3D12CommandAllocator> allocator,computeAllocator;
        // 0..3 scene/compute, 4 HUD and timestamp tail, 5 HUD before interop,
        // 6 capture, 7..11 additional scene segments.
        std::array<ComPtr<ID3D12GraphicsCommandList>,12> lists;
        ComPtr<ID3D12Resource> hudUpload;
        BYTE* hudData{};
        UINT hudSize{};
        ComPtr<ID3D12DescriptorHeap> tables,scratch;
        ComPtr<ID3D12Resource> upload;
        BYTE* cpu{};
        UINT usedBytes{},descriptors{};
        std::vector<ComPtr<IUnknown>> retained;
        std::vector<std::shared_ptr<void>> owners;
#ifdef FUYA_RAY_SHADERS
        std::vector<NativeRays::Slot> probes;
        UINT used{};
#endif
        // Reserve the original scene budget plus room for the two aligned
        // camera-local texture footprints (48 KiB and 64 KiB).
        static constexpr UINT staging=1024*1024+128*1024,entries=8192;
        void open(ID3D12Device* device){
            retained.clear();owners.clear();usedBytes=descriptors=0;
#ifdef FUYA_RAY_SHADERS
            used=0;
#endif
            if(!allocator)check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&allocator)),"Create frame allocator");
            else check(allocator->Reset(),"Reuse frame allocator");
            if(computeAllocator)check(computeAllocator->Reset(),"Reuse async allocator");
        }
        void resources(ID3D12Device* device){
            if(!tables){
                D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,entries,
                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
                check(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&tables)),"Frame descriptors");
            }
            if(!upload){
                upload=DxBridge::buffer(device,staging,true);
                D3D12_RANGE noRead{};
                check(upload->Map(0,&noRead,reinterpret_cast<void**>(&cpu)),"Map frame upload");
            }
        }
        UINT reserveUpload(size_t size,UINT alignment){
            UINT start=(usedBytes+alignment-1u)&~(alignment-1u);
            if(start>staging||size>staging-start)throw GraphicsError("Frame upload budget",E_OUTOFMEMORY);
            usedBytes=start+UINT(size);
            return start;
        }
        UINT write(const void* data,size_t size,UINT alignment=256){
            UINT start=reserveUpload(size,alignment);
            std::memcpy(cpu+start,data,size);
            return start;
        }
        ID3D12GraphicsCommandList* record(ID3D12Device* d,UINT i){
            const auto type=i==1?D3D12_COMMAND_LIST_TYPE_COMPUTE:D3D12_COMMAND_LIST_TYPE_DIRECT;
            if(i==1&&!computeAllocator)check(d->CreateCommandAllocator(type,IID_PPV_ARGS(&computeAllocator)),"Compute allocator");
            auto* alloc=i==1?computeAllocator.Get():allocator.Get();
            auto& list=lists[i];
            if(!list)check(d->CreateCommandList(0,type,alloc,nullptr,IID_PPV_ARGS(&list)),"Native commands");
            else check(list->Reset(alloc,nullptr),"Begin native list");
            return list.Get();
        }
    };
    static ComPtr<ID3D12Resource> buffer(ID3D12Device* d,UINT64 bytes,bool upload=false,
        D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE,
        D3D12_RESOURCE_STATES initial=D3D12_RESOURCE_STATE_COMMON){
        D3D12_HEAP_PROPERTIES heap{};heap.Type=upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=bytes;
        desc.Height=desc.SampleDesc.Count=1;desc.DepthOrArraySize=desc.MipLevels=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;desc.Flags=flags;
        ComPtr<ID3D12Resource> result;
        check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
            upload?D3D12_RESOURCE_STATE_GENERIC_READ:initial,nullptr,
            IID_PPV_ARGS(&result)),"Native buffer");
        return result;
    }
    ComPtr<ID3D12CommandQueue> asyncQueue;
    ComPtr<ID3D12Fence> asyncFence;
    UINT64 asyncSerial{};
    ComPtr<ID3D11On12Device2> sharing;
    std::array<Slot,3> pool;
    Slot* slot{};
    unsigned cursor{};
    FramePacing pacing{};
    FrameAdmission admission;
    RenderLoad load;
    std::chrono::steady_clock::time_point previous{};
    unsigned fixedLimit{};
    bool persistent{true},gpuBinding{true};
    int uma{-1},dedicatedMiB{-1};
    unsigned adapterIndex{~0u},adapterVendor{},adapterDevice{};
    static unsigned requestedAdapter(){
        wchar_t value[12]{};
        auto n=GetEnvironmentVariableW(L"FUYA_DXGI_ADAPTER",value,12);
        if(!n)return ~0u;
        if(n>5)throw std::invalid_argument("Invalid DXGI adapter index");
        unsigned index=0;
        for(DWORD i=0;i<n;++i){
            if(value[i]<L'0'||value[i]>L'9')throw std::invalid_argument("Invalid DXGI adapter index");
            index=index*10u+static_cast<unsigned>(value[i]-L'0');
        }
        return index;
    }
    UINT rateTier{},rateTile{},rateMode{};
    PipelineCache cache;
    ComPtr<ID3D11Resource> display;
    bool blocked{},forceAsync{},unified{};
    bool separate(UINT instances) const {
        // On small batches queue transitions can cost more than the cull itself.
        return asyncQueue&&(forceAsync||(!load.competition.shared&&instances>=load.asyncThreshold(unified)));
    }
    void submit(ID3D12GraphicsCommandList* list,bool async=false){
        ID3D12CommandList* packet[]{list};
        (async?asyncQueue.Get():queue.Get())->ExecuteCommandLists(1,packet);
    }
    // Count DIRECT batches where submitted, including the independent
    // graphics pass between compute signal and wait. Exclude HUD and COPY.
    void submitScene(UINT count,ID3D12CommandList* const* lists){
        const bool sample=pacing.nativeTiming&&!pacing.sceneSubmits;
        LARGE_INTEGER stamp{};
        if(sample){
            QueryPerformanceCounter(&stamp);
            pacing.firstSubmitQpc=stamp.QuadPart;
        }
        queue->ExecuteCommandLists(count,lists);
        if(sample){
            QueryPerformanceCounter(&stamp);
            pacing.firstReturnQpc=stamp.QuadPart;
        }
        ++pacing.sceneSubmits;
    }
    void submitScene(ID3D12CommandList* list){submitScene(1,&list);}
    // Only the consuming graphics work waits on the async queue. The two
    // monotonic fences have single producers, even after resizes and reloads.
    void dispatch(ID3D12GraphicsCommandList* computeList,ID3D12GraphicsCommandList* independent){
        check(queue->Signal(fence.Get(),++sequence),"Publish depth");
        check(asyncQueue->Wait(fence.Get(),sequence),"Read submitted depth");
        ++asyncSerial;
        submit(computeList,true);
        check(asyncQueue->Signal(asyncFence.Get(),asyncSerial),"Publish compute");
        submitScene(independent);
        check(queue->Wait(asyncFence.Get(),asyncSerial),"Consume compute");
        ++pacing.asyncDispatches;
    }

    ComPtr<ID3D12Device> device;
    ComPtr<IDXGIAdapter3> memoryAdapter;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<IDXGISwapChain3> chain;
    ComPtr<ID3D11On12Device> bridge;
    ComPtr<ID3D11DeviceContext> immediate;
    std::array<Frame,3> frames;
    unsigned backCount{2};
    unsigned chooseBuffers(IDXGIAdapter* card,HWND window,UINT w,UINT h)const{
        if(!memoryAdapter||uma!=0||fixedLimit==1)return 2;
        const auto monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
        if(!monitor)return 2;
        bool local=false;
        for(UINT i=0;;++i){
            ComPtr<IDXGIOutput> output;
            const HRESULT hr=card->EnumOutputs(i,&output);
            if(hr==DXGI_ERROR_NOT_FOUND)break;
            DXGI_OUTPUT_DESC info{};
            if(FAILED(hr)||FAILED(output->GetDesc(&info)))return 2;
            if(info.Monitor==monitor){local=true;break;}
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(FAILED(memoryAdapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))||
           info.CurrentUsage>=info.Budget)return 2;
        return FramePacing::swapCount(uma,local,fixedLimit,info.Budget-info.CurrentUsage,w,h);
    }
    ComPtr<ID3D12DescriptorHeap> swapViews;
    bool acquired{},directOutput{},uploads{};
    const bool allowDirect=!setting(L"FUYA_NATIVE_PRESENT",L"0");
    UINT width{},height{};
    void flush(){
        immediate->Flush();
        ++pacing.bridgeFlushes;
        uploads=false;
    }
    void acquire(ID2D1DeviceContext* painter){
        if(acquired)return;
        const auto start=Clock::now();
        ID3D11Resource* r=active->back.Get();
        bridge->AcquireWrappedResources(&r,1);
        painter->SetTarget(active->target.Get());
        acquired=true;++pacing.bridgeTargets;
        pacing.acquireMs+=elapsed(start);
    }
    Frame* active{};
    UINT64 sequence{};
    bool supported{},dxr{},compute{},reuse{};
    HANDLE event{},deadline{};
#ifdef FUYA_RAY_SHADERS
    NativeRays rays;
    ComPtr<ID3D12GraphicsCommandList4> commands;
#endif

    void init(ID3D11Device** legacy,ID3D11DeviceContext** dc){
        ComPtr<IDXGIFactory4> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"Create D3D12 factory");
        const auto requested=requestedAdapter();
        // Prefer a DXR adapter when available; otherwise retain DXGI display
        // order to avoid a discrete/integrated cross-adapter present.
        for(UINT i=0;;++i){
            ComPtr<IDXGIAdapter1> adapter;
            auto hr=factory->EnumAdapters1(i,&adapter);
            if(hr==DXGI_ERROR_NOT_FOUND)break;
            check(hr,"Enumerate D3D12 adapters");
            DXGI_ADAPTER_DESC1 desc{};check(adapter->GetDesc1(&desc),"Read D3D12 adapter");
            if(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)continue;
            if(requested!=~0u&&requested!=i)continue;
            ComPtr<ID3D12Device> candidate;
            if(FAILED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&candidate))))continue;
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 caps{};
            bool ray=SUCCEEDED(candidate->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&caps,sizeof(caps)))&&
                     caps.RaytracingTier>=D3D12_RAYTRACING_TIER_1_0;
            if(!device||ray){
                device=candidate;
                memoryAdapter.Reset();
                adapter.As(&memoryAdapter); // optional, only queried during startup
                dedicatedMiB=static_cast<int>(desc.DedicatedVideoMemory>>20);
                adapterIndex=i;adapterVendor=desc.VendorId;adapterDevice=desc.DeviceId;
            }
            if(ray){supported=true;break;}
        }
        check(device?S_OK:DXGI_ERROR_UNSUPPORTED,"Find D3D12 hardware");
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)),"Create D3D12 queue");
        check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"Create D3D12 fence");
        event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event)throw GraphicsError("Create D3D12 fence event",HRESULT_FROM_WIN32(GetLastError()));
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
        // A normal 16 ms timeout can span two scheduler ticks on Windows.
        // Keep timing local to this queue. Older systems use the event alone.
        deadline=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                      SYNCHRONIZE|TIMER_MODIFY_STATE);
#endif
        IUnknown* queues[]{queue.Get()};
        check(D3D11On12CreateDevice(device.Get(),D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,queues,1,0,
            legacy,dc,nullptr),"Create D3D11On12 device");
        check((*legacy)->QueryInterface(IID_PPV_ARGS(&bridge)),"Query D3D11On12");
        immediate=*dc;
        D3D12_FEATURE_DATA_ARCHITECTURE arch{};
        if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE,&arch,sizeof(arch)))){
            unified=arch.UMA!=0;uma=int(unified);
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS6 rates{};
        if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6,&rates,sizeof(rates)))){
            rateTier=UINT(rates.VariableShadingRateTier);
            rateTile=rates.ShadingRateImageTileSize;
        }
        // Fixed-quality captures opt out by default. Auto is load-sensitive.
        rateMode=setting(L"FUYA_VRS",L"auto")?3u:setting(L"FUYA_VRS",L"2")?2u:
                 setting(L"FUYA_VRS",L"1")?1u:0u;
        gpuBinding=!setting(L"FUYA_GPU_MATERIALS",L"0");
        for(auto [arg,n]:{std::pair{L"1",1u},std::pair{L"2",2u},std::pair{L"3",3u}})
            if(setting(L"FUYA_QUEUE_LIMIT",arg))fixedLimit=n;
        persistent=!setting(L"FUYA_RESIDENT",L"0");
        forceAsync=setting(L"FUYA_ASYNC",L"1");
        blocked=setting(L"FUYA_NATIVE",L"0")||FAILED(bridge.As(&sharing));
        if(!blocked&&!setting(L"FUYA_ASYNC",L"0")){
            desc.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
            if(FAILED(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&asyncQueue)))||
               FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&asyncFence))))asyncQueue.Reset();
        }
    }
    using Clock=std::chrono::steady_clock;
    Clock::time_point admissionStart{};
    UINT64 armed{},draining{};
    FrameWake wake;
    bool warned{};
    static double elapsed(Clock::time_point start){
        return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
    UINT64 completedValue(){
        auto done=fence->GetCompletedValue();
        if(done==UINT64_MAX)throw GraphicsError("D3D12 device removed",DXGI_ERROR_DEVICE_REMOVED);
        return done;
    }
    // One active registration per target, independent of the number of
    // retries. A prior event (e.g. after a resize) can still wake us early.
    // Only GetCompletedValue authorizes reuse.
    double paceInput(double renderMs,int pending,double& request){
        if(!deadline||active||draining||admissionStart!=Clock::time_point{})return 0;
        const double part=wake.plan(pacing,renderMs,pending);
        if(!part)return 0;
        const auto target=pool[admission.barrierIndex(cursor)].pending;
        // UINT64_MAX (device removal) also skips this optional delay.
        // tryBegin owns device recovery and the authoritative fence check.
        if(!target||fence->GetCompletedValue()>=target)return 0;
        // Reuse the same auto-reset event as admit(). If the timer wins,
        // its outstanding fence registration remains valid for waitSlice.
        if(armed!=target){
            if(FAILED(fence->SetEventOnCompletion(target,event)))return 0;
            armed=target;
        }
        LARGE_INTEGER due{};
        due.QuadPart=-static_cast<LONGLONG>(part*10000);
        const auto start=Clock::now();
        if(!SetWaitableTimer(deadline,&due,0,nullptr,nullptr,FALSE))return 0;
        request=part;
        const HANDLE handles[]{event,deadline};
        const DWORD result=MsgWaitForMultipleObjectsEx(2,handles,4,QS_INPUT|QS_POSTMESSAGE,MWMO_INPUTAVAILABLE);
        const auto duration=elapsed(start);
        const bool timed=result==WAIT_OBJECT_0+1;
        if(!timed)CancelWaitableTimer(deadline);
        wake.observe(part,duration,timed);
        return duration;
    }
    UINT64 waitSlice(UINT64 target,unsigned budget){
        if(!budget)return completedValue();
        if(armed!=target){
            auto hr=fence->SetEventOnCompletion(target,event);
            if(FAILED(hr)){
                // The kernel can run out of event registration storage. Fall
                // back to a bounded poll rather than releasing a live slot.
                check(device->GetDeviceRemovedReason(),"Register queue completion");
                Sleep((std::min)(budget,2u));
                return completedValue();
            }
            armed=target;
        }
        DWORD result;
        LARGE_INTEGER due{};due.QuadPart=-10000LL*budget;
        if(deadline&&SetWaitableTimer(deadline,&due,0,nullptr,nullptr,FALSE)){
            const HANDLE handles[]{event,deadline};
            result=WaitForMultipleObjects(2,handles,FALSE,budget);
            if(result==WAIT_OBJECT_0+1)result=WAIT_TIMEOUT;
            else CancelWaitableTimer(deadline);
        }else result=WaitForSingleObject(event,budget);
        if(result!=WAIT_OBJECT_0){
            check(device->GetDeviceRemovedReason(),"Inspect D3D12 queue");
            if(result!=WAIT_TIMEOUT)throw GraphicsError("Wait for queue event",E_FAIL);
        }
        return completedValue();
    }
    // Explicit unload/teardown has no next frame. Never interpret an elapsed
    // deadline as device loss or as permission to destroy live resources.
    [[noreturn]] void timeout(const char* phase,UINT64 target,UINT64 done,double ms)const{
        char text[256]{};
        std::snprintf(text,sizeof(text),
            "D3D12 %s timeout %.1fms target=%llu done=%llu frame=%llu async=%llu/%llu",
            phase,ms,target,done,pacing.fenceFrame,
            asyncFence?asyncFence->GetCompletedValue():0ull,asyncSerial);
        OutputDebugStringA(text);OutputDebugStringA("\n");
        throw GraphicsError(text,HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    void wait(UINT64 value,unsigned limit=FramePacing::timeoutMs){
        if(!value)return;
        auto done=completedValue();
        const auto start=Clock::now();
        while(done<value){
            const double ms=elapsed(start);
            if(ms>=limit)timeout(draining?"drain":"unload",value,done,ms);
            done=waitSlice(value,FramePacing::slice(limit-static_cast<unsigned>(ms)));
        }
    }
    // Freeze the admission decision across retries: do not rotate the ring,
    // submit, open an allocator or advance the frame counter while blocked.
    bool admit(unsigned waitMs){
        const auto entered=Clock::now();
        auto done=completedValue();
        if(admissionStart==Clock::time_point{}){
            const double priorWait=pacing.fenceMs;
            pacing={};warned=false;
            LARGE_INTEGER qpc{};QueryPerformanceCounter(&qpc);
            pacing.waitStartQpc=std::uint64_t(qpc.QuadPart);
            pacing.adapterIndex=adapterIndex;pacing.adapterVendor=adapterVendor;pacing.adapterDevice=adapterDevice;
            pacing.uma=uma;pacing.dedicatedMiB=dedicatedMiB;pacing.vrsTier=rateTier;
            pacing.swapBuffers=backCount;
            admissionStart=entered;
            for(const auto& s:pool)if(s.pending>done)++pacing.depth;
            const double interval=previous==Clock::time_point{}?0:
                std::chrono::duration<double,std::milli>(admissionStart-previous).count();
            previous=admissionStart;
            // Keep two frames of overlap during sustained node sharing. Never
            // drain the ring or override a developer-selected latency mode.
            const unsigned limit=fixedLimit?fixedLimit:(load.competition.shared?2u:0u);
            pacing.limit=admission.update(interval,priorWait,pacing.depth,limit);
            pacing.changes=admission.changes;
            const auto& gate=pool[admission.barrierIndex(cursor)];
            const auto& next=pool[cursor];
            pacing.planFence(gate.pending,gate.frame,next.pending,next.frame,done);
        }
        if(draining&&pacing.fenceTarget!=draining){
            UINT64 last=0;
            for(const auto& s:pool)last=(std::max)(last,s.frame);
            pacing.drainFence(draining,last);
        }
        auto status=pacing.observeFence(done,elapsed(admissionStart));
        auto budget=FramePacing::slice(waitMs);
        if(status==FenceStatus::Blocked&&budget){
            const auto sliceStart=Clock::now();
            done=waitSlice(pacing.fenceTarget,budget);
            if(elapsed(sliceStart)>budget+2.)++pacing.fenceOvershoots;
            status=pacing.observeFence(done,elapsed(admissionStart));
        }
        if(status==FenceStatus::Timeout)
            timeout("admission",pacing.fenceTarget,done,pacing.fenceMs);
        if(status!=FenceStatus::Reached){
            if(!warned&&pacing.fenceMs>=250.){
                warned=true;
                OutputDebugStringA("Fuya: D3D12 admission delayed; retaining in-flight resources.\n");
            }
            ++pacing.fenceDeferrals;
            return false;
        }
        LARGE_INTEGER qpc{};QueryPerformanceCounter(&qpc);
        pacing.waitEndQpc=std::uint64_t(qpc.QuadPart);
        for(const auto& s:pool)if(s.pending>done)++pacing.after;
        admissionStart={};
        return true;
    }
    void release(ID3D12GraphicsCommandList* tail=nullptr){
        if(!active)return;
        bool dirty=acquired||display||uploads;
#ifdef FUYA_RAY_SHADERS
        for(auto& pass:slot->probes)if(pass.acquired){
            bridge->ReleaseWrappedResources(pass.wrapped.GetAddressOf(),1);
            pass.acquired=false;dirty=true;
        }
#endif
        if(display){
            bridge->ReleaseWrappedResources(display.GetAddressOf(),1);
            display.Reset();
        }
        if(acquired){
            ID3D11Resource* r=active->back.Get();
            bridge->ReleaseWrappedResources(&r,1);
            acquired=false;
        }
        if(dirty)flush();
        if(tail)submit(tail);
        active=nullptr;
        pacing.psoHits=cache.hits;pacing.psoMisses=cache.misses;
        check(queue->Signal(fence.Get(),++sequence),"Finish D3D12 frame");
        if(pacing.firstSubmitQpc){
            LARGE_INTEGER stamp{};
            QueryPerformanceCounter(&stamp);
            pacing.signalQpc=stamp.QuadPart;
        }
        slot->pending=sequence;
    }
    void startDrain(){
        if(draining)return;
        release();
        immediate->Flush();
        // Also cover exceptional exits after ExecuteCommandLists on the
        // compute queue but before its normal dependency was published.
        if(asyncQueue&&asyncSerial){
            check(asyncQueue->Signal(asyncFence.Get(),++asyncSerial),"Drain compute submissions");
            check(queue->Wait(asyncFence.Get(),asyncSerial),"Join compute at drain");
        }
        check(queue->Signal(fence.Get(),++sequence),"Drain D3D12 queue");
        draining=sequence;
    }
    void finishDrain(){
        if(!draining||completedValue()<draining)throw std::logic_error("Incomplete D3D12 drain");
        for(auto& frame:frames){
            frame.target12.Reset();
            frame.target.Reset();
            frame.overlay.Reset();
            frame.back.Reset();
        }
        immediate->Flush();
        for(auto& s:pool){
            s.owners.clear();s.retained.clear();s.pending=s.frame=0;
        }
        previous=admissionStart={};
        admission={};load={};wake={};draining=0;
    }
    // Owner retains the entire Surface on failure. Constructor failures
    // cannot have submitted a frame, so the destructor never needs a wait.
    bool retire(unsigned budget)noexcept{
        try{
            startDrain();
            if(!budget&&completedValue()<draining)return false;
            wait(draining,budget);
            finishDrain();
            return true;
        }catch(const std::exception& e){
            if(FAILED(device->GetDeviceRemovedReason())||fence->GetCompletedValue()==UINT64_MAX)
                return true;
            if(budget){OutputDebugStringA(e.what());OutputDebugStringA("\n");}
            return false;
        }
    }
    ~DxBridge(){
        if(deadline)CloseHandle(deadline);
        if(event)CloseHandle(event);
    }
    void bind(IDXGISwapChain1* swap,ID3D11Device* legacy,ID2D1DeviceContext* painter,const D2D1_BITMAP_PROPERTIES1& props){
        if(!chain)check(swap->QueryInterface(IID_PPV_ARGS(&chain)),"Query D3D12 swap chain");
        if(!swapViews){
            D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,UINT(frames.size()),
                D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
            check(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&swapViews)),"Create native swap descriptors");
        }
        const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for(UINT i=0;i<backCount;++i){
            auto& frame=frames[i];
            auto& buffer=frame.target12;
            check(swap->GetBuffer(i,IID_PPV_ARGS(&buffer)),"Get D3D12 back buffer");
            auto size=buffer->GetDesc();width=UINT(size.Width);height=size.Height;
            frame.rtv={swapViews->GetCPUDescriptorHandleForHeapStart().ptr+SIZE_T(i)*stride};
            device->CreateRenderTargetView(buffer.Get(),nullptr,frame.rtv);
            D3D11_RESOURCE_FLAGS flags{};flags.BindFlags=D3D11_BIND_RENDER_TARGET;
            // Both ends of the interop interval are PRESENT. The native
            // pass does its own PRESENT -> RTV -> PRESENT transitions.
            check(bridge->CreateWrappedResource(buffer.Get(),&flags,D3D12_RESOURCE_STATE_PRESENT,
                D3D12_RESOURCE_STATE_PRESENT,IID_PPV_ARGS(&frame.back)),"Wrap D3D12 swap target");
            ID3D11Resource* initial=frame.back.Get();
            bridge->ReleaseWrappedResources(&initial,1);
            check(legacy->CreateRenderTargetView(frame.back.Get(),nullptr,&frame.overlay),"Create D3D12 overlay");
            ComPtr<IDXGISurface> surface;
            check(frame.back.As(&surface),"Get D3D12 HUD surface");
            check(painter->CreateBitmapFromDxgiSurface(surface.Get(),&props,&frame.target),"Wrap D3D12 HUD");
        }
        // A new wrapped resource is initially acquired by D3D11On12.
        immediate->Flush();
    }
    void begin(UINT64 frameNumber){
        auto ms=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
        slot=&pool[cursor];
        slot->frame=frameNumber;
        cursor=(cursor+1)%UINT(pool.size());
        const auto ready=Clock::now();
        slot->open(device.Get());
        const auto opened=Clock::now();
        auto& frame=frames[chain->GetCurrentBackBufferIndex()];
        active=&frame;dxr=compute=reuse=false;
        directOutput=false;
        pacing.allocatorMs=ms(ready,opened);
    }
#ifdef FUYA_RAY_SHADERS
    bool trace(ID3D11Device* legacy,ID3D11DeviceContext* deferred,const NativeRays::Vec& grid,
               const NativeRays::Vec& config,std::span<const NativeRays::Vec> packed){
        if(rays.disabled||!active||this->slot->used>=4||config.x<1||config.y<1||config.y>12||packed.empty())return false;
        try{
            if(!rays.attempted)rays.init(device.Get(),supported&&!setting(L"FUYA_DXR",L"0"),cache);
            auto& f=*this->slot;
            if(f.used==f.probes.size())f.probes.emplace_back();
            auto& probe=f.probes[f.used++];
            probe.target(device.Get(),legacy,bridge.Get(),24*UINT(config.y));
            // Exact scene bytes include all BVH bounds, relative vertices and
            // colours. A rebase or a changed probe lattice invalidates reuse.
            bool same=probe.sameScene(packed);
            if(same&&probe.sameRays(grid,config))reuse=true;
            else{
                if(!commands)check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,f.allocator.Get(),nullptr,
                                    IID_PPV_ARGS(&commands)),"Create D3D12 command list");
                else check(commands->Reset(f.allocator.Get(),nullptr),"Reset D3D12 command list");
                rays.record(commands.Get(),probe,grid,config,packed,!same);
                check(commands->Close(),"Record D3D12 ray commands");
                // Ordered after the frame timestamp and before the shared raster
                // pass. The hit cache remains acquired through ExecuteCommandList.
                flush();
                ID3D12CommandList* lists[]{commands.Get()};
                queue->ExecuteCommandLists(1,lists);
                probe.ready=true;probe.grid=grid;probe.config=config;
            }
            bridge->AcquireWrappedResources(probe.wrapped.GetAddressOf(),1);
            probe.acquired=true;
            deferred->PSSetShaderResources(18,1,probe.view.GetAddressOf());
            dxr=rays.pipeline!=nullptr;compute=!dxr;
            return true;
        }catch(const GraphicsError& e){
            commands.Reset();
            if(deviceLost(e.code))throw;
            OutputDebugStringA(e.what());
            rays.disabled=true;
            return false;
        }
    }
#endif
};
// Bind only for the duration of the owning Canvas::spatial call. Multiple
// windows may be driven by the same thread and own different queues.
thread_local DxBridge* currentBridge{};
struct RayScope {
    DxBridge* previous=currentBridge;
    explicit RayScope(DxBridge* owner){currentBridge=owner;}
    ~RayScope(){currentBridge=previous;}
};
#ifdef FUYA_RAY_SHADERS
template<class Camera,class Scene>
bool bindDxrHits(ID3D11Device* d,ID3D11DeviceContext* dc,const Camera& camera,const Scene& scene){
    return currentBridge&&currentBridge->trace(d,dc,camera.gridOrigin,camera.rayConfig,scene.packed);
}
#else

template<class... T> bool bindDxrHits(const T&...){return false;}
#endif
