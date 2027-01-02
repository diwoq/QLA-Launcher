#include <array>
#include <sstream>
#include "launcher_changelog.h"
namespace {
string plainMarkdown(string text) {
    string out;
    for(size_t i=0;i<text.size();){
        if(text[i]=='`' || (text[i]=='*' && i+1<text.size() && text[i+1]=='*')){
            i+=text[i]=='`'?1:2;
            continue;
        }
        if(text[i]=='['){
            auto close=text.find(']',i+1);
            if(close!=string::npos && close+1<text.size() && text[close+1]=='('){
                auto end=text.find(')',close+2);
                if(end!=string::npos){
                    out+=text.substr(i+1,close-i-1);
                    i=end+1;
                    continue;
                }
            }
        }
        out+=text[i++];
    }
    return out;
}
vector<string> changelogLines(const string& markdown) {
    vector<string> lines;
    std::istringstream in(markdown);
    string line;
    while(std::getline(in,line)){
        if(!line.empty() && line.back()=='\r') line.pop_back();
        if(line.rfind("# ",0)==0) continue;
        if(line.rfind("Short notes for players.",0)==0) continue;
        lines.push_back(plainMarkdown(line));
    }
    while(!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}
using namespace servers;
using namespace std::chrono_literals;
using History=vector<string>;
History launchHistory(const fs::path& root) {
    History ids;
    try {
        auto data=nlohmann::json::parse(readFile(root/"launcher.json",metadataLimit));
        for(auto& row:data["serverLaunches"]) {
            auto id=row.at("game").get<string>()+"/"+row.at("query").get<string>();
            savedTarget(id);
            if(std::find(ids.begin(),ids.end(),id)==ids.end()) ids.push_back(id);
        }
    } catch(const std::exception&) {}
    std::reverse(ids.begin(),ids.end());
    return ids;
}

struct ShotPixels {
    int w=0,h=0;
    vector<unsigned char> rgba;
};
ShotPixels decodeShot(const fs::path& path,unsigned file) {
    ShotPixels shot;
    mz_zip_archive zip{};
    if(!mz_zip_reader_init_file(&zip,path.u8string().c_str(),0)) return shot;
    mz_zip_archive_file_stat stat{};
    if(mz_zip_reader_file_stat(&zip,file,&stat) && stat.m_uncomp_size<=8388608) {
        vector<unsigned char> data(size_t(stat.m_uncomp_size));
        if(mz_zip_reader_extract_to_mem(&zip,file,data.data(),data.size(),0)) {
            int n=0;
            auto pixels=stbi_load_from_memory(data.data(),int(data.size()),&shot.w,&shot.h,&n,4);
            if(pixels) {
                shot.rgba.assign(pixels,pixels+shot.w*shot.h*4);
                stbi_image_free(pixels);
            }
        }
    }
    mz_zip_reader_end(&zip);
    return shot;
}
#include "config_view.inl"
struct Shots {
    using Index=std::map<string,std::pair<fs::path,unsigned>>;
    std::future<Index> job;
    Index index;
    std::map<string,SDL_Texture*> textures;
    std::map<string,std::future<ShotPixels>> loading;
    std::set<string> missing;
    explicit Shots(fs::path root):job(std::async(std::launch::async,[root] {
        Index result;
        for(auto dir:{"baseq3","baseqz","baseqz/qla","q3a"}) {
            const string game=string(dir)=="q3a"?"q3a":"ql";
            if(linked(root/dir) || (string(dir)=="baseqz/qla" && linked(root/"baseqz"))) continue;
            std::error_code ec;
            vector<fs::path> paths;
            for(auto& item:fs::directory_iterator(root/dir,ec))
                if(item.path().extension()==".pk3" && item.is_regular_file(ec) && !linked(item.path()) &&
                   (string(dir)=="baseqz/qla" || item.path().filename()!="pak01.pk3"))
                    paths.push_back(item.path());
            std::sort(paths.begin(),paths.end());
            for(auto& path:paths) {
                mz_zip_archive zip{};
                if(!mz_zip_reader_init_file(&zip,path.u8string().c_str(),0)) continue;
                for(unsigned i=0;i<mz_zip_reader_get_num_files(&zip);++i) {
                    mz_zip_archive_file_stat stat{};
                    if(!mz_zip_reader_file_stat(&zip,i,&stat) || stat.m_uncomp_size>8388608) continue;
                    string file=stat.m_filename;
                    for(auto& c:file) c=char(SDL_tolower(static_cast<unsigned char>(c)));
                    if(file.rfind("levelshots/",0)!=0 || file.size()<16) continue;
                    auto ext=file.substr(file.size()-4);
                    if(ext==".jpg" || ext==".tga" || ext==".png")
                        result[string(game)+"/"+file.substr(11,file.size()-15)]={path,i};
                }
                mz_zip_reader_end(&zip);
            }
        }
        return result;
    })) {}
    SDL_Texture* image(SDL_Renderer* renderer,const Snapshot& s) {
        if(job.valid()) {
            if(job.wait_for(0s)!=std::future_status::ready) return nullptr;
            try {index=job.get();} catch(...) {return nullptr;}
        }
        string id=(s.game==Game::QL?"ql/":"q3a/")+s.map;
        for(auto& c:id) c=char(SDL_tolower(static_cast<unsigned char>(c)));
        if(!index.count(id) || missing.count(id)) return nullptr;
        if(textures.count(id)) return textures[id];
        auto pending=loading.find(id);
        if(pending==loading.end()) {
            if(loading.size()>=4) return nullptr;
            auto loc=index.at(id);
            loading.emplace(id,std::async(std::launch::async,[loc]{return decodeShot(loc.first,loc.second);}));
            return nullptr;
        }
        if(pending->second.wait_for(0s)!=std::future_status::ready) return nullptr;
        ShotPixels shot;
        try {shot=pending->second.get();} catch(...) {}
        loading.erase(pending);
        if(shot.rgba.empty()) { missing.insert(id); return nullptr; }
        if(textures.size()>=24) {
            SDL_DestroyTexture(textures.begin()->second);
            textures.erase(textures.begin());
        }
        auto surface=SDL_CreateSurfaceFrom(shot.w,shot.h,SDL_PIXELFORMAT_RGBA32,shot.rgba.data(),shot.w*4);
        SDL_Texture* texture=nullptr;
        if(surface) {
            texture=SDL_CreateTextureFromSurface(renderer,surface);
            if(texture) SDL_SetTextureScaleMode(texture,SDL_SCALEMODE_LINEAR);
            SDL_DestroySurface(surface);
        }
        if(!texture) { missing.insert(id); return nullptr; }
        return textures[id]=texture;
    }
    ~Shots(){
        if(job.valid()) job.wait();
        for(auto& item:loading) if(item.second.valid()) item.second.wait();
        for(auto& item:textures) SDL_DestroyTexture(item.second);
    }
};
string metric(std::optional<int> n) {return n?std::to_string(*n):"-";}
string modeName(const Snapshot& s) {
    static const char* names[]={"FFA","Duel","Free","TDM","CTF","One flag","Overload","Harvester"};
    if(s.mode.size()==1 && s.mode[0]>='0' && s.mode[0]<='7') {
        int i=s.mode[0]-'0';
        if(s.game==Game::QL && i>=4) return i==4?"CA":i==5?"CTF":s.mode;
        return names[i];
    }
    return s.mode;
}
}

Action browserHome(const std::function<Status()>& poll,bool preview,Options& opts,vector<string>& args,
                   const std::function<void()>& onStart,
                   const std::function<bool(Progress)>& install,
                   const std::function<void()>& recheck,bool started) {
    using namespace servers;
    auto& compact=screen();
    SDL_HideWindow(compact.window);
    struct Restore {
        SDL_Window* win;
        bool show=true;
        ~Restore(){if(show){SDL_ShowWindow(win);SDL_RaiseWindow(win);}}
    } restore{compact.window};
    bool restorePending=started && opts.launchMode==LaunchMode::Minimize;
    Window w(true,restorePending);
    if(restorePending) trackClientFocus(true);
    Shots shots(opts.root);
    ConfigView configsView(opts);
    if(preview && SDL_getenv("QLA_PREVIEW_MINIMUM")) SDL_SetWindowSize(w.window,1040,560);
    ServerModel model;
    auto& p=model.prefs;
    auto history=preview?History{}:launchHistory(opts.root);
    string note,selected,typed,favoriteAddress,drag;
    bool favoriteAdd=false;
    int favoriteAddX=0,favoriteAddY=0,favoritePopX=0,favoritePopY=0;
    if(!preview) try {p=Preferences::load(opts.root);} catch(...) {note="Could not read launcher.json";}
    if(!preview) for(auto name:{"qla-whatsnew.md","qla-changelog.md"}) {
        auto file=opts.root/name;
        if(fs::is_regular_file(file) && !linked(file)) fs::remove(file);
    }
    if(!history.empty()) p.lastServer=history.front();
    bool dirty=false;
    int page=0,edit=0,scroll=0,offset=0,settingsScroll=0;
    std::map<string,int> roster;
    auto anchor=std::find(p.pinned.begin(),p.pinned.end(),p.homeAnchor);
    if(anchor!=p.pinned.end()) offset=int(anchor-p.pinned.begin());
    auto refresh=[&] {
        auto focusTarget=selected.empty()?std::optional<Target>{}:std::optional<Target>{savedTarget(selected)};
        if(page==2) model.refreshOnly(vector<string>(p.favorites.begin(),p.favorites.end()),focusTarget);
        else if(page==3) model.refreshOnly(history,focusTarget);
        else model.refresh(focusTarget);
    };
    FeatureHints hints(opts);
    int shownPage=0;
    auto save=[&]{
        if(!dirty || preview) return;
        dirty=false;
        try {p.save(opts.root); dirty=false;} catch(const std::exception& e){note=e.what();}
    };
    if(preview){
        p=Preferences{};
        for(int i=0;i<36;i++){
            Snapshot s{};
            s.query={"192.0.2."+std::to_string(10+i),27960};
            s.game=i%2?Game::Q3A:Game::QL;
            s.name=vector<string>{"Berlin Pickup","Warsaw Arena","Nordic FFA","Prague Nights"}[i%4];
            if(!(i%2) && i>=4) s.name+=" #"+std::to_string(i/4+1);
            s.map=vector<string>{"campgrounds","q3dm6","bloodrun","q3dm17"}[i%4];
            s.mode="3";s.capacity=16;s.occupied=8-i%8;
            if(i%2){s.rules={{"Players_Red","1 3 5"},{"Players_Blue","2 4 6"},{"Score_Red","12"},{"Score_Blue","10"}};}s.ping=27+i;s.mod="baseq3";
            if(!(i%2)){s.rules["g_redScore"]="32";s.rules["g_blueScore"]="28";}
            s.players.emplace();
            for(int j=0;j<*s.occupied;j++)s.players->push_back({"Player "+std::to_string(j+1),20-j,33+j});
            auto id=key({s.game,s.query});
            model.entries[id].last=s;
            if(i<4) p.pinned.push_back(id);
            if(i%3==0) p.favorites.insert(id);
        }
        selected=p.pinned.front();history=p.pinned;
        if(!history.empty()) p.lastServer=history.front();
    }else{
        refresh();
    }
    auto focus=[&](int n){edit=n;if(n) SDL_StartTextInput(w.window);else SDL_StopTextInput(w.window);};
    string launching;
    vector<string> pendingArgs;
    std::future<Snapshot> launchJob,favoriteJob;
    auto favoriteEndpoint=[](string address){
        auto first=address.find_first_not_of(" \t");
        auto last=address.find_last_not_of(" \t");
        if(first==string::npos) throw std::runtime_error("Enter a valid IPv4:port");
        address=address.substr(first,last-first+1);
        if(address.find(':')==string::npos) address+=":27960";
        return parseEndpoint(address);
    };
    auto rememberFavorite=[&](const string& id,const Snapshot* snapshot){
        if(snapshot){
            Update update;
            update.target={snapshot->game,snapshot->query,true};
            update.snapshot=*snapshot;
            model.entries[id].apply(std::move(update));
        }
        bool fresh=p.favorites.insert(id).second;
        selected=id;
        dirty=true;
        favoriteAddress.clear();
        favoriteAdd=false;
        note=fresh?"Added to favorites":"Already in favorites";
        refresh();
        focus(0);
    };
    bool updating=false,gameExiting=false;
    auto startLaunch=[&](vector<string> next) {
        if(!launching.empty() || preview || updating || gameExiting) return;
        launching=next.front()=="--reconnect"?"reconnect":next.back();
        pendingArgs=std::move(next);
        launchJob=std::async(std::launch::async,[address=launching]{
            return identify(resolveDirect(address),1500ms);
        });
    };
    auto connect=[&](const string& id) {
        auto ep=savedTarget(id).endpoint;
        vector<string> next{"--connect",ep.ip+":"+std::to_string(ep.port)};
        auto found=model.entries.find(id);
        if(found!=model.entries.end() && found->second.last) {
            if(!launching.empty() || preview || updating || gameExiting) return;
            launching=next.back();
            pendingArgs=next;
            opts.launchServer=*found->second.last;
            args=pendingArgs;
            return;
        }
        startLaunch(std::move(next));
    };
    SDL_Cursor* grabCursor=SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
    SDL_Cursor* pointerCursor=SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    SDL_Cursor* arrowCursor=SDL_GetDefaultCursor();
    bool linkHover=false;
    int white=0xf0f0f0,muted=0xa3a3a3,line=0x333333,panel=0x1a1a1a,bg=0x111111;
    int fieldFill=0x161616,hoverFill=0x222222,selectedFill=0x2a2a2a,buttonFill=0x1a1a1a,buttonHover=0x222222;
    int buttonBorder=0x333333,onFill=0x2a2a2a,onHover=0x333333,onBorder=0x6e6e6e,onBorderHover=0x8a8a8a;
    int primary=0xf0f0f0,primaryHover=0xd4d4d4,ink=0x111111,disabled=0x6e6e6e,rowHover=0x222222;
    int popup=0x181818,popupBorder=0x555555,popupHover=0x2a2a2a,rosterBg=0x141414,rosterAlt=0x1c1c1c,rosterHead=0x242424;
    int shotFill=0x242424,shotMark=0x4a4a4a,scrollIdle=0x6e6e6e,scrollHover=0xb0b0b0,tabHover=0x222222,toolFill=0x222222,toolHover=0x333333;
    int track=0x2a2a2a,mark=0x4a4a4a,body=0xd4d4d4,faint=0x7a7a7a,fieldFocus=0x9a9a9a;
    auto applyTheme=[&]{
        int theme=p.theme;
        bool coal=theme==1, paper=theme==3, rose=theme==4, teal=theme==5;
        bg=coal?0x0a0a0a:paper?0xd8d8d8:rose?0x140e12:teal?0x0c1212:0x111111;
        panel=coal?0x141414:paper?0xe6e6e6:rose?0x1e151a:teal?0x141c1c:0x1a1a1a;
        white=coal?0xf3f3f3:paper?0x1c1c1c:rose?0xf6eef2:teal?0xeef6f4:0xf0f0f0;
        muted=coal?0x9a9a9a:paper?0x5a5a5a:rose?0xc4a8b4:teal?0x9bb0ac:0xa3a3a3;
        line=coal?0x2c2c2c:paper?0xbdbdbd:rose?0x3a2a32:teal?0x2a3a38:0x333333;
        fieldFill=coal?0x101010:paper?0xe6e6e6:rose?0x181116:teal?0x101818:0x161616;
        hoverFill=coal?0x1c1c1c:paper?0xcfcfcf:rose?0x2a1c24:teal?0x1c2826:0x222222;
        selectedFill=coal?0x242424:paper?0xcfcfcf:rose?0x3a2430:teal?0x1e3230:0x2a2a2a;
        buttonFill=panel;
        buttonHover=hoverFill;
        buttonBorder=line;
        onFill=selectedFill;
        onHover=coal?0x2c2c2c:paper?0xc4c4c4:rose?0x4a2e3c:teal?0x27403c:0x333333;
        onBorder=coal?0x6a6a6a:paper?0x8a8a8a:rose?0xe38aa8:teal?0x5ec8b8:0x6e6e6e;
        onBorderHover=coal?0x8a8a8a:paper?0x6a6a6a:rose?0xf0a0ba:teal?0x78d4c6:0x909090;
        primary=paper?0x1c1c1c:rose?0xe38aa8:teal?0x5ec8b8:white;
        primaryHover=coal?0xd8d8d8:paper?0x333333:rose?0xf0a0ba:teal?0x78d4c6:0xd4d4d4;
        ink=paper?0xf2f2f2:bg;
        disabled=coal?0x6a6a6a:paper?0x8a8a8a:rose?0x8a7078:teal?0x6a807c:0x6e6e6e;
        rowHover=hoverFill;
        popup=coal?0x121212:paper?0xe6e6e6:rose?0x1a1217:teal?0x121a1a:0x181818;
        popupBorder=coal?0x4a4a4a:paper?0x8a8a8a:rose?0x6a4a56:teal?0x4a6662:0x555555;
        popupHover=selectedFill;
        rosterBg=coal?0x0e0e0e:paper?0xe0e0e0:rose?0x181116:teal?0x101818:0x141414;
        rosterAlt=coal?0x161616:paper?0xdcdcdc:rose?0x22181e:teal?0x182220:0x1c1c1c;
        rosterHead=coal?0x1c1c1c:paper?0xd0d0d0:rose?0x2a1c24:teal?0x1c2826:0x242424;
        shotFill=coal?0x1c1c1c:paper?0xc8c8c8:rose?0x2a1c24:teal?0x1c2826:0x242424;
        shotMark=coal?0x3e3e3e:paper?0x9a9a9a:rose?0x5c404c:teal?0x3e5c58:0x464646;
        scrollIdle=disabled;
        scrollHover=coal?0xb0b0b0:paper?0x3a3a3a:rose?0xd4b8c2:teal?0xb8d0cc:0xb4b4b4;
        tabHover=hoverFill;
        toolFill=coal?0x1a1a1a:paper?0xd0d0d0:rose?0x2a1c24:teal?0x1c2826:0x222222;
        toolHover=coal?0x2a2a2a:paper?0xc4c4c4:rose?0x3a2830:teal?0x27403c:0x333333;
        track=coal?0x242424:paper?0xc4c4c4:rose?0x3a2430:teal?0x1e3230:0x2a2a2a;
        mark=coal?0x4a4a4a:paper?0x8a8a8a:rose?0x6a4a56:teal?0x4a6662:0x525252;
        body=coal?0xd0d0d0:paper?0x2a2a2a:rose?0xe8d4dc:teal?0xd4e4e0:0xd4d4d4;
        faint=coal?0x7a7a7a:paper?0x6a6a6a:rose?0xa88894:teal?0x7a9490:0x808080;
        fieldFocus=coal?0x9a9a9a:paper?0x5a5a5a:rose?0xe38aa8:teal?0x5ec8b8:0xa0a0a0;
    };
    auto themeName=[&]{
        return p.theme==1?"Coal":p.theme==3?"White":p.theme==4?"Rose":p.theme==5?"Teal":"Graphite";
    };
    applyTheme();
    int viewW=0,viewH=0;
    auto box=[&](int x,int y,int a,int b,int color){
        SDL_SetRenderDrawColor(w.r,color>>16,color>>8,color,255);
        SDL_FRect area{float(x),float(y),float(a),float(b)};
        SDL_RenderFillRect(w.r,&area);
    };
    auto label=[&](int x,int y,string text,int len,int color,int size=14){
        SDL_Rect area{x,y-22,len,29},parent{};
        bool clipped=SDL_RenderClipEnabled(w.r);
        if(clipped){
            SDL_GetRenderClipRect(w.r,&parent);
            SDL_Rect visible{};
            if(!SDL_GetRectIntersection(&parent,&area,&visible)) return;
            area=visible;
        }
        SDL_SetRenderClipRect(w.r,&area);
        w.text(x,y,text.substr(0,180),color,size);
        SDL_SetRenderClipRect(w.r,clipped?&parent:nullptr);
    };
    auto button=[&](int x,int y,int a,string text,bool on=false,bool enabled=true,bool main=false){
        bool over=enabled && w.hit(x,y,a,30);
        int border=buttonBorder,fill=over?buttonHover:buttonFill,tone=white;
        if(main){fill=over?primaryHover:primary;border=fill;tone=ink;}
        else if(on){border=over?onBorderHover:onBorder;fill=over?onHover:onFill;}
        if(!enabled){border=line;fill=buttonFill;tone=disabled;}
        w.rect(x,y,a,30,8,border);
        w.rect(x+1,y+1,a-2,28,7,fill);
        int tw=w.measure(text,13);
        int tx=x+std::max(6,(a-tw)/2);
        label(tx,y+20,text,std::max(8,x+a-4-tx),tone,13);
        if(over && w.click){w.click=false;return true;}
        return false;
    };
    auto title=[&](const string& id,const Snapshot* s){
        if(p.aliases.count(id)) return plainName(p.aliases.at(id));
        return plainName(s && !s->name.empty()?s->name:id.substr(id.find('/')+1));
    };
    string barDrag;
    int grab=0;
    auto scrollbar=[&](string key,int x,int y,int length,int total,int visible,int& value,bool horizontal=false){
        int limit=std::max(0,total-visible);
        value=std::clamp(value,0,limit);
        if(!limit || length<20) return;
        int thumb=std::clamp(int(double(length)*visible/total),18,length-1);
        int travel=length-thumb;
        int pos=int(double(travel)*value/limit);
        bool over=w.hit(x,y,horizontal?length:12,horizontal?12:length);
        int mouse=horizontal?int(w.mx)-x:int(w.my)-y;
        if(w.enter && over){
            barDrag=key;
            grab=mouse>=pos && mouse<pos+thumb?mouse-pos:thumb/2;
        }
        if(barDrag==key){
            pos=std::clamp(mouse-grab,0,travel);
            value=int(std::round(double(pos)*limit/travel));
            w.click=false;
        }
        int color=barDrag==key?white:over?scrollHover:scrollIdle;
        if(horizontal){
            box(x,y+3,length,6,line);
            w.rect(x+pos,y+2,thumb,8,4,color);
        } else {
            box(x+3,y,6,length,line);
            w.rect(x+2,y+pos,8,thumb,4,color);
        }
    };
    auto gameIcon=[&](int cx,int cy,bool live,int color,int n=0){
        int kind=live?-220:-221;
        if(!n) n=live?20:22;
        int width=0,height=0,channels=0;
        stbi_uc* pixels=nullptr;
        if(!w.masks.count({n,n,kind}))
            pixels=stbi_load_from_memory(live?qlIcon:q3Icon,live?sizeof(qlIcon)-1:sizeof(q3Icon)-1,&width,&height,&channels,4);
        w.mask(cx-n/2,cy-n/2,n,n,kind,color,[&](float x,float y){
            if(!pixels) return 0.f;
            float size=float(std::max(width,height))/n;
            float sum=0;
            for(int j=0;j<20;j++) for(int i=0;i<20;i++){
                int u=int(width*.5f+(x-n*.5f+(i-9.5f)/20)*size);
                int v=int(height*.5f+(y-n*.5f+(j-9.5f)/20)*size);
                if(u>=0 && v>=0 && u<width && v<height){
                    auto p=pixels+4*(v*width+u);
                    sum+=p[0]*p[3]/65025.f;
                }
            }
            return sum/400;
        });
        stbi_image_free(pixels);
    };
    auto strokeIcon=[&](int x,int y,int type,int c){
        w.mask(x,y,20,20,-230-type,c,[=](float u,float v){
            float coverage=0;
            auto path=[&](std::initializer_list<SDL_FPoint> pts){
                auto prev=*pts.begin();
                for(auto pt:pts){
                    float dx=pt.x-prev.x,dy=pt.y-prev.y;
                    float t=std::clamp(((u-prev.x)*dx+(v-prev.y)*dy)/std::max(.01f,dx*dx+dy*dy),0.f,1.f);
                    coverage=std::max(coverage,1.25f-std::hypot(u-prev.x-dx*t,v-prev.y-dy*t));
                    prev=pt;
                }
            };
            if(type==0) path({{3,17},{8,12},{4,8},{8,8},{12,4},{12,2},{18,8},{16,8},{12,12},{12,16},{8,12}});
            if(type==1) path({{10,1.5f},{13,7},{18.5f,8},{14,12},{15,18},{10,15},{5,18},{6,12},{1.5f,8},{7,7},{10,1.5f}});
            if(type==2){path({{3,15},{5,12},{5,7},{7,4},{10,3},{13,4},{15,7},{15,12},{17,15},{3,15}});path({{8,17},{10,18},{12,17}});}
            if(type==3){
                if(u<10 || v<6 || v>10) coverage=1.35f-std::abs(std::hypot(u-10,v-10)-7);
                path({{17,2},{17,7},{12,7}});
            }
            if(type==4){path({{6,6},{14,14}});path({{6,14},{14,6}});}
            if(type==5) path({{6,12},{10,8},{14,12}});
            if(type==6) path({{6,8},{10,12},{14,8}});
            if(type==7){path({{7,3},{13,3},{12,8},{16,11},{4,11},{8,8},{7,3}});path({{10,11},{10,18}});}
            return std::clamp(coverage,0.f,1.f);
        });
    };
    size_t cursor=0,start=0,sel=0;
    int mouseClicks=0,fieldDrag=0;
    bool selectAll=false;
    auto boundary=[](const string& value,size_t at,int step){
        if(step<0 && at){--at;while(at && (value[at]&192)==128) --at;}
        if(step>0 && at<value.size()){++at;while(at<value.size() && (value[at]&192)==128) ++at;}
        return at;
    };
    auto field=[&](int x,int y,int a,int code,string& value,const string& hint){
        bool search=code==1;
        int h=search?34:30, pad=search?28:9, base=search?y+22:y+20;
        int capacity=(a-pad-(search?58:36))/8;
        bool held=(SDL_GetMouseState(nullptr,nullptr)&SDL_BUTTON_LMASK)!=0;
        bool clearHit=!value.empty() && w.hit(x+a-30,y,30,h);
        auto indexAt=[&](){
            size_t at=start;
            int px=0, rel=int(w.mx)-(x+pad);
            while(at<value.size() && px+4<rel){at=boundary(value,at,1);px+=8;}
            return at;
        };
        if(w.enter && w.hit(x,y,a,h) && !clearHit){
            if(edit!=code){start=0;sel=0;}
            focus(code);
            size_t at=indexAt();
            if(mouseClicks>=2){
                size_t left=at, right=at;
                auto space=[](unsigned char c){return c<=32;};
                if(left==value.size() && left) left=boundary(value,left,-1);
                while(left && !space(static_cast<unsigned char>(value[boundary(value,left,-1)]))) left=boundary(value,left,-1);
                right=left;
                while(right<value.size() && !space(static_cast<unsigned char>(value[right]))) right=boundary(value,right,1);
                sel=left;cursor=right;
            } else if(SDL_GetModState()&SDL_KMOD_SHIFT) cursor=at;
            else cursor=sel=at;
            selectAll=sel==0 && cursor==value.size() && !value.empty();
            fieldDrag=code;
        }
        if(fieldDrag==code){
            if(held) cursor=indexAt();
            else fieldDrag=0;
            if(w.click) w.click=false;
            selectAll=sel==0 && cursor==value.size() && !value.empty();
        }
        if(w.click && clearHit){value.clear();cursor=sel=start=0;selectAll=false;dirty=true;scroll=0;w.click=false;focus(code);}
        bool active=edit==code;
        w.rect(x,y,a,h,8,active?fieldFocus:buttonBorder);
        w.rect(x+1,y+1,a-2,h-2,7,fieldFill);
        if(search){
            w.mask(x+8,y+8,16,16,-260,muted,[](float u,float v){
                float ring=std::abs(std::hypot(u-6.2f,v-6.2f)-4.4f);
                float handle=std::hypot(u-11.2f,v-11.2f);
                return std::clamp(1.3f-std::min(ring,handle<3.2f && u+v>16.f?handle:9.f),0.f,1.f);
            });
        }
        int caret=0;
        if(active){
            cursor=std::min(cursor,value.size());
            sel=std::min(sel,value.size());
            start=std::min(std::min(cursor,sel),start);
            size_t lead=std::min(cursor,sel);
            for(size_t i=start;i<lead;i=boundary(value,i,1)) ++caret;
            while(caret>capacity){start=boundary(value,start,1);--caret;}
            for(size_t i=start;i<cursor && caret<=capacity;i=boundary(value,i,1)) if(i>=lead) ++caret;
            size_t from=std::max(start,std::min(sel,cursor)), to=std::min(value.size(),std::max(sel,cursor));
            if(from<to){
                int left=0, right=0;
                for(size_t i=start;i<from;i=boundary(value,i,1)) ++left;
                right=left;
                for(size_t i=from;i<to;i=boundary(value,i,1)) ++right;
                box(x+pad+left*8,y+7,std::max(2,(std::min(right,capacity)-left)*8),h-14,mark);
            }
            caret=0;
            for(size_t i=start;i<cursor;i=boundary(value,i,1)) ++caret;
        }
        label(x+pad,base,value.empty() && !active?hint:value.substr(active?start:0),capacity*8,value.empty()?muted:white);
        if(search && value.empty() && !active){
            int hintW=w.measure("Ctrl+F",13);
            label(x+a-12-hintW,base,"Ctrl+F",hintW+2,muted,13);
        }
        if(active && sel==cursor && SDL_GetTicks()%1000<600) box(x+pad+caret*8,y+8,1,18,white);
        if(!value.empty()) strokeIcon(x+a-25,y+(h-20)/2,4,clearHit?white:muted);
    };
    auto rightLabel=[&](int right,int y,string text,int color,int size=14){
        int width=w.measure(text,size);
        label(right-width,y,text,width+2,color,size);
    };
    auto rule=[](const Snapshot& s,const char* key){
        for(auto& item:s.rules) if(!SDL_strcasecmp(item.first.c_str(),key)) return item.second;
        return string{};
    };
    auto players=[&](int x,int y,int a,int h,const string& id,const Snapshot* s){
        box(x,y,a,h,rosterBg);
        if(!s || !s->players){label(x+10,y+22,!s || !s->warnings.size()?"Loading players...":"No roster reply - refresh with F5",a-16,muted,13);return;}
        auto& list=*s->players;
        vector<int> teams(list.size());
        bool split=false;
        if(s->game==Game::Q3A && std::atoi(s->mode.c_str())>=3){
            for(int side:{1,2}){
                std::istringstream input(rule(*s,side==1?"Players_Red":"Players_Blue"));
                int slot;
                while(input>>slot) if(slot>0 && slot<=int(list.size())){
                    teams[slot-1]=side;split=true;
                }
            }
        }
        int spectators=int(std::count(teams.begin(),teams.end(),0));
        if(split && spectators){
            h-=20;
            label(x+7,y+h+16,"Spectators   "+std::to_string(spectators),a-10,muted,12);
        }
        for(int side=split?1:0;side<=(split?2:0);++side){
            int span=split?(a-4)/2:a,left=x+(side==2?span+4:0);
            vector<const Player*> group;
            for(size_t j=0;j<list.size();j++) if(teams[j]==side) group.push_back(&list[j]);
            std::stable_sort(group.begin(),group.end(),[](auto p1,auto p2){return p1->score>p2->score;});
            int rows=std::max(1,(h-26)/23);
            string key=id+"/"+std::to_string(side);
            int& first=roster[key];
            if(w.hit(left,y,span,h)) first-=w.wheel;
            int n=int(group.size()),end=left+span-(n>rows?14:2);
            first=std::clamp(first,0,std::max(0,n-rows));
            if(split){
                auto score=rule(*s,side==1?"Score_Red":"Score_Blue");
                box(left,y,span,24,rosterHead);
                label(left+6,y+17,side==1?"RED":"BLUE",span-48,white,12);
                rightLabel(left+span-6,y+17,score.empty()?"-":score,white,13);
            }else{
                label(left+9,y+18,"PLAYER",span-108,muted,11);
                rightLabel(end-46,y+18,"SCORE",muted,11);
                rightLabel(end-4,y+18,"PING",muted,11);
            }
            for(int i=0;i<rows && first+i<n;++i){
                auto& pl=*group[first+i];
                int top=y+25+23*i;
                if(i%2==0) box(left,top,span,23,rosterAlt);
                int size=13;
                string score=std::to_string(pl.score);
                int scoreRight=split?end-4:end-46;
                int scoreX=scoreRight-w.measure(score,size);
                label(left+6,top+16,plainName(pl.name),std::max(8,scoreX-left-10),white,size);
                rightLabel(scoreRight,top+16,score,white,size);
                if(!split) rightLabel(end-4,top+16,metric(pl.ping),muted,13);
            }
            if(!n) label(left+8,y+46,"Empty",span-10,muted,13);
            scrollbar(key,left+span-12,y+25,h-25,n,rows,first);
        }
    };

    string context;
    int menuX=0,menuY=0;
    bool rightClick=false,hideMenu=false,ignoreSettings=false;
    int hideX=0,hideY=0;
    auto openMenu=[&](const string& id){
        context=id;hideMenu=false;focus(0);
        menuX=std::clamp(int(w.mx),5,viewW-255);
        menuY=std::clamp(int(w.my),5,viewH-300);
    };
    string engineLog,engineLogError;
    std::future<string> engineLogJob;
    bool engineLogTried=false;
    auto loadEngineLog=[&]{
        if(preview || engineLogJob.valid() || !engineLog.empty() || engineLogTried) return;
        engineLogTried=true;
        engineLogError.clear();
        engineLogJob=std::async(std::launch::async,[]{
            return download("/diwoq/Quake-Live-Arena/raw/main/WHATSNEW.md",metadataLimit,[](size_t){});
        });
    };
    auto details=[&](int x,int y,int a,int h,string id,bool home,const char* badge=""){
        if(rightClick && w.hit(x,y,a,h)) openMenu(id);
        auto& row=model.entries[id];
        auto s=row.last?&*row.last:nullptr;
        w.rect(x,y,a,h,9,panel);
        int shotH=128;
        box(x,y,a,shotH,shotFill);
        SDL_Texture* shot=s?shots.image(w.r,*s):nullptr;
        if(shot){
            SDL_FRect dst{float(x),float(y),float(a),float(shotH)};
            float scale=std::max(float(a)/shot->w,float(shotH)/shot->h);
            SDL_FRect src{(shot->w-a/scale)/2,(shot->h-shotH/scale)/2,a/scale,shotH/scale};
            SDL_RenderTexture(w.r,shot,&src,&dst);
        } else {
            gameIcon(x+a/2,y+66,id.rfind("ql/",0)==0,shotMark,52);
        }
        SDL_BlendMode previous=SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(w.r,&previous);
        SDL_SetRenderDrawBlendMode(w.r,SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(w.r,0,0,0,89);
        SDL_FRect titleBar{float(x),float(y),float(a),28};
        SDL_RenderFillRect(w.r,&titleBar);
        if(badge && badge[0]){
            SDL_FRect shade{float(x),float(y+28),float(a),22};
            SDL_RenderFillRect(w.r,&shade);
        }
        SDL_FRect mapBar{float(x),float(y+shotH-24),float(a),24};
        SDL_RenderFillRect(w.r,&mapBar);
        SDL_SetRenderDrawBlendMode(w.r,previous);
        auto cover=[](float px,float py,int ox,int oy){
            float u=ox?9.f+px:px, v=oy?9.f+py:py;
            float dx=std::max(0.f,9.f-std::min(u,18.f-u));
            float dy=std::max(0.f,9.f-std::min(v,18.f-v));
            return 1.f-std::clamp(9.5f-std::sqrt(dx*dx+dy*dy),0.f,1.f);
        };
        w.mask(x,y,9,9,-9100,bg,[&](float px,float py){return cover(px,py,0,0);});
        w.mask(x+a-9,y,9,9,-9101,bg,[&](float px,float py){return cover(px,py,1,0);});
        int shotText=0xf2f2f2;
        label(x+10,y+19,title(id,s),a-46,shotText,15);
        gameIcon(x+a-20,y+14,id.rfind("ql/",0)==0,shotText,16);
        if(badge && badge[0]) label(x+10,y+44,badge,a-20,shotText,12);
        string ping=s?metric(s->ping)+" ms":"-";
        int pingW=w.measure(ping,13);
        label(x+10,y+shotH-7,s?s->map:"Waiting for server",a-24-pingW,shotText,13);
        rightLabel(x+a-10,y+shotH-7,ping,shotText,13);
        string info,mod;
        if(!row.error.empty()) info="Offline / "+row.error;
        else if(s) {
            info=modeName(*s)+"   "+metric(p.filter.count(*s))+"/"+metric(s->capacity);
            if(row.cachedRoster) info+="  / cached";
            mod=s->mod;
        }
        int modW=mod.empty()?0:w.measure(mod,13);
        label(x+10,y+146,info,a-24-modW,muted,13);
        if(!mod.empty()) rightLabel(x+a-10,y+146,mod,muted,13);
        if(s && s->rules.count("g_redScore") && s->rules.count("g_blueScore") && s->rules.at("g_redScore")!="-9999"){
            label(x+10,y+168,"RED",a/2-10,white,13);
            rightLabel(x+a/2-8,y+168,s->rules.at("g_redScore"),white,13);
            label(x+a/2+4,y+168,"BLUE",a/2-10,white,13);
            rightLabel(x+a-10,y+168,s->rules.at("g_blueScore"),white,13);
        } else label(x+10,y+168,id.substr(id.find('/')+1),a-20,muted,13);
        players(x+6,y+180,a-12,h-240,id,s);
        int bottom=y+h-44;
        auto tool=[&](int left,int type,bool on,bool enabled,const char* hint){
            bool over=w.hit(left,bottom,32,30);
            if(over){box(x+6,bottom-32,a-12,27,panel);label(x+10,bottom-13,hint,a-20,white,12);}
            w.rect(left,bottom,32,30,6,on?primary:over && enabled?toolHover:toolFill);
            int c=!enabled?(p.theme==3?140:90):on?(p.theme==3?230:22):(p.theme==3?40:224);
            strokeIcon(left+6,bottom+5,type,c*0x010101);
            if(enabled && over && w.click){w.click=false;return true;}
            return false;
        };
        bool full=s && s->occupied && s->capacity && *s->occupied>=*s->capacity;
        auto& watch=row.watch;
        bool active=full?watch.slot:bool(watch.threshold);
        if(tool(x+7,2,active,active || (s && row.error.empty() && (full || s->canNotify(p.threshold(*s)))),full?"Notify on free slot":"Notify when active")){
            if(full){watch.slot=!watch.slot;watch.wasFull=true;}
            else if(active) watch.threshold.reset();
            else watch.subscribe(*s,p.threshold(*s));
            refresh();
        }
        int connectX=x+44;
        if(!home){
            bool fav=p.favorites.count(id);
            if(tool(x+43,1,fav,true,fav?"Remove from favorites":"Add to favorites")){
                if(fav) p.favorites.erase(id);else p.favorites.insert(id);
                dirty=true;refresh();
            }
            auto pin=std::find(p.pinned.begin(),p.pinned.end(),id);
            bool pinned=pin!=p.pinned.end();
            if(tool(x+79,7,pinned,true,pinned?"Unpin from Home":"Pin to Home")){
                if(pinned) p.pinned.erase(pin);else p.pinned.push_back(id);
                dirty=true;refresh();
            }
            connectX=x+115;
        }
        bool starting=!launching.empty() && launching==id.substr(id.find('/')+1);
        if(button(connectX,bottom,x+a-7-connectX,starting?"Starting":full?"Full":"Connect",false,!full && launching.empty() && !gameExiting && !updating,!starting && !full)) connect(id);
        if(home && drag.empty() && w.hit(x,y,a,40) && w.enter) drag=id;
        if(home && drag==id) {
            SDL_BlendMode previous=SDL_BLENDMODE_NONE;
            SDL_GetRenderDrawBlendMode(w.r,&previous);
            SDL_SetRenderDrawBlendMode(w.r,SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(w.r,16,16,18,96);
            SDL_FRect fade{float(x),float(y),float(a),float(h)};
            SDL_RenderFillRect(w.r,&fade);
            SDL_SetRenderDrawColor(w.r,210,210,214,180);
            SDL_FRect edge[]={{float(x),float(y),float(a),2},{float(x),float(y+h-2),float(a),2},
                              {float(x),float(y),2,float(h)},{float(x+a-2),float(y),2,float(h)}};
            SDL_RenderFillRects(w.r,edge,4);
            SDL_SetRenderDrawBlendMode(w.r,previous);
        }
    };
    bool direct=false;
    int sortBy[]={-1,4,4,-1};
    bool descending[]={false,true,true,false};
    int logTab=0,drop=0,dropX=0,dropY=0,dropBtnX=0,dropBtnW=114,dropScroll=0,dragTo=-1;
    string copyPopup;
    int copyX=0,copyY=0,copyScroll=0;
    int logSelRow0=-1,logSelCol0=0,logSelRow1=-1,logSelCol1=0;
    bool logSelecting=false;
    vector<string> logRows;
    vector<int> logSizes;
    std::map<string,float> slide;
    Uint64 slideTick=0;
    bool settling=false;
    string groupStamp;
    std::map<string,vector<string>> copies;
    std::map<string,string> groupOf;
    std::atomic<size_t> updateCount{0};
    std::atomic<bool> updateCancel{false},updatePaused{false},updateCommit{false};
    std::future<bool> updateJob;
    Status updateStatus;
    size_t updateTotal=0;
    Uint64 updateLast=0,updateActive=0;
    string updateError;
    bool closing=false;
    auto beginUpdate=[&](const Status& status){
        if(!install || updating || preview) return false;
        updateStatus=status;
        updateTotal=status.bytes;
        updateCount=0;
        updateCancel=false;
        updatePaused=false;
        updateCommit=false;
        updateActive=0;
        updateLast=SDL_GetTicks();
        updateError.clear();
        updating=true;
        updateJob=std::async(std::launch::async,[&]{
            return install([&](size_t n){
                while(updatePaused && !updateCancel) SDL_Delay(40);
                require(!updateCancel,"Download cancelled");
                if(!n) updateCommit=true;
                updateCount+=n;
            });
        });
        return true;
    };
    auto pollServers=[&]{
        for(auto& event:model.poll()){
            note=event.first+(event.second==Event::Active?" is active":" has a free slot");
            SDL_FlashWindow(w.window,SDL_FLASH_BRIEFLY);
        }
    };
    const char* launchNames[]={"Minimize","Keep open","Close launcher"};
    bool running=started,paused=false;
    Uint64 nextProbe=0;
    for(;;) {
        auto status=poll();
        auto event=preview?LauncherEvent::None:launcherEvent();
        if(event==LauncherEvent::Show){
            restorePending=false;
            showLauncher(w.window);
        } else if(event==LauncherEvent::Replace && !updating){
            save();
            restore.show=false;
            return Action::Quit;
        } else if(event==LauncherEvent::QuitActive || event==LauncherEvent::QuitBackground){
            gameExiting=true;
            nextProbe=0;
        }
        if(restorePending) trackClientFocus(false);
        if(!preview && SDL_GetTicks()>=nextProbe){
            running=clientRunning();
            if(!running) gameExiting=false;
            nextProbe=SDL_GetTicks()+(gameExiting?100:500);
            if((gameExiting || !running) && restorePending){
                restorePending=false;
                if(opts.restoreOnExit && opts.launchMode==LaunchMode::Minimize &&
                   (SDL_GetWindowFlags(w.window)&SDL_WINDOW_MINIMIZED))
                    restoreLauncher(w.window,event);
            }
        }
        bool minimized=SDL_GetWindowFlags(w.window)&SDL_WINDOW_MINIMIZED;
        if(!minimized && paused) restorePending=false;
        if(minimized || updating || !(SDL_GetWindowFlags(w.window)&SDL_WINDOW_INPUT_FOCUS)) hints.interrupt();
        if(minimized!=paused && !preview){
            paused=minimized;
            if(paused){
                model.stopPublic();
                vector<string> watched;
                for(auto& [id,row]:model.entries)
                    if(row.watch.threshold || row.watch.slot) watched.push_back(id);
                model.refreshOnly(watched,{});
            } else {
                if(page==1) model.discoverPublic();
                refresh();
            }
        }
        if(engineLogJob.valid() && engineLogJob.wait_for(0s)==std::future_status::ready){
            try {
                engineLog=engineLogJob.get();
                engineLogError.clear();
            } catch(const std::exception& e) {
                engineLogError=engineLog.empty()?e.what():string{};
            }
        }
        if(updating && updateJob.valid() && updateJob.wait_for(0s)==std::future_status::ready){
            try {
                bool restarted=updateJob.get();
                updating=false;
                if(restarted || closing) {
                    restore.show=false;
                    SDL_HideWindow(w.window);
                    SDL_HideWindow(compact.window);
                    return Action::Quit;
                }
                if(recheck) recheck();
                // Poll again before either update button or Auto can reuse the old plan.
                continue;
            } catch(const CloseLauncher&) {
                restore.show=false;
                SDL_HideWindow(w.window);
                SDL_HideWindow(compact.window);
                return Action::Quit;
            } catch(const std::exception& e) {
                updating=false;
                if(closing) {
                    restore.show=false;
                    SDL_HideWindow(w.window);
                    SDL_HideWindow(compact.window);
                    return Action::Quit;
                }
                updateError=updateCancel?"Update cancelled":e.what();
            }
        }
        if(!preview && !running && !minimized && opts.automatic && status.update && launching.empty() && !gameExiting && !updating && !closing && updateError.empty()){
            save();
            if(!beginUpdate(status)) return Action::Update;
        }
        if(updating){
            auto now=SDL_GetTicks();
            if(!updatePaused) updateActive+=now-updateLast;
            updateLast=now;
        }
        Uint64 frameStart=SDL_GetTicksNS();
        SDL_GetWindowSize(w.window,&viewW,&viewH);
        int W=viewW,H=viewH;
        w.click=w.enter=rightClick=false;w.wheel=0;
        bool f5=false;
        int submitEdit=0;
        SDL_Event e;
        while(SDL_PollEvent(&e)){
            if(preview) continue;
            if(e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE && configsView.dismiss()) continue;
            if(configsView.selection && e.type!=SDL_EVENT_QUIT && e.type!=SDL_EVENT_WINDOW_CLOSE_REQUESTED){
                if(e.type==SDL_EVENT_MOUSE_BUTTON_UP && e.button.button==1) w.click=true;
                continue;
            }
            if(page==7 && !edit && !configsView.backupPage && e.type==SDL_EVENT_KEY_DOWN && (e.key.key==SDLK_LEFT || e.key.key==SDLK_RIGHT)){
                configsView.step(e.key.key==SDLK_LEFT?-1:1);
                continue;
            }
            if(e.type==SDL_EVENT_MOUSE_BUTTON_UP && e.button.button==SDL_BUTTON_RIGHT){
                context.clear();rightClick=true;
            }
            if(e.type==SDL_EVENT_WINDOW_FOCUS_LOST) context.clear();
            if(!context.empty() && e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE){
                context.clear();continue;
            }
            if(drop && e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE){
                drop=0;continue;
            }
            if(!copyPopup.empty() && e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE){
                copyPopup.clear();continue;
            }
            if(e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_F5 && !e.key.repeat) f5=true;
            if(e.type==SDL_EVENT_KEY_DOWN && (e.key.mod&SDL_KMOD_CTRL) && e.key.key==SDLK_F && !e.key.repeat && page>=1 && page<=3){
                focus(1);sel=0;cursor=p.search.size();selectAll=true;start=0;
            }
            if(e.type==SDL_EVENT_QUIT || (e.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID==SDL_GetWindowID(w.window))) {
                save();
                if(updating){updateCancel=true;closing=true;}
                else {
                    restore.show=false;
                    SDL_HideWindow(w.window);
                    SDL_HideWindow(compact.window);
                    return Action::Quit;
                }
            }
            if(e.type==SDL_EVENT_MOUSE_WHEEL){
                int dy=e.wheel.integer_y?e.wheel.integer_y:int(e.wheel.y);
                int dx=e.wheel.integer_x?e.wheel.integer_x:int(e.wheel.x);
                w.wheel+=dy+dx;
            }
            if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button==1){
                w.enter=true;mouseClicks=e.button.clicks;
                if(e.button.clicks==2 && e.button.y<47) {
                    int x=int(e.button.x);
                    if((x<155 || (x>=620 && x<W-419)) && x<W-122) {
                        if(SDL_GetWindowFlags(w.window)&SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(w.window);
                        else SDL_MaximizeWindow(w.window);
                        w.enter=false;
                    }
                }
            }
            if(e.type==SDL_EVENT_MOUSE_BUTTON_UP && e.button.button==1) w.click=true;
            if(e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE){direct=false;favoriteAdd=false;focus(0);}
            if(page==5 && !edit && e.type==SDL_EVENT_KEY_DOWN && (e.key.mod&SDL_KMOD_CTRL)){
                if(e.key.key==SDLK_A && !logRows.empty()){
                    logSelRow0=0;logSelCol0=0;
                    logSelRow1=int(logRows.size())-1;
                    logSelCol1=int(SDL_utf8strlen(logRows.back().c_str()));
                }
                if(e.key.key==SDLK_C && logSelRow0>=0 && !logRows.empty()){
                    int r0=logSelRow0,c0=logSelCol0,r1=logSelRow1,c1=logSelCol1;
                    if(r0>r1 || (r0==r1 && c0>c1)){std::swap(r0,r1);std::swap(c0,c1);}
                    string copied;
                    auto slice=[&](const string& text,int from,int to){
                        const char* start=text.c_str();
                        const char* p=start;
                        for(int i=0;i<from && *p;++i) SDL_StepUTF8(&p,nullptr);
                        const char* begin=p;
                        for(int i=from;i<to && *p;++i) SDL_StepUTF8(&p,nullptr);
                        return string(begin,p);
                    };
                    for(int row=r0;row<=r1 && row<int(logRows.size());++row){
                        int from=row==r0?c0:0;
                        int to=row==r1?c1:int(SDL_utf8strlen(logRows[row].c_str()));
                        if(row>r0) copied+='\n';
                        copied+=slice(logRows[row],from,to);
                    }
                    if(!copied.empty()) SDL_SetClipboardText(copied.c_str());
                }
            }
            if(edit){
                auto& input=edit==1?p.search:edit==3?favoriteAddress:typed;
                cursor=std::min(cursor,input.size());
                auto eraseSel=[&](){
                    if(sel==cursor) return false;
                    size_t from=std::min(sel,cursor), to=std::max(sel,cursor);
                    input.erase(from,to-from);
                    cursor=sel=from;
                    selectAll=false;
                    return true;
                };
                auto insert=[&](string text){
                    size_t kept=input.size()-(sel==cursor?0:std::max(sel,cursor)-std::min(sel,cursor));
                    if(text.find_first_of("\r\n")!=string::npos || text.size()+kept>(edit==2?259u:160u)) return;
                    eraseSel();
                    input.insert(cursor,text);cursor+=text.size();sel=cursor;
                };
                auto old=input;
                if(e.type==SDL_EVENT_TEXT_INPUT) insert(e.text.text);
                if(e.type==SDL_EVENT_KEY_DOWN){
                    auto k=e.key.key;
                    bool ctrl=e.key.mod&SDL_KMOD_CTRL;
                    bool shift=e.key.mod&SDL_KMOD_SHIFT;
                    if(ctrl && k==SDLK_A){sel=0;cursor=input.size();selectAll=!input.empty();}
                    if(ctrl && k==SDLK_V){auto str=SDL_GetClipboardText();if(str){insert(str);SDL_free(str);}}
                    if(ctrl && (k==SDLK_C || k==SDLK_X) && sel!=cursor){
                        size_t from=std::min(sel,cursor), to=std::max(sel,cursor);
                        SDL_SetClipboardText(input.substr(from,to-from).c_str());
                        if(k==SDLK_X) eraseSel();
                    }
                    if(k==SDLK_LEFT || k==SDLK_RIGHT || k==SDLK_HOME || k==SDLK_END){
                        if(!shift && sel!=cursor && (k==SDLK_LEFT || k==SDLK_RIGHT)) cursor=k==SDLK_LEFT?std::min(sel,cursor):std::max(sel,cursor);
                        else cursor=k==SDLK_HOME?0:k==SDLK_END?input.size():boundary(input,cursor,k==SDLK_LEFT?-1:1);
                        if(!shift) sel=cursor;
                        selectAll=sel==0 && cursor==input.size() && !input.empty();
                    }
                    if(k==SDLK_DELETE || k==SDLK_BACKSPACE){
                        if(!eraseSel()) {
                            auto other=boundary(input,cursor,k==SDLK_DELETE?1:-1);
                            input.erase(std::min(cursor,other),std::max(cursor,other)-std::min(cursor,other));
                            cursor=sel=std::min(cursor,other);
                        }
                    }
                    if(k==SDLK_RETURN){submitEdit=edit;focus(0);}
                }
                if(old!=input){if(edit==1) dirty=true;scroll=0;}
            }
        }
        SDL_GetMouseState(&w.mx,&w.my);
        if(favoriteJob.valid() && favoriteJob.wait_for(0s)==std::future_status::ready) {
            try {
                auto snapshot=favoriteJob.get();
                rememberFavorite(key({snapshot.game,snapshot.query}),&snapshot);
            } catch(const std::exception& e) {
                note=e.what();
            }
        }
        if(launchJob.valid() && launchJob.wait_for(0s)==std::future_status::ready) {
            try {
                opts.launchServer=launchJob.get();
                args=pendingArgs;
            } catch(const std::exception& e) {
                note=e.what();
                launching.clear();
                pendingArgs.clear();
            }
        }
        auto launchRequested=[&]()->std::optional<Action>{
            if(args.empty() && launching!="play") return {};
            save();
            bool connected=!args.empty();
            try {
                w.playSplash(W,H,onStart);
                if(opts.launchMode==LaunchMode::Close){
                    restore.show=false;
                    return Action::Play;
                }
                running=true;
                nextProbe=SDL_GetTicks()+500;
                if(connected){
                    history=launchHistory(opts.root);
                    if(!history.empty()) p.lastServer=history.front();
                }
                restorePending=opts.launchMode==LaunchMode::Minimize && SDL_MinimizeWindow(w.window);
                if(restorePending) trackClientFocus(true);
                if(!restorePending && connected) refresh();
            } catch(const std::exception& e){note=e.what();}
            args.clear();
            pendingArgs.clear();
            launching.clear();
            opts.launchServer.reset();
            focus(0);
            return {};
        };
        // Keep processing IPC, alerts and asynchronous jobs, but submit no GPU work.
        if(w.minimized()){
            if(auto action=launchRequested()) return *action;
            pollServers();
            SDL_WaitEventTimeout(nullptr,restorePending?50:150);
            continue;
        }
        if(updating || running) configsView.selection.reset();
        bool selectionClick=configsView.selection && w.click;
        if(configsView.selection) w.click=w.enter=false;
        if(updating || !updateError.empty() || running) configsView.picker=false;
        bool profileClick=configsView.picker && w.click;
        if(configsView.picker){w.click=w.enter=false;}
        bool menuClick=!context.empty() && w.click;
        bool dropClick=drop && w.click;
        bool dropEnter=drop && w.enter;
        int dropWheel=drop?w.wheel:0;
        bool copyClick=!copyPopup.empty() && w.click;
        bool copyEnter=!copyPopup.empty() && w.enter;
        int copyWheel=copyPopup.empty()?0:w.wheel;
        auto dropBounds=[&](int& x,int& y,int& panel,int& height){
            if(drop==3 || drop==4){
                panel=drop==4?188:160;height=12+(drop==4?3:5)*28;
                x=std::clamp(dropX,8,viewW-panel-8);
                y=std::min(dropY,viewH-height-8);
                return;
            }
            std::set<string> options;
            for(auto& item:model.entries) if(item.second.last) {
                auto value=drop==1?item.second.last->mode:item.second.last->mod;
                if(!value.empty()) options.insert(value);
            }
            int rows=std::max(1,std::min(8,int(options.size())));
            bool scrollable=int(options.size())>rows;
            panel=scrollable?176:160;
            height=12+rows*28;
            x=std::clamp(dropX,8,viewW-panel-8);
            y=std::min(dropY,viewH-height-8);
        };
        if(drop){
            int dx=0,dy=0,panel=0,height=0;
            dropBounds(dx,dy,panel,height);
            w.wheel=0;
            if(w.hit(dx,dy,panel,height)){w.enter=w.click=false;}
        }
        auto copyBounds=[&](int& x,int& y,int& panel,int& height){
            auto found=copies.find(copyPopup);
            int count=found==copies.end()?0:int(found->second.size());
            int rows=std::max(1,std::min(8,count));
            bool scrollable=count>rows;
            panel=scrollable?248:232;
            height=12+rows*24;
            x=std::clamp(copyX,8,viewW-panel-8);
            y=copyY+8;
            if(y+height>viewH-8) y=copyY-height-4;
            y=std::clamp(y,8,std::max(8,viewH-height-8));
        };
        if(!copyPopup.empty()){
            int cx=0,cy=0,panel=0,height=0;
            copyBounds(cx,cy,panel,height);
            if(w.hit(cx,cy,panel,height)){w.enter=w.click=false;w.wheel=0;}
        }
        if(!context.empty()){w.enter=w.click=false;w.wheel=0;}
        pollServers();
        applyTheme();
        linkHover=false;
        SDL_SetRenderDrawBlendMode(w.r,SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(w.r,0,0,0,0);
        SDL_RenderClear(w.r);
        box(0,0,W,H,bg);
        box(0,0,W,47,panel);
        const char* tabs[]={"Home","Servers","Favorites","History","Settings","Changelog","About","Configs"};
        w.drawMark(10,8,white);
        w.text(48,31,page==7?"Config Center":tabs[page],white,page==7?16:22);
        int pos=155;
        for(int n=0;n<7;n++){
            int i=std::array<int,7>{0,1,2,3,7,4,6}[n];
            int len=std::array<int,7>{57,67,77,65,68,71,60}[n];
            bool hover=w.hit(pos,0,len,46);
            if(page==i || hover){
                int fill=page==i?selectedFill:tabHover;
                w.rect(pos,0,len,44,9,fill);
                box(pos,0,len,12,fill);
            }
            if(page==i) box(pos,0,len,3,white);
            w.text(pos+11,29,tabs[i],page==i || hover?white:muted,13);
            if(hints.hasNew(i)) w.rect(pos+len-9,21,6,6,3,white);
            if(hover && w.click){
                if(i==0 && page==0) offset=0;
                page=i;scroll=0;direct=false;favoriteAdd=false;focus(0);w.click=false;copyPopup.clear();drop=0;
            }
            pos+=len;
        }
        if(page!=shownPage){
            if(!preview && shownPage==1) model.stopPublic();
            hints.leavePage();
            shownPage=page;
            configsView.zoom=configsView.backupPage=false;
            configsView.confirm.clear();
            if(page==7 && !preview && !configsView.checked) configsView.refresh();
            if(page==5) engineLogTried=false;
            if(!preview){
                if(page==1) model.discoverPublic();
                refresh();
            }
        }
        int refreshX=W-353;
        bool hovering=w.hit(refreshX,8,78,30);
        if(button(refreshX,8,78,page==7 && configsView.job.valid()?"Checking":"Refresh") || f5){
            if(!preview && page==7) configsView.refresh();
            else if(!preview){
                if(page==1) model.discoverPublic();
                refresh();
            }
            note.clear();
        }
        if(page==1 && model.scanning() && button(refreshX-66,8,58,"Stop")){
            model.stopPublic();
            note="Server scan stopped";
        }
        if(button(W-267,8,129,"Direct Connect",direct)){direct=!direct;focus(direct?2:0);cursor=sel=typed.size();start=0;selectAll=false;}
        bool maximized=SDL_GetWindowFlags(w.window)&SDL_WINDOW_MAXIMIZED;
        auto hoveredButton=windowButtonAt(W,w.mx,w.my);
        auto chrome=[&](WindowButton id,int x,Icon icon){
            bool over=hoveredButton==id;
            if(over) w.rect(x+3,9,30,30,8,hoverFill);
            w.icon(icon,x+18,24,white);
            if(over && w.click){w.click=false;return true;}
            return false;
        };
        if(chrome(WindowButton::Minimize,W-118,Icon::Minimize)) SDL_MinimizeWindow(w.window);
        if(chrome(WindowButton::Maximize,W-80,maximized?Icon::Restore:Icon::Maximize)) {
            if(maximized) SDL_RestoreWindow(w.window);
            else SDL_MaximizeWindow(w.window);
        }
        if(chrome(WindowButton::Close,W-42,Icon::Close)) {
            SDL_Event close{};
            close.type=SDL_EVENT_WINDOW_CLOSE_REQUESTED;
            close.window.windowID=SDL_GetWindowID(w.window);
            SDL_PushEvent(&close);
        }
        int top=61;
        bool favoritePopHit=favoriteAdd && w.hit(favoritePopX,favoritePopY,280,78);
        bool favoriteClick=w.click, favoriteEnter=w.enter;
        if(favoriteAdd && w.click && !favoritePopHit && !w.hit(favoriteAddX,favoriteAddY,78,30)){
            favoriteAdd=false;focus(0);w.click=false;favoritePopHit=false;
        }
        if(favoritePopHit) w.enter=w.click=false;
        if(direct) {
            field(16,top,270,2,typed,"Domain or IPv4, optional :port");
            bool starting=!launching.empty() && launching==typed;
            if((button(294,top,94,starting?"Starting":"Connect",false,launching.empty() && !gameExiting && !updating,!starting)||submitEdit==2) && launching.empty() && !gameExiting && !updating){
                if(typed.empty()) note="Enter a domain or IPv4 address";
                else startLaunch({"--connect",typed});
            }
            top+=42;
        }
        if(page==0){
            string lastId=p.showLastPlayed && !history.empty()?history.front():string{};
            bool extra=!lastId.empty() && std::find(p.pinned.begin(),p.pinned.end(),lastId)==p.pinned.end();
            int count=std::max(1,(W-20)/244);
            int a=(W-32-(count-1)*10)/count;
            int pinCount=extra?std::max(0,count-1):count;
            int lead=extra?a+10:0;
            if(pinCount>0 && int(p.pinned.size())>pinCount){
                if(button(W-162,top,66,"Prev",false,offset>0)) --offset;
                if(button(W-90,top,72,"Next",false,offset+pinCount<int(p.pinned.size()))) ++offset;
                top+=36;
            } else offset=0;
            int h=H-62-top;
            if(w.my>=top && (w.my<top+180 || w.my>=top+h-60)) offset-=w.wheel;
            offset=std::clamp(offset,0,std::max(0,int(p.pinned.size())-std::max(1,pinCount)));
            string anchorId=p.pinned.empty()?"":p.pinned[offset];
            if(p.homeAnchor!=anchorId){p.homeAnchor=anchorId;dirty=true;}
            auto pins=p.pinned;
            if(pins.empty() && !extra){
                w.text(32,top+60,"Pinned servers",white,24);
                w.text(32,top+96,"Select a server and choose Pin to show its map and players here.",muted);
                if(button(32,top+126,142,"Browse servers",false,true,true)) page=1;
            }
            if(extra) details(16,top,a,h,lastId,false,"Last played");
            if(drag.empty() && w.enter){
                for(int i=0;i<pinCount && i+offset<int(p.pinned.size());++i)
                    if(w.hit(16+lead+i*(a+10),top,a,40)){drag=p.pinned[offset+i];break;}
            }
            if(!drag.empty()){
                int hover=-1;
                for(int i=0;i<pinCount && i+offset<int(p.pinned.size());++i)
                    if(w.hit(16+lead+i*(a+10),top,a,h)) hover=offset+i;
                if(hover>=0) dragTo=hover;
                auto from=std::find(pins.begin(),pins.end(),drag);
                if(from!=pins.end() && dragTo>=0){
                    int to=std::clamp(dragTo,0,int(pins.size())-1);
                    if(int(from-pins.begin())!=to){
                        pins.erase(from);
                        pins.insert(pins.begin()+to,drag);
                    }
                }
            } else dragTo=-1;
            if(!drag.empty()) settling=true;
            Uint64 now=SDL_GetTicks();
            float dt=slideTick?std::clamp(float(now-slideTick)/1000.f,0.001f,0.05f):0.016f;
            slideTick=now;
            float follow=1.f-std::exp(-18.f*dt);
            bool moving=false;
            auto place=[&](const string& id){
                auto at=std::find(pins.begin(),pins.end(),id);
                if(at==pins.end()) return;
                int slot=int(at-pins.begin())-offset;
                if(slot<0 || slot>=pinCount) return;
                float target=float(16+lead+slot*(a+10));
                if(!slide.count(id)) slide[id]=target;
                if(settling){
                    slide[id]+=(target-slide[id])*follow;
                    if(std::abs(slide[id]-target)<0.4f) slide[id]=target;
                    else moving=true;
                } else slide[id]=target;
                details(int(std::lround(slide[id])),top,a,h,id,true,id==lastId?"Last played":"");
            };
            bool heldClick=w.click;
            if(!drag.empty()) w.click=false;
            for(int i=0;i<pinCount && i+offset<int(pins.size());++i)
                if(pins[offset+i]!=drag) place(pins[offset+i]);
            if(!drag.empty()) place(drag);
            if(settling && !moving && drag.empty()) settling=false;
            w.click=heldClick;
            if(!drag.empty() && w.click){
                if(pins!=p.pinned){p.pinned=pins;dirty=true;}
                drag.clear();dragTo=-1;w.click=false;
            }
            if(pinCount>0) scrollbar("home",16+lead,H-61,W-32-lead,int(pins.size()),pinCount,offset,true);
        } else if(page<=3){
            int games=48+6+30+6+30;
            int searchW=W-32-games-8;
            field(16,top,searchW,1,p.search,"Search name, map, address, mod");
            int gx=16+searchW+8;
            if(button(gx,top+2,48,"All",!p.game)){p.game.reset();scroll=0;dirty=true;}
            if(button(gx+54,top+2,30,"",p.game==Game::Q3A)){p.game=Game::Q3A;scroll=0;dirty=true;}
            gameIcon(gx+69,top+17,false,white,18);
            if(button(gx+90,top+2,30,"",p.game==Game::QL)){p.game=Game::QL;scroll=0;dirty=true;}
            gameIcon(gx+105,top+17,true,white,18);
            top+=42;
            int x=16;
            auto caption=[&](const std::set<string>& selected,bool mode){
                if(selected.empty()) return string(mode?"All modes":"All mods");
                if(selected.size()==1) {
                    if(!mode) return *selected.begin();
                    Snapshot sample{};
                    sample.mode=*selected.begin();
                    sample.game=p.game.value_or(Game::Q3A);
                    return modeName(sample);
                }
                return std::to_string(selected.size())+(mode?" modes":" mods");
            };
            auto dropButton=[&](int kind,std::set<string>& selected,bool mode){
                string text=caption(selected,mode);
                bool clearable=!selected.empty();
                int span=std::max(118,w.measure(text,13)+(clearable?46:28));
                bool on=!selected.empty() || drop==kind;
                bool over=w.hit(x,top,span,30);
                bool clearHit=clearable && w.hit(x+span-26,top,24,30);
                w.rect(x,top,span,30,8,on?(over?onBorderHover:onBorder):(over?onBorder:buttonBorder));
                w.rect(x+1,top+1,span-2,28,7,on?(over?onHover:onFill):(over?buttonHover:buttonFill));
                label(x+10,top+20,text,span-(clearable?36:18),white,13);
                if(clearable) strokeIcon(x+span-23,top+5,4,clearHit?white:muted);
                if(clearHit && w.click){
                    selected.clear();dirty=true;scroll=0;
                    if(drop==kind) drop=0;
                    w.click=false;dropClick=false;
                } else if(over && w.click){
                    drop=drop==kind?0:kind;dropX=x;dropY=top+32;dropBtnX=x;dropBtnW=span;dropScroll=0;
                    copyPopup.clear();
                    w.click=false;dropClick=false;
                }
                x+=span+6;
            };
            dropButton(1,p.modes,true);dropButton(2,p.mods,false);
            auto chip=[&](string name,bool& hide){
                int span=w.measure(name,13)+24;
                if(button(x,top,span,name,!hide)){hide=!hide;dirty=true;scroll=0;}
                x+=span+6;
            };
            chip("Empty",p.filter.hideEmpty);
            chip("Full",p.filter.hideFull);
            chip("Locked",p.filter.hideLocked);
            chip("Bots only",p.filter.hideBotsOnly);
            label(x+4,top+20,"Max ping",64,muted,13);
            x+=72;
            if(button(x,top,30,"<")){p.maxPing=p.maxPing<=50?0:p.maxPing-50;dirty=true;scroll=0;}
            string pingText=p.maxPing?std::to_string(p.maxPing):"Any";
            label(x+36,top+20,pingText,36,white,13);
            if(button(x+74,top,30,">")){p.maxPing=p.maxPing?std::min(300,p.maxPing+50):50;dirty=true;scroll=0;}
            top+=40;
            int rightX=W-310;
            vector<string> ids;
            if(page==3) ids=history;
            else if(page==2) ids.assign(p.favorites.begin(),p.favorites.end());
            else for(auto& item:model.entries)
                if(item.second.last && !p.ignored(*item.second.last)) ids.push_back(item.first);
            if(page==1 && !selected.empty() && model.entries[selected].last &&
               p.ignored(*model.entries[selected].last)) selected.clear();
            ids.erase(std::remove_if(ids.begin(),ids.end(),[&](const string& id){
                auto& s=model.entries[id].last;
                return s?!p.matches(*s):(p.game && *p.game!=savedTarget(id).game);
            }),ids.end());
            int mapX=rightX-352;
            int nameX=p.game?24:42;
            int pingRight=rightX-28;
            int pingX=pingRight-58;
            int rowH=24, headerH=22;
            int columns[]={16,nameX,mapX,mapX+132,mapX+203,pingX,rightX-26};
            int sortKey[]={1,0,2,3,4,5};
            int& sort=sortBy[page];
            bool& desc=descending[page];
            for(int col=0;col<6;col++){
                if(col==0 && p.game) continue;
                int right=columns[col+1];
                int key=sortKey[col];
                if(w.hit(columns[col],top,right-columns[col],headerH)){
                    box(columns[col],top,right-columns[col],headerH,panel);
                    if(w.click){desc=sort==key?!desc:key==4;sort=key;scroll=0;w.click=false;}
                }
                if(sort==key && col) strokeIcon(col==5?pingX:right-18,top+2,desc?6:5,white);
            }
            if(sort>=0) {
                std::map<string,string> names;
                for(auto& id:ids){
                    auto& row=model.entries.at(id);
                    if(!row.last) continue;
                    auto& s=*row.last;
                    if(sort<4) names[id]=sort==0?title(id,&s):sort==1?id.substr(0,2):sort==2?s.map:modeName(s);
                }
                std::stable_sort(ids.begin(),ids.end(),[&](const string& a,const string& b){
                    auto& u=model.entries.at(a);auto& v=model.entries.at(b);
                    if(!u.last || !v.last) return bool(u.last)>bool(v.last);
                    if(sort<4){
                        int cmp=SDL_strcasecmp(names.at(a).c_str(),names.at(b).c_str());
                        return desc?cmp>0:cmp<0;
                    }
                    auto metricFor=[&](auto& row)->std::optional<int>{
                        if(!row.error.empty()) return {};
                        return sort==4?p.filter.count(*row.last):row.last->ping;
                    };
                    auto l=metricFor(u),r=metricFor(v);
                    if(!l || !r) return bool(l)>bool(r);
                    return desc?*l>*r:*l<*r;
                });
            }
            if(page==1){
                string stamp=selected;
                for(auto& id:ids){
                    auto& row=model.entries.at(id);
                    stamp+=id;
                    if(row.last) stamp+=row.last->name+row.last->mode+row.last->map+metric(row.last->ping);
                    stamp+=row.error;
                }
                if(stamp!=groupStamp){
                    copies.clear();groupOf.clear();
                    for(auto& id:ids){
                    if(!model.entries.at(id).last) continue;
                    auto& s=*model.entries.at(id).last;
                    auto name=plainName(s.name);
                    if(s.game!=Game::Q3A || name.empty() || s.map.empty() || s.mode.empty()) continue;
                        for(auto& c:name) c=char(SDL_tolower(static_cast<unsigned char>(c)));
                        string group=name+'\n'+s.mode+'\n'+s.map;
                        copies[group].push_back(id);
                        groupOf[id]=group;
                    }
                    groupStamp=stamp;
                }
                vector<string> visible;
                std::set<string> drawn;
                for(auto& id:ids){
                    auto found=groupOf.find(id);
                    if(found==groupOf.end()){visible.push_back(id);continue;}
                    auto& group=found->second;
                    if(!drawn.insert(group).second) continue;
                    auto& members=copies[group];
                    auto ping=[&](const string& k){
                        auto& entry=model.entries.at(k);
                        return entry.error.empty()?entry.last->ping.value_or(99999):99999;
                    };
                    std::stable_sort(members.begin(),members.end(),[&](auto& l,auto& r){return ping(l)<ping(r);});
                    auto head=std::find(members.begin(),members.end(),selected)!=members.end()?selected:members.front();
                    visible.push_back(head);
                }
                ids.swap(visible);
                if(!copyPopup.empty()){
                    auto found=copies.find(copyPopup);
                    if(found==copies.end() || found->second.size()<2) copyPopup.clear();
                }
            } else {
                copyPopup.clear();
                copies.clear();
                groupOf.clear();
                groupStamp.clear();
            }
            int rows=std::max(1,(H-top-78)/rowH);
            if(w.mx<rightX && w.my>top) scroll-=w.wheel*3;
            scroll=std::clamp(scroll,0,std::max(0,int(ids.size())-rows));
            scrollbar("servers",rightX-22,top+headerH,rows*rowH,int(ids.size()),rows,scroll);
            auto drawRow=[&](int y,string name,string game,string map,string mode,string n,string ping,int color,int badge=0){
                if(!p.game){
                    if(game=="Game") label(16,y,game,28,muted,12);
                    else gameIcon(26,y-4,game=="QL",white,14);
                }
                label(nameX,y,name,mapX-nameX-8-badge,color,12);
                label(mapX,y,map,124,color,12);
                label(mapX+132,y,mode,64,muted,12);
                label(mapX+203,y,n,pingX-mapX-211,color,12);
                rightLabel(pingRight,y,ping,muted,12);
            };
            drawRow(top+16,"Server  /  "+std::to_string(ids.size()),"Game","Map","Mode","Players","Ping",muted);
            top+=headerH;
            for(int i=0;i<rows && i+scroll<int(ids.size());++i){
                auto& id=ids[i+scroll];auto& row=model.entries[id];auto s=row.last?&*row.last:nullptr;
                int y=top+i*rowH;
                bool over=w.hit(16,y,rightX-40,rowH-1);
                if(over && rightClick) openMenu(id);
                box(16,y,rightX-40,rowH-1,id==selected?selectedFill:over?rowHover:panel);
                int badge=0;
                if(page==1 && groupOf.count(id) && copies.at(groupOf.at(id)).size()>1){
                    auto& group=groupOf.at(id);
                    badge=40;
                    int bx=mapX-42, by=y+2, bw=36, bh=rowH-5;
                    bool badgeOver=w.hit(bx,by,bw,bh);
                    bool open=copyPopup==group;
                    w.rect(bx,by,bw,bh,6,open?primary:badgeOver?onHover:toolFill);
                    string mark="x"+std::to_string(copies.at(group).size());
                    int tw=w.measure(mark,12);
                    label(bx+std::max(4,(bw-tw)/2),by+15,mark,bw-6,open?ink:white,12);
                    if(badgeOver && w.click){
                        if(open) copyPopup.clear();
                        else {copyPopup=group;copyX=int(w.mx);copyY=int(w.my);copyScroll=0;drop=0;}
                        w.click=false;copyClick=false;
                    }
                }
                if(over && w.click){selected=id;copyPopup.clear();refresh();focus(0);w.click=false;}
                drawRow(y+17,title(id,s),id[1]=='l'?"QL":"Q3A",s?s->map:"-",s?modeName(*s):"-",
                    s?metric(p.filter.count(*s))+"/"+metric(s->capacity):"-",s && row.error.empty()?metric(s->ping):"-",white,badge);
            }
            if(ids.empty()){
                string message=model.discovering()?"Loading servers...":"No matching servers";
                if(page==2) message=p.favorites.empty()?"No favorites yet. Add a server by IPv4.":"No matching favorites";
                if(page==1 && p.game==Game::QL && !preview){
                    if(model.loading(Game::QL)) message="Loading QL directory...";
                    else if(!model.listed(Game::QL)) message="QL directory unavailable. Press F5 to retry.";
                    else if(std::none_of(model.entries.begin(),model.entries.end(),[](auto& item){
                        return item.second.last && item.second.last->game==Game::QL;
                    })) message="Waiting for replies from "+std::to_string(model.listed(Game::QL))+" QL servers...";
                    else message="No matching QL servers. Check filters.";
                }
                w.text(24,top+32,message,muted);
            }
            int cardTop=top-headerH;
            if(page==2){
                favoriteAddX=rightX+216;
                favoriteAddY=cardTop;
                bool addOver=w.hit(favoriteAddX,favoriteAddY,78,30);
                if(button(favoriteAddX,favoriteAddY,78,"Add",favoriteAdd)){
                    favoriteAdd=!favoriteAdd;
                    if(favoriteAdd){focus(3);cursor=sel=favoriteAddress.size();start=0;selectAll=false;}
                    else focus(0);
                }
                if(addOver) w.click=false;
                cardTop+=36;
            }
            if(!selected.empty()) details(rightX,cardTop,294,H-cardTop,selected,false);
            else w.text(rightX+20,cardTop+25,"Select a server",muted);
        }
        else if(page==7){
#include "config_ui.inl"
        }
        else if(page==4){
            int left=24, leftW=std::min(430,std::max(360,W/2-28));
            int right=left+leftW+16, rightW=W-right-24;
            int panelTop=top+8, panelBottom=H-60;
            auto section=[&](int x,int y,int a,int h,const char* name){
                w.rect(x,y,a,h,9,panel);
                label(x+16,y+22,name,a-32,muted,13);
            };
            auto toggle=[&](int x,int y,int a,string name,bool& flag,bool config,const Feature* feature=nullptr){
                label(x+16,y+26,name,a-120,white);
                if(button(x+a-90,y+5,74,flag?"On":"Off",flag)){
                    flag=!flag;
                    if(feature) hints.acknowledge(*feature);
                    if(config) saveSettings(opts);else dirty=true;
                }
            };
            auto threshold=[&](int x,int sy,int n){
                int result=n;
                if(button(x,sy,33,"-")) result=std::max(1,n-1);
                w.text(x+46,sy+20,std::to_string(n));
                if(button(x+78,sy,33,"+")) result=std::min(256,n+1);
                if(n!=result) dirty=true;
                return result;
            };
            int launchHeight=opts.launchMode==LaunchMode::Minimize?248:208;
            int leftContent=launchHeight+168+88+88+34;
            int leftView=panelBottom-panelTop;
            if(preview && SDL_getenv("QLA_PREVIEW_SCROLL")) settingsScroll=120;
            if(w.hit(left,panelTop,leftW+16,leftView)) settingsScroll-=w.wheel*40;
            settingsScroll=std::clamp(settingsScroll,0,std::max(0,leftContent-leftView));
            bool blockLeft=w.mx>=left && w.mx<left+leftW+16 && (w.my<panelTop || w.my>=panelBottom);
            bool leftClick=w.click, leftEnter=w.enter;
            if(blockLeft) w.click=w.enter=false;
            SDL_Rect leftClip{left,panelTop,leftW+16,leftView};
            SDL_SetRenderClipRect(w.r,&leftClip);
            int y=panelTop-settingsScroll;
            bool seenChanged=false;
            auto markRow=[&](const Feature& feature,int top,bool available=true){
                if(available && hints.marked(feature)) w.rect(left+5,top+17,6,6,3,white);
                bool visible=available && top>=panelTop && top+40<=panelBottom &&
                    !preview && !drop && !updating && !minimized && launching.empty() &&
                    (SDL_GetWindowFlags(w.window)&SDL_WINDOW_INPUT_FOCUS);
                seenChanged|=hints.observe(feature,visible,SDL_GetTicks());
            };
            section(left,y,leftW,launchHeight-12,"Launch");
            toggle(left,y+32,leftW,"Start game through launcher",opts.viaLauncher,true);
            toggle(left,y+72,leftW,"Autoupdate",opts.automatic,true);
            toggle(left,y+112,leftW,"Vulkan renderer",opts.vulkan,true);
            markRow(features::launchMode,y+152);
            label(left+16,y+178,"On game start",leftW-220,white);
            int modeX=left+leftW-204;
            if(button(modeX,y+157,188,launchNames[int(opts.launchMode)],drop==4)){
                drop=drop==4?0:4;dropX=modeX;dropY=y+189;
            }
            markRow(features::restoreOnExit,y+192,opts.launchMode==LaunchMode::Minimize);
            if(opts.launchMode==LaunchMode::Minimize)
                toggle(left,y+192,leftW,"Restore on game exit",opts.restoreOnExit,true,&features::restoreOnExit);
            if(seenChanged){
                try {saveSettings(opts);} catch(const std::exception& e){note=e.what();}
            }
            y+=launchHeight;
            section(left,y,leftW,156,"Servers");
            toggle(left,y+32,leftW,"Ignore bots",p.filter.ignoreBots,false);
            bool showLast=p.showLastPlayed;
            toggle(left,y+72,leftW,"Show last played on Home",p.showLastPlayed,false);
            if(showLast!=p.showLastPlayed) refresh();
            label(left+16,y+138,"Refresh interval",leftW-120,white);
            if(button(left+leftW-90,y+117,74,p.refreshSeconds?std::to_string(p.refreshSeconds)+" sec":"Manual")){
                p.refreshSeconds=p.refreshSeconds==0?15:p.refreshSeconds>=60?0:p.refreshSeconds*2;dirty=true;refresh();
            }
            y+=168;
            section(left,y,leftW,76,"Notifications");
            label(left+16,y+58,"Notify when active",leftW-150,white);
            p.defaultThreshold=threshold(left+leftW-127,y+37,p.defaultThreshold);
            y+=88;
            section(left,y,leftW,76,"Appearance");
            label(left+16,y+58,"Theme",leftW-200,white);
            int themeX=left+leftW-144, themeY=y+37;
            if(button(themeX,themeY,128,themeName(),drop==3)){
                drop=drop==3?0:3;dropX=themeX;dropY=themeY+32;dropBtnX=themeX;dropBtnW=128;dropScroll=0;
            }
            y+=88;
            if(button(left,y,162,"Import Q3A packs")){
                SDL_HideWindow(w.window);SDL_ShowWindow(compact.window);
                try {importOffer(opts.root,{},true);} catch(const std::exception& ex){note=ex.what();}
                SDL_HideWindow(compact.window);SDL_ShowWindow(w.window);
            }
            SDL_SetRenderClipRect(w.r,nullptr);
            if(blockLeft){w.click=leftClick;w.enter=leftEnter;}
            scrollbar("settings-left",left+leftW+2,panelTop,leftView,leftContent,leftView,settingsScroll);
            int total=int(p.ignoredAddresses.size()+p.ignoredIPs.size()+p.ignoredNames.size());
            w.rect(right,panelTop,rightW,panelBottom-panelTop,9,panel);
            if(button(right+12,panelTop+12,148,"Pinned servers",!ignoreSettings)){ignoreSettings=false;scroll=0;}
            if(button(right+168,panelTop+12,132,"Ignore list  /  "+std::to_string(total),ignoreSettings)){ignoreSettings=true;scroll=0;}
            int listTop=panelTop+88, listH=panelBottom-listTop-12;
            int rows=std::max(1,listH/40);
            if(w.hit(right,panelTop,rightW,panelBottom-panelTop)) scroll-=w.wheel;
            if(ignoreSettings){
                label(right+16,panelTop+68,"Hidden in Servers only",rightW-32,muted,13);
                scroll=std::clamp(scroll,0,std::max(0,total-rows));
                scrollbar("ignore",right+rightW-16,listTop,rows*40,total,rows,scroll);
                int index=0;
                auto rules=[&](std::set<string>& items,string kind){
                    for(auto it=items.begin();it!=items.end();){
                        int i=index++-scroll;
                        if(i>=0 && i<rows){
                            int sy=listTop+i*40;
                            label(right+16,sy+26,kind,72,muted,13);
                            label(right+92,sy+26,*it,rightW-196,white);
                            if(button(right+rightW-98,sy+5,82,"Restore")){
                                it=items.erase(it);dirty=true;note="Rule removed";continue;
                            }
                        }
                        ++it;
                    }
                };
                rules(p.ignoredNames,"Name");
                rules(p.ignoredIPs,"IP");
                rules(p.ignoredAddresses,"Address");
                if(!total) label(right+16,listTop+24,"Right-click a server and choose Hide",rightW-32,muted);
            } else {
                label(right+16,panelTop+68,"Notify when a pinned server reaches this many players",rightW-32,muted,13);
                scroll=std::clamp(scroll,0,std::max(0,int(p.pinned.size())-rows));
                scrollbar("settings",right+rightW-16,listTop,rows*40,int(p.pinned.size()),rows,scroll);
                if(p.pinned.empty()) label(right+16,listTop+24,"Pin a server on Home to set its threshold",rightW-32,muted);
                for(int i=0;i<rows && i+scroll<int(p.pinned.size());i++){
                    auto& id=p.pinned[scroll+i];
                    int sy=listTop+i*40;
                    auto& s=model.entries[id].last;
                    label(right+16,sy+26,title(id,s?&*s:nullptr),rightW-230,white);
                    int n=p.thresholds.count(id)?p.thresholds[id]:p.defaultThreshold;
                    int next=threshold(right+rightW-196,sy+5,n);
                    if(n!=next) p.thresholds[id]=next;
                    if(button(right+rightW-78,sy+5,62,"Auto",!p.thresholds.count(id))){p.thresholds.erase(id);dirty=true;}
                }
            }
        } else if(page==6){
            auto githubIcon=[&](int x,int y,int c){
                w.mask(x,y,16,16,-510,c,[](float u,float v){
                    auto disk=[&](float cx,float cy,float r){return r-std::hypot(u-cx,v-cy);};
                    auto ear=[&](float tipX,float tipY,float baseX,float baseY){
                        float dx=baseX-tipX,dy=baseY-tipY;
                        float t=std::clamp(((u-tipX)*dx+(v-tipY)*dy)/(dx*dx+dy*dy),0.f,1.f);
                        float px=tipX+dx*t,py=tipY+dy*t;
                        float width=1.1f+1.5f*t;
                        return width-std::hypot(u-px,v-py);
                    };
                    float head=disk(8.f,8.5f,5.1f);
                    float leftEar=ear(3.4f,2.2f,5.6f,6.2f);
                    float rightEar=ear(12.6f,2.2f,10.4f,6.2f);
                    float tail=disk(13.1f,12.8f,1.7f);
                    float chin=disk(8.f,12.2f,3.2f);
                    return std::clamp(std::max({head,leftEar,rightEar,tail,chin})+0.55f,0.f,1.f);
                });
            };
            auto aboutRow=[&](int y,const char* name,string version,const char* url){
                if(version.empty()) version="-";
                label(24,y,name,140,muted,14);
                label(172,y,version,140,white,14);
                int textW=w.measure("Github",14);
                int linkX=328, iconY=y-14;
                bool over=w.hit(linkX,y-20,22+textW,26);
                if(over) linkHover=true;
                githubIcon(linkX,iconY,over?white:muted);
                w.text(linkX+22,y,"Github",over?white:muted,14);
                if(over) box(linkX+22,y+3,textW,1,white);
                if(over && w.click){SDL_OpenURL(url);w.click=false;}
            };
            aboutRow(top+36,"Launcher version",launcherVersion,"https://github.com/diwoq/QLA-Launcher");
            aboutRow(top+68,"Game version",status.installed,"https://github.com/diwoq/Quake-Live-Arena");
            if(status.update && !status.available.empty() && status.available!="-"){
                label(24,top+108,"New version",140,muted,14);
                label(172,top+108,status.available,W-196,white,14);
            }
        } else {
            loadEngineLog();
            w.text(24,top+30,"Changelog",white,23);
            if(button(24,top+54,85,"QLA",logTab==0)){if(logTab){logTab=0;scroll=0;logSelRow0=-1;}}
            if(button(118,top+54,110,"Launcher",logTab==1)){if(!logTab){logTab=1;scroll=0;logSelRow0=-1;}}
            if(button(W-210,top+54,186,"Open release notes"))
                SDL_OpenURL(logTab?"https://github.com/diwoq/QLA-Launcher/releases":"https://github.com/diwoq/Quake-Live-Arena/releases");
            w.text(24,top+112,logTab?string("Launcher   /   ")+launcherVersion:
                status.update && !status.available.empty() && status.available!="-"?"QLA   /   "+status.available:
                "QLA   /   "+status.installed,white,16);
            string markdown=preview?(logTab?launcherChangelog:"## 0.0.1-alpha-12\n\n- Restored +wstats\n- Spectator HUD fix"):
                logTab?launcherChangelog:engineLog;
            struct LogRow {string text; int size; int color; int block=-1;};
            vector<LogRow> wrapped;
            int textW=W-80;
            int block=-1;
            auto wrap=[&](string text,int size,int color){
                if(text.empty()){wrapped.push_back({"",size,color,block});return;}
                string row;
                std::istringstream words(text);
                string word;
                while(words>>word){
                    string next=row.empty()?word:row+" "+word;
                    if(!row.empty() && w.measure(next,size)>textW){
                        wrapped.push_back({row,size,color,block});
                        row=word;
                    } else row=next;
                }
                if(!row.empty()) wrapped.push_back({row,size,color,block});
            };
            for(auto& line:changelogLines(markdown)){
                if(line.rfind("## ",0)==0){
                    if(block>=0) wrapped.push_back({"",14,muted,-1});
                    ++block;
                    string heading=line.substr(3), date;
                    if(heading.size()>3 && heading.back()==')'){
                        auto open=heading.rfind(" (");
                        if(open!=string::npos){
                            date=heading.substr(open+2,heading.size()-open-3);
                            heading.resize(open);
                        }
                    }
                    wrap(heading,16,white);
                    if(!date.empty()) wrap(date,13,faint);
                }
                else if(line.rfind("- ",0)==0) wrap(line,14,body);
                else if(!line.empty()) wrap(line,14,muted);
            }
            logRows.clear();logSizes.clear();
            for(auto& row:wrapped){logRows.push_back(row.text);logSizes.push_back(row.size);}
            int listTop=top+128, listH=H-listTop-(updating || !updateError.empty()?100:56);
            int rowH=22, rows=std::max(1,listH/rowH);
            if(w.hit(16,listTop,W-32,listH)) scroll-=w.wheel;
            scroll=std::clamp(scroll,0,std::max(0,int(wrapped.size())-rows));
            scrollbar("changelog",W-22,listTop,listH,int(wrapped.size()),rows,scroll);
            auto logColAt=[&](int row,int x){
                if(row<0 || row>=int(logRows.size())) return 0;
                int col=0,width=0;
                const char* p=logRows[row].c_str();
                while(*p){
                    const char* next=p;
                    SDL_StepUTF8(&next,nullptr);
                    int adv=w.measure(string(p,next),logSizes[row]);
                    if(x<24+width+adv/2) return col;
                    width+=adv;p=next;++col;
                }
                return col;
            };
            auto logWidth=[&](int row,int col){
                if(row<0 || row>=int(logRows.size()) || col<=0) return 0;
                const char* p=logRows[row].c_str();
                const char* start=p;
                for(int i=0;i<col && *p;++i) SDL_StepUTF8(&p,nullptr);
                return w.measure(string(start,p),logSizes[row]);
            };
            if(!preview && w.hit(16,listTop,W-40,listH) && w.enter && !wrapped.empty()){
                int row=std::clamp(scroll+int(w.my-listTop)/rowH,0,int(wrapped.size())-1);
                logSelRow0=logSelRow1=row;
                logSelCol0=logSelCol1=logColAt(row,int(w.mx));
                logSelecting=true;
            }
            if(logSelecting){
                if(SDL_GetMouseState(nullptr,nullptr)&SDL_BUTTON_LMASK){
                    if(!wrapped.empty()){
                        logSelRow1=std::clamp(scroll+int(w.my-listTop)/rowH,0,int(wrapped.size())-1);
                        logSelCol1=logColAt(logSelRow1,int(w.mx));
                    }
                } else logSelecting=false;
            }
            if(!preview && !logTab && engineLog.empty())
                label(24,listTop+24,engineLogJob.valid()?"Loading changelog...":
                    engineLogError.empty()?"Changelog unavailable":engineLogError,W-56,muted);
            else {
                const int cardPad=3;
                SDL_Rect clip{16,listTop-cardPad,W-40,listH+cardPad*2};
                SDL_SetRenderClipRect(w.r,&clip);
                for(int i=0;i<int(wrapped.size());){
                    if(wrapped[i].block<0){++i;continue;}
                    int start=i, id=wrapped[i].block;
                    while(i<int(wrapped.size()) && wrapped[i].block==id) ++i;
                    int y=listTop+(start-scroll)*rowH-cardPad;
                    int h=(i-start)*rowH+cardPad*2;
                    if(y+h<listTop-cardPad || y>listTop+listH+cardPad) continue;
                    w.rect(16,y,W-40,h,9,line);
                    w.rect(17,y+1,W-42,h-2,8,panel);
                }
                int r0=logSelRow0,c0=logSelCol0,r1=logSelRow1,c1=logSelCol1;
                if(r0>r1 || (r0==r1 && c0>c1)){std::swap(r0,r1);std::swap(c0,c1);}
                for(int i=0;i<rows && i+scroll<int(wrapped.size());i++){
                    auto& row=wrapped[scroll+i];
                    int abs=scroll+i;
                    if(logSelRow0>=0 && abs>=r0 && abs<=r1){
                        int from=abs==r0?c0:0;
                        int to=abs==r1?c1:int(SDL_utf8strlen(row.text.c_str()));
                        if(from!=to){
                            int x0=24+logWidth(abs,std::min(from,to));
                            int x1=24+logWidth(abs,std::max(from,to));
                            box(x0,listTop+i*rowH,std::max(2,x1-x0),rowH,mark);
                        }
                    }
                    if(!row.text.empty()) label(24,listTop+18+i*rowH,row.text,textW,row.color,row.size);
                }
                SDL_SetRenderClipRect(w.r,nullptr);
            }
        }
        if(updating || !updateError.empty()){
            box(0,H-92,W,92,panel);
            box(0,H-92,W,1,line);
            size_t bytes=updateCount;
            int pct=updateTotal?int(std::min(100.,100.*bytes/updateTotal)):100;
            bool installing=updateCommit.load();
            string heading=!updateError.empty()?(updateError=="Update cancelled"?"Update cancelled":"Update failed"):
                closing?"Cancelling":updatePaused?"Paused":installing?"Installing":pct==100?"Verifying files":
                updateStatus.fresh?"Downloading":"Updating";
            label(16,H-62,heading,160,white,16);
            string gameVersion=!status.available.empty() && status.available!="-"?status.available:
                status.installed.empty()?"-":status.installed;
            int verW=std::min(260,std::max(72,w.measure(gameVersion,13)+4));
            int verX=W-76-verW;
            label(176,H-62,!updateError.empty()?updateError:updateStatus.detail,std::max(40,verX-184),muted,13);
            label(verX,H-62,gameVersion,verW,muted,13);
            if(updateError.empty()){
                double rate=updateActive?bytes*1000./updateActive:0;
                char remaining[48]="--:--";
                if(rate>0 && !updatePaused && bytes<=updateTotal){
                    auto seconds=static_cast<unsigned long long>(std::ceil((updateTotal-bytes)/rate));
                    SDL_snprintf(remaining,sizeof(remaining),"%02llu:%02llu",seconds/60,seconds%60);
                }
                label(W-64,H-62,std::to_string(pct)+"%",48,white,16);
                label(16,H-28,updatePaused?"0.0 MB/s":mb(size_t(rate))+"/s",90,white,13);
                label(110,H-28,mb(bytes)+" / "+mb(updateTotal),170,muted,13);
                label(286,H-28,string(remaining)+" left",110,muted,13);
                if(!installing && !closing){
                    if(button(W-348,H-46,128,opts.automatic?"Autoupdate on":"Autoupdate off",opts.automatic)){
                        opts.automatic=!opts.automatic;
                        try {saveSettings(opts);} catch(const std::exception& e){note=e.what();}
                    }
                    if(button(W-210,H-46,94,updatePaused?"Resume":"Pause",false,true,true)) updatePaused=!updatePaused;
                    if(button(W-106,H-46,90,"Cancel")) updateCancel=true;
                }
            } else if(button(W-106,H-46,90,"Retry",false,!running,true)){
                updateError.clear();
                if(updateStatus.update) {
                    save();
                    if(!beginUpdate(updateStatus) && recheck) recheck();
                } else if(recheck) recheck();
            }
            box(0,H-8,W,8,track);
            int filled=(W*std::clamp(pct,0,100))/100;
            if(filled) box(0,H-8,filled,8,white);
        } else {
        box(0,H-48,W,48,panel);
        if(button(16,H-39,117,status.update?"What's new":"Changelog")) {page=5;logTab=0;focus(0);}
        int actionLeft=(status.update || status.error)?W-230:W-110;
        int profileX=actionLeft-162;
        int serversX=profileX-116;
        if(status.update && !status.available.empty() && status.available!="-"){
            int verW=std::min(220,std::max(72,w.measure(status.available,13)+4));
            int verX=profileX-12-verW;
            serversX=verX-128;
            label(verX,H-19,status.available,verW,white,13);
        }
        int statusEnd=serversX;
        if(page==1 && p.game!=Game::Q3A && model.usingQuakeHub()){
            const char* source="QL: QuakeHub.net";
            int width=w.measure(source,13);
            statusEnd-=width+16;
            bool over=w.hit(statusEnd,H-36,width,24);
            if(over) linkHover=true;
            w.text(statusEnd,H-19,source,over?white:muted,13);
            box(statusEnd,H-16,width,1,over?white:muted);
            if(over && w.click){SDL_OpenURL("https://quakehub.net");w.click=false;}
        }
        label(148,H-19,hovering?(page==7?"Refresh catalog (F5)":"Refresh servers (F5)"):note.empty()?status.title:note,std::max(0,statusEnd-156),muted,13);
        label(serversX,H-19,std::to_string(model.entries.size())+" servers",112,muted,13);
        if(button(profileX,H-39,152,configsView.activeName(opts),configsView.picker,!running && launching.empty())){
            configsView.picker=true;
        }
        w.icon(Icon::Chevron,profileX+137,H-24,muted);
        if(configsView.picker){
            if(profileClick) w.click=true;
            configsView.dropdown(w,opts,profileX,H-45,popup,popupBorder,button,note);
            if(profileClick || running) configsView.picker=w.click=false;
        }
        if(button(W-110,H-39,94,gameExiting?"Exiting":"Play",false,!gameExiting,true) && launching.empty() && !gameExiting && !updating && !closing){save();launching="play";}
        if(status.update && button(W-230,H-39,110,"Update",false,!running,true)){
            save();
            if(!beginUpdate(status)) return Action::Update;
        }
        if(status.error && button(W-230,H-39,110,"Retry",false,true,true)){save();if(recheck) recheck();}
        }
        if(preview && page==1 && SDL_getenv("QLA_MENU_PREVIEW")){
            context=selected;menuX=258;menuY=148;
        }
        if(favoritePopHit){w.click=favoriteClick;w.enter=favoriteEnter;}
        if(page==2 && favoriteAdd){
            favoritePopX=std::clamp(favoriteAddX+78-280,8,W-288);
            favoritePopY=favoriteAddY+36;
            w.rect(favoritePopX,favoritePopY,280,78,10,popupBorder);
            w.rect(favoritePopX+1,favoritePopY+1,278,76,9,popup);
            bool adding=favoriteJob.valid();
            field(favoritePopX+12,favoritePopY+12,176,3,favoriteAddress,"IPv4 or IPv4:port");
            if((button(favoritePopX+196,favoritePopY+12,72,adding?"Adding":"Add",false,!adding && !preview,!adding)||submitEdit==3) && !adding && !preview){
                try {
                    auto ep=favoriteEndpoint(favoriteAddress);
                    string q3id=key({Game::Q3A,ep}),qlid=key({Game::QL,ep});
                    auto known=[&](const string& id){
                        auto found=model.entries.find(id);
                        return found!=model.entries.end() && found->second.last;
                    };
                    if(known(q3id) && !known(qlid)) rememberFavorite(q3id,&*model.entries[q3id].last);
                    else if(known(qlid) && !known(q3id)) rememberFavorite(qlid,&*model.entries[qlid].last);
                    else {
                        note="Looking up server...";
                        favoriteJob=std::async(std::launch::async,[ep]{return identify(ep,1500ms);});
                    }
                } catch(...) {note="Enter a valid IPv4 or IPv4:port";}
            }
            if(w.hit(favoritePopX,favoritePopY,280,78)) w.click=false;
        }
        if(!context.empty()){
            string id=context;
            auto ep=savedTarget(id).endpoint;
            auto& row=model.entries[id];
            auto s=row.last?&*row.last:nullptr;
            auto name=s?plainName(s->name):string{};
            auto address=ep.ip+":"+std::to_string(s?s->gamePort.value_or(ep.port):ep.port);
            int height=hideMenu?152:220;
            int x=hideMenu?hideX:menuX, y=hideMenu?hideY:menuY;
            y=std::clamp(y,5,std::max(5,viewH-height-8));
            w.rect(x,y,250,height,10,popupBorder);
            w.rect(x+1,y+1,248,height-2,9,popup);
            int ty=y+8;
            auto item=[&](string text,bool enabled=true){
                bool over=w.hit(x+6,ty,238,34);
                if(over && enabled) w.rect(x+6,ty,238,34,6,popupHover);
                label(x+14,ty+22,text,222,enabled?white:faint);
                ty+=34;
                return menuClick && enabled && over;
            };
            if(menuClick) context.clear();
            if(!hideMenu){
                bool full=s && s->capacity && s->occupied && *s->occupied>=*s->capacity;
                if(item(launching.empty()?(full?"Connect (full)":"Connect"):"Starting",!full && launching.empty() && !gameExiting && !updating)) connect(id);
                if(item(p.favorites.count(id)?"Remove from favorites":"Add to favorites")){
                    if(!p.favorites.erase(id)) p.favorites.insert(id);
                    dirty=true;refresh();
                }
                auto pin=std::find(p.pinned.begin(),p.pinned.end(),id);
                if(item(pin==p.pinned.end()?"Pin to Home":"Unpin from Home")){
                    if(pin==p.pinned.end()) p.pinned.push_back(id);else p.pinned.erase(pin);
                    dirty=true;refresh();
                }
                auto& watch=row.watch;
                bool active=full?watch.slot:bool(watch.threshold);
                if(item(active?"Stop notification":full?"Notify on free slot":"Notify when active",
                        active || (s && row.error.empty() && (full || s->canNotify(p.threshold(*s)))))){
                    if(full){watch.slot=!watch.slot;watch.wasFull=true;}
                    else if(active) watch.threshold.reset();
                    else watch.subscribe(*s,p.threshold(*s));
                    refresh();
                }
                if(item("Copy address")) note=SDL_SetClipboardText(address.c_str())?"Copied "+address:"Copy failed";
                if(item("Hide from Servers   >")){
                    context=id;hideMenu=true;
                    hideX=menuX;
                    int firstY=std::clamp(menuY,5,std::max(5,viewH-228));
                    hideY=std::clamp(firstY+220-152,5,std::max(5,viewH-160));
                }
            }else{
                bool hidden=false;
                if(item("Only this address")){p.ignoredAddresses.insert(id);hidden=true;}
                if(item("All ports on "+ep.ip)){p.ignoredIPs.insert(ep.ip);hidden=true;}
                if(item("Exact name: "+name,!name.empty())){p.ignoredNames.insert(name);hidden=true;}
                if(item("<  Back")){context=id;hideMenu=false;}
                if(hidden){
                    dirty=true;copyPopup.clear();
                    note="Hidden in Servers. Restore in Settings / Ignore list";
                }
            }
        }
        if(drop==3 || drop==4){
            bool modeMenu=drop==4;
            int panel=0,height=0,x=0,y=0;
            dropBounds(x,y,panel,height);
            w.rect(x,y,panel,height,8,popupBorder);
            w.rect(x+1,y+1,panel-2,height-2,7,popup);
            const char* names[]={"White","Graphite","Coal","Rose","Teal"};
            int ids[]={3,2,1,4,5};
            for(int i=0;i<(modeMenu?3:5);i++){
                int ty=y+6+i*28;
                bool on=modeMenu?int(opts.launchMode)==i:p.theme==ids[i];
                bool over=w.hit(x+6,ty,panel-12,26);
                if(on || over) w.rect(x+6,ty,panel-12,26,6,on?selectedFill:popupHover);
                label(x+14,ty+18,modeMenu?launchNames[i]:names[i],panel-28,white,13);
                if(dropClick && over){
                    if(modeMenu){
                        hints.acknowledge(features::launchMode);
                        opts.launchMode=LaunchMode(i);
                        saveSettings(opts);
                    } else {p.theme=ids[i];dirty=true;applyTheme();}
                    drop=0;dropClick=false;
                }
            }
            if(drop && dropClick) drop=0;
        } else if(drop){
            std::set<string> options;
            std::map<string,string> labels;
            for(auto& item:model.entries) if(item.second.last) {
                auto& s=*item.second.last;
                auto value=drop==1?s.mode:s.mod;
                if(value.empty() || !options.insert(value).second) continue;
                labels[value]=drop==1?modeName(s):value;
            }
            auto& selected=drop==1?p.modes:p.mods;
            int rows=std::max(1,std::min(8,int(options.size())));
            int limit=std::max(0,int(options.size())-rows);
            bool scrollable=limit>0;
            int panel=0,height=0,x=0,y=0;
            dropBounds(x,y,panel,height);
            dropScroll=std::clamp(dropScroll-dropWheel,0,limit);
            w.rect(x,y,panel,height,8,popupBorder);
            w.rect(x+1,y+1,panel-2,height-2,7,popup);
            int i=0;
            for(auto& value:options){
                if(i<dropScroll){++i;continue;}
                if(i>=dropScroll+rows) break;
                int ty=y+6+(i-dropScroll)*28;
                bool on=selected.count(value);
                bool over=w.hit(x+6,ty,panel-(scrollable?22:12),26);
                if(over) w.rect(x+6,ty,panel-(scrollable?22:12),26,6,popupHover);
                w.rect(x+12,ty+6,14,14,3,on?white:line);
                if(on) box(x+15,ty+9,8,8,popup);
                label(x+32,ty+18,labels[value],panel-(scrollable?58:48),white,13);
                if(dropClick && over){
                    if(on) selected.erase(value); else selected.insert(value);
                    dirty=true;scroll=0;dropClick=false;
                }
                ++i;
            }
            if(scrollable){
                int track=rows*28, thumb=std::clamp(int(double(track)*rows/int(options.size())),18,track-1);
                int travel=track-thumb;
                int barX=x+panel-14, barY=y+6;
                int pos=limit?int(double(travel)*dropScroll/limit):0;
                bool over=w.hit(barX,barY,12,track);
                int mouse=int(w.my)-barY;
                if(dropEnter && over){
                    barDrag="drop";
                    grab=mouse>=pos && mouse<pos+thumb?mouse-pos:thumb/2;
                }
                if(barDrag=="drop"){
                    pos=std::clamp(mouse-grab,0,travel);
                    dropScroll=travel?int(std::round(double(pos)*limit/travel)):0;
                    dropClick=false;
                }
                int color=barDrag=="drop"?white:over?scrollHover:scrollIdle;
                box(barX+3,barY,6,track,line);
                w.rect(barX+2,barY+pos,8,thumb,4,color);
            }
            if(!options.size()) label(x+12,y+24,drop==1?"No modes yet":"No mods yet",136,muted,13);
            if(drop && dropClick) drop=0;
        }
        if(!copyPopup.empty()){
            auto found=copies.find(copyPopup);
            if(page!=1 || found==copies.end() || found->second.size()<2) copyPopup.clear();
            else {
                auto& members=found->second;
                int rows=std::max(1,std::min(8,int(members.size())));
                int limit=std::max(0,int(members.size())-rows);
                bool scrollable=limit>0;
                int panel=0,height=0,x=0,y=0;
                copyBounds(x,y,panel,height);
                if(w.hit(x,y,panel,height)){w.enter=w.click=false;w.wheel=0;}
                copyScroll=std::clamp(copyScroll-copyWheel,0,limit);
                w.rect(x,y,panel,height,8,popupBorder);
                w.rect(x+1,y+1,panel-2,height-2,7,popup);
                for(int i=0;i<rows && i+copyScroll<int(members.size());++i){
                    auto& id=members[i+copyScroll];
                    auto& row=model.entries[id];
                    auto s=row.last?&*row.last:nullptr;
                    int ty=y+6+i*24;
                    bool on=id==selected;
                    bool over=w.hit(x+6,ty,panel-(scrollable?22:12),22);
                    if(on || over) w.rect(x+6,ty,panel-(scrollable?22:12),22,6,on?selectedFill:popupHover);
                    label(x+12,ty+16,id.substr(4),panel-(scrollable?78:64),white,12);
                    rightLabel(x+panel-(scrollable?28:16),ty+16,s && row.error.empty()?metric(s->ping):"-",muted,12);
                    if(copyClick && over){
                        selected=id;refresh();focus(0);copyPopup.clear();copyClick=false;
                    }
                }
                if(scrollable){
                    int track=rows*24, thumb=std::clamp(int(double(track)*rows/int(members.size())),18,track-1);
                    int travel=track-thumb;
                    int barX=x+panel-14, barY=y+6;
                    int pos=limit?int(double(travel)*copyScroll/limit):0;
                    bool over=w.hit(barX,barY,12,track);
                    int mouse=int(w.my)-barY;
                    if(copyEnter && over){
                        barDrag="copies";
                        grab=mouse>=pos && mouse<pos+thumb?mouse-pos:thumb/2;
                    }
                    if(barDrag=="copies"){
                        pos=std::clamp(mouse-grab,0,travel);
                        copyScroll=travel?int(std::round(double(pos)*limit/travel)):0;
                        copyClick=false;
                    }
                    int color=barDrag=="copies"?white:over?scrollHover:scrollIdle;
                    box(barX+3,barY,6,track,line);
                    w.rect(barX+2,barY+pos,8,thumb,4,color);
                }
                if(!copyPopup.empty() && copyClick) copyPopup.clear();
            }
        }
        if(preview && page==7 && SDL_getenv("QLA_PREVIEW_SELECTION")){
            configsView.beginSelection(opts);
        }
        if(configsView.selection){
#include "config_selection.inl"
        }
        if(auto action=launchRequested()) return *action;
        if(!launching.empty()) w.shade(W,H);
        if(w.click) focus(0);
        if(!(SDL_GetMouseState(nullptr,nullptr)&SDL_BUTTON_LMASK)){drag.clear();barDrag.clear();}
        if(!drag.empty() && grabCursor) SDL_SetCursor(grabCursor);
        else if(linkHover && pointerCursor) SDL_SetCursor(pointerCursor);
        else SDL_SetCursor(arrowCursor);
        if(dirty && !edit) {
            for(auto& item:model.entries){
                auto& row=item.second;
                if(!row.watch.threshold || !row.last) continue;
                int n=p.threshold(*row.last);
                if(n!=*row.watch.threshold){
                    row.watch.threshold.reset();
                    row.watch.subscribe(*row.last,n);
                }
            }
            save();
        }
        if(preview){
            if(shots.job.valid()) shots.job.wait();
            for(auto& item:shots.loading) if(item.second.valid()) item.second.wait();
            static int frames=0;
            if(++frames>1 && (page!=7 || configsView.pending.empty())){
                auto frame=SDL_RenderReadPixels(w.r,nullptr);
                require(frame && SDL_SavePNG(frame,("browser-"+std::to_string(page)+".png").c_str()),"Preview failed");
                SDL_DestroySurface(frame);
                if(++page>7) return Action::Quit;
            }
        }
        w.punchCorners(W,H,(SDL_GetWindowFlags(w.window)&SDL_WINDOW_MAXIMIZED)?0:12);
        w.frameBorder(W,H,(SDL_GetWindowFlags(w.window)&SDL_WINDOW_MAXIMIZED)?0:12,line);
        SDL_RenderPresent(w.r);
        if(!w.vsync){
            Uint64 spent=SDL_GetTicksNS()-frameStart;
            if(spent<16666667ull) SDL_DelayNS(16666667ull-spent);
        }
    }
}
