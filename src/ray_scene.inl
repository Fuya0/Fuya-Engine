// Software tracing on D3D11. Packed depth-first nodes have an escape index,
// so PS 4.0 traverses the tree without a per-lane stack. The scene contains
// actual nearby terrain triangles and static-mesh instances from the draw list.
// A camera-local triangle budget bounds both rebuild and worst-case ray cost.
struct RayScene {
    struct Triangle {
        V3 a,b,c;
        unsigned tint;
        bool operator==(const Triangle&)const=default;
    };
    struct Candidate {
        const Instance* transform;
        const std::vector<RayVertex>* source;
        float distance;
    };
    std::vector<Triangle> last,work;
    std::vector<Candidate> shapes;
    std::vector<XMFLOAT4> packed;
    ComPtr<ID3D11ShaderResourceView> buffer;
    UINT nodeCount{};

    static float value(V3 p,int axis){return axis==0?p.x:axis==1?p.y:p.z;}
    void split(int start,int end){
        Bounds box,centres;
        for(int i=start;i<end;++i){
            auto& tri=work[i];
            box.include(tri.a);box.include(tri.b);box.include(tri.c);
            centres.include(tri.a+tri.b+tri.c);
        }
        auto node=packed.size();
        packed.resize(node+2);
        int leaf=0;
        if(end-start<=4)leaf=start*8+end-start;
        else{
            V3 span=centres.hi-centres.lo;
            int axis=span.y>span.x?1:0;
            if(span.z>value(span,axis))axis=2;
            auto measure=[&](const Triangle& t){return value(t.a+t.b+t.c,axis);};
            int mid=(start+end)/2;
            std::nth_element(work.begin()+start,work.begin()+mid,work.begin()+end,
                [&](const Triangle& a,const Triangle& b){return measure(a)<measure(b);});
            split(start,mid);split(mid,end);
        }
        packed[node]={box.lo.x-.001f,box.lo.y-.001f,box.lo.z-.001f,float(packed.size()/2)};
        packed[node+1]={box.hi.x+.001f,box.hi.y+.001f,box.hi.z+.001f,float(leaf)};
    }
    void rebuild(ID3D11Device* device){
        packed.clear();
        if(work.empty()){nodeCount=0;buffer.Reset();return;}
        split(0,int(work.size()));nodeCount=UINT(packed.size()/2);
        for(auto& tri:work){
            auto b=tri.b-tri.a,c=tri.c-tri.a;
            auto albedo=[&](int shift){
                float s=float((tri.tint>>shift)&255)/255.f;
                return s*s;
            };
            packed.push_back({tri.a.x,tri.a.y,tri.a.z,albedo(16)});
            packed.push_back({b.x,b.y,b.z,albedo(8)});
            packed.push_back({c.x,c.y,c.z,albedo(0)});
        }
        D3D11_BUFFER_DESC desc{};
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.ByteWidth=UINT(packed.size()*sizeof(XMFLOAT4));
        D3D11_SUBRESOURCE_DATA data{packed.data(),0,0};
        ComPtr<ID3D11Buffer> gpu;
        check(device->CreateBuffer(&desc,&data,&gpu),"Upload BVH and triangle stream");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.NumElements=UINT(packed.size());
        check(device->CreateShaderResourceView(gpu.Get(),&srv,buffer.ReleaseAndGetAddressOf()),"Bind ray BVH");
    }
    // Query the physical lattice in design space, with all trace vertices
    // translated back to this render origin by Terrain::point.
    void terrain(const studio::Terrain& t,V3 focus,int radius){
        if(!t.valid())return;
        auto cell=[&](float v,double offset){
            return int(std::floor((v+offset+t.span*.5)/t.step()));
        };
        int u=cell(focus.x,t.offsetX),v=cell(focus.z,t.offsetZ);
        int x0=u-radius,z0=v-radius,x1=u+radius,z1=v+radius;
        if(!t.endless){
            x0=std::max(0,x0);z0=std::max(0,z0);x1=std::min(t.n-1,x1);z1=std::min(t.n-1,z1);
        }
        if(x1<=x0||z1<=z0)return;
        std::array<V3,49> row{};
        for(int x=x0;x<=x1;++x)row[x-x0]=t.point(x,z0);
        for(int z=z0;z<z1;++z){
            auto a=row[0],c=t.point(x0,z+1);row[0]=c;
            for(int x=x0;x<x1;++x){
                auto b=row[x-x0+1],d=t.point(x+1,z+1);
                unsigned color=t.trail(x,z)>96?0xa8957b:0x697b49;
                work.push_back({a,c,b,color});work.push_back({b,c,d,color});
                a=b;c=d;row[x-x0+1]=d;
            }
        }
    }
    void update(ID3D11Device* device,ID3D11DeviceContext* dc,Camera& camera,
                const studio::Space& space,const DrawList& list){
        const auto& settings=space.lighting;
        if(camera.transport.x<.5f||!settings.trace)return;
        const int quality=settings.quality;
        const int budget=quality==0?1024:quality==1?3072:8192;
        auto snap=[](float x){return 4.f*std::floor(x*.25f+.5f);};
        auto target=space.camera.target;
        V3 focus{snap(target.x),snap(target.y),snap(target.z)};
        work.clear();shapes.clear();
        int maxRadius=quality==0?7:quality==1?12:21;
        int radius=std::min(maxRadius,int(std::ceil((settings.rayRange+9)/std::max(1.f,space.terrain.step()))));
        terrain(space.terrain,focus,radius);
        for(auto* mesh:list.batches){
            if(!mesh->traceVertices||mesh->skin||mesh==&list.ground||mesh==&list.lake||mesh==&list.primitives[aura])continue;
            auto collect=[&](const std::vector<Instance>& batch){
                for(auto& inst:batch){
                    unsigned kind=(inst.base>>24)&63;
                    if(kind==15||kind==17||kind==21)continue;
                    auto sq=[](float a){return a*a;};
                    float scale=sq(inst.y.x)+sq(inst.y.y)+sq(inst.y.z)+sq(inst.x.x)+sq(inst.x.y)+sq(inst.x.z);
                    // Skip wind-driven grass, glints and pollen.
                    if(scale<.31f)continue;
                    float d=sq(inst.x.w-focus.x)+sq(inst.y.w-focus.y)+sq(inst.z.w-focus.z);
                    if(d>sq(settings.rayRange+8)+scale)continue;
                    shapes.push_back({&inst,mesh->traceVertices.get(),d});
                }
            };
            collect(mesh->batch);collect(mesh->shadows);collect(mesh->colors);
        }
        std::sort(shapes.begin(),shapes.end(),[](auto& a,auto& b){return a.distance<b.distance;});
        for(auto& shape:shapes){
            auto& src=*shape.source;
            if(int(src.size()/3+work.size())>budget)continue;
            auto& inst=*shape.transform;
            auto transformPoint=[&](V3 p){
                auto dot=[&](XMFLOAT4 q){return p.x*q.x+p.y*q.y+p.z*q.z+q.w;};
                return V3{dot(inst.x),dot(inst.y),dot(inst.z)};
            };
            for(size_t k=0;k+2<src.size();k+=3){
                V3 a=transformPoint(src[k].p),b=transformPoint(src[k+1].p),c=transformPoint(src[k+2].p);
                auto tint=(inst.base&0x80000000u)?src[k].rgb:inst.base&0xffffffu;
                work.push_back({a,b,c,tint});
            }
        }
        if(work!=last){last=work;rebuild(device);}
        camera.rayConfig.x=float(nodeCount);
        dc->PSSetShaderResources(17,1,buffer.GetAddressOf());
    }
};
