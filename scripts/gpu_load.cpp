// Isolated, opt-in DIRECT queue contention fixture. References:
// https://github.com/microsoft/DirectX-Graphics-Samples/tree/master/Samples/Desktop/D3D12HelloWorld
// https://learn.microsoft.com/windows/win32/direct3d12/timing
// No swap chain, priority change, busy spin or system-wide timer changes.
#define NOMINMAX
#include <windows.h>
#if __has_include(<d3dkmthk.h>)
#include <d3dkmthk.h>
#endif
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

#pragma comment(lib,"d3d12.lib")
#pragma comment(lib,"d3dcompiler.lib")
#pragma comment(lib,"dxgi.lib")

namespace {
using Microsoft::WRL::ComPtr;
using Tick = long long;
constexpr UINT width=960, height=540, maxDraws=96;
constexpr DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM;
void require(bool ok,const char* msg) { if(!ok)throw std::runtime_error(msg); }
void check(HRESULT hr,const char* msg) {
    if(FAILED(hr)){
        std::ostringstream s;
        s<<msg<<" (0x"<<std::hex<<static_cast<unsigned>(hr)<<")";
        throw std::runtime_error(s.str());
    }
}
struct Handle {
    HANDLE h;
    explicit Handle(HANDLE value):h(value){ require(h!=nullptr,"Handle creation failed"); }
    Handle(const Handle&)=delete;
    ~Handle(){CloseHandle(h);}
};
Tick now(){
    LARGE_INTEGER v{};
    require(QueryPerformanceCounter(&v)!=0,"QPC unavailable");
    return v.QuadPart;
}
struct Clock {
    Tick hz{};
    Clock(){
        LARGE_INTEGER v{};
        require(QueryPerformanceFrequency(&v)!=0&&v.QuadPart>0,"QPC frequency unavailable");
        hz=v.QuadPart;
    }
    double seconds(Tick ticks)const{return double(ticks)/double(hz);}
    Tick deadline(Tick start,Tick slot,int rate)const{return start+(slot*hz+rate-1)/rate;}
    Tick due(Tick start,Tick stamp,int rate)const{return (stamp-start)*rate/hz;}
};
UINT number(std::string_view s,UINT lo,UINT hi){
    UINT v{};
    auto r=std::from_chars(s.data(),s.data()+s.size(),v);
    require(r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&v>=lo&&v<=hi,"Invalid numeric option");
    return v;
}
void publish(const char* file,const std::string& text){
    const std::string temp=std::string(file)+".tmp";
    std::ofstream out;
    out.exceptions(std::ios::badbit|std::ios::failbit);
    out.open(temp);
    out<<text<<'\n';
    out.close();
    require(MoveFileA(temp.c_str(),file)!=0,"Cannot publish result to a reused directory");
}
const char shader[]=R"(
struct Vertex {
    float4 position : SV_Position;
    nointerpolation uint layer : TEXCOORD0;
};
Vertex vs(uint id:SV_VertexID,uint layer:SV_InstanceID){
    Vertex v;
    v.position=float4(id==2?3.0:-1.0,id==1?3.0:-1.0,0,1);
    v.layer=layer;
    return v;
}
float4 ps(Vertex v):SV_Target{
    float2 p=(v.position.xy-float2(480,270))*(1.0/270);
    float3 n=float3(p,0.2+0.03*v.layer);
    [unroll] for(int i=0;i<5;++i){
        n=abs(n.yzx*float3(1.24,1.18,1.29)-float3(0.72,0.66,0.43));
        n+=0.06*rsqrt(dot(n,n)+0.02);
    }
    float light=saturate(dot(normalize(n),float3(-0.32,0.84,0.44)));
    return float4(lerp(float3(0.09,0.12,0.18),n,light),0.44);
}
)";
ComPtr<ID3DBlob> compile(const char* entry,const char* profile){
    ComPtr<ID3DBlob> bytes,errors;
    auto hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,entry,profile,
                       D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytes,&errors);
    if(FAILED(hr)&&errors)std::cerr<<static_cast<const char*>(errors->GetBufferPointer())<<'\n';
    check(hr,"Compile fixture shader");
    return bytes;
}
struct Timings {Tick begin,end;double gpuMs;};
class Renderer {
    Handle firstEvent{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    Handle secondEvent{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    HANDLE events[2]{firstEvent.h,secondEvent.h};
    Tick submitted[2]{};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> lists[2];
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Resource> target,readback;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12QueryHeap> timestamps;
    ComPtr<ID3D12Fence> fence;
    UINT64 serial{},consumed{};
    void setup(){
        D3D12_ROOT_SIGNATURE_DESC layout{};
        ComPtr<ID3DBlob> bytes;
        check(D3D12SerializeRootSignature(&layout,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr),"Root layout");
        check(device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),
                                         IID_PPV_ARGS(&root)),"Root signature");
        auto vs=compile("vs","vs_5_0"),ps=compile("ps","ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
        p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        p.NumRenderTargets=1;
        p.RTVFormats[0]=format;
        p.SampleMask=UINT_MAX;
        p.SampleDesc.Count=1;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable=TRUE;
        p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        auto& blend=p.BlendState.RenderTarget[0];
        blend.BlendEnable=TRUE;
        blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;
        blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha=D3D12_BLEND_ONE;
        blend.DestBlendAlpha=D3D12_BLEND_ZERO;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        check(device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&pipeline)),"Create fixture pipeline");
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC tex{};
        tex.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.Width=width;tex.Height=height;tex.Format=format;
        tex.DepthOrArraySize=tex.MipLevels=1;
        tex.SampleDesc.Count=1;
        tex.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&tex,D3D12_RESOURCE_STATE_RENDER_TARGET,
                                              nullptr,IID_PPV_ARGS(&target)),"Render target");
        D3D12_DESCRIPTOR_HEAP_DESC rtv{};
        rtv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtv.NumDescriptors=1;
        check(device->CreateDescriptorHeap(&rtv,IID_PPV_ARGS(&views)),"RTV heap");
        device->CreateRenderTargetView(target.Get(),nullptr,views->GetCPUDescriptorHandleForHeapStart());
        D3D12_QUERY_HEAP_DESC q{};
        q.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        q.Count=4;
        check(device->CreateQueryHeap(&q,IID_PPV_ARGS(&timestamps)),"Timestamp heap");
        heap.Type=D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width=sizeof(UINT64)*4;buffer.Height=1;
        buffer.MipLevels=buffer.DepthOrArraySize=1;
        buffer.SampleDesc.Count=1;
        buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr,IID_PPV_ARGS(&readback)),"Timestamp readback");
    }
public:
    DXGI_ADAPTER_DESC1 card{};
    UINT64 gpuHz{};
    explicit Renderer(UINT index){
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"DXGI");
        check(factory->EnumAdapters1(index,&adapter),"Adapter index");
        check(adapter->GetDesc1(&card),"Adapter identity");
        require(!(card.Flags&DXGI_ADAPTER_FLAG_SOFTWARE),"Select a physical DX12 adapter");
        check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"DX12 device");
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)),"DIRECT queue");
        check(queue->GetTimestampFrequency(&gpuHz),"Timer frequency");
        require(gpuHz>0,"Invalid timestamp frequency");
        check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"Completion fence");
        check(device->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&allocator)),"Allocator");
        for(auto& commands:lists){
            check(device->CreateCommandList(0,q.Type,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)),"Command list");
            check(commands->Close(),"Empty list");
        }
        setup();
    }
    // Re-record only when calibration changes the work. Every measured
    // packet executes identical commands. Reuse is guarded by the CPU fence.
    void record(UINT draws){
        require(serial==consumed,"Cannot recycle a pending list");
        check(allocator->Reset(),"Allocator reset");
        for(UINT i=0;i<2;++i)recordLane(i,draws);
    }
    void recordLane(UINT i,UINT draws){
        auto& commands=lists[i];
        check(commands->Reset(allocator.Get(),pipeline.Get()),"List reset");
        const D3D12_VIEWPORT view{0,0,float(width),float(height),0,1};
        const D3D12_RECT area{0,0,width,height};
        auto dest=views->GetCPUDescriptorHandleForHeapStart();
        commands->RSSetViewports(1,&view);
        commands->RSSetScissorRects(1,&area);
        commands->SetGraphicsRootSignature(root.Get());
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->OMSetRenderTargets(1,&dest,FALSE,nullptr);
        commands->EndQuery(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2*i);
        const FLOAT clear[4]{};
        commands->ClearRenderTargetView(dest,clear,0,nullptr);
        commands->DrawInstanced(3,draws,0,0);
        commands->EndQuery(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2*i+1);
        commands->ResolveQueryData(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2*i,2,readback.Get(),16*i);
        check(commands->Close(),"Finish packet");
    }
    // At most two packets are in flight. Each has its own list, query
    // indices and byte range. The common target is ordered on one queue.
    Tick enqueue(){
        require(serial-consumed<2,"Fixture queue full");
        const auto lane=serial%2;
        ID3D12CommandList* p=lists[lane].Get();
        submitted[lane]=now();
        queue->ExecuteCommandLists(1,&p);
        check(queue->Signal(fence.Get(),++serial),"Signal packet");
        check(fence->SetEventOnCompletion(serial,events[lane]),"Arm fence");
        return submitted[lane];
    }
    Timings collect(){
        require(consumed<serial,"Missing packet");
        const auto lane=consumed%2;
        require(WaitForSingleObject(events[lane],5000)==WAIT_OBJECT_0,"GPU timeout");
        // CPU observation upper bound. Use GPU timestamps for GPU duration.
        const auto end=now();
        const auto completed=fence->GetCompletedValue();
        require(completed!=UINT64_MAX&&completed>consumed,"Device removed or packet incomplete");
        ++consumed;
        void* data{};
        const D3D12_RANGE read{16*lane,16*lane+16},written{};
        check(readback->Map(0,&read,&data),"Map timestamps");
        UINT64 pair[2]{};
        std::memcpy(pair,static_cast<const char*>(data)+read.Begin,sizeof(pair));
        readback->Unmap(0,&written);
        require(pair[1]>pair[0],"Nonmonotonic timestamps");
        return {submitted[lane],end,1000.*double(pair[1]-pair[0])/double(gpuHz)};
    }
};

// Read the busiest WDDM node. App and total must refer to that same
// node and sample window. Return -1 when a driver lacks the counter.
struct Busy {int node{-1};double total{-1},app{-1};};
struct Monitor {
#ifdef _D3DKMTHK_H_
    struct Pair {Tick total{-1},app{-1};};
    std::array<Pair,64> last{};
    LUID id{};
    HMODULE gdi=LoadLibraryExW(L"gdi32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    PFND3DKMT_QUERYSTATISTICS query{};
    UINT count{};
    explicit Monitor(LUID luid):id(luid){
        if(!gdi)return;
        auto fn=GetProcAddress(gdi,"D3DKMTQueryStatistics");
        static_assert(sizeof(query)==sizeof(fn));
        std::memcpy(&query,&fn,sizeof(fn));
        D3DKMT_QUERYSTATISTICS a{};
        a.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;
        a.AdapterLuid=id;
        if(query&&query(&a)>=0)
            count=std::min<UINT>(a.QueryResult.AdapterInformation.NodeCount,UINT(last.size()));
    }
    ~Monitor(){if(gdi)FreeLibrary(gdi);}
    Busy sample(double seconds){
        Busy best;
        auto pct=[seconds](Tick a,Tick b){
            return seconds<=0||a<0||b<a?-1.:std::min(100.,double(b-a)/(seconds*1.e5));
        };
        for(UINT i=0;i<count;++i){
            Pair current;
            D3DKMT_QUERYSTATISTICS n{};
            n.AdapterLuid=id;
            n.Type=D3DKMT_QUERYSTATISTICS_NODE;
            n.QueryNode.NodeId=i;
            if(query(&n)>=0)current.total=n.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
            D3DKMT_QUERYSTATISTICS proc{};
            proc.AdapterLuid=id;
            proc.Type=D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
            proc.QueryProcessNode.NodeId=i;
            proc.hProcess=GetCurrentProcess();
            if(query(&proc)>=0)current.app=proc.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
            auto value=pct(last[i].total,current.total);
            if(value>best.total)best={int(i),value,pct(last[i].app,current.app)};
            last[i]=current;
        }
        return best;
    }
#else
    explicit Monitor(LUID){}
    Busy sample(double){return {};}
#endif
};
HANDLE createTimer(){
    auto h=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    return h?h:CreateWaitableTimerW(nullptr,FALSE,nullptr);
}
bool wait(const Clock& clock,HANDLE timer,HANDLE parent,Tick target){
    const HANDLE handles[]{parent,timer};
    for(;;){
        Tick delta=target-now();
        if(delta<=0)return WaitForSingleObject(parent,0)==WAIT_TIMEOUT;
        LARGE_INTEGER offset{};
        offset.QuadPart=-std::max<Tick>(1,Tick(std::ceil(1.e7*clock.seconds(delta))));
        require(SetWaitableTimer(timer,&offset,0,nullptr,nullptr,FALSE)!=0,"Cannot schedule packet");
        auto r=WaitForMultipleObjects(2,handles,FALSE,2000);
        if(r==WAIT_OBJECT_0)return false;
        require(r==WAIT_OBJECT_0+1,"Packet timer timeout");
    }
}
UINT choose(double ms,double target){
    require(ms>0&&std::isfinite(ms),"Invalid calibration");
    return UINT(std::clamp(std::round(target/ms),1.,double(maxDraws)));
}
bool requested(){
    if(GetFileAttributesW(L"stop.flag")!=INVALID_FILE_ATTRIBUTES)return true;
    require(GetLastError()==ERROR_FILE_NOT_FOUND,"Stop control unavailable");
    return false;
}
template<size_t N> double estimate(Renderer& renderer,UINT draws,HANDLE parent,size_t rank=N/2){
    renderer.record(draws);
    std::array<double,N> samples{};
    for(auto& s:samples){
        require(!requested()&&WaitForSingleObject(parent,0)==WAIT_TIMEOUT,"Stopped during setup");
        renderer.enqueue();
        s=renderer.collect().gpuMs;
    }
    std::sort(samples.begin(),samples.end());
    return samples[rank];
}
void run(UINT adapter,UINT seconds,UINT rate,UINT fixed,UINT percent,UINT parentId){
    Clock clock;
    Handle parent(OpenProcess(SYNCHRONIZE,FALSE,parentId));
    Handle timer(createTimer());
    Renderer renderer(adapter);
    // Discard first-use work. Auto mode is a one-time estimate, not a
    // feedback loop: keep rate, draw count and dimensions fixed in A/B.
    estimate<3>(renderer,1,parent.h);
    UINT draws=fixed;
    if(!fixed){
        // Use a lower quartile during tuning to resist intermittent
        // preemption. Report the median of an independent final sample.
        const double target=10.*percent/rate;
        draws=choose(estimate<9>(renderer,1,parent.h,2),target);
        for(int pass=0;pass<3;++pass){
            const double trial=estimate<9>(renderer,draws,parent.h,2);
            if(std::abs(trial-target)<.04*target)break;
            UINT next=choose(trial/draws,target);
            if(next==draws)break;
            draws=next;
        }
    }
    const double measured=estimate<7>(renderer,draws,parent.h);
    Monitor monitor(renderer.card.AdapterLuid);
    std::ofstream packets,nodes;
    packets.exceptions(std::ios::failbit|std::ios::badbit);
    nodes.exceptions(std::ios::failbit|std::ios::badbit);
    packets.open("packets.csv");
    nodes.open("nodes.csv");
    packets<<"slot,qpc_due,qpc_submit,qpc_observed,skipped,gpu_ms,draws\n"<<std::fixed<<std::setprecision(6);
    nodes<<"qpc_begin,qpc_end,node,total_pct,app_pct\n"<<std::fixed<<std::setprecision(6);
    std::ostringstream meta;
    meta<<std::setprecision(12)<<"{\"schema\":\"fuya.load.1\",\"pid\":"<<GetCurrentProcessId()
        <<",\"adapter\":"<<adapter<<",\"vendor\":"<<renderer.card.VendorId<<",\"device\":"<<renderer.card.DeviceId
        <<",\"luidHigh\":"<<renderer.card.AdapterLuid.HighPart<<",\"luidLow\":"<<renderer.card.AdapterLuid.LowPart
        <<",\"hertz\":"<<rate<<",\"draws\":"<<draws<<",\"width\":"<<width<<",\"height\":"<<height
        <<",\"requestedPercent\":"<<(fixed?0:percent)<<",\"medianGpuMs\":"<<measured
        <<",\"estimatedPercent\":"<<measured*rate/10.<<",\"qpcHz\":"<<clock.hz
        <<",\"gpuHz\":"<<renderer.gpuHz<<",\"maxSeconds\":"<<seconds;
    monitor.sample(0);
    const auto start=now(),limit=start+seconds*clock.hz;
    meta<<",\"startQpc\":"<<start;
    Tick last=start;
    double appBusy=0,nodeBusy=0,covered=0;
    auto sample=[&](Tick end){
        auto dt=clock.seconds(end-last);
        auto busy=monitor.sample(dt);
        if(busy.total>=0&&busy.app>=0&&dt>=.25){
            appBusy+=dt*busy.app;nodeBusy+=dt*busy.total;covered+=dt;
        }
        nodes<<last<<','<<end<<','<<busy.node<<','<<busy.total<<','<<busy.app<<'\n';
        nodes.flush();packets.flush();last=end;
    };
    Tick slot=0,count=0,previous=start,largestGap=0;
    double gpuSum=0,peak=0;
    const char* reason="limit";
    struct Pending {Tick due,skipped;};
    Pending pending[2]{};
    Tick sent=0;
    auto collect=[&]{
        const auto t=renderer.collect();
        const auto packet=pending[count%2];
        packets<<packet.due<<','<<clock.deadline(start,packet.due,rate)<<','<<t.begin<<','<<t.end
               <<','<<packet.skipped<<','<<t.gpuMs<<','<<draws<<'\n';
        gpuSum+=t.gpuMs;
        peak=std::max(t.gpuMs,peak);
        ++count;
        if(t.end-last>=clock.hz)sample(t.end);
    };
    while(slot<Tick(seconds)*rate){
        if(sent-count==2)collect();
        const Tick next=clock.deadline(start,slot,rate);
        if(!wait(clock,timer.h,parent.h,next)){reason="parent";break;}
        if(requested()){reason="stop";break;}
        const auto stamp=now();
        if(stamp>=limit)break;
        const auto due=clock.due(start,stamp,rate);
        require(due>=slot,"Timer advanced early");
        // Discard missed slots. Never issue catch-up bursts.
        pending[sent%2]={due,due-slot};
        const auto t=renderer.enqueue();
        largestGap=std::max(largestGap,t-previous);
        previous=t;
        if(sent==0){
            meta<<",\"firstQpc\":"<<t;
            publish("ready.json",meta.str()+"}");
        }
        ++sent;
        slot=due+1;
    }
    while(count<sent)collect();
    require(count>0,"No complete packet");
    if(slot==Tick(seconds)*rate&&now()<limit&&!wait(clock,timer.h,parent.h,limit))reason="parent";
    const auto end=now();
    if(end>last)sample(end);
    packets.close();nodes.close();
    const double elapsed=clock.seconds(end-start);
    // Include trailing missed deadlines if the last fence exceeded the limit.
    if(end>=limit)slot=Tick(seconds)*rate;
    meta<<",\"endQpc\":"<<end<<",\"seconds\":"<<elapsed<<",\"reason\":\""<<reason<<"\""
        <<",\"packets\":"<<count<<",\"slots\":"<<slot<<",\"skipped\":"<<slot-count
        <<",\"layers\":"<<count*draws<<",\"hzActual\":"<<count/elapsed
        <<",\"measuredSeconds\":"<<covered<<",\"meanAppPct\":"<<(covered?appBusy/covered:-1.)
        <<",\"meanNodePct\":"<<(covered?nodeBusy/covered:-1.)<<",\"maxGapMs\":"<<1000.*clock.seconds(largestGap)
        <<",\"meanGpuMs\":"<<gpuSum/count<<",\"peakGpuMs\":"<<peak<<"}";
    publish("load.json",meta.str());
}
void selfTest(){
    Clock clock;
    clock.hz=10000000;
    for(int h:{8,29,30,60}){
        const Tick offset=4600000000000;
        for(Tick i=0;i<Tick(7200)*h;++i){
            const auto q=clock.deadline(offset,i,h);
            require(clock.due(offset,q,h)==i,"Deadline roundtrip");
            if(i)require(clock.due(offset,q-1,h)==i-1,"Deadline off by one");
        }
    }
    require(choose(.01,12)==maxDraws&&choose(17,1)==1&&choose(2.,10.)==5,"Draw limits");
    require(number("0",0,32)==0,"Zero draws means calibration");
    for(auto s:{"","-1","8x","33"}){
        try{number(s,0,32);}catch(const std::runtime_error&){continue;}
        throw std::runtime_error("Invalid options accepted");
    }
}
} // namespace
int main(int argc,char** argv)try{
    if(argc==2&&std::string_view(argv[1])=="selftest"){selfTest();return 0;}
    require(argc==8&&std::string_view(argv[1])=="run","Use scripts/gpu_load.ps1");
    run(number(argv[2],0,99999),number(argv[3],1,7200),number(argv[4],8,60),
        number(argv[5],0,maxDraws),number(argv[6],1,50),number(argv[7],1,UINT_MAX));
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
