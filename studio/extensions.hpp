#pragma once
#include "session.hpp"
#include <filesystem>
#include <string>
#include <map>
#include <vector>

namespace studio {

// Only a successfully loaded source snapshot is executable. Discovery and
// change detection never evaluate arbitrary files in the plug-in directory.
struct Extension {
    fs::path file;
    std::string title,version,description,error,source;
    std::vector<std::string> commands;
    bool enabled{},changed{},sample{};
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
