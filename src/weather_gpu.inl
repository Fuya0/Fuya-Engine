// A periodic 3D density field shared by both viewports. The two channels
// hold large-scale cloud structure and the smaller erosion detail.
struct CloudField {
    ComPtr<ID3D11ShaderResourceView> texture;
    void bind(ID3D11Device* d,ID3D11DeviceContext* dc){
        if(!texture){
            constexpr int n=64;
            std::vector<unsigned char> data(n*n*n*2);
            std::array<float,32*32*32> lattice;
            unsigned seed=74790185;
            for(auto& f:lattice){
                seed=1664525u*seed+1013904223u;
                f=float(seed>>8)/16777216.f;
            }
            auto value=[&](int x,int y,int z,int size){
                int mask=size-1;
                auto cell=[&](int i,int j,int k){return lattice[(i&mask)+32*(j&mask)+1024*(k&mask)];};
                auto weight=[=](int i){float f=float((i*size)%n)/n;return f*f*(3-2*f);};
                float u=weight(x),v=weight(y),w=weight(z);
                int i=x*size/n,j=y*size/n,k=z*size/n;
                auto mix=[](float a,float b,float t){return a+(b-a)*t;};
                auto slice=[&](int a){
                    return mix(mix(cell(i,j,a),cell(i+1,j,a),u),mix(cell(i,j+1,a),cell(i+1,j+1,a),u),v);
                };
                return mix(slice(k),slice(k+1),w);
            };
            for(int z=0;z<n;++z)for(int y=0;y<n;++y)for(int x=0;x<n;++x){
                float a=value(x,y,z,4),b=value(x,y,z,8),c=value(x,y,z,16),f=value(x,y,z,32);
                auto index=2*(x+y*n+z*n*n);
                data[index]=BYTE(255*(.58f*a+.27f*b+.15f*c));
                data[index+1]=BYTE(255*(.61f*c+.39f*f));
            }
            D3D11_TEXTURE3D_DESC desc{};
            desc.Width=desc.Height=desc.Depth=n;desc.MipLevels=1;
            desc.Format=DXGI_FORMAT_R8G8_UNORM;desc.Usage=D3D11_USAGE_IMMUTABLE;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA initial{data.data(),2*n,2*n*n};
            ComPtr<ID3D11Texture3D> field;
            check(d->CreateTexture3D(&desc,&initial,&field),"Create cloud volume");
            check(d->CreateShaderResourceView(field.Get(),nullptr,&texture),"Bind cloud volume");
        }
        dc->PSSetShaderResources(10,1,texture.GetAddressOf());
    }
};
struct LakeView {
    ComPtr<ID3D11Texture2D> opaque;
    ComPtr<ID3D11ShaderResourceView> colorView,depthView;
    ComPtr<ID3D11DepthStencilView> readOnly;
    // Trails belong to the rendered view. A time rewind invalidates them.
    struct Track {V3 pos;float stamp{};};
    std::map<int,Track> tracks;
    std::array<XMFLOAT4,10> wakes{};
    UINT head{};
    float previous{-1};
    double originX{},originZ{};
    void update(const studio::Space& s,Camera& c,float t){
        if(t<previous||t-previous>1||!s.frontier.lake||!s.weather.enabled){
            tracks.clear();wakes={};head=0;
        }
        if(originX!=s.terrain.offsetX||originZ!=s.terrain.offsetZ){
            V3 shift{float(originX-s.terrain.offsetX),0,float(originZ-s.terrain.offsetZ)};
            for(auto& [id,track]:tracks)track.pos=track.pos+shift;
            for(auto& wake:wakes)if(wake.w){wake.x+=shift.x;wake.y+=shift.z;}
            originX=s.terrain.offsetX;originZ=s.terrain.offsetZ;
        }
        previous=t;
        if(!s.frontier.lake||!s.weather.enabled)return;
        std::erase_if(tracks,[&](const auto& i){return t-i.second.stamp>2.f;});
        for(const auto& body:s.objects){
            if(!body.visible||(body.role!=Role3D::Player&&body.role!=Role3D::Enemy))continue;
            auto p=body.pos;
            float floor=s.terrain.height(p.x,p.z);
            if(floor>=-.008f||p.y-body.size.y*.5f>.18f)continue;
            auto [it,first]=tracks.try_emplace(body.id,Track{p,t});
            if(first)continue;
            auto& mark=it->second;
            float dt=t-mark.stamp;
            float d=std::hypot(p.x-mark.pos.x,p.z-mark.pos.z);
            if(dt<.112f||d<.193f)continue;
            if(d<4.f)wakes[head++%wakes.size()]={p.x,p.z,t,std::clamp(d/dt*.164f,.32f,1.f)};
            mark={p,t};
        }
        for(auto q:wakes){
            float age=t-q.z;
            if(q.w<=0||age<0||age>1.27f)continue;
            q.z=age;
            c.wakes[UINT(c.waterInfo.x++)]=q;
        }
    }
    // Capture the opaque colour once. The read-only depth view lets water
    // test depth normally and read the exact same depth for screen-space rays.
    void begin(ID3D11Device* d,ID3D11DeviceContext* dc,UINT samples,
               ID3D11Texture2D* scene,ID3D11RenderTargetView* rtv,ID3D11DepthStencilView* depth){
        if(!opaque){
            D3D11_TEXTURE2D_DESC desc{};
            scene->GetDesc(&desc);desc.SampleDesc={1,0};
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(d->CreateTexture2D(&desc,nullptr,&opaque),"Create lake colour grab");
            check(d->CreateShaderResourceView(opaque.Get(),nullptr,&colorView),"Bind lake colour grab");
            ComPtr<ID3D11Resource> z;
            depth->GetResource(&z);
            D3D11_DEPTH_STENCIL_VIEW_DESC read{};
            depth->GetDesc(&read);read.Flags=D3D11_DSV_READ_ONLY_DEPTH;
            check(d->CreateDepthStencilView(z.Get(),&read,&readOnly),"Make read-only lake depth");
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=DXGI_FORMAT_R32_FLOAT;
            srv.ViewDimension=samples>1?D3D11_SRV_DIMENSION_TEXTURE2DMS:D3D11_SRV_DIMENSION_TEXTURE2D;
            if(samples==1)srv.Texture2D.MipLevels=1;
            check(d->CreateShaderResourceView(z.Get(),&srv,&depthView),"Bind lake depth");
        }
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(samples>1)dc->ResolveSubresource(opaque.Get(),0,scene,0,DXGI_FORMAT_B8G8R8A8_UNORM);
        else dc->CopyResource(opaque.Get(),scene);
        dc->OMSetRenderTargets(1,&rtv,readOnly.Get());
        dc->PSSetShaderResources(11,1,colorView.GetAddressOf());
        dc->PSSetShaderResources(samples>1?13:12,1,depthView.GetAddressOf());
    }
    void end(ID3D11DeviceContext* dc,ID3D11RenderTargetView* rtv,ID3D11DepthStencilView* depth){
        ID3D11ShaderResourceView* clear[3]{};
        dc->PSSetShaderResources(11,3,clear);
        dc->OMSetRenderTargets(1,&rtv,depth);
    }
};
