// Keep this beacon's trigger and transform intact. The flame clip uses
// independent keyed vertical expansion and drift with a fixed fuel bed.
Model fireside(Project& p){
    Sculpt m;
    auto up=V3{0,1,0};
    auto radial=[](float a){return V3{std::cos(a),0,std::sin(a)};};
    for(int i=0;i<14;++i){
        float a=tau*i/14;
        V3 c=radial(a)*(.75f+.035f*m.rand());
        V3 rings[3][6];
        V3 hue=color(i%3==0?0x8c8077:0x777374)*(.74f+.47f*m.rand());
        for(int j=0;j<6;++j){
            auto u=radial(a+tau*j/6)*(.199f+.063f*m.rand());
            rings[0][j]=c+u-up*.14f;
            rings[1][j]=c+u+up*(.095f+.054f*m.rand());
            rings[2][j]=c+u*.68f+up*(.21f+.119f*m.rand());
        }
        for(int j=0;j<6;++j)for(int k=0;k<2;++k){
            int l=(j+1)%6;
            m.patch(rings[k][j],rings[k][l],rings[k+1][l],rings[k+1][j],hue,rings[k][j]-c);
        }
        auto& top=rings[2];
        m.patch(top[0],top[1],top[2],top[3],hue,up);
        m.patch(top[0],top[3],top[4],top[5],hue,up);
    }
    // Interlocking charred logs, with raised ridges in the grain and
    // lighter heartwood at each split end.
    for(int i=0;i<8;++i){
        float a=tau*i/8+.24f;
        V3 x=radial(a),side=radial(a+tau*.25f);
        auto root=x*(.583f+.11f*m.rand())+up*.115f;
        auto tip=x*.062f+up*(.585f+.24f*m.rand())+side*(.13f*m.rand());
        auto axis=unit(tip-root),normal=unit(cross3(axis,side));
        auto ring=[&](int k){return side*std::cos(tau*k/10)+normal*std::sin(tau*k/10);};
        for(int j=0;j<10;++j){
            auto u=ring(j),v=ring(j+1);
            auto bark=color(j%3==0?0x291d16:0x6c3920)*(.69f+.54f*m.rand());
            m.patch(root+u*.112f,root+v*.112f,tip+v*.079f,tip+u*.079f,bark,u+v);
            auto hard=root-axis*.016f;
            m.patch(root+u*.112f,root+v*.112f,hard+v*.073f,hard+u*.073f,color(0x46251a),axis*(-1));
            if(j%2==0){
                m.patch(hard+u*.073f,hard+v*.073f,hard+ring(j+2)*.073f,hard,color(0xc57c46),axis*(-1));
                m.patch(tip+u*.079f,tip+v*.079f,tip+ring(j+2)*.079f,tip+axis*.018f,color(0x281a10),axis);
            }
        }
    }
    for(int i=0;i<29;++i){
        auto c=radial(i*2.4f)*(.51f*std::sqrt(m.rand()))+up*.095f;
        m.stone(c,{.129f,.132f,.168f},color(i%4?0x37322b:0xb5411a),.018f,m.rand());
    }
    return m.store(p,"frost-hearth.glb");
}
void flameAsset(Project& p){
    Sculpt m;
    for(int i=0;i<19;++i){
        float angle=i*2.39996f;
        auto radial=V3{std::cos(angle),0,std::sin(angle)};
        float shell=std::sqrt(i/19.f),h=(1.42f-.74f*shell)*(.77f+.39f*m.rand());
        V3 row[7][5],shade[7];
        for(int j=0;j<7;++j){
            float t=j/6.f;
            V3 center=radial*(.48f*shell*(1-.56f*t))+V3{.098f*t*std::sin(angle+8*t),t*h,.11f*t*std::cos(angle+7*t)};
            float r=.002f+(.185f-.039f*shell)*(.39f+.7f*std::sin(t*3.1f+.68f))*(1-t);
            shade[j]=color(j<2?0xff6f09:j>=5?0xfb3505:shell<.76f?0xffde7c:0xff880d);
            for(int k=0;k<5;++k){
                float a=angle+k*tau/5+.23f*j;
                row[j][k]=center+V3{std::cos(a),0,std::sin(a)}*r;
            }
        }
        for(int j=0;j<6;++j)for(int k=0;k<5;++k){
            int l=(k+1)%5;
            m.patch(row[j][k],row[j][l],row[j+1][l],row[j+1][k],shade[j]);
            for(size_t v=m.vertices.size()-2;v<m.vertices.size();++v){
                auto c=shade[j+1];m.vertices[v].tint={c.x*c.x,c.y*c.y,c.z*c.z};
            }
        }
    }
    for(int i=0;i<16;++i){
        float u=std::cos(i*2.4f),v=std::sin(i*2.4f);
        auto c=V3{.31f*u,.92f+.65f*m.rand(),.265f*v};
        m.shaft(c,c+V3{.012f,.024f+m.rand()*.061f,0},.014f,.003f,3,color(0xff9f26));
    }
    // Independent animation accessors in the exported GLB; no hard-coded
    // motion in the renderer or dependency on an editor-time clock.
    constexpr unsigned keys=25;
    float time[keys];V3 scale[keys],drift[keys];
    for(unsigned i=0;i<keys;++i){
        float u=float(i)/(keys-1);
        time[i]=u*1.64f;
        float a=tau*u;
        float flicker=.11f*std::sin(5*a)+.075f*std::sin(11*a);
        scale[i]={1-.41f*flicker,1+flicker,1-.31f*flicker};
        drift[i]={.051f*std::sin(4*a),0,.033f*std::sin(7*a)};
    }
    constexpr unsigned t=sizeof(time),d=sizeof(scale);
    unsigned n=unsigned(m.vertices.size()),count=unsigned(m.faces.size()),v=n*sizeof(Vertex),f=count*4;
    unsigned size=v+f+t+d+d;
    std::ostringstream json;
    json<<"{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
        <<"\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"COLOR_0\":3},\"indices\":4}]}],"
        <<"\"buffers\":[{\"byteLength\":"<<size<<"}],\"bufferViews\":[{\"buffer\":0,\"byteStride\":44,\"byteLength\":"<<v<<"}";
    unsigned at=v;
    for(unsigned bytes:{f,t,d,d}){
        json<<",{\"buffer\":0,\"byteOffset\":"<<at<<",\"byteLength\":"<<bytes<<"}";at+=bytes;
    }
    json<<"],\"accessors\":[";
    for(int off:{0,12,24,32}){
        json<<"{\"bufferView\":0,\"componentType\":5126,\"byteOffset\":"<<off<<",\"count\":"<<n<<",\"type\":\"VEC"<<(off==24?2:3)<<"\"";
        if(!off)json<<",\"min\":["<<m.lower.x<<","<<m.lower.y<<","<<-m.upper.z<<"],\"max\":["<<m.upper.x<<","<<m.upper.y<<","<<-m.lower.z<<"]";
        json<<"},";
    }
    json<<"{\"bufferView\":1,\"componentType\":5125,\"count\":"<<count<<",\"type\":\"SCALAR\"}";
    for(int i=2;i<=4;++i)json<<",{\"bufferView\":"<<i<<",\"componentType\":5126,\"count\":"<<keys
        <<",\"type\":"<<(i==2?"\"SCALAR\",\"min\":[0],\"max\":[1.64]":"\"VEC3\"")<<"}";
    json<<"],\"animations\":[{\"name\":\"flicker\",\"samplers\":[{\"input\":5,\"output\":6},{\"input\":5,\"output\":7}],"
        <<"\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"scale\"}},{\"sampler\":1,\"target\":{\"node\":0,\"path\":\"translation\"}}]}]}";
    auto info=json.str();while(info.size()%4)info+=' ';
    std::string out="glTF";
    auto add=[&](const void* data,unsigned bytes){out.append(static_cast<const char*>(data),bytes);};
    auto word=[&](unsigned k){add(&k,4);};
    word(2);word(28+unsigned(info.size())+size);word(unsigned(info.size()));out+="JSON";out+=info;
    word(size);word(0x004e4942);add(m.vertices.data(),v);add(m.faces.data(),f);add(time,t);add(scale,d);add(drift,d);
    p.assets.push_back({"frost-fire.glb",Kind::Mesh,std::move(out)});
}
void hearth(Project& p){
    auto pit=fireside(p);flameAsset(p);
    auto set=[&](Space& s,bool intro){
        const auto count=s.objects.size();
        for(size_t i=0;i<count;++i){
            auto& fire=s.objects[i];
            if(fire.role!=R::Beacon||(!intro&&fire.pos.z> -600.f))continue;
            V3 ground=fire.pos-V3{0,.75f,0};
            fire.shape=M::Model;fire.mesh="frost-fire.glb";fire.clip="flicker";
            fire.glow=1.38f;fire.color=0xff9528;fire.authoredMaterial=false;
            fire.normalMap="frost-normal.png";
            for(auto& light:s.objects)if(light.role==R::Light&&
                    std::hypot(light.pos.x-ground.x,light.pos.z-ground.z)<.6f){
                light.name="霜岭 · 炉光";light.lightMarker=false;light.pos.y=ground.y+.87f;
                light.color=0xff7920;light.intensity=6.8f;light.radius=7.f;light.pulse=2.26f;
            }
            place(s,pit,"霜岭 · 炭床与松薪",ground,1,14,Granite);
        }
    };
    set(p.space,false);
    for(auto& scene:p.scenes)if(scene.sceneId==1)set(scene.space,true);
}
