#pragma once
#include "servers.h"
#include <set>
#include <functional>
#include <filesystem>
#include <future>

namespace servers {
std::string key(const Target&);
Target savedTarget(const std::string&);
std::string plainName(const std::string&);

struct Preferences {
    std::vector<std::string> pinned;
    std::set<std::string> favorites;
    std::set<std::string> ignoredNames,ignoredIPs,ignoredAddresses;
    bool ignored(const Snapshot&) const;
    std::map<std::string,std::string> aliases;
    std::map<std::string,int> thresholds;
    int defaultThreshold=4, refreshSeconds=30;
    bool showLastPlayed=true;
    int theme=2;
    std::string homeAnchor,search,lastServer;
    std::set<std::string> modes,mods;
    int homeOffset=0, maxPing=0;
    std::optional<Game> game;
    Filter filter;
    bool matches(const Snapshot&) const;
    int threshold(const Snapshot&) const;
    std::string encode() const;
    static Preferences decode(const std::string&);
    void save(const std::filesystem::path& root) const;
    static Preferences load(const std::filesystem::path& root);
};

// Call methods on the owner thread. Failed sources retain their previous list.
class ServerModel {
    std::map<Game,Directory> catalogs;
    std::map<Game,std::future<Directory>> pending;
    std::optional<Target> selection;
    std::chrono::steady_clock::time_point nextLookup=std::chrono::steady_clock::time_point::max();
    std::function<Directory(Game)> provider;
    Browser priority{2}, arena{4}, live{4};
    std::set<std::string> detailed;
    void startList(Game game);
    void query(std::vector<Target> targets);
    int interval=-1;
    bool wantPublic=false;
public:
    Preferences prefs;
    std::map<std::string,Entry> entries;
    std::vector<std::string> warnings;
    void discoverPublic(const std::function<Directory(Game)>& lookup=directory);
    void stopPublic();
    bool discovering() const { return !pending.empty(); }
    bool scanning() const { return wantPublic || discovering(); }
    bool loading(Game game) const { return pending.count(game)!=0; }
    bool usingQuakeHub() const {
        auto it=catalogs.find(Game::QL);
        return it!=catalogs.end() && it->second.fromQuakeHub;
    }
    size_t listed(Game game) const {
        auto it=catalogs.find(game);
        return it==catalogs.end()?0:it->second.targets.size();
    }
    void refresh(std::optional<Target> selected={});
    void refreshOnly(const std::vector<std::string>& ids,std::optional<Target> selected={});
    std::vector<std::pair<std::string,Event>> poll();
};
}
