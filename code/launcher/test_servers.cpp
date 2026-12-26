#include "servers.h"
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace servers;
using namespace std::chrono_literals;
#define CHECK(test) do { if(!(test)) throw std::logic_error(#test); } while(false)

int main(int argc,char** argv) try {
    CHECK(argc==2);
    CHECK(resolveDirect("127.0.0.1").port==27960);
    CHECK(resolveDirect(" localhost ").ip=="127.0.0.1");
    CHECK(resolveDirect("localhost:27961").port==27961);
    for(auto invalid:{"localhost:0","localhost:65536","localhost:","bad..host","host;quit","https://host"}) {
        try { resolveDirect(invalid); }
        catch(const std::runtime_error&) { continue; }
        CHECK(false);
    }
    for(auto invalid:{"127.0.0.1:0","1.2.3.4:65536","1.2.3.4:123;quit","example.com:123"}) {
        try { parseEndpoint(invalid); }
        catch(const std::runtime_error&) { continue; }
        CHECK(false);
    }
    Endpoint ep{"127.0.0.1",unsigned(std::stoul(argv[1]))};
    for(auto game:{Game::Q3A,Game::QL}) {
        auto list=discover(game,ep,68,1s);
        CHECK(list.size()==2 && list[0].ip=="192.0.2.1" && list[1].port==27961);
    }
    auto q=query(Game::Q3A,ep,false,1s);
    CHECK(q.protocol==68 && q.humans()==2 && q.bots==1 && q.locked==false);
    CHECK(q.canNotify(3) && !q.canNotify(2) && !q.canNotify(9));
    Entry entry;
    CHECK(!entry.watch.subscribe(q,2) && entry.watch.subscribe(q,3));
    entry.watch.slot=true;
    q.occupied=8;
    CHECK(entry.apply({{Game::Q3A,ep},q,{}})==std::vector<Event>{Event::Active});
    CHECK(entry.apply({{Game::Q3A,ep},{},"timeout"}).empty() && entry.last->occupied==8);
    q.occupied=4;
    CHECK(entry.watch.observe(q)==std::vector<Event>{Event::SlotAvailable});
    q.occupied=2;
    CHECK(entry.watch.observe(q).empty() && !entry.watch.armed);
    CHECK(entry.watch.observe(q).empty() && entry.watch.armed);
    q.occupied=4;
    CHECK(entry.watch.observe(q)==std::vector<Event>{Event::Active});
    auto d=query(Game::Q3A,ep,true,1s);
    CHECK(d.name=="^1Arena" && d.players && d.players->size()==2);
    CHECK(d.players->at(0).name=="two words" && d.players->at(0).score==-2);
    CHECK(d.players->at(1).ping==0 && d.protocol==71);
    CHECK(d.humans()==2 && d.bots==0);
    Entry cached;
    d.map="q3dm6";
    cached.apply({{Game::Q3A,ep,true},d,{}});
    auto summary=d;
    summary.players.reset();
    summary.rules.clear();
    cached.apply({{Game::Q3A,ep},summary,{}});
    CHECK(cached.cachedRoster && cached.last->players && cached.last->rules.count("Players_Red"));
    summary.map="q3dm7";
    cached.apply({{Game::Q3A,ep},summary,{}});
    CHECK(!cached.cachedRoster && !cached.last->players);
    CHECK(connectArguments(d).back()=="127.0.0.1:"+std::to_string(ep.port));
    CHECK(quakeList("steam://connect/1.2.3.4:27960\" steam://connect/1.2.3.4:27960\" steam://connect/999.0.0.1:123\"").size()==1);
    auto s=query(Game::QL,ep,true,1s);
    CHECK(s.name=="Arena" && s.map=="campgrounds" && s.gamePort==27960);
    CHECK(s.humans()==1 && s.players && s.players->size()==1);
    CHECK(!s.players->at(0).ping && s.players->at(0).score==-5);
    CHECK(s.mode=="4" && s.protocol==91 && s.warnings.empty());
    s=query(Game::QL,ep,true,1s);
    CHECK(!s.players && !s.gamePort && s.warnings.size()==2 && s.name=="Arena");
    Filter f;
    f.ignoreBots=true;
    f.hideEmpty=true;
    s.bots.reset();
    CHECK(!f.count(s) && f.accepts(s) && !s.canNotify(2));
    s.bots=s.occupied;
    CHECK(!f.accepts(s));
    f.hideEmpty=false;
    f.hideBotsOnly=true;
    CHECK(!f.accepts(s));
    f.hideBotsOnly=false;
    s.capacity=s.occupied;
    f.hideFull=true;
    CHECK(!f.accepts(s));
    for(auto game:{Game::Q3A,Game::QL,Game::Q3A}) {
        try { query(game,ep,false,200ms); }
        catch(const std::runtime_error&) { continue; }
        CHECK(false);
    }
    Browser browser(2);
    auto wait=[&] {
        for(int i=0;i<300;++i) {
            auto updates=browser.drain();
            if(!updates.empty()) {
                CHECK(updates.size()==1);
                return updates.front();
            }
            std::this_thread::sleep_for(5ms);
        }
        throw std::logic_error("No refresh result");
    };
    browser.refresh({{Game::QL,ep},{Game::Q3A,ep}},500ms);
    CHECK(wait().target.game==Game::Q3A);
    browser.refresh({{Game::Q3A,ep},{Game::Q3A,ep,true}},500ms);
    auto update=wait();
    CHECK(update.snapshot && update.snapshot->players && update.target.details);
    std::this_thread::sleep_for(550ms);
    CHECK(browser.drain().empty());
    browser.refresh({{Game::Q3A,ep}},500ms,1s);
    CHECK(wait().snapshot);
    CHECK(wait().snapshot);
    browser.refresh({{Game::Q3A,ep}},200ms,{},true);
    CHECK(wait().snapshot);
    browser.refresh({},500ms);
    auto fallback=query(Game::Q3A,ep,true,150ms);
    CHECK(fallback.name=="FREE" && fallback.players && fallback.players->size()==1);
    CHECK(fallback.gamePort==ep.port && fallback.ping && !fallback.protocol);
    std::cout<<"Network tests passed\n";
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
