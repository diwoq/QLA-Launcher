#pragma once
#include "launcher.h"
#include <map>

struct Feature {
    const char* id;
    int page;
    bool (*available)(const Options&)=nullptr;
};

namespace features {
inline constexpr Feature launchMode{"launchMode",4};
inline constexpr Feature restoreOnExit{"restoreOnExit",4,[](const Options& opts){
    return opts.launchMode==LaunchMode::Minimize;
}};
inline constexpr Feature all[]={launchMode,restoreOnExit};

inline std::set<string> current(){
    std::set<string> ids;
    for(auto& feature:all) ids.insert(feature.id);
    return ids;
}
}

// Keep row markers stable until the user leaves the page.
class FeatureHints {
    Options& opts;
    std::set<string> viewedHere;
    std::map<string,uint64_t> since;
public:
    explicit FeatureHints(Options& options):opts(options){}
    void leavePage(){ viewedHere.clear(); since.clear(); }
    void interrupt(){ since.clear(); }
    bool marked(const Feature& feature) const {
        return !opts.seenFeatures.count(feature.id) || viewedHere.count(feature.id);
    }
    bool hasNew(int page) const {
        for(auto& feature:features::all)
            if(feature.page==page && !opts.seenFeatures.count(feature.id) &&
               (!feature.available || feature.available(opts))) return true;
        return false;
    }
    bool acknowledge(const Feature& feature){
        if(!opts.seenFeatures.insert(feature.id).second) return false;
        viewedHere.insert(feature.id);
        since.erase(feature.id);
        return true;
    }
    bool observe(const Feature& feature,bool visible,uint64_t now){
        if(!visible){ since.erase(feature.id); return false; }
        if(opts.seenFeatures.count(feature.id)) return false;
        auto start=since.emplace(feature.id,now).first->second;
        return now-start>=2000 && acknowledge(feature);
    }
};
