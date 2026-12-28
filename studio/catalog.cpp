#include "extensions.hpp"
#include <windows.h>
#include <objbase.h>
#include <winsqlite/winsqlite3.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <stdexcept>

namespace studio {
namespace {
constexpr unsigned MiB=1024*1024;

std::string newId(){
    GUID id{};wchar_t s[40]{};
    if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,s,40))throw std::runtime_error("无法生成资源 ID");
    return utf8({s+1,36});
}

// Content fingerprint for change detection only. Identity is independent of
// file contents, so reimporting an edited file keeps all references intact.
struct Digest {
    std::uint64_t h=14695981039346656037ull;
    void add(std::string_view bytes){for(unsigned char c:bytes){h^=c;h*=1099511628211ull;}}
    std::string hex() const{
        std::string s(16,'0');
        for(int n=0;n<16;++n)s[15-n]="0123456789abcdef"[(h>>(4*n))&15];
        return s;
    }
};

std::string fingerprint(const fs::path& file,std::uintmax_t expected){
    std::ifstream in(file,std::ios::binary);
    if(!in||expected>32*MiB)return {};
    Digest digest;std::array<char,32768> buf;
    std::uintmax_t count{};
    while(in&&count<=expected){
        in.read(buf.data(),buf.size());
        count+=in.gcount();
        digest.add({buf.data(),size_t(in.gcount())});
    }
    if(!in.eof()||in.bad()||count!=expected)return {};
    return digest.hex();
}

void check(sqlite3* db,int rc){
    if(rc!=SQLITE_OK)throw std::runtime_error(db?sqlite3_errmsg(db):"无法打开资源数据库");
}
struct Stmt {
    sqlite3* db;
    sqlite3_stmt* p{};
    Stmt(sqlite3* handle,const char* sql):db(handle){check(db,sqlite3_prepare_v2(db,sql,-1,&p,nullptr));}
    ~Stmt(){sqlite3_finalize(p);}
    Stmt(const Stmt&)=delete;
    Stmt& operator=(const Stmt&)=delete;
    void bind(int i,const std::string& s){check(db,sqlite3_bind_text(p,i,s.data(),int(s.size()),SQLITE_TRANSIENT));}
    void bind(int i,sqlite3_int64 n){check(db,sqlite3_bind_int64(p,i,n));}
    bool row(){
        const int rc=sqlite3_step(p);
        if(rc==SQLITE_ROW)return true;
        check(db,rc==SQLITE_DONE?SQLITE_OK:rc);return false;
    }
    std::string str(int i){
        auto* c=sqlite3_column_text(p,i);if(!c)return {};
        return {reinterpret_cast<const char*>(c),size_t(sqlite3_column_bytes(p,i))};
    }
    void reset(){check(db,sqlite3_reset(p));}
};

void persist(AssetCatalog& cat,std::vector<CatalogEntry>& rows,bool initial){
    fs::create_directories(cat.db.parent_path());
    sqlite3* db{};
    const auto rc=sqlite3_open16(cat.db.c_str(),&db);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> owner(db,sqlite3_close);
    check(db,rc);
    sqlite3_busy_timeout(db,150);
    auto exec=[&](const char* sql){check(db,sqlite3_exec(db,sql,nullptr,nullptr,nullptr));};
    // If any write fails close() rolls the complete transaction back. Keep
    // inactive identities for files removed from and later returned to assets/.
    exec("PRAGMA trusted_schema=OFF; BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS assets("
        "path TEXT PRIMARY KEY COLLATE NOCASE,id TEXT UNIQUE NOT NULL,kind INTEGER,bytes INTEGER,"
        "fingerprint TEXT,disk_fingerprint TEXT,state INTEGER,version INTEGER,active INTEGER);"
        "CREATE TABLE IF NOT EXISTS collections(asset_id TEXT PRIMARY KEY,folder TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS refs(asset_id TEXT,scene INTEGER,object INTEGER,usage INTEGER,label TEXT);"
        "CREATE INDEX IF NOT EXISTS refs_by_asset ON refs(asset_id);"
        "CREATE INDEX IF NOT EXISTS refs_by_scene ON refs(scene,object);");
    if(initial)exec("UPDATE assets SET active=0 WHERE active=1; DELETE FROM refs;");
    Stmt get(db,"SELECT id,fingerprint,version FROM assets WHERE path=?"),
         up(db,"INSERT OR REPLACE INTO assets(path,id,kind,bytes,fingerprint,disk_fingerprint,state,version,active) "
               "VALUES(?,?,?,?,?,?,?,?,1)"),
         clear(db,"DELETE FROM refs WHERE asset_id=?"),
         add(db,"INSERT INTO refs(asset_id,scene,object,usage,label) VALUES(?,?,?,?,?)"),
         hide(db,"UPDATE assets SET active=0 WHERE id=?");
    auto unlink=[&](const std::string& id){clear.bind(1,id);clear.row();clear.reset();};
    for(auto& e:rows){
        if(!initial){
            const auto* prev=cat.find(e.name);
            if(prev&&*prev==e)continue;
        }
        const auto key="assets/"+e.name;
        get.bind(1,key);
        if(get.row()){
            e.id=get.str(0);
            auto v=sqlite3_column_int(get.p,2);
            e.version=std::clamp(v,1,1000000000)+(get.str(1)!=e.hash);
        }else e.id=newId();
        get.reset();
        up.bind(1,key);up.bind(2,e.id);up.bind(3,int(e.kind));up.bind(4,sqlite3_int64(e.bytes));
        up.bind(5,e.hash);up.bind(6,e.diskHash);up.bind(7,int(e.state));up.bind(8,e.version);
        up.row();up.reset();
        unlink(e.id);
        for(auto& link:e.links){
            add.bind(1,e.id);add.bind(2,link.scene);add.bind(3,link.object);
            add.bind(4,int(link.usage));add.bind(5,link.label);add.row();add.reset();
        }
        ++cat.writes;
    }
    std::set<std::string_view> live;
    for(auto& e:rows)live.insert(e.id);
    if(!initial)for(auto& prev:cat.entries){
        if(!live.contains(prev.id)){
            hide.bind(1,prev.id);hide.row();hide.reset();unlink(prev.id);++cat.writes;
        }
    }
    std::map<std::string,std::string> folders;
    Stmt folder(db,"SELECT asset_id,folder FROM collections JOIN assets ON asset_id=id WHERE active=1");
    while(folder.row())folders.emplace(folder.str(0),folder.str(1));
    exec("COMMIT;");
    cat.collections=std::move(folders);
}

std::optional<Kind> fileKind(const fs::path& file){
    auto ext=file.extension().wstring();
    if(!_wcsicmp(ext.c_str(),L".png"))return Kind::Image;
    if(!_wcsicmp(ext.c_str(),L".wav"))return Kind::Audio;
    if(!_wcsicmp(ext.c_str(),L".lua"))return Kind::Lua;
    if(!_wcsicmp(ext.c_str(),L".obj")||!_wcsicmp(ext.c_str(),L".glb")||!_wcsicmp(ext.c_str(),L".gltf"))return Kind::Mesh;
    return {};
}

void probe(CatalogEntry& e,const fs::path& file,const CatalogEntry* prev,AssetCatalog& cat){
    e.state=AssetHealth::Unreadable;
    auto attr=GetFileAttributesW(file.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES){
        const DWORD code=GetLastError();
        if(code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND)e.state=AssetHealth::Missing;
        return;
    }
    if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return;
    std::error_code ec;
    e.diskBytes=fs::file_size(file,ec);if(ec){e.diskBytes=0;return;}
    e.stamp=fs::last_write_time(file,ec);if(ec)return;
    if(prev&&prev->diskBytes==e.diskBytes&&prev->stamp==e.stamp&&!prev->diskHash.empty())
        e.diskHash=prev->diskHash;
    else{
        ++cat.readCount;
        e.diskHash=fingerprint(file,e.diskBytes);
    }
    if(e.diskHash.empty())return;
    if(e.index==-1){e.bytes=e.diskBytes;e.hash=e.diskHash;e.state=AssetHealth::Loose;}
    else e.state=e.diskHash==e.hash?AssetHealth::Ready:AssetHealth::Changed;
}

void indexReferences(std::vector<CatalogEntry>& rows,const Session& s){
    std::map<std::string_view,CatalogEntry*> byName;
    for(auto& e:rows)byName.emplace(e.name,&e);
    auto link=[&](const std::string& name,Usage usage,int scene,int object,const std::string& label){
        if(name.empty())return;
        auto it=byName.find(name);if(it==byName.end())return;
        it->second->links.push_back({usage,scene,object,label});
    };
    auto entity=[&](const Entity& e,int scene,const std::string& label){
        for(auto* name:{&e.script,&e.image,&e.sound})link(*name,scene?Usage::Entity:Usage::Prefab,scene,e.id,label);
    };
    for(const auto* scene:s.orderedScenes()){
        const auto label=scene->sceneName+"  /  ";
        for(const auto& e:scene->entities)entity(e,scene->sceneId,label+e.name);
        for(const auto& o:scene->space.objects)
            for(auto* key:{&o.mesh,&o.body.source,&o.albedoMap,&o.normalMap,&o.aoMap,&o.metalRoughMap,&o.emissiveMap})
                link(*key,Usage::Spatial,scene->sceneId,o.id,label+o.name);
        for(const auto& part:scene->space.prototypes){
            auto title=label+"三维母版 / "+part.name;
            for(auto* key:{&part.mesh,&part.body.source,&part.albedoMap,&part.normalMap,&part.metalRoughMap,&part.aoMap,&part.emissiveMap})
                link(*key,Usage::Prefab,scene->sceneId,part.prefab.model,title);
            for(auto& track:part.tracks)for(auto& ev:track.events)
                if(ev.kind==3)link(ev.sound,Usage::Prefab,scene->sceneId,part.prefab.model,title+" / 动画事件");
        }
        // Adventure cues are addressed by their conventional filenames in
        // expedition.cpp and quest.inl. Keep them out of "unreferenced".
        if(scene->space.adventure&&std::any_of(scene->space.objects.begin(),scene->space.objects.end(),
            [](auto& o){return o.role==Role3D::Player;}))
            for(auto* cue:{"slash.wav","impact.wav","hurt.wav","dash.wav","shatter.wav","crystal.wav","portal.wav","jump.wav"})
                link(cue,Usage::Spatial,scene->sceneId,0,label+"冒险动作音效");
        link(scene->space.frontier.canopy,Usage::Spatial,scene->sceneId,0,label+"植被树冠");
        for(const auto& actor:scene->space.objects)for(const auto& track:actor.tracks)for(const auto& ev:track.events)
            if(ev.kind==3)link(ev.sound,Usage::Spatial,scene->sceneId,actor.id,label+actor.name+" / 动画事件");
        link(scene->space.terrain.grass,Usage::Spatial,scene->sceneId,0,label+"地表");
        link(scene->space.terrain.rock,Usage::Spatial,scene->sceneId,0,label+"岩石");
        for(const auto& n:scene->graph.nodes)if(n.op==GraphOp::Sound)
            link(n.text,Usage::Graph,scene->sceneId,n.id,label+"音效节点 #"+std::to_string(n.id));
    }
    for(const auto& e:s.project.prefabs)entity(e,0,"预制体  /  "+e.name);
}

bool commitMissing(const fs::path& file,const std::string& data){
    if(data.size()>32*MiB)return false;
    std::error_code ec;fs::create_directories(file.parent_path(),ec);
    if(ec||(GetFileAttributesW(file.parent_path().c_str())&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    DWORD n{};
    const bool ok=WriteFile(h,data.data(),DWORD(data.size()),&n,nullptr)&&n==data.size();
    CloseHandle(h);if(!ok)DeleteFileW(file.c_str());
    return ok;
}

bool fresh(const AssetCatalog& cat,const Session& s,const CatalogEntry& e){
    const auto* now=cat.find(e.name);
    return !s.running&&s.document==cat.project&&now&&e==*now&&
        (e.index<0||(size_t(e.index)<s.project.assets.size()&&s.project.assets[e.index].name==e.name));
}
} // namespace

const CatalogEntry* AssetCatalog::find(std::string_view name) const{
    auto it=names.find(name);
    return it==names.end()?nullptr:&entries[it->second];
}

bool organizeAssets(AssetCatalog& cat,const std::vector<std::string>& ids,const std::string& collection){
    if(!cat.initialized||ids.empty()||collection.size()>96||collection.find_first_of("\r\n\t")!=std::string::npos)
        return false;
    try{
        std::set<std::string_view> active;
        for(auto& row:cat.entries)active.insert(row.id);
        for(auto& id:ids)if(!active.contains(id))throw std::runtime_error("选择已过期，请重新扫描");
        sqlite3* db{};auto rc=sqlite3_open16(cat.db.c_str(),&db);
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> owner(db,sqlite3_close);
        check(db,rc);sqlite3_busy_timeout(db,150);
        check(db,sqlite3_exec(db,"PRAGMA trusted_schema=OFF; BEGIN IMMEDIATE;",nullptr,nullptr,nullptr));
        Stmt update(db,collection.empty()?"DELETE FROM collections WHERE asset_id=?":
            "INSERT OR REPLACE INTO collections(asset_id,folder) VALUES(?,?)");
        auto next=cat.collections;
        for(auto& id:ids){
            update.bind(1,id);
            if(collection.empty())next.erase(id);
            else{update.bind(2,collection);next[id]=collection;}
            update.row();update.reset();
        }
        check(db,sqlite3_exec(db,"COMMIT;",nullptr,nullptr,nullptr));
        cat.collections.swap(next);cat.error.clear();return true;
    }catch(const std::exception& err){cat.error=err.what();return false;}
}

// Object edits can change dependencies without touching assets on disk.
// Rebuild the lightweight links alone, preserving file probes and fingerprints.
bool updateReferences(AssetCatalog& cat,const Session& s){
    if(cat.project!=s.document||!cat.initialized||s.assetRevision!=cat.revision||s.reloads!=cat.reloads)
        return scanCatalog(cat,s);
    cat.writes=cat.readCount=0;
    try{
        auto rows=cat.entries;
        for(auto& e:rows)e.links.clear();
        indexReferences(rows,s);
        if(rows!=cat.entries){persist(cat,rows,false);cat.entries.swap(rows);}
        return true;
    }catch(const std::exception& e){cat.error=e.what();return false;}
}

bool scanCatalog(AssetCatalog& cat,const Session& s,bool force){
    if(s.document.empty()){cat={};return false;}
    if(cat.project!=s.document){
        cat={};cat.project=s.document;
        cat.db=s.document.parent_path()/L".codex"/(s.document.stem().wstring()+L".assets.sqlite3");
    }
    cat.readCount=cat.writes=0;
    try{
        const fs::path dir=s.document.parent_path()/L"assets";
        const auto attr=GetFileAttributesW(dir.c_str());
        if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("不支持扫描链接目录");
        std::vector<CatalogEntry> rows;
        rows.reserve(s.project.assets.size());
        auto less=[](const std::wstring& left,const std::wstring& right){
            return CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        };
        std::set<std::wstring,decltype(less)> files(less);
        auto scan=[&](std::string name,Kind kind,int index){
            auto& e=rows.emplace_back();
            e.name=std::move(name);e.kind=kind;e.index=index;
            const auto* prev=cat.find(e.name);
            if(prev){e.id=prev->id;e.version=prev->version;}
            if(index>=0){
                const auto& a=s.project.assets[index];
                e.bytes=a.data.size();
                if(!force&&prev&&prev->index==index&&prev->bytes==e.bytes&&cat.revision==s.assetRevision&&
                    (kind!=Kind::Lua||cat.reloads==s.reloads))e.hash=prev->hash;
                else{Digest d;d.add(a.data);e.hash=d.hex();}
            }
            probe(e,dir/wide(e.name),force?nullptr:prev,cat);
        };
        for(const auto& a:s.project.assets){files.insert(wide(a.name));scan(a.name,a.kind,int(rows.size()));}
        // Loose files stay inert until explicitly imported. Never crawl
        // subdirectories, follow links or interpret a Lua file during a scan.
        if(attr!=INVALID_FILE_ATTRIBUTES){
            std::vector<fs::path> loose;
            for(const auto& file:fs::directory_iterator(dir)){
                if(loose.size()>=4096)break;
                auto leaf=file.path().filename();
                if(!fileKind(leaf)||!file.is_regular_file())continue;
                if(!files.contains(leaf.wstring()))loose.push_back(std::move(leaf));
            }
            std::sort(loose.begin(),loose.end());
            for(const auto& file:loose)scan(utf8(file.wstring()),*fileKind(file),-1);
        }
        indexReferences(rows,s);
        const bool initial=!cat.initialized||!fs::exists(cat.db);
        if(initial||rows!=cat.entries)persist(cat,rows,initial);
        // Fingerprints narrow the candidates. Only equal bytes count as duplicates.
        std::map<std::pair<std::string_view,std::string_view>,int> unique;
        std::vector<int> duplicate(rows.size(),-1);
        decltype(cat.names) index;
        std::uintmax_t total=0,redundant=0;
        for(size_t i=0;i<rows.size();++i){
            auto& e=rows[i];index.emplace(e.name,i);
            if(e.index<0)continue;
            total+=e.bytes;
            auto [it,first]=unique.try_emplace(std::pair<std::string_view,std::string_view>{e.hash,s.project.assets[e.index].data},int(i));
            if(!first){duplicate[it->second]=duplicate[i]=it->second;redundant+=e.bytes;}
        }
        cat.names.swap(index);cat.duplicate.swap(duplicate);cat.total=total;cat.redundant=redundant;
        cat.entries=std::move(rows);cat.revision=s.assetRevision;cat.reloads=s.reloads;
        cat.initialized=true;cat.error.clear();
        return true;
    }catch(const std::exception& err){cat.error=err.what();cat.writes=0;return false;}
}

bool restoreAsset(AssetCatalog& cat,Session& s,const CatalogEntry& entry){
    if(!fresh(cat,s,entry)||entry.index<0||entry.state!=AssetHealth::Missing)
        return s.say(L"请停止试玩并刷新资源库",true);
    const auto file=s.document.parent_path()/L"assets"/wide(entry.name);
    if(!commitMissing(file,s.project.assets[entry.index].data))
        return s.say(L"无法恢复，目录不可写或已有同名文件",true);
    scanCatalog(cat,s,true);
    return s.say(L"已从项目内存恢复  "+file.filename().wstring());
}

bool reimportAsset(AssetCatalog& cat,Session& s,const CatalogEntry& entry,const fs::path& replacement){
    if(!fresh(cat,s,entry))return s.say(L"请停止试玩并刷新资源库",true);
    auto file=s.document.parent_path()/L"assets"/wide(entry.name);
    if(entry.index<0){
        if(!replacement.empty()||!s.addResource(file))return false;
    }else{
        if(!replacement.empty()&&entry.state!=AssetHealth::Missing)
            return s.say(L"只允许修复缺失文件",true);
        std::string error;Project probeProject;
        if(!importAsset(probeProject,replacement.empty()?file:replacement,error))
            return s.say(wide(error),true);
        auto& candidate=probeProject.assets.front();
        if(candidate.kind!=entry.kind)return s.say(L"请选择相同格式的资源",true);
        auto& old=s.project.assets[entry.index];
        auto total=candidate.data.size();
        for(auto& a:s.project.assets)if(&a!=&old)total+=a.data.size();
        if(total>512*MiB)return s.say(L"资源总量超过 512 MiB",true);
        if(!replacement.empty()){
            // Keep the original logical name and all references, without
            // overwriting an existing file or modifying the replacement.
            if(entry.kind==Kind::Lua){
                Game validation;std::swap(candidate.data,old.data);
                const bool valid=validation.start(s.project,error);
                std::swap(candidate.data,old.data);
                if(!valid)return s.say(wide(error),true);
            }
            if(!commitMissing(file,candidate.data))
                return s.say(L"修复失败，原路径已存在或目录不可写",true);
        }
        if(entry.kind==Kind::Lua){
            if(!s.editScript(old.name,std::move(candidate.data),true))return false;
        }else{
            old.data=std::move(candidate.data);++s.assetRevision;s.dirty=true;
        }
        s.say(L"已更新  "+file.filename().wstring()+L"，保留原 ID 和场景引用");
    }
    scanCatalog(cat,s,true);return true;
}
} // namespace studio
