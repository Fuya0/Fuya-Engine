#include "extensions.hpp"
#include "fuya/gltf.hpp"
#include <windows.h>
#include <objbase.h>
#include <cwctype>
#include <charconv>
#include <atomic>
#include <limits>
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
    if(!_wcsicmp(ext.c_str(),L".png")||!_wcsicmp(ext.c_str(),L".jpg")||!_wcsicmp(ext.c_str(),L".jpeg")||
       !_wcsicmp(ext.c_str(),L".bmp")||!_wcsicmp(ext.c_str(),L".tif")||!_wcsicmp(ext.c_str(),L".tiff"))return Kind::Image;
    if(!_wcsicmp(ext.c_str(),L".wav")||!_wcsicmp(ext.c_str(),L".mp3"))return Kind::Audio;
    if(!_wcsicmp(ext.c_str(),L".lua"))return Kind::Lua;
    if(!_wcsicmp(ext.c_str(),L".obj")||!_wcsicmp(ext.c_str(),L".glb")||!_wcsicmp(ext.c_str(),L".gltf")||
       !_wcsicmp(ext.c_str(),L".fbx"))return Kind::Mesh;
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
    auto components=[&](const auto& owner,Usage usage,int scene,int object,const std::string& label){
        visitComponentAssets(owner.behaviors,[&](const auto& key,size_t slot,int node,std::string_view function){
            link(key,usage,scene,object,label+componentUsage(slot,node,function));
        });
    };
    auto entity=[&](const Entity& e,int scene,const std::string& label){
        const auto usage=scene?Usage::Entity:Usage::Prefab;
        for(auto* name:{&e.script,&e.image,&e.sound})link(*name,usage,scene,e.id,label);
        components(e,usage,scene,e.id,label);
    };
    for(const auto* scene:s.orderedScenes()){
        const auto label=scene->sceneName+"  /  ";
        for(const auto& e:scene->entities)entity(e,scene->sceneId,label+e.name);
        for(const auto& o:scene->space.objects){
            for(auto* key:{&o.mesh,&o.body.source,&o.albedoMap,&o.normalMap,&o.aoMap,&o.metalRoughMap,&o.emissiveMap})
                link(*key,Usage::Spatial,scene->sceneId,o.id,label+o.name);
            components(o,Usage::Spatial,scene->sceneId,o.id,label+o.name);
        }
        for(const auto& part:scene->space.prototypes){
            auto title=label+"三维母版 / "+part.name;
            for(auto* key:{&part.mesh,&part.body.source,&part.albedoMap,&part.normalMap,&part.metalRoughMap,&part.aoMap,&part.emissiveMap})
                link(*key,Usage::Prefab,scene->sceneId,part.prefab.model,title);
            components(part,Usage::Prefab,scene->sceneId,part.prefab.model,title);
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
    const bool ok=WriteFile(h,data.data(),DWORD(data.size()),&n,nullptr)&&n==data.size()&&FlushFileBuffers(h);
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
        if(candidate.kind!=entry.kind||(entry.kind==Kind::Mesh&&gltfName(candidate.name)!=gltfName(entry.name)))
            return s.say(L"请选择相同格式的资源",true);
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
            candidate.name=old.name;old=std::move(candidate);++s.assetRevision;s.dirty=true;
        }
        s.say(L"已更新  "+file.filename().wstring()+L"，保留原 ID 和场景引用");
    }
    scanCatalog(cat,s,true);return true;
}

namespace {
fs::path versionFolder(const AssetCatalog& cat,const CatalogEntry& entry,bool create){
    // ID comes from a local SQLite index. Never interpret it as an arbitrary path.
    if(!cat.initialized||entry.id.size()!=36||
        entry.id.find_first_not_of("0123456789abcdefABCDEF-")!=std::string::npos)return {};
    auto dir=cat.project.parent_path();
    for(const auto& part:{std::wstring(L".codex"),std::wstring(L"asset-history"),wide(entry.id)}){
        dir/=part;
        if(create)fs::create_directory(dir);
        const auto attr=GetFileAttributesW(dir.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_DIRECTORY)||(attr&FILE_ATTRIBUTE_REPARSE_POINT))return {};
    }
    return dir;
}
bool unchanged(const fs::path& file,const std::string& bytes){
    const auto attributes=GetFileAttributesW(file.c_str())|GetFileAttributesW(file.parent_path().c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    std::ifstream in(file,std::ios::binary);
    std::array<char,32768> block;
    for(size_t pos=0;pos<bytes.size();pos+=block.size()){
        auto n=std::min(block.size(),bytes.size()-pos);
        if(!in.read(block.data(),n)||bytes.compare(pos,n,block.data(),n)!=0)return false;
    }
    return in.peek()==std::char_traits<char>::eof()&&!in.bad();
}
}
fs::path previousAsset(const AssetCatalog& cat,const CatalogEntry& entry){
    fs::path result;
    try{
        auto dir=versionFolder(cat,entry,false);
        if(dir.empty())return {};
        fs::file_time_type latest=fs::file_time_type::min();
        auto ext=fs::path(wide(entry.name)).extension();
        for(const auto& file:fs::directory_iterator(dir)){
            if(file.path().extension()!=ext||!file.is_regular_file()||
               (GetFileAttributesW(file.path().c_str())&FILE_ATTRIBUTE_REPARSE_POINT))continue;
            auto stamp=file.last_write_time();
            if(stamp>latest){latest=stamp;result=file.path();}
        }
    }catch(const std::exception&){return {};}
    return result;
}

namespace {
bool applyReplacement(AssetCatalog& cat,Session& s,const CatalogEntry& entry,const fs::path& source){
    if(!fresh(cat,s,entry)||entry.index<0)
        return s.say(L"请停止运行并刷新资源库",true);
    if(entry.kind==Kind::Lua)return s.say(L"请在脚本编辑器中修改脚本",true);
    if(entry.state!=AssetHealth::Ready&&entry.state!=AssetHealth::Missing)
        return s.say(L"项目中的文件有外部更改，请先在资源库中重新导入",true);
    try{
        Project probe;std::string error;
        if(!importAsset(probe,source,error))return s.say(wide(error),true);
        auto& next=probe.assets.front();
        if(next.kind!=entry.kind||(next.kind==Kind::Mesh&&gltfName(next.name)!=gltfName(entry.name)))
            return s.say(L"格式不兼容，模型须在 OBJ 或 glTF 各自的类型内替换",true);
        auto& old=s.project.assets[entry.index];
        size_t bytes=next.data.size();
        for(auto& a:s.project.assets)if(&a!=&old)bytes+=a.data.size();
        if(bytes>512*MiB)return s.say(L"替换后资源总量超过 512 MiB",true);
        if(old.data==next.data)return s.say(L"文件内容相同，无需替换");
        next.name=old.name;
        auto name=wide(old.name);
        const auto file=s.document.parent_path()/L"assets"/name;
        if(entry.state==AssetHealth::Ready&&!unchanged(file,old.data))
            return s.say(L"磁盘文件已变更，已取消替换",true);
        auto history=versionFolder(cat,entry,true);
        if(history.empty())return s.say(L"无法创建资源备份目录",true);
        auto token=wide(newId());
        auto backup=history/(token+file.extension().wstring());
        if(!commitMissing(backup,old.data))return s.say(L"无法备份原资源，已取消替换",true);
        if(entry.state==AssetHealth::Ready){
            auto stage=history/(token+L".tmp");
            if(!commitMissing(stage,next.data))return s.say(L"无法写入新资源，原文件保持不变",true);
            if(!unchanged(file,old.data)||!MoveFileExW(stage.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
                DeleteFileW(stage.c_str());
                return s.say(L"原文件已更改或被占用，请刷新后重试",true);
            }
        }else if(!commitMissing(file,next.data)){
            return s.say(L"目标路径已有同名文件或不可写，已取消替换",true);
        }
        old=std::move(next);++s.assetRevision;s.dirty=true;s.exported.clear();
        return s.say(L"已替换  "+name+L"  ·  原版本已备份");
    }catch(const std::exception& e){return s.say(wide(e.what()),true);}
}

}

bool replaceAsset(AssetCatalog& cat,Session& s,const CatalogEntry& entry,const fs::path& source){
    if(cat.revision!=s.assetRevision)return s.say(L"请刷新资源库",true);
    if(!applyReplacement(cat,s,entry,source))return false;
    if(!scanCatalog(cat,s))return s.say(L"已替换，资源库需要重新扫描",true);
    return true;
}

std::vector<Replacement> replaceByName(AssetCatalog& cat,Session& s,const std::vector<std::string>& selected,
                                       const std::vector<fs::path>& sources){
    std::vector<Replacement> report;
    if(s.running||sources.empty()||!scanCatalog(cat,s))return report;
    auto less=[](const std::wstring& a,const std::wstring& b){
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    };
    std::map<std::wstring,const CatalogEntry*,decltype(less)> targets(less);
    std::map<std::wstring,size_t,decltype(less)> counts(less);
    for(const auto& name:selected)if(auto* item=cat.find(name);item&&item->index>=0&&item->kind!=Kind::Lua)
        targets.emplace(wide(name),item);
    for(const auto& path:sources)++counts[importedAssetName(path).wstring()];
    // Resolve names against the immutable selection once. Commit independently
    // per file, then rebuild the SQLite index only once for the whole batch.
    for(const auto& path:sources){
        auto& row=report.emplace_back();row.file=path;
        auto name=importedAssetName(path).wstring();
        auto found=targets.find(name);
        if(found==targets.end()){row.message="未选中同名资源";continue;}
        row.target=found->second->name;
        if(counts[name]!=1){row.message="多个来源对应同一文件";continue;}
        auto revision=s.assetRevision;
        row.changed=applyReplacement(cat,s,*found->second,path)&&revision!=s.assetRevision;
        row.message=row.changed?row.target:utf8(s.message);
    }
    if(!scanCatalog(cat,s))s.say(L"请重新扫描资源库",true);
    return report;
}

namespace recovery {
namespace {
// The OS releases this cross-process lease even if the writer is killed.
// Unpublished data and editor processes never share a staging directory.
struct Lease {
    HANDLE file;
    explicit Lease(const fs::path& root){
        if(!ordinaryRoot(root))throw std::runtime_error("无法访问恢复目录");
        file=CreateFileW((root/L".write.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(file==INVALID_HANDLE_VALUE)throw std::runtime_error("自动备份目录忙，请稍后重试");
    }
    static bool ordinaryRoot(const fs::path& root){
        for(const auto& path:{root.parent_path(),root}){
            DWORD attr=GetFileAttributesW(path.c_str());
            if(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_DIRECTORY)||(attr&FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
        }
        return true;
    }
    Lease(const Lease&)=delete;
    Lease& operator=(const Lease&)=delete;
    ~Lease(){CloseHandle(file);}
};
const std::string& writer(){
    static const std::string value=newId();
    return value;
}
struct Generation {
    Entry info;
    std::string digest;
};
bool ordinary(const fs::path& path,bool directory){
    const auto attr=GetFileAttributesW(path.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES&&!(attr&FILE_ATTRIBUTE_REPARSE_POINT)&&
        bool(attr&FILE_ATTRIBUTE_DIRECTORY)==directory;
}
bool sameDocument(const fs::path& a,const fs::path& b){
    return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
}
bool validDocument(const fs::path& file){
    return file.is_absolute()&&file.native().find(L'\0')==std::wstring::npos&&
        !_wcsicmp(file.extension().c_str(),L".fuya")&&file.lexically_normal()==file;
}
using Signatures=std::map<std::string,std::string>;
std::string bindAssets(const std::string& manifest,const Signatures& assets){
    Digest d;d.add(manifest);
    for(auto& [name,digest]:assets){
        d.add(std::to_string(name.size()));d.add(":");d.add(name);d.add(digest);
    }
    return d.hex();
}
std::string checksum(const fs::path& file,const Project& project,bool legacy=false){
    auto manifest=fingerprint(file,fs::file_size(file));
    if(manifest.empty())throw std::runtime_error("无法校验备份文件");
    if(legacy){
        Digest d;d.add(manifest);
        for(auto& a:project.assets){
            d.add(std::to_string(a.data.size()));d.add(":");d.add(a.data);
        }
        return d.hex();
    }
    Signatures expected;
    for(auto& asset:project.assets){
        Digest d;d.add(asset.data);
        expected.emplace(asset.name,d.hex());
    }
    return bindAssets(manifest,expected);
}
// The writer already owns an immutable project copy. Read back both new
// and retained generations with fingerprint's 32 KiB buffer instead of
// creating a third copy of up to 512 MiB of assets just to verify bytes.
bool intact(const Generation& row){
    if(!ordinary(row.info.snapshot,false))return false;
    const auto manifest=fingerprint(row.info.snapshot,fs::file_size(row.info.snapshot));
    if(manifest.empty())return false;
    Signatures actual;
    const auto assets=row.info.snapshot.parent_path()/L"assets";
    if(fs::exists(assets)){
        if(!ordinary(assets,true))return false;
        std::uintmax_t budget=512*MiB;
        for(const auto& item:fs::directory_iterator(assets)){
            auto& path=item.path();
            if(!ordinary(path,false)||actual.size()>=4096)return false;
            auto bytes=fs::file_size(path);
            if(bytes>budget)return false;
            budget-=bytes;
            const auto digest=fingerprint(path,bytes);
            if(digest.empty())return false;
            actual.emplace(utf8(path.filename().wstring()),digest);
        }
    }
    return row.digest==bindAssets(manifest,actual);
}
bool guid(std::wstring_view id){
    if(id.size()!=36)return false;
    for(size_t i=0;i<id.size();++i){
        if(i==8||i==13||i==18||i==23){if(id[i]!=L'-')return false;}
        else if(!std::iswxdigit(id[i]))return false;
    }
    return true;
}
std::string markerData(const fs::path& source,const std::string& title,const std::string& digest,
                       std::uint64_t sequence,const std::string& id){
    // Bind the metadata (including workspace generation name) to the
    // payload checksum so a damaged path cannot redirect a recovery.
    const std::string payload=digest+writer()+std::to_string(sequence)+'\n'+utf8(source.native())+'\0'+title;
    Digest d;d.add(id);d.add(payload);
    return "FYRC2\n"+d.hex()+payload;
}
std::optional<Generation> inspect(const fs::path& folder,bool staged=false){
    auto id=folder.filename().wstring();
    if(staged&&id.starts_with(L".partial-"))id.erase(0,9);
    if(!guid(id)||!ordinary(folder,true))return {};
    const auto marker=folder/L"origin.dat";
    if(!ordinary(marker,false))return {};
    std::error_code ec;
    auto size=fs::file_size(marker,ec);
    if(ec||size<24||size>192*1024)return {};
    std::string bytes(size_t(size),'\0');
    std::ifstream in(marker,std::ios::binary);
    if(!in.read(bytes.data(),std::streamsize(size)))return {};
    std::string digest,branch;
    std::uint64_t sequence=0;
    size_t start=22;
    if(bytes.starts_with("FYRC2\n")){
        if(bytes.size()<78)return {};
        Digest d;d.add(utf8(id));d.add(std::string_view(bytes).substr(22));
        if(d.hex()!=bytes.substr(6,16))return {};
        digest=bytes.substr(22,16);
        branch=bytes.substr(38,36);
        auto eol=bytes.find('\n',74);
        if(!guid(wide(branch))||eol==bytes.npos)return {};
        auto [end,code]=std::from_chars(bytes.data()+74,bytes.data()+eol,sequence);
        if(code!=std::errc{}||end!=bytes.data()+eol||!sequence)return {};
        start=eol+1;
    }else if(bytes.starts_with("FYRC1\n"))digest=bytes.substr(6,16);
    else return {};
    const auto end=bytes.find('\0',start);
    if(end==bytes.npos||bytes.find('\0',end+1)!=bytes.npos)return {};
    auto document=fs::path(wide(std::string_view(bytes).substr(start,end-start)));
    auto title=bytes.substr(end+1);
    auto time=fs::last_write_time(marker,ec);
    if(ec||!validDocument(document))return {};
    if(wide(title).empty())title=utf8(document.stem().native());
    return Generation{{document,folder/L"snapshot.fuya",std::move(title),time,std::move(branch),sequence},digest};
}
bool verified(const Generation& row,Project& project,std::string& error){
    if(!ordinary(row.info.snapshot,false)||!loadProject(project,row.info.snapshot,error))return false;
    try{
        if(checksum(row.info.snapshot,project,!row.info.sequence)==row.digest)return true;
    }catch(const std::exception&){}
    error="备份校验失败";
    return false;
}
std::vector<Generation> generations(const fs::path& workspace){
    std::vector<Generation> rows;
    const auto root=workspace/L"recovery";
    if(workspace.empty()||!ordinary(workspace,true)||!ordinary(root,true))return rows;
    for(auto& dir:fs::directory_iterator(root,fs::directory_options::skip_permission_denied))
        if(auto row=inspect(dir.path()))rows.push_back(std::move(*row));
    std::sort(rows.begin(),rows.end(),[](const Generation& a,const Generation& b){
        if(a.info.sequence!=b.info.sequence)return a.info.sequence>b.info.sequence;
        if(a.info.time!=b.info.time)return a.info.time>b.info.time;
        return a.info.snapshot>b.info.snapshot;
    });
    return rows;
}
// Only a stage bearing our exact claim can be scavenged. A stage may
// contain the temporary files created by saveProject during a power loss.
// Validate the entire layout before deleting anything, even on a retry.
bool stagingFile(const fs::path& path){
    const auto f=path.filename().wstring();
    return f.size()==48&&f.starts_with(L".fuya-{")&&f.ends_with(L"}.tmp")&&
           guid(std::wstring_view(f).substr(7,36));
}
bool eraseCopy(const fs::path& dir,const fs::path& leaf=L"snapshot.fuya",bool stage=false){
    if(!ordinary(dir,true))return false;
    const auto assets=dir/L"assets";
    std::vector<fs::path> loose,files;
    for(auto& item:fs::directory_iterator(dir)){
        const auto& path=item.path();
        if(path==assets&&ordinary(assets,true))continue;
        if(!ordinary(path,false))return false;
        if(path==dir/leaf||path==dir/L"origin.dat"||path==dir/L".claim")continue;
        if(!stage||!stagingFile(path))return false;
        loose.push_back(path);
    }
    if(ordinary(assets,true)){
        for(auto& item:fs::directory_iterator(assets)){
            const auto& path=item.path();
            if(!ordinary(path,false)||(!fileKind(path)&&(!stage||!stagingFile(path))))return false;
            files.push_back(path);
        }
        for(const auto& file:files)if(!fs::remove(file))return false;
        if(!fs::remove(assets))return false;
    }
    for(const auto& path:loose)if(!fs::remove(path))return false;
    fs::remove(dir/leaf);fs::remove(dir/L"origin.dat");fs::remove(dir/L".claim");
    return fs::remove(dir);
}

std::string claim(const std::wstring& id,const fs::path& leaf){
    return "FYRS1\n"+utf8(id)+'\n'+utf8(leaf.native());
}
void collectStages(const fs::path& root){
    std::error_code ec;
    fs::directory_iterator it(root,fs::directory_options::skip_permission_denied,ec);
    while(!ec&&it!=fs::directory_iterator()){
        auto path=it->path();
        it.increment(ec);
        try{
            auto name=path.filename().wstring();
            if(!name.starts_with(L".partial-")||!guid(name.substr(9))||!ordinary(path,true))continue;
            auto token=path/L".claim";
            if(!ordinary(token,false)||fs::file_size(token)>4096)continue;
            auto data=readScript(token);
            if(data.size()<=43)continue;
            const auto leaf=fs::path(wide(std::string_view(data).substr(43)));
            if(leaf!=leaf.filename()||leaf.native().find_first_of(L":/\\")!=std::wstring::npos||
                leaf.native().find(L'\0')!=std::wstring::npos||_wcsicmp(leaf.extension().c_str(),L".fuya")||
                claim(name.substr(9),leaf)!=data)continue;
            eraseCopy(path,leaf,true);
        }catch(const std::exception&){/* Leave unreadable files untouched. */}
    }
}
// Hold the lease throughout staging, publication and cleanup. When a process
// dies the lock closes and the next writer may safely reclaim pending bytes.
struct Stage {
    const std::wstring id=wide(newId());
    fs::path temp,target,leaf;
    bool published{};
    Stage(const fs::path& root,const fs::path& name,const Project& p):
        temp(root/(L".partial-"+id)),target(root/id),leaf(name){
        if(leaf!=leaf.filename()||leaf.native().find_first_of(L":/\\")!=std::wstring::npos||
           leaf.native().find(L'\0')!=std::wstring::npos||_wcsicmp(leaf.extension().c_str(),L".fuya"))
            throw std::runtime_error("无效的恢复文件名");
        collectStages(root);
        auto available=fs::space(root).available;
        for(auto& a:p.assets){
            if(a.data.size()>available)throw std::runtime_error("备份所在磁盘空间不足");
            available-=a.data.size();
        }
        const auto data=claim(id,leaf);
        const auto token=temp/L".claim";
        if(!fs::create_directory(temp))throw std::runtime_error("无法创建备份目录");
        if(!commitMissing(token,data)){
            std::error_code ec;fs::remove(temp,ec);
            throw std::runtime_error("无法写入备份目录");
        }
    }
    Stage(const Stage&)=delete;
    Stage& operator=(const Stage&)=delete;
    ~Stage(){
        if(!published)try{eraseCopy(temp,leaf,true);}catch(const std::exception&){}
    }
    void publish(){
        if(!MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("无法提交备份副本");
        published=true;
        std::error_code ec;fs::remove(target/L".claim",ec);
    }
};

std::uint64_t nextSequence(std::uint64_t previous){
    // A stale launcher entry must not match a new draft even after its
    // entire branch was discarded and the same document reopened.
    static std::atomic<std::uint64_t> issued{};
    auto observed=issued.load();
    for(;;){
        auto prior=std::max(previous,observed);
        if(prior==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("备份序号无效");
        if(issued.compare_exchange_weak(observed,prior+1))return prior+1;
    }
}
} // namespace

std::vector<Entry> list(const fs::path& workspace){
    std::vector<Entry> result;
    try{
        for(auto& row:generations(workspace)){
            if(std::none_of(result.begin(),result.end(),[&](const Entry& e){
                return e.writer==row.info.writer&&sameDocument(e.document,row.info.document);
            }))result.push_back(std::move(row.info));
        }
    }catch(const std::exception&){/* An inaccessible workspace must not prevent startup. */}
    return result;
}

bool checkpoint(const fs::path& workspace,const fs::path& document,const Project& project,std::string& error,
                bool (*canPublish)()){
    error.clear();
    try{
        if(workspace.empty()||document.empty())throw std::runtime_error("自动备份缺少项目路径");
        auto source=fs::absolute(document).lexically_normal();
        if(!validDocument(source))throw std::runtime_error("自动备份需要有效的工程文件名");
        fs::create_directories(workspace);
        if(!ordinary(workspace,true))throw std::runtime_error("工作区不可写");
        const auto root=workspace/L"recovery";
        fs::create_directory(root);
        if(!ordinary(root,true))throw std::runtime_error("自动备份目录不可写");
        Lease lock(root);
        auto existing=generations(workspace);
        const auto sequence=nextSequence(existing.empty()?0:existing.front().info.sequence);
        Stage next(root,L"snapshot.fuya",project);
        const auto& temp=next.temp;
        const auto file=temp/next.leaf;
        if(!saveProject(project,file,error))throw std::runtime_error(error);
        std::string data=markerData(source,project.title,checksum(file,project),sequence,utf8(next.id));
        if(!commitMissing(temp/L"origin.dat",data))
            throw std::runtime_error("无法写入自动备份索引");
        {
            auto row=inspect(temp,true);
            if(!row||row->info.document!=source||!intact(*row))
                throw std::runtime_error("自动备份写入后校验失败");
        }
        if(canPublish&&!canPublish())throw std::runtime_error("自动备份已取消");
        // Publish the entire generation in a single on-volume rename. Never
        // modify either existing copy while the new one is being written.
        next.publish();
        bool prior=false;
        for(auto& row:existing){
            auto dir=row.info.snapshot.parent_path();
            if(row.info.writer!=writer()||!sameDocument(source,row.info.document))continue;
            if(!prior){
                // A corrupt predecessor must not evict the last usable one.
                if(intact(row)){prior=true;continue;}
            }
            if(!eraseCopy(dir))throw std::runtime_error("已备份，但旧副本未能清理");
        }
        return true;
    }catch(const std::exception& e){
        error=e.what();
        return false;
    }
}
bool owned(const Entry& entry){return entry.writer==writer();}
bool discard(const fs::path& workspace,const Entry& entry){
    if(entry.document.empty()||workspace.empty())return false;
    try{
        const auto source=fs::absolute(entry.document).lexically_normal();
        Lease lock(workspace/L"recovery");
        bool ok=true;
        for(auto& row:generations(workspace)){
            if(row.info.writer!=entry.writer||!sameDocument(source,row.info.document))continue;
            if(row.info.sequence>entry.sequence||(!entry.sequence&&row.info.time>entry.time))continue;
            if(!eraseCopy(row.info.snapshot.parent_path()))ok=false;
        }
        return ok;
    }catch(const std::exception&){return false;}
}
bool discard(const fs::path& workspace,const fs::path& document){
    return discard(workspace,{document,{}, {},{},writer(),std::numeric_limits<std::uint64_t>::max()});
}
bool restore(const Entry& entry,Session& session,std::string& error){
    error.clear();
    if(session.running){error="请先停止运行";return false;}
    try{
        auto workspace=entry.snapshot.parent_path().parent_path().parent_path();
        if(workspace.empty()||workspace.lexically_normal()!=workspace)
            throw std::runtime_error("无效的备份路径");
        Lease lock(workspace/L"recovery");
        bool selected=false;
        for(auto& row:generations(workspace)){
            if(row.info.writer!=entry.writer||!sameDocument(row.info.document,entry.document))continue;
            // The marker itself may have been truncated since the launcher
            // took its snapshot. Never switch to a newer, unselected draft.
            if(row.info.sequence>entry.sequence||(!entry.sequence&&row.info.time>entry.time))continue;
            if(row.info.sequence==entry.sequence&&row.info.snapshot!=entry.snapshot&&entry.sequence)continue;
            selected=true;
            Project project;
            if(!verified(row,project,error))continue;
            // An independent working copy also isolates script watches and
            // asset edits from the original, even if the latter was deleted.
            const auto parent=workspace/L"recovered";
            fs::create_directory(parent);
            if(!ordinary(parent,true))throw std::runtime_error("恢复目录不可写");
            Stage next(parent,entry.document.filename(),project);
            const auto file=next.target/next.leaf;
            if(!saveProject(project,next.temp/next.leaf,error))return false;
            Generation restored{};
            restored.info.snapshot=next.temp/next.leaf;
            restored.digest=checksum(restored.info.snapshot,project);
            if(!intact(restored))throw std::runtime_error("恢复副本写入后校验失败");
            next.publish();
            project={};
            if(!session.open(file)){error=utf8(session.message);return false;}
            error.clear();
            return session.say(row.info.snapshot==entry.snapshot?
                L"已打开恢复副本，原项目已保留":L"最近备份损坏，已打开上一版恢复副本");
        }
        if(!selected)error="备份已变更，请刷新后重试";
        else if(error.empty())error="没有可用的备份";
    }catch(const std::exception& e){error=e.what();}
    return false;
}
} // namespace recovery
} // namespace studio
