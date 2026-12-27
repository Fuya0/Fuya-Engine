// Included in the world's streaming controls, using the inspector's undo transactions.
if(field.step()<1.f)ui::TextDisabled("外域需要至少 1 m 的采样间距");
else toggle("无限地形分块",field.endless);
if(field.endless){
    integer("外域种子",field.wildSeed,0,999999);
    integer("驻留半径",field.rings,3,7);
    number("山势起伏",field.relief,.01f,.2f,1.6f);
    int across=2*field.rings+1;
    float pageSize=field.step()*32;
    ui::TextDisabled("覆盖 %.0f m   /   %d 页   /   单页 %.0f m",pageSize*across,across*across,pageSize);
    ui::TextDisabled("外域手绘   %zu / %d",field.patches.size(),WildLayer::limit);
    if(field.patches.size()&&ui::SmallButton("清空外域笔刷")){
        s.mark();
        auto old=field;field.patches={};
        if(snapSurface)for(auto& obj:m.objects)
            obj.pos.y+=field.height(obj.pos.x,obj.pos.z)-old.height(obj.pos.x,obj.pos.z);
    }
    auto fly=[&](float x,float z){
        if(!std::isfinite(x)||!std::isfinite(z))return;
        x=std::clamp(x,-1000000.f,1000000.f);z=std::clamp(z,-1000000.f,1000000.f);
        orbit.target={x,field.height(x,z)+1,z};orbit.pitch=29;orbit.distance=28;
    };
    if(ui::Button("前往玩家"))for(auto& object:m.objects)if(object.visible&&object.role==R::Player){
        fly(object.pos.x,object.pos.z);break;
    }
    ui::SameLine();if(ui::Button("地形中心"))fly(0,0);
    ui::SetNextItemWidth(-68*scale);
    ui::InputFloat2("##gotoXZ",wildGoto,"%.1f");
    ui::SetItemTooltip("输入世界坐标 X、Z，单位米");
    ui::SameLine();if(ui::Button("前往"))fly(wildGoto[0],wildGoto[1]);
    if(ui::TreeNode("外域道路   /   整平与铺装")){
        number("半宽 m",field.trailWidth,.1f,1,32);
        ui::TextDisabled("按顺序连接  ·  Y 为路面高度");
        auto& pins=field.trailPins;
        int erase=-1;
        for(int i=0;i<int(pins.size());++i){
            ui::PushID(i);
            auto& pin=pins[i];
            if(ui::SmallButton("定位"))fly(pin.x,pin.z);
            ui::SameLine();if(ui::SmallButton("移除"))erase=i;
            ui::SameLine();ui::TextDisabled("%02d",i+1);
            vec("控制点",pin,.1f,-1000000,1000000);
            pin.y=std::clamp(pin.y,-100.f,100.f);
            ui::PopID();
        }
        if(erase>=0){s.mark();pins.erase(pins.begin()+erase);}
        if(pins.size()<64&&ui::Button("在视口中心追加点",{-1,0})){
            V3 at=orbit.target;
            at.x=std::clamp(at.x,-1000000.f,1000000.f);at.z=std::clamp(at.z,-1000000.f,1000000.f);
            at.y=std::clamp(field.height(at.x,at.z),-100.f,100.f);
            s.mark();pins.push_back(at);
        }
        ui::TreePop();
    }
}
