struct ConfigView {
    fs::path root;
    configs::Catalog catalog;
    std::future<configs::Catalog> job;
    struct Texture {SDL_Texture* texture; uint64_t used;};
    std::map<string,Texture> textures;
    std::map<string,std::future<string>> pending;
    std::set<string> failed;
    uint64_t clock=0;
    std::set<string> downloaded;
    vector<string> copies;
    string confirm;
    std::optional<int> selection;
    string selectionError;
    int player=0,scene=catalog.cover,first=0,backupScroll=0,menuScroll=0;
    bool checked=false,zoom=false,picker=false,backupPage=false;
    explicit ConfigView(const Options& opts):root(opts.root),catalog(configs::catalog(root)){sync(opts);}
    ~ConfigView(){clear();}
    void clear(){
        for(auto& entry:textures) SDL_DestroyTexture(entry.second.texture);
        textures.clear();
    }
    void sync(const Options& opts){
        downloaded.clear();
        for(int i=0;i<int(catalog.profiles.size());i++){
            auto& profile=catalog.profiles[i];
            if(configs::installed(opts.root,profile)) downloaded.insert(profile.id);
            if(profile.id==opts.profile) player=i;
        }
    }
    void refresh(){
        if(job.valid()) return;
        failed.clear();
        checked=true;
        job=std::async(std::launch::async,[root=root]{return configs::catalog(root,true);});
    }
    void poll(const Options& opts,string& note){
        if(selection || !job.valid() || job.wait_for(0s)!=std::future_status::ready) return;
        try {
            auto updated=job.get();
            auto id=catalog.profiles[player].id;
            catalog=std::move(updated);
            player=first=0;
            scene=std::min(scene,int(catalog.scenes.size())-1);
            sync(opts);
            for(int i=0;i<int(catalog.profiles.size());++i) if(catalog.profiles[i].id==id) player=i;
            note="Config catalog updated";
        }catch(const std::exception&){note="Using the offline config catalog";}
    }
    void step(int n){
        int size=int(catalog.scenes.size());
        scene=(scene+n+size)%size;
    }
    bool dismiss(){
        if(selection) selection.reset();
        else if(picker) picker=false;
        else if(zoom) zoom=false;
        else if(!confirm.empty()) confirm.clear();
        else if(backupPage) backupPage=false;
        else return false;
        return true;
    }
    void beginSelection(const Options& opts){
        const auto& p=catalog.profiles[player];
        selection=configs::groups(opts,p.id)&p.available;
        selectionError.clear();
    }
    void applySelection(Options& opts,string& note){
        const auto& p=catalog.profiles[player];
        if(!selection || !(*selection&p.available)) return;
        try {
            Options next=opts;
            next.profileGroups[p.id]=*selection;
            next.profile=p.id;
            if(!configs::installed(opts.root,p)) configs::install(opts.root,p);
            downloaded.insert(p.id);
            saveSettings(next);
            opts=std::move(next);
            selection.reset();
            note="Selected: "+p.name;
        }catch(const std::exception& e){selectionError=e.what();}
    }
    string activeName(const Options& opts) const {
        if(opts.profile.empty()) return "My config";
        for(auto& profile:catalog.profiles) if(profile.id==opts.profile) return profile.name;
        return opts.profile;
    }
    void choose(Options& opts,const string& id,string& note){
        auto old=opts.profile;
        opts.profile=id;
        try {saveSettings(opts);note="Selected: "+activeName(opts);}
        catch(const std::exception& e){opts.profile=old;note=e.what();}
    }
    template<class Button>
    void dropdown(Window& w,Options& opts,int x,int bottom,int fill,int border,Button button,string& note){
        vector<std::pair<string,string>> items={{"","My config"}};
        for(auto& p:catalog.profiles) if(downloaded.count(p.id) && (p.available&configs::groups(opts,p.id)))
            items.emplace_back(p.id,p.name);
        int rows=std::min(9,int(items.size())),height=rows*34+8;
        menuScroll=std::clamp(menuScroll-w.wheel,0,int(items.size())-rows);
        w.rect(x,bottom-height,152,height,8,border);
        w.rect(x+1,bottom-height+1,150,height-2,7,fill);
        for(int i=0;i<rows;i++){
            auto& item=items[i+menuScroll];
            if(button(x+5,bottom-height+6+i*34,142,item.second,item.first==opts.profile)){
                for(int j=0;j<int(catalog.profiles.size());++j) if(catalog.profiles[j].id==item.first) player=j;
                if(!item.first.empty() && !opts.profileGroups.count(item.first)) beginSelection(opts);
                else choose(opts,item.first,note);
            }
        }
    }
    void collectImages(Window& w){
        for(auto it=pending.begin();it!=pending.end();){
            if(it->second.wait_for(0s)!=std::future_status::ready){++it;continue;}
            string bytes;
            try{bytes=it->second.get();}catch(const std::exception&){}
            int a,b,n;
            auto pixels=bytes.empty()?nullptr:stbi_load_from_memory(
                (const unsigned char*)bytes.data(),int(bytes.size()),&a,&b,&n,4);
            SDL_Texture* texture=nullptr;
            if(pixels){
                auto surface=SDL_CreateSurfaceFrom(a,b,SDL_PIXELFORMAT_RGBA32,pixels,a*4);
                if(surface){
                    texture=SDL_CreateTextureFromSurface(w.r,surface);
                    SDL_DestroySurface(surface);
                }
                stbi_image_free(pixels);
            }
            if(texture){
                if(textures.size()>=16){
                    auto old=std::min_element(textures.begin(),textures.end(),
                        [](auto& a,auto& b){return a.second.used<b.second.used;});
                    SDL_DestroyTexture(old->second.texture);
                    textures.erase(old);
                }
                textures[it->first]={texture,++clock};
            }else failed.insert(it->first);
            it=pending.erase(it);
        }
    }
    void image(Window& w,int profile,int shot,int x,int y,int width,int height){
        auto& p=catalog.profiles[profile];
        auto& key=p.imageHashes[shot];
        auto it=textures.find(key);
        if(it!=textures.end()){
            it->second.used=++clock;
            SDL_FRect dst{float(x),float(y),float(width),float(height)};
            SDL_RenderTexture(w.r,it->second.texture,nullptr,&dst);
            return;
        }
        // Only visible shots run. Share the cover request across cards and the main view.
        if(!failed.count(key) && !pending.count(key) && pending.size()<3){
            pending.emplace(key,std::async(std::launch::async,
                [root=root,id=p.id,scene=catalog.scenes[shot].id,key,online=checked]{
                    configs::Fetch fetch;
                    if(!online) fetch=[](const string&,size_t)->string{throw std::runtime_error("Offline");};
                    return configs::preview(root,id,scene,key,fetch);
                }));
        }
        w.rect(x,y,width,height,4,0x15181e);
        string label=failed.count(key)?"Unavailable":"Loading...";
        if(width>w.measure(label,13)+8)
            w.text(x+(width-w.measure(label,13))/2,y+height/2+5,label,0x999faa,13);
    }
};
