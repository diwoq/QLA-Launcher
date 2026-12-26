#include "servers.h"
#include "launcher.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#endif
#include <set>
#include <future>
#include <sstream>
#include <mutex>
#include <json.hpp>

namespace servers {
using namespace std;
using namespace std::chrono_literals;

vector<Endpoint> steamDirectory();

static vector<Endpoint> master(const char* host,unsigned port,int protocol) {
#ifdef _WIN32
    struct Session {
        Session(){ WSADATA d; require(WSAStartup(MAKEWORD(2,2),&d)==0,"Winsock unavailable"); }
        ~Session(){ WSACleanup(); }
    } session;
#endif
    addrinfo hints{},*raw=nullptr;
    hints.ai_family=AF_INET;
    hints.ai_socktype=SOCK_DGRAM;
    require(getaddrinfo(host,nullptr,&hints,&raw)==0,"DNS lookup failed");
    unique_ptr<addrinfo,decltype(&freeaddrinfo)> addresses(raw,freeaddrinfo);
    string error="No master server address";
    int attempts=0;
    for(auto a=raw;a && attempts<2;a=a->ai_next,++attempts) {
        char ip[INET_ADDRSTRLEN];
        if(!inet_ntop(AF_INET,&reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr,ip,sizeof ip)) continue;
        try {
            auto result=discover(protocol?Game::Q3A:Game::QL,{ip,port},protocol,2500ms);
            if(!result.empty()) return result;
            error="Empty master list";
        } catch(const runtime_error& e) { error=e.what(); }
    }
    throw runtime_error(error);
}

// Only the public directory is restricted. Direct Connect also supports a LAN.
static bool publicServer(const Endpoint& ep) {
    unsigned a,b;
    char dot;
    istringstream input(ep.ip);
    if(!(input>>a>>dot>>b)) return false;
    return a && a!=10 && a!=127 && a<224 && !(a==169 && b==254)
        && !(a==172 && b>=16 && b<=31) && !(a==192 && b==168)
        && !(a==100 && b>=64 && b<=127) && !(a==198 && (b==18 || b==19));
}

// Called under the QL lookup lock. Cache failures too, including malformed replies.
static const vector<Endpoint>& quakeHub() {
    using Clock=chrono::steady_clock;
    static Clock::time_point next;
    static vector<Endpoint> cached;
    static string error;
    if(Clock::now()>=next) {
        long retryAfter=0;
        try {
            auto data=nlohmann::json::parse(quakeHubPage(retryAfter));
            auto& rows=data.at("servers");
            require(rows.is_array(),"Invalid server list");
            vector<Endpoint> fresh;
            for(const auto& row:rows) {
                if(fresh.size()>=16384) break;
                auto address=row.find("address");
                if(address==row.end() || !address->is_string()) continue;
                try {
                    auto ep=parseEndpoint(address->get<string>());
                    if(publicServer(ep)) fresh.push_back(ep);
                } catch(const runtime_error&) {}
            }
            require(!fresh.empty(),"No public QL addresses");
            cached=move(fresh);
            error.clear();
        } catch(const exception& e) { error=e.what(); }
        next=Clock::now()+chrono::seconds(max(90L,retryAfter));
    }
    if(!error.empty()) throw runtime_error(error);
    return cached;
}

Directory directory(Game game) {
    Directory result;
    set<pair<string,unsigned>> known;
    auto merge=[&](const vector<Endpoint>& endpoints){
        for(auto& ep:endpoints)
            if(publicServer(ep) && known.emplace(ep.ip,ep.port).second)
                result.targets.push_back({game,ep});
    };
    if(game==Game::QL) {
        static mutex qlLock;
        lock_guard<mutex> lock(qlLock);
        try {
            merge(steamDirectory());
            require(!result.targets.empty(),"No public QL addresses");
        } catch(const exception& e) { result.warnings.push_back(string("Steam: ")+e.what()); }
        if(result.targets.empty()) {
            try {
                merge(quakeHub());
                result.fromQuakeHub=!result.targets.empty();
            } catch(const exception& e) { result.warnings.push_back(string("QuakeHub: ")+e.what()); }
        }
    } else {
        vector<pair<string,future<vector<Endpoint>>>> jobs;
        for(auto host:{"master.quake3arena.com","master.ioquake3.org"})
            for(int protocol:{68,71})
                jobs.emplace_back(string(host)+" "+to_string(protocol),
                    async(launch::async,master,host,27950,protocol));
        for(auto& job:jobs) {
            try { merge(job.second.get()); }
            catch(const exception& e) { result.warnings.push_back(job.first+": "+e.what()); }
        }
    }
    if(result.targets.empty()) result.warnings.push_back("No public servers returned");
    return result;
}
}
