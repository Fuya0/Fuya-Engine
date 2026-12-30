#pragma once
#include "session.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <string>
#include <map>
#include <vector>

namespace studio {

inline constexpr int pluginApiVersion=1;
enum class PluginAccess : unsigned {
    Read=1, Edit=2, Create=4, Settings=8
};
struct PluginFeature {
    PluginAccess access;
    std::string_view name;
    const char* label;
};
inline constexpr std::array pluginFeatures{
    PluginFeature{PluginAccess::Read,"scene.read","查看场景"},
    PluginFeature{PluginAccess::Edit,"object.write","修改物体与组件"},
    PluginFeature{PluginAccess::Create,"object.create","创建物体"},
    PluginFeature{PluginAccess::Settings,"scene.write","修改场景设置"}
};
struct PluginContract {
    int api{}; // 0 denotes a legacy declaration without options.
    unsigned capabilities{};
    bool allows(PluginAccess access) const {return (capabilities&unsigned(access))!=0;}
    bool operator==(const PluginContract&) const=default;
};
// A queued click or shortcut must never call another command after reload.
struct PluginCommand {
    std::uint64_t generation{};
    std::string id;
};

// Only a successfully loaded source snapshot is executable. Discovery and
// change detection never evaluate arbitrary files in the plug-in directory.
struct Extension {
    fs::path file;
    std::string title,version,description,error,source;
    std::vector<std::string> commands;
    bool enabled{},changed{},sample{};
    PluginContract contract;
    std::vector<std::string> commandIds;
    std::uint64_t generation{};
    std::string reloadError;
    PluginCommand bind(std::string_view id) const;
};
struct PluginHost {
    fs::path root;
    std::vector<Extension> plugins;
    std::string error;
};
void discoverPlugins(PluginHost&,const fs::path&);
bool createPlugin(PluginHost&,fs::path& created);
bool enablePlugin(Extension&);
void disablePlugin(Extension&);
bool executePlugin(Extension&,const PluginCommand&,Session&,int& selected3D);
bool executePlugin(Extension&,int command,Session&,int& selected3D);
bool readPlugin(const Extension&,std::string& text,std::string& error);
bool editPlugin(Extension&,const std::string& original,const std::string& source,std::string& error);

enum class AssetHealth { Ready, Changed, Missing, Loose, Unreadable };
enum class Usage { Entity, Prefab, Spatial, Graph };
struct Reference {
    Usage usage{};
    int scene{},object{};
    std::string label;
    bool operator==(const Reference&) const=default;
};
struct CatalogEntry {
    std::string id,name,hash,diskHash;
    Kind kind{};
    AssetHealth state{};
    int index{-1},version{1};
    std::uintmax_t bytes{},diskBytes{};
    fs::file_time_type stamp{};
    std::vector<Reference> links;
    bool operator==(const CatalogEntry&) const=default;
};
struct AssetCatalog {
    fs::path project,db;
    std::vector<CatalogEntry> entries;
    std::string error;
    std::map<std::string,size_t,std::less<>> names;
    std::map<std::string,std::string> collections;
    std::vector<int> duplicate;
    std::uintmax_t total{},redundant{};
    unsigned revision{},reloads{};
    int readCount{},writes{};
    bool initialized{};
    const CatalogEntry* find(std::string_view name) const;
};
bool organizeAssets(AssetCatalog&,const std::vector<std::string>& ids,const std::string& collection);
bool updateReferences(AssetCatalog&,const Session&);
bool scanCatalog(AssetCatalog&,const Session&,bool force=false);
bool reimportAsset(AssetCatalog&,Session&,const CatalogEntry&,const fs::path& replacement={});
bool restoreAsset(AssetCatalog&,Session&,const CatalogEntry&);
// Replacing a media file preserves its logical name and reference graph.
bool replaceAsset(AssetCatalog&,Session&,const CatalogEntry&,const fs::path& source);
fs::path previousAsset(const AssetCatalog&,const CatalogEntry&);
struct Replacement {
    fs::path file;
    std::string target,message;
    bool changed{};
};
std::vector<Replacement> replaceByName(AssetCatalog&,Session&,const std::vector<std::string>& selected,
                                       const std::vector<fs::path>& sources);

namespace recovery {
struct Entry {
    fs::path document, snapshot;
    std::string title;
    fs::file_time_type time;
    std::string writer;
    std::uint64_t sequence{};
};
// Different editor processes must not retire each other's unsaved work.
// List one entry per document and writer, retaining a verified predecessor.
std::vector<Entry> list(const fs::path& workspace);
// A caller may cancel after staging, before publication.
bool checkpoint(const fs::path& workspace,const fs::path& document,const Project&,std::string& error,
                bool (*canPublish)()=nullptr);
bool owned(const Entry&);
// Saving a document retires only the local writer. A launcher action is
// scoped to the selected branch and never discards a newer checkpoint.
bool discard(const fs::path& workspace,const fs::path& document);
bool discard(const fs::path& workspace,const Entry& entry);
// Opens a new editable copy. Neither the source nor its backups are changed.
bool restore(const Entry&,Session&,std::string& error);
} // namespace recovery

struct ToolsState {
    PluginHost host;
    AssetCatalog catalog;
    std::string selectedAsset,query,selectedPlugin,edited,original,editError;
    std::string collection,editCollection;
    int filter{},order{},scope{};
    bool editing{};
    fs::path editorFile;
};
} // namespace studio
