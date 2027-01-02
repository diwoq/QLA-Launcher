#pragma once
#include "servers.h"
#include <filesystem>
#include <memory>
#include <mutex>
#include <functional>
#include <string>
#include <vector>
#include <stdexcept>
#include <fstream>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>
#include <map>

namespace fs = std::filesystem;
using namespace std::string_literals;
using std::string;
using std::vector;
using Progress = std::function<void(size_t)>;
// Serialize read-modify-write operations on launcher.json with install and rollback.
inline std::mutex launcherConfigMutex;
inline void require(bool condition, const string& error) {
    if (!condition) throw std::runtime_error(error);
}
bool linked(const fs::path& path);
constexpr size_t fileLimit=512u*1024*1024;
constexpr size_t metadataLimit=1024u*1024;
inline string readFile(const fs::path& path,size_t limit=fileLimit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    require(bool(in), "Cannot read " + path.u8string());
    auto length=in.tellg();
    require(length>=0 && length<=std::streamoff(limit),"Unexpected file size");
    string data(static_cast<size_t>(length),0);
    in.seekg(0);
    require(bool(in.read(data.data(),length)),"Cannot read "+path.u8string());
    return data;
}
inline void writeFile(const fs::path& path, const string& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), data.size());
    out.close();
    require(bool(out), "Cannot write " + path.u8string());
}
#ifdef _WIN32
inline const string systemName="windows", launcher="qla-launcher.exe", suffix=".exe";
#else
inline const string systemName="linux", launcher="qla-launcher";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
inline const string arch="arm64";
#else
inline const string arch="x86_64";
#endif
#ifndef _WIN32
inline const string suffix="."+arch;
#endif
inline constexpr const char launcherVersion[]="1.0.8";
string sha(const string&);
string download(const string&, size_t, Progress);
string quakeHubPage(long& retryAfter);
vector<fs::path> steamPaths(bool q3=false);
struct PackPlan {
    fs::path source, destination;
    vector<int> files;
    size_t bytes=0;
    int installed=0, conflicts=0, invalid=0;
};
bool hasStockPacks(const fs::path& root);
PackPlan findPacks(const fs::path& root,const fs::path& selected={});
void copyPacks(const PackPlan& plan,Progress progress);
string clientVersion(const fs::path&);
void shortcut(const fs::path&);
void launch(const fs::path&, const vector<string>&);
void focusClient(const fs::path&);
void launchClient(const fs::path&, const vector<string>&);
bool clientRunning();
enum class LauncherEvent : char { None, Show='S', Replace='R', QuitActive='Q', QuitBackground='B' };
bool claimLauncher();
void releaseLauncher();
void retireLauncher();
LauncherEvent launcherEvent();
struct SDL_Window;
void showLauncher(SDL_Window* window);
void restoreLauncher(SDL_Window* window,LauncherEvent event);
void trackClientFocus(bool reset);
bool gameAlive();
bool gameLocked();
bool gameConnect(const string& address);
enum class LaunchMode { Minimize, KeepOpen, Close };
struct Options {
    string profile;
    std::map<string,int> profileGroups;
    LaunchMode launchMode=LaunchMode::Minimize;
    bool restoreOnExit=true;
    std::set<string> seenFeatures;
    fs::path root;
    bool vulkan=true, desktop=true, automatic=false, viaLauncher=true;
    std::optional<servers::Snapshot> launchServer;
};
void saveSettings(const Options&);
void loadSettings(Options&);
enum class Action { Quit, Play, Update, Retry };
struct CloseLauncher {};
vector<string> pathLines(const string& path);
struct Status {
    string title="Checking for updates", detail;
    bool error=false, update=false;
    string installed="-",available="-";
    size_t bytes=0;
    bool offline=false, fresh=false;
    static Status unavailable(bool playable) {
        Status s{"Update server unavailable",playable?"Ready to play":"Client not installed",true};
        s.offline=true;
        return s;
    }
};
Action home(const std::function<Status()>& poll,bool playable,Options&,
            const std::function<void()>& start={},
            const std::function<void()>& recheck={},
            const std::function<bool(Progress)>& install={});
Action browserHome(const std::function<Status()>&,bool,Options&,vector<string>&,
                   const std::function<void()>& start={},
                   const std::function<bool(Progress)>& install={},
                   const std::function<void()>& recheck={},bool started=false);
inline bool safeClient(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file,ec) && !ec && !linked(file);
}
inline bool hasGameData(const fs::path& root) {
    if(root.empty()) return false;
    for(auto dir:{"baseqz","baseq3"})
        if(!linked(root/dir) && safeClient(root/dir/"pak00.pk3")) return true;
    return false;
}
inline bool hasClient(const fs::path& dir) {
    return !dir.empty() && (safeClient(dir/("qla"+suffix)) ||
        safeClient(dir/("qla-vulkan"+suffix)));
}
inline bool presentFile(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file,ec) && !ec;
}
bool setupDialog(Options&);
enum class ImportResult { Done, Skipped, Closed };
ImportResult importOffer(const fs::path& root,const fs::path& selected={},bool manual=false);
bool transfer(const std::function<void(Progress)>&, size_t,const Status&,Options&);
void notify(const string&);
