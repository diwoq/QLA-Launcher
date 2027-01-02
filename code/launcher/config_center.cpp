#include "config_center.h"
#include <json.hpp>
#include <chrono>
#include <cctype>
#include <ctime>
#include <sstream>
#include <string_view>

string configAsset(const string&,size_t);

namespace configs {
namespace {
#include "config_assets.h"
// Revision 1 omitted settings that were at engine defaults during capture.
// Recognize only the unmodified Classic download, including Windows line endings.
string profileData(const string& id,const fs::path& path){
    auto data=readFile(path,65536);
    if(id!="classic") return data;
    auto normalized=data;
    normalized.erase(std::remove(normalized.begin(),normalized.end(),'\r'),normalized.end());
    while(!normalized.empty() && normalized.back()=='\n') normalized.pop_back();
    const auto legacy=
        "541a30443bda9ed501fdb20a6c098615701da914017555fa8a419161ac3871dc";
    if(sha(normalized)==legacy) return string(bundled.at(id+"/player.cfg"));
    return data;
}
using Json=nlohmann::json;
bool idOK(const string& s){
    return !s.empty() && s.size()<=32 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")==string::npos;
}
bool backupID(const string& id){
    if((id.size()!=25 || id.substr(20)!="-auto") && (id.size()!=27 || id.substr(20)!="-manual")) return false;
    for(size_t i=0;i<20;++i){
        if(i==8 || i==15){if(id[i]!='-') return false;}
        else if(id[i]<'0' || id[i]>'9') return false;
    }
    return true;
}
fs::path folder(const fs::path& root,const string& name,bool create=true){
    auto path=root/name;
    require(!linked(path),"Unexpected profile directory link");
    if(create) fs::create_directory(path);
    return path;
}
fs::path center(const fs::path& root,bool create=true){return folder(root,"config-center",create);}
void replace(const fs::path& path,const string& data){
    auto tmp=path;
    tmp+=".tmp-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    require(!linked(path) && !linked(tmp) && !fs::exists(tmp),"Invalid profile path");
    try {writeFile(tmp,data);fs::rename(tmp,path);}
    catch(...){std::error_code ec;fs::remove(tmp,ec);throw;}
}
// Use only the three HUD resources from the local Steam Workshop installation.
// The Workshop setup script also changes bindings and must never be executed.
void prepareTrix(const fs::path& root,const fs::path& dst,string& overlay){
    const string hud="ui/lmiol/trix2_unbars.cfg";
    auto pos=overlay.find(hud);
    if(pos==string::npos) return;
    auto src=root.parent_path().parent_path()/"workshop/content/282440/543326437/baseq3/ui/lmiol";
    const char* files[]={"trix2_unbars.cfg","trix2.menu","scorebox.menu"};
    for(auto name:files){
        if(!safeClient(src/name)){
            overlay.replace(pos,hud.size(),"ui/hud3.txt");
            return;
        }
    }
    auto target=folder(folder(dst,"ui"),"lmiol");
    for(auto name:files) replace(target/name,readFile(src/name,metadataLimit));
}
const char* personal[]={"qlaconfig.cfg","qlarepconfig.cfg","autoexec.cfg"};
using Files=std::map<string,string>;
Files readPersonal(const fs::path& dir){
    Files files;
    for(auto name:personal){
        auto file=dir/name;
        require(!linked(file),"Unexpected configuration link");
        if(fs::exists(file)) files[name]=readFile(file,metadataLimit);
    }
    return files;
}
}

int groups(const Options& o,const string& id){
    auto it=o.profileGroups.find(id);
    return it==o.profileGroups.end()?defaults:it->second;
}

// Reconstruct only supported settings. Never exec a downloaded file.
string filter(const string& cfg,int mask,int* available,string* fov){
    static const std::map<string,int> keys={
        {"cg_fov",Graphics},{"r_picmip",Graphics},{"cg_drawGun",Graphics},{"r_gamma",Graphics},
        {"cg_fovAspect",Graphics},{"r_mapGreyScale",Graphics},{"r_greyscale",Graphics},{"r_nomip",Graphics},
        {"r_simpleMipMaps",Graphics},{"r_textureSharpness",Graphics},{"r_texturebits",Graphics},
        {"r_detailtextures",Graphics},{"r_mapOverBrightBits",Graphics},{"r_mapOverBrightCap",Graphics},
        {"r_overBrightBits",Graphics},{"r_intensity",Graphics},{"r_ignorehwgamma",Graphics},
        {"r_vertexLight",Graphics},{"r_fullbright",Graphics},{"r_lightmap",Graphics},{"r_fastSky",Graphics},
        {"r_enableBloom",Graphics},{"r_dynamicLight",Graphics},{"cg_drawBrightItems",Graphics},
        {"cg_drawBrightWeapons",Graphics},{"cg_drawBrightGrenades",Graphics},{"cg_simpleItems",Graphics},
        {"cg_lightningStyle",Graphics},{"cg_lightningOpacity",Graphics},{"cg_lightningImpact",Graphics},
        {"cg_railStyle",Graphics},{"cg_plasmaStyle",Graphics},
        {"cg_crosshairStyle",Crosshair},{"cg_crosshairUseRGB",Crosshair},{"cg_crosshairAutoScale",Crosshair},
        {"cg_crosshairBrightness",Crosshair},{"cg_crosshairX",Crosshair},{"cg_crosshairY",Crosshair},
        {"cg_crosshairPulse",Crosshair},{"cg_crosshairHitColor",Crosshair},{"cg_crosshairHitTime",Crosshair},
        {"cg_crosshairReload",Crosshair},
        {"cg_drawFPS",Hud},{"cg_drawTimer",Hud},{"cg_drawAmmoWarning",Hud},{"cg_drawStatus",Hud},
        {"cg_drawCrosshair",Crosshair},{"cg_crosshairSize",Crosshair},{"cg_crosshairColor",Crosshair},
        {"cg_crosshairHealth",Crosshair},{"cg_crosshairHitStyle",Crosshair},
        {"cg_forceEnemyModel",Models},{"cg_forceTeamModel",Models},{"cg_enemyFrozenColor",Models},
        {"cg_teamFrozenColor",Models},{"cg_teammatePOIs",Models},{"cg_teammatePOIsMaxWidth",Models},
        {"s_volume",Sound},{"s_musicvolume",Sound},{"s_ambient",Sound},
        {"sensitivity",Mouse},{"m_pitch",Mouse},{"m_yaw",Mouse},{"cl_mouseAccel",Mouse},
        {"r_ambientScale",Graphics},{"r_neatsky",Graphics},{"r_bloom",Graphics},{"r_dlightMode",Graphics},
        {"r_dlightIntensity",Graphics},{"r_dlightSaturation",Graphics},{"r_contrast",Graphics},
        {"r_enablePostProcess",Graphics},{"r_enableColorCorrect",Graphics},{"r_lodbias",Graphics},
        {"r_subdivisions",Graphics},{"r_railWidth",Graphics},{"r_railCoreWidth",Graphics},
        {"r_railSegmentLength",Graphics},{"cg_gunX",Graphics},{"cg_gunY",Graphics},{"cg_gunZ",Graphics},
        {"cg_gunSkin",Graphics},{"cg_railTrailTime",Graphics},{"cg_railCenter",Graphics},
        {"cg_railImpactScale",Graphics},{"cg_rocketStyle",Graphics},{"cg_muzzleFlash",Graphics},
        {"cg_lightningColor",Graphics},{"cg_trueLightning",Graphics},{"cg_impactSparks",Graphics},
        {"cg_marks",Graphics},{"cg_bob",Graphics},{"cg_kickScale",Graphics},{"cg_fallKick",Graphics},
        {"cg_screenDamage",Graphics},{"cg_vignette",Graphics},{"cg_shadows",Graphics},
        {"cg_simpleItemsBrightness",Graphics},{"cg_itemFx",Graphics},{"cg_brightItemsConfig",Graphics},
        {"cg_brightItemsOutline",Graphics},{"cg_brightItemsOutlineColor",Graphics},
        {"cg_brightItemsOutlineEdge",Graphics},{"cg_brightWeaponsOutline",Graphics},
        {"cg_brightWeaponsOutlineEdge",Graphics},{"cg_brightWeaponsOutlineColor",Graphics},
        {"cg_brightWeaponsShader",Graphics},{"cg_brightWeaponsBrightness",Graphics},
        {"cg_forceEnemySkin",Models},{"cg_forceTeamSkin",Models},{"cg_forceEnemyWeaponColor",Models},
        {"cg_forceTeamWeaponColor",Models},{"cg_teammatePOIsMinWidth",Models},{"cg_teammateNames",Models},
        {"cg_poiMaxSize",Models},{"cg_poiMinWidth",Models},{"cg_poiMaxWidth",Models},
        {"cg_deadBodyColor",Models},{"cg_deadBodyDarken",Models},{"cg_deadBodyInvisible",Models},
        {"cg_deadBodyFilter",Models},{"cg_enemyUpperColor",Models},{"cg_enemyLowerColor",Models},
        {"cg_enemyHeadColor",Models},{"cg_enemyOutline",Models},{"cg_enemyOutlineEdge",Models},
        {"cg_enemyOutlineColor",Models},{"cg_teamUpperColor",Models},{"cg_teamLowerColor",Models},
        {"cg_teamHeadColor",Models},{"cg_teamOutline",Models},{"cg_teamOutlineEdge",Models},
        {"cg_teamOutlineColor",Models},
        {"cg_hudFiles",Hud},{"cg_draw2D",Hud},{"cg_draw3dIcons",Hud},{"cg_drawIcons",Hud},
        {"cg_drawAttacker",Hud},{"cg_drawRewards",Hud},{"cg_drawFragMessages",Hud},
        {"cg_drawItemPickups",Hud},{"cg_drawTeamOverlay",Hud},{"cg_drawTeamOverlayX",Hud},
        {"cg_drawTeamOverlayY",Hud},{"cg_drawTeamOverlayOpacity",Hud},{"cg_drawTeamOverlaySize",Hud},
        {"cg_drawCrosshairTeamHealth",Hud},{"cg_drawCrosshairTeamHealthSize",Hud},{"cg_drawScoreGap",Hud},
        {"cg_drawHudMarkers",Hud},{"cg_drawFullWeaponBar",Hud},{"cg_weaponBar",Hud},
        {"cg_healthColorLevels",Hud},{"cg_healthLow",Hud},{"cg_healthMid",Hud},{"cg_lagometer",Hud},
        {"cg_speedometer",Hud},{"cg_freezeTotals",Hud},{"cg_itemTimers",Hud},{"cg_drawCenterMessages",Hud},
        {"cg_damagePlumStack",Hud},{"cg_damagePlumScale",Hud},{"cg_damagePlumMotion",Hud},
        {"cg_damagePlumColorStyle",Hud},{"cg_damagePlumOutline",Hud},{"cg_damagePlumOutlineColor",Hud},
        {"cg_damagePlumColor",Hud},{"cg_damagePlumPosition",Hud},{"cg_damagePlumPop",Hud},
        {"cg_damagePlumStackTime",Hud},{"cg_damagePlumRed",Hud},{"cg_damagePlumOrange",Hud},
        {"cg_damagePlumYellow",Hud},{"cg_enemyCrosshairNames",Hud},{"cg_teammateCrosshairNames",Hud},
        {"cg_obituaryHighlight",Hud},{"cg_obituaryDirectHit",Hud},{"cg_levelTimerDirection",Hud},
        {"m_filter",Mouse},{"cg_zoomSensitivity",Mouse},
        {"cg_hitBeep",Sound},{"cg_killBeep",Sound},{"cg_damageSound",Sound},{"cg_chatbeep",Sound},
        {"cg_teamChatBeep",Sound},{"cg_stackHitSounds",Sound},{"cg_ownWeaponSounds",Sound},
        {"cg_crosshairDot",Crosshair},{"cg_crosshairDotAlpha",Crosshair},{"cg_crosshairDotSize",Crosshair},
        {"cg_crosshairDynamic",Crosshair},{"cg_crosshairDynamicSize",Crosshair},
        {"cg_crosshairGap",Crosshair},{"cg_crosshairInner",Crosshair},{"cg_crosshairInnerAlpha",Crosshair},
        {"cg_crosshairLength",Crosshair},{"cg_crosshairOuter",Crosshair},
        {"cg_crosshairOuterAlpha",Crosshair},{"cg_crosshairOuterGap",Crosshair},
        {"cg_crosshairOuterLength",Crosshair},{"cg_crosshairOuterThickness",Crosshair},
        {"cg_crosshairOuterVertical",Crosshair},{"cg_crosshairOuterVerticalLength",Crosshair},
        {"cg_crosshairOutline",Crosshair},{"cg_crosshairOutlineAlpha",Crosshair},
        {"cg_crosshairOutlineRGB",Crosshair},{"cg_crosshairOutlineThickness",Crosshair},
        {"cg_crosshairRGB",Crosshair},{"cg_crosshairReloadColor",Crosshair},{"cg_crosshairScale",Crosshair},
        {"cg_crosshairShape",Crosshair},{"cg_crosshairSides",Crosshair},{"cg_crosshairThickness",Crosshair},
        {"cg_crosshairVertical",Crosshair},{"cg_crosshairVerticalLength",Crosshair},
    };
    static const std::set<string> actions={"+forward","+back","+moveleft","+moveright","+moveup",
        "+movedown","+attack","+zoom","+speed","+button2","+scores","weapnext","weapprev",
        "weapon 1","weapon 2","weapon 3","weapon 4","weapon 5","weapon 6","weapon 7",
        "weapon 8","weapon 9","weapon 10","weapon 11","weapon 12","weapon 13","weapon 14"};
    std::istringstream input(cfg);
    string line,out;
    int found=0;
    while(std::getline(input,line)){
        std::istringstream row(line);
        string cmd,key,value,extra;
        if(!(row>>cmd) || cmd.rfind("//",0)==0) continue;
        require(bool(row>>key>>value),"Invalid profile line");
        if(cmd=="bind" && value=="\"weapon" && row>>extra) value+=" "+extra;
        require(!(row>>extra),"Invalid profile line");
        if(value.size()>=2 && value.front()=='"' && value.back()=='"') value=value.substr(1,value.size()-2);
        int group;
        if(cmd=="bind"){
            require(!key.empty() && key.size()<=16 && key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")==string::npos
                && actions.count(value),"Unsupported profile binding");
            group=Binds;
        }else{
            auto it=keys.find(key);
            require((cmd=="set" || cmd=="seta") && it!=keys.end(),"Unsupported profile setting");
            group=it->second;
            bool model=key=="cg_forceEnemyModel" || key=="cg_forceTeamModel";
            auto chars=model?"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/":"0123456789.-xABCDEFabcdef";
            if(key=="cg_hudFiles") require(value=="ui/hud3.txt" || value=="ui/lmiol/trix2_unbars.cfg","Unsupported HUD");
            else if(key=="cg_brightItemsConfig") require(value=="diwoc" || value=="default","Unsupported palette");
            else if(key=="cg_forceTeamSkin" || key=="cg_forceEnemySkin") require(value=="bright","Unsupported skin");
            else require(!value.empty() && value.size()<=48 && value.find_first_not_of(chars)==string::npos,"Invalid profile value");
            if(fov && key=="cg_fov") *fov=value;
        }
        found|=group;
        if(mask&group) out+=cmd+" "+key+" \""+value+"\"\n";
    }
    require(found!=0,"Empty profile");
    if(available) *available=found;
    return out;
}

static bool digestOK(const string& s){
    return s.size()==64 && s.find_first_not_of("0123456789abcdef")==string::npos;
}

static fs::path cache(const fs::path& root,bool create){
    return folder(center(root,create),"cache",create);
}

// Never hold this lock during HTTP requests. A preview from the previous
// catalog may finish after a refresh has removed or replaced its entry.
static std::mutex cacheWrites;

static bool currentPreview(const fs::path& dir,const string& id,const string& scene,const string& digest){
    auto file=dir/"catalog.json";
    if(!safeClient(file)) return true;
    try{
        auto saved=Json::parse(readFile(file,6*metadataLimit));
        for(auto& row:saved.at("profiles"))
            if(row.at("id")==id) return row.at("images").value(scene,"")==digest;
        return false;
    }catch(const std::exception&){return true;} // Startup can fall back to bundled settings.
}

static void prunePreviews(const fs::path& dir,const Catalog& catalog){
    std::set<string> active;
    for(auto& p:catalog.profiles) active.insert(p.id);
    for(auto& entry:fs::directory_iterator(dir)){
        auto path=entry.path();
        auto id=path.filename().u8string();
        if(!idOK(id) || active.count(id) || linked(path) || !entry.is_directory()) continue;
        std::error_code ec;
        for(auto& file:fs::directory_iterator(path)){
            auto image=file.path();
            if(image.extension()==".jpg" && idOK(image.stem().u8string()) && safeClient(image))
                fs::remove(image,ec);
        }
        fs::remove(path,ec); // Only succeeds for an empty directory.
    }
}

string preview(const fs::path& root,const string& id,const string& scene,const string& digest,Fetch fetch){
    require(idOK(id) && idOK(scene) && digestOK(digest),"Invalid preview");
    constexpr size_t limit=2*metadataLimit;
    auto file=scene+".jpg";
    try{
        auto path=folder(cache(root,false),id,false)/file;
        if(safeClient(path)){
            auto data=readFile(path,limit);
            if(sha(data)==digest) return data;
        }
    }catch(const std::exception&){}
    if(!fetch) fetch=configAsset;
    auto bytes=fetch(id+"/"+file,limit);
    require(!bytes.empty() && bytes.size()<=limit && sha(bytes)==digest,"Preview checksum mismatch");
    try{
        std::lock_guard<std::mutex> guard(cacheWrites);
        auto dir=cache(root,true);
        if(currentPreview(dir,id,scene,digest)) replace(folder(dir,id)/file,bytes);
    }
    catch(const std::exception&){} // Read-only installs can still display fetched images.
    return bytes;
}

static Catalog parseCatalog(Json& index,const Fetch& fetch,const Json& offline){
    Catalog result;
    require(index.at("scenes").is_array() && index.at("profiles").is_array(),"Invalid catalog");
    std::set<string> ids;
    for(auto& row:index.at("scenes")){
        Scene scene{row.at(0),row.at(1),row.at(2)};
        require(idOK(scene.id) && ids.insert(scene.id).second && result.scenes.size()<5,"Invalid scene");
        if(scene.id==index.at("cover")) result.cover=int(result.scenes.size());
        result.scenes.push_back(scene);
    }
    require(!result.scenes.empty() && ids.count(index.at("cover").get<string>()),"Missing cover");
    ids.clear();
    for(auto& row:index.at("profiles")){
        Profile p;
        p.id=row.at("id");p.name=row.at("name");p.description=row.at("description");
        require(idOK(p.id) && ids.insert(p.id).second && p.name.size()<=24 && p.description.size()<=200
            && result.profiles.size()<32,"Invalid profile");
        for(auto& scene:result.scenes){
            string digest=row.at("images").at(scene.id);
            require(digestOK(digest),"Invalid image digest");
            p.imageHashes.push_back(digest);
        }
        auto path=p.id+"/player.cfg";
        for(auto& local:offline.at("profiles")){
            if(local.at("id")==p.id && local.at("revision")==row.at("revision"))
                p.cfg=string(bundled.at(path));
        }
        if(p.cfg.empty()) p.cfg=fetch?fetch(path,65536):row.at("cachedCfg").get<string>();
        require(p.cfg.size()<=65536,"Profile too large");
        filter(p.cfg,0,&p.available,&p.fov);
        if(fetch) row["cachedCfg"]=p.cfg;
        result.profiles.push_back(std::move(p));
    }
    require(!result.profiles.empty(),"Empty catalog");
    return result;
}

Catalog catalog(const fs::path& root,bool online,Fetch fetch){
    auto offline=Json::parse(string(bundled.at("index.json")));
    if(!online){
        if(!root.empty()) try{
            auto file=cache(root,false)/"catalog.json";
            if(safeClient(file)){
                auto saved=Json::parse(readFile(file,6*metadataLimit));
                return parseCatalog(saved,{},offline);
            }
        }catch(const std::exception&){} // Incomplete cache: fall back to starter settings.
        return parseCatalog(offline,{},offline);
    }
    if(!fetch) fetch=configAsset;
    auto index=Json::parse(fetch("index.json",metadataLimit));
    auto result=parseCatalog(index,fetch,offline);
    // Keep only a fully validated snapshot, so offline startup never needs GitHub.
    if(!root.empty()) try{
        std::lock_guard<std::mutex> guard(cacheWrites);
        auto dir=cache(root,true);
        replace(dir/"catalog.json",index.dump());
        prunePreviews(dir,result);
    }
    catch(const std::exception&){}
    return result;
}

void install(const fs::path& root,const Profile& p){
    require(idOK(p.id),"Invalid profile");
    filter(p.cfg,0);
    replace(folder(center(root),"downloads")/(p.id+".cfg"),p.cfg);
}
bool installed(const fs::path& root,const Profile& p){
    try{
        auto path=folder(center(root,false),"downloads",false)/(p.id+".cfg");
        return safeClient(path) && profileData(p.id,path)==p.cfg;
    }catch(...){return false;}
}

vector<string> backups(const fs::path& root){
    vector<string> ids;
    auto dir=folder(center(root,false),"backups",false);
    if(fs::exists(dir)) for(auto& entry:fs::directory_iterator(dir)){
        auto id=entry.path().filename().u8string();
        if(backupID(id) && !linked(entry.path()) && safeClient(entry.path()/"complete") &&
            readFile(entry.path()/"complete",16)=="QLA\n") ids.push_back(id);
    }
    std::sort(ids.rbegin(),ids.rend());
    return ids;
}

string backup(const fs::path& root,bool manual){
    auto files=readPersonal(folder(root,"baseqz",false));
    if(files.empty()){
        require(!manual,"No personal config yet");
        return {};
    }
    using namespace std::chrono;
    auto now=system_clock::now();
    auto t=system_clock::to_time_t(now);
    char stamp[24];
    std::strftime(stamp,sizeof stamp,"%Y%m%d-%H%M%S",std::localtime(&t));
    auto id=stamp+"-"s+std::to_string(1000+duration_cast<milliseconds>(now.time_since_epoch()).count()%1000)
        +(manual?"-manual":"-auto");
    auto base=folder(center(root),"backups");
    auto dst=base/id;
    require(!linked(dst) && fs::create_directory(dst),"Cannot create backup");
    for(auto& file:files) writeFile(dst/file.first,file.second);
    writeFile(dst/"complete","QLA\n");
    int count=0;
    for(auto& old:backups(root)){
        if(old.size()!=25 || old.substr(20)!="-auto" || ++count<=10) continue;
        for(auto name:personal) fs::remove(base/old/name);
        fs::remove(base/old/"complete");
        fs::remove(base/old);
    }
    return id;
}

void restore(const fs::path& root,const string& id){
    require(backupID(id),"Invalid backup");
    auto dir=folder(folder(center(root),"backups"),id,false);
    require(safeClient(dir/"complete"),"Incomplete backup");
    auto files=readPersonal(dir);
    require(!files.empty(),"Empty backup");
    auto dst=folder(root,"baseqz");
    auto before=readPersonal(dst);
    if(!before.empty()) backup(root,true);
    try{for(auto& file:files) replace(dst/file.first,file.second);}
    catch(...){
        for(auto& file:files){
            if(before.count(file.first)) replace(dst/file.first,before.at(file.first));
            else fs::remove(dst/file.first);
        }
        throw;
    }
}

vector<string> arguments(const Options& opts,vector<string> args){
    if(opts.profile.empty()) return args;
    for(auto& arg:args){
        string key=arg;
        std::transform(key.begin(),key.end(),key.begin(),[](unsigned char c){return char(std::tolower(c));});
        if(key=="fs_homepath" || key=="+configpreview") return args;
    }
    require(idOK(opts.profile),"Invalid profile");
    auto base=center(opts.root);
    auto cfg=folder(base,"downloads",false)/(opts.profile+".cfg");
    require(safeClient(cfg),"Download the profile again or choose My config");
    auto overlay=filter(profileData(opts.profile,cfg),groups(opts,opts.profile));
    require(!overlay.empty(),"Select settings or switch to My config");
    auto personalDir=folder(opts.root,"baseqz",false);
    auto files=readPersonal(personalDir);
    backup(opts.root,false);
    if(!files.count("qlaconfig.cfg") && !files.count("qlarepconfig.cfg")){
        if(safeClient(personalDir/"qzconfig.cfg")) files["qlaconfig.cfg"]=readFile(personalDir/"qzconfig.cfg",metadataLimit);
        if(safeClient(personalDir/"repconfig.cfg")) files["qlarepconfig.cfg"]=readFile(personalDir/"repconfig.cfg",metadataLimit);
    }
    auto home=folder(folder(base,"profiles"),opts.profile);
    auto dst=folder(home,"baseqz");
    if(overlay.find("cg_brightItemsConfig \"diwoc\"")!=string::npos)
        replace(folder(dst,"brightitems")/"diwoc.cfg",string(bundled.at("diwoc/brightitems.cfg")));
    prepareTrix(opts.root,dst,overlay);
    files["autoexec.cfg"]+="\n// Config Center\n"+overlay;
    for(auto name:personal) replace(dst/name,files.count(name)?files.at(name):"// QLA\n");
    args.insert(args.begin(),{"+set","fs_homepath",fs::absolute(home).u8string()});
    return args;
}
}
