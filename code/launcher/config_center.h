#pragma once
#include "launcher.h"

namespace configs {
enum Group { Graphics=1, Hud=2, Crosshair=4, Models=8, Sound=16, Mouse=32, Binds=64 };
constexpr int defaults=Graphics|Hud|Crosshair|Models;
struct Profile {
    string id,name,description,cfg,fov;
    int available=0;
    vector<string> imageHashes;
};
struct Scene {string id,map,title;};
struct Catalog {
    vector<Scene> scenes;
    vector<Profile> profiles;
    int cover=0;
};
using Fetch=std::function<string(const string&,size_t)>;
Catalog catalog(const fs::path& root={},bool online=false,Fetch fetch={});
string preview(const fs::path&,const string& id,const string& scene,const string& digest,Fetch fetch={});
int groups(const Options&,const string&);
string filter(const string&,int,int* available=nullptr,string* fov=nullptr);
void install(const fs::path&,const Profile&);
bool installed(const fs::path&,const Profile&);
vector<string> arguments(const Options&,vector<string>);
vector<string> backups(const fs::path&);
string backup(const fs::path&,bool manual);
void restore(const fs::path&,const string&);
}
