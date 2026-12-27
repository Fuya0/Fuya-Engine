// First Light starts three terrain pages beyond the old map. All of the
// landmarks here are normal authored geometry. The graded route is editable.
void firstLight(Highlands& v,Scene& scene){
    auto& m=scene.space;auto& t=m.terrain;
    scene.sceneName="曙光  /  日晷山道";
    scene.story.nodes[0].text="循着引航灯一路向北，穿过松影哨所到旧港。三枚风印能让日晷再次转动。";
    scene.story.nodes[1].text="沿山道向北。按住 M 切换导航，前往三处风庭。";
    m.marks.insert(m.marks.begin(),{
        {"日晷山道",{{0,t.height(0,-891)+2.25f,-891},-4,9,13,57,false}},
        {"晨雾松林",{{-12,t.height(-12,-872)+3,-872},49,4,20,53,false}},
        {"南境远眺",{{0,20,-798},32,19,122,55,false}},
        {"松影哨所",{{0,18,-672},-17,10,39,54,false}}
    });
    auto put=[&](M type,const char* name,V3 at,V3 size,unsigned color,float glow=0)->Object3D&{
        return v.add(R::Decor,type,name,at,size,color,glow);
    };
    auto tower=[&](float x,float z,float h){
        float y=t.height(x,z);
        auto tier=[&](M mesh,float level,float w,float height,unsigned tint)->Object3D&{
            return put(mesh,"观日塔",{x,y+level*h,z},{w*h,height*h,w*h},tint);
        };
        tier(M::Cylinder,.19f,.27f,.68f,0x354458);
        for(int i=0;i<3;++i){
            float width=.43f-i*.08f,base=.36f+.163f*i;
            tier(M::Cylinder,base,width*.68f,.126f,0xac4e30);
            tier(M::Pyramid,base+.1f,width,.145f,0x164951).rotation.y=45;
            tier(M::Cylinder,base+.035f,width*.93f,.018f,0xf7aa45);
        }
        tier(M::Cylinder,.872f,.016f,.19f,0xc97b31);
        tier(M::Crystal,.975f,.048f,.105f,0xffc563).glow=.52f;
    };
    tower(-23,-836,34);tower(31,-809,49);tower(16,-656,34);
    auto arch=[&](float z,float scale){
        float y=t.height(0,z);
        for(float s:{-1.f,1.f}){
            float x=s*5.52f*scale;
            auto beam=[&](const char* name,float level,V3 size,unsigned color){
                put(M::Box,name,{x,y+scale*level,z},size*scale,color);
            };
            beam("玄岩基石",.34f,{2.38f,2.85f,2.35f},0x363f50);
            beam("朱漆门柱",5.15f,{1.21f,7.9f,1.24f},0xb74221);
            for(float level:{1.73f,2.22f,6.48f,8.53f})
                beam("日晷铜箍",level,{1.61f,.22f,1.68f},0xf1a332);
            beam("斗拱",8.8f,{3.4f,.55f,2.22f},0x743423);
            put(M::Box,"流苏长幡",{x*.68f,y+5*scale,z-.83f*scale},V3{1.03f,4.2f,.11f}*scale,0x06697b);
            put(M::Box,"金边",{x*.68f,y+3.25f*scale,z-.94f*scale},V3{1.12f,.19f,.1f}*scale,0xffb54a);
            for(int i=0;i<3;++i){
                auto& eave=put(M::Box,"飞檐",{s*(5.6f+i*1.3f)*scale,y+(9.62f+.15f*i*i)*scale,z},
                    V3{1.55f,.53f,2.55f}*scale,0x194554);
                eave.rotation.z=s*(6.f+13.f*i);
            }
        }
        put(M::Box,"风庭横梁",{0,y+7.33f*scale,z},V3{13.8f,.66f,.75f}*scale,0xd24522);
        put(M::Box,"檐面",{0,y+9.34f*scale,z},V3{12,1.08f,2.33f}*scale,0x16434e);
        put(M::Box,"鎏金檐线",{0,y+8.94f*scale,z},V3{13.26f,.18f,2.48f}*scale,0xe7a24b);
        put(M::Ring,"晨星盘",{0,y+7.98f*scale,z-1.5f*scale},V3{3.42f,3.42f,.31f}*scale,0xffc248,.46f);
        put(M::Crystal,"日晷之心",{0,y+7.98f*scale,z-1.5f*scale},V3{1.25f,2.53f,.8f}*scale,0xffd570,.42f).liveSurface=5;
    };
    arch(-862,1);arch(-670,1.26f);
    for(int i=0;i<6;++i)for(float s:{-1.f,1.f}){
        float z=-888+i*6.25f,x=s*4.56f,h=t.height(x,z);
        put(M::Cylinder,"潮阶 · 铜桩",{x,h+.49f,z},{.61f,1.45f,.61f},0x36495b);
        put(M::Cylinder,"潮阶 · 铜箍",{x,h+1.18f,z},{.76f,.18f,.76f},0xffbb53);
        put(M::Crystal,"潮阶 · 引航晶",{x,h+1.70f,z},{.69f,.86f,.69f},0x7fefff).liveSurface=4;
    }
    // Wind-shaped conifers on the near margins frame the mountain pass.
    for(int i=0;i<16;++i){
        float z=-896+3.47f*i,x=(i%2?1.f:-1.f)*(8.4f+3.5f*std::sin(i*1.7f)+.18f*i);
        float y=t.height(x,z),h=7.4f+2.7f*std::cos(i*2.03f);
        put(M::Cylinder,"松干",{x,y+h*.25f,z},{.54f,h*.75f,.54f},0x683a27);
        for(int k=0;k<3;++k){
            unsigned colors[]{0x8e281b,0xd55122,0xffab31,0x154d46,0x267256,0x609450};
            auto& branch=put(M::Model,"山岚松",{x,y+h*(.6f+.20f*k),z},
                V3{.81f-.12f*k,.66f,.81f-.12f*k}*h,colors[(i%3==1?3:0)+k]);
            branch.mesh="spruce.obj";branch.rotation.y=i*32.f+k*41.f;
        }
    }
    for(float z:{-896.f,-672.f}){
        float x=-3.75f,y=t.height(x,z);
        v.fire(x,z);m.objects.back().pos.y+=y;m.objects.back().name=z<-800?"日晷山道":"松影哨所";
        v.lamp(x,y+2,z,0xff7c2d,10,8);
    }
}
