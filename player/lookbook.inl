// The F7 viewer uses the authored scene, never mutates the simulation, and
// owns a separate stream. Changes to the lens do not affect the save slot.
struct Lookbook {
    const Scene* scene{};
    SceneStream stream;
    Space view;
    int index{};
    bool hidden{};
    bool pick(const Project& p,int sceneId){
        auto candidate=p.scene(sceneId);
        if(!candidate||candidate->space.marks.empty()){
            candidate=&p;
            if(candidate->space.marks.empty())for(auto& level:p.scenes)
                if(!level.space.marks.empty()){candidate=&level;break;}
        }
        if(!candidate||!candidate->space.enabled||candidate->space.marks.empty())return false;
        scene=candidate;stream.reset(p);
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
    void input(Window& win){
        auto pressed=[&](int key){return win.pressed.at(size_t(key));};
        if(pressed('Q')||pressed(VK_LEFT))show(index-1);
        if(pressed('E')||pressed(VK_RIGHT))show(index+1);
        for(int i=0;i<9&&i<int(scene->space.marks.size());++i)if(pressed('1'+i)||pressed(VK_NUMPAD1+i))show(i);
        if(pressed('H'))hidden=!hidden;
        if(pressed(VK_HOME))show(index);
        auto& lens=view.camera;
        lens.yaw=std::remainder(lens.yaw+win.look.x,360.f);
        lens.pitch=std::clamp(lens.pitch+win.look.y,-88.f,88.f);
        lens.distance=std::clamp(lens.distance*std::pow(.88f,win.wheel),.36f,4096.f);
        win.wheel=0;win.look={};win.pressed.fill(false);
    }
    void draw(Canvas& canvas,const Project& p){
        auto& assets=stream.view(p,*scene,view,view.camera.target);
        canvas.spatial(assets,view,.33f);
        if(hidden)return;
        auto title=std::to_wstring(index+1)+L" / "+std::to_wstring(scene->space.marks.size())+
            L"     "+wide(scene->space.marks[size_t(index)].name);
        float y=float(p.height)-58;
        canvas.rect(16,y,float(p.width)-32,44,{.025f,.055f,.075f,.91f},6);
        canvas.text(title,31,y,240,44,16,{1,.83f,.52f,1},Align::Left,true);
        canvas.text(L"Q / E 切换     数字键直达     右键环绕     滚轮缩放     H 隐藏     F7 返回",270,y,float(p.width)-303,44,14,
                    {.81f,.917f,.94f,1},Align::Right,true);
    }
};
