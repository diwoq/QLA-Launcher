#define QLA_TEST
#define SDL_MAIN_HANDLED
#include "main.cpp"
#include "server_model.h"
#include <iostream>
#include <sstream>
#include <future>
#include <atomic>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#endif

string configAsset(const string&,size_t);

// Explicit live smoke test, separate from the offline CI suite.
static void checkGalleryDownloads(const fs::path& root){
    require(!fs::exists(root),"Use a fresh test directory");
    fs::create_directories(root);
    auto visit=[&](const char* phase,bool online,bool cold){
        size_t requests=0,images=0,bytes=0;
        auto catalog=configs::catalog(root,online);
        for(auto& profile:catalog.profiles){
            for(size_t i=0;i<catalog.scenes.size();++i){
                auto& digest=profile.imageHashes.at(i);
                auto data=configs::preview(root,profile.id,catalog.scenes[i].id,digest,
                    [&](const string& path,size_t limit){
                        require(online,"Offline cache miss: "+path);
                        std::cout<<"GET "<<path<<std::endl;
                        ++requests;
                        return configAsset(path,limit);
                    });
                require(sha(data)==digest,"Invalid cached image");
                ++images;
                bytes+=data.size();
            }
        }
        std::cout<<phase<<": "<<images<<" images, "<<bytes<<" bytes, "<<requests<<" JPEG requests"<<std::endl;
        require(images>0 && requests==(cold?images:0),"Unexpected JPEG request count");
    };
    visit("Cold",true,true);
    visit("Warm",true,false);
    visit("Offline",false,false);
}

static void snapshot(const char* name) {
    auto output=std::getenv("QLA_TEST_SCREENSHOTS");
    if(!output) return;
    int count=0;
    SDL_Window** windows=SDL_GetWindows(&count);
    if(count) {
        auto frame=SDL_RenderReadPixels(SDL_GetRenderer(windows[0]),nullptr);
        if(frame) {
            SDL_SavePNG(frame,(fs::path(output)/name).u8string().c_str());
            SDL_DestroySurface(frame);
        }
    }
    SDL_free(windows);
}

int main(int argc,char** argv) {
    try {
        if(argc==3 && string(argv[1])=="--config-downloads"){
            checkGalleryDownloads(fs::absolute(fs::u8path(argv[2])));
            return 0;
        }
        // The maintainer tool uses the launcher's actual parser, never the source CFG.
        if(argc==2 && string(argv[1])=="--filter-profile"){
            string line;
            size_t skipped=0;
            while(std::getline(std::cin,line)){
                if(line.empty() || line.rfind("//",0)==0) continue;
                try {std::cout<<configs::filter(line,127);}
                catch(const std::runtime_error&){++skipped;}
            }
            if(skipped) std::cerr<<skipped<<" unsupported lines omitted\n";
            return 0;
        }
        if(argc==2 && string(argv[1])=="--validate-profile"){
            std::ostringstream input;
            input<<std::cin.rdbuf();
            configs::filter(input.str(),127);
            return 0;
        }
        if(argc==3 && string(argv[1])=="--config-center"){
            Options opts;
            opts.root=fs::absolute(fs::u8path(argv[2]));
            require(!fs::exists(opts.root),"Use a fresh test directory");
            auto base=opts.root/"baseqz";
            fs::create_directories(base);
            auto gallery=configs::catalog();
            require(gallery.profiles.size()==3 && gallery.scenes.at(gallery.cover).id=="03_lightning","Catalog cover");
            auto& diwoc=gallery.profiles.at(1);
            require(diwoc.id=="diwoc" && diwoc.imageHashes.size()==5 && diwoc.fov=="95" && diwoc.available==127,"Diwoc metadata");
            auto cacheRoot=opts.root/"cache-test";
            fs::create_directory(cacheRoot);
            int requests=0;
            auto fetch=[&](const string& path,size_t){
                require(path=="diwoc/03_lightning.jpg","Unexpected preview URL");
                ++requests;
                return "frame"s;
            };
            auto image=[&](string hash){return configs::preview(cacheRoot,"diwoc","03_lightning",hash,fetch);};
            require(image(sha("frame"))=="frame" && image(sha("frame"))=="frame" && requests==1,"Preview cache hit");
            auto cached=cacheRoot/"config-center/cache/diwoc/03_lightning.jpg";
            writeFile(cached,"broken");
            require(image(sha("frame"))=="frame" && requests==2,"Repair corrupted preview");
            bool mismatch=false;
            try{image(sha("changed"));}catch(const std::exception&){mismatch=true;}
            require(mismatch && requests==3 && readFile(cached)=="frame","Reject stale image");
            auto source=[&](const string& path,size_t){
                if(path=="extra/player.cfg") return "set cg_fov 105"s;
                require(path=="index.json","Unexpected catalog request");
                return R"({"scenes":[["shot","Map","Shot"]],"cover":"shot","profiles":[{"id":"extra","name":"Extra","description":"Test","revision":1,"images":{"shot":")"s+sha("frame")+R"("}}]})";
            };
            auto dir=cacheRoot/"config-center/cache";
            fs::create_directory(dir/"extra");
            writeFile(dir/"extra/shot.jpg","frame");
            fs::create_directory(dir/"old");
            writeFile(dir/"old/shot.jpg","old");
            writeFile(dir/"old/notes.txt","keep");
            configs::catalog(cacheRoot);
            require(fs::exists(cached),"Offline startup pruned previews");
            for(int failure=0;failure<3;++failure){
                bool rejected=false;
                try{
                    configs::catalog(cacheRoot,true,[&](const string& path,size_t limit){
                        if(failure==0) throw std::runtime_error("Offline");
                        if(failure==1) return "invalid"s;
                        if(path=="extra/player.cfg") return "exec bad"s;
                        return source(path,limit);
                    });
                }catch(const std::exception&){rejected=true;}
                require(rejected && fs::exists(cached) && fs::exists(dir/"old/shot.jpg"),"Failed refresh pruned previews");
            }
            auto online=configs::catalog(cacheRoot,true,source);
            require(!fs::exists(dir/"diwoc") && !fs::exists(dir/"old/shot.jpg") &&
                    readFile(dir/"old/notes.txt")=="keep" && readFile(dir/"extra/shot.jpg")=="frame","Prune removed profiles only");
            require(image(sha("frame"))=="frame" && !fs::exists(dir/"diwoc"),"Late preview recreated removed cache");
            require(online.profiles.at(0).id=="extra" && configs::catalog(cacheRoot).profiles.at(0).fov=="105","Offline snapshot");
            writeFile(cacheRoot/"config-center/cache/catalog.json","broken");
            require(configs::catalog(cacheRoot).profiles.size()==3,"Invalid cache fallback");
            string original="seta name \"LocalPlayer\"\nseta r_windowedMode 11\nseta r_fullscreen 0\n"
                "seta r_mapGreyScale 1\nseta r_nomip 1\nseta r_intensity 1.5\nseta r_mapOverBrightBits 1\n";
            string binds="bind SPACE +moveup\nseta sensitivity 2.75\nseta cg_drawCrosshair 7\n"
                "seta cg_crosshairStyle 1\nseta cg_crosshairUseRGB 1\nseta cg_crosshairRGB 0xFF0000FF\n";
            string autoexec="set cg_fov 91\nset cg_drawGun 1\n";
            writeFile(base/"qlaconfig.cfg",original);
            writeFile(base/"qlarepconfig.cfg",binds);
            writeFile(base/"autoexec.cfg",autoexec);
            vector<string> connect={"+connect","127.0.0.1:27960"};
            require(configs::arguments(opts,connect)==connect,"Personal launch");
            configs::install(opts.root,diwoc);
            require(configs::installed(opts.root,diwoc),"Download");
            opts.profile=diwoc.id;
            opts.profileGroups[diwoc.id]=configs::Graphics|configs::Models;
            saveSettings(opts);
            Options loaded;
            loaded.root=opts.root;
            loadSettings(loaded);
            require(loaded.profile==diwoc.id && loaded.profileGroups==opts.profileGroups,"Persist settings");
            auto args=configs::arguments(loaded,connect);
            auto home=opts.root/"config-center"/"profiles"/"diwoc";
            require(args==vector<string>{"+set","fs_homepath",home.u8string(),"+connect",connect.back()},"Isolated connection");
            auto profile=home/"baseqz";
            require(readFile(profile/"qlaconfig.cfg")==original && readFile(profile/"qlarepconfig.cfg")==binds,"Personal settings");
            auto cfg=readFile(profile/"autoexec.cfg");
            require(cfg.find(autoexec)==0 && cfg.find("cg_fov \"95\"")!=string::npos &&
                    cfg.find("cg_crosshairStyle")==string::npos && cfg.find("cg_forceEnemyModel \"keel\"")!=string::npos &&
                    fs::exists(profile/"brightitems"/"diwoc.cfg"),"Group selection");
            require(readFile(base/"autoexec.cfg")==autoexec,"Personal autoexec was changed");
            auto copies=configs::backups(opts.root);
            require(copies.size()==1,"Automatic backup");
            writeFile(base/"qlaconfig.cfg","test");
            configs::restore(opts.root,copies.front());
            require(readFile(base/"qlaconfig.cfg")==original && configs::backups(opts.root).size()==2,"Restore safety copy");
            for(int i=0;i<11;++i){
                SDL_Delay(2);
                configs::backup(opts.root,false);
            }
            require(configs::backups(opts.root).size()==11,"Keep ten automatic and one manual backup");
            auto downloads=opts.root/"config-center"/"downloads";
            writeFile(downloads/"classic.cfg","set cg_fov 90\r\nset r_picmip 0\r\nset cg_drawGun 1\r\n"
                "set cg_drawCrosshair 2\r\nset cg_crosshairSize 48\r\nset cg_crosshairColor 25\r\n");
            require(configs::installed(opts.root,gallery.profiles.at(0)),"Upgrade Classic revision 1");
            opts.profile="classic";
            opts.profileGroups["classic"]=configs::Graphics|configs::Crosshair;
            auto classicArgs=configs::arguments(opts,{});
            auto classicCfg=readFile(fs::u8path(classicArgs.at(2))/"baseqz"/"autoexec.cfg");
            require(classicCfg.find("r_mapGreyScale \"0\"")!=string::npos &&
                    classicCfg.find("cg_crosshairStyle \"0\"")!=string::npos &&
                    classicCfg.find("cg_crosshairUseRGB \"0\"")!=string::npos,"Override custom graphics and crosshair");
            auto& mirage=gallery.profiles.at(2);
            require(mirage.id=="mirage" && mirage.imageHashes.size()==5 && mirage.available==127 &&
                    configs::filter(mirage.cfg,configs::Binds).find("bind q \"weapon 5\"")!=string::npos,"Mirage profile");
            Options trial;
            trial.root=opts.root/"steamapps/common/Quake Live";
            fs::create_directories(trial.root/"baseqz");
            configs::install(trial.root,mirage);
            trial.profile=mirage.id;
            auto runMirage=[&](){
                return fs::u8path(configs::arguments(trial,{}).at(2))/"baseqz";
            };
            require(readFile(runMirage()/"autoexec.cfg").find("ui/hud3.txt")!=string::npos,"Missing Trix fallback");
            auto trix=opts.root/"steamapps/workshop/content/282440/543326437/baseq3/ui/lmiol";
            fs::create_directories(trix);
            for(auto file:{"trix2_unbars.cfg","trix2.menu","scorebox.menu"}) writeFile(trix/file,"test");
            auto mirageHome=runMirage();
            require(readFile(mirageHome/"autoexec.cfg").find("ui/lmiol/trix2_unbars.cfg")!=string::npos &&
                    readFile(mirageHome/"ui/lmiol/trix2.menu")=="test","Local Trix HUD");
            trial.profileGroups[mirage.id]=configs::Graphics;
            require(readFile(runMirage()/"autoexec.cfg").find("cg_hudFiles")==string::npos,"Optional HUD");
            require(configs::filter(diwoc.cfg,configs::Crosshair).find("r_mapGreyScale")==string::npos &&
                    configs::filter(diwoc.cfg,configs::Graphics).find("cg_crosshairStyle")==string::npos,"Independent overrides");
            writeFile(downloads/"diwoc.cfg","set cg_fov 110\n");
            require(!configs::installed(opts.root,diwoc),"Never replace customized profiles");
            configs::install(opts.root,diwoc);
            for(auto bad:{"set name someone","set r_mode 20","set r_fullscreen 1","set cg_fov 99;quit","exec test","bind w quit","bind q \"weapon 5;quit\"","set cg_hudFiles ../test","set cg_brightItemsConfig ../test"}){
                bool rejected=false;
                try {configs::filter(bad,127);}catch(...){rejected=true;}
                require(rejected,"Unexpected setting accepted");
            }
            require(configs::filter("bind w +forward\nset sensitivity 3\nset s_volume 1",configs::Mouse)=="set sensitivity \"3\"\n","Optional groups");
            std::cout<<"PASS: catalog, isolation, group selection, backups and restore\n";
            return 0;
        }
        if(argc==2 && string(argv[1])=="--instance-child"){
            require(!claimLauncher(),"Duplicate launcher acquired listener");
            return 0;
        }
        if(argc==2 && string(argv[1])=="--instance-test"){
            require(claimLauncher(),"Close the running launcher before this test");
            auto self=fs::canonical(fs::u8path(argv[0])).u8string();
            const char* command[]={self.c_str(),"--instance-child",nullptr};
            auto child=SDL_CreateProcess(command,false);
            require(child!=nullptr,SDL_GetError());
            int code=-1;
            bool done=SDL_WaitProcess(child,true,&code);
            SDL_DestroyProcess(child);
            require(done && code==0 && launcherEvent()==LauncherEvent::Show,"Missing activation");
            require(launcherEvent()==LauncherEvent::None,"Activation repeated");
            auto upgrade=std::async(std::launch::async,retireLauncher);
            auto deadline=SDL_GetTicks()+3000;
            while(launcherEvent()!=LauncherEvent::Replace){
                require(SDL_GetTicks()<deadline,"Missing upgrade handoff");
                SDL_Delay(10);
            }
            releaseLauncher();
            upgrade.get();
            require(claimLauncher(),"Upgrade did not release listener");
            releaseLauncher();
            return 0;
        }
        if(argc==3 && string(argv[1])=="--update-test"){
            Options opts;
            opts.root=fs::absolute(fs::u8path(argv[2]));
            opts.automatic=true;
            vector<string> args;
            std::atomic<int> installs{0};
            int checks=0;
            auto deadline=SDL_GetTicks()+8000;
            browserHome([&]{
                require(SDL_GetTicks()<deadline,"Update timed out");
                if(!checks) return Status{"Update available","Test",false,true,"1","2",100};
                SDL_Event quit{};
                quit.type=SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
                return Status{"Up to date","Test"};
            },false,opts,args,{},[&](Progress report){
                ++installs;
                report(100);
                report(0);
                return false;
            },[&]{++checks;});
            require(installs==1 && checks==1,"Repeated automatic update");
            return 0;
        }
        if(argc==3 && string(argv[1])=="--gpu-test"){
            // Exercise the real browser update loop without network or installation.
            Options opts;
            opts.root=fs::absolute(fs::u8path(argv[2]));
            opts.automatic=true;
            vector<string> args;
            auto deadline=SDL_GetTicks()+30000;
            browserHome([&]{
                return Status{"Update available","Test",false,true,"1","2",100};
            },false,opts,args,{},[&](Progress report){
                while(SDL_GetTicks()<deadline){
                    SDL_Delay(100);
                    report(1);
                }
                return true;
            });
            return 0;
        }
        if(argc==2 && string(argv[1])=="--mock-client"){
            SDL_Delay(1300);
            return 0;
        }
        if((argc==3 || argc==4) && string(argv[1])=="--launch-test"){
            Options opts;
            opts.root=fs::absolute(fs::u8path(argv[2]));
            auto self=fs::absolute(fs::u8path(argv[0]));
            vector<string> args={"--reconnect"};
            int launches=0;
            bool minimized=false;
            auto deadline=SDL_GetTicks()+(argc==4?30000:8000);
            require(claimLauncher(),"Another launcher is running");
            bool focused=false;
            bool early=false;
#ifdef _WIN32
            bool switchAway=argc==4 && SDL_getenv("QLA_TEST_SWITCH_AWAY") && *SDL_getenv("QLA_TEST_SWITCH_AWAY");
            HWND other=nullptr;
            Uint64 gameActive=0;
#endif
            auto action=browserHome([&]{
                require(SDL_GetTicks()<deadline,"Timed out waiting for restore");
                int count=0;
                auto windows=SDL_GetWindows(&count);
                bool down=false;
                for(int i=0;i<count;i++) down|=(SDL_GetWindowFlags(windows[i])&SDL_WINDOW_MINIMIZED)!=0;
                SDL_free(windows);
                if(down) minimized=true;
#ifdef _WIN32
                if(argc==4 && down && !other){
                    auto fg=GetForegroundWindow();
                    wchar_t title[32]={};
                    if(fg) GetWindowTextW(fg,title,32);
                    if(std::wstring(title)==L"QLA"){
                        if(!gameActive){
                            gameActive=SDL_GetTicks();
                            std::cout<<"Game in foreground"<<std::endl;
                        }
                        if(switchAway && SDL_GetTicks()-gameActive>500){
                            other=CreateWindowW(L"STATIC",L"Focus test",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
                                100,100,320,180,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                            require(other && SetForegroundWindow(other),"Could not switch windows");
                        }
                    }
                }
#endif
                if(minimized && !down){
                    if(argc==4 && !early){
                        early=clientRunning();
                        std::cout<<"Restored before process exit: "<<early<<std::endl;
                        focused=SDL_GetKeyboardFocus()!=nullptr;
#ifdef _WIN32
                        auto active=GetForegroundWindow();
                        auto keyboard=SDL_GetKeyboardFocus();
                        focused=keyboard && active==SDL_GetPointerProperty(SDL_GetWindowProperties(keyboard),
                            SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr);
                        if(switchAway){
                            require(other && active==other,"Launcher took focus from another window");
                            DestroyWindow(other);
                            std::cout<<"Other window kept focus"<<std::endl;
                        }
#endif
                        std::cout<<"Launcher keyboard focus after quit: "<<focused<<std::endl;
                    }
                    if(argc==4 && clientRunning()) return Status::unavailable(true);
                    require(!clientRunning() && args.empty(),"Restored before exit or left stale arguments");
                    opts.launchMode=LaunchMode::Close;
                    args={"--connect","127.0.0.1"};
                }
                return Status::unavailable(true);
            },false,opts,args,[&]{
                if(++launches!=1) return;
                if(argc==4){
                    auto game=fs::absolute(fs::u8path(argv[3]));
                    require(!clientRunning(),"Close the existing game before testing");
                    launchClient(game,{"+set","fs_homepath",opts.root.u8string(),"+set","r_fullscreen","0",
                        "+set","com_maxfps","60","+wait","180","+quit"});
                    focusClient(game);
                } else launchClient(self,{"--mock-client"});
            });
#ifdef _WIN32
            require(argc!=4 || gameActive,"Game was never in foreground");
            require(argc!=4 || focused!=switchAway,"Unexpected foreground window after quit");
#else
            require(argc!=4 || focused,"Launcher did not regain keyboard focus");
#endif
            releaseLauncher();
            require(minimized && launches==2 && action==Action::Play,"Launch lifecycle");
            return 0;
        }
        if(argc==3 && string(argv[1])=="--browser-preview"){
            Options opts;
            opts.root=fs::u8path(argv[2]);
            vector<string> args;
            Status previewStatus{"Up to date","Ready"};
            previewStatus.installed="0.0.1-alpha-12";
            previewStatus.available="0.0.1-alpha-12";
            if(SDL_getenv("QLA_PREVIEW_UPDATE")){
                previewStatus={"Update available","Ready",false,true};
                previewStatus.installed="0.0.1-alpha-12";
                previewStatus.available="0.0.1-alpha-13";
            }
            browserHome([&]{return previewStatus;},true,opts,args);
            return 0;
        }
        if(argc==3 && string(argv[1])=="--server-history") {
            auto root=fs::u8path(argv[2]);
            Options options;
            options.root=root;
            loadSettings(options);
            require(options.launchMode==LaunchMode::Minimize && options.restoreOnExit,"Legacy launch defaults");
            FeatureHints hints(options);
            require(hints.hasNew(4) && !hints.hasNew(1),"Legacy settings indicator");
            auto& modeFeature=features::launchMode;
            require(!hints.observe(modeFeature,true,0) && !hints.observe(modeFeature,false,1900) &&
                    !hints.observe(modeFeature,true,2000) && !hints.observe(modeFeature,true,3999) &&
                    hints.observe(modeFeature,true,4000),"Continuous viewing required");
            require(hints.marked(modeFeature) && hints.hasNew(4),"Keep marker while reading");
            hints.leavePage();
            require(!hints.marked(modeFeature),"Clear marker on page exit");
            options.launchMode=LaunchMode::KeepOpen;
            require(!hints.hasNew(4),"Hidden setting must not keep tab marked");
            options.launchMode=LaunchMode::Minimize;
            require(hints.hasNew(4) && hints.acknowledge(features::restoreOnExit) &&
                    !hints.hasNew(4),"Immediate acknowledgment");
            for(auto mode:{LaunchMode::KeepOpen,LaunchMode::Close,LaunchMode::Minimize}){
                options.launchMode=mode;
                options.restoreOnExit=false;
                saveSettings(options);
                Options copy;
                copy.root=root;
                loadSettings(copy);
                require(!FeatureHints(copy).hasNew(4),"Seen features persisted");
                require(copy.launchMode==mode && !copy.restoreOnExit,"Launch settings round trip");
            }
            servers::Snapshot s{};
            s.query=requestedServer(root,{"--connect","127.0.0.1:27961"});
            s.game=servers::Game::QL;
            s.protocol=91;
            s.gamePort=27960;
            recordServerLaunch(root,s);
            auto endpoint=requestedServer(root,{"--reconnect"});
            require(endpoint.port==27961 && endpoint.ip=="127.0.0.1","Wrong query port");
            require(servers::connectArguments(s)==vector<string>{"+connect","127.0.0.1:27960"},
                    "Wrong launch arguments");
            auto prefs=servers::Preferences::load(root);
            auto id=servers::key({s.game,s.query});
            prefs.pinned={id,"q3a/127.0.0.1:27960"};
            prefs.favorites.insert(id);
            prefs.aliases[id]="My Arena";
            prefs.homeAnchor=id;
            prefs.homeOffset=36;
            prefs.filter.ignoreBots=true;
            prefs.thresholds[id]=3;
            prefs.search="arena";
            prefs.ignoredNames.insert("Free");
            prefs.ignoredIPs.insert("192.0.2.1");
            prefs.ignoredAddresses.insert("q3a/192.0.2.2:27960");
            prefs.save(root);
            auto rules=servers::Preferences::load(root);
            auto sample=s;
            sample.name="  ^1FREE ";
            require(rules.ignored(sample),"Ignore cleaned name");
            sample.name="Free Arena";
            require(!rules.ignored(sample),"Exact name only");
            sample.query.ip="192.0.2.1";
            require(rules.ignored(sample),"Ignore all ports");
            sample.game=servers::Game::Q3A;
            sample.query={"192.0.2.2",27960};
            require(rules.ignored(sample),"Ignore single endpoint");
            sample.query.port++;
            require(!rules.ignored(sample),"Keep sibling port");
            auto copy=servers::Preferences::load(root);
            require(copy.encode()==prefs.encode() && copy.matches(s) && copy.threshold(s)==3,
                    "Server preferences round trip");
            require(!fs::exists(root/"servers.json"),"Legacy servers file removed");
            require(readConfig(root).contains("servers"),"Servers stored in launcher.json");
            require(readConfig(root).contains("serverLaunches"),"Launch history kept");
            require(copy.showLastPlayed,"Default last played card");
            require(copy.theme==2,"Default graphite theme");
            prefs.showLastPlayed=false;
            prefs.theme=1;
            prefs.save(root);
            require(!servers::Preferences::load(root).showLastPlayed,"Saved last played card");
            require(servers::Preferences::load(root).theme==1,"Saved coal theme");
            prefs.theme=3;
            prefs.save(root);
            require(servers::Preferences::load(root).theme==3,"Saved soft paper theme");
            prefs.showLastPlayed=true;
            prefs.theme=2;
            copy.pinned.clear();
            copy.save(root);
            auto changed=servers::Preferences::load(root);
            require(changed.homeOffset==0 && changed.favorites.count(id),"Independent favorites");
            s.name="^1Red ^7Team";
            changed.search="red team";
            require(changed.matches(s),"Color code search");
            require(servers::plainName("^1Red")=="Red","Strip digit colors");
            require(servers::plainName("^^44Q3MSK FREEZE")=="Q3MSK FREEZE","Strip doubled caret colors");
            require(servers::plainName("^xff0000Nick")=="Nick","Strip hex colors");
            require(servers::plainName("^X00FF00^nNick")=="Nick","Strip hex colors and reset");
            require(servers::plainName("^BBlink^NName")=="BlinkName","Strip OSP control codes");
            changed.search="nick";
            s.name="^xff0000Nick";
            require(changed.matches(s),"Hex color search");
            changed.modes={"3","4"};
            s.mode="3";
            require(changed.matches(s),"Multi mode filter");
            s.mode="0";
            require(!changed.matches(s),"Reject other modes");
            changed.modes.clear();
            changed.mods={"baseq3","osp"};
            s.mod="osp";
            require(changed.matches(s),"Multi mod filter");
            s.mod="cpma";
            require(!changed.matches(s),"Reject other mods");
            changed.mods.clear();
            changed.search="127.0.0.1:27960";
            s.name="^1Red ^7Team";
            require(changed.matches(s),"Game port search");
            auto legacy=servers::Preferences::decode(changed.encode());
            require(legacy.modes.empty() && legacy.mods.empty(),"Empty filter sets");
            auto old=nlohmann::json::parse(changed.encode());
            old["mode"]="3";
            old["mod"]="osp";
            auto migrated=servers::Preferences::decode(old.dump());
            require(migrated.modes==std::set<string>{"3"} && migrated.mods==std::set<string>{"osp"},
                    "Legacy single filter");
            auto kept=readConfig(root);
            kept.erase("servers");
            writeConfig(root,kept);
            writeFile(root/"servers.json",changed.encode());
            auto fromLegacy=servers::Preferences::load(root);
            require(fromLegacy.encode()==changed.encode() && !fs::exists(root/"servers.json") &&
                    readConfig(root).contains("servers") && readConfig(root).contains("serverLaunches"),
                    "Migrated servers.json into launcher.json");
            servers::ServerModel model;
            model.discoverPublic([](servers::Game g)->servers::Directory {
                if(g==servers::Game::QL) throw std::runtime_error("offline");
                return {{},{"empty"}};
            });
            for(int i=0;model.discovering() && i<200;i++) {
                model.poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            require(!model.discovering() && model.warnings.size()==2,"Async directory failures");
            return 0;
        }
        if(argc>=4 && string(argv[1])=="--probe-update") {
            if(readFile(fs::u8path(argv[0])).back()=='!') return 2;
            auto root=fs::canonical(fs::u8path(argv[0])).parent_path();
            if(!resumeUpdate(root,argv[2],argv[3])) return 1;
            writeFile(root/"resumed.json",Json(vector<string>(argv+4,argv+argc)).dump());
            return 0;
        }
        if(argc==2 && string(argv[1])=="--ui-test") {
            string path=R"(C:\Program Files (x86)\Steam\steamapps\common\Quake Live)";
            auto longPath=path+R"(\another directory\with a long name)";
            auto lines=pathLines(longPath);
            require(lines.size()==2 && lines[0]+lines[1]==longPath,"Path wrapping");
            auto press=[](float x,float y) {
                SDL_Event e{};
                e.type=SDL_EVENT_MOUSE_BUTTON_UP;
                e.button.button=SDL_BUTTON_LEFT;
                e.button.x=x;
                e.button.y=y;
                SDL_PushEvent(&e);
            };
            Options opts;
            opts.root=fs::u8path(path);
            std::thread closer([&]{
                for(int i=0;i<100 && !SDL_WasInit(SDL_INIT_VIDEO);i++) SDL_Delay(20);
                SDL_Delay(650);
                SDL_RunOnMainThread([](void*){snapshot("setup.png");},nullptr,true);
                press(360,244);
                SDL_Delay(75);
                press(430,244);
                SDL_Delay(75);
                press(530,324);
                SDL_Delay(100);
                SDL_Event quit{};
                quit.type=SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
            });
            bool accepted=false;
            try {accepted=setupDialog(opts);}
            catch(...) {closer.join();throw;}
            closer.join();
            SDL_FlushEvent(SDL_EVENT_QUIT);
            require(!accepted && opts.vulkan && !opts.desktop,"Setup controls");
            auto windowID=[]{
                int count=0;
                auto windows=SDL_GetWindows(&count);
                int width=0,height=0;
                if(count==1) SDL_GetWindowSize(windows[0],&width,&height);
                require(width==720 && height==360,"Fixed size across screens");
                auto id=count==1?SDL_GetWindowID(windows[0]):0;
                SDL_free(windows);
                require(id!=0,"Expected one visible launcher window");
                return id;
            };
            auto initial=windowID();
            press(530,324);
            require(!confirmUpgrade(opts.root/launcher,"",QLA_LAUNCHER_BUILD),"Cancel launcher update");
            press(640,324);
            require(confirmUpgrade(opts.root/launcher,"20250101000000",QLA_LAUNCHER_BUILD),"Accept launcher update");
            auto testDir=fs::temp_directory_path()/("qla-forward-"+std::to_string(SDL_GetPerformanceCounter()));
            fs::create_directories(testDir/"baseq3");
            writeFile(testDir/"baseq3/pak00.pk3","test");
            auto self=fs::canonical(fs::u8path(argv[0]));
            auto dest=testDir/launcher;
            writeFile(dest,"legacy");
            require(launcherBuild(readFile(self))==QLA_LAUNCHER_BUILD,"Embedded build ID");
            int starts=0,questions=0;
            bool accept=false,fail=false;
            auto run=[&]{
                return forwardLauncher(testDir,self,{"--renderer","vulkan"},
                    [&](auto,auto,auto){++questions;return accept;},
                    [&](auto file,auto args){
                        if(fail) throw std::runtime_error("Simulated launch failure");
                        require(file==dest && args.at(1)=="vulkan","Forward arguments");
                        ++starts;
                    });
            };
            require(run() && readFile(dest)=="legacy" && !starts,"Cancel preserves launcher");
            accept=fail=true;
            try {run();} catch(const std::runtime_error& e) {require(string(e.what())=="Simulated launch failure",e.what());}
            require(readFile(dest)=="legacy","Restore launcher");
            fail=false;
            require(run() && starts==1 && readFile(dest)==readFile(self),"Install new launcher");
            require(run() && starts==2 && questions==3,"Identical launcher forwards silently");
            fs::remove_all(testDir);
            {
                std::atomic<bool> stop{false};
                std::mutex receivedLock;
                string received;
                auto wake=[]{
#ifdef _WIN32
                    HANDLE pipe=CreateFileW(L"\\\\.\\pipe\\qla-game",GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
                    if(pipe!=INVALID_HANDLE_VALUE) CloseHandle(pipe);
#endif
                };
                std::thread server([&]{
#ifdef _WIN32
                    while(!stop) {
                        HANDLE pipe=CreateNamedPipeW(L"\\\\.\\pipe\\qla-game",PIPE_ACCESS_DUPLEX,
                            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT,4,256,256,0,nullptr);
                        if(pipe==INVALID_HANDLE_VALUE) {SDL_Delay(20);continue;}
                        BOOL connected=ConnectNamedPipe(pipe,nullptr)?TRUE:GetLastError()==ERROR_PIPE_CONNECTED;
                        char buf[128];
                        DWORD got=0;
                        if(connected && ReadFile(pipe,buf,sizeof(buf)-1,&got,nullptr) && got) {
                            buf[got]=0;
                            string line(buf);
                            if(line.rfind("CONNECT ",0)==0) {
                                auto address=line.substr(8);
                                while(!address.empty() && (address.back()=='\n'||address.back()=='\r')) address.pop_back();
                                {
                                    std::lock_guard<std::mutex> guard(receivedLock);
                                    received=address;
                                }
                                DWORD wrote=0;
                                WriteFile(pipe,"OK\n",3,&wrote,nullptr);
                            }
                        }
                        DisconnectNamedPipe(pipe);
                        CloseHandle(pipe);
                    }
#else
                    (void)0;
#endif
                });
                try {
#ifdef _WIN32
                    for(int i=0;i<50 && !gameAlive();i++) SDL_Delay(20);
                    require(gameAlive(),"Game pipe missing");
                    require(gameConnect("127.0.0.1:27960"),"Game connect IPC");
                    std::lock_guard<std::mutex> guard(receivedLock);
                    require(received=="127.0.0.1:27960","Game connect IPC address");
#endif
                } catch(...) {
                    stop=true;
                    wake();
                    server.join();
                    throw;
                }
                stop=true;
                wake();
                server.join();
            }
            int frames=0;
            if(auto fixture=std::getenv("QLA_TEST_PACK_ROOT")) {
                opts.root=fs::u8path(fixture);
                require(hasStockPacks(opts.root),"Expected complete pack fixture");
            }
            Json game,feed;
            game["platforms"][target]["launcher"]="legacy";
            require(selectLauncher(game,"current",nullptr).empty(),"Bridge fallback");
            require(matches("current",game["platforms"][target]["launcher"]),"Prevent launcher rollback");
            feed={{"serial",launcherSerial+1},{"version","1.0.2"},{"product","QLA-Launcher"}};
            feed["platforms"][target]["launcher"]={{"asset","new.exe"}};
            require(selectLauncher(game,"current",feed)==launcherBase+"download/v1.0.2/","Independent update");
            feed["serial"]=launcherSerial;
            require(selectLauncher(game,"current",feed).empty(),"Ignore same release");
            Json parts=Json::object();
            for(auto& [id,files]:componentFiles) parts[id]=true;
            require(updateSummary(parts)=="Full","Full update");
            parts.erase("launcher");
            require(updateSummary(parts)=="Full","Full client installation");
            parts.erase("dependencies");
            parts.erase("renderers");
            require(updateSummary(parts)=="Engine + VM + Resources","Partial update");
            auto update=home([&]{
                if(++frames==3) {
                    snapshot("launcher.png");
                    press(530,324);
                }
                return Status{"Update available",updateSummary(parts),false,true,"0.0.1-alpha-5","0.0.1-alpha-6",20971520};
            },true,opts);
            require(update==Action::Update,"Update button");
            int errorFrames=0;
            bool retried=false;
            auto retry=home([&]{
                require(windowID()==initial,"Reopened window on update error");
                if(!retried) {
                    if(++errorFrames==3) {snapshot("error.png");press(530,324);}
                    return Status{"Update failed","Download failed. Check your connection and try again.",true};
                }
                if(++errorFrames==6) press(692,24);
                return Status{"Up to date","Ready"};
            },true,opts,{},[&]{retried=true;});
            require(retried && retry==Action::Quit,"Inline error retry");
            int installTries=0,extraChecks=0;
            std::thread retryInstall([&]{
                SDL_Delay(400);
                press(530,324);
                SDL_Delay(500);
                press(530,324);
            });
            auto installed=home([]{
                return Status{"Update available","Engine",false,true,"0.0.1-alpha-5","0.0.1-alpha-6",100};
            },true,opts,{},[&]{++extraChecks;},[&](Progress){
                if(++installTries==1) throw std::runtime_error("Download failed. Check your connection and try again.");
                return false;
            });
            retryInstall.join();
            require(!extraChecks,"Wizard started a duplicate update check");
            require(installTries==2 && installed==Action::Update && windowID()==initial,"Install retry stays in window");
            auto result=home([]{
                SDL_Event enter{};
                enter.type=SDL_EVENT_KEY_DOWN;
                enter.key.key=SDLK_RETURN;
                SDL_PushEvent(&enter);
                return Status::unavailable(true);
            },true,opts);
            require(result==Action::Play,"Offline Play unavailable");
            auto closed=home([]{
                SDL_Event click{};
                click.type=SDL_EVENT_MOUSE_BUTTON_UP;
                click.button.button=SDL_BUTTON_LEFT;
                click.button.x=692;
                click.button.y=24;
                SDL_PushEvent(&click);
                return Status{};
            },true,opts);
            require(closed==Action::Quit,"Close button failed");
            opts.root=fs::temp_directory_path()/("qla-ui-"+std::to_string(SDL_GetPerformanceCounter()));
            require(fs::create_directory(opts.root),"Temporary directory");
            int visits=0;
            opts.automatic=true;
            std::thread back([&]{
                SDL_Delay(1200);
                SDL_RunOnMainThread([](void*){snapshot("packs.png");},nullptr,false);
                press(648,324);
                SDL_Delay(100);
                SDL_Event escape{};
                escape.type=SDL_EVENT_KEY_DOWN;
                escape.key.key=SDLK_ESCAPE;
                SDL_PushEvent(&escape);
            });
            auto importResult=home([&]{
                if(++visits==1) press(400,24);
                return Status::unavailable(true);
            },true,opts);
            back.join();
            require(importResult==Action::Quit && visits>=1 && !fs::exists(opts.root/"q3a"),"Import back");
            opts.vulkan=true;
            saveSettings(opts);
            Options restored;
            restored.root=opts.root;
            loadSettings(restored);
            require(restored.automatic && restored.vulkan && restored.viaLauncher,"Saved Auto");
            opts.viaLauncher=false;
            saveSettings(opts);
            loadSettings(restored);
            require(!restored.viaLauncher,"Saved launcher gate");
            opts.viaLauncher=true;
            saveSettings(opts);
            auto start=SDL_GetTicks();
            auto next=home([]{return Status{"Update available","Engine",false,true};},true,opts);
            require(next==Action::Update && SDL_GetTicks()-start>=1000,"Auto update delay");
            start=SDL_GetTicks();
            next=home([&]{
                auto elapsed=SDL_GetTicks()-start;
                if(elapsed>1500) press(640,324);
                if(elapsed>4000) press(692,24);
                return Status{"Ready to install","6 components",false,true,"None","0.0.1-alpha-6",20971520,false,true};
            },true,opts);
            require(next==Action::Update && SDL_GetTicks()-start>=1500,"Fresh install waits for Install");
            start=SDL_GetTicks();
            next=home([&]{
                if(SDL_GetTicks()-start>1500) press(692,24);
                return Status{"Up to date","Ready"};
            },true,opts);
            require(next==Action::Quit && SDL_GetTicks()-start>=1500,"Autoupdate does not start the game");
            start=SDL_GetTicks();
            next=home([&]{
                if(SDL_GetTicks()-start>1500) press(692,24);
                return Status::unavailable(true);
            },true,opts);
            require(next==Action::Quit && SDL_GetTicks()-start>=1500,"Offline Autoupdate does not start the game");
            start=SDL_GetTicks();
            next=home([&]{
                if(opts.automatic && SDL_GetTicks()-start>200) press(530,24);
                if(SDL_GetTicks()-start>1500) press(692,24);
                return Status{"Update available","Engine",false,true};
            },true,opts);
            require(next==Action::Quit && !opts.automatic,"Cancel update countdown");
            opts.automatic=true;
            saveSettings(opts);
            auto done=transfer([&](Progress progress){
                progress(318*1048576);
                SDL_Delay(160);
                SDL_RunOnMainThread([](void*){snapshot("transfer.png");},nullptr,true);
                press(530,24);
                SDL_Delay(200);
                press(530,324);
                SDL_Delay(200);
                progress(1);
            },502*1048576,Status{},opts);
            loadSettings(restored);
            require(!done && !restored.automatic && restored.vulkan,"Auto off during transfer");
            writeFile(opts.root/configName,R"({"serial":23,"files":{},"version":"test"})");
            saveSettings(restored);
            require(readConfig(opts.root).at("serial")==23,"Inventory lost on save");
            fs::remove(opts.root/configName);
            auto nowhere=opts.root/"missing-q3";
            fs::create_directory(nowhere);
            std::thread skip([&]{
                SDL_Delay(400);
                for(int i=0;i<8;i++) {
                    press(648,324);
                    SDL_Delay(80);
                }
            });
            auto skipped=importOffer(opts.root,nowhere);
            skip.join();
            SDL_FlushEvent(SDL_EVENT_QUIT);
            require(windowID()==initial,"Window changed after transfer/import");
            require(skipped==ImportResult::Skipped,"Skip Q3A");
            markQ3aSkipped(opts.root);
            require(q3aSkipped(opts.root) && readConfig(opts.root).at("q3aSkip")==true,"Skip remembered");
            fs::remove(opts.root/configName);
            fs::remove(nowhere);
            fs::remove(opts.root);
            return 0;
        }
        if(argc==2 && string(argv[1])=="--find-q3") {
            for(auto& path:steamPaths(true)) std::cout<<path.u8string()<<"\n";
            return 0;
        }
        if(argc==4 && string(argv[1])=="--test-pak0") {
            auto root=fs::canonical(argv[3]);
            auto plan=findPacks(root,fs::canonical(argv[2]));
            require(plan.installed==8 && plan.files==vector<int>{0},"Expected only pak0 missing");
            require(importOffer(root,plan.source,true)==ImportResult::Done,"Automatic import after folder selection");
            require(findPacks(root,plan.source).installed==9,"Verification failed");
            std::cout<<"Verified all nine packs";
            return 0;
        }
        if(argc==4 && string(argv[1])=="--test-packs") {
            auto source=fs::canonical(argv[2]),root=fs::absolute(argv[3]);
            require(fs::create_directory(root),"Expected a new temporary directory");
            auto plan=findPacks(root,source);
            require(plan.files.size()==9 && !fs::exists(root/"q3a"),"Expected nine original packs");
            size_t bytes=0;
            copyPacks(plan,[&](size_t n){bytes+=n;});
            require(bytes==plan.bytes && findPacks(root,source).installed==9,"Import verification");
            require(hasStockPacks(root),"Hide import for complete pack set");
            auto dir=root/"q3a";
            require(std::distance(fs::directory_iterator(dir),fs::directory_iterator{})==9,"Extra files");
            fs::remove(dir/"pak0.pk3");
            auto repair=findPacks(root,source);
            require(repair.installed==8 && repair.invalid==0 && repair.files==vector<int>{0},"Missing pak0");
            copyPacks(repair,{});
            require(hasStockPacks(root),"Restored pak0");
            writeFile(dir/"pak1.pk3","keep");
            require(!hasStockPacks(root),"Show import for truncated archive");
            auto conflict=findPacks(root,source);
            require(conflict.conflicts==1 && conflict.installed==8 && conflict.files.empty(),"Conflict");
            auto alt=root/"other";
            fs::create_directories(alt/"baseq3");
            fs::remove(dir/"pak5.pk3");
            fs::remove(dir/"pak7.pk3");
            auto data=readFile(source/"pak5.pk3");
            writeFile(alt/"baseq3/pak5.pk3",data);
            writeFile(alt/"baseq3/pak00.pk3",data);
            writeFile(alt/"baseq3/pak01.pk3",data);
            writeFile(alt/"baseq3/custom.pk3",data);
            auto bad=readFile(source/"pak7.pk3");
            bad[0]^=1;
            writeFile(alt/"baseq3/pak7.pk3",bad);
            auto partial=findPacks(root,alt);
            require(partial.files==vector<int>{5} && partial.invalid==1,"Reject modified packs");
            writeFile(alt/"baseq3/pak5.pk3","changed");
            bool rejected=false;
            try {copyPacks(partial,{});} catch(const std::exception&){rejected=true;}
            require(rejected && !fs::exists(dir/"pak5.pk3"),"Source changed during copy");
            writeFile(alt/"baseq3/pak5.pk3",data);
            writeFile(dir/"pak5.pk3","existing");
            rejected=false;
            try {copyPacks(partial,{});} catch(const std::exception&){rejected=true;}
            require(rejected && readFile(dir/"pak5.pk3")=="existing" && readFile(dir/"pak1.pk3")=="keep",
                    "Never overwrite");
            require(std::distance(fs::directory_iterator(dir),fs::directory_iterator{})==8,"Stage cleanup");
            std::cout<<"Q3A import passed, "<<bytes<<" bytes\n";
            return 0;
        }
        if(argc==2 && string(argv[1])=="--find") {
            for(auto& path:steamPaths()) std::cout<<path.u8string()<<" client="<<hasClient(path)<<" version="<<clientVersion(path)<<"\n";
            return 0;
        }
        if(argc==3 && string(argv[1])=="--attach") {
            fs::path dir=fs::canonical(argv[2]);
            Options opts;
            opts.desktop=false;
            opts.root=preferredRoot(dir.parent_path(),{dir});
            require(opts.root==dir,"Select Steam client");
            attachLauncher(opts,fs::canonical(argv[0]));
#ifdef _WIN32
            extern void windowsShortcut(const fs::path&,const fs::path&);
            auto desktop=dir/"test-desktop";
            fs::create_directories(desktop);
            auto old=desktop/"QLA.lnk";
            if(!fs::exists(old)) windowsShortcut(dir/("qla"+suffix),desktop);
            auto original=readFile(old);
            windowsShortcut(dir/launcher,desktop);
            windowsShortcut(dir/launcher,desktop);
            require(readFile(old)==original && fs::exists(desktop/"QLA Launcher.lnk") &&
                !fs::exists(desktop/"QLA Launcher (2).lnk"),"Shortcut conflict");
#endif
            require(preferredRoot(dir,{})==dir,"Local discovery");
            return 0;
        }
        require(argc==3,"Expected test feed and temporary installation");
        fs::path feed=argv[1],root=argv[2];
        auto m=verified(readFile(feed/"manifest.json"),readFile(feed/"manifest.json.sig"),readFile(feed/"public.hex"));
        if(!m.at("platforms").at(target).contains("launcher")) {
            Json standalone;
            if(fs::exists(feed/"standalone.json"))
                standalone=verified(readFile(feed/"standalone.json"),readFile(feed/"standalone.sig"),readFile(feed/"public.hex"));
            selectLauncher(m,readFile(fs::canonical(fs::u8path(argv[0]))),standalone);
        }
        auto index=root/configName;
        auto local=fs::exists(index)?Json::parse(readFile(index)):Json::object();
        auto plan=selectFiles(m,root,local);
        if(!hasClient(root)) require(plan.size>0,"Missing client still plans an update");
        if(plan.missing) std::cerr<<"install\n";
        else if(plan.size) std::cerr<<"update\n";
        for(auto& [id,item]:plan.items.items()) std::cout<<id<<"\n";
        if(plan.size || !fs::exists(index) || local.at("serial")!=m.at("serial"))
            install(m,plan,root,fs::canonical(fs::u8path(argv[0])),
                [&](string name,size_t,Progress){return readFile(feed/name);},{},
                {"--renderer","vulkan","+connect","test server"});
        return 0;
    } catch(const std::exception& e){std::cerr<<e.what();return 1;}
}
