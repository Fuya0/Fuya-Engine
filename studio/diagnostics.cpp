#include "editor.hpp"
#include <psapi.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <unordered_map>
#include <span>

namespace studio {
namespace {
namespace ui=ImGui;
constexpr size_t historyLimit=360,logLimit=1024;
constexpr ImU32 blue=IM_COL32(87,164,255,255),mint=IM_COL32(82,220,187,255);
constexpr ImU32 amber=IM_COL32(254,187,89,255),purple=IM_COL32(192,151,255,255);
constexpr ImU32 textColor=IM_COL32(216,225,238,255),muted=IM_COL32(146,163,184,255);
constexpr ImU32 stroke=IM_COL32(46,55,69,255),bg=IM_COL32(17,22,30,255);
constexpr ImU32 severity[]{blue,amber,IM_COL32(255,119,117,255)};
constexpr const char* labels[]{"消息","警告","错误"};

void clipped(ImVec2 p,float width,ImU32 color,const std::string& text) {
    if(width<=2)return;
    auto* draw=ui::GetWindowDrawList();
    draw->PushClipRect(p,{p.x+width,p.y+ui::GetFontSize()+3},true);
    draw->AddText(p,color,text.c_str());
    draw->PopClipRect();
}

struct LogRow {int index,count;};
bool contains(std::string_view text,std::string_view needle) {
    const auto fold=[](char c){return c>='A'&&c<='Z'?c+32:int(c);};
    return needle.empty()||std::search(text.begin(),text.end(),needle.begin(),needle.end(),
        [&](char a,char b){return fold(a)==fold(b);})!=text.end();
}

// Retain every timestamp. Collapse matching entries only in the view, with
// the newest occurrence carrying the detail selection and repeat count.
std::vector<LogRow> filtered(const App& app) {
    std::vector<LogRow> rows;
    std::unordered_map<std::string_view,size_t> seen[3];
    for(int index=int(app.messages.size())-1;index>=0;--index){
        const auto& m=app.messages[index];
        if(!app.showLog[m.level]||(!contains(m.text,app.logQuery)&&!contains(m.time,app.logQuery)))continue;
        if(app.mergeLog){
            auto [pos,inserted]=seen[m.level].try_emplace(m.text,rows.size());
            if(!inserted){
                rows[pos->second].count+=m.count;
                continue;
            }
        }
        rows.push_back({index,m.count});
    }
    std::reverse(rows.begin(),rows.end());
    return rows;
}

std::string lineFor(const LogEntry& msg,int count) {
    auto line=std::format("[{}] [{}] {}",msg.time,labels[msg.level],msg.text);
    if(count>1)line+=std::format("   ×{}",count);
    return line;
}

void logItem(App& app,LogRow row) {
    const auto& msg=app.messages[row.index];
    ui::PushID(row.index);
    float width=std::max(1.f,ui::GetContentRegionAvail().x);
    float height=ui::GetFontSize()+8;
    bool selected=app.logChoice==row.index;
    auto p=ui::GetCursorScreenPos();
    if(ui::Selectable("##line",selected,ImGuiSelectableFlags_None,{width,height}))
        app.logChoice=selected?-1:row.index;
    auto draw=ui::GetWindowDrawList();
    const auto color=severity[msg.level];
    draw->AddCircleFilled({p.x+7,p.y+height*.5f},3.5f,color);
    const float font=ui::GetFontSize();
    float offset=18,right=p.x+width-4;
    if(width>=215){
        draw->AddText({p.x+offset,p.y+4},muted,msg.time.c_str());
        offset+=ui::CalcTextSize(msg.time.c_str()).x+9;
    }
    if(row.count>1){
        auto badge="×"+std::to_string(row.count);
        right-=ui::CalcTextSize(badge.c_str()).x;
        draw->AddText({right,p.y+4},color,badge.c_str());
        right-=6;
    }
    auto end=msg.text.find_first_of("\r\n");
    clipped({p.x+offset,p.y+4},right-p.x-offset,msg.level?color:textColor,msg.text.substr(0,end));
    if(ui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)&&ui::BeginTooltip()){
        ui::PushTextWrapPos(font*31);
        ui::TextUnformatted(msg.text.c_str());
        ui::PopTextWrapPos();
        ui::EndTooltip();
    }
    if(ui::BeginPopupContextItem("##options")){
        if(ui::MenuItem("复制消息"))ui::SetClipboardText(msg.text.c_str());
        if(ui::MenuItem("复制完整记录"))ui::SetClipboardText(lineFor(msg,row.count).c_str());
        if(ui::MenuItem("查看详情"))app.logChoice=row.index;
        ui::EndPopup();
    }
    ui::PopID();
}

const char* gpuStatus(fuya::GpuStatus state) {
    using enum fuya::GpuStatus;
    switch(state) {
    case Pending:return "异步回读中";
    case Valid:return "GPU 硬件";
    case Disjoint:return "时钟无效";
    case Busy:return "查询环已满";
    case Software:return "WARP 软件渲染";
    case Unsupported:return "时间戳不可用";
    default:return "未采样";
    }
}
std::string gpuCell(float value){
    return value<0||!std::isfinite(value)?std::string{}:std::format("{:.5f}",value);
}

void saveHistory(App& app) {
    if(app.samples.empty()||app.workspace.empty())return;
    try{
        SYSTEMTIME now{};GetLocalTime(&now);
        auto name=std::format(L"profile-{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}.csv",
            now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        const auto path=app.workspace/name;
        if(fs::exists(path)){app.log("同名采样文件已存在，请重试",1);return;}
        std::ofstream csv;
        csv.exceptions(std::ios::failbit|std::ios::badbit);
        csv.open(path,std::ios::binary);
        csv<<"frame,interval_ms,logic_cpu_ms,views_cpu_ms,ui_cpu_ms,working_set_mib,steps,contacts,particles,ui_triangles,physics_cpu_ms,lua_cpu_ms,lua_calls,lua_instances,lua_heap_bytes,gpu_frame_id,gpu_status,frame_gpu_ms,viewport_gpu_ms,geometry_gpu_ms,ui_gpu_ms,spatial_draws,spatial_triangles,spatial_passes,instances,cached_instances,instance_bytes,post_passes,terrain_pages,page_uploads,page_releases,terrain_bytes,page_draws,shadow_cascades,shadow_draws,gi_probes,fog_steps,gi_bounces,probe_rays,ray_triangles,bvh_nodes,taa_views,taa_age,clusters_drawn,clusters_culled,cluster_pages,cluster_uploads,cluster_fallbacks,cluster_upload_bytes,color_pages,color_uploads,color_misses,color_bytes,resolve_edge,ao_samples,"
             "private_mib,prepare_gpu_ms,shadow_gpu_ms,main_gpu_ms,post_gpu_ms,material_bytes,material_budget_bytes,texture_gpu_bytes,mesh_gpu_bytes,instance_gpu_bytes,source_copy_bytes,index_bytes_saved,"
             "textures,models,texture_hits,texture_uploads,model_hits,model_uploads,cache_evictions,cache_denied,"
             "target_bytes,cull_candidates,cull_rejected,cull_groups,render_jobs,merged_draws,merged_shadows,binds_skipped,graph_passes,command_lists,worker_lists,indirect_draws,occlusion_candidates,lod_tests,lod_reduced,lod_triangles_saved,solid_ms,visibility_ms,foliage_ms,overlay_ms,fence_ms,acquire_ms,allocator_ms,queue_depth,native_draws,async_dispatches,pso_hits,pso_misses,hiz_levels,hiz_texels,queue_limit,queue_after,queue_changes,native_resident_bytes,texture_reuse,texture_imports,gpu_busy_pct,gpu_clock_mhz,gpu_temp_c,local_used_mib,local_budget_mib,nonlocal_used_mib,nonlocal_budget_mib,gpu_age_ms,health_sample,gpu_vendor,gpu_device,gpu_process_pct,gpu_uma,gpu_dedicated_mib,prepass_draws,prepass_triangles,early_draws,vrs_tier,vrs_draws,gpu_materials,material_tables,table_reuse,pool_hits,pool_bytes,solver_bodies,solver_dynamic,solver_sleeping,solver_islands,solver_substeps,solver_candidates,solver_pairs,solver_warm_starts,solver_iterations,solver_sweeps,solver_penetration,solver_normal_residual,solver_workers,solver_parallel_batches,solver_colors,solver_serial_rows,solver_parallel_rows\r\n";
        int frame{};
        for(const auto& v:app.samples){
            const auto& cache=v.gpu.cache;
            csv<<std::format("{},{:.5f},{:.5f},{:.5f},{:.5f},{},{},{},{},{},{:.5f},{:.5f},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
            ++frame,v.frame,v.logic,v.views,v.render,gpuCell(v.resident),v.steps,int(v.contacts),int(v.particles),v.triangles,
            v.physics,v.script,v.calls,v.scripts,v.luaBytes,v.gpu.frame,gpuStatus(v.gpu.status),
            gpuCell(v.gpu.totalMs),gpuCell(v.gpu.viewMs),gpuCell(v.gpu.spatialMs),gpuCell(v.gpu.uiMs),
            v.gpu.draws,v.gpu.triangles,v.gpu.passes,v.gpu.instances,v.gpu.cachedInstances,v.gpu.instanceBytes,v.gpu.postPasses,
            v.gpu.terrainPages,v.gpu.pageUploads,v.gpu.pageReleases,v.gpu.terrainBytes,v.gpu.pageDraws,
            v.gpu.shadowCascades,v.gpu.shadowDraws,v.gpu.probeCount,v.gpu.fogSteps,
            v.gpu.giBounces,v.gpu.traceRays,v.gpu.traceTriangles,v.gpu.traceNodes,
            v.gpu.temporalViews,v.gpu.historyFrames,v.gpu.clusterVisible,v.gpu.clusterCulled,v.gpu.clusterResident,
            v.gpu.clusterUploads,v.gpu.clusterFallbacks,v.gpu.clusterBytes,v.gpu.virtualPages,
            v.gpu.virtualUploads,v.gpu.virtualMisses,v.gpu.virtualBytes,v.gpu.reconstructedEdge,v.gpu.ambientSamples);
            csv<<std::format(",{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
                gpuCell(v.privateMiB),gpuCell(v.gpu.prepareMs),gpuCell(v.gpu.shadowMs),gpuCell(v.gpu.opaqueMs),gpuCell(v.gpu.postMs),
                cache.materialBytes,cache.materialBudgetBytes,cache.textureGpuBytes,cache.meshGpuBytes,cache.instanceGpuBytes,
                cache.sourceCopyBytes,cache.indexBytesSaved,cache.textures,cache.models,cache.textureHits,cache.textureUploads,
                cache.modelHits,cache.modelUploads,cache.evictions,cache.denied);
            const auto& w=v.gpu.work;
            csv<<std::format(",{},{},{},{},{},{},{},{}",v.gpu.viewTargetBytes,
                w.candidates,w.rejected,w.groups,w.jobs,w.mergedDraws,w.mergedShadows,w.bindsSkipped);
            csv<<std::format(",{},{},{},{},{},{},{},{}",w.graphPasses,w.commandLists,w.workerLists,w.indirectDraws,
                w.occlusionCandidates,w.lodTests,w.lodReduced,w.lodTrianglesSaved);
            csv<<std::format(",{},{},{},{}",gpuCell(v.gpu.solidMs),gpuCell(v.gpu.occlusionMs),
                gpuCell(v.gpu.foliageMs),gpuCell(v.gpu.overlayMs));
            const auto& pace=v.pacing;
            csv<<std::format(",{:.5f},{:.5f},{:.5f},{},{},{},{},{},{},{}",
                pace.fenceMs,pace.acquireMs,pace.allocatorMs,pace.depth,pace.nativeDraws,pace.asyncDispatches,
                pace.psoHits,pace.psoMisses,w.hiZLevels,w.hiZTexels);
            const auto& h=v.gpu.health;
            csv<<std::format(",{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
                pace.limit,pace.after,pace.changes,pace.nativeResidentBytes,pace.textureReuse,pace.textureImports,
                h.busyPct,h.clockMHz,h.temperatureC,h.localUsedMiB,h.localBudgetMiB,h.nonLocalUsedMiB,h.nonLocalBudgetMiB,
                h.ageMs,h.sample,h.vendor,h.device,h.processBusyPct);
            csv<<std::format(",{},{},{},{},{},{},{},{},{},{},{},{}",pace.uma,pace.dedicatedMiB,
                pace.prepassDraws,pace.prepassTriangles,pace.earlyDraws,pace.vrsTier,pace.vrsDraws,
                pace.gpuMaterials,pace.materialTables,pace.tableReuse,pace.poolHits,pace.poolBytes);
            const auto& stats=v.solver;
            csv<<std::format(",{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\r\n",stats.bodies,stats.dynamic,
                stats.sleeping,stats.islands,stats.substeps,stats.candidates,stats.contacts,stats.warmStarts,
                stats.iterations,stats.sweeps,stats.maxPenetration,stats.maxResidual,
                stats.workers,stats.parallelBatches,stats.colors,stats.serialRows,stats.parallelRows);
        }
        csv.close();
        app.s.say(L"已导出帧采样  "+path.wstring());
    }catch(const std::exception&){
        app.s.say(L"采样导出失败，请检查工作区写入权限",true);
    }
}

struct Summary {
    fuya::FrameTimeStats interval,device;
    float peakPrivate{-1},peakResident{-1},privateDelta{};
    explicit Summary(const std::deque<Sample>& data) {
        std::array<double,historyLimit> times{},gpu{};
        std::size_t frames{},measured{};
        float firstPrivate=-1;
        for(const auto& v:data){
            times[frames++]=v.frame;
            if(v.gpu.status==fuya::GpuStatus::Valid)gpu[measured++]=v.gpu.totalMs;
            peakResident=std::max(peakResident,v.resident);
            if(v.privateMiB>=0){
                if(firstPrivate<0)firstPrivate=v.privateMiB;
                peakPrivate=std::max(peakPrivate,v.privateMiB);
                privateDelta=v.privateMiB-firstPrivate;
            }
        }
        interval=fuya::summarizeFrames(std::span<double>(times).first(frames));
        device=fuya::summarizeFrames(std::span<double>(gpu).first(measured));
    }
};

// Query the same device the canvas uses, only when the details tooltip is open.
std::string adapterName(Canvas& canvas) {
    auto* device=static_cast<ID3D11Device*>(canvas.device());
    if(!device)return {};
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))||
       FAILED(dxgi->GetAdapter(&adapter))||FAILED(adapter->GetDesc(&desc)))return {};
    return utf8(desc.Description);
}

bool gpuMode(int mode){return mode==3||mode==5;}
std::string memoryLabel(float mib){
    return mib>=0?std::format("{:.1f} MiB",mib):"--";
}

void metricRow(const Summary& stat,const Sample& v,Canvas& canvas,int mode) {
    auto p=ui::GetCursorScreenPos();
    float w=std::max(1.f,ui::GetContentRegionAvail().x);
    float h=ui::GetFontSize()+5;
    ui::Dummy({w,h});
    const int n=w>=455?5:w>=338?4:w>=245?3:2;
    const float step=std::floor(w/n);
    const bool gpu=gpuMode(mode);
    const auto& t=gpu?stat.device:stat.interval;
    const auto& cache=v.gpu.cache;
    std::array<std::string,5> cells;
    if(mode==4){
        cells={"专用",memoryLabel(v.privateMiB),"工作集",memoryLabel(v.resident),
               stat.peakPrivate<0?"--":std::format("{:+.1f} MiB",stat.privateDelta)};
    }else if(mode==6){
        cells={"材质预算",cache.materialBudgetBytes?std::format("{:.0f}%",100.*cache.materialBytes/cache.materialBudgetBytes):"--",
               std::format("贴图 {}",cache.textures),std::format("模型 {}",cache.models),std::format("回收 {}",cache.evictions)};
    }else{
        cells={stat.interval.count?std::format("{:.0f} FPS",1000/stat.interval.mean):"-- FPS",
               !gpu?std::format("{:.2f} ms",v.frame):v.gpu.status==fuya::GpuStatus::Valid?std::format("{:.2f} ms",v.gpu.totalMs):gpuStatus(v.gpu.status),
               t.count?std::format("P95 {:.1f}",t.p95):"P95 --",
               t.count?std::format("P99 {:.1f}",t.p99):"P99 --",
               t.count?std::format("≥50 ms  {}",t.hitches):"--"};
    }
    for(int i=0;i<n;++i)
        clipped({p.x+step*i+2,p.y+2},step-4,i==0?mint:i==1?blue:textColor,cells[i]);
    if(!ui::IsItemHovered()||!ui::BeginTooltip())return;
    if(mode==4){
        ui::Text("采样窗口    %zu 帧",stat.interval.count);
        ui::Text("专用提交   %s    峰值 %s",memoryLabel(v.privateMiB).c_str(),memoryLabel(stat.peakPrivate).c_str());
        ui::Text("工作集      %s    峰值 %s",memoryLabel(v.resident).c_str(),memoryLabel(stat.peakResident).c_str());
        if(stat.peakPrivate>=0)ui::Text("首尾专用提交变化   %+.2f MiB",stat.privateDelta);
    }else if(mode==5&&v.gpu.solidMs>=0){
        ui::Text("不透明与光照 %.2f ms    遮挡检测 %.2f ms",v.gpu.solidMs,v.gpu.occlusionMs);
        ui::Text("植被与裁剪 %.2f ms    天空与叠加 %.2f ms",v.gpu.foliageMs,v.gpu.overlayMs);
    }else if(mode==6){
        ui::Text("材质预算    %.1f / %.1f MiB",cache.materialBytes/1048576.,cache.materialBudgetBytes/1048576.);
        ui::Text("贴图   命中 %u   上传 %u    模型   命中 %u   上传 %u",cache.textureHits,cache.textureUploads,cache.modelHits,cache.modelUploads);
        ui::Text("回收 %u    拒绝 %u    源数据副本 %.2f MiB",cache.evictions,cache.denied,cache.sourceCopyBytes/1048576.);
        ui::Text("索引节省 %.2f MiB    渲染目标 %.2f MiB",cache.indexBytesSaved/1048576.,v.gpu.viewTargetBytes/1048576.);
        const auto& work=v.gpu.work;
        ui::Separator();
        ui::Text("剔除 %u / %u    空间分组 %u    渲染分块 %u",work.rejected,work.candidates,work.groups,work.jobs);
        ui::Text("渲染通道 %u    命令列表 %u    工作线程录制 %u",work.graphPasses,work.commandLists,work.workerLists);
        ui::Text("遮挡候选 %u    间接绘制 %u    Hi-Z %u 层",work.occlusionCandidates,work.indirectDraws,work.hiZLevels);
        if(canvas.d3d12()){
            const auto& pace=v.pacing;
            ui::Text("DX12 原生绘制 %u    异步计算 %u    在途帧 %u",pace.nativeDraws,pace.asyncDispatches,pace.depth);
            ui::Text("围栏等待 %.2f ms    获取缓冲 %.2f ms    分配器 %.2f ms",pace.fenceMs,pace.acquireMs,pace.allocatorMs);
            ui::Text("PSO 缓存    命中 %u    新建 %u",pace.psoHits,pace.psoMisses);
            ui::Text("深度预通过 %u 次 / %u 三角形    提前深度测试 %u 次",
                pace.prepassDraws,pace.prepassTriangles,pace.earlyDraws);
            ui::Text("VRS 等级 %u    变速绘制 %u    GPU 材质绑定 %u",pace.vrsTier,pace.vrsDraws,pace.gpuMaterials);
            ui::Text("材质表 %u    复用 %u    空闲目标池 %.1f MiB    取用 %u",
                pace.materialTables,pace.tableReuse,pace.poolBytes/1048576.,pace.poolHits);
            ui::Text("队列上限 %u    等待后 %u    调整 %u 次",pace.limit,pace.after,pace.changes);
            ui::Text("原生材质 %.1f MiB    复用 %u    导入 %u",pace.nativeResidentBytes/1048576.,pace.textureReuse,pace.textureImports);
        }
        if(const auto& health=v.gpu.health;health.sample){
            const auto read=[](float value,const char* unit){
                return value<0?std::string("—"):std::format("{:.1f}{}",value,unit);
            };
            ui::Text("GPU 最忙节点 %s    本进程 %s    采样距今 %.0f ms",
                read(health.busyPct,"%").c_str(),read(health.processBusyPct,"%").c_str(),health.ageMs);
            ui::Text("频率 %s    温度 %s",read(health.clockMHz," MHz").c_str(),read(health.temperatureC," °C").c_str());
            ui::Text("本地显存 %s / %s    非本地 %s / %s",
                read(health.localUsedMiB," MiB").c_str(),read(health.localBudgetMiB," MiB").c_str(),
                read(health.nonLocalUsedMiB," MiB").c_str(),read(health.nonLocalBudgetMiB," MiB").c_str());
        }
        ui::Text("自动 LOD 降级 %u / %u    减少 %u 个三角形",work.lodReduced,work.lodTests,work.lodTrianglesSaved);
        ui::Text("合并绘制 %u    其中阴影 %u    省去绑定 %u",work.mergedDraws,work.mergedShadows,work.bindsSkipped);
        const auto pool=fuya::taskPool().stats();
        ui::Text("当前线程池    工作线程 %zu    执行中 %zu    排队 %zu",pool.workers,pool.running,pool.queued);
    }else{
        if(gpu){
            ui::Text("%s    %s",canvas.d3d12()?"DX12":"DX11",adapterName(canvas).c_str());
            ui::Text("光线求交   %s",!v.gpu.traceRays?"未启用":canvas.dxrActive()?"DXR":canvas.computeRays()?"DX12 Compute":"Shader BVH");
            ui::Text("%s    有效样本 %zu / %zu",gpuStatus(v.gpu.status),t.count,stat.interval.count);
        }else ui::Text("帧间隔    有效样本 %zu",t.count);
        if(t.count){
            ui::Text("平均 %.2f ms    最大 %.2f ms",t.mean,t.peak);
            ui::Text("P50 %.2f    P95 %.2f    P99 %.2f ms",t.p50,t.p95,t.p99);
            ui::Text("超过 60 Hz 预算   %zu 帧    %.1f%%",t.overBudget,100.*t.overBudget/t.count);
            ui::Text("达到 50 ms   %zu 帧",t.hitches);
        }
        ui::Text("工作集 %s    专用提交 %s",memoryLabel(v.resident).c_str(),memoryLabel(v.privateMiB).c_str());
    }
    ui::EndTooltip();
}

struct Series {
    const char* name;
    float Sample::* field;
    ImU32 color;
    float fuya::GpuTiming::* counter{};
    std::uint64_t fuya::RenderCacheStats::* bytes{};
    float operator()(const Sample& v) const{
        if(bytes)return static_cast<float>(v.gpu.cache.*bytes)/1048576.f;
        if(!counter)return v.*field;
        const auto ms=v.gpu.*counter;
        return v.gpu.status==fuya::GpuStatus::Valid&&std::isfinite(ms)?ms:-1.f;
    }
};
constexpr Series series[]{
    {"帧时",&Sample::frame,blue},{"逻辑",&Sample::logic,mint},
    {"视口",&Sample::views,amber},{"界面",&Sample::render,purple}
};

constexpr Series simulation[]{
    {"逻辑",&Sample::logic,blue},{"刚体",&Sample::physics,mint},{"Lua",&Sample::script,amber}
};
constexpr Series actors[]{
    {"活跃粒子",&Sample::particles,blue},{"接触点",&Sample::contacts,mint}
};
constexpr Series timings[]{
    {"整帧",nullptr,blue,&fuya::GpuTiming::totalMs},
    {"视口",nullptr,mint,&fuya::GpuTiming::viewMs},
    {"3D",nullptr,amber,&fuya::GpuTiming::spatialMs},
    {"UI",nullptr,purple,&fuya::GpuTiming::uiMs}
};
constexpr Series stages[]{
    {"准备",nullptr,blue,&fuya::GpuTiming::prepareMs},
    {"阴影",nullptr,mint,&fuya::GpuTiming::shadowMs},
    {"主场景",nullptr,amber,&fuya::GpuTiming::opaqueMs},
    {"后期",nullptr,purple,&fuya::GpuTiming::postMs}
};
constexpr Series memory[]{
    {"专用提交",&Sample::privateMiB,blue},{"工作集",&Sample::resident,mint}
};
constexpr Series cacheUsage[]{
    {"贴图",nullptr,blue,nullptr,&fuya::RenderCacheStats::textureGpuBytes},
    {"网格",nullptr,mint,nullptr,&fuya::RenderCacheStats::meshGpuBytes},
    {"实例",nullptr,amber,nullptr,&fuya::RenderCacheStats::instanceGpuBytes}
};
std::span<const Series> traces(int mode) {
    if(mode==6)return cacheUsage;
    if(mode==5)return stages;
    if(mode==4)return memory;
    if(mode==3)return timings;
    if(mode==1)return simulation;
    if(mode==2)return actors;
    return series;
}
void frameTip(const Sample& v,int index) {
    if(!ui::BeginTooltip())return;
    ui::Text("第 %d 帧    工作集 %s    专用提交 %s",index+1,memoryLabel(v.resident).c_str(),memoryLabel(v.privateMiB).c_str());
    ui::Separator();
    for(const auto& s:series)
        ui::TextColored(ui::ColorConvertU32ToFloat4(s.color),"%s   %.3f ms",s.name,v.*(s.field));
    ui::Separator();
    ui::Text("刚体 %.3f ms    Lua %.3f ms",v.physics,v.script);
    ui::Text("Lua 实例 %d    调用 %d    堆 %.2f KiB",v.scripts,v.calls,float(v.luaBytes)/1024);
    ui::Text("物理步 %d    接触点 %d    粒子 %d",v.steps,int(v.contacts),int(v.particles));
    if(const auto& sim=v.solver;sim.bodies){
        ui::Text("组件刚体 %u    动态 %u    休眠 %u    岛 %u",sim.bodies,sim.dynamic,sim.sleeping,sim.islands);
        ui::Text("子步 %u    候选对 %u    接触对 %u    扫掠 %u",sim.substeps,sim.candidates,sim.contacts,sim.sweeps);
        ui::Text("热启动 %u    求解轮次 %u    穿透 %.5g    法向残差 %.5g",
                 sim.warmStarts,sim.iterations,sim.maxPenetration,sim.maxResidual);
        ui::Text("求解线程 %u    并行批次 %u    着色组 %u",sim.workers,sim.parallelBatches,sim.colors);
        ui::Text("并行约束行 %u    串行约束行 %u",sim.parallelRows,sim.serialRows);
    }
    ui::Text("界面三角形 %d",v.triangles);
    ui::TextDisabled("逻辑耗时包含刚体与 Lua");
    ui::Separator();
    ui::Text("%s    #%llu",gpuStatus(v.gpu.status),static_cast<unsigned long long>(v.gpu.frame));
    for(const auto& s:timings)if(s(v)>=0)
        ui::TextColored(ui::ColorConvertU32ToFloat4(s.color),"%s   %.3f ms",s.name,s(v));
    for(const auto& s:stages)if(s(v)>=0)
        ui::TextColored(ui::ColorConvertU32ToFloat4(s.color),"%s   %.3f ms",s.name,s(v));
    if(v.gpu.passes)ui::Text("缓存   贴图 %.2f   网格 %.2f   实例 %.2f MiB",
        cacheUsage[0](v),cacheUsage[1](v),cacheUsage[2](v));
    ui::Text("3D 视图 %u   绘制 %u   三角形 %u",v.gpu.passes,v.gpu.draws,v.gpu.triangles);
    ui::Text("实例 %u   复用 %u   上传 %.1f KB   后处理 %u",v.gpu.instances,v.gpu.cachedInstances,
        v.gpu.instanceBytes/1024.f,v.gpu.postPasses);
    if(v.gpu.terrainPages)ui::Text("地形 %u 页   绘制 %u 次   +%u / -%u   %.2f MiB",v.gpu.terrainPages,
        v.gpu.pageDraws,v.gpu.pageUploads,v.gpu.pageReleases,v.gpu.terrainBytes/1048576.f);
    if(v.gpu.shadowCascades||v.gpu.probeCount||v.gpu.fogSteps)
        ui::Text("阴影 %u 级   %u 次绘制    间接光 %u 探针    体积雾 %u 步",
                 v.gpu.shadowCascades,v.gpu.shadowDraws,v.gpu.probeCount,v.gpu.fogSteps);
    if(v.gpu.temporalViews)ui::Text("时域重建    %u px    历史 %u 帧    遮蔽采样 %u",
            v.gpu.reconstructedEdge,v.gpu.historyFrames,v.gpu.ambientSamples);
    if(v.gpu.clusterResident||v.gpu.clusterVisible)
        ui::Text("簇  可见 %u  裁剪 %u  驻留 %u  降级 %u",v.gpu.clusterVisible,v.gpu.clusterCulled,v.gpu.clusterResident,v.gpu.clusterFallbacks);
    if(v.gpu.virtualPages||v.gpu.virtualUploads)
        ui::Text("纹理页    驻留 %u   上传 %u   缺页 %u   %.1f MiB",v.gpu.virtualPages,v.gpu.virtualUploads,v.gpu.virtualMisses,v.gpu.virtualBytes/1048576.);
    if(v.gpu.giBounces||v.gpu.traceNodes)ui::Text("反弹 %u 次   %u 条射线    BVH  %u 节点 / %u 面",
        v.gpu.giBounces,v.gpu.traceRays,v.gpu.traceNodes,v.gpu.traceTriangles);
    if(v.gpu.spatialMs<0)ui::TextDisabled("本帧未提交 3D 网格或采样不可用");
    ui::TextDisabled("单击冻结，拖动查看历史帧");
    ui::EndTooltip();
}

int graph(App& app,float height,const Summary& stat,int mode) {
    const auto& data=app.samples;
    const int n=int(data.size());
    const float width=std::max(2.f,ui::GetContentRegionAvail().x);
    auto* draw=ui::GetWindowDrawList();
    const auto p=ui::GetCursorScreenPos();
    const ImVec2 end{p.x+width,p.y+height};
    ui::InvisibleButton("##trace",{width,height});
    draw->AddRectFilled(p,end,bg,4);
    draw->PushClipRect(p,end,true);
    const float right=end.x-3,left=p.x+2,base=end.y-4;
    const float plot=std::max(1.f,right-left);
    const auto fields=traces(mode);
    const auto& first=fields.front();
    float ceiling=std::max(20.f,std::ceil(static_cast<float>(stat.interval.p95)/4.f)*5.f);
    if(mode==3)ceiling=std::max(.5f,static_cast<float>(stat.device.p95)*1.28f);
    else if(mode){
        ceiling=mode==1?.05f:1.f;
        for(const auto& v:data)for(const auto& f:fields)
            ceiling=std::max(ceiling,f(v)*1.12f);
    }
    auto x=[&](int i){return right-(n-1-i)*plot/std::max(n-1,1);};
    auto y=[&](float value){return base-std::clamp(value/ceiling,0.f,1.f)*(height-8);};
    for(int i=1;i<4;++i){
        float at=p.y+height*i*.25f;
        draw->AddLine({left,at},{right,at},stroke);
    }
    for(int i=1;i<8;++i){
        float at=left+plot*i/8;
        draw->AddLine({at,p.y},{at,base},IM_COL32(33,42,54,255));
    }
    // 60 Hz target and a shaded interval curve. Outliers are marked rather
    // than flattening the rest of the history after a modal dialog or resize.
    const float target=y(1000.f/60);
    if(mode==0&&target<base-5)for(float at=left;at<right;at+=8)
        draw->AddLine({at,target},{at+4,target},IM_COL32(124,153,180,100));
    std::array<ImVec2,historyLimit> points{};
    for(auto& s:fields){
        int start{};
        auto flush=[&](int endIndex){
            if(endIndex-start>1)draw->AddPolyline(points.data()+start,endIndex-start,s.color,ImDrawFlags_None,&s==&first?1.7f:1.35f);
            else if(endIndex>start)draw->AddCircleFilled(points[start],1.5f,s.color);
        };
        for(int i=0;i<n;++i){
            const float value=s(data[i]);
            if(value<0){flush(i);start=i+1;continue;}
            points[i]={x(i),y(value)};
            if(&s==&first){
                if(value>ceiling)draw->AddCircleFilled(points[i],2,amber);
                if(i>start&&points[i].y<base&&points[i-1].y<base)
                    draw->AddQuadFilled(points[i-1],points[i],{x(i),base},{x(i-1),base},IM_COL32(64,134,236,29));
            }
        }
        flush(n);
    }
    int index=app.sampleSel>=0&&app.sampleSel<n?app.sampleSel:n-1;
    if(gpuMode(mode)&&app.collect)while(index>0&&data[index].gpu.status==fuya::GpuStatus::Pending)--index;
    const bool mouse=ui::IsItemHovered()||ui::IsItemActive();
    if(mouse){
        ui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        index=std::clamp(int(std::lround((ui::GetIO().MousePos.x-left)*(n-1)/plot)),0,n-1);
        if(ui::IsItemActive()||ui::IsItemClicked()){
            app.collect=false;
            app.sampleSel=index;
        }
    }
    if(mouse||!app.collect)draw->AddLine({x(index),p.y},{x(index),base},muted);
    if(first(data[index])>=0)draw->AddCircleFilled({x(index),y(first(data[index]))},3,blue);
    draw->PopClipRect();
    if(mouse)frameTip(data[index],index);
    return index;
}
void legend(const Sample& v,int mode) {
    auto p=ui::GetCursorScreenPos();
    float width=std::max(1.f,ui::GetContentRegionAvail().x);
    const float h=ui::GetFontSize()+2;
    ui::Dummy({width,h});
    auto fields=traces(mode);
    const float step=width/float(fields.size());
    for(int i=0;i<int(fields.size());++i){
        const auto& s=fields[i];
        const float x=p.x+step*i;
        ui::GetWindowDrawList()->AddCircleFilled({x+6,p.y+h*.5f},3,s.color);
        std::string label=s.name;
        if(mode==2)label+=std::format(" {}",int(v.*(s.field)));
        else if((mode==4||mode==6)&&step>=93)label+=s(v)<0?" --":std::format(" {:.1f}",s(v));
        else if(gpuMode(mode)&&step>=75)label+=s(v)<0?" --":std::format(" {:.2f}",s(v));
        else if(step>=107)label+=std::format(" {:.2f}",s(v));
        clipped({x+14,p.y},step-15,muted,label);
    }
    ui::SetItemTooltip("%s",mode==6?"GPU 缓存估算值，单位 MiB。网格不含分页地形。":
        mode==5?"GPU 各渲染阶段，单位为毫秒。主场景包含光照、天空和雾。":
        mode==4?"编辑器进程内存，单位 MiB。专用提交与工作集分别统计。":mode==3?"GPU 耗时包含队列空闲时间，单位为毫秒。视口包含 3D。":mode==2?"当前帧的活跃粒子与接触点数量":mode==1?"逻辑耗时包含刚体与 Lua":"视口和界面记录 CPU 提交耗时，单位为毫秒");
}
} // namespace

void App::log(std::string text,int level) {
    if(text.empty())return;
    // Keep the console bounded even if a Lua error carries a large source string.
    if(text.size()>8192){
        size_t n=8192;
        while(n&&(static_cast<unsigned char>(text[n])&0xc0u)==0x80u)--n;
        text.resize(n);text+="…";
    }
    SYSTEMTIME now{};GetLocalTime(&now);
    auto stamp=std::format("{:02}:{:02}:{:02}",now.wHour,now.wMinute,now.wSecond);
    messages.push_back({std::move(stamp),std::move(text),std::clamp(level,0,2)});
    if(messages.size()>logLimit){
        messages.pop_front();
        if(logChoice>=0)--logChoice;
    }
    ++logSerial;
}

void App::console() {
    const float width=ui::GetContentRegionAvail().x;
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{6,3});
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{5,4});
    int levels[3]{};
    for(const auto& e:messages)levels[e.level]+=e.count;
    auto inlineIfFits=[](float w){
        const auto right=ui::GetCursorScreenPos().x+ui::GetContentRegionAvail().x;
        if(ui::GetItemRectMax().x+ui::GetStyle().ItemSpacing.x+w<=right)ui::SameLine();
    };
    auto buttonWidth=[](const char* label){return ui::CalcTextSize(label).x+2*ui::GetStyle().FramePadding.x;};
    for(int i=0;i<3;++i){
        auto name=std::format("{} {}",labels[i],levels[i]);
        if(i)inlineIfFits(buttonWidth(name.c_str()));
        ui::PushStyleColor(ImGuiCol_Text,showLog[i]?severity[i]:muted);
        if(!showLog[i])ui::PushStyleColor(ImGuiCol_Button,bg);
        const bool toggle=ui::Button(name.c_str());
        ui::PopStyleColor(showLog[i]?1:2);
        if(toggle)showLog[i]=!showLog[i];
    }
    inlineIfFits(buttonWidth("选项"));
    if(ui::Button("选项"))ui::OpenPopup("##logs");
    if(ui::BeginPopup("##logs")){
        if(ui::MenuItem("跟随最新消息",nullptr,&pinLog))logLast=-1;
        ui::MenuItem("合并同类消息",nullptr,&mergeLog);
        ui::MenuItem("详情自动换行",nullptr,&wrapLog);
        ui::EndPopup();
    }
    const float controls=buttonWidth("复制结果")+buttonWidth("清空全部")+2*ui::GetStyle().ItemSpacing.x;
    if(width>=570)inlineIfFits(controls+120);
    const bool wrap=ui::GetContentRegionAvail().x<controls+76;
    ui::SetNextItemWidth(wrap?-1.f:ui::GetContentRegionAvail().x-controls);
    ui::InputTextWithHint("##q","搜索消息或时间",&logQuery,ImGuiInputTextFlags_EscapeClearsAll);
    auto rows=filtered(*this);
    if(!wrap)ui::SameLine();
    if(ui::Button("复制结果")){
        std::string clipboard;
        for(auto row:rows)clipboard+=lineFor(messages[row.index],row.count)+"\n";
        ui::SetClipboardText(clipboard.c_str());
    }
    ui::SetItemTooltip("复制当前筛选结果，共 %zu 条",rows.size());
    inlineIfFits(buttonWidth("清空全部"));
    if(ui::Button("清空全部")){
        messages.clear();rows.clear();logChoice=-1;
    }
    ui::SetItemTooltip("清空所有日志，包括筛选隐藏的记录");
    ui::PopStyleVar(2);
    const bool details=logChoice>=0&&std::any_of(rows.begin(),rows.end(),[&](auto& r){return r.index==logChoice;});
    const float available=ui::GetContentRegionAvail().y;
    const float reserve=details&&available>88?std::clamp(available*.45f,44.f,118.f):0;
    if(ui::BeginChild("##records",{0,-reserve})){
        if(rows.empty())ui::TextDisabled("%s",messages.empty()?"暂无日志":"没有匹配的消息");
        if(ui::IsWindowHovered()&&ui::GetIO().MouseWheel>0)pinLog=false;
        ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{2,1});
        ImGuiListClipper clip;
        clip.Begin(int(rows.size()),ui::GetFontSize()+9);
        while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i)logItem(*this,rows[i]);
        ui::PopStyleVar();
        if(pinLog&&logLast!=logSerial)ui::SetScrollHereY(1);
        logLast=logSerial;
    }
    ui::EndChild();
    if(reserve&&logChoice>=0&&logChoice<int(messages.size())){
        if(ui::BeginChild("##detail",{0,0},ImGuiChildFlags_Borders,
                wrapLog?ImGuiWindowFlags_None:ImGuiWindowFlags_HorizontalScrollbar)){
            if(wrapLog)ui::PushTextWrapPos(0);
            ui::TextUnformatted(messages[logChoice].text.c_str());
            if(wrapLog)ui::PopTextWrapPos();
        }
        ui::EndChild();
    }
}

void App::sample() {
    const auto now=Clock::now();
    if(current.frame<=0)current.frame=std::chrono::duration<float,std::milli>(now-sampleTime).count();
    sampleTime=now;
    c.profileGpu(collect||(autoGameBudget&&s.running));
    current.gpu=c.gpuTiming();
    current.pacing=c.framePacing();
    // Resolve once into the original slot, even while collection is paused.
    for(const auto& timing:c.resolvedTimings()){
        if(!timing.frame)continue;
        for(auto it=samples.rbegin();it!=samples.rend();++it){
            if(it->gpu.frame!=timing.frame)continue;
            if(it->gpu.status!=fuya::GpuStatus::Pending)break;
            if(timing.status==fuya::GpuStatus::Valid&&std::isfinite(timing.totalMs)&&timing.totalMs>0)
                it->gpu=timing;
            else it->gpu.status=fuya::GpuStatus::Disjoint;
            break;
        }
    }
    if(collect&&current.frame>0&&std::isfinite(current.frame)){
        PROCESS_MEMORY_COUNTERS_EX mem{};
        mem.cb=sizeof(mem);
        if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem))){
            current.resident=float(mem.WorkingSetSize)/1048576.f;
            current.privateMiB=float(mem.PrivateUsage)/1048576.f;
        }
        if(s.running){
            const auto profile=s.game.profile();
            current.scripts=int(profile.scriptCount);
            current.luaBytes=profile.luaBytes;
            current.solver=profile.solver;
            current.contacts=float(s.game.world().contacts.size());
            current.particles=float(s.game.world().particles.size());
        }
        if(samples.size()==historyLimit)samples.pop_front();
        samples.push_back(current);
        sampleSel=-1;
    }
    current={};
}

void App::profiler() {
    const float width=ui::GetContentRegionAvail().x;
    const float font=ui::GetFontSize();
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{7,3});
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{5,4});
    ui::PushStyleColor(ImGuiCol_Text,collect?mint:amber);
    if(ui::Button(collect?"暂停采样":"继续采样")){
        collect=!collect;
        sampleSel=collect?-1:int(samples.size())-1;
    }
    ui::PopStyleColor();
    ui::SameLine();
    if(ui::Button("清空")){
        samples.clear();sampleSel=-1;
    }
    ui::SetItemTooltip("清空所有帧采样");
    ui::SameLine();
    ui::BeginDisabled(samples.empty());
    if(ui::Button(width>=295?"导出 CSV":"导出"))saveHistory(*this);
    ui::EndDisabled();
    if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
        if(samples.empty())ui::SetTooltip("暂无可导出的采样");
        else ui::SetTooltip("导出全部 %zu 帧采样到工作区，格式为 CSV",samples.size());
    }
    const auto key=ui::GetID("##trace-mode");
    int mode=ui::GetStateStorage()->GetInt(key,s.project.space.enabled?3:0);
    if(width>340){ui::SameLine();}
    ui::SetNextItemWidth(105.f);
    if(ui::Combo("##metric",&mode,"帧耗时\0物理与脚本\0粒子与碰撞\0GPU 耗时\0进程内存\0GPU 阶段\0渲染缓存\0"))
        ui::GetStateStorage()->SetInt(key,mode);
    if(width>=455){
        ui::SameLine();
        ui::AlignTextToFramePadding();
        ui::TextDisabled("%zu / %zu 帧",samples.size(),historyLimit);
    }
    if(s.running&&s.game.world().space.enabled){
        auto flow=stage.streaming();
        auto& live=s.game.world().space;
        if(live.coordinates.enabled){
            auto centre=live.origin();
            ui::TextColored({.52f,.85f,.98f,1},"原点  ×%u   X %.2f   Z %.2f",live.shifts,centre.x,centre.z);
            if(auto* player=live.find(s.game.world().expedition.player)){
                auto point=live.absolute(player->pos);
                ui::SetItemTooltip("玩家世界坐标  %.6f  %.6f  %.6f\n物理局部  %.4f  %.4f  %.4f",
                                   point.x,point.y,point.z,player->pos.x,player->pos.y,player->pos.z);
            }
        }
        if(flow.terrainBytes)ui::Text("LOD  近 %d  中 %d  远 %d    更新 %u   复用 %u    %.2f MiB",
            flow.levels[0],flow.levels[1],flow.levels[2],flow.terrainIn,flow.terrainReused,flow.terrainBytes/1048576.f);
        if(flow.cells){
            ui::TextColored({.98f,.78f,.42f,1},"分区 [%d, %d]    %d 格    %d 实例    %s",flow.cellX,flow.cellZ,flow.cells,flow.instances,flow.streaming?"预取中":"就绪");
            ui::SetItemTooltip("生成 %u 格   回收 %u 格    分区资源载入 %u / 释放 %u",flow.built,flow.retired,flow.cellImports,flow.cellDrops);
        }
        ui::TextColored({.41f,.85f,.81f,1},"关卡 %d   /   驻留 %u    %.1f MiB    预读 %d   %s",flow.scene,flow.residentCount,
            double(flow.residentBytes)/1048576.,flow.next,flow.pending?"加载中":"就绪");
        ui::SetItemTooltip("下关预读 %.1f MiB    已解码 %.1f MiB    复用 %u    释放 %u",
            double(flow.readyBytes)/1048576.,double(flow.decodedBytes)/1048576.,flow.reused,flow.evicted);
    }
    if(samples.empty())ui::TextDisabled("%s",collect?"等待第一帧":"采样已暂停");
    else{
        const Summary stat(samples);
        int selected=sampleSel>=0&&sampleSel<int(samples.size())?sampleSel:int(samples.size())-1;
        if(gpuMode(mode)&&collect)while(selected>0&&samples[selected].gpu.status==fuya::GpuStatus::Pending)--selected;
        metricRow(stat,samples[selected],c,mode);
        const auto room=ui::GetContentRegionAvail().y;
        const bool footer=room>2*font+61&&width>=272;
        const float chart=std::max(46.f,room-(font+7)-(footer?font+8:0));
        const int num=graph(*this,chart,stat,mode);
        const auto& v=samples[num];
        legend(v,mode);
        if(footer){
            const auto stats=mode==4?
                std::format("窗口峰值   专用提交 {}    工作集 {}",memoryLabel(stat.peakPrivate),memoryLabel(stat.peakResident)):
                mode==6?
                std::format("贴图上传 {}    模型上传 {}    拒绝 {}    单位 MiB",v.gpu.cache.textureUploads,v.gpu.cache.modelUploads,v.gpu.cache.denied):
                gpuMode(mode)?
                std::format("{}   /   {} 视图   绘制 {} 次   {:.1f}k 三角形",gpuStatus(v.gpu.status),v.gpu.passes,v.gpu.draws,float(v.gpu.triangles)/1000):
                mode==1?
                std::format("Lua    实例 {}    调用 {}    堆 {:.1f} KiB",v.scripts,v.calls,float(v.luaBytes)/1024):
                std::format("接触点 {}    粒子 {}    步数 {}    UI {:.1f}k",
                int(v.contacts),int(v.particles),v.steps,float(v.triangles)/1000);
            clipped(ui::GetCursorScreenPos(),width,muted,stats);
            ui::Dummy({width,font+1});
            if(ui::IsItemHovered())frameTip(v,num);
        }
    }
    ui::PopStyleVar(2);
}
} // namespace studio
