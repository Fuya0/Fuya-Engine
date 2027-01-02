// Adventure checkpoints. Rebuild physics from authored data and validated
// dynamic poses. Save only opt-in Lua data, never a VM, D3D resource or pointer.
namespace {
unsigned fingerprint(std::string_view data){
    unsigned n=2166136261u;
    for(unsigned char v:data)n=(n^v)*16777619u;
    return n;
}
unsigned levelStamp(const Project& p,const Scene& s){
    std::ostringstream key;key.imbue(std::locale::classic());
    key<<p.title<<'/'<<s.sceneId<<'/'<<s.sceneName<<'/'<<s.goal<<'/'<<s.story.entry<<'/'<<s.story.boss;
    for(auto& q:s.story.nodes)key<<' '<<q.id<<' '<<int(q.trigger)<<' '<<q.count<<' '<<int(q.prize)<<' '<<q.next<<' '<<q.alt;
    for(auto& o:s.space.objects)key<<' '<<o.id<<' '<<int(o.role)<<' '<<o.health<<' '<<o.pos.x<<' '<<o.pos.y<<' '<<o.pos.z;
    const auto& c=s.space.coordinates;
    if(c.enabled)key<<" origin "<<std::setprecision(17)<<c.anchor.x<<' '<<c.anchor.y<<' '<<c.anchor.z<<std::setprecision(6);
    const auto& t=s.space.terrain;
    if(t.endless){
        if(t.patches.data)for(auto& [cell,v]:*t.patches.data)if(v.raised)
            key<<" grade "<<cell.first<<' '<<cell.second<<' '<<v.height;
        key<<" wild1 "<<t.wildSeed<<' '<<t.relief<<' '<<t.trailWidth;
        for(auto pnt:t.trailPins)key<<' '<<pnt.x<<' '<<pnt.y<<' '<<pnt.z;
    }
    if(s.space.frontier.enabled){
        // Frontier heights round-trip bitwise in the project. Hash the raw
        // samples instead of formatting a large grid during every autosave.
        key<<" frontier "<<s.space.frontier.seed<<' '<<t.n<<' '<<t.span<<' ';
        if(!t.heights.empty())key<<fingerprint({reinterpret_cast<const char*>(t.heights.data()),t.heights.size()*sizeof(float)});
    }else for(float h:t.heights)key<<' '<<h;
    return fingerprint(key.str());
}
constexpr size_t slotLimit=1024*1024;


// Keep the same format policy for opening and replacing progress. The
// envelope is checked without starting the saved scene or running Lua.
enum class SlotFormat { Missing, Scripts, Adventure1, Adventure2, Adventure3 };
struct SlotEnvelope {
    SlotFormat format{SlotFormat::Missing};
    std::string bytes;
    size_t payload{};
};

bool inspectSlot(const fs::path& path,SlotEnvelope& slot,std::string& error,bool allowMissing=false){
    auto attrs=GetFileAttributesW(path.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES){
        auto status=GetLastError();
        if(status==ERROR_FILE_NOT_FOUND||status==ERROR_PATH_NOT_FOUND){
            if(allowMissing)return true;
            error="未找到该存档";
        }else error="无法访问存档";
        return false;
    }
    error="存档损坏或与工程版本不符";
    if(attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return false;
    struct File {
        HANDLE value;
        ~File(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    } input{CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
    LARGE_INTEGER size{};
    if(input.value==INVALID_HANDLE_VALUE||!GetFileSizeEx(input.value,&size)||
       size.QuadPart<=0||size.QuadPart>static_cast<LONGLONG>(slotLimit))return false;
    slot.bytes.resize(size_t(size.QuadPart));
    DWORD got{};
    if(!ReadFile(input.value,slot.bytes.data(),DWORD(slot.bytes.size()),&got,nullptr)||got!=slot.bytes.size())return false;
    std::string_view data=slot.bytes;
    const auto split=data.find('\n');
    if(split==data.npos||split>64||split+1==data.size())return false;
    const auto header=data.substr(0,split);
    const auto space=header.find(' ');
    if(space==header.npos)return false;
    auto type=header.substr(0,space);
    if(type=="FUYA-LUA-1")slot.format=SlotFormat::Scripts;
    else if(type=="FUYA-SAVE-1")slot.format=SlotFormat::Adventure1;
    else if(type=="FUYA-SAVE-2")slot.format=SlotFormat::Adventure2;
    else if(type=="FUYA-SAVE-3")slot.format=SlotFormat::Adventure3;
    else{
        if(type.starts_with("FUYA-LUA-")||type.starts_with("FUYA-SAVE-"))
            error="不支持此存档版本，请使用匹配的 Fuya Engine";
        return false;
    }
    slot.payload=split+1;
    return header.substr(space+1)==std::to_string(fingerprint(data.substr(slot.payload)));
}

// Acquire the staging name with CREATE_NEW. A leftover from an interrupted
// save, a coincidental filename or a second writer can never be truncated.
bool publishSlot(const fs::path& file,std::string_view bytes,const SlotEnvelope& prior,std::string& error){
    static std::atomic<unsigned> sequence{};
    auto pending=file.parent_path()/(L".fuya-save-"+std::to_wstring(GetCurrentProcessId())+L"-"+
        std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(sequence.fetch_add(1,std::memory_order_relaxed))+L".tmp");
    auto out=CreateFileW(pending.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(out==INVALID_HANDLE_VALUE){error="无法创建临时存档";return false;}
    struct Cleanup {
        const fs::path& path;
        bool owned{true};
        ~Cleanup(){if(owned)DeleteFileW(path.c_str());}
    } cleanup{pending};
    DWORD sent{};
    const bool wrote=WriteFile(out,bytes.data(),DWORD(bytes.size()),&sent,nullptr)&&sent==bytes.size()&&FlushFileBuffers(out);
    if(!CloseHandle(out)||!wrote){error="存档写入失败，已保留旧进度";return false;}
    DWORD flags=MOVEFILE_WRITE_THROUGH;
    if(prior.format!=SlotFormat::Missing){
        SlotEnvelope current;
        if(!inspectSlot(file,current,error)||prior.bytes!=current.bytes){
            error="保存期间存档已发生变化，请重新读取";return false;
        }
        flags|=MOVEFILE_REPLACE_EXISTING;
    }
    if(!MoveFileExW(pending.c_str(),file.c_str(),flags)){error="无法写入存档，请检查目录权限";return false;}
    cleanup.owned=false;
    return true;
}

bool retainOldSlot(const fs::path& file,const SlotEnvelope& old,std::string& error){
    auto directory=file.parent_path();
    for(const auto* leaf:{L".codex",L"migrations",L"save-v1"}){
        directory/=leaf;
        fs::create_directory(directory);
        auto attrs=GetFileAttributesW(directory.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY)||(attrs&FILE_ATTRIBUTE_REPARSE_POINT)){
            error="无法创建旧版存档备份目录";return false;
        }
    }
    const auto backup=directory/file.filename();
    SlotEnvelope prior;
    if(!inspectSlot(backup,prior,error,true))return false;
    if(prior.format==SlotFormat::Missing)return publishSlot(backup,old.bytes,prior,error);
    if(prior.bytes==old.bytes)return true;
    error="同名的旧版存档备份内容不同，请另存进度";return false;
}

bool adventureProject(const Project& p) {
    auto adventure=[](const Scene& s){return s.space.enabled&&s.space.adventure;};
    return adventure(p)||std::any_of(p.scenes.begin(),p.scenes.end(),adventure);
}

// The slot may refer to another level in this project. Check the saved
// scene's identity before either restoring or replacing a slot. Reuse the
// stamp already computed for an autosave of the same (possibly large) map.
const Scene* readSlotScene(std::istream& in,SlotFormat format,const Project& project,
                           const Scene* current=nullptr,unsigned currentStamp=0){
    int id{};unsigned stamp{};
    if(!(in>>id>>stamp))return nullptr;
    auto* scene=project.scene(id);
    if(!scene||stamp!=(scene==current?currentStamp:levelStamp(project,*scene)))return nullptr;
    if(format==SlotFormat::Scripts)return adventureProject(project)?nullptr:scene;
    if(!scene->space.adventure||scene->space.coordinates.enabled!=(format==SlotFormat::Adventure3))
        return nullptr;
    return scene;
}

const char* manualSlot(const Project& p) {
    return adventureProject(p)?"manual.sav":"scripts.sav";
}

bool readScripts(std::istream& in,const Project& project,ScriptBank& bank,std::string& error) {
    std::string label;
    size_t count{},total{};
    if(!(in>>label>>count)||label!="LUA"||count>script_state::maxScripts||in.get()!='\n')return false;
    for(size_t i=0;i<count;++i) {
        int scene{},id{};unsigned asset{};size_t bytes{};
        if(!(in>>scene>>id>>asset>>bytes)||in.get()!='\n'||bytes<2||bytes>script_state::maxBlob)return false;
        total+=bytes;
        if(total>script_state::maxBytes)return false;
        auto key=resolveOwner(project,scene,id,[&](const auto& name){return asset==fingerprint(name);});
        if(key.empty())return false;
        std::string blob(bytes,'\0');
        if(!in.read(blob.data(),bytes)||in.get()!='\n')return false;
        Context isolated;
        Script check(isolated);
        std::string reason;
        if(!check.validate(blob,reason)){error=key+": "+reason;return false;}
        if(!bank.emplace(ScriptKey{scene,id,key},std::move(blob)).second)return false;
    }
    return true;
}
// Match the project's ±1,000,000 authored range. Streaming can move
// non-player objects further away horizontally, but a floating-origin
// player must remain close to the current local origin. Never publish
// a pose the loader would reject.
bool checkpointPose(const World& w,const Object3D& o){
    const auto& space=w.space;
    const auto horizontal=[&](float value){
        return space.terrain.endless?std::abs(value)<1e8f:std::abs(value)<=1e6f;
    };
    if(!horizontal(o.pos.x)||!horizontal(o.pos.z)||!(std::abs(o.pos.y)<=1e6f)||
       !(std::abs(o.rotation.y)<1e7f))return false;
    return o.id!=w.expedition.player||(o.visible&&o.pos.y>space.fall&&
        (!space.coordinates.enabled||std::max(std::abs(o.pos.x),std::abs(o.pos.z))<=4096));
}
bool stored(Role3D r){
    return r==Role3D::Player||r==Role3D::Enemy||r==Role3D::Crate||r==Role3D::Pickup||r==Role3D::Heal;
}
}
bool Game::saveSlot(const fs::path& file,std::string& error) const{
    if(impl_->runbook.active){error="请先执行完当前逻辑再存读档";return false;}
    auto& w=world();auto& f=w.expedition;auto& j=w.journal;
    if(!impl_->active||w.finishClock||w.phase!=Phase::Playing){
        error="请在游戏进行中存档";return false;
    }
    auto& ctx=impl_->ctx;
    // Reserve the adventure slot even on its title, failure and ending pages.
    const bool scriptsOnly=!adventureProject(*ctx.project);
    if(scriptsOnly&&!impl_->scripted){error="当前场景没有脚本";return false;}
    if(!scriptsOnly&&(!f.player||w.lives<=0)){error="请在可操作的冒险区域存档";return false;}
    try{
        std::ostringstream out;out.imbue(std::locale::classic());out<<std::setprecision(9);
        const auto stamp=levelStamp(*ctx.project,*ctx.scene);
        out<<w.sceneId<<' '<<stamp;
        if(scriptsOnly)out<<'\n';
        else{
            out<<' '<<w.score<<' '<<w.totalScore<<' '<<w.time<<' '<<w.totalTime
               <<' '<<f.heading<<' '<<f.pitch<<' '<<f.checkpoint<<' '<<j.node<<' '<<j.gear<<' '<<j.equipped
               <<' '<<j.choice<<' '<<j.casts<<' '<<j.completed<<' '<<j.storm<<' '<<j.ward
               <<' '<<j.initialGear<<' '<<j.initialEquipment<<' '<<j.initialChoice<<' '<<j.initialCount
               <<' '<<w.graph.counter<<' '<<w.gems<<' '<<f.shards<<'\n';
            if(w.space.coordinates.enabled)
                out<<std::setprecision(17)<<w.space.terrain.offsetX<<' '<<w.space.terrain.offsetZ<<' '<<w.space.shifts<<'\n'<<std::setprecision(9);
            for(auto& a:f.actors)out<<a.id<<' '<<a.hp<<' '<<a.yaw<<'\n';
            for(auto& o:w.space.objects)if(stored(o.role)){
                if(!checkpointPose(w,o)){error="对象位置超出存档范围，已保留旧进度";return false;}
                out<<o.id<<' '<<o.visible<<' '<<o.pos.x<<' '<<o.pos.y<<' '<<o.pos.z<<' '<<o.rotation.y<<'\n';
            }
        }
        ScriptBank bank;
        if(!impl_->collect(bank,error))return false;
        if(scriptsOnly&&bank.empty()){error="请先向 fuya.state 写入数据";return false;}
        out<<"LUA "<<bank.size()<<'\n';
        for(auto& [owner,blob]:bank){
            auto& [scene,id,name]=owner;
            out<<scene<<' '<<id<<' '<<fingerprint(name)<<' '<<blob.size()<<'\n'<<blob<<'\n';
        }
        auto text=out.str();
        if(!out||text.size()+32>slotLimit){error="存档过大，未替换旧进度";return false;}
        if(!file.parent_path().empty())fs::create_directories(file.parent_path());
        SlotEnvelope prior;
        if(!inspectSlot(file,prior,error,true))return false;
        if(prior.format!=SlotFormat::Missing){
            // Only the two leading numbers are needed. Do not construct a
            // second runtime or run any user scripts during an autosave.
            std::istringstream header(prior.bytes.substr(prior.payload,64));
            header.imbue(std::locale::classic());
            if(!readSlotScene(header,prior.format,*ctx.project,ctx.scene,stamp)){
                error="原存档与当前工程或关卡版本不匹配，请先备份并移走原存档";
                return false;
            }
        }
        if(prior.format==SlotFormat::Adventure1&&!retainOldSlot(file,prior,error))return false;
        std::string data=scriptsOnly?"FUYA-LUA-1 ":w.space.coordinates.enabled?"FUYA-SAVE-3 ":"FUYA-SAVE-2 ";
        data+=std::to_string(fingerprint(text));data+='\n';data+=text;
        if(!publishSlot(file,data,prior,error))return false;
        error.clear();return true;
    }catch(const std::exception&){error="存档写入失败";return false;}
}
bool Game::loadSlot(const fs::path& file,std::string& error){
    if(impl_->runbook.active){error="请先执行完当前逻辑再存读档";return false;}
    error="存档损坏或与工程版本不符";
    try{
        SlotEnvelope saved;
        if(!impl_->active||!inspectSlot(file,saved,error))return false;
        const bool legacy=saved.format==SlotFormat::Adventure1;
        const bool scriptsOnly=saved.format==SlotFormat::Scripts;
        const bool floating=saved.format==SlotFormat::Adventure3;
        auto body=saved.bytes.substr(saved.payload);
        std::istringstream in(body);in.imbue(std::locale::classic());
        auto p=impl_->ctx.project;
        auto* s=readSlotScene(in,saved.format,*p);
        if(!s)return false;
        auto candidate=std::make_unique<Impl>();std::string reason;
        if(scriptsOnly){
            ScriptBank bank;
            if(!readScripts(in,*p,bank,error)||bank.empty())return false;
            in>>std::ws;if(!in.eof())return false;
            // For 2D and non-adventure 3D restore the scene from authored data
            // plus script state. No transient physics or arbitrary VM globals.
            if(!candidate->prepare(p,*s,nullptr,nullptr,reason,&bank)){error=reason;return false;}
            auto& notice=candidate->ctx.world.journal;
            notice.notice="脚本状态已恢复";notice.noticeTime=2;
            impl_->shutdown();impl_=std::move(candidate);error.clear();return true;
        }
        if(!candidate->prepare(p,*s,nullptr,nullptr,reason,nullptr,true))return false;
        auto& w=candidate->ctx.world;auto& j=w.journal;auto& f=w.expedition;
        if(!f.player||!(in>>w.score>>w.totalScore>>w.time>>w.totalTime>>f.heading>>f.pitch>>f.checkpoint
           >>j.node>>j.gear>>j.equipped>>j.choice>>j.casts>>j.completed>>j.storm>>j.ward
           >>j.initialGear>>j.initialEquipment>>j.initialChoice>>j.initialCount
           >>w.graph.counter>>w.gems>>f.shards))return false;
        if(j.initialGear<0||j.initialGear>15||j.initialEquipment<0||(j.initialEquipment&~(j.initialGear&3))||
           j.initialChoice<0||j.initialChoice>2||j.initialCount<0||j.initialCount>10000000||
           w.gems<0||w.gems>1000000||f.shards<0||f.shards>1000000||std::abs(double(w.graph.counter))>1e8)return false;
        if(w.score<0||w.totalScore<w.score||w.totalScore>100000000||!(w.time>=0&&w.time<1e8f&&w.totalTime>=0&&w.totalTime<1e8f)||
           !(std::abs(f.heading)<1e7f&&std::abs(f.pitch)<90.f)||j.gear<0||j.gear>15||j.equipped<0||
           (j.equipped&~(j.gear&3))||j.casts<0||j.casts>10000000||j.choice<0||j.choice>2||j.completed<0||j.completed>10000000||
           !(j.storm>=0&&j.storm<=5&&j.ward>=0&&j.ward<=11)||(j.node&&!s->story.find(j.node)))return false;
        if(f.checkpoint&&(!w.space.find(f.checkpoint)||w.space.find(f.checkpoint)->role!=Role3D::Beacon))return false;
        j.finished=!j.node;j.lastCamp=f.checkpoint;
        if(floating){
            auto& t=w.space.terrain;
            double x{},z{};
            auto valid=[](double v){return std::abs(v)<=1.e8&&std::fmod(v,128.)==0;};
            long long shifts{};
            if(!(in>>x>>z>>shifts)||!valid(x)||!valid(z)||shifts<0||shifts>=0xffffffffLL)return false;
            w.space.shifts=static_cast<unsigned>(shifts);
            V3 delta{float(x-t.offsetX),0,float(z-t.offsetZ)};
            for(auto& a:f.actors)a.home=a.home-delta;
            t.offsetX=x;t.offsetZ=z;
        }
        for(auto& a:f.actors){
            int id{};
            if(!(in>>id>>a.hp>>a.yaw)||id!=a.id||a.hp<0||a.hp>a.maxHp||!(std::abs(a.yaw)<1e7f))return false;
            a.facing={std::sin(a.yaw*.017453293f),0,std::cos(a.yaw*.017453293f)};
            if(!a.hp)++f.kills;
        }
        if(f.actors.front().hp<=0)return false;
        for(auto& o:w.space.objects)if(stored(o.role)){
            int id{};
            if(!(in>>id>>o.visible>>o.pos.x>>o.pos.y>>o.pos.z>>o.rotation.y)||id!=o.id||
               !checkpointPose(w,o))return false;
        }
        // Snap defeated actors to the end of their death animation. Saves
        // can be triggered on the lethal hit, before the visual fade completes.
        for(auto& a:f.actors)if(a.hp==0){a.death=1;w.space.find(a.id)->visible=false;}
        ScriptBank bank;
        if(!legacy&&!readScripts(in,*p,bank,error))return false;
        in>>std::ws;if(!in.eof())return false;
        World poses;
        poses.space=std::move(w.space);
        poses.expedition=std::move(w.expedition);
        poses.journal=w.journal;
        w.space=s->space;w.expedition={};
        candidate->ctx.previousScore=w.totalScore-w.score;
        candidate->dynamics=std::make_unique<Dynamics>();
        if(!prepareExpedition(w,*s,*candidate->dynamics,&poses,reason))return false;
        w.expedition.actors.front().invulnerable=1.2f;
        w.journal.available=true;w.journal.notice="旅程已恢复";w.journal.noticeTime=2;
        // Execute project chunks only after validating all records and restoring
        // player, quest and camp globals. Commit by a single swap on success.
        if(!candidate->attachScripts(reason,&bank)){error=reason;return false;}
        impl_->shutdown();impl_=std::move(candidate);error.clear();return true;
    }catch(const std::exception&){return false;}
}
void Game::saveFolder(fs::path directory){
    saves_=std::move(directory);fileKey_=false;
    std::error_code ec;
    impl_->ctx.world.journal.available=!saves_.empty()&&fs::is_regular_file(saves_/"journey.sav",ec);
}
void Game::updateSave(bool automatic){
    auto& j=impl_->ctx.world.journal;
    j.saving=false;
    if(saves_.empty())return;
    std::string error;
    if(saveSlot(saves_/(automatic?"journey.sav":manualSlot(*impl_->ctx.project)),error)){
        if(automatic){j.available=true;return;}
        j.notice=world().expedition.player?"手动存档已写入":"脚本状态已写入";
    }else j.notice=error;
    j.noticeTime=2.3f;
}
