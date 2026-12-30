// The F7 viewer uses the authored scene, never mutates the simulation, and
// owns a separate stream. Changes to the lens do not affect the save slot.
struct Lookbook {
    const Scene* scene{};
    SceneStream stream;
    Space view;
    int index{};
    bool hidden{},baseLight{},credits{},split{},noOcclusion{};
    int preview{}; // authored / fixed economy / fixed economy without reconstruction
    float divider=.5f;
    // A bookmark can have a matching PNG in the project. Keep it out of the
    // live material stream and decode it only while inspecting this shot.
    const Asset* reference(const Project& p)const{
        if(scene!=&p)return nullptr;
        auto* a=p.asset("reference_"+std::to_string(index+1)+".png");
        return a&&a->kind==Kind::Image?a:nullptr;
    }
    const Scene* other{};
    bool matchingPair(const Scene& a,const Scene& b)const{
        if(a.space.marks.empty()||a.space.marks.size()!=b.space.marks.size()||
           !b.space.enabled||a.space.terrain.endless||b.space.terrain.endless)return false;
        for(size_t i=0;i<a.space.marks.size();++i)
            if(a.space.marks[i]!=b.space.marks[i])return false;
        return true;
    }
    bool pick(const Project& p,int sceneId){
        auto candidate=p.scene(sceneId);
        if(!candidate||candidate->space.marks.empty()){
            candidate=&p;
            if(candidate->space.marks.empty())for(auto& level:p.scenes)
                if(!level.space.marks.empty()){candidate=&level;break;}
        }
        if(!candidate||!candidate->space.enabled||candidate->space.marks.empty())return false;
        scene=candidate;stream.reset(p);
        if(p.scenes.size()==1){
            const auto* alternate=scene==&p?&p.scenes.front():static_cast<const Scene*>(&p);
            if(matchingPair(*scene,*alternate))other=alternate;
        }
        view=scene->space;
        std::erase_if(view.objects,[](auto& a){return a.streamed&&a.role==Role3D::Decor;});
        show(0);
        return true;
    }
    void show(int which){
        auto n=int(scene->space.marks.size());
        index=(which+n)%n;
        auto c=scene->space.marks[size_t(index)].camera;
        auto& coords=view.coordinates;
        V3 origin{float(coords.movement(c.target.x)),0,float(coords.movement(c.target.z))};
        V3 prior{float(view.terrain.offsetX),0,float(view.terrain.offsetZ)};
        if(origin!=prior){
            for(auto& obj:view.objects)obj.pos=obj.pos+(prior-origin);
            view.terrain.offsetX=origin.x;view.terrain.offsetZ=origin.z;
            view.scenery.reset();view.pages.reset();
        }
        c.target=c.target-origin;c.follow=false;
        view.camera=c;
    }
    void input(Window& win,const Project& p){
        auto pressed=[&](int key){return win.pressed.at(size_t(key));};
        if(pressed('Q')||pressed(VK_LEFT))show(index-1);
        if(pressed('E')||pressed(VK_RIGHT))show(index+1);
        for(int i=0;i<9&&i<int(scene->space.marks.size());++i)if(pressed('1'+i)||pressed(VK_NUMPAD1+i))show(i);
        if(pressed('B')&&reference(p)){
            split=!split;
            if(split){show(index);baseLight=false;divider=.5f;credits=false;preview=0;noOcclusion=false;}
        }
        if(pressed('H'))hidden=!hidden;
        if(pressed('I'))credits=!credits;
        if(other&&pressed(VK_TAB)){
            const auto lens=view.camera;
            std::swap(scene,other);view=scene->space;view.camera=lens;
        }
        if(other&&pressed('L')){baseLight=!baseLight;preview=0;noOcclusion=false;}
        if(other&&!baseLight&&view.temporal){
            if(pressed('O')){noOcclusion=!noOcclusion;split=false;}
            if(pressed('T')){preview=(preview+1)%3;split=false;}
        }
        if(pressed(VK_HOME))show(index);
        if(!reference(p)||baseLight||win.orbiting||win.look.x||win.look.y||win.wheel)split=false;
        if(split&&(win.held[VK_LBUTTON]||pressed(VK_LBUTTON))){
            const auto pos=win.view.toWorld(win.held[VK_LBUTTON]?win.mouse:win.pressPoint);
            divider=std::clamp(pos.x/p.width,.015f,.985f);
        }
        auto& lens=view.camera;
        lens.yaw=std::remainder(lens.yaw+win.look.x,360.f);
        lens.pitch=std::clamp(lens.pitch+win.look.y,-88.f,88.f);
        lens.distance=std::clamp(lens.distance*std::pow(.88f,win.wheel),.36f,4096.f);
        win.wheel=0;win.look={};win.pressed.fill(false);
    }
    void draw(Canvas& canvas,const Project& p){
        auto& assets=stream.view(p,*scene,view,view.camera.target);
        auto fx=view.post;
        auto lights=view.lighting;
        const bool temporal=view.temporal;
        if(baseLight){view.lighting.enabled=false;view.post.enabled=false;}
        if(noOcclusion)view.lighting.occlusion=0;
        if(preview){
            view.lighting.quality=0;view.lighting.bounces=1;view.lighting.cascades=1;
            view.lighting.samples=3;view.lighting.trace=false;
            view.lighting.reach=std::min(34.f,view.lighting.reach);
            view.temporal=preview==1;
        }
        canvas.spatial(assets,view,.33f);
        view.lighting=lights;view.post=fx;view.temporal=temporal;
        if(split)if(auto* file=reference(p)){
            float w=float(p.width),h=float(p.height),x=w*divider;
            auto bytes=file->mapped.empty()?std::string_view(file->data):file->mapped;
            canvas.clip(0,0,x,h);
            canvas.sprite(ImageView{0xec19000000000000ull+unsigned(index),bytes},0,0,w,h);
            canvas.unclip();
            canvas.line(x,0,x,h,{1,.965f,.88f,.93f},2);
            if(!hidden){
                canvas.circle(x,h*.5f,17,{.067f,.078f,.098f,.91f});
                canvas.text(L"↔",x-17,h*.5f-18,34,36,19,{1,.86f,.63f,1},Align::Center,true);
                for(int i=0;i<2;++i){
                    float edge=i?w-187:17.f;
                    canvas.rect(edge,18,170,35,{.04f,.06f,.09f,.87f},6);
                    canvas.text(i?L"当前版本  ·  实时":L"对照版本  ·  截图",edge,18,170,35,15,
                                i?Color{.47f,.94f,.81f,1}:Color{1,.82f,.59f,1},Align::Center,true);
                }
            }
        }
        if(hidden)return;
        auto title=std::to_wstring(index+1)+L" / "+std::to_wstring(scene->space.marks.size())+
            L"     "+wide(scene->space.marks[size_t(index)].name);
        float y=float(p.height)-58;
        canvas.rect(16,y,float(p.width)-32,44,{.025f,.055f,.075f,.91f},6);
        if(other){
            if(p.asset("fort.glb")&&p.asset("wanderer.glb")){
                if(credits){
                    canvas.rect(24,26,650,158,{.022f,.041f,.057f,.95f},8);
                    canvas.text(L"Castillo de Alhama de Murcia    /    GlobalDigitalHeritage",42,34,622,32,18,{1,.86f,.56f,1},Align::Left,true);
                    canvas.text(L"CC BY 4.0    https://creativecommons.org/licenses/by/4.0/",42,69,606,24,15,{.88f,.94f,1,1},Align::Left);
                    canvas.text(L"https://doi.org/10.5281/zenodo.21528061   ·   网格解码、裁剪与重打包",42,96,620,24,15,{.88f,.94f,1,1},Align::Left);
                    canvas.text(L"角色与动画    Quaternius   /   植被与石材    Poly Haven   ·   CC0",42,130,615,28,16,{.75f,.95f,.93f,1},Align::Left);
                }
            }
            title=wide(scene->sceneName)+L"    ·    "+title;
            canvas.text(title,31,y,420,44,16,{1,.83f,.52f,1},Align::Left,true);
            std::wstring help;
            if(split)help=L"左键拖动分界线     B 退出对照     Q / E 机位     H 隐藏     F7 返回";
            else{
                if(reference(p))help=L"B 版本对照     ";
                if(view.temporal&&!baseLight){
                    help+=noOcclusion?L"O 遮蔽关     ":L"O 遮蔽开     ";
                    help+=preview==0?L"T 场景档     ":preview==1?L"T 流畅 · 时域     ":L"T 流畅 · 空间     ";
                }
                help+=baseLight?L"L 恢复光照":L"L 基础光照";
                help+=L"     Tab 素材     Q / E 机位     I 来源     H 隐藏     F7 返回";
            }
            canvas.text(help,442,y,float(p.width)-473,44,15,{.81f,.917f,.94f,1},Align::Right,true);
            return;
        }
        canvas.text(title,31,y,240,44,16,{1,.83f,.52f,1},Align::Left,true);
        canvas.text(L"Q / E 切换     数字键直达     右键环绕     滚轮缩放     H 隐藏     F7 返回",270,y,float(p.width)-303,44,14,
                    {.81f,.917f,.94f,1},Align::Right,true);
    }
};
