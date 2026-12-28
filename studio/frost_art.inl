// A self-contained expedition set. Construction runs once on New Project.
// Everything that leaves this module is ordinary, editable GLB / PNG data.
namespace frost {
constexpr float tau=6.283185307f;
float sat(float v){return std::clamp(v,0.f,1.f);}
float ease(float v){v=sat(v);return v*v*(3-2*v);}
float dot3(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross3(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
V3 unit(V3 a){return a*(1.f/std::sqrt(std::max(1.e-14f,dot3(a,a))));}
V3 color(unsigned c){return {float(c>>16)/255,float((c>>8)&255)/255,float(c&255)/255};}
struct Rng {
    unsigned value{9324851};
    float operator()(){value=1664525u*value+1013904223u;return float(value>>8)/16777216.f;}
};
struct Vertex {V3 point,normal;float u,v;V3 tint;};
struct Model {
    std::string file;
    V3 half{},center{};
};
struct Sculpt {
    Rng rand;
    std::vector<Vertex> vertices;
    std::vector<unsigned> faces;
    V3 lower{1.e5f,1.e5f,1.e5f},upper{-1.e5f,-1.e5f,-1.e5f};
    unsigned point(V3 p,V3 n,float u,float v,V3 c){
        lower={std::min(lower.x,p.x),std::min(lower.y,p.y),std::min(lower.z,p.z)};
        upper={std::max(upper.x,p.x),std::max(upper.y,p.y),std::max(upper.z,p.z)};
        c={sat(c.x),sat(c.y),sat(c.z)};
        vertices.push_back({{p.x,p.y,-p.z},{n.x,n.y,-n.z},u,v,{c.x*c.x,c.y*c.y,c.z*c.z}});
        return unsigned(vertices.size()-1);
    }
    void patch(V3 a,V3 b,V3 c,V3 d,V3 shade,V3 hint={}){
        auto n=unit(cross3(b-a,d-a));
        if(dot3(n,n)<.5f)return;
        if(dot3(n,hint)<0){std::swap(b,d);n=n*(-1);}
        V3 u=unit(b-a),v=unit(cross3(n,u));
        unsigned k=unsigned(vertices.size());
        for(auto p:{a,b,c,d})point(p,n,dot3(p,u)*.42f,dot3(p,v)*.42f,shade);
        // GLB is right-handed, while the source coordinates point north on +Z.
        faces.insert(faces.end(),{k,k+2,k+1,k,k+3,k+2});
    }
    // Two inset profiles and a fractured bevel around the exposed corners.
    void stone(V3 c,V3 dims,V3 tint,float inset=.046f,float turn=0,float taper=0){
        V3 X{std::cos(turn),std::sin(turn),0},Y{-X.y,X.x,0};
        auto h=dims*.5f;
        auto k=std::min({inset,h.x*.46f,h.y*.46f,h.z*.46f});
        if(std::min({dims.x,dims.y,dims.z})<.365f){
            V3 u=X*h.x,v=Y*h.y,w{0,0,h.z};
            patch(c-u-v-w,c+u-v-w,c+u+v-w,c-u+v-w,tint,w*(-1));
            patch(c-u-v+w,c+u-v+w,c+u+v+w,c-u+v+w,tint,w);
            for(float side:{-1.f,1.f}){
                auto left=c+u*side,top=c+v*side;
                patch(left-v-w,left+v-w,left+v+w,left-v+w,tint,u*side);
                patch(top-u-w,top+u-w,top+u+w,top-u+w,tint,v*side);
            }
            return;
        }
        V3 rim[4][8];
        for(int j=0;j<8;++j){
            float cut=k*(.55f+.76f*rand());
            for(int i=0;i<4;++i){
                float bevel=(i==0||i==3)?k:0.f;
                float x=h.x-bevel-(j%4<2?cut:0.f);
                float y=h.y-bevel-(j%4>=2?cut:0.f);
                float z=h.z-(i==1||i==2?k:0);
                if(j==0||j>=5)x=-x;
                if(j<=2||j==7)y=-y;
                rim[i][j]=c+X*(x*(1.f+taper*y/h.y))+Y*y+V3{0,0,i<2?-z:z};
            }
        }
        for(int j=0;j<8;++j){
            int q=(j+1)%8;
            for(int i=0;i<3;++i){
                auto a=rim[i][j],b=rim[i][q],d=rim[i+1][j];
                patch(a,b,rim[i+1][q],d,tint*(.94f+.1f*rand()),(a+b+d)*(1.f/3)-c);
            }
        }
        for(int i:{0,3}){
            auto& r=rim[i];
            for(int j=1;j<=5;j+=2)patch(r[0],r[j],r[j+1],r[j+2],tint,{0,0,i?1.f:-1.f});
        }
    }
    void shaft(V3 a,V3 b,float r,float s,int count,V3 tint,float channels=0){
        V3 dir=unit(b-a),X=unit(cross3(dir,std::abs(dir.y)>.96f?V3{1,0,0}:V3{0,1,0})),Y=cross3(dir,X);
        auto circle=[&](int i){
            float theta=tau*i/count;
            return (X*std::cos(theta)+Y*std::sin(theta))*(1.f-(i%2)*channels);
        };
        for(int i=0;i<count;++i){
            V3 u=circle(i),v=circle(i+1);
            patch(a+u*r,a+v*r,b+v*s,b+u*s,tint,u+v);
        }
    }
    Model store(Project& p,std::string name,std::string image={}){
        static_assert(sizeof(Vertex)==44);
        unsigned n=unsigned(vertices.size()),m=unsigned(faces.size()),a=n*44,b=m*4;
        auto vec=[](V3 v){return "["+std::to_string(v.x)+","+std::to_string(v.y)+","+std::to_string(v.z)+"]";};
        std::ostringstream json;
        json<<"{\"asset\":{\"version\":\"2.0\",\"generator\":\"Fuya Atelier\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
            <<"\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"COLOR_0\":3},\"indices\":4"<<(image.empty()?"":",\"material\":0")<<"}]}],"
            <<"\"buffers\":[{\"byteLength\":"<<a+b+image.size()<<"}],\"bufferViews\":[{\"buffer\":0,\"byteStride\":44,\"byteLength\":"<<a
            <<",\"target\":34962},{\"buffer\":0,\"byteOffset\":"<<a<<",\"byteLength\":"<<b<<",\"target\":34963}";
        if(!image.empty())json<<",{\"buffer\":0,\"byteOffset\":"<<a+b<<",\"byteLength\":"<<image.size()<<"}";
        json<<"],\"accessors\":[";
        for(int off:{0,12,24,32}){
            json<<"{\"bufferView\":0,\"componentType\":5126,\"byteOffset\":"<<off<<",\"count\":"<<n<<",\"type\":\"VEC"<<(off==24?2:3)<<"\"";
            if(!off)json<<",\"min\":"<<vec({lower.x,lower.y,-upper.z})<<",\"max\":"<<vec({upper.x,upper.y,-lower.z});
            json<<"},";
        }
        json<<"{\"bufferView\":1,\"componentType\":5125,\"count\":"<<m<<",\"type\":\"SCALAR\"}]";
        if(!image.empty()){
            json<<",\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"metallicFactor\":0,\"roughnessFactor\":0.93},"
                <<"\"alphaMode\":\"MASK\",\"alphaCutoff\":0.43,\"doubleSided\":true}],\"textures\":[{\"source\":0}],"
                <<"\"images\":[{\"mimeType\":\"image/png\",\"bufferView\":2}]";
            while(image.size()%4)image+='\0';
        }
        json<<"}";
        std::string info=json.str(),out="glTF";
        while(info.size()%4)info+=' ';
        auto write=[&](unsigned i){out.append(reinterpret_cast<const char*>(&i),4);};
        unsigned payload=a+b+unsigned(image.size());
        write(2);write(28+unsigned(info.size())+payload);write(unsigned(info.size()));out+="JSON";out+=info;
        write(payload);write(0x004e4942);out.append(reinterpret_cast<const char*>(vertices.data()),a);
        out.append(reinterpret_cast<const char*>(faces.data()),b);
        out+=image;
        p.assets.push_back({name,Kind::Mesh,std::move(out)});
        return {name,(upper-lower)*.5f,(upper+lower)*.5f};
    }
};
// Tileable value noise with independent octaves. Albedo, pore relief,
// ambient occlusion and roughness all sample the same stone cross section.
float mineral(float x,float y,int frequency,unsigned seed){
    x*=frequency;y*=frequency;
    int i=int(std::floor(x)),j=int(std::floor(y));
    auto sample=[&](int u,int v){
        unsigned h=wild::mix(unsigned((u+frequency*4)%frequency),unsigned((v+frequency*4)%frequency),seed);
        return float(h>>8)/16777216.f;
    };
    float u=ease(x-i),v=ease(y-j);
    return std::lerp(std::lerp(sample(i,j),sample(i+1,j),u),std::lerp(sample(i,j+1),sample(i+1,j+1),u),v);
}
void quarry(Project& p){
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        throw std::runtime_error("Cannot build stone materials");
    constexpr int n=512;
    std::array<std::vector<BYTE>,5> maps;
    std::vector<float> height(n*n);
    for(auto& map:maps)map.reserve(n*n*3);
    auto write=[&](int slot,V3 rgb){
        for(float c:{rgb.z,rgb.y,rgb.x})maps[slot].push_back(static_cast<BYTE>(sat(c)*255.f+.5f));
    };
    for(int y=0;y<n;++y)for(int x=0;x<n;++x){
        float u=float(x)/n,v=float(y)/n;
        float bank=mineral(u,v,4,2),warp=mineral(u,v,9,7)-.5f;
        float weather=mineral(u,v,16,5),stain=mineral(u,v,32,4),chips=mineral(u,v,64,6);
        float grit=mineral(u,v,128,5),grain=mineral(u,v,256,6),dust=mineral(u,v,n,12);
        float detail=(chips-.5f)*.40f+(grit-.5f)*.35f+(grain-.5f)*.37f+(dust-.5f)*.33f;
        float pits=ease((.23f-grit+detail*.23f)*6);
        float line=v*3+u+bank*.55f+warp*.29f+stain*.08f+detail*.054f;
        float quartz=ease((.092f-std::abs(line-std::round(line)))*17);
        float cracks=ease((.021f-std::abs(bank-.48f+warp*.16f+detail*.046f))*90);
        float lichen=ease((.34f-weather*.61f-stain*.19f-detail*.33f)*11);
        float patina=ease((.23f-bank*.69f+.22f*warp+detail*.25f)*9);
        float h=.51f+.17f*weather+.09f*stain+.09f*detail-.048f*pits-.12f*cracks+.03f*quartz+.04f*lichen;
        height[y*n+x]=h;
        auto stone=color(0xbbb6a8)*(.63f+.29f*bank+.24f*stain+.15f*warp+.17f*quartz+.57f*detail-.27f*pits-.3f*cracks);
        stone=stone*(1-.51f*patina)+color(0x7d4518)*(.51f*patina);
        write(0,stone*(1-.71f*lichen)+color(0x9c9c64)*(.71f*lichen));
        write(2,{.99f-.18f*pits-.41f*cracks-.1f*lichen,.57f+.17f*stain+.14f*lichen+.1f*detail,.042f+.13f*quartz});
        // Weathered flagstone mortar, offset between courses; mixed with
        // gravel at the edges of the old road.
        float vv=v*8+.033f*warp+.028f*detail;
        float uu=u*5+.5f*std::floor(vv)+.029f*warp+.033f*detail;
        float dx=uu-std::round(uu),dy=vv-std::round(vv);
        float bevel=std::min(std::abs(dx),std::abs(dy)*.68f);
        float mortar=1-ease((bevel-.018f)*25);
        float edge=(1-ease(bevel*10))*std::clamp(dx*13+dy*5,-1.f,1.f);
        float moss=ease((.49f-bank+.35f*warp+.21f*detail)*7);
        float rough=.8f+.26f*weather+.71f*detail+.25f*warp-.29f*cracks-.33f*pits;
        float old=ease((.74f-moss*.49f-stain*.42f+detail*.17f)*7);
        auto trail=color(0x928575)*(rough+.22f*edge-.69f*mortar);
        write(3,trail*old+color(0x63583d)*(rough*(1-old)));
        write(4,(color(0x7c8741)*(1-moss)+color(0x3c5032)*moss)*(rough+.2f*grit));
    }
    auto h=[&](int x,int y){return height[((y+n)%n)*n+(x+n)%n];};
    for(int y=0;y<n;++y)for(int x=0;x<n;++x)
        write(1,unit({(h(x-1,y)-h(x+1,y))*4.2f,(h(x,y-1)-h(x,y+1))*4.2f,1})*.5f+V3{.5f,.5f,.5f});
    const char* names[]{"frost-granite.png","frost-normal.png","frost-orm.png","frost-road.png","frost-lichen.png"};
    for(int k=0;k<5;++k)p.assets.push_back({names[k],Kind::Image,pngTile(*factory.Get(),maps[k],n)});
}
enum Material { Granite, Bronze, Needles, Velvet };
Object3D& place(Space& s,const Model& model,std::string name,V3 pivot,float scale,float yaw,Material mat,unsigned tint=0xffffff){
    Object3D item;
    item.id=s.nextId();item.role=R::Decor;item.shape=M::Model;item.mesh=model.file;item.name=std::move(name);
    float a=tau*yaw/360.f;
    auto c=model.center;
    item.pos=pivot+V3{std::cos(a)*c.x+std::sin(a)*c.z,c.y,-std::sin(a)*c.x+std::cos(a)*c.z}*scale;
    item.rotation.y=yaw;item.size=model.half*(scale*2.f);
    item.color=tint;item.authoredMaterial=false;
    item.roughness=.85f;
    if(mat==Granite){
        item.albedoMap="frost-granite.png";item.normalMap="frost-normal.png";
        item.aoMap=item.metalRoughMap="frost-orm.png";
        item.roughness=1;item.metallic=1;
    }else if(mat==Bronze){
        item.normalMap="frost-normal.png";item.uvScale=.28f;
        item.roughness=.26f;item.metallic=.78f;
    }else if(mat==Velvet){
        item.normalMap="frost-normal.png";item.roughness=.61f;
    }
    return s.objects.emplace_back(std::move(item));
}
void archStones(Sculpt& m,V3 center,float radius,float depth,float w,int count,V3 hue){
    const float da=.5f*tau/count;
    for(int i=0;i<count;++i){
        float a=(i+.5f)*da;
        V3 dir{std::cos(a),std::sin(a),0};
        float key=i==count/2?1.f:0.f;
        auto p=center+dir*(radius+.014f*m.rand());
        float d=w*(1+key*.4f);
        m.stone(p,{2*radius*std::tan(da*.5f)-.014f,d,depth+.17f*key+.052f*m.rand()},
            hue*(.85f+.17f*m.rand()),.038f,a-.25f*tau,.5f*d/radius);
    }
}
Model gate(Project& p){
    Sculpt s;
    const V3 chalk=color(0xfff8ed),basalt=color(0x87939c),slate=color(0x606970);
    for(float sign:{-1.f,1.f}){
        float x=sign*5.79f;
        auto block=[&](float at,float w,float h,float depth,V3 pigment){
            s.stone({x,at,0},{w,h,depth},pigment);
        };
        block(-.56f,4.5f,2.1f,4.8f,slate);block(.56f,4.47f,.23f,4.72f,basalt);
        block(.81f,4.16f,.31f,4.38f,chalk);
        for(int i=0;i<7;++i){
            float y=1.32f+.714f*i;
            block(y,3.24f,.71f,3.38f,basalt*(.79f+.23f*s.rand()));
            for(float dx:{-1.f,1.f})
                s.stone({x+dx*1.52f,y,0},{.34f,.706f,3.65f},chalk*(.81f+.19f*s.rand()));
        }
        for(int i=0;i<3;++i){
            float u=x+(i-1)*.94f;
            V3 foot{u,1,-1.91f};
            s.shaft(foot,foot+V3{0,4.82f,0},.449f,.376f,32,chalk,.13f);
            for(float y:{.06f,.25f,2.6f,4.5f,4.67f}){
                float r=y>4?.433f:.485f;
                s.shaft(foot+V3{0,y,0},foot+V3{0,y+.141f,0},r,r*.98f,16,y==2.6f?basalt:chalk);
            }
        }
        block(5.9f,3.75f,.27f,4.65f,slate);
        block(6.14f,4.02f,.22f,4.89f,chalk);block(6.33f,3.87f,.17f,4.7f,basalt);
        for(int i=0;i<4;++i)block(6.73f+i*.636f,3.29f-i*.11f,.634f,3.74f,basalt);
        block(9.21f,3.52f,.52f,4.01f,chalk);
        for(int j=0;j<4;++j){
            float d=2.94f-.53f*j;
            block(9.73f+.45f*j,d,.46f,d,slate);
        }
        s.shaft({x,11.14f,0},{x,14.76f,0},.69f,.053f,8,chalk,.09f);
        // Broken wing receding into the side of the ridge.
        for(int j=0;j<4;++j){
            float r=8.86f+2.34f*j;
            for(int k=0;k<8-j*2;++k)
                s.stone({sign*r,-1.04f+k*1.03f,j*.42f},{2.36f,1.04f,3.2f},basalt*(.63f+.43f*s.rand()),
                        .1f,.043f*(s.rand()-.5f));
        }
    }
    V3 spring{0,6.4f,0};
    archStones(s,spring,4.82f,3.31f,1.49f,25,chalk);
    archStones(s,spring,5.8f,3.54f,.54f,33,basalt);
    archStones(s,spring,6.32f,3.82f,.52f,39,chalk);
    archStones(s,spring,4.18f,3.72f,.294f,31,slate);
    for(int i=0;i<33;++i){
        float a=(i+.5f)*tau/66;
        V3 dir{std::cos(a),std::sin(a),0};
        auto hue=i%4==0?chalk:basalt;
        float h=i%8==0?.88f:i%2==0?.46f:.22f;
        s.stone(spring+dir*(6.54f+.5f*h),{.38f,h,3.7f},hue,.04f,a);
        s.stone(spring+dir*4.91f+V3{0,0,-1.73f},{.36f,.36f,.152f},hue,.017f,a+.125f*tau);
    }
    return s.store(p,"frost-sanctum.glb");
}
Model astrolabe(Project& p){
    Sculpt s;
    auto gold=color(0xffc46b),dark=color(0x84501e),jade=color(0x458b82);
    auto spoke=[&](int i,int count){float a=i*tau/count;return V3{std::cos(a),std::sin(a),0};};
    auto circle=[&](float radius,float width,float depth,float z,V3 hue,int n){
        for(int i=0;i<n;++i){
            auto u=spoke(i,n),v=spoke(i+1,n);V3 a{0,0,z},b{0,0,z+depth};
            float r=radius+width;
            s.patch(a+u*radius,a+v*radius,a+v*r,a+u*r,hue,{0,0,-1});
            s.patch(b+u*radius,b+v*radius,b+v*r,b+u*r,hue,{0,0,1});
            s.patch(a+u*radius,a+v*radius,b+v*radius,b+u*radius,dark,u*(-1));
            s.patch(a+u*r,a+v*r,b+v*r,b+u*r,hue,u);
        }
    };
    circle(1.22f,.13f,.21f,0,gold,64);
    circle(1.04f,.055f,.11f,-.035f,gold,64);
    circle(.36f,.135f,.23f,-.064f,gold,32);
    for(int i=0;i<24;++i){
        auto u=spoke(i,24);
        auto inner=V3{0,0,-.04f};
        if(i%3==0)s.shaft(inner+u*.46f,inner+u*1.24f,.09f,.036f,8,gold);
        s.shaft(inner+u*1.31f,inner+u*(i%6==0?1.97f:i%3==0?1.74f:1.51f),.092f,.008f,5,gold);
        s.shaft(u*1.278f+V3{0,0,-.08f},u*1.278f,.051f,.051f,5,jade);
    }
    for(float sign:{-1.f,1.f}){
        s.shaft({sign*.24f,1.29f,.065f},{sign*.24f,4.5f,.065f},.033f,.033f,7,dark);
        for(float x:{4.85f,5.79f,6.73f})for(float y:{-5.53f,-3.17f,-1.02f})
            s.shaft({sign*x,y,.154f},{sign*x,y+.075f,.154f},.493f,.493f,16,gold);
    }
    return s.store(p,"frost-orrery.glb");
}
Model standard(Project& p){
    Sculpt s;
    auto cloth=color(0x09555c),border=color(0xefbb54);
    for(float sign:{-1.f,1.f}){
        auto flag=[&](float x,float y){
            float fold=.138f*std::sin(4*x+1.8f*y)+.084f*std::sin(9*x+2.7f*y);
            return V3{sign*(5.79f+x+.225f*std::sin(5*y)*y),9.46f-4.65f*y+.69f*y*y*y*std::abs(x),
                      -2.61f+fold*(1+y)};
        };
        for(int j=0;j<20;++j)for(int i=0;i<17;++i){
            float x=(i-8.5f)*.11f,y=j*.05f;
            bool frame=i==0||i==16||j==1||j==18;
            auto glyph=std::abs(8-i)+std::abs(9-j);
            bool ink=frame||glyph==5||glyph<=1||(i==8&&j>4&&j<17);
            s.patch(flag(x,y),flag(x+.11f,y),flag(x+.11f,y+.05f),flag(x,y+.05f),ink?border:cloth,{0,0,-1});
        }
    }
    return s.store(p,"frost-standard.glb");
}
// A tile of hand-shaped needle whorls for the curved boughs. It is embedded
// as a regular masked glTF material, shared by every instance of the fir.
std::string needles(){
    constexpr int n=256;
    std::vector<unsigned> pixels(n*n,0x0084937c);
    auto line=[&](float x,float y,float u,float v,float radius,unsigned tint){
        int steps=1+int(std::max(std::abs(x-u),std::abs(y-v))*1.4f);
        for(int k=0;k<=steps;++k){
            float t=float(k)/steps,r=radius*(1-.48f*t);
            int ix=int(std::lerp(x,u,t)),iy=int(std::lerp(y,v,t));
            for(int j=-int(r);j<=int(r);++j)for(int i=-int(r);i<=int(r);++i)
                if(ix+i>=0&&ix+i<n&&iy+j>=0&&iy+j<n&&i*i+j*j<=r*r)
                    pixels[(iy+j)*n+ix+i]=0xff000000|tint;
        }
    };
    Rng rand;
    for(float sign:{-1.f,1.f})for(int i=0;i<36;++i){
        float u=(i+rand())/36;
        float y=250-217*u,x=128+std::sin(u*12)*3;
        float reach=(.65f+.35f*rand())*(1-u*.83f);
        float dx=sign*(4+114*reach),dy=-10-48*reach;
        line(x,y,x+dx,y+dy,3,0x81916b);
        for(int k=0;k<31;++k){
            float t=rand(),a=x+dx*t,b=y+dy*t;
            float len=(.75f+.64f*rand())*(1-t*.43f);
            float tx=a+sign*len*(2+21*rand()),ty=b-len*(13+rand()*15);
            unsigned tint=rand()>.66f?0xe1e8e1:rand()>.47f?0x909f83:0xb0bc9d;
            line(a,b,tx,ty,2.51f,tint);
            for(int j=0;j<8;++j){
                float w=rand(),m=std::lerp(a,tx,w),q=std::lerp(b,ty,w);
                line(m,q,m+14*rand()-6,q-7*rand()-3,1.1f,tint);
            }
        }
    }
    line(128,255,128,5,4,0xa29271);
    for(int j=0;j<12;++j)for(int i=0;i<12;++i)pixels[j*n+i]=0xffffffffu;
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    auto check=[](HRESULT hr){if(FAILED(hr))throw std::runtime_error("Fir material encoding failed");};
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;check(factory->CreateStream(&stream));
    std::string out(4*n*n+16384,0);
    check(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(out.data()),DWORD(out.size())));
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame,nullptr));check(frame->Initialize(nullptr));
    check(frame->SetSize(n,n));
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format));
    if(format!=GUID_WICPixelFormat32bppBGRA)throw std::runtime_error("Unsupported fir format");
    check(frame->WritePixels(n,n*4,n*n*4,reinterpret_cast<BYTE*>(pixels.data())));
    check(frame->Commit());check(encoder->Commit());
    ULARGE_INTEGER pos{};check(stream->Seek({},STREAM_SEEK_CUR,&pos));
    frame.Reset();encoder.Reset();stream.Reset();
    out.resize(size_t(pos.QuadPart));
    return out;
}
Model pine(Project& p){
    Sculpt s;
    s.shaft({0,-1,0},{.05f,8,0},.21f,.032f,9,color(0x503426));
    for(auto& v:s.vertices)v.u=v.v=.02f;
    for(int i=0;i<52;++i){
        float angle=2.3999632f*i;
        V3 along{std::cos(angle),0,std::sin(angle)},side{-along.z,0,along.x};
        float t=i/52.f,len=(.44f+1.98f*(1-t))*(.64f+.41f*s.rand());
        V3 root{.05f*t,1.63f+6.41f*t,0};
        V3 tint=color(0x53716a)*(.75f+.62f*s.rand()+.52f*t);
        float width=.41f+len*.18f,tilt=.26f*(s.rand()-.5f);
        for(float sign:{-1.f,1.f}){
            V3 across=side*sign+V3{0,-.51f+sign*tilt,0};
            unsigned k=unsigned(s.vertices.size());
            for(int j=0;j<3;++j){
                float u=.5f*j;
                auto a=root+along*(len*u)+V3{0,1.21f*u*u-(1.79f-.72f*t)*u,0};
                auto n=unit(along+V3{0,.3f+.39f*u,0}+side*(.29f*sign));
                s.point(a,n,.5f,.99f-u*.98f,tint);
                s.point(a+across*(width*(1-u*.38f))+along*(u*.22f),n,sign>0?.997f:.003f,.99f-u*.925f,tint*1.18f);
            }
            for(int j=0;j<2;++j){
                if(sign>0)s.faces.insert(s.faces.end(),{k,k+2,k+1,k+2,k+3,k+1});
                else s.faces.insert(s.faces.end(),{k,k+1,k+2,k+2,k+1,k+3});
                k+=2;
            }
        }
    }
    return s.store(p,"frost-hemlock.glb",needles());
}
// Thin low-poly counterpart for automatically populated distant terrain.
void treeline(Project& p){
    Rng r;
    std::ostringstream obj;
    obj.imbue(std::locale::classic());
    for(int i=0;i<21;++i){
        float angle=2.4f*i,t=i/21.f,len=(.47f-.32f*t)*(.81f+.24f*r());
        V3 d{std::cos(angle),0,std::sin(angle)},s{-d.z,0,d.x};
        V3 center{0,t,0};
        auto tip=center+d*len;
        for(auto v:{center+V3{0,.29f,0},tip+V3{0,-.19f,0},center+d*(len*.37f)+s*(len*.57f),
                    center+d*(len*.37f)-s*(len*.57f)})
            obj<<"v "<<v.x<<" "<<v.y<<" "<<v.z<<"\n";
        int k=i*4+1;
        obj<<"f "<<k<<" "<<k+1<<" "<<k+2<<"\nf "<<k<<" "<<k+3<<" "<<k+1<<"\n";
    }
    p.assets.push_back({"frost-forest.obj",Kind::Mesh,obj.str()});
    p.space.frontier.canopy="frost-forest.obj";
}
Model outcrop(Project& p){
    Sculpt s;
    for(int j=0;j<4;++j){
        V3 c{j?3.17f*(s.rand()-.5f):0,j?-.19f:0,j?2.64f*(s.rand()-.5f):0};
        auto hue=color(j==0?0xadb7c4:0xb9bec3)*(.71f+.33f*s.rand());
        float r=j?.29f+.39f*s.rand():1.f;
        // Angular weathered strata with a small lateral fault displacement.
        V3 rings[6][10];
        for(int i=0;i<10;++i){
            float a=i*tau/10;
            V3 radial{1.72f*std::cos(a),0,1.32f*std::sin(a)};
            float width=(.82f+.33f*s.rand())*r;
            for(int k=0;k<6;++k){
                float h=k*.468f-1.13f;
                float w=width*(k==0?.73f:k==5?.36f:k==4?.78f:1.f)*(.89f+.17f*s.rand());
                rings[k][i]=c+radial*w+V3{h*.19f,h+.17f*s.rand()-.14f*radial.x,.11f*h}*r;
            }
        }
        for(int i=0;i<10;++i){
            int b=(i+1)%10;
            for(int k=0;k<5;++k){
                auto tone=hue*(.63f+.23f*s.rand()+k*.082f);
                s.patch(rings[k][i],rings[k][b],rings[k+1][b],rings[k+1][i],tone,rings[k][i]-c);
            }
        }
        for(int i=1;i<8;i+=2)s.patch(rings[5][0],rings[5][i],rings[5][i+1],rings[5][i+2],hue,{0,1,0});
    }
    return s.store(p,"frost-crags.glb");
}
Model heath(Project& p){
    Sculpt s;
    for(int i=0;i<9;++i){
        V3 origin{(s.rand()-.5f)*2,-.08f,(s.rand()-.5f)*1.25f};
        for(int k=0;k<14;++k){
            float a=k*2.4f+i;
            V3 d{std::cos(a),0,std::sin(a)},w=V3{-d.z,0,d.x}*.044f;
            float len=.22f+.49f*s.rand();
            auto mid=origin+(d*.54f+V3{0,.62f,0})*len;
            auto tip=origin+(d+V3{0,s.rand()*.61f+.21f,0})*len;
            auto tone=color(k%4?0x627338:0xb8a258)*(.76f+.49f*s.rand());
            s.patch(origin,mid-w,tip,mid+w,tone,{0,1,0});
        }
        float h=.53f+.37f*s.rand();
        auto top=origin+V3{.07f,h,0};
        s.shaft(origin,top,.018f,.008f,3,color(0x627247));
        for(int j=0;j<7;++j){
            float a=j*2.4f;
            auto mid=top+V3{0,-j*.032f,0};
            V3 d{std::cos(a),0,std::sin(a)},w=V3{-d.z,0,d.x}*.038f;
            auto tip=mid+d*.084f+V3{0,.073f,0};
            s.patch(mid,tip-w,tip+V3{0,.036f,0},tip+w,color(i%3?0xdea644:0xeacbb8),{0,1,0});
        }
    }
    return s.store(p,"frost-heath.glb");
}
#include "frost_hearth.inl"
void stage(Project& p){
    quarry(p);treeline(p);
    auto arch=gate(p),brass=astrolabe(p),flag=standard(p);
    auto fir=pine(p),stone=outcrop(p),tuft=heath(p);
    auto& s=p.space;auto& t=s.terrain;
    t.grass="frost-lichen.png";t.rock="frost-road.png";
    s.post.bloom=.13f;s.post.exposure=-.24f;s.post.saturation=.83f;
    s.weather.cloudCover=.47f;s.weather.mist=.68f;
    s.light=1.74f;s.sun={-.77f,.6f,-.42f};
    s.frontier.density=7;
    s.theme=0;
    s.weather.turbidity=2.95f;
    // Replace the earlier timber gate and procedural training props. Keep
    // the linked lanterns, scripts, collectibles and existing IDs untouched.
    std::erase_if(s.objects,[](const Object3D& o){
        return o.role==R::Decor&&o.pos.z< -600&&!o.prefab.instance&&!o.name.starts_with("潮阶");
    });
    auto build=[&](Space& scene,float y,float z,float scale){
        place(scene,arch,"霜岭 · 拱券与扶壁",{0,y,z},scale,0,Granite);
        place(scene,brass,"霜岭 · 鎏金星盘",{0,y+8.75f*scale,z-2.16f*scale},scale,0,Bronze);
        place(scene,flag,"霜岭 · 织金旌旗",{0,y,z},scale,0,Velvet);
    };
    // Simple authored collision solids are inset from the detailed shell.
    // Keep the arched doorway open; a single bounds box would seal the pass.
    auto support=[&](const char* name,V3 at,V3 size,unsigned tint){
        Object3D piece;
        piece.id=s.nextId();piece.name=name;piece.role=R::Wall;piece.shape=M::Box;
        piece.pos=at;piece.size=size;piece.color=tint;
        s.objects.push_back(std::move(piece));
    };
    for(float z:{-868.f,-670.f}){
        float scale=z< -800?1.f:1.31f,y=t.height(0,z);
        build(s,y,z,scale);
        for(float side:{-1.f,1.f}){
            float x=5.79f*scale*side;
            support("霜岭 · 柱础",{x,y-.38f*scale,z},V3{4.34f,2.28f,4.54f}*scale,0x535254);
            support("霜岭 · 承重柱",{x,y+4.65f*scale,z},V3{3.16f,8.2f,3.27f}*scale,0x515353);
            for(int i=0;i<4;++i){
                float hh=6.95f-2.01f*i;
                support("霜岭 · 矮墙",{(8.86f+i*2.34f)*scale*side,y+(hh*.5f-1.38f)*scale,z+.42f*i*scale},
                    V3{2.24f,hh,2.88f}*scale,0x575354);
            }
        }
    }
    Rng rnd;
    auto plant=[&](const Model& mesh,const char* name,float x,float z,float scale,Material mat,unsigned tint=0xffffff){
        auto& item=place(s,mesh,name,{x,t.height(x,z),z},scale,360*rnd(),mat,tint);
        item.streamed=true;
        if(mesh.file==fir.file) support("雪杉 · 树芯",{x,t.height(x,z)+1.22f*scale,z},
                                       V3{.23f,2.97f,.23f}*scale,0x392f27);
        else if(mesh.file==stone.file&&scale>=1.48f)
            support("片麻岩 · 岩芯",item.pos,item.size*.52f,0x615b5a);
    };
    for(float sign:{-1.f,1.f}){
        for(int i=0;i<8;++i){
            float z=-897+4.79f*i+rnd()*1.89f,x=sign*(7.1f+6.41f*rnd());
            if(std::abs(z+868)<5)continue;
            if(i<3)x=sign*(8.3f+2.89f*i);
            plant(fir,"雪杉",x,z,.84f+.82f*rnd(),Needles,i%3?0xffffff:0xcddecf);
        }
        for(int i=0;i<20;++i){
            float z=-898.f+2.81f*i+.54f*rnd(),x=sign*(3.94f+rnd()*4.28f);
            float r=.24f+.69f*rnd();
            plant(stone,"片麻岩",x+sign*r*1.31f,z,r,Granite);
            if(i>0&&i%2==0)plant(tuft,"高山草甸",sign*(3.56f+1.26f*rnd()),z+1.44f,.7f+.55f*rnd(),Needles);
        }
        for(int i=0;i<7;++i){
            float z=-903+8.34f*i,x=sign*(20.f+11.f*rnd());
            plant(stone,"层岩",x,z,2.11f+4.44f*rnd(),Granite,0xd4dce2);
        }
        for(int i=0;i<10;++i){
            float z=-820+26.52f*i,x=sign*(5.4f+rnd()*3.f);
            plant(fir,"雪杉",x,z,.9f+.81f*rnd(),Needles);
            plant(stone,"片麻岩",x+sign*1.16f,z-3.8f,1.51f+rnd(),Granite);
        }
    }
    for(auto& card:p.scenes)if(card.sceneId==1){
        auto& lobby=card.space;
        std::erase_if(lobby.objects,[](auto& o){return o.mesh!="ranger.glb"&&o.role!=R::Light&&o.role!=R::Beacon;});
        lobby.terrain.grass=t.grass;lobby.terrain.rock=t.rock;
        build(lobby,-2.55f,8.f,.69f);
        lobby.light=1.35f;lobby.post.saturation=.86f;
        for(float side:{-1.f,1.f}){
            place(lobby,fir,"雪杉",{side*4.2f,-1,4.5f},.93f,22,Needles);
            place(lobby,stone,"片麻岩",{side*3.84f,-.17f,1.96f},.7f,0,Granite);
            place(lobby,tuft,"高山草甸",{side*2.8f,-.02f,.3f},1,0,Needles);
        }
    }
}
} // namespace frost
void frostArt(Project& p){frost::stage(p);frost::hearth(p);}
