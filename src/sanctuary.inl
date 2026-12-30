// Local-space assemblies for the adventure art direction. All geometry uses
// the same instance list, depth pass and GGX pipeline as authored objects.
    static constexpr int blade=9;
    static constexpr unsigned bronze=0xbc8652,gold=0xfbcf71;
    void slash(const Object3D& o){
        const bool hostile=o.role==Role3D::Enemy;
        float f=std::clamp(o.swing,0.f,1.f);
        if(f<.08f||f>.84f)return;
        unsigned light=hostile?0xff5329:0x23e6ff;
        unsigned edge=hostile?0xffd366:0xcffbff;
        float trail=std::clamp((f-.08f)*3.2f,0.f,1.f)*std::clamp((.84f-f)*3.8f,0.f,1.f);
        float phase=std::clamp((f-.08f)*1.77f,0.f,1.f);
        float r=std::clamp(o.reach*.835f,1.1f,2.69f);
        for(int i=0;i<=22;i++){
            float u=i/22.f;
            float a=(hostile?-1:1)*(-1.6f+phase*3.36f+u*trail*1.72f);
            float w=trail*(.11f+.83f*std::sin(u*XM_PI));
            float rise=.27f*std::sin(2*a+.73f);
            V3 p{r*std::sin(a),rise,r*std::cos(a)};
            V3 rot{0,XMConvertToDegrees(a),19*std::cos(a*2)};
            part(gem,p,{r*.213f,w*.17f,w*.13f},light,.99f,.21f,17,rot);
            part(gem,p*1.036f,{r*.165f,w*.07f,w*.08f},edge,1,.12f,17,rot);
            if(i%2==1)auraAt(p,{.77f,.83f,1},light,w*.54f);
        }
    }
    static float random(unsigned& seed){
        seed=seed*1664525u+1013904223u;
        return (seed>>8)*(1.f/16777216);
    }
    void meadow(const Object3D& o){
        // Fan-shaped clumps use a shared six-triangle mesh. Keep the playable
        // path and the space immediately around the camera clear.
        auto sz=o.size;
        if(sz.x<3||sz.z<3)return;
        unsigned seed=52937u*unsigned(o.id);
        int count=int(std::min(474.f,(sz.x+sz.z)*7.6f));
        float ground=sz.y*.5f;
        for(int i=0;i<count;i++){
            float u=random(seed)-.5f,v=random(seed)-.5f;
            float edge=.495f-std::pow(random(seed),2.f)*.148f;
            if(i%3==0)u=(i%2?1:-1)*edge;
            else if(i%3==1)v=(i%2?1:-1)*edge;
            else if(std::abs(o.pos.x+u*sz.x)<2.58f)continue;
            V3 loc{u*sz.x,ground,v*sz.z};
            float h=(.137f+random(seed)*.314f);
            if(std::abs(o.pos.x+loc.x)<2.3f)continue;
            float yaw=random(seed)*360,tilt=7*std::sin(2.24f*time+loc.x+loc.z);
            float k=random(seed);
            unsigned green=k<.29f?0xa6ca56:k<.72f?0x66a437:0x478452;
            part(blade,loc,{h*1.45f,h,h*1.37f},green,0,.77f,15,{tilt,yaw,0});
            if(i%6==2){
                auto pt=loc+V3{0,h*.79f,0};
                auto petal=i%12==2?0xffcc3b:0xefffe4;
                part(gem,pt,{h*.44f,h*.267f,h*.415f},petal,.144f,.61f,0,{0,yaw,-20});
            }
            if(i%10==0){
                part(rock,loc,{h*1.42f,h*.635f,h},0x87938c,0,.99f,11,{14,yaw,24});
            }
        }
    }
    void masonry(const Object3D& o){
        auto s=o.size;
        float crossSection=std::max(s.x,s.z);
        bool pillar=s.y>1.5f*crossSection||o.shape==Mesh3D::Cylinder;
        int shaft=o.shape==Mesh3D::Cylinder?cylinder:box;
        float d=pillar?.88f:1;
        float cap=pillar?.12f:.06f;
        auto color=o.color;
        part(shaft,{},{s.x*d,s.y,s.z*d},color,o.glow,o.roughness,11,{},0,o.metallic);
        for(float sign:{-1.f,1.f}){
            auto size=V3{s.x*1.025f,s.y*cap,s.z*1.025f};
            part(box,{0,sign*s.y*(.5f-cap*.5f),0},size,tint(color,sign>0?1.06f:.88f),0,.56f,11);
            auto ringSize=V3{s.x,s.y*.024f,s.z};
            part(shaft,{0,sign*s.y*(.5f-cap-.011f),0},ringSize,pillar?bronze:tint(color,.615f),0,.36f,0,{},0,pillar?.76f:.12f);
        }
        if(!pillar||s.y<1.f)return;
        // Bright quatrefoils break up the silhouette of each column.
        for(float z:{-.445f,.445f}){
            part(box,{0,s.y*.211f,s.z*z},{s.x*.242f,s.x*.242f,.085f},gold,.032f,.29f,0,{0,0,45},0,.815f);
            part(gem,{0,s.y*.211f,s.z*z*1.1f},{s.x*.179f,s.x*.243f,.09f},0x27bcbb,.27f,.19f);
        }
        if(s.y>2.f){
            unsigned seed=unsigned(o.id)*15517;
            for(int i=0;i<9;++i){
                float az=random(seed)*XM_2PI;
                auto p=V3{.389f*std::sin(az)*s.x,s.y*.5f,.39f*std::cos(az)*s.z};
                float h=.06f+.24f*random(seed);
                part(blade,p,{.42f,h,.42f},i%2?0xb9cf66:0x87b259,0,.67f,15,{0,az*57,4});
            }
        }
    }
    void supply(const Object3D& o){
        V3 s=o.size;
        unsigned wood=o.color;
        part(box,{},s*.94f,wood,o.glow,o.roughness,12,{},0,o.metallic);
        for(float sign:{-1.f,1.f}){
            part(box,{0,s.y*.421f*sign,0},{s.x,.139f*s.y,s.z},tint(wood,1.11f),0,.65f,12);
            part(box,{0,s.y*.324f*sign,0},{s.x*.974f,.047f*s.y,s.z*.975f},0x393c52,0,.29f,0,{},0,.67f);
            float angle=XMConvertToDegrees(std::atan2(s.y,s.x));
            for(float a:{-1.f,1.f}){
                part(box,{s.x*.421f*sign,0,s.z*.416f*a},{s.x*.138f,s.y*.992f,s.z*.158f},
                    tint(wood,1.09f),0,.56f,12);
                part(box,{0,0,s.z*(.473f+.007f*a)*sign},{std::hypot(s.x,s.y)*.757f,.101f*s.y,.073f*s.z},tint(wood,1.21f),0,.47f,0,{0,0,angle*a});
            }
        }
    }
    void campfire(const Object3D& o){
        float k=o.size.y;
        float base=-k*.5f;
        float w=std::max(o.size.x,k*.5f);
        part(cylinder,{0,base+.115f*k,0},{w,k*.228f,w},0x414055,0,.72f,11);
        part(cylinder,{0,base+.214f*k,0},{w*1.05f,k*.078f,w*1.05f},bronze,0,.39f,0,{},0,.86f);
        for(int i=0;i<8;++i){
            float a=XM_2PI*i/8;
            V3 axis{std::cos(a),0,std::sin(a)};
            part(rock,axis*(.29f*w)+V3{0,base+k*.352f,0},{.18f*w,k*.23f,.173f*w},0x643735,0,.845f,0,{0,-i*45.f,29.f});
            V3 pos=axis*(.21f*w)+V3{0,base+k*.524f,0};
            float f=k*(.53f+.118f*std::sin(time*9.27f+float(i)*2.412f));
            part(gem,pos,{.28f*w,f,.31f*w},i%2?0xff6307:0xff3411,1.16f,.53f,0,{0,-i*45.f,14});
            float beat=std::fmod(time*.93f+i*.125f,1.f);
            auto spark=axis*((.14f+.2f*beat)*w)+V3{0,k*(.1f+.68f*beat),0};
            spark.x+=std::sin(beat*4)*.061f*w;
            part(gem,spark,{.031f*w,.069f*k,.031f*w},0xffbe44,1.13f,.27f);
        }
        part(gem,{0,k*.15f,0},{.451f*w,.91f*k,.48f*w},0xffbd21,1.44f,.48f);
        auraAt({0,k*.2f,0},{2.84f*w,1.79f*k,1},0xff5d12,.69f+.126f*std::sin(time*12.65f));
    }
    void remedy(const Object3D& o){
        float h=o.size.y;
        float w=std::max(o.size.x,.57f*h);
        V3 center{0,-.5f*h,0};
        for(int i=0;i<7;++i){
            float a=XM_2PI*i/7;
            float s=.2f*w*std::cos(a),t=.2f*w*std::sin(a);
            part(gem,center+V3{s,h*.294f,t},{.297f*w,h*.68f,.318f*w},i%2?0x24ce8e:0x6bfd92,.16f,.42f,15,
                {0,-XMConvertToDegrees(a),-36.f+std::sin(time*2)*7});
        }
        float at=h*(.33f+.055f*std::sin(2.53f*time));
        V3 spin{0,XMConvertToDegrees(time),0};
        part(box,{0,at,0},{w*.46f,h*.11f,w*.111f},0x64ffc1,.847f,.27f,0,spin);
        part(box,{0,at,0},{w*.11f,h*.387f,w*.111f},0x64ffc1,.847f,.27f,0,spin);
        auraAt({0,at,0},{w*1.92f,h*1.43f,1},0x35ff8a,.42f);
    }
    bool sanctuary(const Object3D& o){
        if(o.shape==Mesh3D::Model)return false;
        if(o.shape==Mesh3D::Cylinder&&o.role==Role3D::Wall&&
           (o.color==0x805136||o.name.starts_with("树干")))return false;
        if(o.role==Role3D::Platform&&o.shape==Mesh3D::Box){
            part(box,{},o.size,o.color,o.glow,o.roughness,10,{},0,o.metallic);
            part(box,{0,-.254f*o.size.y,0},{1.002f*o.size.x,.089f*o.size.y,1.002f*o.size.z},
                bronze,0,.405f,0,{},0,.79f);
            meadow(o);return true;
        }
        if(o.role==Role3D::Wall&&(o.shape==Mesh3D::Cylinder||o.shape==Mesh3D::Box)){masonry(o);return true;}
        if(o.role==Role3D::Crate&&o.shape==Mesh3D::Box){supply(o);return true;}
        if(o.role==Role3D::Heal){remedy(o);return true;}
        if(o.role==Role3D::Beacon){campfire(o);return true;}
        return false;
    }
    // Seed clumps in world-space cells, not in camera space. The same hillside
    // keeps its arrangement while the player explores or the author sculpts.
    void valley(){
        const auto& field=space.terrain;
        V3 eye{data.eyeTime.x,data.eyeTime.y,data.eyeTime.z};
        float half=field.span*.5f;
        const bool authored=!space.frontier.enabled&&!space.frontier.canopy.empty();
        float tile=authored?1.88f:2.2f;
        double offsetX=field.offsetX,offsetZ=field.offsetZ;
        bool shifted=offsetX!=0||offsetZ!=0;
        // Far grass uses the same triangular ground as the character.
        // Reuse procedural samples across nearby blades within this frame.
        struct Corner {int x{},z{};float h{};bool valid{};};
        std::array<Corner,1024> corners{};
        auto outsideHeight=[&](float x,float z){
            double gx=field.gridX(x),gz=field.gridZ(z);
            int i=int(std::floor(gx)),j=int(std::floor(gz));
            float sx=float(gx-i),sz=float(gz-j);
            auto sample=[&](int u,int v){
                auto& entry=corners[(unsigned(v)&31)*32+(unsigned(u)&31)];
                if(!entry.valid||entry.x!=u||entry.z!=v)entry={u,v,field.sample(u,v),true};
                return entry.h;
            };
            float b=sample(i+1,j),c=sample(i,j+1);
            return sx+sz<=1?sample(i,j)*(1-sx-sz)+b*sx+c*sz:
                sample(i+1,j+1)*(sx+sz-1)+b*(1-sz)+c*(1-sx);
        };
        int cx=shifted?int(std::floor((eye.x+offsetX)/tile)):int(std::floor(eye.x/tile));
        int cz=shifted?int(std::floor((eye.z+offsetZ)/tile)):int(std::floor(eye.z/tile));
        root=XMMatrixIdentity();
        selected=0;
        for(int v=cz-12;v<=cz+12;++v)for(int u=cx-12;u<=cx+12;++u){
            auto wx=[&](float r){return shifted?float((double(u)+r)*tile-offsetX):(u+r)*tile;};
            auto wz=[&](float r){return shifted?float((double(v)+r)*tile-offsetZ):(v+r)*tile;};
            float dx=wx(.5f)-eye.x,dz=wz(.5f)-eye.z;
            float dist=std::sqrt(dx*dx+dz*dz);
            if(dist>25||dx*data.forward.x+dz*data.forward.z< -5)continue;
            unsigned seed=unsigned(u)*148775477u^unsigned(v)*473998393u^31491419u;
            random(seed);
            // Large areas should remain meadow, with richer ribbons of plants.
            float drift=.5f+.5f*std::sin(1.27f*u+.556f*v+1.35f*std::sin(v*.73f));
            if(shifted)drift=float(.5+.5*std::sin(1.27*u+.556*v+1.35*std::sin(v*.73)));
            int count=4+int((7.f+10.f*drift)*random(seed));
            float trim=std::clamp((25-dist)*.21f,0.f,1.f);
            // A soft secondary band keeps close detail from popping at the LOD boundary.
            float dense=std::clamp((18-dist)*.237f,0.f,1.f);
            for(int i=0;i<count;++i){
                bool extra=i>=(count+1)/2;
                if(extra&&dense<=0)break;
                float x=wx(random(seed)),z=wz(random(seed));
                bool beyond=std::max(std::abs(x+offsetX),std::abs(z+offsetZ))>=half-.26f;
                if(beyond&&!field.endless)continue;
                int ix=int(std::floor(field.gridX(x)+.5)),iz=int(std::floor(field.gridZ(z)+.5));
                float mask=field.trail(ix,iz)/255.f;
                if(field.deformable&&ix>=0&&ix<field.n&&iz>=0&&iz<field.n){
                    const auto cell=size_t(iz*field.n+ix);
                    if(cell<field.mud.size())mask=std::max(mask,field.mud[cell]/255.f);
                    if(cell<field.rut.size()&&field.rut[cell]>.01f)continue;
                }
                if(mask>(authored?.16f:.46f))continue;
                auto ground=[&](float px,float pz){return beyond?outsideHeight(px,pz):field.height(px,pz);};
                float height=ground(x,z);
                if((space.lighting.enabled||field.endless)&&space.frontier.enabled&&space.frontier.lake&&height<.03f)continue;
                auto side=ground(x+.22f,z),farY=ground(x,z+.22f);
                if(std::abs(side-height)+std::abs(farY-height)>.164f)continue;
                V3 p{x,height-.025f,z};
                float size=(.126f+.32f*random(seed))*trim*(extra?dense:1.f)*(1.f-mask*1.8f);
                float phase=.73f*x+.414f*z+data.windPhase.w;
                float tilt=9*std::sin(phase+(space.lighting.enabled?0.f:time*2.257f));
                float yaw=random(seed)*360;
                float h=.5f+.29f*std::cos(phase)+.42f*(random(seed)-.5f);
                unsigned leaf=h<.32f?0x2b795f:h<.67f?0x78a546:0xb8cf57;
                if(authored){
                    size*=.67f+.21f*drift;
                    if(size<.042f)continue;
                    leaf=h<.32f?0x48542b:h<.67f?0x707439:0x979052;
                    part(blade,p,{size*.89f,size,size*.74f},leaf,0,.94f,15,{tilt,yaw,5});
                    continue;
                }
                part(blade,p,{size*1.62f,size,size*1.47f},leaf,0,.92f,15,{tilt,yaw,5});
                if((i==2||(i==4&&drift>.65f))&&dist<18&&size>.19f){
                    float k=.82f*size;
                    auto c=p+V3{.06f*k,k,0};
                    unsigned bloom=h<.35f?0x848efe:h<.68f?0xfff3db:0xffbe41;
                    part(gem,c,{k*.49f,k*.33f,k*.51f},bloom,.17f,.58f,0,{tilt,yaw,19});
                    if(dist<9){
                        for(int j=0;j<4;++j){
                            float a=XM_PIDIV2*j+phase;
                            auto petal=c+V3{std::sin(a)*k*.26f,k*.067f,std::cos(a)*k*.26f};
                            part(gem,petal,{k*.25f,k*.22f,k*.363f},bloom,.22f,.51f,0,{0,a*57,21});
                        }
                        part(gem,c+V3{0,.166f*k,0},{k*.195f,.217f*k,k*.196f},0xfc9932,.24f);
                    }
                }
            }
        }
        unsigned seed=741853;
        // Slow, sparse pollen, with a warmer colour against the evening sky.
        for(int i=0;i<130;++i){
            float x=float(std::floor((eye.x+offsetX)/25.)*25-offsetX)+random(seed)*67-19;
            float z=float(std::floor((eye.z+offsetZ)/25.)*25-offsetZ)+random(seed)*67-19;
            float h=field.height(x,z)+.83f+random(seed)*4.f;
            V3 at{x+.62f*std::sin(i+time*.74f),h+.317f*std::sin(i*3.71f+time),z};
            if(std::abs(x-eye.x)+std::abs(z-eye.z)<1.89f)continue;
            float r=.019f+.014f*std::cos(time*1.77f+i*5.f);
            part(gem,at,{r,r*1.41f,r},0xffe588,1.27f,.46f);
            auraAt(at,{.347f,.347f,1},0xffec8c,r*6.64f);
        }
    }
    void citadels(){
        unsigned seed=87284623;
        // A distant ring of floating sanctuaries below the encounter field.
        // Its placement is stable under camera orbit and between levels.
        for(int i=0;i<22;++i){
            float angle=XM_2PI*i/22;
            float radius=40+31*random(seed);
            V3 pos{std::sin(angle)*radius,random(seed)*13-8,std::cos(angle)*radius+14};
            float k=.645f+random(seed)*1.69f;
            V3 eye{data.eyeTime.x,data.eyeTime.y,data.eyeTime.z};
            auto delta=pos-eye;
            auto forwardDepth=delta.x*data.forward.x+delta.y*data.forward.y+delta.z*data.forward.z;
            if(forwardDepth < -k*14.f)continue;
            root=transform({k,k,k},{0,float(i*43),0},pos);
            part(rock,{0,-5,0},{9.8f,10,8.1f},0x55537c,0,.8f,14);
            part(rock,{0,-.363f,0},{10.1f,.797f,8.23f},0x4a8b68,0,.8f,14);
            for(int j=0;j<7;++j){
                float theta=j*XM_2PI/7;
                float depth=2+8*random(seed);
                auto dx=4.16f*std::cos(theta),dz=3.28f*std::sin(theta);
                part(rock,{dx,-depth*.56f,dz},{2.7f,depth,2.6f},j%2?0x3a5364:0x58657c,0,.81f,14);
                if(j%2)part(spike,{dx*.79f,1.284f,dz*.79f},{1.48f,3.24f,1.69f},0x25685d,0,.74f,14);
            }
            float h=i%4==0?7.3f:3.92f;
            for(float side:{-1.f,1.f}){
                part(box,{side*1.84f,h*.5f,0},{1.33f,h,1.36f},0xceb996,0,.71f,14);
                part(box,{side*1.84f,h-.17f,0},{1.59f,.314f,1.59f},gold,0,.5f,14);
            }
            part(box,{0,h+.53f,0},{6.42f,1.06f,1.81f},0xb9aea0,0,.82f,14);
            if(i%4==0){
                part(spike,{0,h+2.62f,0},{6.28f,3.43f,2.01f},0x835055,0,.76f,14,{0,45,0});
                part(gem,{0,h+5.28f,0},{.66f,2.83f,.66f},gold,.39f,.24f,14);
            }
            if(i%5==1){
                for(int j=0;j<3;++j){
                    float x=1.6f*j-2;
                    part(box,{x,-7,3.6f},{1,14,.2f},0x6ac4e4,.19f,.31f,14);
                }
            }
        }
        root=XMMatrixIdentity();
        for(int j=0;j<90;j++){
            float x=(random(seed)-.5f)*22,y=random(seed)*4,z=random(seed)*38-3;
            V3 p{x+.284f*std::sin(j+time),y+.24f*std::sin(j*.611f+time*.43f),z};
            if(std::abs(x-data.eyeTime.x)+std::abs(z-data.eyeTime.z)<1.5f)continue;
            float r=.013f+.014f*std::cos(j+time*2.2f);
            if(r<=.004f)continue;
            part(gem,p,{r,r*1.31f,r},0xffefbc,1.21f,.28f);
            auraAt(p,{.355f,.355f,1},0xffeca7,r*7.51f);
        }
    }
