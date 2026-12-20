#define QLA_TEST
#define SDL_MAIN_HANDLED
#include "main.cpp"
#include <iostream>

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
                press(196,152);
                SDL_Delay(75);
                press(263,152);
                SDL_Delay(75);
                press(475,152);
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
                require(width==660 && height==190,"Fixed size across screens");
                auto id=count==1?SDL_GetWindowID(windows[0]):0;
                SDL_free(windows);
                require(id!=0,"Expected one visible launcher window");
                return id;
            };
            auto initial=windowID();
            press(475,152);
            require(!confirmUpgrade(opts.root/launcher,"",QLA_LAUNCHER_BUILD),"Cancel launcher update");
            press(580,152);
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
            int frames=0;
            if(auto fixture=std::getenv("QLA_TEST_PACK_ROOT")) {
                opts.root=fs::u8path(fixture);
                require(hasStockPacks(opts.root),"Expected complete pack fixture");
            }
            Json game,feed;
            game["platforms"][target]["launcher"]="legacy";
            require(selectLauncher(game,"current",nullptr).empty(),"Bridge fallback");
            require(matches("current",game["platforms"][target]["launcher"]),"Prevent launcher rollback");
            feed={{"serial",launcherSerial+1},{"version","1.0.1"},{"product","QLA-Launcher"}};
            feed["platforms"][target]["launcher"]={{"asset","new.exe"}};
            require(selectLauncher(game,"current",feed)==launcherBase+"download/v1.0.1/","Independent update");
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
                    press(475,152);
                }
                return Status{"Update available",updateSummary(parts),false,true,"0.0.1-alpha-5","0.0.1-alpha-6",20971520};
            },true,opts);
            require(update==Action::Update,"Update button");
            int errorFrames=0;
            auto retry=home([&]{
                require(windowID()==initial,"Reopened window on update error");
                if(++errorFrames==3) {snapshot("error.png");press(475,152);}
                return Status{"Update failed","Download failed. Check your connection and try again.",true};
            },true,opts);
            require(retry==Action::Retry,"Inline error retry");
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
                click.button.x=632;
                click.button.y=22;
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
                press(580,152);
                SDL_Delay(100);
                SDL_Event escape{};
                escape.type=SDL_EVENT_KEY_DOWN;
                escape.key.key=SDLK_ESCAPE;
                SDL_PushEvent(&escape);
            });
            auto importResult=home([&]{
                if(++visits==1) press(465,29);
                return Status::unavailable(true);
            },true,opts);
            back.join();
            require(importResult==Action::Quit && visits>=1 && !fs::exists(opts.root/"q3a"),"Import back");
            opts.vulkan=true;
            saveSettings(opts);
            Options restored;
            restored.root=opts.root;
            loadSettings(restored);
            require(restored.automatic && restored.vulkan,"Saved Auto");
            auto start=SDL_GetTicks();
            auto next=home([]{return Status{"Update available","Engine",false,true};},true,opts);
            require(next==Action::Update && SDL_GetTicks()-start>=1000,"Auto update delay");
            start=SDL_GetTicks();
            next=home([&]{
                auto elapsed=SDL_GetTicks()-start;
                if(elapsed>1500) press(580,152);
                if(elapsed>4000) press(632,22);
                return Status{"Ready to install","6 components",false,true,"None","0.0.1-alpha-6",20971520,false,true};
            },true,opts);
            require(next==Action::Update && SDL_GetTicks()-start>=1500,"Fresh install waits for Install");
            start=SDL_GetTicks();
            next=home([]{return Status{"Up to date","Ready"};},true,opts);
            require(next==Action::Play && SDL_GetTicks()-start>=1000,"Auto play delay");
            start=SDL_GetTicks();
            next=home([&]{
                if(SDL_GetTicks()-start>2500) press(632,22);
                return Status::unavailable(true);
            },true,opts);
            require(next==Action::Play && SDL_GetTicks()-start>=1000,"Offline auto play");
            start=SDL_GetTicks();
            next=home([&]{
                if(opts.automatic && SDL_GetTicks()-start>200) press(272,29);
                if(SDL_GetTicks()-start>1200) press(632,22);
                return Status::unavailable(true);
            },true,opts);
            require(next==Action::Quit && !opts.automatic,"Cancel offline countdown");
            opts.automatic=true;
            saveSettings(opts);
            auto done=transfer([&](Progress progress){
                progress(318*1048576);
                SDL_Delay(160);
                SDL_RunOnMainThread([](void*){snapshot("transfer.png");},nullptr,true);
                press(272,29);
                SDL_Delay(200);
                press(475,152);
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
                    press(580,152);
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
        auto index=root/configName;
        auto local=fs::exists(index)?Json::parse(readFile(index)):Json::object();
        auto plan=selectFiles(m,root,local);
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
