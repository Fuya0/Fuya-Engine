        if(m.adventure&&section("世界光照    Lighting Lab")){
            auto& l=m.lighting;
            toggle("启用光照系统",l.enabled);
            for(int preset=0;preset<3;++preset){
                if(preset)ui::SameLine();
                if(ui::Button(preset==0?"节能":preset==1?"标准":"高画质")){
                    s.mark();l=lightingPreset15(preset);
                }
            }
            if(l.enabled){
                ui::TextColored({.56f,.82f,1,1},"太阳阴影   /   %d px × %d",768+l.quality*256,l.cascades);
                integer("级联数",l.cascades,1,3);integer("精度",l.quality,0,2);
                number("距离 m",l.reach,1,32,320);number("过渡",l.transition,.002f,.02f,.3f);
                toggle("全局光照   /   漫反射探针",l.bounce);
                if(l.bounce){
                    integer("反弹次数",l.bounces,1,4);
                    number("间接光",l.indirect,.01f,0,3);number("天光遮蔽",l.occlusion,.01f,0,1);
                    ui::TextDisabled("24 × 12 × 24  探针   /   %d 次漫反射",l.bounces);
                    toggle("实时光线追踪   /   BVH",l.trace);
                    if(l.trace){
                        integer("每探针",l.rays,1,12);
                        number("射程 m",l.rayRange,.25f,3,48);
                        number("镜面反射",l.reflection,.01f,0,1);
                        ui::TextDisabled("每帧 %d 条探针射线   +   近景反射",24*12*24*l.rays);
                        ui::SetItemTooltip("追踪近场三角形。降低每探针射线数或将镜面反射调为 0 可节省 GPU 时间。");
                    }else if(l.bounces>1)ui::TextDisabled("从太阳可见表面采样二次传输");
                }
                toggle("体积雾   /   光束",l.shafts);
                if(l.shafts){
                    integer("采样步数",l.samples,2,16);
                    number("消光 / km",l.extinction,.1f,0,35);number("基准高",l.baseHeight,.2f,-100,200);
                    number("衰减高",l.falloff,.2f,2,120);number("前向散射",l.scatter,.01f,0,.85f);
                }
                toggle("植被风场",l.windField);
                if(l.windField){
                    number("风向 °",l.azimuth,1,-180,180);number("阵风",l.gust,.01f,0,3);
                    number("波长 m",l.wavelength,.2f,4,120);
                }
            }
        }
