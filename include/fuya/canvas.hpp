#pragma once

#include "fuya/core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <cstdint>
#include <memory>
#include <functional>
#include <span>
#include <string_view>
#include <vector>
#include <string>

namespace fuya {
namespace studio { struct Project; struct Space; }

// Per-device cache snapshot after the latest 3D pass. Event counts accumulate
// over the views in this frame. Payload bytes exclude driver alignment,
// render targets and scratch buffers. Paged terrain has its own terrainBytes.
struct RenderCacheStats {
    // Budget uses full decoded chains (including virtual CPU mip levels).
    std::uint64_t materialBytes{},materialBudgetBytes{};
    // GPU texture chains, page tables and atlas; mesh/index; instance capacity.
    std::uint64_t textureGpuBytes{},meshGpuBytes{},instanceGpuBytes{};
    // Retained mutable sources and pending LOD payloads, and 16-bit savings.
    std::uint64_t sourceCopyBytes{},indexBytesSaved{};
    unsigned textures{},models{},textureHits{},textureUploads{},modelHits{},modelUploads{};
    unsigned evictions{},denied{}; // automatic retirements; failed budget admissions
};

// World-space half spaces, independent of DirectX matrix layout. A group
// can pass its intersecting-plane mask to every enclosed child. Fully inside
// planes need no more tests. Outside applies to this camera only.
struct ClipVolume {
    struct Plane {float x{},y{},z{},w{};};
    std::array<Plane,6> planes{};
    static constexpr unsigned all=63, outside=64;
    template<class Box>
    unsigned classify(const Box& b,unsigned active=all) const{
        if(active==outside||!active)return active;
        unsigned mask=0;
        for(unsigned i=0;i<6;++i){
            if(!(active&(1u<<i)))continue;
            const auto& q=planes[i];
            float farSide=q.w+q.x*(q.x<0?b.lo.x:b.hi.x)+q.y*(q.y<0?b.lo.y:b.hi.y)
                             +q.z*(q.z<0?b.lo.z:b.hi.z);
            if(farSide<-.0001f)return outside;
            float nearSide=q.w+q.x*(q.x<0?b.hi.x:b.lo.x)+q.y*(q.y<0?b.hi.y:b.lo.y)
                              +q.z*(q.z<0?b.hi.z:b.lo.z);
            if(!(nearSide>=.0001f))mask|=1u<<i;
        }
        return mask;
    }
    template<class Box>
    bool sees(const Box& b,unsigned active=all) const{
        if(active==outside)return false;
        for(unsigned i=0;i<6;++i)if(active&(1u<<i)){
            const auto& q=planes[i];
            float d=q.w+q.x*(q.x<0?b.lo.x:b.hi.x)+q.y*(q.y<0?b.lo.y:b.hi.y)+q.z*(q.z<0?b.lo.z:b.hi.z);
            if(d<-.0001f)return false;
        }
        return true;
    }
};

// A 4x4 max-depth atlas followed by 16x16 max-depth summaries. The two
// levels share one dispatch, with complete coverage at texture boundaries.
struct HiZPlan {
    unsigned width{},rows{},columns16{},rows16{};
    constexpr unsigned texels() const{return width*rows+columns16*rows16;}
    constexpr unsigned height() const{return rows+rows16;}
    static constexpr HiZPlan choose(unsigned w,unsigned h,unsigned instances){
        // A small batch is cheaper to scan directly than reading the entire
        // scene depth buffer. The maximum supported D3D11 texture is 16K.
        if(!w||!h||w>16384||h>16384||instances<192||
           std::uint64_t(w)*h>std::uint64_t(instances)*1024)return {};
        return {(w+3)/4,(h+3)/4,(w+15)/16,(h+15)/16};
    }
};

// Maximum projected displacement of a static proxy, in raster pixels.
// The caller supplies bounds in camera space. For p' = p + d, the
// perspective divide contributes both d.xy and -p.xy * d.z / p.z.
// A near-plane crossing or invalid input must keep the original mesh.
struct ScreenLod {
    static float error(float focalPixels,float nearestZ,float radialExtent,float displacement){
        constexpr float invalid=std::numeric_limits<float>::infinity();
        if(!(focalPixels>0 && radialExtent>=0 && displacement>=0 &&
             nearestZ>displacement && std::isfinite(nearestZ)))return invalid;
        const float slope=radialExtent/nearestZ;
        const float projected=focalPixels*(displacement/(nearestZ-displacement))*
                              std::sqrt(1.f+slope*slope);
        return std::isfinite(projected)?projected:invalid;
    }
    // Upper bound on the largest singular value via row sums of M^T M.
    // Tight for rotation + independent axis scales, safe for shears.
    template<class Transform>
    static float stretch(const Transform& m){
        const auto& a=m.x;
        const auto& b=m.y;
        const auto& c=m.z;
        const float xy=std::abs(a.x*a.y+b.x*b.y+c.x*c.y);
        const float xz=std::abs(a.x*a.z+b.x*b.z+c.x*c.z);
        const float yz=std::abs(a.y*a.z+b.y*b.z+c.y*c.z);
        return std::sqrt((std::max)({a.x*a.x+b.x*b.x+c.x*c.x+xy+xz,
                                     a.y*a.y+b.y*b.y+c.y*c.y+xy+yz,
                                     a.z*a.z+b.z*b.z+c.z*c.z+xz+yz}));
    }
    static constexpr float threshold(bool previous){return previous?.38f:.30f;}
    // Invert error() once per instance. All available proxies can then
    // share a local displacement budget without projecting them again.
    static float budget(float focalPixels,float nearestZ,float radialExtent,float scale,bool previous){
        if(!(focalPixels>0&&nearestZ>.075f&&radialExtent>=0&&scale>0&&
             std::isfinite(nearestZ)))return 0;
        const float slope=radialExtent/nearestZ;
        const float limit=threshold(previous);
        const float projected=limit*nearestZ/(limit+focalPixels*std::sqrt(1.f+slope*slope));
        const float safe=(std::min)(projected,nearestZ-.075f)/scale;
        return std::isfinite(safe)?safe:0.f;
    }
    // Hysteresis applies to the whole batch. A single close instance
    // retains the full mesh; distant peers never add a draw or split it.
    static bool reduce(float worstPixels,bool previouslyReduced){
        return worstPixels>=0 && worstPixels<=threshold(previouslyReduced);
    }
};

// Coalesce ranges only within one mesh, material, instance and render pass.
// A compacted buffer can then gather non-adjacent runs without reordering.
struct IndexRun {
    unsigned offset{},count{};
    bool operator==(const IndexRun&) const=default;
};
inline void appendIndexRun(std::vector<IndexRun>& runs,IndexRun span){
    if(!span.count)return;
    if(!runs.empty()&&std::uint64_t(runs.back().offset)+runs.back().count==span.offset&&
       std::uint64_t(runs.back().count)+span.count<=std::numeric_limits<unsigned>::max())
        runs.back().count+=span.count;
    else runs.push_back(span);
}
inline void gatherIndices(std::span<const unsigned> indices,std::span<const IndexRun> runs,
                          std::vector<unsigned>& output){
    output.clear();
    for(auto [offset,count]:runs){
        if(offset>indices.size()||count>indices.size()-offset)throw std::out_of_range("Invalid index span");
        auto part=indices.subspan(offset,count);
        output.insert(output.end(),part.begin(),part.end());
    }
}
// Validate every range before reserving mapped memory. The destination
// may be write-combined, so copy sequentially and never read it back.
template<class Reserve>
inline unsigned streamIndices(std::span<const unsigned> indices,std::span<const IndexRun> runs,
                              Reserve&& reserve){
    unsigned total=0;
    for(auto [offset,count]:runs){
        if(offset>indices.size()||count>indices.size()-offset)
            throw std::out_of_range("Invalid index span");
        if(count>(std::numeric_limits<unsigned>::max)()/sizeof(unsigned)-total)
            throw std::length_error("Index buffer too large");
        total+=count;
    }
    if(!total)return 0;
    auto* dest=reserve(unsigned(total*sizeof(unsigned)));
    for(auto [offset,count]:runs)if(count){
        const auto bytes=count*sizeof(unsigned);
        std::memcpy(dest,indices.data()+offset,bytes);
        dest+=bytes;
    }
    return total;
}
struct RenderWork {
    unsigned candidates{},rejected{},groups{},jobs{};
    unsigned mergedDraws{},mergedShadows{},bindsSkipped{};
    unsigned graphPasses{},commandLists{},workerLists{},indirectDraws{};
    unsigned occlusionCandidates{},lodTests{},lodReduced{},lodTrianglesSaved{};
    unsigned hiZLevels{},hiZTexels{};
};

// GPU queue intervals, in milliseconds. A negative duration denotes no
// measurement, never a zero-duration draw. Results arrive asynchronously.
enum class GpuStatus { Disabled, Pending, Valid, Disjoint, Busy, Unsupported, Software };
// Submission history and the number of outstanding frames are independent.
// Overlap CPU and GPU work even during sustained overload. Draining the entire
// ring in response to a late frame would charge two frames to a single wait.
// Fixed one-frame mode is reserved for explicit latency experiments.
struct FrameAdmission {
    unsigned limit{2},changes{},healthy{},cooldown{};
    double intervalMs{};
    static constexpr double budget=1000./60;
    unsigned update(double elapsedMs,double waitedMs,unsigned depth,unsigned fixed=0){
        const unsigned prior=limit;
        if(fixed>=1&&fixed<=3){
            limit=fixed;healthy=cooldown=0;intervalMs=0;
        }else if(!(elapsedMs>0&&elapsedMs<1000)){
            intervalMs=0;limit=2;healthy=cooldown=0;
        }else{
            const double sample=elapsedMs>100?100:elapsedMs;
            intervalMs=intervalMs>0?intervalMs+(sample-intervalMs)*.125:sample;
            if(cooldown)--cooldown;
            if(limit==1)limit=2;
            // Back off when late or when all three slots are busy. Keep the
            // two-slot limit through a recovery period to avoid oscillation.
            if(waitedMs>budget||elapsedMs>=2*budget||depth>=3){
                limit=2;healthy=0;cooldown=60;
            }else if(intervalMs>budget){
                // Old pressure can outlive its sample in the moving average.
                // Hold promotion without restarting the cooldown every tick.
                limit=2;healthy=0;
            }else if(limit==2&&!cooldown&&intervalMs<budget*.90&&waitedMs<budget*.3&&depth<2){
                if(++healthy>=48){limit=3;healthy=0;}
            }else healthy=0;
        }
        if(limit!=prior)++changes;
        return limit;
    }
    // cursor is always the next physical slot. The fence from N frames
    // ago also covers every earlier signal on the same direct queue.
    unsigned barrierIndex(unsigned cursor) const {return (cursor+3-limit)%3;}
};
struct GpuHealth {
    float busyPct{-1},clockMHz{-1},temperatureC{-1},localUsedMiB{-1},localBudgetMiB{-1};
    float nonLocalUsedMiB{-1},nonLocalBudgetMiB{-1},ageMs{-1},processBusyPct{-1};
    unsigned sample{},vendor{},device{};
    // Active application node, separate from the busiest node on the adapter.
    std::uint64_t windowStart{},windowEnd{};
    float nodeBusyPct{-1},nodeProcessPct{-1};
    int appNode{-1},nodeSwitches{-1},appSwitches{-1};
};
// Timings measured on the submission thread, independent of delayed GPU timestamps.
// The node counter and the process counter refer to the same WDDM node.
// Count distinct samples (normally 4 Hz), never repeated render frames.
// This estimates other work on that node; it cannot identify its owner.
struct GpuCompetition {
    unsigned samples{},last{},hot{},cool{};
    float foreignPct{-1.f};
    bool shared{};
    void update(const GpuHealth& value){
        auto h=value;
        if(h.windowEnd){
            // Do not infer interference from a busy video/copy engine on which
            // the renderer ran no work during the sampled interval.
            h.busyPct=h.nodeBusyPct;h.processBusyPct=h.nodeProcessPct;
        }
        if(!h.sample||!(h.ageMs>=0&&h.ageMs<=1000)||
           !(h.busyPct>=0&&h.busyPct<=100&&h.processBusyPct>=0&&h.processBusyPct<=100)){
            hot=cool=last=0;shared=false;foreignPct=-1;return;
        }
        if(h.sample==last)return;
        if(last&&h.sample!=last+1){hot=cool=0;shared=false;}
        last=h.sample;++samples;
        foreignPct=(std::max)(0.f,h.busyPct-h.processBusyPct);
        if(h.busyPct>=90.f&&foreignPct>=30.f){
            cool=0;
            if(hot<3)++hot;
            if(hot>=3)shared=true;
        }else if(h.busyPct<82.f||foreignPct<20.f){
            hot=0;
            if(cool<4)++cool;
            if(cool>=4)shared=false;
        }else hot=cool=0;
    }
};

// Keep the central half at full resolution. A tile touching that region
// is protected even if it straddles an edge or the viewport is very small.
struct SkyRate {
    static constexpr unsigned mode(unsigned tier,unsigned request,bool saturated){
        if(!tier||!request||(request==3&&!saturated))return 0;
        return tier>=2&&request>=2?2:1;
    }
    static constexpr bool coarse(unsigned x,unsigned y,unsigned tile,unsigned w,unsigned h){
        return tile&&w&&h&&((x+1)*tile<=w/4||x*tile>=w-w/4||
                             (y+1)*tile<=h/4||y*tile>=h-h/4);
    }
};

enum class FrameStart { Ready, Deferred, Suspended };
enum class FenceStatus { Blocked, Reached, Removed, Timeout };
struct FramePacing {
    double fenceMs{},acquireMs{},allocatorMs{};
    double pipelineInitMs{};
    unsigned shaderHits{},shaderMisses{};
    unsigned depth{},nativeDraws{},asyncDispatches{},psoHits{},psoMisses{};
    unsigned limit{},after{},changes{},textureReuse{},textureImports{};
    unsigned temporaryTextures{},fieldCopies{};
    // D3D11On12 FinishCommandList calls. Native D3D12 lists do not count.
    unsigned bridgeLists{};
    unsigned bridgeScopes{};
    // A directly composed spatial frame may subsequently need a 2D HUD.
    // Track those operations independently from swap-chain presentation.
    unsigned nativePresent{},nativeTiming{},bridgeFlushes{},bridgeTargets{};
    unsigned nativeHudDraws{},nativeHudItems{},nativeHudBytes{},nativeHudLabels{};
    unsigned nativeTextureUploads{},mipDraws{};
    // COPY submissions, regions and GPU queue waits. Segments count scene
    // DIRECT/COMPUTE lists, excluding COPY, HUD and readback.
    unsigned copyBatches{},copyRegions{},copyWaits{},gpuSegments{},nativeMeshUploads{},fieldReuse{};
    unsigned directFields{},directFieldBytes{};
    double queueSubmitMs{}; // scene submission calls inside CPU recording
    unsigned sceneSubmits{};
    std::uint64_t firstSubmitQpc{},firstReturnQpc{},signalQpc{};
    bool sharedGpu{};
    float externalGpuPct{-1.f};
    std::uint64_t copyBytes{},waitStartQpc{},waitEndQpc{};
    // Actual frame execution, independent of the selected device. A bridge
    // flush during cold asset creation is reported separately from hot frames.
    bool nativeOnly()const{
        return nativeDraws && nativePresent && !bridgeTargets && !bridgeFlushes && !bridgeLists && !bridgeScopes;
    }
    // Shift a fraction of a predictable admission wait ahead of input.
    // Always retain the real fence check. Limit the estimate to 15% of
    // a 60 Hz frame, and back off on overload, drain or low-latency mode.
    double beforeInputMs(double previous,double renderMs,int pending)const{
        if(limit<2||depth<limit||sharedGpu||!nativeOnly()||pending||
           !(renderMs<4.&&fenceMs>2.&&fenceMs<12.))return 0;
        const auto part=(previous+fenceMs)*.40;
        return part>1.?(std::min)(2.5,part):0.;
    }
    unsigned swapBuffers{};
    // A display owned by another adapter can retain both flip buffers
    // while copying out a frame. Budget the third image separately from
    // the number of frames the CPU may queue.
    static constexpr unsigned swapCount(int unified,bool localOutput,unsigned limit,
                                        std::uint64_t freeBytes,unsigned w,unsigned h){
        if(unified!=0||localOutput||limit==1||!w||!h||freeBytes<(128ull<<20))return 2;
        return std::uint64_t(w)*h<=freeBytes/32?3:2;
    }
    static constexpr std::uint64_t bulkBytes=8u*1024u*1024u;
    // Only piggyback on a large transfer. Leave headroom for render
    // targets, alignment, transient staging on UMA and other processes.
    std::uint64_t warmBytes(std::uint64_t budget,std::uint64_t used)const{
        constexpr std::uint64_t mib=1024u*1024u;
        if(copyBytes<bulkBytes||used>=budget||budget-used<128*mib)return 0;
        return (std::min)(32*mib,(budget-used)/8);
    }
    bool needsStartup(bool presented)const{
        // Ignore small field updates and later streaming batches. Readiness
        // covers only the first scene's bulk geometry and texture transfers.
        return !presented&&nativeOnly()&&copyBatches&&copyBytes>=bulkBytes&&
               (nativeMeshUploads||nativeTextureUploads);
    }
    // An exact positive axis-aligned mapping is required. Leave letterbox,
    // partial clips, rotation and all editor sub-views to the 2D compositor.
    static bool covers(unsigned width,unsigned height,float x,float y,float w,float h,
                       float sx,float sy,float skewX,float skewY,float tx,float ty){
        return width&&height&&sx>0&&sy>0&&skewX==0&&skewY==0&&
            x*sx+tx==0&&y*sy+ty==0&&w*sx==float(width)&&h*sy==float(height);
    }
    std::uint64_t nativeResidentBytes{};
    int uma{-1},dedicatedMiB{-1};
    unsigned adapterIndex{~0u},adapterVendor{},adapterDevice{};
    unsigned prepassDraws{},prepassTriangles{},earlyDraws{},vrsTier{},vrsDraws{};
    unsigned gpuMaterials{},materialTables{},tableReuse{},poolHits{};
    std::uint64_t poolBytes{};
    // Direct-fence values are submission sequence numbers. fenceFrame
    // identifies the source frame, not the frame now waiting for a slot.
    std::uint64_t fenceTarget{},fenceBefore{},fenceAfter{},fenceFrame{};
    unsigned fenceDeferrals{},fenceProgress{},fenceReason{},fenceOvershoots{};
    double fenceMaxGapMs{},fenceLastProgressMs{},fenceStallMs{};
    static constexpr unsigned timeoutMs=10000;
    static constexpr unsigned slice(unsigned budgetMs){return (std::min)(budgetMs,16u);}
    void planFence(std::uint64_t gate,std::uint64_t gateFrame,
                   std::uint64_t slot,std::uint64_t slotFrame,std::uint64_t done){
        fenceTarget=(std::max)(gate,slot);
        fenceFrame=gate>=slot?gateFrame:slotFrame;
        fenceReason=(gate>done?1u:0u)|(slot>done?2u:0u);
        fenceBefore=fenceAfter=done;
    }
    void drainFence(std::uint64_t target,std::uint64_t lastFrame){
        fenceTarget=target;fenceFrame=lastFrame;fenceReason|=4;
    }
    // Gaps are wall-clock bounds between observations, including OS delays.
    // A signalled event alone is never proof that this slot can be reused.
    FenceStatus observeFence(std::uint64_t done,double elapsed){
        if(done==std::numeric_limits<std::uint64_t>::max())return FenceStatus::Removed;
        if(fenceAfter<fenceTarget){
            fenceMaxGapMs=(std::max)(fenceMaxGapMs,elapsed-fenceLastProgressMs);
            if(done>fenceAfter){
                fenceLastProgressMs=elapsed;++fenceProgress;fenceStallMs=0;
            }else{
                // A single long absence (minimize, breakpoint, suspend)
                // isn't evidence of repeated observations of a stuck queue.
                fenceStallMs+=std::clamp(elapsed-fenceMs,0.,100.);
            }
        }
        fenceAfter=done;fenceMs=elapsed;
        if(done>=fenceTarget)return FenceStatus::Reached;
        return fenceStallMs>=timeoutMs?FenceStatus::Timeout:FenceStatus::Blocked;
    }
};
// A queue's ticks and host QPC have unrelated epochs. Convert deltas
// only, in either direction. Zero denotes a missing or stale estimate.
// Keep timer jitter local to this swap chain. A late wake never grants
// access to a graphics slot. The regular admission check still owns it.
struct FrameWake {
    double previous{},overshoot{};
    unsigned cooldown{};
    double plan(const FramePacing& last,double renderMs,int pending){
        if(cooldown){--cooldown;return 0;}
        const auto part=last.beforeInputMs(previous,renderMs,pending);
        previous=0;
        const auto ask=part-overshoot;
        return ask>1.?ask:0.;
    }
    void observe(double requested,double actual,bool timer){
        previous=0;
        if(!(requested>0)||!(actual>=0))return;
        const auto late=(std::max)(0.,actual-requested);
        if(late>2.5){cooldown=8;overshoot=0;return;}
        if(!timer)return;
        previous=(std::min)(requested,actual);
        overshoot=(std::min)(.75,overshoot*.75+late*.25);
    }
};

struct GpuClockSample {
    std::uint64_t gpu{},cpu{},gpuHz{},qpcHz{};
    std::uint64_t toQpc(std::uint64_t stamp) const {
        if(!gpuHz||!qpcHz||!cpu)return 0;
        const bool forward=stamp>=gpu;
        const auto ticks=forward?stamp-gpu:gpu-stamp;
        const double dt=double(ticks)/double(gpuHz);
        if(dt>2. || qpcHz>(1ull<<52))return 0;
        const auto delta=std::uint64_t(dt*double(qpcHz)+.5);
        if(forward)return delta>~std::uint64_t{}-cpu ? 0 : cpu+delta;
        return delta>=cpu ? 0 : cpu-delta;
    }
};

struct GpuTiming {
    std::uint64_t frame{};
    GpuHealth health;
    std::uint64_t gpuStartQpc{},gpuEndQpc{},calibratedQpc{};
    // For direct output, total spans the first scene command through any
    // overlays. Spatial phases describe the primary view. In a mixed frame
    // containing a later compatibility view the UI split is unavailable.
    float totalMs{-1}, viewMs{-1}, spatialMs{-1}, uiMs{-1};
    float prepareMs{-1},shadowMs{-1},opaqueMs{-1},postMs{-1};
    float solidMs{-1},occlusionMs{-1},foliageMs{-1},overlayMs{-1};
    RenderCacheStats cache;
    RenderWork work;
    std::uint64_t viewTargetBytes{}; // Sum of active render plans, not total VRAM.
    unsigned triangles{},draws{},passes{};
    GpuStatus status{GpuStatus::Disabled};
    // Packed instance records submitted across all views. Shared geometry
    // submitted to both sun and eye is counted only once per view.
    unsigned instances{},cachedInstances{},instanceBytes{},postPasses{};
    unsigned terrainPages{},pageUploads{},pageReleases{},terrainBytes{},pageDraws{};
    unsigned temporalViews{},historyFrames{},reconstructedEdge{},ambientSamples{};
    unsigned giBounces{},traceRays{},traceTriangles{},traceNodes{};
    unsigned shadowCascades{},shadowDraws{},probeCount{},fogSteps{};
    // Geometry transfer bytes this frame; texture payload bytes resident.
    unsigned clusterVisible{},clusterCulled{},clusterResident{},clusterUploads{},clusterFallbacks{},clusterBytes{};
    unsigned virtualPages{},virtualUploads{},virtualMisses{},virtualBytes{};
};

// Use only completed single-view samples. Queue waits or a slow simulation
// alone do not justify trading pixel quality or moving work to another queue.
struct RenderLoad {
    GpuCompetition competition;
    // Depth-only shadows still bind the bone stream, but no material maps.
    static constexpr bool needsMaps(bool shadow,bool cutout,bool flux){
        return !shadow||cutout||flux;
    }
    // A small dynamic image in an otherwise empty COPY batch would add
    // an entire signal/wait pair right before its first graphics consumer.
    static constexpr bool directField(bool hasBatch,std::size_t bytes){
        return !hasBatch && bytes && bytes<=64u*1024u;
    }
    // Preserve the 3.21 API. Small, immediately consumed regions no longer
    // require an architecture or pressure hint to use the direct queue.
    static constexpr bool directField(bool,bool,bool hasBatch,std::size_t bytes){
        return directField(hasBatch,bytes);
    }
    bool saturated{},costlyVisibility{},heavyOpaque{};
    unsigned expensive{},visibility{},opaque{},missing{};
    std::uint64_t accepted{};
    void update(std::span<const GpuTiming> results){
        const GpuTiming* sample=nullptr;
        for(const auto& s:results)if(s.frame>accepted&&s.status==GpuStatus::Valid&&s.passes==1&&
            s.totalMs>0&&s.totalMs<250&&s.solidMs>=0&&s.occlusionMs>=0&&
            (!sample||sample->frame<s.frame))sample=&s;
        if(!sample){
            if(++missing>=12){
                const auto prior=accepted;
                *this=RenderLoad{};accepted=prior;
            }
            return;
        }
        const auto& s=*sample;
        accepted=s.frame;missing=0;
        competition.update(s.health);
        auto vote=[](unsigned& level,bool& active,bool high,bool low){
            if(high&&level<12)++level;
            else if(low&&level)--level;
            if(level>=10)active=true;
            if(level<=2)active=false;
        };
        vote(expensive,saturated,s.totalMs>17.f,s.totalMs<15.5f);
        vote(visibility,costlyVisibility,s.occlusionMs>.55f,s.occlusionMs<.30f);
        vote(opaque,heavyOpaque,s.solidMs>s.totalMs*.38f,s.solidMs<s.totalMs*.30f);
    }
    unsigned asyncThreshold(bool unified)const{
        const unsigned base=unified?2048u:1024u;
        return saturated&&costlyVisibility?base*3/4:base;
    }
};

struct Color {
    float r, g, b, a = 1.f; // Straight (unpremultiplied) channels in [0, 1].
};

struct SpriteRect {
    float x{}, y{}, w{}, h{}; // Source pixels. An empty rectangle selects the entire image.
};

enum class Align { Left, Center, Right };

// An immutable in-memory texture. Change id whenever the data changes.
// Dimensions of zero indicate encoded PNG, otherwise supply premultiplied BGRA8.
struct ImageView {
    std::uint64_t id;
    std::string_view data;
    unsigned width{}, height{};
};

// Shared by the player's automatic preset and the opt-in editor Game preview.
// GPU timestamps arrive late and may be out of order. A frame belongs to the
// resolution at which it was submitted, never the one on screen at readback.
struct ResolutionController {
    enum State : unsigned { Off, Learning, Balanced, OverBudget, Headroom, AtFloor, NoPixelPressure };
    static constexpr double target=1000./60.;
    unsigned minimum{960},width{1056},changes{},pressure{};
    double predictedMs{-1};

    // Optional bounded profile. The upper tier is also the original
    // reconstruction reference, independent of the reduced pixel grid.
    unsigned maximum{},ineffective{};
    GpuCompetition competition{};
    void range(unsigned low,unsigned high){
        reset(low);
        maximum=std::clamp(high,minimum,2048u);
        width=maximum;
    }
    void reset(unsigned floorEdge=960){
        *this=ResolutionController{};
        minimum=std::clamp(floorEdge,640u,2048u);
        width=std::max(width,minimum);
    }
    void suspend(){
        pressure=Off;predictedMs=-1;count_=quiet_=misses_=0;
        last_=accepted_=holdUntil_=0;
        probeWidth_=probeFrames_=0;competition={};
    }
    unsigned update(std::uint64_t serial,std::span<const GpuTiming> completed,
                    double frameMs,unsigned viewportEdge){
        if(!serial||!viewportEdge||!std::isfinite(frameMs)||frameMs<=0||frameMs>250){
            suspend();return width;
        }
        if(!last_||last_+1!=serial||viewportEdge!=viewport_){
            suspend();accepted_=serial;viewport_=viewportEdge;pressure=Learning;
        }
        last_=serial;
        const GpuTiming* recent=nullptr;
        for(const auto& s:completed){
            if(s.frame<accepted_||s.frame>=serial||s.status!=GpuStatus::Valid||s.passes!=1||
               !std::isfinite(s.totalMs)||s.totalMs<=0||!std::isfinite(s.spatialMs)||s.spatialMs<=0)continue;
            if(!recent||s.frame>recent->frame)recent=&s;
        }
        if(!recent){
            // On unsupported devices or mixed editor passes, retain detail.
            // A blocked CPU or a vsync wait alone cannot justify downscaling.
            if(++misses_>=12){
                count_=quiet_=0;pressure=NoPixelPressure;predictedMs=-1;
            }
            return width;
        }
        misses_=0;
        accepted_=recent->frame+1;
        competition.update(recent->health);
        const double total=std::min(double(recent->totalMs),100.);
        // Draws in the internal view scale with its area. Present, simulation,
        // shadows and output-resolution reconstruction are not priced as pixels.
        const double pixels=recent->opaqueMs>=0&&std::isfinite(recent->opaqueMs)?
            std::min(double(recent->opaqueMs),total):std::min(recent->spatialMs*.55,total);
        if(count_==window){
            std::move(costs_.begin()+1,costs_.end(),costs_.begin());
            std::move(pixelCosts_.begin()+1,pixelCosts_.end(),pixelCosts_.begin());
            --count_;
        }
        costs_[count_]=total;pixelCosts_[count_]=pixels;++count_;
        if(count_<window)return width;
        auto middle=[](const auto& data,int start){
            std::array<double,5> chunk{};
            std::copy_n(data.begin()+start,5,chunk.begin());
            std::sort(chunk.begin(),chunk.end());return chunk[2];
        };
        const double old=middle(costs_,0),current=middle(costs_,5);
        // Five-frame medians reject isolated spikes. Bound the trend term so
        // prediction cannot jump a whole tier due to one transient slowdown.
        predictedMs=current+std::clamp((current-old)*.25,-current*.10,current*.10);
        const double scalable=middle(pixelCosts_,5);
        const unsigned edge=std::min(width,viewportEdge);
        auto cost=[&](unsigned next){
            const double ratio=double(std::min(next,viewportEdge))/edge;
            return predictedMs+scalable*(ratio*ratio-1.);
        };
        const unsigned ceiling=maximum?maximum:std::max(1152u,minimum);
        unsigned choice=width;
        const auto late=std::count_if(costs_.begin(),costs_.end(),[](double t){return t>target;});
        const bool cpuLate=frameMs>target*1.35&&predictedMs<target*.90;
        // A busy shared GPU can stay late at every pixel count. Test a
        // reduction against post-transition samples, then restore detail
        // if the measured change is too small to justify losing pixels.
        if(probeWidth_&&serial>=holdUntil_){
            if(current<probeCost_*.965||current<=target){
                probeWidth_=0;probeFrames_=0;
            }else if(++probeFrames_>=48){
                width=probeWidth_;probeWidth_=0;probeFrames_=0;
                ++changes;++ineffective;
                quiet_=count_=0;accepted_=serial+2;holdUntil_=serial+300;
                pressure=NoPixelPressure;return width;
            }else {pressure=AtFloor;return width;}
        }
        if(serial<holdUntil_){quiet_=0;pressure=Balanced;return width;}
        if(scalable<predictedMs*.20||cpuLate){pressure=NoPixelPressure;quiet_=0;}
        else if(predictedMs>target*1.015&&late>=7){
            quiet_=0;
            pressure=AtFloor;
            if(edge>minimum){
                pressure=OverBudget;
                // Find the most detailed affordable 32 px tier. Limit changes
                // to 96 pixels at a time and never supersample a small viewport.
                choice=std::min(width,((edge-1)/32+1)*32);
                for(unsigned i=0;i<3&&choice>minimum;++i){
                    choice=std::max(minimum,choice-32);
                    if(cost(choice)<=target*.97)break;
                }
            }
        }else if(width<ceiling&&width<viewportEdge&&late==0&&
                 cost(std::min(ceiling,width+32))<target*.92){
            pressure=Headroom;
            if(++quiet_>=(competition.shared?96u:48u)){
                for(unsigned i=0;i<3&&choice<ceiling&&choice<viewportEdge;++i){
                    auto next=std::min(ceiling,choice+32);
                    if(cost(next)>=target*.92)break;
                    choice=next;
                }
            }
        }else{pressure=Balanced;quiet_=0;}
        if(choice!=width){
            if(maximum&&choice<width){
                probeWidth_=width;probeCost_=current;probeFrames_=0;
            }
            width=choice;++changes;quiet_=count_=0;
            // Do not let outstanding old-size timestamps or the first allocation
            // at the new size trigger a second transition.
            accepted_=serial+2;holdUntil_=serial+30;
        }
        return width;
    }
private:
    unsigned probeWidth_{},probeFrames_{};
    double probeCost_{};
    static constexpr unsigned window=10;
    std::array<double,window> costs_{},pixelCosts_{};
    unsigned count_{},quiet_{},misses_{},viewport_{};
    std::uint64_t accepted_{},last_{},holdUntil_{};
};

// Per-player overrides. Scene defaults remain in force unless specified.
struct SpatialOptions {
    enum class AA { Scene, Off, FXAA, TAA };
    enum class Upscale { Scene, Off, On };
    enum class AO { Scene, Off, Medium, High };
    unsigned shadowEdge{};
    AA aa{};
    Upscale upscale{};
    AO ao{};
    bool matchViewport{};
    unsigned reconstructionBase{}; // optional fixed TAA output reference
    unsigned materialBudgetMiB{}; // 0 = 384 MiB. Applies on next spatial pass.
    bool operator==(const SpatialOptions&) const=default;
};

// A render view is planned before creating GPU resources. The input names
// device capabilities separately from the authored preset and user overrides.
struct ViewRequest {
    unsigned width{},height{};
    float scale{1};
    unsigned sampleSupport{1}, edgeLimit{};
    bool software{},economy{},adventure{},temporal{},post{},bloom{},occlusion{};
};
struct RenderPlan {
    unsigned width{},height{},outputWidth{},outputHeight{},samples{};
    bool taa{},resolve{},post{},ao{},glow{};
    // Active target payload only. No swap chain, shadows, driver padding,
    // borrowed layer handles, mesh/texture caches or deferred releases.
    std::uint64_t targetBytes() const {
        const std::uint64_t pixels=std::uint64_t(width)*height;
        const std::uint64_t output=std::uint64_t(outputWidth)*outputHeight;
        return pixels*4*(samples==1?2:1+2*samples)
             + (resolve?output*16:0) + (ao?std::uint64_t(width/2)*(height/2)*4:0)
             + (post?output*4:0) + (glow?std::uint64_t(outputWidth/4)*(outputHeight/4)*8:0);
    }
};

inline RenderPlan planView(const ViewRequest& v,const SpatialOptions& opt={}){
    if(!v.width||!v.height||!std::isfinite(v.scale)||v.scale<0)
        throw std::invalid_argument("Invalid render view");
    using AA=SpatialOptions::AA;
    using AO=SpatialOptions::AO;
    using Upscale=SpatialOptions::Upscale;
    RenderPlan result;
    result.taa=opt.aa==AA::Scene?v.temporal:opt.aa==AA::TAA;
    const bool requestAO=opt.ao==AO::Medium||opt.ao==AO::High;
    result.resolve=result.taa||requestAO;
    result.ao=requestAO||(result.taa&&opt.ao==AO::Scene&&v.occlusion);
    const bool upscale=result.taa&&!v.software&&(opt.upscale==Upscale::On||
        (opt.upscale==Upscale::Scene&&v.economy&&v.post));
    result.post=v.post||opt.aa==AA::FXAA||upscale;
    result.glow=result.post&&v.post&&v.bloom;
    result.samples=v.economy||result.resolve||opt.aa!=AA::Scene?1u:std::clamp(v.sampleSupport,1u,32u);
    const float preset=v.software?768.f:v.economy?864.f:v.adventure?1440.f:2048.f;
    const float ceiling=v.edgeLimit&&!v.software?float(std::clamp(v.edgeLimit,640u,2048u)):preset;
    const float longest=float(std::max(v.width,v.height)), limit=ceiling/longest;
    const bool direct=opt.matchViewport&&!v.software;
    const float scale=direct?std::min(v.scale,limit):std::clamp(v.scale*(v.adventure?1.f:1.075f),.225f*limit,limit);
    auto pixels=[&](float x){
        return direct?std::max(8u,unsigned(std::round(x))):std::max(32u,(unsigned(x)+31u)&~31u);
    };
    result.outputWidth=result.width=pixels(float(v.width)*scale);
    result.outputHeight=result.height=pixels(float(v.height)*scale);
    if(upscale){
        const auto edge=std::max({result.width,result.height,opt.reconstructionBase});
        const float cap=(direct?2048.f:std::min(1.42f*edge,1440.f))/longest;
        const float out=std::min(cap,v.scale);
        result.outputWidth=std::max(result.width,pixels(float(v.width)*out));
        result.outputHeight=std::max(result.height,pixels(float(v.height)*out));
    }
    return result;
}

// Single-threaded canvas. Dimensions passed to open/resize are client pixels.
// Each successful begin() starts in pixel coordinates and requires one end().
class Canvas {
public:
    Canvas();
    ~Canvas();
    struct Adapter {
        unsigned index{},vendor{},device{},subsystem{},revision{};
        std::uint64_t dedicatedMiB{};
        bool software{},dx12{};
    };
    // DXGI indices are local to this adapter enumeration, not stable IDs.
    static std::vector<Adapter> adapters();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    void open(void* hwnd, int width, int height);
    void resize(int width, int height);
    bool begin(Color clear);
    // Bound one DX12 admission wait (zero polls, maximum 16 ms per call).
    // Deferred leaves resources and the submission cursor untouched. Pump
    // events and retry this same frame. Only Ready requires a matching end().
    // Device initialization, the driver and OS scheduling can add latency.
    // Ten seconds of observed queue inactivity raises a timeout error.
    // Pending resources stay owned until retirement or actual device loss.
    FrameStart tryBegin(Color clear,unsigned waitMs);
    void end(bool vsync);
    // After end(), poll the first image's existing fence for at most one
    // slice. A false result means the host can pump messages before retrying.
    bool finishStartup(unsigned waitMs=16);
    // Optional bounded wait between end and the next input sample. Wake on
    // a completed queue fence, an input message or the high-resolution timer.
    double paceInput(double renderMs,int pending,double& requestedMs);
    bool software() const;
    bool d3d12() const;
    bool dxrSupported() const; // Advertised tier on the selected device.
    bool dxrActive() const;    // DXR-generated probe hits used this frame.
    bool computeRays() const;  // Hits from the D3D12 compute traversal.
    bool rayReuse() const;     // At least one viewport reused all its hits.
    void profileGpu(bool enable);
    // A zero ceiling restores the scene preset. This does not resize UI or the window.
    void spatialBudget(unsigned longEdge);
    void spatialOptions(SpatialOptions options);
    // Between frames: drop scene assets, instance pages and viewport history.
    // Shaders and the graphics device survive. The next 3D draw repopulates.
    void trimSpatialCache();
    // Between frames: release sprites, text layouts and path realisations.
    // User layers, the device and all 3D resources stay live.
    void trimDrawingCache();
    std::uint64_t spriteCacheBytes() const; // decoded RGBA payload only
    unsigned spriteCount() const;
    unsigned spatialResolution() const;
    unsigned reconstructedResolution() const;
    GpuTiming gpuTiming() const;
    FramePacing framePacing() const;
    std::span<const GpuTiming> resolvedTimings() const;
    unsigned skinnedInstances() const;
    unsigned texturedDraws() const;
    unsigned activeLights() const;
    void spatial(const studio::Project&, const studio::Space&, float time, int selected=0);

    // Optional D3D11 editor interop. All native handles are borrowed for one frame.
    // Layers remain available until resized or the device is replaced.
    void* device() const;
    void* renderLayer(unsigned slot, unsigned width, unsigned height, Color clear,
                      const std::function<void()>& draw);
    void overlay(const std::function<void()>& draw);

    // Replaces the current transform. Screen = logical * scale + offset.
    void transform(float scale, float dx, float dy);
    // Compose local coordinates with the existing viewport, then restore it.
    void pushTransform(float x, float y, float degrees = 0, float sx = 1, float sy = 1);
    void popTransform();
    void clip(float x, float y, float w, float h);
    void unclip();

    void rect(float x, float y, float w, float h, Color c, float radius = 0);
    void outline(float x, float y, float w, float h, Color c, float weight = 1, float radius = 0);
    void line(float x1, float y1, float x2, float y2, Color c, float weight = 1);
    void circle(float x, float y, float radius, Color c);
    void ring(float x, float y, float radius, Color c, float weight = 1);
    void ellipse(float x, float y, float rx, float ry, Color c, float weight = 1, float degrees = 0);
    void glow(float x, float y, float radius, Color center);
    // Paths use logical points. Strokes have rounded caps, fills close automatically.
    void path(std::span<const Vec2> points, Color color, float thickness = 1);
    void fillPath(std::span<const Vec2> points, Color color);

    // Requires COM. A filename identifies a cached texture for this device.
    // Destination is top-left plus size. Positive degrees rotate clockwise about its center.
    void sprite(std::wstring_view path, float x, float y, float w, float h,
                float degrees = 0, float opacity = 1, SpriteRect src = {});

    void sprite(ImageView image, float x, float y, float w, float h, unsigned tint = 0xffffff);
    void text(std::wstring_view s, float x, float y, float w, float h, float size, Color c,
              Align align = Align::Left, bool bold = false);

    // Draw a premultiplied HLSL pass in the current transform and clip.
    // 1 alloy, 2 plasma, 3 reactor, 4 glass. On failure nothing is drawn,
    // so a host can use its regular shape renderer on unsupported devices.
    bool material(float x, float y, float w, float h, unsigned shader, unsigned rgb,
                  bool circle, float time, float emission, float roughness,
                  std::string_view expression = {});
    static bool validateShader(std::string_view expression, std::string& error);

    // Synchronous capture of the current frame, before end(). Requires COM.
    void savePng(std::wstring_view path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya
