#include "servers.h"
#include "server_model.h"
#include <thread>
#include <iostream>
using namespace servers;
using namespace std::chrono_literals;

int main(int argc,char** argv) try {
    if(argc==2 && std::string(argv[1])=="browser"){
        ServerModel model;
        model.prefs.game=Game::QL;
        model.prefs.refreshSeconds=0;
        model.refresh();
        auto start=std::chrono::steady_clock::now();
        model.discoverPublic([](Game g){
            auto list=directory(g);
            if(list.targets.size()>8) list.targets.resize(8);
            return list;
        });
        while(std::chrono::steady_clock::now()-start<20s){
            model.poll();
            for(auto& item:model.entries){
                auto& s=item.second.last;
                if(s && model.prefs.matches(*s) && !model.prefs.ignored(*s)){
                    std::cout<<"Visible QL row: "<<item.first<<" after "
                        <<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count()<<" ms\n";
                    return 0;
                }
            }
            std::this_thread::sleep_for(25ms);
        }
        for(auto& warning:model.warnings) std::cerr<<warning<<"\n";
        return 1;
    }
    if(argc==3 && std::string(argv[1])=="auto") {
        auto s=identify(parseEndpoint(argv[2]),1500ms);
        std::cout<<(s.game==Game::QL?"QL ":"Q3A ")<<*s.protocol<<" "<<connectArguments(s).back()<<"\n";
        return 0;
    }
    if(argc<2 || argc>3 || (std::string(argv[1])!="q3a" && std::string(argv[1])!="ql"))
        throw std::runtime_error("Usage: server-check q3a|ql [IPv4:port] or auto IPv4:port");
    auto game=std::string(argv[1])=="ql"?Game::QL:Game::Q3A;
    if(argc==2) {
        auto list=directory(game);
        if(game==Game::QL && !list.targets.empty())
            std::cerr<<"QL source: "<<(list.fromQuakeHub?"https://quakehub.net":"Steam")<<"\n";
        for(auto& warning:list.warnings) std::cerr<<warning<<"\n";
        std::cout<<list.targets.size()<<" distinct public endpoints\n";
        return list.targets.empty()?1:0;
    }
    auto ep=parseEndpoint(argv[2]);
    for(bool details:{false,true}) {
        auto s=query(game,ep,details,2500ms);
        std::cout<<(details?"details":"summary")<<" protocol="<<s.protocol.value_or(-1)
            <<" port="<<s.gamePort.value_or(0)<<" ping="<<s.ping.value_or(-1)
            <<" occupied="<<s.occupied.value_or(-1)<<" capacity="<<s.capacity.value_or(-1)
            <<" bots="<<s.bots.value_or(-1)<<" players="<<(s.players?int(s.players->size()):-1)
            <<" rules="<<s.rules.size()<<'\n';
        for(auto& warning:s.warnings) std::cerr<<warning<<"\n";
        if(details) {
            if(!s.warnings.empty()) return 1;
            std::cout<<"Launch address: "<<connectArguments(s).back()<<'\n';
        }
    }
    return 0;
} catch(const std::exception& e){ std::cerr<<e.what()<<'\n'; return 1; }
