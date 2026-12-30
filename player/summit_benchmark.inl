// The same authored camera and animation time for every profile. A fresh
// process can be forced onto the older adapter path with FUYA_BACKEND=11.
Lookbook lens;
if(!lens.pick(project,game.world().sceneId)||lens.scene->space.marks.size()<5||
   !lens.view.virtualGeometry||!lens.view.virtualTextures||!lens.view.temporal)
    throw std::runtime_error("Open an exported Summit project with five bookmarks");
if(options.album){
    auto key=[&](int vk,int expected){
        SendMessageW(window.handle,WM_KEYDOWN,vk,0);
        SendMessageW(window.handle,WM_KEYUP,vk,0);
        lens.input(window,project);
        if(lens.index!=expected)throw std::runtime_error("Gallery key not handled");
    };
    if(auto ime=ImmGetContext(window.handle)){
        ImmReleaseContext(window.handle,ime);
        throw std::runtime_error("Player IME still active");
    }
    key('2',1);key('E',2);key(VK_NUMPAD5,4);key(VK_LEFT,3);key('1',0);
    std::fprintf(stderr,"Keyboard OK: direct, next, numeric pad, arrow, return; IME detached.\n");
}
lens.hidden=true;
canvas.profileGpu(true);
fs::create_directories(".codex/qa");
const char* names[]{"fast","resident","stream","spatial","temporal","quality","orbit_msaa","orbit_taa"};
const char* shots[]{"gate","skin","alloy","granite","fern"};
const bool views=options.album;
for(int mode=0;mode<(views?5:8);++mode){
    lens.show(views?mode:0);
    lens.view.lighting=lightingPreset15(views?2:mode==0?0:mode==5?2:1);
    if(!views&&mode<=2)lens.view.lighting.trace=false;
    if(!views&&mode==0)lens.view.lighting.bounces=1;
    lens.view.temporal=views||(mode>=4&&mode!=6);
    const float startYaw=lens.view.camera.yaw;
    using Clock=std::chrono::steady_clock;
    Clock::time_point start;
    double seconds{};
    lens.view.virtualGeometry=lens.view.virtualTextures=views||mode!=1;
    std::vector<float> gpu;
    unsigned triangles{},rays{},clusters{},hidden{},pages{},texUploads{},geoUploads{},history{},hits{},active{};
    bool hw=false,compute=false;
    int frames=views?27:80;
    for(int k=0;k<frames;++k){
        if(!views&&mode>=6)lens.view.camera.yaw=startYaw+float(k-39)*.52f;
        if(k==20)start=Clock::now();
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        if(!canvas.begin({.015f,.022f,.034f}))throw std::runtime_error("Frame unavailable");
        if(!mode&&!k){
            Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
            Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC desc{};
            auto device=static_cast<ID3D11Device*>(canvas.device());
            if(device&&SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))&&
               SUCCEEDED(dxgi->GetAdapter(&adapter))&&SUCCEEDED(adapter->GetDesc(&desc))){
                char name[512]{};
                WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof(name),nullptr,nullptr);
                std::fprintf(stderr,"%s %s, %ld x %ld, DXR=%u, %s\n",canvas.d3d12()?"D3D12":"D3D11",
                    name,client.right,client.bottom,unsigned(canvas.dxrSupported()),canvas.software()?"WARP":"hardware");
            }
        }
        canvas.transform(window.view.scale,window.view.dx,window.view.dy);
        canvas.clip(0,0,w,h);
        lens.draw(canvas,project);
        canvas.unclip();
        if(k==frames-1)
            canvas.savePng((fs::path(".codex/qa")/(std::string(views?shots[mode]:names[mode])+"20.png")).wstring());
        hw|=canvas.dxrActive();compute|=canvas.computeRays();hits+=canvas.rayReuse();++active;
        canvas.end(false);
        if(k==frames-2)seconds=std::chrono::duration<double>(Clock::now()-start).count();
        for(auto& sample:canvas.resolvedTimings())if(sample.status==GpuStatus::Valid&&sample.passes){
            if(k>=8){
                geoUploads+=sample.clusterUploads;texUploads+=sample.virtualUploads;
            }
            if(k<frames-(views?14:60))continue;
            gpu.push_back(sample.totalMs);
            history=std::max(history,sample.historyFrames);triangles=std::max(triangles,sample.triangles);
            rays=std::max(rays,sample.traceRays);clusters=std::max(clusters,sample.clusterVisible);
            hidden=std::max(hidden,sample.clusterCulled);pages=std::max(pages,sample.virtualPages);
        }
    }
    if(gpu.empty())throw std::runtime_error("No hardware clock");
    std::sort(gpu.begin(),gpu.end());
    std::fprintf(stderr,"%s %zu frames, GPU P50 %.3f P95 %.3f ms, triangles=%u, clusters=%u culled=%u pages=%u uploads=%u/%u TAA=%u rays=%u backend=%s reuse=%u/%u\n",
        views?shots[mode]:names[mode],gpu.size(),gpu[gpu.size()/2],gpu[(gpu.size()-1)*95/100],triangles,clusters,
        hidden,pages,geoUploads,texUploads,history,rays,hw?"DXR":compute?"Compute":rays?"Shader":"None",hits,active);
    if(!views&&seconds>0)std::fprintf(stderr,"  %s %.2f fps (59 submissions incl. Present, no PNG)\n",names[mode],59.0/seconds);
    std::fflush(stderr);
    if(!views&&(lens.view.temporal!=(history>3)||(mode>=3)!=bool(rays)))throw std::runtime_error("Profile switch mismatch");
    if(!views&&mode==1&&(clusters||pages))throw std::runtime_error("Resident profile has active paging");
    if(((views&&mode==3)||(!views&&mode==4))&&(!pages||!clusters))
        throw std::runtime_error("Missing streamed texture or geometry");
}
return 0;
