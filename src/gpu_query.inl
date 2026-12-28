// D3D11 timestamp intervals. The UI keeps the frame serial, so a delayed
// response still maps to its original CPU sample instead of a later frame.
// Never flush, poll in a loop, or overwrite a slot while its GPU work is live.
class GpuQueries {
    static constexpr unsigned ring=8, maxPasses=2;
    struct Record {
        GpuTiming value;
        ComPtr<ID3D11Query> interval;
        std::array<ComPtr<ID3D11Query>,4+2*maxPasses> stamp;
        bool live{},hasUI{};
    };
    std::array<Record,ring> pool_{};
    std::array<GpuTiming,ring> completed_{};
    GpuTiming current_{};
    Record* active_{};
    unsigned count_{};
    bool unsupported_{};

    static bool init(ID3D11Device* device, Record& r) {
        if(r.interval)return true;
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if(FAILED(device->CreateQuery(&desc,&r.interval)))return false;
        desc.Query=D3D11_QUERY_TIMESTAMP;
        for(auto& q:r.stamp)if(FAILED(device->CreateQuery(&desc,&q)))return false;
        return true;
    }
    static bool resolve(ID3D11DeviceContext* gpu,Record& r) {
        constexpr auto async=D3D11_ASYNC_GETDATA_DONOTFLUSH;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info{};
        auto hr=gpu->GetData(r.interval.Get(),&info,sizeof(info),async);
        if(hr==S_FALSE)return false;
        auto& value=r.value;
        if(FAILED(hr)||info.Disjoint||!info.Frequency){
            value.status=GpuStatus::Disjoint;
            return true;
        }
        std::array<UINT64,4+2*maxPasses> t{};
        for(unsigned i=0;i<4+2*std::min(maxPasses,value.passes);++i) {
            if(!r.hasUI&&(i==1||i==2))continue;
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
            for(unsigned i=0;i<value.passes;++i){
                auto dt=duration(4+2*i,5+2*i);
                if(dt<0){value.spatialMs=-1;break;}
                value.spatialMs+=dt;
            }
        }
        return true;
    }
public:
    GpuTiming current() const{return current_;}
    std::span<const GpuTiming> results() const{return {completed_.data(),count_};}
    void begin(ID3D11Device* device,ID3D11DeviceContext* gpu,std::uint64_t serial,bool enabled,bool software) {
        count_=0;active_=nullptr;current_={};current_.frame=serial;
        for(auto& r:pool_)if(r.live&&resolve(gpu,r)){
            completed_[count_++]=r.value;
            r.live=false;
        }
        if(!enabled)return;
        if(software){current_.status=GpuStatus::Software;return;}
        if(unsupported_){current_.status=GpuStatus::Unsupported;return;}
        for(auto& r:pool_)if(!r.live){
            if(!init(device,r)){
                unsupported_=true;
                current_.status=GpuStatus::Unsupported;
                return;
            }
            current_.status=GpuStatus::Pending;
            r.hasUI=false;active_=&r;
            gpu->Begin(r.interval.Get());
            gpu->End(r.stamp[0].Get());
            return;
        }
        current_.status=GpuStatus::Busy;
    }
    void temporal(unsigned age){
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
    void beginSpatial(ID3D11DeviceContext* gpu,unsigned draws,unsigned triangles) {
        current_.draws+=draws;current_.triangles+=triangles;
        if(active_&&current_.passes<maxPasses)gpu->End(active_->stamp[4+2*current_.passes].Get());
        ++current_.passes;
    }
    void endSpatial(ID3D11DeviceContext* gpu) {
        if(active_&&current_.passes<=maxPasses)gpu->End(active_->stamp[3+2*current_.passes].Get());
    }
    void ui(ID3D11DeviceContext* gpu,bool start) {
        if(!active_)return;
        active_->hasUI=true;
        gpu->End(active_->stamp[start?1:2].Get());
    }
    void end(ID3D11DeviceContext* gpu) {
        if(!active_)return;
        gpu->End(active_->stamp[3].Get());
        gpu->End(active_->interval.Get());
        active_->value=current_;active_->live=true;active_=nullptr;
    }
};
