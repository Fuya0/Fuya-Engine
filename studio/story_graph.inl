// Included inside namespace studio. This view and the event graph use the
// same pan, zoom and cable geometry but edit independent per-scene data.
namespace {
constexpr float questW=184, questH=96;
constexpr const char* triggers[]{"对话","收集","击败敌人","篝火","首领战","选择","抵达","释放技能"};
constexpr const char* rewards[]{"无奖励","烬辉剑","星纹甲","风雷","星盾","治疗"};
constexpr const char* instructions[]{"按 F 继续","本关总得分","本关击杀数","点燃篝火","击败指定敌人","F 主线   G 支线","进入目标 3 米内","累计施放技能"};
constexpr ImU32 questColors[]{cyan,amber,rose,IM_COL32(251,146,93,255),rose,
                               IM_COL32(193,161,255,255),mint,IM_COL32(120,215,239,255)};
using T=Trigger;
std::string questLabel(const Quest& q){
    std::string name=triggers[int(q.trigger)];
    if(q.trigger==T::Collect||q.trigger==T::Defeat||q.trigger==T::Cast)name+="  "+std::to_string(q.count);
    if(q.trigger==T::Reach)name+="  #"+std::to_string(q.count);
    return name;
}

struct StoryView : Diagram {
    Quest draft;
    int boss{};
    bool entry{};
    int lastActive{};
    std::string filter;
};

// Keep the editor and renderer on the same stable scene-local IDs. A zero
// successor is a deliberate end, including either arm of a choice.
void eraseQuest(Story& graph,int id){
    if(auto* q=graph.find(id)){
        int after=q->next==id?0:q->next;
        std::erase_if(graph.nodes,[id](auto& n){return n.id==id;});
        for(auto& n:graph.nodes){
            if(n.next==id)n.next=0;
            if(n.alt==id)n.alt=0;
        }
        if(graph.entry==id)graph.entry=after?after:(graph.nodes.empty()?0:graph.nodes.front().id);
        if(graph.nodes.empty())graph.boss=0;
    }
}

std::string checkStory(const Scene& scene){
    auto& graph=scene.story;
    if(!graph.find(graph.entry))return "请先添加任务并设置入口。";
    std::set<int> visited;
    std::vector<int> todo{graph.entry};
    int ends{},issues{};
    std::string details;
    while(!todo.empty()){
        int id=todo.back();todo.pop_back();
        if(!id){++ends;continue;}
        if(!visited.insert(id).second)continue;
        auto issue=[&](std::string message){
            if(issues++<5)details+="\n#"+std::to_string(id)+"   "+message;
        };
        auto* q=graph.find(id);
        if(!q){issue("目标节点不存在");continue;}
        if(q->trigger==T::Boss){
            auto* o=scene.space.find(graph.boss);
            if(!o||o->role!=Role3D::Enemy)issue("请选择首领");
        }
        if(q->trigger==T::Reach&&!scene.space.find(q->count))issue("请指定可抵达的对象");
        if(q->trigger==T::Camp||q->trigger==T::Defeat){
            int n=0;
            for(auto& o:scene.space.objects)
                if(o.role==(q->trigger==T::Camp?Role3D::Beacon:Role3D::Enemy))++n;
            if(!n||n<((q->trigger==T::Camp)?1:q->count))issue("场景中的目标数量不足");
        }
        todo.push_back(q->next);
        if(q->trigger==T::Choice)todo.push_back(q->alt);
    }
    if(!ends)details+="\n所有可达路径都形成回路，未找到结束出口。";
    return "入口 #"+std::to_string(graph.entry)+"    可达 "+std::to_string(visited.size())+"/"+
        std::to_string(graph.nodes.size())+"    出口 "+std::to_string(ends)+"    问题 "+std::to_string(issues)+details;
}

void questFields(StoryView& d,const Scene& scene){
    auto& q=d.draft;
    auto& graph=scene.story;
    auto had=q.trigger;
    int kind=int(q.trigger),prize=int(q.prize);
    gui::Text("任务 #%d",q.id);gui::SameLine(0,14);
    gui::BeginDisabled(graph.entry==q.id);
    gui::Checkbox("设为入口",&d.entry);
    gui::EndDisabled();
    gui::Separator();
    gui::PushItemWidth(-92.f);
    if(gui::Combo("触发条件",&kind,triggers,int(std::size(triggers)))){
        q.trigger=T(kind);
        if(q.trigger!=T::Choice)q.alt=0;
        if(q.trigger==T::Reach)q.count=0;
        else if(had==T::Reach)q.count=1;
    }
    if(q.trigger==T::Talk||q.trigger==T::Reach)gui::TextDisabled("%s",instructions[kind]);
    if(q.trigger==T::Collect||q.trigger==T::Defeat||q.trigger==T::Cast){
        const char* countLabel=q.trigger==T::Collect?"目标得分":q.trigger==T::Defeat?"击杀数量":"施放次数";
        if(gui::InputInt(countLabel,&q.count))q.count=std::clamp(q.count,0,1000000);
    }
    if(q.trigger==T::Reach||q.trigger==T::Boss){
        bool boss=q.trigger==T::Boss;
        int& id=boss?d.boss:q.count;
        const auto* object=scene.space.find(id);
        if(gui::BeginCombo(boss?"本关首领":"目标对象",object?object->name.c_str():"请选择对象")){
            if(gui::Selectable("未指定",!id))id=0;
            gui::InputTextWithHint("##objectQuery","筛选名称",&d.filter);
            for(const auto& o:scene.space.objects){
                if((boss&&o.role!=Role3D::Enemy)||o.name.find(d.filter)==std::string::npos)continue;
                gui::PushID(o.id);
                if(gui::Selectable(("#"+std::to_string(o.id)+"  "+o.name).c_str(),id==o.id))id=o.id;
                gui::PopID();
            }
            gui::EndCombo();
        }
        if(boss)gui::TextDisabled("本关所有首领战共用此目标");
    }
    gui::InputText("说话人",&q.speaker);
    gui::InputTextMultiline("内容",&q.text,{gui::CalcItemWidth(),gui::GetTextLineHeightWithSpacing()*3.f});
    if(q.speaker.size()>=48||q.text.size()>=300)gui::TextDisabled("说话人 %zu / 64    内容 %zu / 360 字节",q.speaker.size(),q.text.size());
    if(gui::Combo("完成奖励",&prize,rewards,int(std::size(rewards))))q.prize=Prize(prize);
    auto target=[&](const char* title,int& link){
        auto* n=graph.find(link);
        std::string value=n?"#"+std::to_string(link)+"   "+questLabel(*n):"结束本关剧情";
        if(gui::BeginCombo(title,value.c_str())){
            if(gui::Selectable("结束本关剧情",link==0))link=0;
            for(auto& dest:graph.nodes)if(dest.id!=q.id){
                std::string label="#"+std::to_string(dest.id)+"   "+questLabel(dest)+"   "+dest.speaker;
                if(gui::Selectable(label.c_str(),dest.id==link))link=dest.id;
            }
            gui::EndCombo();
        }
    };
    target(q.trigger==T::Choice?"F 路线":"下一任务",q.next);
    if(q.trigger==T::Choice)target("G 路线",q.alt);
    gui::PopItemWidth();
}

void storyPanel(App& app,const Scene& scene){
    auto& s=app.s;
    auto& story=scene.story;
    auto& io=gui::GetIO();
    auto scale=app.scale;
    const float available=gui::GetContentRegionAvail().x;
    static StoryView d;
    if(d.document!=s.document||d.scene!=scene.sceneId){
        d={};d.document=s.document;d.scene=scene.sceneId;d.selection=story.entry;
    }
    auto& view=d.view;
    const bool keys=app.graphFocused&&!io.WantTextInput&&!gui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup);
    int active=s.running?s.game.world().journal.node:0;
    if(active&&active!=d.lastActive)d.selection=active;
    d.lastActive=active;
    if(s.running||(!gui::IsMouseDown(0)&&!gui::IsMouseReleased(0)&&!gui::IsMouseDown(2))||
       (keys&&(gui::IsKeyPressed(ImGuiKey_Escape)||(io.KeyCtrl&&(gui::IsKeyPressed(ImGuiKey_Z)||gui::IsKeyPressed(ImGuiKey_Y))))))d.release();
    if(!story.find(d.selection))d.selection=story.entry;
    auto apply=[&](Story next){
        if(s.running||next==story)return;
        s.mark();s.project.story=std::move(next);d.result.clear();
    };
    auto erase=[&]{
        Story copy=story;eraseQuest(copy,d.selection);apply(std::move(copy));d.selection=story.entry;d.release();
    };
    auto create=[&](Quest q,ImVec2 where){
        if(story.nodes.size()>=64){s.say(L"每关最多 64 个任务",true);return;}
        Story copy=story;
        q.id=1;while(story.find(q.id))++q.id;
        q.x=std::clamp(where.x,-10000.f,10000.f);q.y=std::clamp(where.y,-10000.f,10000.f);
        q.next=q.alt=0;
        if(!copy.entry)copy.entry=q.id;
        copy.nodes.push_back(q);
        apply(std::move(copy));d.selection=q.id;d.release();
    };
    auto duplicate=[&]{
        if(auto* n=story.find(d.selection))create(*n,{n->x+12,n->y+questH+16});
    };
    auto link=[&](int from,bool second,int target){
        if(from==target||!story.find(from)||(target&&!story.find(target)))return;
        auto copy=story;
        for(auto& q:copy.nodes)if(q.id==from)(second?q.alt:q.next)=target;
        apply(std::move(copy));
    };
    const char* title="编辑剧情任务###questProperties";
    auto edit=[&]{
        if(auto* n=story.find(d.selection)){
            d.draft=*n;d.entry=story.entry==n->id;d.boss=story.boss;d.filter.clear();
            d.release();gui::OpenPopup(title);
        }
    };
    if(keys&&!s.running){
        if(gui::IsKeyPressed(ImGuiKey_Delete,false))erase();
        if(io.KeyCtrl&&gui::IsKeyPressed(ImGuiKey_D,false))duplicate();
        if(gui::IsKeyPressed(ImGuiKey_Enter,false))edit();
    }
    gui::PushStyleVar(ImGuiStyleVar_FramePadding,{7*scale,3*scale});
    bool add=false;
    if(!s.running){
        if(gui::Button("添加任务"))add=true;
        if(available>305*scale){
            gui::SameLine();gui::BeginDisabled(!d.selection);
            if(gui::Button("编辑"))edit();
            gui::EndDisabled();
        }
        graphNext("检查");
        if(gui::Button("检查")){d.result=checkStory(scene);gui::OpenPopup("report");}
        if(gui::BeginPopup("report")){
            gui::TextUnformatted(d.result.c_str());finishPopup();
        }
    }else gui::TextColored({.33f,.87f,.72f,1},active?"执行中  #%d":"无待办",active);
    graphNext("适配画布");
    if(gui::Button("适配画布")||(keys&&gui::IsKeyPressed(ImGuiKey_F,false)))view.fit=true;
    gui::SetItemTooltip("显示全部任务 (F)    滚轮缩放    拖动空白处平移\n右键添加任务    双击编辑    Ctrl+D 复制    Delete 删除\n拖动输出端口连线    Alt + 单击断开");
    if(available>417*scale){
        gui::SameLine();gui::TextDisabled("%d%%    %zu 个任务",int(view.zoom/scale*100+.5f),story.nodes.size());
        gui::SetItemTooltip("每关最多 64 个任务");
    }
    gui::PopStyleVar();
    auto size=gui::GetContentRegionAvail();
    if(size.x<48||size.y<42)return;
    const bool detail=size.x>1080*scale&&size.y>245*scale;
    if(detail)size.x-=259*scale;
    const auto top=gui::GetCursorScreenPos();
    const ImVec2 rel{io.MousePos.x-top.x,io.MousePos.y-top.y},end{top.x+size.x,top.y+size.y};
    gui::InvisibleButton("##questSurface",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle|ImGuiButtonFlags_MouseButtonRight);
    bool hover=gui::IsItemHovered();
    if(view.fit){
        // Reserve the full wire gutter when centering, including the two
        // return lanes below the last row and elbow bends at either edge.
        float gutter=std::min(12*scale,size.x*.1f);
        view.frame(story,{size.x-2*gutter,size.y},scale,questW,questH+26);
        view.origin.x+=gutter;
    }
    if(hover&&io.MouseWheel!=0)view.rescale(std::pow(1.14f,io.MouseWheel),rel,scale);
    if(hover&&gui::IsMouseClicked(2))d.pan=true;
    if(d.pan&&(gui::IsMouseDown(2)||gui::IsMouseDown(0))){
        view.origin.x+=io.MouseDelta.x;view.origin.y+=io.MouseDelta.y;view.fit=false;
    }else d.pan=false;
    auto* dl=gui::GetWindowDrawList();
    Painter p{dl,{top.x+view.origin.x,top.y+view.origin.y},view.zoom,scene.goal,d.preview};
    const float z=view.zoom;
    auto cursor=view.local(rel);
    auto at=[&](const Quest& q,float x=0,float y=0){return ImVec2{p.zero.x+(q.x+x)*z,p.zero.y+(q.y+y)*z};};
    auto out=[&](const Quest& q,bool alt){return at(q,questW,q.trigger==T::Choice?(alt?71.f:22.f):48.f);};
    auto nearPin=[&](ImVec2 v){return std::hypot(v.x-io.MousePos.x,v.y-io.MousePos.y)<std::max(7*scale,10*z);};
    int hit{},pin{};
    if(hover)for(auto it=story.nodes.rbegin();it!=story.nodes.rend();++it){
        auto& q=*it;
        if(nearPin(out(q,false)))pin=1;
        else if(q.trigger==T::Choice&&nearPin(out(q,true)))pin=2;
        if(pin||(cursor.x>=q.x-9&&cursor.y>=q.y&&cursor.x<=q.x+questW&&cursor.y<=q.y+questH)){hit=q.id;break;}
    }
    if(add||(!s.running&&hover&&gui::IsMouseClicked(1)&&!hit)){
        d.insertion=add?view.local({size.x*.5f,size.y*.5f}):cursor;
        d.insertion.x-=questW*.5f;d.insertion.y-=questH*.5f;
        if(add){
            if(auto* n=story.find(d.selection))d.insertion={n->x+230,n->y};
            for(size_t i=0;i<story.nodes.size();++i){
                auto occupied=[&](auto& q){
                    return std::abs(q.x-d.insertion.x)<questW+18&&std::abs(q.y-d.insertion.y)<questH+18;
                };
                if(!std::any_of(story.nodes.begin(),story.nodes.end(),occupied))break;
                d.insertion.y+=128;
            }
            view.fit=true;
        }
        gui::OpenPopup("newQuest");d.release();
    }
    if(!s.running&&hover&&hit&&(gui::IsMouseClicked(1)||gui::IsMouseDoubleClicked(0))){
        d.selection=hit;edit();
    }else if(hover&&gui::IsMouseClicked(0)){
        d.selection=hit;
        if(!hit)d.pan=true;
        else if(!s.running){
            if(pin){
                d.alternate=pin==2;
                if(io.KeyAlt)link(hit,d.alternate,0);
                else d.wire=hit;
            }else if(auto* n=story.find(hit)){
                d.moving=hit;d.offset={cursor.x-n->x,cursor.y-n->y};
            }
        }
    }
    if(!s.running&&d.moving&&gui::IsMouseDragging(0,2)){
        for(auto& n:s.project.story.nodes)if(n.id==d.moving){
            if(!d.moved){s.mark();d.moved=true;view.fit=false;}
            n.x=std::clamp(cursor.x-d.offset.x,-10000.f,10000.f);
            n.y=std::clamp(cursor.y-d.offset.y,-10000.f,10000.f);
        }
    }
    if(gui::IsMouseReleased(0)){
        if(d.wire&&hit)link(d.wire,d.alternate,hit);
        d.release();
    }
    if(hover&&hit){
        if(pin)gui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if(!d.wire&&!d.moving&&gui::IsItemHovered(ImGuiHoveredFlags_DelayShort))if(auto* q=story.find(hit)){
            gui::BeginTooltip();gui::PushTextWrapPos(300*scale);
            gui::Text("#%d    %s    /    %s",hit,questLabel(*q).c_str(),rewards[int(q->prize)]);
            gui::TextDisabled("%s",instructions[int(q->trigger)]);
            gui::TextUnformatted(q->text.c_str());gui::PopTextWrapPos();gui::EndTooltip();
        }
    }
    dl->PushClipRect(top,end,true);
    dl->AddRectFilled(top,end,ground,6);
    float spacing=25*z;
    while(spacing<14*scale)spacing*=2;
    for(float x=std::fmod(view.origin.x,spacing);x<size.x;x+=spacing)
        for(float y=std::fmod(view.origin.y,spacing);y<size.y;y+=spacing)
            dl->AddRectFilled({top.x+x,top.y+y},{top.x+x+1.6f,top.y+y+1.6f},IM_COL32(57,70,90,210));
    for(auto& q:story.nodes){
        for(bool alt:{false,true}){
            if(alt&&q.trigger!=T::Choice)continue;
            if(auto* dest=story.find(alt?q.alt:q.next)){
                auto a=out(q,alt),b=at(*dest,0,48);
                auto tint=q.trigger==T::Choice?(alt?amber:mint):IM_COL32(100,157,220,255);
                if(b.x>a.x)p.cable(a,b,tint,q.id==active);
                else{
                    // Use the gap between stacked cards or go below both
                    // endpoints. Offset diagonal returns from same-row ones.
                    float y;
                    if(dest->y>=q.y+questH+24)y=at(q,0,questH+12).y;
                    else if(q.y>=dest->y+questH+24)y=at(*dest,0,questH+12).y;
                    else y=std::max(at(q).y,at(*dest).y)+(questH+(std::abs(dest->y-q.y)<1?11:22))*z;
                    ImVec2 points[]{a,{a.x+14*z,a.y},{a.x+14*z,y},{b.x-14*z,y},{b.x-14*z,b.y},b};
                    dl->AddPolyline(points,6,q.id==active?mint:tint,0,std::max(1.6f,2.5f*z));
                }
            }
        }
    }
    if(d.wire)if(auto* q=story.find(d.wire))p.cable(out(*q,d.alternate),io.MousePos,ink,true);
    for(auto& q:story.nodes){
        auto a=at(q),b=at(q,questW,questH);
        if(!gui::IsRectVisible(a,b))continue;
        bool live=q.id==active,selected=q.id==d.selection,choice=q.trigger==T::Choice;
        auto tint=questColors[int(q.trigger)];
        dl->AddRectFilled(at(q,2,4),at(q,questW+2,questH+4),IM_COL32(0,0,0,84),7*z);
        dl->AddRectFilled(a,b,live?IM_COL32(21,59,55,255):panel,7*z);
        dl->AddRectFilled(a,at(q,questW,32),(tint&0xffffffu)|0x27000000u,7*z,ImDrawFlags_RoundCornersTop);
        dl->AddRect(a,b,live?mint:selected?ink:hit==q.id?tint:IM_COL32(70,87,107,255),7*z,0,(selected||live)?2.f:1.f);
        if(z>.31f){
            auto text=[&](float x,float y,float sz,ImU32 col,std::string value,float right=questW){
                // Measure at the actual draw size. ImFont returns the first
                // omitted UTF-8 code point, never a byte inside a CJK glyph.
                auto* font=gui::GetFont();
                const float px=sz*z,limit=std::max(1.f,(right-x)*z-3.f);
                const auto nl=value.find_first_of("\r\n");
                if(nl!=std::string::npos)value.resize(nl);
                if(nl!=std::string::npos||font->CalcTextSizeA(px,FLT_MAX,0,value.c_str()).x>limit){
                    constexpr char dots[]="...";
                    float room=limit-font->CalcTextSizeA(px,FLT_MAX,0,dots).x;
                    if(room<=0)return;
                    const char* stop{};
                    font->CalcTextSizeA(px,room,0,value.c_str(),nullptr,&stop);
                    value.resize(size_t(stop-value.c_str()));
                    value+=dots;
                }
                dl->AddText(font,px,at(q,x,y),col,value.c_str());
            };
            if(story.entry==q.id)dl->AddTriangleFilled(at(q,12,9),at(q,23,16),at(q,12,23),mint);
            else if(choice)dl->AddQuadFilled(at(q,17,9),at(q,24,16),at(q,17,23),at(q,10,16),tint);
            else dl->AddCircleFilled(at(q,17,16),5*z,tint);
            text(31,7,17,tint,"#"+std::to_string(q.id)+"    "+questLabel(q),choice?151.f:174.f);
            text(12,40,16,ink,q.text.empty()?instructions[int(q.trigger)]:q.text,171);
            const float right=choice?150.f:q.next?172.f:132.f;
            if(q.prize!=Prize::None)text(12,69,15,amber,"+ "+std::string(rewards[int(q.prize)]),right);
            else if(!q.speaker.empty()||(!q.text.empty()&&q.text!=instructions[int(q.trigger)]))text(12,69,15,muted,q.speaker.empty()?instructions[int(q.trigger)]:q.speaker,right);
            if(!choice&&!q.next)text(138,69,14,mint,"结束");
            if(choice){text(162,12,16,mint,"F");text(162,62,16,amber,"G");}
        }
        p.port(at(q,0,48),q.id==story.entry?mint:muted,q.id==story.entry,hit==q.id&&d.wire&&q.id!=d.wire);
        p.port(out(q,false),choice?mint:tint,q.next!=0,hit==q.id&&pin==1);
        if(choice)p.port(out(q,true),amber,q.alt!=0,hit==q.id&&pin==2);
    }
    if(story.nodes.empty()){
        const char* hint=s.running?"此关卡暂无剧情":"右键添加首个任务";
        auto sz=gui::CalcTextSize(hint);
        dl->AddText({top.x+(size.x-sz.x)*.5f,top.y+(size.y-sz.y)*.5f},muted,hint);
    }
    dl->AddRect(top,end,IM_COL32(53,66,83,255),5);dl->PopClipRect();
    if(detail){
        gui::SameLine();
        bool openEdit=false;
        if(gui::BeginChild("##questDetail",{0,size.y},ImGuiChildFlags_Borders)){
            gui::TextDisabled("任务详情");
            gui::Separator();
            if(auto* n=story.find(d.selection)){
                gui::TextColored(gui::ColorConvertU32ToFloat4(questColors[int(n->trigger)]),"#%d   %s",n->id,questLabel(*n).c_str());
                if(n->text!=instructions[int(n->trigger)])gui::TextDisabled("%s",instructions[int(n->trigger)]);
                if(!n->speaker.empty())gui::TextWrapped("%s",n->speaker.c_str());
                gui::TextWrapped("%s",n->text.c_str());
                gui::Spacing();gui::Separator();
                gui::Text("奖励    %s",rewards[int(n->prize)]);
                auto linkLabel=[](int id){return id?"#"+std::to_string(id):std::string("结束");};
                gui::Text("%s    %s",n->trigger==T::Choice?"F 路线":"后续",linkLabel(n->next).c_str());
                if(n->trigger==T::Choice)gui::Text("G 路线    %s",linkLabel(n->alt).c_str());
                if(!s.running){
                    if(gui::Button("编辑任务"))openEdit=true;
                    if(n->id!=story.entry){
                        gui::SameLine();
                        if(gui::Button("设为入口")){auto copy=story;copy.entry=n->id;apply(std::move(copy));}
                    }
                }
            }else gui::TextDisabled("点击任务查看内容");
        }
        gui::EndChild();
        if(openEdit)edit();
    }
    if(!s.running&&gui::BeginPopup("newQuest")){
        gui::TextDisabled("选择触发条件");gui::Separator();
        for(int i=0;i<int(std::size(triggers));++i){
            gui::PushStyleColor(ImGuiCol_Text,questColors[i]);
            if(gui::MenuItem(triggers[i],instructions[i])){
                Quest q;q.trigger=T(i);q.text=instructions[i];
                if(q.trigger==T::Reach)q.count=app.object3D;
                create(q,d.insertion);
            }
            gui::PopStyleColor();
        }
        finishPopup();
    }
    gui::SetNextWindowSize({std::min(462*scale,io.DisplaySize.x-10),0},ImGuiCond_Always);
    gui::SetNextWindowSizeConstraints({0,0},{io.DisplaySize.x,io.DisplaySize.y-18});
    if(gui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        if(s.running||!story.find(d.draft.id))gui::CloseCurrentPopup();
        else{
            questFields(d,scene);
            const bool invalid=d.draft.speaker.size()>64||d.draft.text.size()>360;
            gui::Separator();
            gui::BeginDisabled(invalid);
            if(gui::Button("应用",{86*scale,0})){
                auto copy=story;
                if(d.entry)copy.entry=d.draft.id;
                copy.boss=d.boss;
                for(auto& n:copy.nodes)if(n.id==d.draft.id)n=d.draft;
                apply(std::move(copy));gui::CloseCurrentPopup();
            }
            gui::EndDisabled();
            gui::SameLine();
            if(gui::Button("取消"))gui::CloseCurrentPopup();
            gui::SameLine(0,28);
            if(gui::Button("复制")){duplicate();gui::CloseCurrentPopup();}
            gui::SameLine();
            if(gui::Button("删除")){erase();gui::CloseCurrentPopup();}
            if(invalid)gui::TextColored({1,.5f,.46f,1},"请缩短超出限制的文本");
        }
        finishPopup();
    }
}
} // namespace
