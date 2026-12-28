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

bool adventureProject(const Project& p) {
    auto adventure=[](const Scene& s){return s.space.enabled&&s.space.adventure;};
    return adventure(p)||std::any_of(p.scenes.begin(),p.scenes.end(),adventure);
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
        auto* e=script_state::owner(project,scene,id);
        if(!e||asset!=fingerprint(e->script))return false;
        std::string blob(bytes,'\0');
        if(!in.read(blob.data(),bytes)||in.get()!='\n')return false;
        Context isolated;
        Script check(isolated);
        std::string reason;
        if(!check.validate(blob,reason)){error=e->script+": "+reason;return false;}
        if(!bank.emplace(ScriptKey{scene,id,e->script},std::move(blob)).second)return false;
    }
    return true;
}
bool stored(Role3D r){
    return r==Role3D::Player||r==Role3D::Enemy||r==Role3D::Crate||r==Role3D::Pickup||r==Role3D::Heal;
}
}
bool Game::saveSlot(const fs::path& file,std::string& error) const{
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
        out<<w.sceneId<<' '<<levelStamp(*ctx.project,*ctx.scene);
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
            for(auto& o:w.space.objects)if(stored(o.role))
                out<<o.id<<' '<<o.visible<<' '<<o.pos.x<<' '<<o.pos.y<<' '<<o.pos.z<<' '<<o.rotation.y<<'\n';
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
        fs::path pending=file;pending+=L".pending."+std::to_wstring(GetCurrentProcessId());
        std::ofstream stream(pending,std::ios::binary|std::ios::trunc);stream.imbue(std::locale::classic());
        stream<<(scriptsOnly?"FUYA-LUA-1 ":w.space.coordinates.enabled?"FUYA-SAVE-3 ":"FUYA-SAVE-2 ")<<fingerprint(text)<<'\n'<<text;stream.close();
        if(!stream||!MoveFileExW(pending.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            std::error_code ignored;
            fs::remove(pending,ignored);
            error="无法写入存档，请检查目录权限";return false;
        }
        error.clear();return true;
    }catch(const std::exception&){error="存档写入失败";return false;}
}
bool Game::loadSlot(const fs::path& file,std::string& error){
    error="存档损坏或与工程版本不符";
    try{
        std::error_code ec;
        auto size=fs::file_size(file,ec);
        if(ec){error="未找到该存档";return false;}
        if(size>slotLimit||!impl_->active)return false;
        std::ifstream stream(file,std::ios::binary);
        std::string data(size_t(size),'\0');
        if(!stream.read(data.data(),data.size()))return false;
        auto split=data.find('\n');if(split==std::string::npos)return false;
        auto body=data.substr(split+1);
        auto checksum=std::to_string(fingerprint(body));
        bool legacy=data.substr(0,split)=="FUYA-SAVE-1 "+checksum;
        bool scriptsOnly=data.substr(0,split)=="FUYA-LUA-1 "+checksum;
        bool floating=data.substr(0,split)=="FUYA-SAVE-3 "+checksum;
        if(!legacy&&!scriptsOnly&&!floating&&data.substr(0,split)!="FUYA-SAVE-2 "+checksum)return false;
        std::istringstream in(body);in.imbue(std::locale::classic());
        auto p=impl_->ctx.project;
        int scene{};unsigned stamp{};
        if(!(in>>scene>>stamp))return false;
        auto* s=p->scene(scene);if(!s||stamp!=levelStamp(*p,*s))return false;
        auto candidate=std::make_unique<Impl>();std::string reason;
        if(scriptsOnly){
            ScriptBank bank;
            if(adventureProject(*p)||!readScripts(in,*p,bank,error)||bank.empty())return false;
            in>>std::ws;if(!in.eof())return false;
            // For 2D and non-adventure 3D restore the scene from authored data
            // plus script state. No transient physics or arbitrary VM globals.
            if(!candidate->prepare(p,*s,nullptr,nullptr,reason,&bank)){error=reason;return false;}
            auto& notice=candidate->ctx.world.journal;
            notice.notice="脚本状态已恢复";notice.noticeTime=2;
            impl_=std::move(candidate);error.clear();return true;
        }
        if(!s->space.adventure||s->space.coordinates.enabled!=floating)return false;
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
                !(std::abs(o.pos.x)<(w.space.terrain.endless?1e8f:1e5f)&&std::abs(o.pos.y)<1e5f&&std::abs(o.pos.z)<(w.space.terrain.endless?1e8f:1e5f)&&std::abs(o.rotation.y)<1e7f))return false;
            if(o.id==f.player&&(!o.visible||o.pos.y<=w.space.fall||
                (floating&&std::max(std::abs(o.pos.x),std::abs(o.pos.z))>4096)))return false;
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
        impl_=std::move(candidate);error.clear();return true;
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
        j.notice=world().expedition.player?"手动存档已写入    F3 读取":"脚本状态已写入    F3 读取";
    }else j.notice=error;
    j.noticeTime=2.3f;
}
