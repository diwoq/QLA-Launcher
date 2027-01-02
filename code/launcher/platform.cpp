#include "launcher.h"
#include <SDL3/SDL.h>
#include <regex>
#include <sstream>
#include <iomanip>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <shlobj.h>
#include <shobjidl.h>
#else
#include <curl/curl.h>
#include <openssl/sha.h>
#include <unistd.h>
#include <sys/file.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <errno.h>
#endif

#ifdef _WIN32
void clipWindow(SDL_Window* window,int width,int height,int radius) {
    auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
        SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    if(!hwnd) return;
    if(radius<=0) {
        SetWindowRgn(hwnd,nullptr,TRUE);
        return;
    }
    auto region=CreateRoundRectRgn(0,0,width+1,height+1,radius*2,radius*2);
    if(region && !SetWindowRgn(hwnd,region,TRUE)) DeleteObject(region);
}
#endif

#ifdef _WIN32
static DWORD launchedPid=0;
static bool clientHadFocus=false;

static void activateWindow(HWND window) {
    ShowWindow(window,SW_RESTORE);
    BringWindowToTop(window);
    SetForegroundWindow(window);
    auto foreground=GetForegroundWindow();
    if(foreground && foreground!=window) {
        auto current=GetCurrentThreadId();
        auto other=GetWindowThreadProcessId(foreground,nullptr);
        if(other && AttachThreadInput(current,other,TRUE)) {
            SetForegroundWindow(window);
            AttachThreadInput(current,other,FALSE);
        }
    }
}
#endif

// Windows selects another foreground window as the game window disappears.
// Remember focus while the game window is still visible, before process exit.
void trackClientFocus(bool reset) {
#ifdef _WIN32
    static HWND lastClient=nullptr;
    if(reset) lastClient=nullptr;
    auto foreground=GetForegroundWindow();
    DWORD pid=0;
    if(foreground) GetWindowThreadProcessId(foreground,&pid);
    if(pid && pid==launchedPid) lastClient=foreground;
    else if(foreground && lastClient && IsWindowVisible(lastClient)) lastClient=nullptr;
    clientHadFocus=lastClient!=nullptr;
#else
    (void)reset;
#endif
}

void showLauncher(SDL_Window* window) {
#ifdef _WIN32
    auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
        SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    if(hwnd){activateWindow(hwnd);return;}
#endif
    if(SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window);
    SDL_RaiseWindow(window);
}

void restoreLauncher(SDL_Window* window,LauncherEvent event) {
#ifdef _WIN32
    auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
        SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    if(hwnd) {
        if(event==LauncherEvent::QuitActive || (event==LauncherEvent::None && clientHadFocus)) activateWindow(hwnd);
        else ShowWindow(hwnd,SW_SHOWNOACTIVATE);
        return;
    }
#endif
    if(event==LauncherEvent::QuitBackground) SDL_RestoreWindow(window);
    else showLauncher(window);
}

// A single per-session listener handles repeat launches and early game exits.
// Only fixed commands are accepted. No paths or executable arguments cross this channel.
namespace {
#ifdef _WIN32
struct Signal { LauncherEvent event; const wchar_t* name; HANDLE handle=nullptr; };
Signal signals[]={
    {LauncherEvent::Show,L"Local\\QLA-launcher-show"},
    {LauncherEvent::Replace,L"Local\\QLA-launcher-replace"},
    {LauncherEvent::QuitActive,L"Local\\QLA-launcher-quit-active"},
    {LauncherEvent::QuitBackground,L"Local\\QLA-launcher-quit-background"}
};
#elif defined(__linux__)
int listener=-1;
sockaddr_un launcherAddress(){
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    SDL_snprintf(addr.sun_path+1,sizeof(addr.sun_path)-1,"qla-launcher-%u",unsigned(getuid()));
    return addr;
}
#endif

bool signalLauncher(LauncherEvent event){
#ifdef _WIN32
    for(auto& s:signals) if(s.event==event){
        auto handle=OpenEventW(EVENT_MODIFY_STATE,FALSE,s.name);
        if(!handle) return false;
        bool sent=SetEvent(handle)!=0;
        CloseHandle(handle);
        return sent;
    }
#elif defined(__linux__)
    auto addr=launcherAddress();
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0);
    if(fd<0) return false;
    bool sent=sendto(fd,&event,1,MSG_DONTWAIT,(sockaddr*)&addr,sizeof(addr))==1;
    close(fd);
    return sent;
#endif
    return false;
}
}

void releaseLauncher(){
#ifdef _WIN32
    for(auto& s:signals) if(s.handle){CloseHandle(s.handle);s.handle=nullptr;}
#elif defined(__linux__)
    if(listener>=0){close(listener);listener=-1;}
#endif
}

bool claimLauncher(){
#ifdef _WIN32
    for(auto& s:signals){
        s.handle=CreateEventW(nullptr,FALSE,FALSE,s.name);
        auto existing=GetLastError()==ERROR_ALREADY_EXISTS;
        require(s.handle!=nullptr,"Cannot create launcher event");
        if(s.event==LauncherEvent::Show && existing){
            SetEvent(s.handle);
            releaseLauncher();
            return false;
        }
    }
#elif defined(__linux__)
    auto addr=launcherAddress();
    listener=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    int enabled=1;
    require(listener>=0 && setsockopt(listener,SOL_SOCKET,SO_PASSCRED,&enabled,sizeof(enabled))==0,
            "Cannot create launcher socket");
    if(bind(listener,(sockaddr*)&addr,sizeof(addr))<0){
        bool busy=errno==EADDRINUSE;
        releaseLauncher();
        require(busy && signalLauncher(LauncherEvent::Show),"Cannot contact launcher");
        return false;
    }
#endif
    return true;
}

void retireLauncher(){
    if(!signalLauncher(LauncherEvent::Replace)) return;
    for(int i=0;i<100;i++){
        SDL_Delay(50);
        if(!signalLauncher(LauncherEvent::Replace)) return;
    }
    throw std::runtime_error("Close the running launcher and retry the upgrade");
}

LauncherEvent launcherEvent(){
#ifdef _WIN32
    for(auto& s:signals)
        if(s.handle && WaitForSingleObject(s.handle,0)==WAIT_OBJECT_0) return s.event;
#elif defined(__linux__)
    if(listener<0) return LauncherEvent::None;
    LauncherEvent event{};
    iovec data{&event,1};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(ucred))]{};
    msghdr msg{};
    msg.msg_iov=&data;msg.msg_iovlen=1;
    msg.msg_control=control;msg.msg_controllen=sizeof(control);
    if(recvmsg(listener,&msg,MSG_DONTWAIT)==1){
        auto c=CMSG_FIRSTHDR(&msg);
        if(c && c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_CREDENTIALS &&
           c->cmsg_len>=CMSG_LEN(sizeof(ucred)) && reinterpret_cast<ucred*>(CMSG_DATA(c))->uid==getuid())
            return event;
    }
#endif
    return LauncherEvent::None;
}

// Directory junctions on Windows are not necessarily reported as symlinks.
bool linked(const fs::path& path) {
#ifdef _WIN32
    auto attr=GetFileAttributesW(path.c_str());
    if(attr!=INVALID_FILE_ATTRIBUTES) return (attr&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
    auto error=GetLastError();
    return error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND;
#else
    return fs::is_symlink(path);
#endif
}

// A failed attempt must release every lock before Retry in the same process.
struct InstallLock {
#ifdef _WIN32
    HANDLE handle=nullptr;
    ~InstallLock(){if(handle) CloseHandle(handle);}
#else
    vector<int> descriptors;
    ~InstallLock(){for(int fd:descriptors) close(fd);}
#endif
};

std::shared_ptr<void> lockInstall(const fs::path& state) {
    auto guard=std::make_shared<InstallLock>();
#ifdef _WIN32
    guard->handle=CreateMutexW(nullptr,FALSE,L"Local\\QLA-update");
    require(guard->handle && GetLastError()!=ERROR_ALREADY_EXISTS,"Another QLA update is in progress");
    auto game=OpenMutexW(SYNCHRONIZE,FALSE,L"Local\\qla-game");
    if(game) CloseHandle(game);
    require(!game && GetLastError()==ERROR_FILE_NOT_FOUND,"Close QLA before updating");
#else
    auto lock=[&](const fs::path& file,int flags,const char* error){
        int fd=open(file.c_str(),flags|O_CLOEXEC|O_NOFOLLOW);
        if(fd<0 && errno==ENOENT && !(flags&O_DIRECTORY)) return;
        if(fd>=0) guard->descriptors.push_back(fd);
        require(fd>=0 && flock(fd,LOCK_EX|LOCK_NB)==0,error);
    };
    lock(state,O_RDONLY|O_DIRECTORY,"Another QLA update is in progress");
    if(auto dir=getenv("XDG_RUNTIME_DIR")) lock(fs::path(dir)/"qla-game.lock",O_RDWR,"Close QLA before updating");
    lock(fs::temp_directory_path()/("qla-game-"+std::to_string(getuid())+".lock"),O_RDWR,"Close QLA before updating");
#endif
    return guard;
}

string installerId() {
#ifdef _WIN32
    return std::to_string(GetCurrentProcessId());
#else
    return std::to_string(getpid());
#endif
}

void waitForInstaller(const string& id) {
#ifdef _WIN32
    // Windows keeps the previous image locked as long as its UI is alive.
    HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,std::stoul(id));
    if(process) {
        WaitForSingleObject(process,INFINITE);
        CloseHandle(process);
    }
#endif
}

string sha(const string& data) {
    unsigned char hash[32];
#ifdef _WIN32
    BCRYPT_ALG_HANDLE alg=nullptr;
    require(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0,"SHA256");
    auto status=BCryptHash(alg,nullptr,0,(PUCHAR)data.data(),(ULONG)data.size(),hash,32);
    BCryptCloseAlgorithmProvider(alg,0);
    require(status==0,"SHA256");
#else
    require(SHA256((const unsigned char*)data.data(),data.size(),hash)!=nullptr,"SHA256");
#endif
    std::ostringstream s;
    for (auto b: hash) s<<std::hex<<std::setw(2)<<std::setfill('0')<<int(b);
    return s.str();
}

static string httpsGet(const string& domain,const string& path,size_t limit,Progress progress,long* retryAfter=nullptr) {
    string body;
    const int timeout=progress?30000:domain=="github.com"?2000:8000;
#ifdef _WIN32
    struct Handle {
        HINTERNET h;
        ~Handle(){if(h) WinHttpCloseHandle(h);}
    };
    Handle session{WinHttpOpen(L"QLA",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0)};
    require(session.h && WinHttpSetTimeouts(session.h,timeout,timeout,timeout,timeout),"WinHTTP");
    Handle host{WinHttpConnect(session.h,std::wstring(domain.begin(),domain.end()).c_str(),443,0)};
    Handle req{WinHttpOpenRequest(host.h,L"GET",std::wstring(path.begin(),path.end()).c_str(),
        nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
    DWORD code=0,len=sizeof(code);
    require(req.h && WinHttpSendRequest(req.h,nullptr,0,nullptr,0,0,0) &&
        WinHttpReceiveResponse(req.h,nullptr) &&
        WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
            nullptr,&code,&len,nullptr),domain+" request failed");
    if(retryAfter && code==429) {
        DWORD seconds=0;
        len=sizeof seconds;
        if(WinHttpQueryHeaders(req.h,WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_NUMBER,
                nullptr,&seconds,&len,nullptr)) *retryAfter=long(std::min(seconds,86400UL));
    }
    require(code==200,domain+" HTTP "+std::to_string(code));
    char buf[65536];
    DWORD n;
    for (;;) {
        require(WinHttpReadData(req.h,buf,sizeof(buf),&n),"Download failed");
        if (!n) break;
        require(body.size()+n<=limit,"Unexpected download size");
        body.append(buf,n);
        if (progress) progress(n);
    }
#else
    struct Sink {string& body; size_t limit; Progress& progress;} sink{body,limit,progress};
    auto write=+[](char* p,size_t size,size_t count,void* context)->size_t{
        auto& dst=*static_cast<Sink*>(context);
        size_t n=size*count;
        if(n>dst.limit-dst.body.size()) return 0;
        try {
            dst.body.append(p,n);
            if(dst.progress) dst.progress(n);
        } catch(...) {return 0;}
        return n;
    };
    CURL* c=curl_easy_init();
    require(c,"curl");
    curl_easy_setopt(c,CURLOPT_URL,("https://"+domain+path).c_str());
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,write);
    curl_easy_setopt(c,CURLOPT_WRITEDATA,&sink);
    curl_easy_setopt(c,CURLOPT_FAILONERROR,1L);
    curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,1L);
    curl_easy_setopt(c,CURLOPT_REDIR_PROTOCOLS,CURLPROTO_HTTPS);
    curl_easy_setopt(c,CURLOPT_TIMEOUT_MS,progress?600000L:long(timeout));
    auto result=curl_easy_perform(c);
    long status=0;
    curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);
#if LIBCURL_VERSION_NUM >= 0x074200
    if(retryAfter && status==429) {
        curl_off_t seconds=0;
        if(curl_easy_getinfo(c,CURLINFO_RETRY_AFTER,&seconds)==CURLE_OK)
            *retryAfter=long(std::min<curl_off_t>(seconds,86400));
    }
#endif
    curl_easy_cleanup(c);
    if(status>=400) throw std::runtime_error(domain+" HTTP "+std::to_string(status));
    require(result==CURLE_OK,curl_easy_strerror(result));
#endif
    return body;
}

string download(const string& path,size_t limit,Progress progress) {
    return httpsGet("github.com",path,limit,progress);
}

string configAsset(const string& path,size_t limit) {
    return httpsGet("raw.githubusercontent.com","/diwoq/QLA-Launcher/main/config-center/"+path,limit,{});
}

string quakeHubPage(long& retryAfter) {
    return httpsGet("quakehub.net","/api/v1/servers/ql",8*1024*1024,{},&retryAfter);
}

string clientVersion(const fs::path& root) {
#ifdef _WIN32
    for(auto name:{L"qla.exe",L"qla-vulkan.exe"}) {
        auto exe=root/name;
        DWORD unused=0;
        auto size=GetFileVersionInfoSizeW(exe.c_str(),&unused);
        if(!size) continue;
        vector<unsigned char> data(size);
        if(!GetFileVersionInfoW(exe.c_str(),0,size,data.data())) continue;
        void* value=nullptr;
        UINT length=0;
        if(VerQueryValueW(data.data(),L"\\StringFileInfo\\040904B0\\ProductVersion",
                          &value,&length) && length>1)
            return fs::path(static_cast<const wchar_t*>(value)).u8string();
    }
#endif
    return "Unknown";
}

vector<fs::path> steamPaths(bool q3) {
    vector<fs::path> roots,libs,candidates,valid;
#ifdef _WIN32
    auto read=[](HKEY hive,const std::wstring& key,const wchar_t* name,DWORD view,vector<fs::path>& paths){
        wchar_t value[32768];
        DWORD length=sizeof(value);
        if(!RegGetValueW(hive,key.c_str(),name,RRF_RT_REG_SZ|view,nullptr,value,&length)
           && fs::path(value).is_absolute()) paths.emplace_back(value);
    };
    std::wstring key=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App ";
    for(DWORD view:{RRF_SUBKEY_WOW6432KEY,RRF_SUBKEY_WOW6464KEY}) {
        read(HKEY_LOCAL_MACHINE,key+(q3?L"2200":L"282440"),L"InstallLocation",view,candidates);
        read(HKEY_LOCAL_MACHINE,L"Software\\Valve\\Steam",L"InstallPath",view,roots);
    }
    for(auto name:{L"SteamPath",L"InstallPath"})
        read(HKEY_CURRENT_USER,L"Software\\Valve\\Steam",name,0,roots);
    for(auto var:{L"ProgramFiles(x86)",L"ProgramFiles"}) if(auto pf=_wgetenv(var)) {
        roots.push_back(fs::path(pf)/"Steam");
        if(q3) candidates.push_back(fs::path(pf)/"Quake III Arena");
    }
    if(q3) {
        if(auto app=_wgetenv(L"APPDATA")) candidates.push_back(fs::path(app)/"Quake3");
        if(auto drive=_wgetenv(L"SystemDrive")) candidates.push_back(fs::path(drive)/L"\\Quake3");
    }
#else
    if(q3) {
        if(auto home=getenv("HOME")) candidates.push_back(fs::path(home)/".q3a");
        for(auto path:{"/usr/share/games/quake3","/usr/local/games/quake3","/opt/quake3"})
            candidates.emplace_back(path);
    }
    if(auto home=getenv("HOME"))
        for(auto path:{".steam/steam",".local/share/Steam",".var/app/com.valvesoftware.Steam/.local/share/Steam"})
            roots.push_back(fs::path(home)/path);
#endif
    auto values=[](const fs::path& file,string key){
        vector<fs::path> paths;
        std::ifstream input(file);
        std::regex pattern("\""+key+"\"\\s+\"([^\"]+)\"",std::regex::icase);
        for(string line;std::getline(input,line);) {
            std::smatch match;
            if(std::regex_search(line,match,pattern))
                paths.push_back(fs::u8path(std::regex_replace(match[1].str(),std::regex("\\\\\\\\"),"\\")));
        }
        return paths;
    };
    for(auto& root:roots) {
        libs.push_back(root);
        for(auto file:{"steamapps/libraryfolders.vdf","config/libraryfolders.vdf"})
            for(auto& lib:values(root/file,"path")) if(lib.is_absolute()) libs.push_back(lib);
    }
    for(auto& lib:libs) for(auto folder:{"steamapps","SteamApps"}) {
        auto apps=lib/folder;
        std::error_code error;
        if(!fs::is_directory(apps,error)) continue;
        for(auto& name:values(apps/(q3?"appmanifest_2200.acf":"appmanifest_282440.acf"),"installdir"))
            if(name==name.filename() && name!=".." && name!=".") candidates.push_back(apps/"common"/name);
        candidates.push_back(apps/"common"/(q3?"Quake 3 Arena":"Quake Live"));
    }
    for(auto& dir:candidates) {
        std::error_code ec;
        if(q3 ? !fs::is_directory(dir/"baseq3",ec) : !hasGameData(dir)) continue;
        auto real=fs::canonical(dir,ec);
        if(!ec && std::none_of(valid.begin(),valid.end(),[&](const fs::path& path) {
            std::error_code ignored;
            return fs::equivalent(path,real,ignored);
        })) valid.push_back(real);
    }
    return valid;
}

#ifdef _WIN32
void windowsShortcut(const fs::path& exe,const fs::path& desktop) {
    struct Apartment {
        HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        ~Apartment(){if(SUCCEEDED(hr)) CoUninitialize();}
    } apartment;
    struct Link {
        IShellLinkW* shell=nullptr;
        IPersistFile* file=nullptr;
        ~Link(){if(file) file->Release(); if(shell) shell->Release();}
    };
    auto check=[](HRESULT hr,const string& step){
        if(FAILED(hr)) throw std::runtime_error(step+": "+std::system_category().message(hr));
    };
    fs::path available;
    for(int i=0;i<100;i++) {
        auto path=desktop/(i==0?"QLA.lnk":i==1?"QLA Launcher.lnk":
            "QLA Launcher ("+std::to_string(i)+").lnk");
        if(fs::is_symlink(path)) continue;
        if(!fs::exists(path)) {
            if(available.empty()) available=path;
            if(i>=1) break;
            continue;
        }
        // Keep custom client shortcuts, including ones with renderer arguments.
        Link existing;
        check(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&existing.shell)),"Open shortcut");
        check(existing.shell->QueryInterface(IID_PPV_ARGS(&existing.file)),"Read shortcut");
        wchar_t current[32768]={};
        std::error_code ec;
        if(SUCCEEDED(existing.file->Load(path.c_str(),STGM_READ)) &&
           SUCCEEDED(existing.shell->GetPath(current,32768,nullptr,SLGP_RAWPATH)) &&
           fs::equivalent(exe,current,ec)) return;
    }
    require(!available.empty(),"No free desktop shortcut name");
    Link link;
    check(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&link.shell)),"Create shortcut");
    check(link.shell->QueryInterface(IID_PPV_ARGS(&link.file)),"Prepare shortcut");
    check(link.shell->SetPath(exe.c_str()),"Set launcher path");
    check(link.shell->SetWorkingDirectory(exe.parent_path().c_str()),"Set game folder");
    check(link.shell->SetIconLocation(exe.c_str(),0),"Set QLA icon");
    check(link.file->Save(available.c_str(),TRUE),"Save "+available.u8string());
}
#endif

void shortcut(const fs::path& root) {
    auto exe=root/launcher;
#ifdef _WIN32
    PWSTR desktop=nullptr;
    require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop,0,nullptr,&desktop)),"Desktop unavailable");
    fs::path folder(desktop);
    CoTaskMemFree(desktop);
    windowsShortcut(exe,folder);
#else
    auto desktop=SDL_GetUserFolder(SDL_FOLDER_DESKTOP);
    require(desktop,"Desktop unavailable");
    auto file=fs::path(desktop)/"QLA.desktop";
    require(!fs::exists(file) && !fs::is_symlink(file),"QLA.desktop already exists");
    require(exe.string().find_first_of("\r\n\"\\$%"+string(1,char(96)))==string::npos,"Unsupported desktop path");
    writeFile(file,"[Desktop Entry]\nType=Application\nName=QLA\nExec=\""+exe.string()+"\"\nTerminal=false\n");
    fs::permissions(file,fs::perms::owner_exec,fs::perm_options::add);
#endif
}

#ifdef _WIN32
static HWND clientWindow=nullptr;
static BOOL CALLBACK findClientWindow(HWND hwnd,LPARAM) {
    DWORD pid=0;
    GetWindowThreadProcessId(hwnd,&pid);
    if(pid!=launchedPid || !IsWindowVisible(hwnd) || GetWindow(hwnd,GW_OWNER)) return TRUE;
    clientWindow=hwnd;
    return FALSE;
}
static void raiseClientWindow() {
    if(!launchedPid) return;
    AllowSetForegroundWindow(launchedPid);
    for(int i=0;i<8 && !clientWindow;++i) {
        EnumWindows(findClientWindow,0);
        if(!clientWindow) Sleep(25);
    }
    if(!clientWindow) return;
    activateWindow(clientWindow);
    clientWindow=nullptr;
}
#endif

static SDL_Process* spawnProcess(const fs::path& exe,const vector<string>& args) {
    require(safeClient(exe),"Cannot start a missing or linked executable");
    fs::current_path(exe.parent_path());
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(),"QLA_LAUNCHER","1",true);
    string name=exe.u8string();
    vector<const char*> argv{name.c_str()};
    for(auto& a:args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    auto props=SDL_CreateProperties();
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,argv.data());
    SDL_SetBooleanProperty(props,SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN,true);
#ifdef _WIN32
    DWORD mode=GetThreadErrorMode();
    SetThreadErrorMode(mode|SEM_FAILCRITICALERRORS|SEM_NOOPENFILEERRORBOX,nullptr);
#endif
    auto child=SDL_CreateProcessWithProperties(props);
#ifdef _WIN32
    SetThreadErrorMode(mode,nullptr);
#endif
    SDL_DestroyProperties(props);
    require(child,string(SDL_GetError())+" ("+exe.u8string()+")");
#ifdef _WIN32
    launchedPid=DWORD(SDL_GetNumberProperty(SDL_GetProcessProperties(child),SDL_PROP_PROCESS_PID_NUMBER,0));
    if(launchedPid) AllowSetForegroundWindow(launchedPid);
#endif
    return child;
}

void launch(const fs::path& exe,const vector<string>& args) {
    SDL_DestroyProcess(spawnProcess(exe,args));
}

// Only track game processes. Destroying the handle leaves the game running.
static std::unique_ptr<SDL_Process,decltype(&SDL_DestroyProcess)> clientProcess(nullptr,SDL_DestroyProcess);

void launchClient(const fs::path& exe,const vector<string>& args) {
    clientProcess.reset(spawnProcess(exe,args));
}

bool clientRunning() {
    if(clientProcess && SDL_WaitProcess(clientProcess.get(),false,nullptr)) clientProcess.reset();
    return clientProcess || gameLocked() || gameAlive();
}

void focusClient(const fs::path&) {
#ifdef _WIN32
    raiseClientWindow();
#else
    (void)0;
#endif
}

#ifdef _WIN32
static const wchar_t gamePipe[]=L"\\\\.\\pipe\\qla-game";

static bool openGamePipe(HANDLE& pipe,bool waitMissing=false) {
    auto deadline=GetTickCount64()+(waitMissing?1000:0);
    for(;;) {
        pipe=CreateFileW(gamePipe,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(pipe!=INVALID_HANDLE_VALUE) return true;
        auto error=GetLastError();
        if(error==ERROR_PIPE_BUSY) {
            WaitNamedPipeW(gamePipe,50);
        } else if(waitMissing && (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND)) {
            Sleep(20);
        } else return false;
        if(!waitMissing || GetTickCount64()>=deadline) return false;
    }
}

static bool pipeXfer(HANDLE pipe,bool write,void* data,DWORD size,DWORD& done) {
    OVERLAPPED ov{};
    ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!ov.hEvent) return false;
    BOOL ok=write?WriteFile(pipe,data,size,&done,&ov):ReadFile(pipe,data,size,&done,&ov);
    if(!ok && GetLastError()==ERROR_IO_PENDING) {
        if(WaitForSingleObject(ov.hEvent,1000)!=WAIT_OBJECT_0) {
            CancelIoEx(pipe,&ov);
            WaitForSingleObject(ov.hEvent,1000);
            CloseHandle(ov.hEvent);
            return false;
        }
        ok=GetOverlappedResult(pipe,&ov,&done,FALSE);
    }
    CloseHandle(ov.hEvent);
    return ok && done;
}
#else
static fs::path gameSocket() {
    if(auto dir=getenv("XDG_RUNTIME_DIR"); dir && dir[0]) return fs::path(dir)/"qla-game.sock";
    return fs::path("/tmp")/("qla-game-"+std::to_string(getuid())+".sock");
}

static int openGameSocket() {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0) return -1;
    timeval tv{1,0};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    auto path=gameSocket().string();
    if(path.size()>=sizeof(addr.sun_path)) {close(fd); return -1;}
    std::copy(path.begin(),path.end(),addr.sun_path);
    if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0) {
        close(fd);
        return -1;
    }
    return fd;
}
#endif

bool gameLocked() {
#ifdef _WIN32
    auto game=OpenMutexW(SYNCHRONIZE,FALSE,L"Local\\qla-game");
    if(game) {
        CloseHandle(game);
        return true;
    }
    return false;
#else
    auto held=[](const fs::path& file){
        int fd=open(file.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        if(fd<0) return false;
        bool locked=flock(fd,LOCK_EX|LOCK_NB)!=0;
        close(fd);
        return locked;
    };
    if(auto dir=getenv("XDG_RUNTIME_DIR"); dir && dir[0] && held(fs::path(dir)/"qla-game.lock")) return true;
    if(held(fs::temp_directory_path()/("qla-game-"+std::to_string(getuid())+".lock"))) return true;
    return held("/tmp/qla-game.lock");
#endif
}

bool gameAlive() {
#ifdef _WIN32
    if(WaitNamedPipeW(gamePipe,1)) return true;
    return GetLastError()==ERROR_SEM_TIMEOUT;
#else
    int fd=openGameSocket();
    if(fd<0) return false;
    close(fd);
    return true;
#endif
}

bool gameConnect(const string& address) {
    string request="CONNECT "+address+"\n", reply;
#ifdef _WIN32
    HANDLE pipe=INVALID_HANDLE_VALUE;
    require(openGamePipe(pipe,true),"The running game did not accept the server address");
    DWORD done=0;
    bool sent=pipeXfer(pipe,true,request.data(),DWORD(request.size()),done) && done==request.size();
    char buf[128];
    DWORD got=0;
    bool received=sent && pipeXfer(pipe,false,buf,sizeof(buf)-1,got);
    CloseHandle(pipe);
    require(received,"The running game did not accept the server address");
    reply.assign(buf,got);
#else
    int fd=openGameSocket();
    require(fd>=0,"The running game did not accept the server address");
    bool sent=send(fd,request.data(),request.size(),0)==ssize_t(request.size());
    char buf[128];
    ssize_t got=sent?recv(fd,buf,sizeof(buf)-1,0):-1;
    close(fd);
    require(got>0,"The running game did not accept the server address");
    reply.assign(buf,size_t(got));
#endif
    while(!reply.empty() && (reply.back()=='\n' || reply.back()=='\r')) reply.pop_back();
    return reply=="OK";
}
