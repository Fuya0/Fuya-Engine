struct FieldTexture {
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    void create(ID3D11Device* device,UINT width,UINT height,DXGI_FORMAT format){
        D3D11_TEXTURE2D_DESC d{};
        d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=format;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> buffer;
        check(device->CreateTexture2D(&d,nullptr,&buffer),"Create radiance field");
        check(device->CreateRenderTargetView(buffer.Get(),nullptr,&target),"Bind radiance field for writing");
        check(device->CreateShaderResourceView(buffer.Get(),nullptr,&view),"Bind radiance field for reading");
    }
};
// A separate cache for each editor view prevents resizing on every switch
// between the game and the scene. Legacy projects keep their single depth map.
struct SunAtlas {
    UINT tileSize{},count{};
    ComPtr<ID3D11DepthStencilView> target;
    ComPtr<ID3D11ShaderResourceView> shadow;
    FieldTexture flux,probes,volume,hits,secondary[2];
    UINT taps{};
    bool multiple{};
    void ensure(ID3D11Device* device,const Camera& camera){
        UINT required=std::max(1u,UINT(camera.splits.w));
        UINT width=UINT(std::round(1.f/camera.scene.z));
        bool bounce=camera.transport.x>0,fog=camera.fogGrid.z>0;
        UINT rays=bounce?UINT(camera.rayConfig.y):0;
        bool multi=bounce&&camera.traceMode.x>1;
        if(taps==rays&&multi==multiple&&width==tileSize&&count==required&&bounce==bool(flux.view)&&fog==bool(volume.view))return;
        SunAtlas next;next.tileSize=width;next.count=required;
        next.taps=rays;next.multiple=multi;
        D3D11_TEXTURE2D_DESC d{};
        d.Width=width*required;d.Height=width;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_TYPELESS;
        d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> buffer;
        check(device->CreateTexture2D(&d,nullptr,&buffer),"Create shadow atlas");
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format=DXGI_FORMAT_D32_FLOAT;dsv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        check(device->CreateDepthStencilView(buffer.Get(),&dsv,&next.target),"Create shadow depth view");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32_FLOAT;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
        check(device->CreateShaderResourceView(buffer.Get(),&srv,&next.shadow),"Create shadow sampler view");
        if(bounce){
            next.flux.create(device,d.Width,d.Height,DXGI_FORMAT_R8G8B8A8_UNORM);
            next.probes.create(device,24,24*12,DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        if(rays)next.hits.create(device,24*rays,24*12,DXGI_FORMAT_R32G32B32A32_FLOAT);
        if(multi)for(auto& stage:next.secondary)
            stage.create(device,24,24*12,DXGI_FORMAT_R16G16B16A16_FLOAT);
        if(fog)next.volume.create(device,UINT(camera.fogGrid.x),UINT(camera.fogGrid.y)*12,DXGI_FORMAT_R16G16B16A16_FLOAT);
        *this=std::move(next);
    }
};
