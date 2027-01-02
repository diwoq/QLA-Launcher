#include "launcher.h"
#include "config_center.h"
#include "feature_hints.h"
#include "servers.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <json.hpp>
#include <miniz.h>
#include <regex>
#include <map>
#include <set>
#include <thread>
#include <future>
extern "C" {
#include "../client/tweetnacl.h"
// Only verification is used. Never provide predictable bytes for key generation.
void randombytes(unsigned char*,unsigned long long){std::abort();}
}
using Json=nlohmann::json;
const string target=systemName+"-"+arch;
const string base="/diwoq/Quake-Live-Arena/releases/";
const string assets="baseqz/qla/pak01.pk3";
const string modules="baseqz/qla/iobin.pk3";
const fs::path packageDir="baseqz/qla";

bool safePackageDirs(const fs::path& root) {
    return !linked(root/"baseqz") && !linked(root/packageDir);
}

const string configName="launcher.json";

Json readConfig(const fs::path& root) {
    auto file=root/configName;
    require(!linked(file),"Unexpected configuration link");
    if(!presentFile(file)) return Json::object();
    auto data=Json::parse(readFile(file,metadataLimit));
    require(data.is_object(),"Invalid launcher configuration");
    return data;
}

void writeConfig(const fs::path& root,const Json& data) {
    auto temp=root/(configName+".tmp-"+std::to_string(SDL_GetPerformanceCounter()));
    require(!linked(temp) && !fs::exists(temp) && !linked(root/configName),
            "Invalid configuration path");
    try {
        writeFile(temp,data.dump(2));
        fs::rename(temp,root/configName);
    } catch(...) {
        std::error_code ec;
        fs::remove(temp,ec);
        throw;
    }
}

Json verified(const string& raw,const string& sig,const string& hex) {
    require(raw.size()<=metadataLimit && sig.size()==64,"Invalid release metadata size");
    require(std::regex_match(hex,std::regex("[a-fA-F0-9]{64}")),"Missing QLA release public key");
    unsigned char key[32];
    for(int i=0;i<32;i++) key[i]=(unsigned char)std::stoi(hex.substr(2*i,2),nullptr,16);
    string signedData=sig+raw, result(signedData.size(),0);
    unsigned long long length=0;
    require(sig.size()==64 && crypto_sign_open((unsigned char*)result.data(),&length,
        (const unsigned char*)signedData.data(),signedData.size(),key)==0 && length==raw.size(),
        "Invalid release signature");
    auto j=Json::parse(raw);
    require(j.at("schema")==2 && j.at("serial").is_number_unsigned() &&
        j.at("version").get_ref<const string&>().size()<=64 && std::regex_match(j.at("version").get<string>(),
        std::regex("[A-Za-z0-9][A-Za-z0-9.-]*")),"Unsupported manifest");
    return j;
}

bool matches(const string& bytes,const Json& item) {
    return bytes.size()==item.at("size") && sha(bytes)==item.at("sha256");
}

const std::map<string,std::set<string>> componentFiles={
    {"engine",{"qla"+suffix,"qla-vulkan"+suffix}},
    {"renderers",{"qla-opengl1"+arch+(systemName=="windows"?".dll":".so"),
                  "qla-opengl2"+arch+(systemName=="windows"?".dll":".so"),
                  "qla-vulkan"+arch+(systemName=="windows"?".dll":".so")}},
    {"dependencies",{systemName=="windows"?"SDL3.dll":"libSDL3.so.0"}},
    {"vm",{modules}}, {"assets",{assets}}, {"launcher",{launcher}}
};

struct Plan {
    Json items=Json::object();
    size_t size=0;
    string description;
    bool missing=false;
};

string updateSummary(const Json& items) {
    // A standalone launcher is usually already current on first install.
    if(items.size()-items.count("launcher")==componentFiles.size()-1) return "Full";
    string summary;
    for(auto [id,label]:{std::pair{"engine","Engine"}, {"renderers","Renderers"},
                         {"dependencies","SDL3"}, {"vm","VM"}, {"assets","Resources"},
                         {"launcher","Launcher"}}) {
        if(!items.contains(id)) continue;
        if(!summary.empty()) summary+=" + ";
        summary+=label;
    }
    return summary;
}

Plan selectFiles(const Json& manifest,const fs::path& root,const Json& local) {
    require(safePackageDirs(root),"Unexpected package directory link");
    require(manifest.at("serial").get<uint64_t>()>=local.value("serial",uint64_t(0)),"Older release");
    auto& components=manifest.at("platforms").at(target);
    require(components.is_object() && components.size()==componentFiles.size(),"Unexpected component list");
    auto checkSize=[](const Json& item) {
        auto& size=item.at("size");
        require(size.is_number_unsigned() && size>0 && size<=fileLimit,"Unsupported release file size");
    };
    Plan plan;
    bool absent=false;
    // Accept the previous signed layout only on legacy standalone installations.
    auto allowed=componentFiles;
    if(components.at("assets").at("files").contains("baseq3/pak01.pk3")) {
        require(!linked(root/"baseq3") && !fs::exists(root/"baseqz"),
                "This game release predates Quake Zero compatibility");
        allowed["assets"]={"baseq3/pak01.pk3"};
        allowed["vm"]={"baseq3/iobin.pk3"};
        allowed["renderers"].clear();
        for(auto& name:componentFiles.at("renderers")) allowed["renderers"].insert(name.substr(4));
    }
    for(auto& [id,allow]:allowed) {
        auto& item=components.at(id);
        checkSize(item);
        auto& files=item.at("files");
        require(files.size()==allow.size(),"Incomplete component");
        bool changed=false;
        for(auto& name:allow) {
            auto& meta=files.at(name);
            checkSize(meta);
            auto file=root/name;
            std::error_code ec;
            if(linked(file) && fs::exists(file,ec)) require(false,"Unexpected link: "+name);
            if(!presentFile(file)) {changed=true; absent=true; continue;}
            auto size=fs::file_size(file,ec);
            if(ec || size!=meta.at("size").get<uintmax_t>()) {changed=true; continue;}
            try {
                if(matches(readFile(file),meta)) continue;
            } catch(const std::exception&) {}
            // The file is in the folder, so a different checksum is an update.
            changed=true;
        }
        if(changed) {
            plan.items[id]=item;
            plan.size+=item.at("size").get<size_t>();
        }
    }
    plan.description=updateSummary(plan.items);
    plan.missing=absent;
    return plan;
}

struct Zip {
    mz_zip_archive z{};
    ~Zip(){if(z.m_pState) mz_zip_reader_end(&z);}
};

using Fetch=std::function<string(string,size_t,Progress)>;
// The new process must acknowledge startup before we discard any backups.
// Only the installer can commit. A late child cannot start a second game.
string installerId();
void waitForInstaller(const string&);
void restartLauncher(const fs::path& root,const fs::path& stage,const vector<string>& args) {
    // Avoid invoking the OS loader on an obviously wrong-platform payload.
    auto image=readFile(root/launcher);
#ifdef _WIN32
    require(image.size()>=64 && image.compare(0,2,"MZ")==0,"Invalid launcher image");
#else
    require(image.size()>=64 && image.compare(0,4,"\177ELF")==0,"Invalid launcher image");
#endif
    vector<string> command{"--probe-update",stage.filename().u8string(),installerId()};
    command.insert(command.end(),args.begin(),args.end());
    require(fs::create_directory(stage/"waiting"),"Cannot prepare launcher handoff");
    launch(root/launcher,command);
    for(int i=0;i<500;i++) {
        if(fs::is_directory(stage/"ready")) {
            fs::rename(stage/"ready",stage/"committed");
            return;
        }
        SDL_Delay(20);
    }
    throw std::runtime_error("Updated launcher did not start");
}

bool samePath(const fs::path& a,const fs::path& b) {
    std::error_code ec;
    if(fs::equivalent(a,b,ec) && !ec) return true;
    auto left=fs::canonical(a,ec);
    if(ec) return false;
    auto right=fs::canonical(b,ec);
    return !ec && (left==right || (fs::equivalent(left,right,ec) && !ec));
}

bool resumeUpdate(const fs::path& root,const string& name,const string& parent={}) {
    if(!parent.empty() && !std::regex_match(parent,std::regex("[0-9]{1,10}"))) return false;
    if(!std::regex_match(name,std::regex("\\.qla-stage-[0-9]+"))) return false;
    auto stage=root/name;
    std::error_code ec;
    if(!fs::is_directory(stage/"waiting",ec) || linked(stage) || linked(stage/"waiting")) return false;
    auto realRoot=fs::canonical(root,ec);
    if(ec) return false;
    auto realStage=fs::canonical(stage,ec);
    if(ec || !samePath(realStage.parent_path(),realRoot)) return false;
    fs::rename(stage/"waiting",stage/"ready");
    for(int i=0;i<750;i++) {
        if(fs::is_directory(stage/"committed",ec)) {
            if(!parent.empty()) waitForInstaller(parent);
            // Windows can rename a running image but keeps it locked until exit.
            // Never recursively delete a path supplied on the command line.
            auto old=stage/"old";
            for(int j=0;j<250 && fs::is_directory(old,ec);j++) {
                if(linked(old) || !samePath(old,stage/"old")) break;
                fs::remove(old/launcher,ec);
                fs::remove(old,ec);
                if(!ec) break;
                SDL_Delay(20);
            }
            fs::remove(stage/"committed",ec);
            fs::remove(stage,ec);
            return true;
        }
        SDL_Delay(20);
    }
    return false;
}

std::shared_ptr<void> lockInstall(const fs::path&);
bool install(const Json& manifest,const Plan& plan,const fs::path& root,
             const fs::path& self,const Fetch& fetch,Progress report,
             const vector<string>& restartArgs={}) {
    require(!linked(root/configName) && safePackageDirs(root),"Unexpected link");
#ifndef QLA_TEST
    auto guard=lockInstall(root);
#endif
    const bool legacy=manifest.at("platforms").at(target).at("assets").at("files").contains("baseq3/pak01.pk3");
    const auto packages=legacy?fs::path("baseq3"):packageDir;
    auto stage=root/(".qla-stage-"+std::to_string(SDL_GetPerformanceCounter()));
    require(fs::create_directory(stage),"Cannot create staging directory");
    fs::create_directories(stage/packages);
    vector<string> names,backed,applied;
    auto backup=stage/"old";
    bool restart=false;
    if(plan.items.contains("launcher") && !self.empty() && presentFile(root/launcher)) {
        std::error_code ec;
        restart=fs::equivalent(self,root/launcher,ec) && !ec;
    }
    fs::create_directories(backup/packages);
    std::unique_lock<std::mutex> configLock(launcherConfigMutex,std::defer_lock);
    try {
        for(auto& [id,item]:plan.items.items()) {
            string data;
            if(id=="launcher") {
                try {
                    if(presentFile(self)) data=readFile(self);
                    else if(presentFile(root/launcher)) data=readFile(root/launcher);
                } catch(const std::exception&) { data.clear(); }
            }
            if(!matches(data,item)) {
                string asset=item.at("asset");
                require(std::regex_match(asset,std::regex("[a-zA-Z0-9_-][a-zA-Z0-9_.-]*")),"Invalid asset");
                data=fetch(asset,item.at("size"),report);
            } else if(report) report(data.size());
            require(matches(data,item),"Corrupt download: "+id);
            bool packed=id=="engine" || id=="renderers" || id=="dependencies";
            Zip zip;
            if(packed) require(mz_zip_reader_init_mem(&zip.z,data.data(),data.size(),0),"Invalid ZIP");
            for(auto& [name,info]:item.at("files").items()) {
                string bytes;
                if(packed) {
                    bytes.resize(info.at("size").get<size_t>());
                    require(mz_zip_reader_extract_file_to_mem(&zip.z,name.c_str(),bytes.data(),bytes.size(),0),
                        "Cannot unpack "+name);
                } else bytes=data;
                require(matches(bytes,info),"File checksum failed: "+name);
                writeFile(stage/name,bytes);
#ifndef _WIN32
                if(name==launcher || name=="qla"+suffix || name=="qla-vulkan"+suffix)
                    fs::permissions(stage/name,fs::perms::owner_exec,fs::perm_options::add);
#endif
                names.push_back(name);
            }
        }
        Json record={{"version",manifest.at("version")},{"serial",manifest.at("serial")},{"files",Json::object()}};
        for(auto& part:manifest.at("platforms").at(target))
            record["files"].update(part.at("files"));
        if(report) report(0);
        // Auto can change while the download is running.
        require(safePackageDirs(root),"Unexpected package directory link");
        if(legacy) require(!linked(root/packages) && !fs::exists(root/"baseqz"),"Game layout changed");
        configLock.lock();
        auto config=readConfig(root);
        if(!presentFile(root/configName)) config["seenFeatures"]=features::current();
        config.update(record);
        names.push_back(configName);
        auto contents=config.dump(2);
        require(contents.size()<=metadataLimit,"Configuration too large");
        writeFile(stage/configName,contents);
        for(auto& name:names) {
            auto dest=root/name;
            require(!linked(dest),"Unsafe destination");
            fs::create_directories(dest.parent_path());
            std::error_code destError;
            if(presentFile(dest) || (fs::exists(dest,destError) && !destError)) {
                require(presentFile(dest),"Unsafe destination");
                fs::create_directories((backup/name).parent_path());
                fs::rename(dest,backup/name);
                backed.push_back(name);
            }
            fs::rename(stage/name,dest);
            applied.push_back(name);
        }
        if(restart) {
            require(matches(readFile(root/launcher),plan.items.at("launcher")),"Launcher changed after installation");
            restartLauncher(root,stage,restartArgs);
        }
    } catch(...) {
        // Move failed images aside even if a process still has them mapped.
        for(auto& name:applied) fs::rename(root/name,stage/name);
        for(auto& name:backed) fs::rename(backup/name,root/name);
        std::error_code ignored;
        fs::remove_all(stage,ignored);
        throw;
    }
    std::error_code ec;
    if(restart) {
        for(auto& name:backed) if(name!=launcher) fs::remove(backup/name,ec);
        for(auto& dir:{backup,stage}) {
            fs::remove(dir/packages,ec);
            if(!legacy) fs::remove(dir/"baseqz",ec);
        }
        fs::remove(stage,ec);
    } else fs::remove_all(stage,ec);
    return restart;
}

// A downloaded launcher can attach to a manual install without claiming
// ownership of, or replacing, any of the user's existing game files.
fs::path preferredRoot(const fs::path& dir,const vector<fs::path>& candidates) {
    if(hasClient(dir) || hasGameData(dir)) return dir;
    fs::path found;
    for(auto& path:candidates) {
        if(!hasClient(path)) continue;
        if(!found.empty()) return {};
        found=path;
    }
    if(!found.empty()) return found;
    return candidates.size()==1?candidates.front():fs::path{};
}

void loadSettings(Options& opts) {
    auto saved=readConfig(opts.root);
    opts.profile=saved["configProfile"].is_string()?saved["configProfile"].get<string>():"";
    opts.profileGroups.clear();
    if(saved["configGroups"].is_object()) for(auto& item:saved["configGroups"].items())
        if(item.value().is_number_integer()) opts.profileGroups[item.key()]=item.value().get<int>()&127;
    opts.seenFeatures.clear();
    if(saved["seenFeatures"].is_array())
        for(auto& id:saved["seenFeatures"]) if(id.is_string()) opts.seenFeatures.insert(id.get<string>());
    auto mode=saved["launchMode"];
    opts.launchMode=mode=="close"?LaunchMode::Close:mode=="keepOpen"?LaunchMode::KeepOpen:LaunchMode::Minimize;
    opts.restoreOnExit=saved["restoreOnExit"]!=false;
    if(saved["vulkan"].is_boolean()) opts.vulkan=saved["vulkan"].get<bool>();
    if(saved["auto"].is_boolean()) opts.automatic=saved["auto"].get<bool>();
    if(saved["viaLauncher"].is_boolean()) opts.viaLauncher=saved["viaLauncher"].get<bool>();
}

void saveSettings(const Options& opts) {
    std::lock_guard lock(launcherConfigMutex);
    auto saved=readConfig(opts.root);
    if(!presentFile(opts.root/configName)) saved["seenFeatures"]=features::current();
    else if(!opts.seenFeatures.empty()) saved["seenFeatures"]=opts.seenFeatures;
    saved["launchMode"]=opts.launchMode==LaunchMode::Close?"close":opts.launchMode==LaunchMode::KeepOpen?"keepOpen":"minimize";
    saved["restoreOnExit"]=opts.restoreOnExit;
    saved["vulkan"]=opts.vulkan;
    saved["auto"]=opts.automatic;
    saved["viaLauncher"]=opts.viaLauncher;
    saved["configProfile"]=opts.profile;
    saved["configGroups"]=opts.profileGroups;
    writeConfig(opts.root,saved);
}

// Keep launches distinct from confirmed joins. The client does not acknowledge joins yet.
void recordServerLaunch(const fs::path& root,const servers::Snapshot& server) {
    std::lock_guard lock(launcherConfigMutex);
    auto data=readConfig(root);
    auto& history=data["serverLaunches"];
    if(!history.is_array()) history=Json::array();
    auto address=server.query.ip+":"+std::to_string(server.query.port);
    Json entry={{"query",address},{"address",servers::connectArguments(server).back()},
        {"game",server.game==servers::Game::QL?"ql":"q3a"},
        {"time",std::chrono::system_clock::to_time_t(std::chrono::system_clock::now())}};
    history.push_back(entry);
    while(history.size()>100) history.erase(history.begin());
    writeConfig(root,data);
}

servers::Endpoint requestedServer(const fs::path& root,const vector<string>& args) {
    if(args.front()=="--connect") {
        require(args.size()==2,"Expected --connect host[:port]");
        return servers::resolveDirect(args[1]);
    }
    require(args.size()==1,"Expected --reconnect");
    auto data=readConfig(root);
    auto& history=data["serverLaunches"];
    require(history.is_array() && !history.empty(),"No previous server launch");
    return servers::parseEndpoint(history.back().at("query").get<string>());
}

bool q3aSkipped(const fs::path& root) {
    return readConfig(root).value("q3aSkip",false);
}

void markQ3aSkipped(const fs::path& root) {
    std::lock_guard lock(launcherConfigMutex);
    auto saved=readConfig(root);
    saved["q3aSkip"]=true;
    writeConfig(root,saved);
}

void saveOptions(const Options& opts) {
    saveSettings(opts);
    if(opts.desktop) try {shortcut(opts.root);} catch(const std::exception& e){notify(e.what());}
}

void attachLauncher(const Options& opts,const fs::path& self) {
    auto dest=opts.root/launcher;
    require(hasGameData(opts.root) && !linked(dest),"Invalid installation");
    std::error_code exists;
    if(!fs::exists(dest,exists) || exists) {
        auto temp=opts.root/(launcher+".tmp-"+std::to_string(SDL_GetPerformanceCounter()));
        require(fs::copy_file(self,temp),"Cannot copy launcher");
        try {
            require(sha(readFile(temp))==sha(readFile(self)),"Launcher copy failed");
            require(!fs::exists(dest,exists) || exists,"Another launcher is installed");
            fs::rename(temp,dest);
        } catch(...) {
            fs::remove(temp);
            throw;
        }
        fs::remove(temp);
    } else {
        std::error_code same;
        require(fs::equivalent(dest,self,same) && !same,"Another launcher is installed");
    }
    saveOptions(opts);
}

// Read the marker as data. Never execute another binary to query its version.
constexpr char buildMarker[]="QLA-BUILD[" QLA_LAUNCHER_BUILD "]";
string launcherBuild(const string& image) {
    size_t pos=0;
    while((pos=image.find("QLA-BUILD[",pos))!=string::npos) {
        pos+=10;
        if(image.size()>pos+14 && image[pos+14]==']' &&
           image.find_first_not_of("0123456789",pos)==pos+14) return image.substr(pos,14);
    }
    return {};
}

const string launcherBase="/diwoq/QLA-Launcher/releases/";
constexpr unsigned launcherSerial=9;

// A game release can still carry the bridge for legacy clients. It must
// never replace a newer standalone installation.
string selectLauncher(Json& game,const string& image,const Json& feed) {
    auto& item=game.at("platforms").at(target)["launcher"];
    Json info={{"size",image.size()},{"sha256",sha(image)}};
    item=info;
    item["files"]={{launcher,info}};
    item["asset"]="local";
    if(feed.is_null() || feed.at("serial").get<uint64_t>()<=launcherSerial) return {};
    require(feed.at("product")=="QLA-Launcher","Wrong launcher feed");
    auto next=feed.at("platforms").at(target).at("launcher");
    string url=launcherBase+"download/v"+feed.at("version").get<string>()+"/";
    item=next;
    return url;
}

bool confirmUpgrade(const fs::path&,const string&,const string&);

bool forwardLauncher(const fs::path& root,const fs::path& self,const vector<string>& args,
                     const std::function<bool(const fs::path&,const string&,const string&)>& confirm,
                     const std::function<void(const fs::path&,const vector<string>&)>& start) {
    auto dest=root/launcher;
    std::error_code same;
    if(root.empty() || !safeClient(dest) || (fs::equivalent(self,dest,same) && !same)) return false;
    auto current=readFile(dest), incoming=readFile(self);
    if(current==incoming) {
        start(dest,args);
        return true;
    }
    require(hasGameData(root),"Invalid game folder");
    auto installed=launcherBuild(current);
    string build(buildMarker+10,14);
    require(incoming.find(buildMarker)!=string::npos,"Cannot verify launcher build");
    if(!installed.empty() && installed>=build) {
        notify("The installed launcher is already up to date.");
        start(dest,args);
        return true;
    }
    if(!confirm(dest,installed,build)) return true;

    auto guard=lockInstall(root);
#ifndef QLA_TEST
    retireLauncher();
#endif
    auto stage=root/(".qla-upgrade-"+std::to_string(SDL_GetPerformanceCounter()));
    require(fs::create_directory(stage),"Cannot prepare launcher update");
    auto backup=stage/"previous";
    auto temp=stage/launcher;
    std::error_code ec;
    try {
        require(fs::copy_file(self,temp) && sha(readFile(temp))==sha(incoming),"Launcher copy failed");
        require(safeClient(dest) && readFile(dest)==current,"Installed launcher changed. Please retry.");
        fs::rename(dest,backup);
        try {
            fs::rename(temp,dest);
            require(readFile(dest)==incoming,"Launcher verification failed");
            guard.reset();
            start(dest,args);
        } catch(...) {
            if(fs::exists(dest) && !fs::exists(temp)) fs::rename(dest,temp);
            fs::rename(backup,dest);
            throw;
        }
        fs::remove(backup,ec);
    } catch(...) {
        fs::remove(temp,ec);
        fs::remove(stage,ec);
        throw;
    }
    fs::remove(stage,ec);
    return true;
}

#ifndef QLA_TEST
int main(int argc,char** argv) {
    bool probe=argc>=4 && string(argv[1])=="--probe-update";
    try {
        auto basePath=SDL_GetBasePath();
        require(basePath,"Cannot find launcher directory");
        auto dir=fs::canonical(fs::u8path(basePath));
        fs::path exeName=launcher;
        if(argc>0 && argv[0] && argv[0][0]) {
            auto name=fs::u8path(argv[0]).filename();
            if(!name.empty()) exeName=name;
        }
        auto selfPath=dir/exeName;
        if(!presentFile(selfPath)) selfPath=dir/launcher;
        auto self=fs::canonical(selfPath);
        Options opts;
        if(argc==2 && string(argv[1])=="--font-license") {
            extern void fontInfo();
            fontInfo();
            return 0;
        }
        if(argc==2 && string(argv[1])=="--preview") {
            auto paths=steamPaths();
            opts.root=preferredRoot(dir,paths);
            setupDialog(opts);
            return 0;
        }
        bool resumed=probe || (argc>=3 && string(argv[1])=="--resume-update");
        opts.root=preferredRoot(dir,{});
        if(opts.root.empty() && !resumed) opts.root=preferredRoot(dir,steamPaths());
        if(opts.root.empty() && presentFile(dir/launcher)) opts.root=dir;
        int first=probe?4:resumed?3:1;
        vector<string> original;
        for(int i=first;i<argc;i++) original.push_back(argv[i]);
        auto forward=[&]{
            return forwardLauncher(opts.root,self,original,confirmUpgrade,launch);
        };
        if(resumed) {
            auto handoff=opts.root.empty()?dir:opts.root;
            if(!presentFile(handoff/launcher) && presentFile(dir/launcher)) handoff=dir;
            require(resumeUpdate(handoff,argv[2],probe?argv[3]:""),"Updated launcher did not start");
        }
        // An external build must get its upgrade prompt before single-instance routing.
        if(!resumed && forward()) return 0;
        if(!claimLauncher()) return 0;
        struct ListenerGuard { ~ListenerGuard(){releaseLauncher();} } listenerGuard;
        bool configured=!opts.root.empty() && presentFile(opts.root/launcher) &&
            presentFile(opts.root/configName);
        const bool offline=!hasClient(opts.root) && presentFile(dir/"manifest.json") &&
            presentFile(dir/"manifest.json.sig");
        if(!configured && !resumed) {
            if(!setupDialog(opts)) return 0;
            opts.root=fs::canonical(opts.root);
            releaseLauncher();
            if(forward() || !claimLauncher()) return 0;
            if(!presentFile(opts.root/configName)) opts.seenFeatures=features::current();
            if(!offline || hasClient(opts.root)) {
                attachLauncher(opts,self);
                std::error_code ec;
                if(!fs::equivalent(self,opts.root/launcher,ec) || ec) {
                    releaseLauncher();
                    launch(opts.root/launcher,original);
                    return 0;
                }
                configured=true;
            }
        }
        bool existing=hasClient(opts.root);
        bool packsOffered=false;
        vector<string> args;
        string renderer;
        if(argc>=first+2 && string(argv[first])=="--renderer"){
            renderer=argv[first+1];
            first+=2;
        }
        for(int i=first;i<argc;i++) args.push_back(argv[i]);
        auto play=[&]{
            if(!renderer.empty()) opts.vulkan=renderer=="vulkan";
            auto client=opts.root/((opts.vulkan?"qla-vulkan"s:"qla"s)+suffix);
            if(!safeClient(client)) client=opts.root/((opts.vulkan?"qla"s:"qla-vulkan"s)+suffix);
            if(!args.empty() && (args.front()=="--connect" || args.front()=="--reconnect")) {
                auto server=opts.launchServer?*opts.launchServer:
                    servers::identify(requestedServer(opts.root,args),std::chrono::milliseconds(1500));
                opts.launchServer.reset();
                auto address=servers::connectArguments(server).back();
                if(clientRunning()) {
                    try {
                        require(gameConnect(address),"The running game did not accept the server address");
                    } catch(const std::exception&) {
                        require(gameAlive(),"Close QLA or update the client to switch servers");
                        throw;
                    }
                } else launchClient(client,configs::arguments(opts,servers::connectArguments(server)));
                try { recordServerLaunch(opts.root,server); }
                catch(const std::exception& e){ SDL_Log("Could not save server history: %s",e.what()); }
            } else if(clientRunning()) {
                // Keep the current client and only bring its window forward.
            } else launchClient(client,configs::arguments(opts,args));
            focusClient(client);
            renderer.clear();
            original.clear();
        };
        std::function<bool(Progress)> installUpdate;
        std::function<void()> restartCheck;
        auto home=[&](const std::function<Status()>& poll,bool playable,Options& options){
            bool started=false;
            if(!playable || !args.empty()) {
                auto result=::home(poll,playable,options,play,restartCheck,installUpdate);
                if(result!=Action::Play || options.launchMode==LaunchMode::Close) return result;
                args.clear();
                started=true;
            }
            return browserHome(poll,false,options,args,play,installUpdate,restartCheck,started);
        };
        if(configured && !linked(opts.root/configName)) {
            try {loadSettings(opts);}
            catch(const std::exception&) {opts.automatic=false;}
            if(!hasGameData(opts.root)) opts.automatic=false;
        }
        auto index=opts.root/configName;
        require(!linked(index) && safePackageDirs(opts.root),"Unexpected link");
        Json manifest,local;
        Plan plan;
        string installed=existing?clientVersion(opts.root):"None";
        if(existing && presentFile(index)) {
            try {
                auto record=Json::parse(readFile(index,metadataLimit));
                installed=record.value("version",installed);
            } catch(const std::exception&) {} // Keep the executable version for offline play.
        }
        Status status;
        string launcherPath;
        bool installedFresh=false;
        std::future<Status> job;
        installUpdate=[&](Progress progress){
            string path=base+"download/v"+manifest["version"].get<string>()+"/";
            return install(manifest,plan,opts.root,self,[&](string name,size_t size,Progress p){
                if(offline) {
                    auto bytes=readFile(dir/name,size);
                    p(bytes.size());
                    return bytes;
                }
                if(!launcherPath.empty() && name==manifest.at("platforms").at(target).at("launcher").at("asset"))
                    return download(launcherPath+name,size,p);
                return download(path+name,size,p);
            },progress,original);
        };
        restartCheck=[&]{
            if(job.valid()) {
                try { status=job.get(); } catch(const std::exception&) {}
            }
            if(existing) {
                installed=clientVersion(opts.root);
                if(presentFile(index)) {
                    try {
                        auto record=Json::parse(readFile(index,metadataLimit));
                        installed=record.value("version",installed);
                    } catch(const std::exception&) {}
                }
            }
            status=Status{};
            job=std::async(std::launch::async,[&]()->Status{
                string raw,sig;
                try {
                    raw=offline?readFile(dir/"manifest.json",metadataLimit):download(base+"latest/download/manifest.json",1024*1024,{});
                    sig=offline?readFile(dir/"manifest.json.sig",64):download(base+"latest/download/manifest.json.sig",64,{});
                } catch(...) {
                    return Status::unavailable(existing);
                }
                try {
                    manifest=verified(raw,sig,QLA_PUBLIC_KEY);
                    string image;
                    try { image=readFile(self); }
                    catch(const std::exception&) { image=readFile(opts.root/launcher); }
                    launcherPath=selectLauncher(manifest,image,nullptr);
                    if(!offline) {
                        try {
                            auto feed=download(launcherBase+"latest/download/manifest.json",metadataLimit,{});
                            auto signature=download(launcherBase+"latest/download/manifest.json.sig",64,{});
                            launcherPath=selectLauncher(manifest,image,verified(feed,signature,QLA_PUBLIC_KEY));
                        } catch(const std::exception&) {
                            // A missing or invalid launcher feed must not block game updates.
                            launcherPath=selectLauncher(manifest,image,nullptr);
                        }
                    }
                    local=readConfig(opts.root);
                    // A standalone launcher installed next to an older client owns only itself.
                    if(configured && !local.contains("files")) local["files"][launcher]=Json::object();
                    plan=selectFiles(manifest,opts.root,local);
                    if(plan.size) {
                        // Absent files are a first install. Files that are already
                        // in the folder, with a different checksum, are an update.
                        Status s{plan.missing?"Ready to install":"Update available",
                            plan.description,
                            false,true,installed,"-",plan.size};
                        s.fresh=plan.missing;
                        return s;
                    }
                    return {"Up to date","Server online"};
                } catch(const std::exception& error) {
                    return {"Update check failed",error.what(),true};
                }
            });
        };
        auto offerPacks=[&]{
            if(packsOffered || !hasClient(opts.root)) return true;
            packsOffered=true;
            if(hasStockPacks(opts.root) || q3aSkipped(opts.root)) return true;
            try {
                auto result=importOffer(opts.root);
                if(result==ImportResult::Closed) return false;
                if(result==ImportResult::Skipped) markQ3aSkipped(opts.root);
            } catch(const std::exception& e) { notify(e.what()); }
            return true;
        };
        for(;;) {
            existing=hasClient(opts.root);
            if(existing && !offerPacks()) return 0;
            restartCheck();
            auto action=home([&]{
                if(job.valid() && job.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
                    status=job.get();
                    if(!status.error) status.available=manifest.at("version").get<string>();
                }
                status.installed=installed;
                return status;
            },existing,opts);
            if(!status.error && !status.update && status.available!="-" && configured &&
               (!local.contains("serial") || local.at("serial")!=manifest.at("serial"))) {
                // Adopting a matching manual installation needs no downloads.
                auto record=readConfig(opts.root);
                record["auto"]=opts.automatic;
                record["vulkan"]=opts.vulkan;
                record["viaLauncher"]=opts.viaLauncher;
                record["serial"]=manifest.at("serial");
                record["version"]=manifest.at("version");
                record["files"]=Json::object();
                for(auto& part:manifest.at("platforms").at(target))
                    record["files"].update(part.at("files"));
                try {writeConfig(opts.root,record);} catch(const std::exception&) {}
            }
            if(action==Action::Quit) return 0;
            if(action==Action::Play) return 0;
            if(action!=Action::Update) continue;
            existing=hasClient(opts.root);
            if(presentFile(index)) {
                try {
                    auto record=Json::parse(readFile(index,metadataLimit));
                    installed=record.value("version",existing?clientVersion(opts.root):"None");
                } catch(const std::exception&) { installed=existing?clientVersion(opts.root):"None"; }
            } else installed=existing?clientVersion(opts.root):"None";
            if(!configured) saveOptions(opts);
            configured=true;
            packsOffered=false;
            auto dest=opts.root/launcher;
            std::error_code ec;
            if(safeClient(dest) && (!fs::equivalent(self,dest,ec) || ec)) {
                releaseLauncher();
                launch(dest,original);
                return 0;
            }
        }
    } catch(const std::exception& e) {
        if(!probe) {
            try {notify(e.what());} catch(...) {SDL_Log("Launcher: %s",e.what());}
        }
        return 1;
    }
}
#endif
