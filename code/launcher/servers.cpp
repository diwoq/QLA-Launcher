#include "servers.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <bzlib.h>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <future>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace servers {
using namespace std;
using namespace std::chrono;
optional<int> Snapshot::humans() const {
    if(!occupied || !bots || *bots>*occupied) return {};
    return *occupied-*bots;
}
bool Snapshot::canNotify(int threshold) const {
    auto n=humans();
    return n && threshold>0 && *n<threshold && (!capacity || threshold<=*capacity);
}
bool Watch::subscribe(const Snapshot& s,int minimum) {
    if(!s.canNotify(minimum)) return false;
    threshold=minimum;
    armed=true;
    below=0;
    return true;
}
vector<Event> Watch::observe(const Snapshot& s) {
    vector<Event> events;
    if(s.capacity && *s.capacity>0 && s.occupied) {
        bool full=*s.occupied>=*s.capacity;
        if(slot && wasFull.value_or(false) && !full) {
            events.push_back(Event::SlotAvailable);
            slot=false;
        }
        wasFull=full;
    }
    if(auto humans=s.humans(); threshold && humans) {
        if(*humans<*threshold) {
            if(!armed && ++below>=2) armed=true;
        } else {
            below=0;
            if(armed) events.push_back(Event::Active);
            armed=false;
        }
    }
    return events;
}
vector<Event> Entry::apply(Update update) {
    error=move(update.error);
    if(!update.snapshot) return {};
    received=steady_clock::now();
    auto& fresh=*update.snapshot;
    cachedRoster=false;
    if(fresh.players) rosterTime=received;
    else if(last && last->players && last->map==fresh.map && fresh.occupied!=0 &&
            received-rosterTime<seconds(90)) {
        fresh.players=move(last->players);
        fresh.rules=move(last->rules);
        cachedRoster=true;
    }
    last=move(update.snapshot);
    return watch.observe(*last);
}
optional<int> Filter::count(const Snapshot& s) const {
    return ignoreBots?s.humans():s.occupied;
}
bool Filter::accepts(const Snapshot& s) const {
    return !(hideEmpty && count(s)==0) &&
        !(hideFull && s.occupied && s.capacity && *s.occupied>=*s.capacity) &&
        !(hideBotsOnly && s.occupied.value_or(0)>0 && s.humans()==0) &&
        !(hideLocked && s.locked.value_or(false));
}

namespace {
void check(bool ok,const char* message="Invalid server reply") {
    if(!ok) throw runtime_error(message);
}
#ifdef _WIN32
struct Winsock {
    Winsock(){ WSADATA d; check(WSAStartup(MAKEWORD(2,2),&d)==0,"Winsock unavailable"); }
    ~Winsock(){ WSACleanup(); }
};
#else
using SOCKET=int;
constexpr int INVALID_SOCKET=-1;
void closesocket(int fd){ close(fd); }
#endif
using Clock=steady_clock;
struct Timeout : runtime_error {
    Timeout():runtime_error("UDP timeout") {}
};
const string prefix(4,char(255));
struct Udp {
    SOCKET fd;
    milliseconds timeout;
    Clock::time_point deadline;
    Udp(const Udp&)=delete;
    Udp(const Endpoint& ep,milliseconds limit):timeout(limit) {
#ifdef _WIN32
        static Winsock init;
#endif
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        check(limit.count()>0 && limit<=seconds(30),"Invalid timeout");
        check(ep.port && ep.port<=65535 && ep.ip.find('\0')==string::npos &&
              inet_pton(AF_INET,ep.ip.c_str(),&addr.sin_addr)==1,"Invalid IPv4 endpoint");
        addr.sin_port=htons(static_cast<uint16_t>(ep.port));
        fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        check(fd!=INVALID_SOCKET,"Cannot open UDP socket");
        if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof addr)!=0) {
            closesocket(fd);
            throw runtime_error("Cannot connect UDP socket");
        }
    }
    ~Udp(){ closesocket(fd); }
    void request(const string& data) {
        deadline=Clock::now()+timeout;
        check(send(fd,data.data(),int(data.size()),0)==int(data.size()),"UDP send failed");
    }
    string receive(bool allowQuiet=false) {
        auto left=ceil<milliseconds>(deadline-Clock::now()).count();
        if(allowQuiet) {
            if(left<=0) return {};
            left=std::min<decltype(left)>(left,300);
        }
        if(left<=0) throw Timeout();
#ifdef _WIN32
        WSAPOLLFD pollfd{fd,POLLRDNORM,0};
        int ready=WSAPoll(&pollfd,1,int(left));
#else
        struct pollfd pollfd{fd,POLLIN,0};
        int ready=poll(&pollfd,1,int(left));
#endif
        check(ready>=0,"UDP poll failed");
        if(!ready && allowQuiet) return {};
        if(!ready) throw Timeout();
        string data(65536,0);
        int n=recv(fd,data.data(),int(data.size()),0);
        check(n>0,"UDP receive failed");
        data.resize(n);
        return data;
    }
};

struct Reader {
    string_view data;
    string_view take(size_t n) {
        check(n<=data.size());
        auto part=data.substr(0,n);
        data.remove_prefix(n);
        return part;
    }
    unsigned byte(){ return static_cast<unsigned char>(take(1)[0]); }
    unsigned word(){ auto lo=byte(); return lo+256*byte(); }
    uint32_t dword(){ auto lo=word(); return lo+(uint32_t(word())<<16); }
    string field(char end=0) {
        auto n=data.find(end);
        check(n!=string_view::npos);
        auto result=take(n);
        take(1);
        return string(result);
    }
};
optional<int> number(const string& text) {
    int value;
    auto end=text.data()+text.size();
    auto result=from_chars(text.data(),end,value);
    if(result.ec!=errc{} || result.ptr!=end || value<0) return {};
    return value;
}
map<string,string> quakeFields(string line) {
    map<string,string> fields;
    istringstream input(line);
    string key,value;
    check(input.get()=='\\');
    while(getline(input,key,'\\')) {
        check(!key.empty() && fields.size()<1024 && bool(getline(input,value,'\\')));
        fields[key]=value;
    }
    return fields;
}
void quake(Udp& socket,Snapshot& s,bool details,const string& token) {
    auto start=Clock::now();
    // Some Q3 mods never echo a challenge in statusResponse. Use the
    // engine's plain request on a dedicated, peer-connected UDP socket.
    socket.request(prefix+(details?string("getstatus"):"getinfo "+token));
    string packet=socket.receive();
    s.ping=int(duration_cast<milliseconds>(Clock::now()-start).count());
    Reader r{packet};
    check(r.field('\n')==prefix+(details?"statusResponse":"infoResponse"));
    string line(r.data.substr(0,r.data.find_first_of("\r\n\0",0,3)));
    auto fields=quakeFields(line);
    if(!details) check(fields["challenge"]==token,"Wrong Q3 challenge");
    s.gamePort=s.query.port;
    s.name=fields[details?"sv_hostname":"hostname"];
    s.map=fields["mapname"];
    s.protocol=number(fields["protocol"]);
    s.capacity=number(fields["sv_maxclients"]);
    s.mode=fields[details?"g_gametype":"gametype"];
    s.mod=fields["game"];
    if(s.mod.empty()) s.mod=fields["gamename"];
    auto locked=number(fields["g_needpass"]);
    if(!locked) locked=number(fields["needpass"]);
    if(locked) s.locked=*locked!=0;
    if(!details) {
        s.occupied=number(fields["clients"]);
        auto humans=number(fields["g_humanplayers"]);
        if(humans && s.occupied && *humans<=*s.occupied) s.bots=*s.occupied-*humans;
        if(s.occupied==0) s.bots=0;
        return;
    }
    check(r.data.find('\n')!=string_view::npos);
    r.field('\n');
    istringstream rows{string(r.data)};
    vector<Player> players;
    while(getline(rows,line)) {
        while(!line.empty() && (line.back()==0 || line.back()=='\r' || line.back()==' ')) line.pop_back();
        if(line.empty() || line[0]==0) continue;
        istringstream row(line);
        int score,ping;
        check(players.size()<256 && bool(row>>score>>ping));
        row>>ws;
        check(row.get()=='"');
        string name;
        getline(row,name);
        check(!name.empty() && name.back()=='"');
        name.pop_back();
        players.push_back({name,score,ping});
    }
    s.occupied=int(players.size());
    if(players.empty()) s.bots=0;
    s.players=move(players);
    s.rules=move(fields);
}

string sourcePacket(Udp& socket) {
    string packet=socket.receive();
    if(packet.compare(0,4,prefix)==0) return packet.substr(4);
    vector<optional<string>> parts;
    unsigned id=0,received=0,unpacked=0,checksum=0;
    for(;;) {
        Reader r{packet};
        check(r.dword()==0xfffffffeu);
        auto current=r.dword();
        auto count=r.byte(),index=r.byte();
        r.word(); // split size
        check(count && count<=64 && index<count && r.data.size()<=4096);
        if(parts.empty()) { parts.resize(count); id=current; }
        check(id==current && count==parts.size());
        if(!parts[index]) {
            if(!index && (id&0x80000000u)) {
                unpacked=r.dword();
                checksum=r.dword();
                check(unpacked && unpacked<=1024*1024,"Invalid A2S output size");
            }
            parts[index]=string(r.data);
            if(++received==count) break;
        }
        packet=socket.receive();
    }
    string joined;
    for(auto& part:parts) joined+=*part;
    if(unpacked) {
        string plain(unpacked,0);
        unsigned size=unpacked;
        check(BZ2_bzBuffToBuffDecompress(plain.data(),&size,joined.data(),unsigned(joined.size()),0,0)==BZ_OK
              && size==unpacked,"Invalid A2S compressed data");
        uint32_t crc=0xffffffffu;
        for(unsigned char c:plain) {
            crc^=c;
            for(int bit=0;bit<8;++bit) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
        }
        check(~crc==checksum,"A2S checksum mismatch");
        joined.swap(plain);
    }
    if(joined.compare(0,4,prefix)==0) joined.erase(0,4);
    return joined;
}
string a2s(Udp& socket,char command,char expected) {
    string base=prefix+command;
    if(command=='T') base+=string("Source Engine Query")+char(0);
    socket.request(command=='T'?base:base+prefix);
    string data=sourcePacket(socket);
    if(data.size()==5 && data[0]=='A') {
        socket.request(base+data.substr(1));
        data=sourcePacket(socket);
    }
    check(!data.empty() && data[0]==expected,"Unexpected A2S reply");
    return data.substr(1);
}
void source(Udp& socket,Snapshot& s,bool details) {
    auto start=Clock::now();
    auto info=a2s(socket,'T','I');
    s.ping=int(duration_cast<milliseconds>(Clock::now()-start).count());
    Reader r{info};
    r.byte(); // A2S version, not the game protocol
    s.name=r.field();
    s.map=r.field();
    s.mod=r.field();
    s.mode=r.field();
    r.word(); // legacy 16-bit app ID
    s.occupied=r.byte();
    s.capacity=r.byte();
    auto bots=int(r.byte());
    if(bots<=*s.occupied) s.bots=bots;
    r.take(2);
    s.locked=r.byte()!=0;
    r.byte();
    r.field();
    unsigned flags=r.data.empty()?0:r.byte();
    if(flags&128) {
        unsigned port=r.word();
        if(port) s.gamePort=port;
    }
    if(flags&16) r.take(8);
    if(flags&64) { r.word(); r.field(); }
    if(flags&32) s.rules["keywords"]=r.field();
    if(flags&1) {
        auto gameId=r.dword();
        r.dword();
        check((gameId&0xffffff)==282440,"Unexpected Steam game");
    }
    if(!details) return;
    try {
        auto body=a2s(socket,'U','D');
        Reader list{body};
        vector<Player> players;
        for(unsigned n=list.byte();n;--n) {
            list.byte();
            auto name=list.field();
            auto score=list.dword();
            list.take(4);
            players.push_back({name,static_cast<int32_t>(score),nullopt});
        }
        s.players=move(players);
    } catch(const runtime_error& e) { s.warnings.push_back(string("A2S_PLAYER: ")+e.what()); }
    try {
        auto body=a2s(socket,'V','E');
        Reader list{body};
        auto n=list.word();
        check(n<=4096);
        auto fields=s.rules;
        while(n--) {
            auto key=list.field();
            fields[key]=list.field();
        }
        if(!fields["g_gametype"].empty()) s.mode=fields["g_gametype"];
        s.protocol=number(fields["protocol"]);
        if(!fields["fs_game"].empty()) s.mod=fields["fs_game"];
        s.rules=move(fields);
    } catch(const runtime_error& e) { s.warnings.push_back(string("A2S_RULES: ")+e.what()); }
}
} // namespace

Endpoint parseEndpoint(const string& address) {
    auto separator=address.find(':');
    check(separator!=string::npos && address.size()<=21 && address.find('\0')==string::npos,
          "Expected IPv4:port");
    auto port=number(address.substr(separator+1));
    auto ip=address.substr(0,separator);
    in_addr binary{};
    check(port && *port && *port<=65535 && inet_pton(AF_INET,ip.c_str(),&binary)==1,
          "Invalid IPv4 endpoint");
    return {ip,unsigned(*port)};
}

Endpoint resolveDirect(const string& address) {
    constexpr auto invalid="Enter a domain or IPv4 address, optionally followed by :port";
    auto first=address.find_first_not_of(" \t");
    check(first!=string::npos,invalid);
    auto input=address.substr(first,address.find_last_not_of(" \t")-first+1);
    auto colon=input.find(':');
    auto host=input.substr(0,colon);
    auto port=colon==string::npos?optional<int>{27960}:number(input.substr(colon+1));
    check(port && *port>0 && *port<=65535,"Port must be between 1 and 65535");
    check(!host.empty() && host.size()<=253,invalid);
    if(host.find_first_not_of("0123456789.")==string::npos)
        return parseEndpoint(host+":"+to_string(*port));

    check(host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.")==string::npos,invalid);
    for(size_t start=0;start<host.size();) {
        auto end=host.find('.',start);
        if(end==string::npos) end=host.size();
        check(end>start && end-start<=63 && host[start]!='-' && host[end-1]!='-',invalid);
        start=end+1;
    }
#ifdef _WIN32
    Winsock session;
#endif
    addrinfo hints{},*raw=nullptr;
    hints.ai_family=AF_INET;
    hints.ai_socktype=SOCK_DGRAM;
    check(getaddrinfo(host.c_str(),nullptr,&hints,&raw)==0,"Could not resolve domain to IPv4");
    unique_ptr<addrinfo,decltype(&freeaddrinfo)> addresses(raw,freeaddrinfo);
    char ip[INET_ADDRSTRLEN];
    check(raw && inet_ntop(AF_INET,&reinterpret_cast<sockaddr_in*>(raw->ai_addr)->sin_addr,ip,sizeof ip),
          "No IPv4 address for this domain");
    return {ip,unsigned(*port)};
}

vector<Endpoint> quakeList(const string& html) {
    const string marker="steam://connect/";
    vector<Endpoint> entries;
    set<string> seen;
    size_t pos=0;
    while((pos=html.find(marker,pos))!=string::npos && entries.size()<16384) {
        pos+=marker.size();
        auto end=html.find_first_not_of("0123456789.:",pos);
        if(end==string::npos || end-pos>21 || (html[end]!='"' && html[end]!='\'')) continue;
        auto address=html.substr(pos,end-pos);
        try {
            auto ep=parseEndpoint(address);
            if(seen.insert(address).second) entries.push_back(ep);
        } catch(const runtime_error&) {}
    }
    return entries;
}

vector<string> connectArguments(const Snapshot& s) {
    check(s.gamePort && s.protocol,"Missing game port or protocol");
    check(s.game==Game::QL ? *s.protocol==91 : (*s.protocol==68 || *s.protocol==71),
          "Unsupported game protocol");
    auto address=s.query.ip+":"+to_string(*s.gamePort);
    parseEndpoint(address);
    return {"+connect",address};
}

Snapshot query(Game game,const Endpoint& ep,bool details,milliseconds timeout) {
    Udp socket(ep,timeout);
    Snapshot s{};
    s.game=game;
    s.query=ep;
    if(game==Game::QL) source(socket,s,details);
    else {
        static atomic<unsigned> sequence{0};
        auto token=to_string(++sequence);
        bool haveInfo=false;
        try {
            quake(socket,s,false,token);
            haveInfo=true;
        } catch(const runtime_error&) {
            if(!details) throw;
            s.ping.reset();
        }
        if(details) {
            Snapshot status{};
            status.query=ep;
            try {
                Udp roster(ep,timeout);
                try { quake(roster,status,true,{}); }
                catch(const Timeout&) {
                    if(timeout<milliseconds(750)) this_thread::sleep_for(milliseconds(750)-timeout);
                    quake(roster,status,true,{});
                }
            }
            catch(const runtime_error& e) {
                if(!haveInfo) throw;
                s.warnings.push_back(string("getstatus: ")+e.what());
                return s;
            }
            if(!haveInfo) {
                s.gamePort=status.gamePort;
                s.ping=status.ping;
                s.bots=status.bots;
            }
            // Some mods pad sv_hostname differently from the getinfo name.
            if(s.name.empty()) s.name=status.name;
            if(!status.map.empty()) s.map=status.map;
            if(!status.mode.empty()) s.mode=status.mode;
            if(!status.mod.empty()) s.mod=status.mod;
            if(!s.protocol) s.protocol=status.protocol;
            if(status.locked) s.locked=status.locked;
            if(!s.capacity) s.capacity=status.capacity;
            if(!s.occupied) s.occupied=status.occupied;
            s.players=move(status.players);
            s.rules=move(status.rules);
        }
    }
    return s;
}

Snapshot identify(const Endpoint& ep,milliseconds timeout) {
    // Both protocols can use the same UDP port. A response, not the port, selects the game.
    auto q3=async(launch::async,[&]{return query(Game::Q3A,ep,false,timeout);});
    optional<Snapshot> ql,arena;
    try { ql=query(Game::QL,ep,true,timeout); } catch(const runtime_error&) {}
    try { arena=q3.get(); } catch(const runtime_error&) {}
    check(ql || arena,"No Q3A or QL response from this address");
    check(!ql || !arena,"Ambiguous game response");
    auto& result=ql?*ql:*arena;
    connectArguments(result);
    return move(result);
}

vector<Endpoint> discover(Game game,const Endpoint& master,int protocol,milliseconds timeout) {
    Udp socket(master,timeout);
    bool steam=game==Game::QL;
    check(steam || protocol==68 || protocol==71,"Unsupported Q3 protocol");
    string cursor="0.0.0.0:0";
    vector<Endpoint> result;
    map<string,bool> seen;
    bool ended=false;
    if(!steam) socket.request(prefix+"getservers "+to_string(protocol)+" empty full");
    for(int page=0;page<128;++page) {
        string previous=cursor;
        if(steam) socket.request(string("1\xff")+cursor+char(0)+"\\appid\\282440"+char(0));
        auto packet=socket.receive(ended);
        if(packet.empty()) return result;
        Reader r{packet};
        string header=prefix+(steam?"f\n":"getserversResponse");
        check(r.take(header.size())==header);
        while(!r.data.empty()) {
            if(!steam) {
                check(r.byte()=='\\');
                // id terminates every datagram, ioquake3 only the last one.
                if(r.data.substr(0,3)=="EOT") { ended=true; break; }
            }
            string ip;
            for(int j=0;j<4;++j) {
                if(j) ip+='.';
                ip+=to_string(r.byte());
            }
            unsigned port=r.byte()*256;
            port+=r.byte();
            if(steam && ip=="0.0.0.0" && !port) return result;
            check(port!=0);
            cursor=ip+":"+to_string(port);
            if(seen.emplace(cursor,true).second) result.push_back({ip,port});
            check(result.size()<=16384,"Master result too large");
        }
        if(steam) check(previous!=cursor,"Master cursor did not advance");
    }
    throw runtime_error("Master page limit exceeded");
}

struct Browser::State {
    mutex lock;
    condition_variable wake;
    vector<thread> workers;
    vector<Target> pending;
    map<size_t,Update> ready;
    size_t next=0, generation=0, running=0;
    milliseconds timeout{},interval{};
    Clock::time_point due=Clock::time_point::max();
    bool stop=false,retry=false;

    void work() {
        unique_lock<mutex> guard(lock);
        for(;;) {
            while(!stop && next==pending.size()) {
                if(due==Clock::time_point::max()) wake.wait(guard);
                else if(Clock::now()<due) {
                    auto until=due;
                    wake.wait_until(guard,until);
                } else {
                    next=0;
                    due=Clock::time_point::max();
                    wake.notify_all();
                }
            }
            if(stop) return;
            auto batch=generation;
            auto limit=timeout;
            auto repeatOnce=retry;
            auto index=next++;
            ++running;
            Update update{pending[index],nullopt,{}};
            guard.unlock();
            auto& t=update.target;
            for(int attempt=0;;++attempt) {
                try {
                    update.snapshot=query(t.game,t.endpoint,t.details,limit);
                    break;
                } catch(const Timeout& e) {
                    if(!repeatOnce || attempt) {
                        update.error=e.what();
                        break;
                    }
                    lock_guard<mutex> checkBatch(lock);
                    if(stop || generation!=batch) break;
                } catch(const exception& e) {
                    update.error=e.what();
                    break;
                }
            }
            guard.lock();
            if(!stop && generation==batch) {
                ready.insert_or_assign(index,move(update));
                if(!--running && next==pending.size() && interval.count()) {
                    due=Clock::now()+interval;
                    wake.notify_all();
                }
            }
        }
    }
    ~State() {
        {
            lock_guard<mutex> guard(lock);
            stop=true;
        }
        wake.notify_all();
        for(auto& worker:workers) worker.join();
    }
};

Browser::Browser(unsigned workers):state(make_unique<State>()) {
    check(workers && workers<=16,"Invalid worker count");
    for(unsigned i=0;i<workers;i++)
        state->workers.emplace_back(&State::work,state.get());
}
Browser::~Browser()=default;

void Browser::refresh(vector<Target> targets,milliseconds timeout,milliseconds interval,bool retry) {
    check(interval.count()==0 || (interval>=seconds(1) && interval<=hours(24)),"Invalid refresh interval");
    check(timeout.count()>0 && timeout<=seconds(2),"Invalid refresh timeout");
    map<tuple<Game,string,unsigned>,size_t> index;
    vector<Target> unique;
    for(auto& t:targets) {
        auto result=index.emplace(make_tuple(t.game,t.endpoint.ip,t.endpoint.port),unique.size());
        if(result.second) unique.push_back(move(t));
        else if(t.details) unique[result.first->second].details=true;
    }
    {
        lock_guard<mutex> guard(state->lock);
        ++state->generation;
        state->next=0;
        state->running=0;
        state->due=Clock::time_point::max();
        state->interval=interval;
        state->retry=retry;
        state->pending=move(unique);
        state->ready.clear();
        state->timeout=timeout;
    }
    state->wake.notify_all();
}

vector<Update> Browser::drain() {
    lock_guard<mutex> guard(state->lock);
    vector<Update> result;
    for(auto& row:state->ready) result.push_back(move(row.second));
    state->ready.clear();
    return result;
}
}
