// The mountain sentinel uses the traveller's 19-joint animation contract.
// Plates are separate overlapping profiles. The mantle and embroidery share
// the same shoulder/hem skin weights so the stitching follows every pose.
void sentinel(){
    for(auto& part:faces)part.clear();
    palette={{
        {0x22232a,.21f,.58f,0},{0x394854,.04f,.87f,0},{0x6e7981,.81f,.36f,0},
        {0xbf914f,.79f,.34f,0},{0xb4c5d1,.85f,.245f,0},{0x80382a,.02f,.94f,0},
        {0x76d8d0,.35f,.16f,.24f},{0x442728,.03f,.74f,0},{0xebc782,.66f,.27f,0}
    }};
    for(int i=0;i<Total;++i){
        auto& p=bones[i].pivot;
        p.x*=.74f;
    }
    bones[Crest].pivot={0,1.695f,-.065f};
    loft(Hip,Cloth,0,0,22,{{.641f,.23f,.152f},{.748f,.207f,.139f},{.93f,.161f,.118f}});
    loft(Body,Ink,0,0,20,{{.8f,.162f,.122f},{1,.17f,.128f},{1.32f,.229f,.151f},{1.407f,.136f,.1f}});
    // Fauld, girdle and a fluted cuirass with a gilded central ridge.
    for(int i=0;i<5;++i){
        float y=.712f+i*.053f,r=.213f-i*.009f;
        loft(Hip,Steel,0,0,20,{{y,r,.16f},{y+.045f,r-.006f,.144f},{y+.074f,r-.014f,.137f}});
        band(Hip,i?Ink:Gold,0,0,y,r+.001f,.162f,.008f,20);
    }
    band(Hip,Shade,0,0,.943f,.193f,.161f,.068f,24);
    band(Hip,Gold,0,.161f,.943f,.059f,.012f,.052f,10);
    for(int i=0;i<18;++i){
        float a=tau*i/18.f;
        shard(Hip,Gold,{.193f*std::sin(a),.942f,.159f*std::cos(a)},{.008f,.009f,.008f});
    }
    loft(Body,Steel,0,.009f,32,{{.94f,.167f,.139f},{1.065f,.172f,.136f},{1.214f,.245f,.181f},
        {1.269f,.238f,.182f},{1.361f,.188f,.142f},{1.4f,.115f,.11f}});
    loft(Body,Gold,0,0,8,{{.965f,.016f,.01f,0,.141f},{1.21f,.021f,.017f,0,.193f},
        {1.26f,.022f,.017f,0,.196f},{1.39f,.009f,.007f,0,.126f}});
    shard(Body,Flash,{0,1.231f,.208f},{.049f,.082f,.017f});
    shard(Body,Light,{0,1.231f,.219f},{.025f,.047f,.012f});
    loft(Body,Shade,0,0,24,{{1.305f,.24f,.193f},{1.389f,.229f,.174f},{1.459f,.125f,.117f}});
    for(int i=0;i<3;++i)band(Body,i==2?Gold:Steel,0,0,1.414f+i*.022f,.14f,.133f,.016f,24);
    // Sallet, recessed eye slit, cheek plates, breaths and visor trim.
    loft(Head,Ink,0,.015f,28,{{1.419f,.095f,.1f},{1.539f,.137f,.145f},{1.662f,.124f,.126f}});
    loft(Head,Steel,0,0,32,{{1.547f,.149f,.169f,0,-.037f},{1.602f,.148f,.171f},
        {1.675f,.139f,.154f},{1.728f,.112f,.126f},{1.764f,.062f,.078f},{1.774f,.009f,.023f}});
    band(Head,Gold,0,0,1.605f,.149f,.174f,.011f,32);
    loft(Head,Steel,0,.039f,24,{{1.434f,.083f,.131f},{1.49f,.124f,.15f},
        {1.548f,.137f,.149f},{1.564f,.116f,.14f}});
    loft(Head,Ivory,0,0,12,{{1.51f,.006f,.009f,0,.194f},{1.611f,.015f,.012f,0,.177f},
        {1.748f,.01f,.052f,0,.067f},{1.786f,.005f,.039f}});
    for(float s:{-1.f,1.f}){
        for(int k=1;k<=5;k++){
            float x=.017f*k;
            band(Head,Ink,s*x,.193f-.0045f*k*k*.41f,1.518f,.004f,.01f,.046f,6);
        }
        loft(Head,Steel,.119f*s,.01f,10,{{1.46f,.011f,.071f},{1.575f,.034f,.102f},{1.62f,.025f,.073f}});
        shard(Head,Gold,{.154f*s,1.591f,.028f},{.013f,.023f,.022f});
        int j=s>0?ArmR:ArmL,k=j+1,leg=s>0?LegR:LegL,knee=leg+1;
        int glove=s>0?WristR:WristL,boot=s>0?AnkleR:AnkleL;
        float x=bones[j].pivot.x,h=bones[k].pivot.x,l=bones[leg].pivot.x;
        loft(j,Cloth,x,0,16,{{.991f,.072f,.075f,.061f*s},{1.164f,.085f,.092f,.045f*s},{1.35f,.093f,.108f}});
        for(int i=0;i<4;++i){
            float y=1.144f+.052f*i,off=x+.044f*s-.013f*i*s,r=.087f+i*.01f;
            loft(j,Steel,off,0,16,{{y,r,r*1.29f},{y+.052f,r-.008f,r*1.17f},{y+.104f,r*.58f,r*.74f}});
            band(j,i==3?Gold:Ivory,off,0,y+.003f,r+.002f,r*1.3f,.009f,16);
        }
        loft(j,Steel,x,0,18,{{1.298f,.129f,.16f},{1.349f,.119f,.149f},
            {1.388f,.082f,.102f},{1.399f,.021f,.042f}});
        for(int i=0;i<9;++i){
            float angle=tau*i/9;
            shard(j,Gold,{x+.125f*std::sin(angle),1.323f,.155f*std::cos(angle)},{.007f,.01f,.008f});
        }
        loft(k,Steel,h,0,16,{{.806f,.055f,.065f,0,.118f},{.873f,.064f,.07f,0,.097f},
            {.983f,.083f,.087f,0,.041f},{1.054f,.068f,.079f}});
        for(int i=0;i<4;++i)band(k,i%2?Gold:Shade,h,.11f-i*.028f,.84f+i*.054f,.073f+.005f*i,.085f,.017f,16);
        loft(glove,Ink,h,.139f,10,{{.726f,.046f,.073f},{.778f,.056f,.084f},{.839f,.048f,.067f}});
        for(int i=0;i<4;++i)band(glove,Steel,h+s*.017f,.08f+i*.036f,.754f,.044f,.018f,.084f);
        band(leg,Cloth,l,0,.65f,.093f,.099f,.417f,16);
        loft(leg,Steel,l,.047f,16,{{.467f,.079f,.079f},{.638f,.097f,.094f},{.774f,.08f,.091f}});
        loft(knee,Steel,l,.024f,18,{{.101f,.066f,.081f},{.207f,.071f,.09f},{.36f,.092f,.117f},{.455f,.086f,.103f}});
        loft(knee,Ivory,l,.095f,12,{{.374f,.063f,.052f},{.446f,.089f,.079f},{.516f,.063f,.049f}});
        for(int i=0;i<3;++i)band(knee,i==2?Gold:Ink,l,.023f,.19f+i*.095f,.084f+i*.006f,.109f+i*.007f,.017f,16);
        loft(boot,Shade,l,.065f,18,{{.013f,.087f,.173f},{.07f,.093f,.176f},{.137f,.08f,.109f,0,-.043f},{.191f,.063f,.077f,0,-.051f}});
        band(boot,Ink,l,.065f,.017f,.092f,.18f,.028f,18);
        for(int i=0;i<4;++i)band(boot,Steel,l,.192f-.03f*i,.064f+.012f*i,.077f+i*.003f,.043f,.049f,12);
    }
    // Layered travelling mantle. Seams and the star compass follow the
    // underlying corrugated cloth in normalised pattern coordinates.
    auto cloth=[](float u,float v,float raised=0.f){
        float fold=.021f*std::sin(tau*(2.7f*u+.078f*v))+.009f*std::cos(tau*5.4f*u);
        float tail=.038f*std::sin(tau*(1.5f*u+.4f))+.009f*std::sin(43*u);
        return V3{u*(.234f+v*.126f),1.38f-v*(1.015f-.146f*u*u-tail),
                   -.208f-.218f*v+.099f*u*u+fold*(.51f+.49f*v)-raised};
    };
    for(int i=0;i<52;++i){
        float a=i/26.f-1,b=(i+1)/26.f-1;
        for(int j=0;j<22;++j){
            float v=j/22.f,w=(j+1)/22.f;
            quad(Cape,(i==1||i==50||j==20)?Shade:Sash,cloth(a,v),cloth(b,v),cloth(b,w),cloth(a,w));
        }
        for(float v:{.909f,.944f})quad(Cape,Gold,cloth(a,v,.004f),cloth(b,v,.004f),cloth(b,v+.006f,.004f),cloth(a,v+.006f,.004f));
    }
    for(int i=0;i<96;++i){
        auto star=[&](int j,float scale){
            float angle=j*tau/96;
            return cloth(.37f*scale*std::sin(angle),.364f-.103f*scale*std::cos(angle),.009f);
        };
        quad(Cape,Gold,star(i,1),star(i+1,1),star(i+1,.932f),star(i,.932f));
        if(i%6==0){
            float l=i%24==0?1.74f:i%12==0?1.27f:.79f;
            tri(Cape,Flash,star(i-5,.25f),star(i,l),star(i+5,.25f));
        }
    }
    for(int i=0;i<74;++i){
        float a=tau*i/74,tuft=.016f*std::sin(31*a);
        shard(Body,i%5?Cloth:Ink,{.218f*std::cos(a),1.379f+tuft,.188f*std::sin(a)},
              {.026f,.06f,.042f},.042f*std::cos(a),.032f*std::sin(a));
    }
    float x=bones[Blade].pivot.x;
    band(Blade,Shade,x,.14f,.785f,.024f,.024f,.317f,12);
    for(int i=0;i<11;++i)band(Blade,Gold,x,.14f,.664f+.024f*i,.026f,.026f,.004f,12);
    shard(Blade,Gold,{x,.632f,.14f},{.045f,.058f,.044f});
    loft(Blade,Gold,x,.14f,12,{{.921f,.145f,.024f},{.949f,.184f,.034f},{.972f,.128f,.021f}});
    loft(Blade,Ivory,x,.14f,6,{{.956f,.042f,.02f},{1.059f,.049f,.019f},{1.729f,.032f,.011f},{1.897f,0,0}});
    shard(Blade,Light,{x,.958f,.167f},{.023f,.043f,.015f});
}
