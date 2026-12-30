#include "server_model.h"
#include "launcher.h"
#include <algorithm>
#include <future>
#include <json.hpp>

namespace servers {
using namespace std;
using Json=nlohmann::json;

string key(const Target& t) {
    return (t.game==Game::QL?"ql/":"q3a/")+t.endpoint.ip+":"+to_string(t.endpoint.port);
}
Target savedTarget(const string& value) {
    auto slash=value.find('/');
    auto game=value.substr(0,slash);
    if(slash==string::npos || (game!="ql" && game!="q3a")) throw runtime_error("Invalid server key");
    Target result{game=="ql"?Game::QL:Game::Q3A,parseEndpoint(value.substr(slash+1))};
    if(key(result)!=value) throw runtime_error("Noncanonical server key");
    return result;
}
static bool hexDigit(char c) {
    return (c>='0' && c<='9') || (c>='a' && c<='f') || (c>='A' && c<='F');
}
string plainName(const string& input) {
    string current=input;
    // Broken names such as ^^44 leave a visible ^4 after one pass.
    for(int pass=0;pass<8;++pass) {
        string output;
        for(size_t i=0;i<current.size();) {
            if(current[i]=='^' && i+1<current.size() && current[i+1]!='^') {
                char code=current[i+1];
                if(code=='x' || code=='X') {
                    bool hex=i+7<current.size();
                    for(int k=2;hex && k<8;++k) hex=hexDigit(current[i+k]);
                    if(hex) { i+=8; continue; }
                    ++i;
                    continue;
                }
                i+=2;
                continue;
            }
            if(static_cast<unsigned char>(current[i])>=32) output+=current[i];
            ++i;
        }
        if(output==current) break;
        current=move(output);
    }
    auto first=current.find_first_not_of(' ');
    if(first==string::npos) return {};
    return current.substr(first,current.find_last_not_of(' ')-first+1);
}
static string folded(string value) {
    for(char& c:value) if(c>='A' && c<='Z') c+='a'-'A';
    return value;
}
bool Preferences::ignored(const Snapshot& s) const {
    if(ignoredIPs.count(s.query.ip) || ignoredAddresses.count(key({s.game,s.query}))) return true;
    if(ignoredNames.empty()) return false;
    auto name=folded(plainName(s.name));
    for(auto& rule:ignoredNames) if(folded(rule)==name) return true;
    return false;
}
bool Preferences::matches(const Snapshot& s) const {
    if((game && *game!=s.game) || !filter.accepts(s)) return false;
    if(maxPing && (!s.ping || *s.ping>maxPing)) return false;
    auto listed=[&](const set<string>& selected,const string& value) {
        if(selected.empty()) return true;
        auto key=folded(value);
        for(auto& item:selected) if(folded(item)==key) return true;
        return false;
    };
    if(!listed(modes,s.mode) || !listed(mods,s.mod)) return false;
    if(search.empty()) return true;
    auto id=key({s.game,s.query});
    auto alias=aliases.find(id);
    string text=plainName(s.name)+" "+s.map+" "+s.mod+" "+s.query.ip+":"+to_string(s.gamePort.value_or(s.query.port));
    if(alias!=aliases.end()) text+=" "+plainName(alias->second);
    return folded(text).find(folded(search))!=string::npos;
}
int Preferences::threshold(const Snapshot& s) const {
    auto it=thresholds.find(key({s.game,s.query}));
    int count=it==thresholds.end()?defaultThreshold:it->second;
    if(s.capacity && *s.capacity>0) count=min(count,*s.capacity);
    return count;
}
string Preferences::encode() const {
    return Json{{"schema",1},{"pinned",pinned},{"favorites",favorites},{"aliases",aliases},
        {"ignoredNames",ignoredNames},{"ignoredIPs",ignoredIPs},{"ignoredAddresses",ignoredAddresses},
        {"thresholds",thresholds},{"defaultThreshold",defaultThreshold},{"refreshSeconds",refreshSeconds},
        {"showLastPlayed",showLastPlayed},{"theme",theme},
        {"homeAnchor",homeAnchor},{"homeOffset",homeOffset},{"search",search},{"mode",modes},
        {"mod",mods},{"maxPing",maxPing},{"game",!game?"all":*game==Game::QL?"ql":"q3a"},
        {"ignoreBots",filter.ignoreBots},{"hideEmpty",filter.hideEmpty},{"hideFull",filter.hideFull},
        {"hideBotsOnly",filter.hideBotsOnly},{"hideLocked",filter.hideLocked}}.dump();
}
Preferences Preferences::decode(const string& text) {
    auto j=Json::parse(text);
    if(j.at("schema")!=1) throw runtime_error("Unsupported server preferences");
    Preferences p;
    p.ignoredNames=j.value("ignoredNames",set<string>{});
    p.ignoredIPs=j.value("ignoredIPs",set<string>{});
    p.ignoredAddresses=j.value("ignoredAddresses",set<string>{});
    set<string> seen;
    for(auto& id:j.at("pinned").get<vector<string>>()) {
        savedTarget(id);
        if(seen.insert(id).second) p.pinned.push_back(id);
    }
    j.at("favorites").get_to(p.favorites);
    j.at("aliases").get_to(p.aliases);
    j.at("thresholds").get_to(p.thresholds);
    for(auto& id:p.favorites) savedTarget(id);
    for(auto& item:p.aliases) savedTarget(item.first);
    for(auto& item:p.thresholds) {
        savedTarget(item.first);
        if(item.second<1 || item.second>256) throw runtime_error("Invalid player threshold");
    }
    p.defaultThreshold=clamp(j.value("defaultThreshold",4),1,256);
    int refresh=j.value("refreshSeconds",30);
    p.refreshSeconds=refresh?clamp(refresh,5,3600):0;
    p.showLastPlayed=j.value("showLastPlayed",true);
    p.theme=j.value("theme",2);
    if(p.theme<1 || p.theme>5) p.theme=2;
    p.homeAnchor=j.value("homeAnchor","");
    p.homeOffset=max(0,j.value("homeOffset",0));
    if(!seen.count(p.homeAnchor)) { p.homeAnchor.clear(); p.homeOffset=0; }
    p.maxPing=max(0,j.value("maxPing",0));
    p.search=j.value("search","");
    auto readChoice=[](const Json& j,const char* key) {
        set<string> selected;
        if(!j.contains(key) || j.at(key).is_null()) return selected;
        auto& value=j.at(key);
        if(value.is_string()) {
            auto item=value.get<string>();
            if(!item.empty()) selected.insert(item);
        } else if(value.is_array()) {
            for(auto& item:value) if(item.is_string() && !item.get<string>().empty())
                selected.insert(item.get<string>());
        }
        return selected;
    };
    p.modes=readChoice(j,"mode");
    p.mods=readChoice(j,"mod");
    if(j.value("game","")=="ql") p.game=Game::QL;
    if(j.value("game","")=="q3a") p.game=Game::Q3A;
    p.filter={j.value("ignoreBots",false),j.value("hideEmpty",false),j.value("hideFull",false),
              j.value("hideBotsOnly",false),j.value("hideLocked",false)};
    return p;
}

static Json readLauncher(const fs::path& root) {
    auto file=root/"launcher.json";
    require(!linked(file),"Unexpected configuration link");
    if(!fs::exists(file)) return Json::object();
    auto data=Json::parse(readFile(file,metadataLimit));
    require(data.is_object(),"Invalid launcher configuration");
    return data;
}
static void writeLauncher(const fs::path& root,const Json& data) {
    auto file=root/"launcher.json";
    auto temp=root/("launcher.json.tmp-"+to_string(chrono::steady_clock::now().time_since_epoch().count()));
    require(!linked(file) && !linked(temp) && !fs::exists(temp),"Invalid configuration path");
    try {
        writeFile(temp,data.dump(2));
        fs::rename(temp,file);
    } catch(...) {
        error_code ec;
        fs::remove(temp,ec);
        throw;
    }
}
static void removeLegacyServers(const fs::path& root) {
    auto file=root/"servers.json";
    if(!fs::exists(file)) return;
    require(!linked(file),"Invalid server preferences path");
    fs::remove(file);
}
void Preferences::save(const fs::path& root) const {
    lock_guard lock(launcherConfigMutex);
    auto data=readLauncher(root);
    data["servers"]=Json::parse(encode());
    writeLauncher(root,data);
    removeLegacyServers(root);
}
Preferences Preferences::load(const fs::path& root) {
    lock_guard lock(launcherConfigMutex);
    auto data=readLauncher(root);
    if(data.contains("servers")) {
        auto prefs=decode(data.at("servers").dump());
        removeLegacyServers(root);
        return prefs;
    }
    auto legacy=root/"servers.json";
    require(!linked(legacy),"Invalid server preferences path");
    if(!fs::exists(legacy)) return {};
    auto prefs=decode(readFile(legacy,metadataLimit));
    data["servers"]=Json::parse(prefs.encode());
    writeLauncher(root,data);
    removeLegacyServers(root);
    return prefs;
}

void ServerModel::discoverPublic(const function<Directory(Game)>& lookup) {
    if(discovering()) { wantPublic=true; return; }
    wantPublic=true;
    provider=lookup;
    warnings.clear();
    for(auto game:{Game::Q3A,Game::QL})
        pending.emplace(game,async(std::launch::async,lookup,game));
    if(interval!=prefs.refreshSeconds) interval=prefs.refreshSeconds;
    for(auto& list:catalogs) startList(list.first);
}
void ServerModel::stopPublic() {
    wantPublic=false;
    provider={};
    nextLookup=chrono::steady_clock::time_point::max();
    arena.refresh({},chrono::milliseconds(850));
    live.refresh({},chrono::milliseconds(850));
}
void ServerModel::startList(Game game) {
    if(!wantPublic || !catalogs.count(game)) return;
    auto& queue=game==Game::QL?live:arena;
    queue.refresh(catalogs.at(game).targets,chrono::milliseconds(850),chrono::seconds(prefs.refreshSeconds));
}
void ServerModel::query(vector<Target> targets) {
    priority.refresh(move(targets),chrono::milliseconds(1200),chrono::seconds(prefs.refreshSeconds),true);
}
void ServerModel::refresh(optional<Target> selected) {
    selection=selected;
    vector<Target> fast;
    detailed.clear();
    set<string> seen;
    auto add=[&](Target t){
        if(t.details) detailed.insert(key(t));
        if(seen.insert(key(t)).second) fast.push_back(t);
    };
    if(selected) { selected->details=true; add(*selected); }
    for(auto& id:prefs.pinned) {
        auto t=savedTarget(id);
        t.details=true;
        add(t);
    }
    if(prefs.showLastPlayed && !prefs.lastServer.empty()) {
        auto t=savedTarget(prefs.lastServer);
        t.details=true;
        add(t);
    }
    for(auto& item:entries)
        if(item.second.watch.threshold || item.second.watch.slot) add(savedTarget(item.first));
    query(move(fast));
    if(wantPublic && interval!=prefs.refreshSeconds){
        interval=prefs.refreshSeconds;
        for(auto& list:catalogs) startList(list.first);
    }
}
void ServerModel::refreshOnly(const vector<string>& ids,optional<Target> selected) {
    selection=selected;
    vector<Target> fast;
    detailed.clear();
    set<string> seen;
    auto add=[&](Target t){
        if(t.details) detailed.insert(key(t));
        if(seen.insert(key(t)).second) fast.push_back(t);
    };
    if(selected) { selected->details=true; add(*selected); }
    for(auto& id:ids) {
        auto t=savedTarget(id);
        t.details=true;
        add(t);
    }
    query(move(fast));
}
vector<pair<string,Event>> ServerModel::poll() {
    vector<pair<string,Event>> events;
    for(auto browser:{&priority,&arena,&live}) {
        for(auto& update:browser->drain()) {
            auto id=key(update.target);
            if(browser!=&priority && detailed.count(id) && entries[id].last) continue;
            for(auto event:entries[id].apply(move(update))) events.emplace_back(id,event);
        }
    }
    for(auto it=pending.begin();it!=pending.end();) {
        if(it->second.wait_for(chrono::seconds(0))!=future_status::ready) { ++it; continue; }
        try {
            auto result=it->second.get();
            warnings.insert(warnings.end(),result.warnings.begin(),result.warnings.end());
            if(!result.targets.empty()) {
                catalogs[it->first]=move(result);
            }
        } catch(const exception& e) { warnings.push_back(e.what()); }
        if(wantPublic && catalogs.count(it->first)) startList(it->first);
        it=pending.erase(it);
        nextLookup=chrono::steady_clock::now()+chrono::minutes(10);
    }
    if(wantPublic && provider && prefs.refreshSeconds && chrono::steady_clock::now()>=nextLookup)
        discoverPublic(provider);
    return events;
}
}
