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
    return value<0?std::string{}:std::format("{:.5f}",value);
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
        csv<<"frame,interval_ms,logic_cpu_ms,views_cpu_ms,ui_cpu_ms,working_set_mib,steps,contacts,particles,ui_triangles,physics_cpu_ms,lua_cpu_ms,lua_calls,lua_instances,lua_heap_bytes,gpu_frame_id,gpu_status,frame_gpu_ms,viewport_gpu_ms,geometry_gpu_ms,ui_gpu_ms,spatial_draws,spatial_triangles,spatial_passes,instances,cached_instances,instance_bytes,post_passes,terrain_pages,page_uploads,page_releases,terrain_bytes,page_draws,shadow_cascades,shadow_draws,gi_probes,fog_steps,gi_bounces,probe_rays,ray_triangles,bvh_nodes,taa_views,taa_age,clusters_drawn,clusters_culled,cluster_pages,cluster_uploads,cluster_fallbacks,cluster_upload_bytes,color_pages,color_uploads,color_misses,color_bytes\r\n";
        int frame{};
        for(const auto& v:app.samples)csv<<std::format("{},{:.5f},{:.5f},{:.5f},{:.5f},{:.2f},{},{},{},{},{:.5f},{:.5f},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\r\n",
            ++frame,v.frame,v.logic,v.views,v.render,v.resident,v.steps,int(v.contacts),int(v.particles),v.triangles,
            v.physics,v.script,v.calls,v.scripts,v.luaBytes,v.gpu.frame,gpuStatus(v.gpu.status),
            gpuCell(v.gpu.totalMs),gpuCell(v.gpu.viewMs),gpuCell(v.gpu.spatialMs),gpuCell(v.gpu.uiMs),
            v.gpu.draws,v.gpu.triangles,v.gpu.passes,v.gpu.instances,v.gpu.cachedInstances,v.gpu.instanceBytes,v.gpu.postPasses,
            v.gpu.terrainPages,v.gpu.pageUploads,v.gpu.pageReleases,v.gpu.terrainBytes,v.gpu.pageDraws,
            v.gpu.shadowCascades,v.gpu.shadowDraws,v.gpu.probeCount,v.gpu.fogSteps,
            v.gpu.giBounces,v.gpu.traceRays,v.gpu.traceTriangles,v.gpu.traceNodes,
            v.gpu.temporalViews,v.gpu.historyFrames,v.gpu.clusterVisible,v.gpu.clusterCulled,v.gpu.clusterResident,
            v.gpu.clusterUploads,v.gpu.clusterFallbacks,v.gpu.clusterBytes,v.gpu.virtualPages,
            v.gpu.virtualUploads,v.gpu.virtualMisses,v.gpu.virtualBytes);
        csv.close();
        app.s.say(L"已导出帧采样  "+path.wstring());
    }catch(const std::exception&){
        app.s.say(L"采样导出失败，请检查工作区写入权限",true);
    }
}

struct Summary {
    float average{},peak{},p95{},gpuAvg{},gpuP95{};
    int measured{};
    explicit Summary(const std::deque<Sample>& data) {
        std::array<float,historyLimit> times{};
        std::array<float,historyLimit> gpu{};
        int i{};
        for(auto& v:data){
            if(v.gpu.status==fuya::GpuStatus::Valid) {
                gpu[measured++]=v.gpu.totalMs;
                gpuAvg+=v.gpu.totalMs;
            }
            times[i++]=v.frame;
            average+=v.frame;
            peak=std::max(peak,v.frame);
        }
        if(i){
            average/=i;
            auto k=times.begin()+(i*95-1)/100;
            std::nth_element(times.begin(),k,times.begin()+i);
            p95=*k;
        }
        if(measured){
            gpuAvg/=measured;
            auto k=gpu.begin()+(measured*95-1)/100;
            std::nth_element(gpu.begin(),k,gpu.begin()+measured);
            gpuP95=*k;
        }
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

void metricRow(const Summary& stat,const Sample& v,Canvas& canvas,bool gpu) {
    auto p=ui::GetCursorScreenPos();
    float w=std::max(1.f,ui::GetContentRegionAvail().x);
    float h=ui::GetFontSize()+5;
    ui::Dummy({w,h});
    const int n=w>=338?4:w>=245?3:2;
    const float step=std::floor(w/n);
    const std::string cells[]{
        std::format("{:.0f} FPS",1000/std::max(.001f,stat.average)),
        !gpu?std::format("{:.2f} ms",v.frame):v.gpu.totalMs>=0?std::format("{:.2f} ms",v.gpu.totalMs):gpuStatus(v.gpu.status),
        gpu&&!stat.measured?"P95 --":std::format("P95 {:.1f}",gpu?stat.gpuP95:stat.p95),
        std::format("{:.0f} MiB",v.resident)};
    for(int i=0;i<n;++i){
        clipped({p.x+step*i+2,p.y+2},step-4,i==0?mint:i==1?blue:textColor,cells[i]);
    }
    if(ui::IsItemHovered()&&gpu){
        if(ui::BeginTooltip()){
            ui::Text("%s    %s",canvas.d3d12()?"DX12":"DX11",adapterName(canvas).c_str());
            ui::Text("光线求交   %s",!v.gpu.traceRays?"未启用":canvas.dxrActive()?"DXR":canvas.computeRays()?"DX12 Compute":"Shader BVH");
            ui::Text("GPU   %s    有效样本 %d",gpuStatus(v.gpu.status),stat.measured);
            if(stat.measured)ui::Text("平均 %.3f ms    P95 %.3f ms",stat.gpuAvg,stat.gpuP95);
            ui::TextDisabled("帧率按平均帧间距计算，GPU 为时间戳区间");
            ui::EndTooltip();
        }
    }else if(ui::IsItemHovered()){
        ui::SetTooltip("帧率由采样区间平均帧间距计算\n当前帧 %.3f ms   ·   平均 %.3f ms\nP95 帧时 %.3f ms   ·   最大 %.3f ms\n编辑器工作集 %.2f MiB",
            v.frame,stat.average,stat.p95,stat.peak,v.resident);
    }
}

struct Series {
    const char* name;
    float Sample::* field;
    ImU32 color;
    float fuya::GpuTiming::* counter{};
    float operator()(const Sample& v) const{return counter ? v.gpu.*counter : v.*field;}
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
std::span<const Series> traces(int mode) {
    if(mode==3)return timings;
    if(mode==1)return simulation;
    if(mode==2)return actors;
    return series;
}
void frameTip(const Sample& v,int index) {
    if(!ui::BeginTooltip())return;
    ui::Text("第 %d 帧    ·    %.2f MiB",index+1,v.resident);
    ui::Separator();
    for(const auto& s:series)
        ui::TextColored(ui::ColorConvertU32ToFloat4(s.color),"%s   %.3f ms",s.name,v.*(s.field));
    ui::Separator();
    ui::Text("刚体 %.3f ms    Lua %.3f ms",v.physics,v.script);
    ui::Text("Lua 实例 %d    调用 %d    堆 %.2f KiB",v.scripts,v.calls,float(v.luaBytes)/1024);
    ui::Text("物理步 %d    接触点 %d    粒子 %d",v.steps,int(v.contacts),int(v.particles));
    ui::Text("界面三角形 %d",v.triangles);
    ui::TextDisabled("上面为 CPU 耗时，逻辑包含刚体与 Lua");
    ui::Separator();
    ui::Text("GPU    %s    #%llu",gpuStatus(v.gpu.status),static_cast<unsigned long long>(v.gpu.frame));
    for(const auto& s:timings)if(s(v)>=0)
        ui::TextColored(ui::ColorConvertU32ToFloat4(s.color),"%s   %.3f ms",s.name,s(v));
    ui::Text("3D 视图 %u   绘制 %u   三角形 %u",v.gpu.passes,v.gpu.draws,v.gpu.triangles);
    ui::Text("实例 %u   复用 %u   上传 %.1f KB   后处理 %u",v.gpu.instances,v.gpu.cachedInstances,
        v.gpu.instanceBytes/1024.f,v.gpu.postPasses);
    if(v.gpu.terrainPages)ui::Text("地形 %u 页   %u Draw   +%u / -%u   %.2f MiB",v.gpu.terrainPages,
        v.gpu.pageDraws,v.gpu.pageUploads,v.gpu.pageReleases,v.gpu.terrainBytes/1048576.f);
    if(v.gpu.shadowCascades||v.gpu.probeCount||v.gpu.fogSteps)
        ui::Text("阴影 %u 级   %u 次绘制    间接光 %u 探针    体积雾 %u 步",
                 v.gpu.shadowCascades,v.gpu.shadowDraws,v.gpu.probeCount,v.gpu.fogSteps);
    if(v.gpu.temporalViews)ui::Text("TAA    %u 视图    历史 %u 帧",v.gpu.temporalViews,v.gpu.historyFrames);
    if(v.gpu.clusterResident||v.gpu.clusterVisible)
        ui::Text("簇  可见 %u  裁剪 %u  驻留 %u  降级 %u",v.gpu.clusterVisible,v.gpu.clusterCulled,v.gpu.clusterResident,v.gpu.clusterFallbacks);
    if(v.gpu.virtualPages||v.gpu.virtualUploads)
        ui::Text("色页    %u 驻留   %u 上传   %u 缺页   %.1f MiB",v.gpu.virtualPages,v.gpu.virtualUploads,v.gpu.virtualMisses,v.gpu.virtualBytes/1048576.);
    if(v.gpu.giBounces||v.gpu.traceNodes)ui::Text("反弹 %u 次   %u 条射线    BVH  %u 节点 / %u 面",
        v.gpu.giBounces,v.gpu.traceRays,v.gpu.traceNodes,v.gpu.traceTriangles);
    ui::TextDisabled("视口包含 3D，耗时为 GPU 时间戳区间，含队列空闲");
    ui::TextDisabled("3D 空值表示未提交网格或采样不可用");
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
    float ceiling=std::max(20.f,std::ceil(stat.p95/4.f)*5.f);
    if(mode==3)ceiling=std::max(.5f,stat.gpuP95*1.28f);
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
    if(mode==3&&app.collect)while(index>0&&data[index].gpu.status==fuya::GpuStatus::Pending)--index;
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
        else if(mode==3&&step>=75)label+=s(v)<0?" --":std::format(" {:.2f}",s(v));
        else if(step>=107)label+=std::format(" {:.2f}",s(v));
        clipped({x+14,p.y},step-15,muted,label);
    }
    ui::SetItemTooltip("%s",mode==3?"GPU 时间戳区间（毫秒）   视口包含 3D\n缓存复用时不重复提交 3D。无有效样本的区间留空。":mode==2?"当前帧对象数":mode==1?"逻辑 CPU 耗时包含刚体与 Lua":"毫秒    ·    视口和界面记录 CPU 提交耗时");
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
    for(int i=0;i<3;++i){
        if(i)ui::SameLine();
        auto name=std::format("{} {}",labels[i],levels[i]);
        ui::PushStyleColor(ImGuiCol_Text,showLog[i]?severity[i]:muted);
        if(!showLog[i])ui::PushStyleColor(ImGuiCol_Button,bg);
        const bool toggle=ui::Button(name.c_str());
        ui::PopStyleColor(showLog[i]?1:2);
        if(toggle)showLog[i]=!showLog[i];
    }
    if(width>=285)ui::SameLine();
    if(ui::Button("选项"))ui::OpenPopup("##logs");
    if(ui::BeginPopup("##logs")){
        if(ui::MenuItem("跟随最新消息",nullptr,&pinLog))logLast=-1;
        ui::MenuItem("合并同类消息",nullptr,&mergeLog);
        ui::MenuItem("详情自动换行",nullptr,&wrapLog);
        ui::EndPopup();
    }
    const bool wideBar=width>=570;
    if(wideBar)ui::SameLine();
    ui::SetNextItemWidth(std::max(45.f,ui::GetContentRegionAvail().x-118));
    ui::InputTextWithHint("##q","过滤消息或时间",&logQuery,ImGuiInputTextFlags_EscapeClearsAll);
    auto rows=filtered(*this);
    ui::SameLine();
    if(ui::Button("复制")){
        std::string clipboard;
        for(auto row:rows)clipboard+=lineFor(messages[row.index],row.count)+"\n";
        ui::SetClipboardText(clipboard.c_str());
    }
    ui::SetItemTooltip("复制当前筛选的全部记录");
    ui::SameLine();
    if(ui::Button("清空")){
        messages.clear();rows.clear();logChoice=-1;
    }
    ui::PopStyleVar(2);
    const bool details=logChoice>=0&&std::any_of(rows.begin(),rows.end(),[&](auto& r){return r.index==logChoice;});
    const float available=ui::GetContentRegionAvail().y;
    const float reserve=details&&available>88?std::clamp(available*.45f,44.f,118.f):0;
    if(ui::BeginChild("##records",{0,-reserve})){
        if(rows.empty())ui::TextDisabled("%s",messages.empty()?"等待运行或编辑消息":"没有匹配的消息");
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
    c.profileGpu(collect);
    current.gpu=c.gpuTiming();
    for(auto& timing:c.resolvedTimings()){
        for(auto it=samples.rbegin();it!=samples.rend();++it)
            if(it->gpu.frame==timing.frame){it->gpu=timing;break;}
    }
    if(collect&&current.frame>0){
        PROCESS_MEMORY_COUNTERS mem{};
        mem.cb=sizeof(mem);
        if(K32GetProcessMemoryInfo(GetCurrentProcess(),&mem,sizeof(mem)))
            current.resident=float(mem.WorkingSetSize)/1048576.f;
        if(s.running){
            const auto profile=s.game.profile();
            current.scripts=int(profile.scriptCount);
            current.luaBytes=profile.luaBytes;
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
    ui::SameLine();
    ui::BeginDisabled(samples.empty());
    if(ui::Button(width>=295?"导出 CSV":"导出"))saveHistory(*this);
    ui::SetItemTooltip("将当前帧数据保存到工作区目录");
    ui::EndDisabled();
    const auto key=ui::GetID("##trace-mode");
    int mode=ui::GetStateStorage()->GetInt(key,s.project.space.enabled?3:0);
    if(width>340){ui::SameLine();}
    ui::SetNextItemWidth(105.f);
    if(ui::Combo("##metric",&mode,"帧耗时\0物理 Lua\0粒子碰撞\0GPU 时间\0"))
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
        if(mode==3&&collect)while(selected>0&&samples[selected].gpu.status==fuya::GpuStatus::Pending)--selected;
        metricRow(stat,samples[selected],c,mode==3);
        const auto room=ui::GetContentRegionAvail().y;
        const bool footer=room>2*font+61&&width>=272;
        const float chart=std::max(46.f,room-(font+7)-(footer?font+8:0));
        const int num=graph(*this,chart,stat,mode);
        const auto& v=samples[num];
        legend(v,mode);
        if(footer){
            const auto stats=mode==3?
                std::format("{}   /   {} 视图   {} Draw   {:.1f}k 三角形",gpuStatus(v.gpu.status),v.gpu.passes,v.gpu.draws,float(v.gpu.triangles)/1000):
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
