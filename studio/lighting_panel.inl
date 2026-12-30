        if(m.adventure&&section("世界光照",false)){
            auto& l=m.lighting;
            toggle("启用世界光照",l.enabled);
            for(int preset=0;preset<3;++preset){
                if(preset)ui::SameLine();
                if(ui::Button(preset==0?"节能":preset==1?"标准":"高画质")){
                    s.mark();l=lightingPreset15(preset);
                }
                ui::SetItemTooltip("应用预设，替换当前世界光照参数");
            }
            if(l.enabled){
                ui::TextColored({.56f,.82f,1,1},"太阳阴影   /   %d px × %d",l.quality==0?640:768+l.quality*256,l.cascades);
                integer("级联数",l.cascades,1,3);integer("精度",l.quality,0,2);
                number("阴影距离 m",l.reach,1,32,320);number("级联过渡",l.transition,.002f,.02f,.3f);
                number("环境遮蔽",l.occlusion,.01f,0,1);
                ui::SetItemTooltip("控制天光遮蔽强度。开启时域抗锯齿和后处理可叠加屏幕空间遮蔽");
                toggle("全局光照",l.bounce);
                if(l.bounce){
                    integer("反弹次数",l.bounces,1,4);
                    number("间接光",l.indirect,.01f,0,3);
                    toggle("光线追踪",l.trace);
                    if(l.trace){
                        integer("每探针射线数",l.rays,1,12);
                        number("追踪距离 m",l.rayRange,.25f,3,48);
                        number("镜面反射",l.reflection,.01f,0,1);
                        ui::SetItemTooltip("设为 0 可关闭近景反射");
                    }
                }
                toggle("体积雾",l.shafts);
                if(l.shafts){
                    integer("采样步数",l.samples,2,16);
                    number("消光 / km",l.extinction,.1f,0,35);number("基准高度 m",l.baseHeight,.2f,-100,200);
                    number("衰减高度 m",l.falloff,.2f,2,120);number("前向散射",l.scatter,.01f,0,.85f);
                }
                toggle("植被风场",l.windField);
                if(l.windField){
                    number("风向 °",l.azimuth,1,-180,180);number("阵风",l.gust,.01f,0,3);
                    number("波长 m",l.wavelength,.2f,4,120);
                }
            }
        }
