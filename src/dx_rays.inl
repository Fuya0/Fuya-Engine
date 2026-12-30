// Native graphics/compute PSOs are initialized once per owning pass.
// Persist the driver's opaque blob with all pointer-bearing fields replaced
// by their contents. Neither an address nor struct padding enters the key.
struct PipelineCache {
    UINT hits{},misses{},writes{},rejected{};
private:
    using Tag=shaderDisk::Digest;
    static void adapter(Tag& tag,ID3D12Device* d){
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> card;
        DXGI_ADAPTER_DESC1 info{};
        auto luid=d->GetAdapterLuid();
        if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))||
           FAILED(factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(&card)))||FAILED(card->GetDesc1(&info))){
            tag.valid=false;return;
        }
        tag.fields(info.VendorId,info.DeviceId,info.SubSysId,info.Revision,info.Flags);
        LARGE_INTEGER driver{};
        if(SUCCEEDED(card->CheckInterfaceSupport(__uuidof(IDXGIDevice),&driver))&&driver.QuadPart)
            tag.fields(driver.QuadPart);
        else // WARP and some display drivers supply no version. Limit reuse to this adapter session.
            tag.fields(luid.LowPart,luid.HighPart);
    }
    static void descriptor(Tag& tag,const D3D12_COMPUTE_PIPELINE_STATE_DESC& p){
        tag.text("Fuya compute v1");
        tag.block(p.CS.pShaderBytecode,p.CS.BytecodeLength);
    }
    static void descriptor(Tag& tag,const D3D12_GRAPHICS_PIPELINE_STATE_DESC& p){
        tag.text("Fuya graphics v1");
        for(auto& s:{p.VS,p.PS,p.DS,p.HS,p.GS})tag.block(s.pShaderBytecode,s.BytecodeLength);
        auto& output=p.StreamOutput;
        tag.fields(output.NumEntries,output.RasterizedStream);
        for(UINT i=0;i<output.NumEntries;++i){
            auto& e=output.pSODeclaration[i];
            tag.fields(e.Stream,e.SemanticIndex,e.StartComponent,e.ComponentCount,e.OutputSlot,e.SemanticName!=nullptr);
            if(e.SemanticName)tag.text(e.SemanticName);
        }
        tag.block(output.pBufferStrides,output.NumStrides*sizeof(UINT));
        tag.fields(p.BlendState.AlphaToCoverageEnable,p.BlendState.IndependentBlendEnable);
        for(auto& rt:p.BlendState.RenderTarget)
            tag.fields(rt.BlendEnable,rt.LogicOpEnable,rt.SrcBlend,rt.DestBlend,rt.BlendOp,
                       rt.SrcBlendAlpha,rt.DestBlendAlpha,rt.BlendOpAlpha,rt.LogicOp,rt.RenderTargetWriteMask);
        auto& r=p.RasterizerState;
        tag.fields(r.FillMode,r.CullMode,r.FrontCounterClockwise,r.DepthBias,r.DepthBiasClamp,r.SlopeScaledDepthBias,
                   r.DepthClipEnable,r.MultisampleEnable,r.AntialiasedLineEnable,r.ForcedSampleCount,r.ConservativeRaster);
        auto& z=p.DepthStencilState;
        tag.fields(z.DepthEnable,z.DepthWriteMask,z.DepthFunc,z.StencilEnable,z.StencilReadMask,z.StencilWriteMask);
        for(auto& face:{z.FrontFace,z.BackFace})
            tag.fields(face.StencilFailOp,face.StencilDepthFailOp,face.StencilPassOp,face.StencilFunc);
        tag.fields(p.InputLayout.NumElements);
        for(UINT i=0;i<p.InputLayout.NumElements;++i){
            auto& e=p.InputLayout.pInputElementDescs[i];
            tag.text(e.SemanticName);
            tag.fields(e.SemanticIndex,e.Format,e.InputSlot,e.AlignedByteOffset,e.InputSlotClass,e.InstanceDataStepRate);
        }
        tag.fields(p.SampleMask,p.IBStripCutValue,p.PrimitiveTopologyType,p.NumRenderTargets,p.RTVFormats,
                   p.DSVFormat,p.SampleDesc.Count,p.SampleDesc.Quality);
    }
    template<class Desc,class Create>
    ComPtr<ID3D12PipelineState> load(ID3D12Device* d,Desc p,ID3DBlob* root,Create create){
        Tag tag;
        adapter(tag,d);
        if(root)tag.block(root->GetBufferPointer(),root->GetBufferSize());
        else tag.valid=false;
        tag.fields(p.NodeMask,p.Flags);
        descriptor(tag,p);
        shaderDisk::Entry disk(tag,true);
        ComPtr<ID3D12PipelineState> state;
        if(auto hit=disk.read()){
            p.CachedPSO={hit->GetBufferPointer(),hit->GetBufferSize()};
            HRESULT hr=create(p,state);
            if(SUCCEEDED(hr)){++hits;return state;}
            if(deviceLost(hr))throw GraphicsError("Load cached D3D12 pipeline",hr);
            state.Reset();++rejected;
        }else if(disk.invalid)++rejected;
        ++misses;
        p.CachedPSO={};
        check(create(p,state),"Create D3D12 pipeline");
        ComPtr<ID3DBlob> bytes;
        if(!disk.path.empty()&&SUCCEEDED(state->GetCachedBlob(&bytes))&&disk.write(bytes.Get()))++writes;
        return state;
    }
public:
    ComPtr<ID3D12PipelineState> graphics(ID3D12Device* d,const D3D12_GRAPHICS_PIPELINE_STATE_DESC& p,ID3DBlob* root){
        return load(d,p,root,[d](auto& desc,auto& state){
            return d->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&state));
        });
    }
    ComPtr<ID3D12PipelineState> compute(ID3D12Device* d,const D3D12_COMPUTE_PIPELINE_STATE_DESC& p,ID3DBlob* root){
        return load(d,p,root,[d](auto& desc,auto& state){
            return d->CreateComputePipelineState(&desc,IID_PPV_ARGS(&state));
        });
    }
};

// D3D12 first-hit pass. One slot per in-flight back buffer and per viewport.
// D3D11On12 samples the resulting texture on the very same direct queue.
// No per-frame readback, cross-adapter transfer or CPU wait between passes.
#ifdef FUYA_RAY_SHADERS
#include "dx_compute.h"
#include "dx_rays.h"
struct NativeRays {
    using Vec=DirectX::XMFLOAT4;
    struct Data {
        ComPtr<ID3D12Resource> memory;
        UINT64 size{};
        void reserve(ID3D12Device* device,UINT64 bytes,D3D12_RESOURCE_STATES state){
            if(size>=bytes)return;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type=state==D3D12_RESOURCE_STATE_GENERIC_READ?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width=(bytes+65535ull)&~65535ull;
            desc.Height=desc.SampleDesc.Count=1;desc.DepthOrArraySize=desc.MipLevels=1;
            desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if(state==D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE||state==D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            size=0;
            check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
                IID_PPV_ARGS(memory.ReleaseAndGetAddressOf())),"Allocate D3D12 ray buffer");
            size=desc.Width;
        }
        D3D12_GPU_VIRTUAL_ADDRESS address()const{return memory->GetGPUVirtualAddress();}
        void upload(const void* source,size_t bytes){
            void* ptr=nullptr;
            D3D12_RANGE readNone{0,0};
            check(memory->Map(0,&readNone,&ptr),"Map D3D12 upload");
            std::memcpy(ptr,source,bytes);
            memory->Unmap(0,nullptr);
        }
    };
    struct Slot {
        Data staging,geometry,blas,tlas,scratch,instance;
        std::vector<Vec> cache;
        ComPtr<ID3D12Resource> output;
        ComPtr<ID3D12DescriptorHeap> descriptors;
        ComPtr<ID3D11Resource> wrapped;
        ComPtr<ID3D11ShaderResourceView> view;
        UINT width{};
        bool acquired{},ready{};
        Vec grid{},config{};
        bool sameScene(std::span<const Vec> data)const{
            return cache.size()==data.size()&&std::memcmp(cache.data(),data.data(),data.size_bytes())==0;
        }
        bool sameRays(const Vec& g,const Vec& c)const{
            // The atlas stores geometry and normals only. Animated lighting,
            // materials and visibility from the eye are evaluated downstream.
            return ready&&!std::memcmp(&grid,&g,sizeof(g))&&!std::memcmp(&config,&c,sizeof(c));
        }
        void target(ID3D12Device* d,ID3D11Device* legacy,ID3D11On12Device* bridge,UINT w){
            if(width==w)return;
            width=0;ready=false;
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC image{};
            image.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            image.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
            image.Width=w;image.Height=24*12;
            image.DepthOrArraySize=image.MipLevels=1;image.SampleDesc.Count=1;
            image.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            check(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&image,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,
                IID_PPV_ARGS(output.ReleaseAndGetAddressOf())),"Create D3D12 probe cache");
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;desc.NumDescriptors=1;
            check(d->CreateDescriptorHeap(&desc,IID_PPV_ARGS(descriptors.ReleaseAndGetAddressOf())),"Create D3D12 UAV heap");
            d->CreateUnorderedAccessView(output.Get(),nullptr,nullptr,descriptors->GetCPUDescriptorHandleForHeapStart());
            D3D11_RESOURCE_FLAGS flags{};flags.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            check(bridge->CreateWrappedResource(output.Get(),&flags,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,IID_PPV_ARGS(wrapped.ReleaseAndGetAddressOf())),"Wrap D3D12 probe cache");
            check(legacy->CreateShaderResourceView(wrapped.Get(),nullptr,view.ReleaseAndGetAddressOf()),"Bind D3D12 probe cache");
            width=w;
        }
    };
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> compute;
    ComPtr<ID3D12StateObject> pipeline;
    Data identifiers;
    bool attempted{},disabled{};

    static void barrier(ID3D12GraphicsCommandList* commands,ID3D12Resource* resource,
                        D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after){
        D3D12_RESOURCE_BARRIER b{};
        b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
        commands->ResourceBarrier(1,&b);
    }
    void initRayPipeline(){
        D3D12_DXIL_LIBRARY_DESC library{};
        library.DXILLibrary={fuyaRays,sizeof(fuyaRays)};
        D3D12_HIT_GROUP_DESC group{};
        group.HitGroupExport=L"ProbeHitGroup";group.ClosestHitShaderImport=L"HitProbe";
        group.Type=D3D12_HIT_GROUP_TYPE_TRIANGLES;
        D3D12_RAYTRACING_SHADER_CONFIG shader{16,8};
        D3D12_RAYTRACING_PIPELINE_CONFIG recursion{1};
        D3D12_GLOBAL_ROOT_SIGNATURE signature{root.Get()};
        D3D12_STATE_SUBOBJECT parts[]{
            {D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY,&library},
            {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP,&group},
            {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG,&shader},
            {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG,&recursion},
            {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE,&signature}
        };
        D3D12_STATE_OBJECT_DESC desc{D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE,UINT(std::size(parts)),parts};
        check(device->CreateStateObject(&desc,IID_PPV_ARGS(&pipeline)),"Create DXR pipeline");
        ComPtr<ID3D12StateObjectProperties> names;
        check(pipeline.As(&names),"Query DXR shader names");
        const wchar_t* exports[]{L"GenerateProbe",L"SkyMiss",L"ProbeHitGroup"};
        constexpr UINT stride=D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
        std::array<unsigned char,3*stride> records{};
        for(UINT i=0;i<3;++i){
            auto* id=names->GetShaderIdentifier(exports[i]);
            check(id?S_OK:E_FAIL,"Locate DXR shader identifier");
            std::memcpy(records.data()+stride*i,id,D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
        }
        identifiers.reserve(device.Get(),records.size(),D3D12_RESOURCE_STATE_GENERIC_READ);
        identifiers.upload(records.data(),records.size());
    }
    void init(ID3D12Device* d,bool hardware,PipelineCache& cache){
        attempted=true;
        check(d->QueryInterface(IID_PPV_ARGS(&device)),"Get D3D12 ray interface");
        D3D12_DESCRIPTOR_RANGE output{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,0};
        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants={0,0,8};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[1].Descriptor={0,0};
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable={1,&output};
        params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[3].Descriptor={1,0};
        D3D12_ROOT_SIGNATURE_DESC desc{4,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> bytes,error;
        check(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,&error),"Serialize D3D12 ray root");
        check(d->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),IID_PPV_ARGS(&root)),"Create D3D12 ray root");
        if(hardware){
            try {initRayPipeline();return;}
            catch(const GraphicsError& e){
                if(deviceLost(e.code))throw;
                OutputDebugStringA(e.what());pipeline.Reset();
            }
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC config{};
        config.pRootSignature=root.Get();
        config.CS={fuyaCompute,sizeof(fuyaCompute)};
        compute=cache.compute(d,config,bytes.Get());
    }
    void accelerate(ID3D12GraphicsCommandList4* cmd,Slot& slot,UINT vertices){
        D3D12_RAYTRACING_GEOMETRY_DESC mesh{};
        mesh.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;mesh.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        mesh.Triangles.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;mesh.Triangles.VertexCount=vertices;
        mesh.Triangles.VertexBuffer={slot.geometry.address(),sizeof(Vec)};
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS lower{},upper{};
        lower.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        lower.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        lower.NumDescs=1;lower.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;lower.pGeometryDescs=&mesh;
        upper.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        upper.Flags=lower.Flags;upper.NumDescs=1;upper.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO a{},b{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&lower,&a);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&upper,&b);
        check(a.ResultDataMaxSizeInBytes&&b.ResultDataMaxSizeInBytes?S_OK:E_FAIL,"Size DXR structures");
        slot.blas.reserve(device.Get(),a.ResultDataMaxSizeInBytes,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        slot.tlas.reserve(device.Get(),b.ResultDataMaxSizeInBytes,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        slot.scratch.reserve(device.Get(),std::max({UINT64(256),a.ScratchDataSizeInBytes,b.ScratchDataSizeInBytes}),D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        D3D12_RAYTRACING_INSTANCE_DESC instance{};
        instance.Transform[0][0]=instance.Transform[1][1]=instance.Transform[2][2]=1;
        instance.InstanceMask=255;instance.AccelerationStructure=slot.blas.address();
        slot.instance.reserve(device.Get(),sizeof(instance),D3D12_RESOURCE_STATE_GENERIC_READ);
        slot.instance.upload(&instance,sizeof(instance));
        upper.InstanceDescs=slot.instance.address();
        auto build=[&](const auto& inputs,Data& destination){
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC command{};
            command.Inputs=inputs;command.DestAccelerationStructureData=destination.address();
            command.ScratchAccelerationStructureData=slot.scratch.address();
            cmd->BuildRaytracingAccelerationStructure(&command,0,nullptr);
            // The TLAS reads the BLAS and shares its scratch block.
            D3D12_RESOURCE_BARRIER uav{};uav.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
            cmd->ResourceBarrier(1,&uav);
        };
        build(lower,slot.blas);build(upper,slot.tlas);
    }
    void record(ID3D12GraphicsCommandList4* cmd,Slot& slot,const Vec& grid,const Vec& config,
                std::span<const Vec> scene,bool rebuild){
        if(slot.ready)barrier(cmd,slot.output.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if(rebuild){
            slot.cache.assign(scene.begin(),scene.end());
            // DXR consumes vertices, whereas the software tree stores edges.
            // Leave the CPU BVH untouched and retain per-face albedo in w.
            std::vector<Vec> positions;
            if(pipeline){
                auto first=size_t(config.x)*2;
                check(first<scene.size()&&(scene.size()-first)%3==0?S_OK:E_INVALIDARG,"Check DXR primitives");
                positions.assign(scene.begin()+first,scene.end());
                for(size_t i=0;i<positions.size();i+=3){
                    auto& p=positions[i];
                    for(size_t j=i+1;j<i+3;++j){
                        auto& b=positions[j];b.x+=p.x;b.y+=p.y;b.z+=p.z;
                    }
                }
                scene=positions;
            }
            slot.staging.reserve(device.Get(),scene.size_bytes(),D3D12_RESOURCE_STATE_GENERIC_READ);
            slot.staging.upload(scene.data(),scene.size_bytes());
            // Buffers decay to COMMON at the end of each ExecuteCommandLists.
            // Promote to COPY_DEST implicitly and then transition to SRV for
            // the build and shader reads in this command list.
            slot.geometry.reserve(device.Get(),scene.size_bytes(),D3D12_RESOURCE_STATE_COMMON);
            cmd->CopyBufferRegion(slot.geometry.memory.Get(),0,slot.staging.memory.Get(),0,scene.size_bytes());
            barrier(cmd,slot.geometry.memory.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if(pipeline)accelerate(cmd,slot,UINT(scene.size()));
        }
        cmd->SetDescriptorHeaps(1,slot.descriptors.GetAddressOf());
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRoot32BitConstants(0,4,&grid,0);
        cmd->SetComputeRoot32BitConstants(0,4,&config,4);
        cmd->SetComputeRootShaderResourceView(1,slot.geometry.address());
        cmd->SetComputeRootDescriptorTable(2,slot.descriptors->GetGPUDescriptorHandleForHeapStart());
        if(pipeline){
            cmd->SetComputeRootShaderResourceView(3,slot.tlas.address());
            cmd->SetPipelineState1(pipeline.Get());
            constexpr UINT stride=D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
            D3D12_DISPATCH_RAYS_DESC dispatch{};
            dispatch.RayGenerationShaderRecord={identifiers.address(),stride};
            dispatch.MissShaderTable={identifiers.address()+stride,stride,stride};
            dispatch.HitGroupTable={identifiers.address()+2*stride,stride,stride};
            dispatch.Width=slot.width;dispatch.Height=24*12;dispatch.Depth=1;
            cmd->DispatchRays(&dispatch);
        }else{
            cmd->SetPipelineState(compute.Get());
            cmd->Dispatch(slot.width/8,24*12/8,1);
        }
        barrier(cmd,slot.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
};
#endif
