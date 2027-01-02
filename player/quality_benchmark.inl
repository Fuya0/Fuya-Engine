// Offline QA on the shipped scene, with identical camera, animation time and
// material bindings. Warm each mode separately to skip startup and query lag.
canvas.profileGpu(true);
for(int i=0;i<124;++i){
    Pad input;input.action=i==18;input.interact=i==42;
    game.tick(1.f/60,input);
}
auto& frozen=game.world();
if(!frozen.space.coordinates.enabled)throw std::runtime_error("Benchmark needs Frost");
fs::create_directories(".codex/qa");
const char* labels[]{"fast","single","multi","traced","high"};
for(int mode=0;mode<5;++mode){
    auto light=lightingPreset15(mode==0?0:mode==4?2:1);
    if(mode<3)light.trace=false;
    if(mode<2)light.bounces=1;
    if(!game.setLighting(light))throw std::runtime_error("Invalid profile");
    std::vector<float> times;
    unsigned rays{},count{},bounces{},drawn{};
    for(int k=0;k<84;++k){
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        if(!canvas.begin({.013f,.019f,.04f}))throw std::runtime_error("Frame unavailable");
        if(!mode&&!k){
            Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
            Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC desc{};
            auto device=static_cast<ID3D11Device*>(canvas.device());
            if(device&&SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))&&
               SUCCEEDED(dxgi->GetAdapter(&adapter))&&SUCCEEDED(adapter->GetDesc(&desc))){
                char name[512]{};
                WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof(name),nullptr,nullptr);
                std::fprintf(stderr,"%s %s, %ld x %ld, %s\n",canvas.d3d12()?"D3D12":"D3D11",
                             name,client.right,client.bottom,
                             canvas.software()?"WARP":"hardware");
            }
        }
        canvas.transform(window.view.scale,window.view.dx,window.view.dy);
        canvas.clip(0,0,w,h);
        stage.draw(canvas,project,&frozen,2.0f);
        canvas.unclip();
        if(k==83)canvas.savePng((fs::path(".codex/qa")/(std::string(labels[mode])+"15.png")).wstring());
        canvas.end(false);
        for(auto& v:canvas.resolvedTimings())if(k>=24&&v.status==GpuStatus::Valid&&v.terrainPages){
            times.push_back(v.totalMs);rays=std::max(rays,v.traceRays);
            count=std::max(count,v.traceTriangles);bounces=std::max(bounces,v.giBounces);drawn=std::max(drawn,v.triangles);
        }
    }
    if(times.empty())throw std::runtime_error("No D3D timestamps");
    std::sort(times.begin(),times.end());
    std::fprintf(stderr,"%s %zu frames, GPU P50 %.3f P95 %.3f ms, %u bounces, %u rays, %u BVH triangles, %u raster triangles.\n",
        labels[mode],times.size(),times[times.size()/2],times[(times.size()-1)*95/100],bounces,rays,count,drawn);
    if((mode>=3)!=bool(rays))throw std::runtime_error("Incorrect ray path");
}
return 0;
