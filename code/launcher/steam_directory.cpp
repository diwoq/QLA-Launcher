#include "launcher.h"
#include <SDL3/SDL.h>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace servers {
namespace {
using namespace std::chrono_literals;

// Same 64-bit SteamClient017 / SteamMatchMakingServers002 ABI as QLA.
// Only read the address prefix of gameserveritem_t (host byte order).
struct Address {
    uint16_t connectionPort,queryPort;
    uint32_t ip;
};
struct FilterPair { char key[256],value[256]; };
struct Response {
    virtual void responded(void*,int) {}
    virtual void failed(void*,int) {}
    virtual void complete(void*,int) {}
};

template<class R,class... Args>
R call(void* object,int slot,Args... args) {
    auto table=*static_cast<void***>(object);
    return reinterpret_cast<R(*)(void*,Args...)>(table[slot])(object,args...);
}

using Factory=void*(*)(const char*,int*);
Factory loadClient() {
#ifdef _WIN32
    wchar_t file[32768];
    DWORD error=ERROR_FILE_NOT_FOUND;
    for(bool active:{true,false}) {
        DWORD bytes=sizeof file;
        if(RegGetValueW(HKEY_CURRENT_USER,active?L"Software\\Valve\\Steam\\ActiveProcess":L"Software\\Valve\\Steam",
                active?L"SteamClientDll64":L"SteamPath",RRF_RT_REG_SZ,nullptr,file,&bytes)!=ERROR_SUCCESS) continue;
        fs::path path(file);
        if(!active) path/=L"steamclient64.dll";
        if(!path.is_absolute() || path.root_name().native().size()!=2 ||
           _wcsicmp(path.filename().c_str(),L"steamclient64.dll")) continue;
        // Resolve Steam's sibling DLLs without changing the process-wide DLL path.
        auto module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module) { error=GetLastError(); continue; }
        auto create=reinterpret_cast<Factory>(GetProcAddress(module,"CreateInterface"));
        if(create) return create;
        error=GetLastError();
        FreeLibrary(module);
    }
    throw std::runtime_error("Cannot load steamclient64.dll (Windows error "+std::to_string(error)+")");
#else
    if(auto home=std::getenv("HOME"); home && fs::path(home).is_absolute()) {
        for(auto name:{".steam/sdk64/steamclient.so",".steam/steam/linux64/steamclient.so",
                       ".local/share/Steam/linux64/steamclient.so",
                       ".var/app/com.valvesoftware.Steam/.local/share/Steam/linux64/steamclient.so"})
            if(auto lib=SDL_LoadObject((fs::path(home)/name).c_str())) {
                if(auto create=SDL_LoadFunction(lib,"CreateInterface")) return reinterpret_cast<Factory>(create);
                SDL_UnloadObject(lib);
            }
    }
#endif
    return nullptr;
}

struct AppScope {
    std::optional<string> previous;
    AppScope() {
        if(auto value=SDL_getenv_unsafe("SteamAppId")) previous=value;
        require(SDL_setenv_unsafe("SteamAppId","282440",1)==0,"Cannot set SteamAppId");
    }
    ~AppScope() {
        if(previous) SDL_setenv_unsafe("SteamAppId",previous->c_str(),1);
        else SDL_unsetenv_unsafe("SteamAppId");
    }
};

struct Connection {
    void* client=nullptr;
    int pipe=0,user=0;
    ~Connection() {
        if(user) call<void>(client,4,pipe,user);
        if(pipe) call<bool>(client,1,pipe);
        if(client) call<bool>(client,22); // BShutdownIfAllPipesClosed
    }
};
struct Request {
    void* servers;
    void* handle;
    ~Request() { if(handle) call<void>(servers,6,handle); }
};
}

vector<Endpoint> steamDirectory() {
#if defined(__x86_64__) || defined(_M_X64)
    // Keep the module resident. Steam may retain internal worker threads.
    static Factory create=nullptr;
    Connection connection;
    {
        AppScope app;
        if(!create) create=loadClient();
        require(create,"Steam client library unavailable");
        connection.client=create("SteamClient017",nullptr);
        require(connection.client,"SteamClient017 unavailable");
        connection.pipe=call<int>(connection.client,0);
        require(connection.pipe!=0,"Steam is not running");
        connection.user=call<int>(connection.client,2,connection.pipe);
        require(connection.user!=0,"Steam is not signed in");
    }
    auto utils=call<void*>(connection.client,9,connection.pipe,"SteamUtils007");
    require(utils && call<unsigned>(utils,9)==282440,"Unexpected Steam AppID");
    auto servers=call<void*>(connection.client,11,connection.user,connection.pipe,"SteamMatchMakingServers002");
    require(servers,"Steam matchmaking unavailable");
    FilterPair filter{"gamedir","baseq3"};
    auto ptr=&filter;
    Response response;
    Request request{servers,call<void*>(servers,0,282440u,&ptr,1u,&response)};
    require(request.handle,"Steam list request failed");
    using Clock=std::chrono::steady_clock;
    auto deadline=Clock::now()+5s;
    auto changed=Clock::now();
    int count=0;
    do {
        call<void>(connection.client,19); // RunFrame
        int current=call<int>(servers,11,request.handle);
        if(current!=count) { count=current; changed=Clock::now(); }
        if(!call<bool>(servers,10,request.handle) || (count>0 && Clock::now()-changed>=800ms)) break;
        std::this_thread::sleep_for(50ms);
    } while(Clock::now()<deadline);
    vector<Endpoint> result;
    for(int i=0;i<count && i<16384;++i) {
        auto address=call<const Address*>(servers,7,request.handle,i);
        if(!address || !address->queryPort) continue;
        auto ip=address->ip;
        result.push_back({std::to_string(ip>>24)+"."+std::to_string((ip>>16)&255)+"."+
                          std::to_string((ip>>8)&255)+"."+std::to_string(ip&255),address->queryPort});
    }
    return result;
#else
    throw std::runtime_error("Steam directory requires x86-64");
#endif
}
}
