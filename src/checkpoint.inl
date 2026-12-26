// Adventure checkpoints. Rebuild physics from authored data and validated
// dynamic poses. Do not serialize Lua VMs, D3D resources, or pointers.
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
    for(float h:s.space.terrain.heights)key<<' '<<h;
    return fingerprint(key.str());
}
bool stored(Role3D r){
    return r==Role3D::Player||r==Role3D::Enemy||r==Role3D::Crate||r==Role3D::Pickup||r==Role3D::Heal;
}
}
bool Game::saveSlot(const fs::path& file,std::string& error) const{
    auto& w=world();auto& f=w.expedition;auto& j=w.journal;
    if(!impl_->active||!f.player||w.finishClock||w.lives<=0||w.phase!=Phase::Playing){
        error="请在可操作的冒险区域存档";return false;
    }
    try{
        auto& ctx=impl_->ctx;
        std::ostringstream out;out.imbue(std::locale::classic());out<<std::setprecision(9);
        out<<w.sceneId<<' '<<levelStamp(*ctx.project,*ctx.scene)<<' '<<w.score<<' '<<w.totalScore<<' '<<w.time<<' '<<w.totalTime
           <<' '<<f.heading<<' '<<f.pitch<<' '<<f.checkpoint<<' '<<j.node<<' '<<j.gear<<' '<<j.equipped
           <<' '<<j.choice<<' '<<j.casts<<' '<<j.completed<<' '<<j.storm<<' '<<j.ward
           <<' '<<j.initialGear<<' '<<j.initialEquipment<<' '<<j.initialChoice<<' '<<j.initialCount
           <<' '<<w.graph.counter<<' '<<w.gems<<' '<<f.shards<<'\n';
        for(auto& a:f.actors)out<<a.id<<' '<<a.hp<<' '<<a.yaw<<'\n';
        for(auto& o:w.space.objects)if(stored(o.role))
            out<<o.id<<' '<<o.visible<<' '<<o.pos.x<<' '<<o.pos.y<<' '<<o.pos.z<<' '<<o.rotation.y<<'\n';
        auto text=out.str();
        if(!file.parent_path().empty())fs::create_directories(file.parent_path());
        fs::path pending=file;pending+=L".pending."+std::to_wstring(GetCurrentProcessId());
        std::ofstream stream(pending,std::ios::binary|std::ios::trunc);stream.imbue(std::locale::classic());
        stream<<"FUYA-SAVE-1 "<<fingerprint(text)<<'\n'<<text;stream.close();
        if(!stream||!MoveFileExW(pending.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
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
        if(size>262144||!impl_->active)return false;
        std::ifstream stream(file,std::ios::binary);
        std::string data(size_t(size),'\0');
        if(!stream.read(data.data(),data.size()))return false;
        auto split=data.find('\n');if(split==std::string::npos)return false;
        auto body=data.substr(split+1);
        if(data.substr(0,split)!="FUYA-SAVE-1 "+std::to_string(fingerprint(body)))return false;
        std::istringstream in(body);in.imbue(std::locale::classic());
        auto p=impl_->ctx.project;
        int scene{};unsigned stamp{};
        if(!(in>>scene>>stamp))return false;
        auto* s=p->scene(scene);if(!s||stamp!=levelStamp(*p,*s)||!s->space.adventure)return false;
        auto candidate=std::make_unique<Impl>();std::string reason;
        if(!candidate->prepare(p,*s,nullptr,nullptr,reason))return false;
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
                !(std::abs(o.pos.x)<1e5f&&std::abs(o.pos.y)<1e5f&&std::abs(o.pos.z)<1e5f&&std::abs(o.rotation.y)<1e7f))return false;
            if(o.id==f.player&&(!o.visible||o.pos.y<=w.space.fall))return false;
        }
        in>>std::ws;if(!in.eof())return false;
        auto restored=std::make_unique<Impl>();
        if(!restored->prepare(p,*s,nullptr,nullptr,reason))return false;
        auto& live=restored->ctx.world;
        live.space=s->space;live.expedition={};live.score=w.score;live.totalScore=w.totalScore;
        live.gems=w.gems;live.graph.counter=w.graph.counter;
        live.totalTime=w.totalTime;live.time=w.time;restored->ctx.previousScore=w.totalScore-w.score;
        restored->dynamics=std::make_unique<Dynamics>();
        if(!prepareExpedition(live,*s,*restored->dynamics,&w,reason))return false;
        live.expedition.actors.front().invulnerable=1.2f;
        live.journal.available=true;live.journal.notice="旅程已恢复";live.journal.noticeTime=2;
        impl_=std::move(restored);error.clear();return true;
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
    if(saveSlot(saves_/(automatic?"journey.sav":"manual.sav"),error)){
        if(automatic){j.available=true;return;}
        j.notice="手动存档已写入    F3 读取";
    }else j.notice=error;
    j.noticeTime=2.3f;
}
