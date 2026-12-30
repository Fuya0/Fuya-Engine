#include "editor.hpp"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <shlobj.h>
#include <algorithm>
#include <format>
#include <set>

namespace studio {
void focusGraphNode(int id); // graph.cpp
namespace {
namespace ui=ImGui;
constexpr ImVec4 mint{.33f,.85f,.73f,1},azure{.40f,.67f,1,1},amber{1,.75f,.40f,1},rose{1,.49f,.53f,1};
constexpr ImVec4 dim{.57f,.64f,.72f,1},violet{.73f,.61f,1,1};
constexpr ImVec4 tones[]{mint,amber,rose,azure,rose};
constexpr const char* states[]{"正常","有修改","缺失","未导入","不可读"};
std::string formatOf(const CatalogEntry& entry){
    auto dot=entry.name.rfind('.');
    std::string type=dot==std::string::npos?"":entry.name.substr(dot+1);
    for(auto& c:type)if(c>='a'&&c<='z')c=char(c-'a'+'A');
    return type;
}
constexpr ImVec4 colors[]{azure,violet,mint,amber};
void hint(const char* msg){if(ui::IsItemHovered(ImGuiHoveredFlags_DelayShort))ui::SetTooltip("%s",msg);}
// Keep adjacent actions on one line only when the full label fits.
void sameLineIfFits(float nextWidth){
    const float right=ui::GetCursorScreenPos().x+ui::GetContentRegionAvail().x;
    if(ui::GetItemRectMax().x+ui::GetStyle().ItemSpacing.x+nextWidth<=right)ui::SameLine();
}
void sameLineIfFits(const char* label){
    sameLineIfFits(ui::CalcTextSize(label).x+2*ui::GetStyle().FramePadding.x);
}
void warn(const std::string& msg){
    if(msg.empty())return;
    ui::PushStyleColor(ImGuiCol_Text,rose);ui::TextWrapped("%s",msg.c_str());ui::PopStyleColor();
}
void locate(HWND owner,const fs::path& path){
    if(auto item=ILCreateFromPathW(path.c_str())){
        const auto result=SHOpenFolderAndSelectItems(item,0,nullptr,0);
        ILFree(item);if(SUCCEEDED(result))return;
    }
    reveal(owner,path.parent_path());
}
void split(bool wide){
    if(wide){ui::SameLine();return;}
    ui::Separator();
}
void pluginEditor(App& a){
    auto& t=a.tools;
    auto& list=t.host.plugins;
    auto it=std::find_if(list.begin(),list.end(),[&](auto& p){return p.file==t.editorFile;});
    ui::BeginDisabled(it==list.end()||a.s.running);
    if(ui::Button("保存并启用")){
        if(editPlugin(*it,t.original,t.edited,t.editError)){
            t.editing=false;
            a.s.say(L"插件更新成功  "+it->file.filename().wstring());
        }
    }
    ui::EndDisabled();ui::SameLine();
    if(ui::Button("取消"))t.editing=false;
    ui::SameLine();ui::TextColored(azure,"%s",utf8(t.editorFile.filename().wstring()).c_str());
    if(it==list.end())warn("插件文件已移除，请复制内容后退出");
    warn(t.editError);
    ui::InputTextMultiline("##editor",&t.edited,{-1,std::max(140*a.scale,ui::GetContentRegionAvail().y-1)},
        ImGuiInputTextFlags_AllowTabInput);
}
void extensionInfo(App& a,Extension& ext){
    auto& t=a.tools;
    const auto file=ext.file.filename().wstring();
    ui::TextColored(azure,"%s",utf8(file).c_str());
    if(!ext.version.empty()){ui::SameLine();ui::TextDisabled("v%s",ext.version.c_str());}
    if(ext.changed){ui::SameLine();ui::TextColored(amber,"待重载");}
    ui::BeginDisabled(a.s.running);
    bool toggle=ext.enabled;
    if(ui::Checkbox("启用",&toggle)){
        if(toggle){
            if(enablePlugin(ext))a.s.say(L"已启用  "+file);
            else a.s.say(wide(ext.error),true);
        }else{disablePlugin(ext);a.s.say(L"已停用  "+file);}
    }
    hint("仅在本次编辑器会话中启用");
    sameLineIfFits("重载");ui::BeginDisabled(!ext.enabled);
    if(ui::Button("重载")){
        if(enablePlugin(ext))a.s.say(L"插件已重载  "+file);
        else a.s.say(L"沿用上一版本  "+wide(ext.error),true);
    }
    ui::EndDisabled();sameLineIfFits("编辑源码");
    if(ui::Button("编辑源码")&&readPlugin(ext,t.original,ext.error)){
        t.editing=true;t.editorFile=ext.file;t.edited=t.original;t.editError.clear();
    }
    ui::EndDisabled();
    if(!ext.description.empty())ui::TextWrapped("%s",ext.description.c_str());
    if(!ext.reloadError.empty())warn("重载失败，仍使用上次启用的版本。"+ext.reloadError);
    if(ext.error!=ext.reloadError)warn(ext.error);
    if(ext.enabled){
        if(ext.contract.api){
            std::string granted;
            for(auto& item:pluginFeatures)if(ext.contract.allows(item.access)){
                if(!granted.empty())granted+="、";
                granted+=item.label;
            }
            ui::TextWrapped("API %d   ·   %s",ext.contract.api,granted.empty()?"无场景权限":granted.c_str());
        }else ui::TextDisabled("兼容模式   ·   允许全部场景操作");
        ui::Separator();
        ui::BeginDisabled(a.s.running);
        for(int n=0;n<int(ext.commands.size());++n){
            const auto& cmd=ext.commands[n];
            ui::PushID(n);
            // Draw the text separate from the ImGui ID. Lua can supply labels
            // containing punctuation or repeated '#', never widget IDs.
            const auto pos=ui::GetCursorScreenPos();
            const float width=ui::GetContentRegionAvail().x;
            const float h=ui::GetFrameHeight()+2*a.scale;
            if(ui::Button("##execute",{width,h})){
                a.stopPreview();a.extras.clear();
                executePlugin(ext,ext.bind(ext.commandIds[n]),a.s,a.object3D);
            }
            ui::SetItemTooltip("%s\nCtrl+Z 撤销整条命令",ext.commandIds[n].c_str());
            auto* draw=ui::GetWindowDrawList();
            draw->PushClipRect(pos,{pos.x+width,pos.y+h},true);
            const float y=pos.y+h*.5f;
            draw->AddTriangleFilled({pos.x+10*a.scale,y-5*a.scale},{pos.x+10*a.scale,y+5*a.scale},
                {pos.x+17*a.scale,y},ui::GetColorU32(mint));
            draw->AddText({pos.x+26*a.scale,y-ui::GetFontSize()*.5f},ui::GetColorU32(ImGuiCol_Text),cmd.c_str());
            draw->PopClipRect();ui::PopID();
        }
        ui::EndDisabled();
        if(a.s.running)ui::TextDisabled("停止试玩后可运行命令");
    }else{
        ui::TextWrapped("仅启用来源可信的插件。");
    }
}

bool matches(const CatalogEntry& e,const ToolsState& t){
    if(t.filter==1&&(e.state==AssetHealth::Ready||e.state==AssetHealth::Loose))return false;
    if(t.filter==2&&(!e.links.empty()||e.index<0))return false;
    if(t.filter==3&&e.index>=0)return false;
    if(t.filter>=4&&t.filter<=7&&int(e.kind)!=t.filter-4)return false;
    if(t.filter==8&&(e.index<0||t.catalog.duplicate[e.index]<0))return false;
    if(t.filter==9&&t.catalog.collections.contains(e.id))return false;
    if(!t.collection.empty()){
        auto it=t.catalog.collections.find(e.id);
        if(it==t.catalog.collections.end()||it->second!=t.collection)return false;
    }
    if(t.scope&&!std::any_of(e.links.begin(),e.links.end(),[&](auto& link){return link.scene==t.scope;}))return false;
    if(t.query.empty())return true;
    auto contains=[&](std::string_view value){
        const auto lower=[](char c){return c>='A'&&c<='Z'?c+32:int(c);};
        return std::search(value.begin(),value.end(),t.query.begin(),t.query.end(),
            [&](char a,char b){return lower(a)==lower(b);})!=value.end();
    };
    if(auto it=t.catalog.collections.find(e.id);it!=t.catalog.collections.end()&&contains(it->second))return true;
    if(contains(e.name)||contains(e.id)||contains(e.hash))return true;
    for(auto& link:e.links)if(contains(link.label))return true;
    return false;
}
void catalogList(App& a){
    auto& t=a.tools;
    auto& list=t.catalog.entries;
    const float w=ui::GetContentRegionAvail().x/a.scale;
    const bool showFormat=w>310,showBytes=w>390;
    const auto flags=ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_ScrollY;
    if(!ui::BeginTable("##assets",3+showFormat+showBytes,flags))return;
    ui::TableSetupScrollFreeze(0,1);
    if(showFormat)ui::TableSetupColumn("类型",ImGuiTableColumnFlags_WidthFixed,42*a.scale);
    ui::TableSetupColumn("资源",ImGuiTableColumnFlags_WidthStretch);
    if(showBytes)ui::TableSetupColumn("大小",ImGuiTableColumnFlags_WidthFixed,74*a.scale);
    ui::TableSetupColumn("状态",ImGuiTableColumnFlags_WidthFixed,58*a.scale);
    ui::TableSetupColumn("引用",ImGuiTableColumnFlags_WidthFixed,38*a.scale);
    ui::TableHeadersRow();
    std::vector<const CatalogEntry*> rows;
    bool found=false;
    for(const auto& e:list)if(matches(e,t)){
        rows.push_back(&e);found|=e.id==t.selectedAsset;
    }
    if(t.order)std::stable_sort(rows.begin(),rows.end(),[&](auto* x,auto* y){
        if(t.order==1)return x->bytes>y->bytes;
        if(t.order==2)return x->links.size()>y->links.size();
        return x->name<y->name;
    });
    if(!found)t.selectedAsset=rows.empty()?std::string{}:rows.front()->id;
    ImGuiListClipper clip;clip.Begin(int(rows.size()));
    while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i){
        const auto& e=*rows[i];
        ui::PushID(e.id.c_str());
        ui::TableNextRow();
        if(showFormat){ui::TableNextColumn();ui::TextColored(colors[int(e.kind)],"%s",formatOf(e).c_str());}
        ui::TableNextColumn();
        if(ui::Selectable(e.name.c_str(),t.selectedAsset==e.id,ImGuiSelectableFlags_SpanAllColumns|
                          ImGuiSelectableFlags_AllowDoubleClick)){
            t.selectedAsset=e.id;
            if(ui::IsMouseDoubleClicked(0)&&e.index>=0)showProjectAsset(a,e.index);
        }
        hint(e.name.c_str());
        if(e.index>=0&&ui::BeginDragDropSource()){
            ui::SetDragDropPayload("FUYA_ASSET",&e.index,sizeof(e.index));ui::TextUnformatted(e.name.c_str());
            ui::EndDragDropSource();
        }
        if(showBytes){
            ui::TableNextColumn();
            if(e.bytes>=1024)ui::TextDisabled("%.1f K",double(e.bytes)/1024);
            else ui::TextDisabled("%llu B",static_cast<unsigned long long>(e.bytes));
        }
        ui::TableNextColumn();ui::TextColored(tones[int(e.state)],"%s",states[int(e.state)]);
        ui::TableNextColumn();ui::Text("%d",int(e.links.size()));ui::PopID();
    }
    ui::EndTable();
}

void jump(App& a,const Reference& link){
    if(link.usage==Usage::Prefab&&!link.scene){a.revealPanel(Prefabs);return;}
    if(a.s.project.sceneId!=link.scene)a.go(Op::SceneSelect,link.scene);
    if(a.s.project.sceneId!=link.scene)return;
    if(link.usage==Usage::Prefab){a.prefabFocus=link.object;a.openPrefab3D=true;return;}
    if(link.usage==Usage::Graph){focusGraphNode(link.object);a.revealPanel(GraphView);return;}
    if(link.usage==Usage::Spatial)a.select3D(link.object);
    else a.go(Op::Select,link.object);
    a.revealPanel(Properties);
}

void assetInfo(App& a,const CatalogEntry& e){
    auto& t=a.tools;
    const fs::path folder=a.s.document.parent_path()/L"assets";
    ui::TextColored(colors[int(e.kind)],"%s",formatOf(e).c_str());
    ui::SameLine();ui::TextWrapped("%s",e.name.c_str());
    ui::TextDisabled("v%d   %s   /   %llu B",e.version,e.hash.c_str(),static_cast<unsigned long long>(e.bytes));
    if(auto it=t.catalog.collections.find(e.id);it!=t.catalog.collections.end())ui::TextColored(mint,"集合   %s",it->second.c_str());
    if(e.index>=0&&t.catalog.duplicate[e.index]>=0){
        ui::TextColored(amber,"内容相同的资源");
        for(auto& row:t.catalog.entries)if(row.index>=0&&row.index!=e.index&&
            t.catalog.duplicate[row.index]==t.catalog.duplicate[e.index]){
            ui::PushID(row.index);
            if(ui::SmallButton(row.name.c_str())){
                t.collection.clear();t.filter=t.scope=0;t.query.clear();t.selectedAsset=row.id;
            }
            ui::PopID();
        }
    }
    if(e.state==AssetHealth::Changed)ui::TextColored(amber,"磁盘  %s",e.diskHash.c_str());
    if(ui::SmallButton("复制 ID")){
        ui::SetClipboardText(e.id.c_str());a.s.say(L"资源 ID 已复制到剪贴板");
    }
    hint(e.id.c_str());sameLineIfFits("定位文件");
    if(ui::SmallButton("定位文件"))locate(a.window,folder/wide(e.name));
    hint(utf8((folder/wide(e.name)).wstring()).c_str());
    if(e.index>=0){
        if(e.kind==Kind::Audio){
            sameLineIfFits("试听");
            if(ui::SmallButton("试听"))a.go(Op::PickAsset,e.index);
        }
        sameLineIfFits("预览");
        if(ui::SmallButton("预览"))previewProjectAsset(a,e.index);
        sameLineIfFits("在项目中查看");
        if(ui::SmallButton("在项目中查看"))showProjectAsset(a,e.index);
        hint("在项目面板按资源名筛选并选中此项");
    }
    ui::BeginDisabled(a.s.running);
    if(e.index>=0&&e.kind!=Kind::Lua&&e.state==AssetHealth::Ready){
        if(ui::Button("替换文件…"))replaceProjectAsset(a,e.index);
        hint("按原文件名替换所有引用，并备份旧版本");
        sameLineIfFits("恢复上一版本…");
        if(ui::Button("恢复上一版本…"))replaceProjectAsset(a,e.index,true);
    }
    if(e.state==AssetHealth::Missing){
        ui::TextColored(amber,"文件缺失或尚未保存");
        if(ui::Button("恢复文件"))restoreAsset(t.catalog,a.s,e);
        hint("用内存中的副本恢复原始文件，不覆盖现有内容。");
        sameLineIfFits("重新关联");
        if(ui::Button("重新关联")){
            auto replacement=choose(a.window,false,folder);
            if(!replacement.empty())reimportAsset(t.catalog,a.s,e,replacement);
        }
        hint("选择同格式文件复制到原路径，保留 ID 和所有引用。");
    }else if(e.state==AssetHealth::Unreadable)warn("请检查文件权限或大小");
    else{
        if(ui::Button(e.index<0?"导入项目":"重新导入"))reimportAsset(t.catalog,a.s,e);
        if(e.index>=0)hint("校验磁盘文件后替换内存版本，失败时保留原数据。");
        if(e.index>=0&&e.state==AssetHealth::Ready){
            if(e.kind==Kind::Mesh&&a.s.project.space.enabled){
                sameLineIfFits("添加到场景");
                if(ui::Button("添加到场景"))a.go(Op::Bind,e.index);
            }else if(e.kind!=Kind::Mesh&&a.s.selected()){
                sameLineIfFits("绑定到对象");
                if(ui::Button("绑定到对象"))a.go(Op::Bind,e.index);
            }
        }
    }
    ui::Separator();
    ui::TextDisabled("引用位置   %d",int(e.links.size()));
    for(int n=0;n<int(e.links.size());++n){
        const auto& link=e.links[n];ui::PushID(n);
        if(ui::Selectable(link.label.c_str()))jump(a,link);
        hint(link.label.c_str());ui::PopID();
    }
    ui::EndDisabled();
}
} // namespace

void App::refreshTools(){
    discoverPlugins(tools.host,automated?workspace/L"plugins":home/L".codex"/L"plugins");
    auto& cat=tools.catalog;
    if(cat.project!=s.document){tools.selectedAsset.clear();tools.collection.clear();tools.scope=0;tools.editCollection.clear();}
    // File-change notification handles are private to the editor thread. Large,
    // idle catalogs do not read or stat every file on each watcher tick.
    struct Watch {
        fs::path path;HANDLE handle{INVALID_HANDLE_VALUE};
        ~Watch(){if(handle!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(handle);}
        bool changed(const fs::path& folder){
            if(path!=folder||handle==INVALID_HANDLE_VALUE){
                if(handle!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(handle);
                path=folder;
                handle=FindFirstChangeNotificationW(folder.c_str(),FALSE,
                    FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_SIZE|FILE_NOTIFY_CHANGE_LAST_WRITE);
                return true;
            }
            if(WaitForSingleObject(handle,0)==WAIT_TIMEOUT)return false;
            if(!FindNextChangeNotification(handle)){FindCloseChangeNotification(handle);handle=INVALID_HANDLE_VALUE;}
            return true;
        }
    };
    static Watch watch;
    bool changed=!s.document.empty()&&watch.changed(s.document.parent_path()/L"assets");
    static bool dirty=false;
    bool wasDirty=dirty;dirty=s.dirty;
    if(changed||cat.entries.size()<256)s.watch();
    if(changed||!cat.initialized||cat.project!=s.document||cat.revision!=s.assetRevision||
       cat.reloads!=s.reloads||cat.entries.size()<256||!cat.error.empty())scanCatalog(cat,s);
    else if(s.dirty||wasDirty)updateReferences(cat,s);
}

void App::pluginsPanel(){
    auto& t=tools;auto& host=t.host;
    if(t.editing){pluginEditor(*this);return;}
    const float width=ui::GetContentRegionAvail().x;
    const bool wideLayout=width>455*scale;
    if(ui::Button("重新扫描"))discoverPlugins(host,host.root);
    sameLineIfFits("打开插件目录");if(ui::Button("打开插件目录"))reveal(window,host.root);
    hint(utf8(host.root.wstring()).c_str());
    sameLineIfFits("新建插件");ui::BeginDisabled(s.running);
    if(ui::Button("新建插件")){
        fs::path created;
        if(createPlugin(host,created)){
            t.selectedPlugin=utf8(created.filename().wstring());
            for(auto& ext:host.plugins)if(ext.file==created&&readPlugin(ext,t.original,ext.error)){
                t.editing=true;t.editorFile=created;t.edited=t.original;t.editError.clear();
                s.say(L"已创建插件模板  "+created.filename().wstring());break;
            }
        }else s.say(wide(host.error),true);
    }
    ui::EndDisabled();
    if(width>365*scale){
        const auto active=std::count_if(host.plugins.begin(),host.plugins.end(),[](auto& p){return p.enabled;});
        sameLineIfFits(9*ui::GetFontSize());ui::TextColored(mint,"%d / %d 已启用",int(active),int(host.plugins.size()));
    }
    warn(host.error);
    if(host.plugins.empty()){ui::TextWrapped("将 .lua 文件放入插件目录后重新扫描。");return;}
    const auto count=int(host.plugins.size());
    int chosen=0;
    if(std::none_of(host.plugins.begin(),host.plugins.end(),[&](auto& p){
        return utf8(p.file.filename().wstring())==t.selectedPlugin;
    }))t.selectedPlugin=utf8(host.plugins.front().file.filename().wstring());
    if(ui::BeginChild("##plugins",{wideLayout?std::clamp(width*.28f,162*scale,260*scale):-1,
        wideLayout?0:std::min(count,3)*ui::GetFrameHeightWithSpacing()+18*scale},ImGuiChildFlags_Borders)){
        for(int n=0;n<count;++n){
            auto& ext=host.plugins[n];ui::PushID(n);
            const auto name=utf8(ext.file.filename().wstring());
            const auto tint=!ext.error.empty()||!ext.reloadError.empty()?rose:ext.changed?amber:ext.enabled?mint:dim;
            const auto p=ui::GetCursorScreenPos();const float h=ui::GetFrameHeight();
            if(ui::Selectable("##item",name==t.selectedPlugin,0,{0,h}))
                t.selectedPlugin=name;
            if(t.selectedPlugin==name)chosen=n;
            auto* draw=ui::GetWindowDrawList();
            draw->AddCircleFilled({p.x+7*scale,p.y+h*.5f},4*scale,ui::GetColorU32(tint));
            draw->AddText({p.x+20*scale,p.y+(h-ui::GetFontSize())*.5f},
                ui::GetColorU32(ext.enabled?ImGuiCol_Text:ImGuiCol_TextDisabled),ext.title.c_str());
            hint(name.c_str());ui::PopID();
        }
    }
    ui::EndChild();
    split(wideLayout);
    if(ui::BeginChild("##controls",{0,wideLayout?0:std::max(250*scale,ui::GetContentRegionAvail().y-1)},ImGuiChildFlags_Borders))
        extensionInfo(*this,host.plugins[chosen]);
    ui::EndChild();
}

void App::catalogPanel(){
    auto& t=tools;auto& cat=t.catalog;
    const float width=ui::GetContentRegionAvail().x;
    if(cat.project!=s.document||!cat.initialized)scanCatalog(cat,s);
    const bool wideLayout=width>570*scale;
    ui::SetNextItemWidth(std::clamp(width*.30f,110*scale,320*scale));
    ui::InputTextWithHint("##search","名称、引用、ID",&t.query);
    sameLineIfFits(103*scale);ui::SetNextItemWidth(103*scale);
    ui::Combo("##filter",&t.filter,"全部资源\0待处理\0未引用\0未导入\0图片\0音频\0Lua\0模型\0重复内容\0未归类\0");
    sameLineIfFits("重新扫描");
    if(ui::Button("重新扫描"))scanCatalog(cat,s,true);
    hint("检查资源文件和引用是否有变化");
    sameLineIfFits("打开项目目录");if(ui::Button("打开项目目录"))reveal(window,s.document.parent_path());
    if(!cat.entries.empty()){
        sameLineIfFits("导入资源");ui::BeginDisabled(s.running);
        if(ui::Button("导入资源")){go(Op::Import);scanCatalog(cat,s);}
        ui::EndDisabled();
    }
    if(wideLayout){
        sameLineIfFits(7*ui::GetFontSize());ui::TextDisabled("共 %d 项",int(cat.entries.size()));
        ui::SetItemTooltip("%s\nSQLite  读取 %d  写入 %d",utf8(cat.db.wstring()).c_str(),cat.readCount,cat.writes);
    }
    warn(cat.error);
    if(cat.entries.empty()){
        ui::Spacing();
        ui::TextWrapped("项目中暂无资源");
        ui::BeginDisabled(s.running);
        if(ui::Button("导入资源")){go(Op::Import);scanCatalog(cat,s);}
        hint("也可以将文件放入项目的 assets 目录后重新扫描");
        ui::EndDisabled();return;
    }
    std::set<std::string> groups;
    for(auto& pair:cat.collections)groups.insert(pair.second);
    if(!groups.contains(t.collection))t.collection.clear();
    if(t.scope&&!s.project.scene(t.scope))t.scope=0;
    ui::SetNextItemWidth(108*scale);
    if(ui::BeginCombo("##folder",t.collection.empty()?"全部集合":t.collection.c_str())){
        if(ui::Selectable("全部集合",t.collection.empty()))t.collection.clear();
        for(auto& group:groups)if(ui::Selectable(group.c_str(),group==t.collection))t.collection=group;
        ui::EndCombo();
    }
    sameLineIfFits(126*scale);ui::SetNextItemWidth(126*scale);
    if(ui::BeginCombo("##scope",t.scope?s.project.scene(t.scope)->sceneName.c_str():"所有场景")){
        if(ui::Selectable("所有场景",!t.scope))t.scope=0;
        for(auto* scene:s.orderedScenes()){
            ui::PushID(scene->sceneId);
            if(ui::Selectable(scene->sceneName.c_str(),scene->sceneId==t.scope))t.scope=scene->sceneId;
            ui::PopID();
        }
        ui::EndCombo();
    }
    sameLineIfFits(96*scale);
    ui::SetNextItemWidth(96*scale);ui::Combo("##sort",&t.order,"默认顺序\0大小降序\0引用降序\0文件名\0");
    sameLineIfFits("设置集合");
    if(ui::Button("设置集合")){t.editCollection=t.collection;ui::OpenPopup("##groups");}
    size_t count=0;double used=0;
    for(auto& e:cat.entries)if(matches(e,t)){++count;used+=double(e.bytes);}
    if(ui::BeginPopup("##groups")){
        ui::SetNextItemWidth(276*scale);ui::InputTextWithHint("##name","集合名，留空则移出集合",&t.editCollection);
        hint("设置集合不会移动源文件");
        ui::BeginDisabled(t.editCollection.size()>96||count==0);
        if(ui::Button("应用到选中项")&&organizeAssets(cat,{t.selectedAsset},t.editCollection)){
            t.collection=t.editCollection;ui::CloseCurrentPopup();
        }
        ui::SameLine();
        if(ui::Button(std::format("应用到筛选结果 ({})",count).c_str())){
            std::vector<std::string> ids;
            for(auto& e:cat.entries)if(matches(e,t))ids.push_back(e.id);
            if(organizeAssets(cat,ids,t.editCollection)){t.collection=t.editCollection;ui::CloseCurrentPopup();}
        }
        ui::EndDisabled();ui::EndPopup();
    }
    sameLineIfFits(12*ui::GetFontSize());
    ui::TextDisabled("%zu 项  %.1f MB",count,used/1048576.);
    ui::SetItemTooltip("已导入 %.1f MB  重复 %.1f KB",double(cat.total)/1048576.,double(cat.redundant)/1024.);
    if(ui::BeginChild("##index",{wideLayout?width-std::clamp(width*.39f,257*scale,399*scale):0,
        wideLayout?0:147*scale}))catalogList(*this);
    ui::EndChild();
    split(wideLayout);
    if(ui::BeginChild("##detail",{0,wideLayout?0:204*scale},ImGuiChildFlags_Borders)){
        auto it=std::find_if(cat.entries.begin(),cat.entries.end(),[&](auto& e){return e.id==t.selectedAsset;});
        if(it!=cat.entries.end()){
            // Reimport can rebuild the table. Do not keep a vector reference
            // while dispatching UI actions.
            auto selected=*it;assetInfo(*this,selected);
        }else ui::TextDisabled("没有匹配的资源");
    }
    ui::EndChild();
}
} // namespace studio
