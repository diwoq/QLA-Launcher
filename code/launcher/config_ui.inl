auto& view=configsView;
view.poll(opts,note);
view.collectImages(w);
auto& list=view.catalog.profiles;
auto& scenes=view.catalog.scenes;
int bottom=H-(updating || !updateError.empty()?100:62),height=bottom-top;
bool editable=!running && !updating && launching.empty();
auto attempt=[&](auto action){
    try {action();}catch(const std::exception& e){note=e.what();}
};
if(view.backupPage){
    w.rect(16,top,W-32,height,10,panel);
    w.text(36,top+36,"My backups",white,22);
    if(button(W-176,top+12,140,"Back to configs")) view.backupPage=false;
    if(button(W-338,top+12,150,"Create backup",false,editable,true)) attempt([&]{
        configs::backup(opts.root,true);view.copies=configs::backups(opts.root);
        view.backupScroll=0;note="Personal config saved";
    });
    w.text(36,top+67,"The last 10 automatic backups are kept. Restoring first saves your current settings.",muted,15);
    if(view.copies.empty()) w.text(36,top+120,"No backups yet",muted,17);
    int rows=std::max(1,(height-89)/48);
    view.backupScroll=std::clamp(view.backupScroll-w.wheel,0,std::max(0,int(view.copies.size())-rows));
    for(int i=0;i<rows && i+view.backupScroll<int(view.copies.size());i++){
        auto id=view.copies[i+view.backupScroll];
        int y=top+86+i*48;
        w.rect(32,y,W-68,44,6,rosterBg);
        label(46,y+27,id.substr(0,4)+"-"+id.substr(4,2)+"-"+id.substr(6,2)+"    "+id.substr(9,2)+":"+id.substr(11,2)+":"+id.substr(13,2),220,white,15);
        w.text(278,y+27,id.find("-manual")!=string::npos?"Manual":"Automatic",muted,13);
        if(view.confirm==id){
            w.text(W-618,y+27,"Replace your personal config files?",white,15);
            if(button(W-353,y+7,105,"Cancel")) view.confirm.clear();
            if(button(W-238,y+7,184,"Confirm restore",false,editable,true)) attempt([&]{
                configs::restore(opts.root,id);
                view.confirm.clear();view.copies=configs::backups(opts.root);
                view.choose(opts,"",note);note="Personal config restored";
            });
        }else if(button(W-168,y+7,116,"Restore",false,editable)) view.confirm=id;
    }
    scrollbar("backups",W-31,top+86,height-94,int(view.copies.size()),rows,view.backupScroll);
}else if(view.zoom){
    int a=std::min(W-32,(height-42)*16/9),b=a*9/16,x=(W-a)/2;
    view.image(w,view.player,view.scene,x,top,a,b);
    int y=top+b+8;
    if(button(x,y,82,"Previous")) view.step(-1);
    if(button(x+90,y,72,"Next")) view.step(1);
    w.text(x+180,y+21,list[view.player].name+"   /   "+scenes[view.scene].title,white,16);
    if(button(x+a-96,y,96,"Close") || (w.click && w.hit(x,top,a,b))){view.zoom=false;w.click=false;}
}else{
    int side=std::clamp(W/5-20,184,245),mid=side+28,mw=W-mid-16;
    w.rect(16,top,side,height,10,panel);
    w.text(30,top+26,"Configs",white,17);
    w.text(16+side-31,top+26,std::to_string(list.size()),muted,13);
    int cardH=std::min(std::max(95,(height-92)/3),(side-24)*9/16+45);
    int rows=std::max(1,(height-88)/cardH);
    if(w.hit(16,top,side,height)) view.first-=w.wheel;
    view.first=std::clamp(view.first,0,std::max(0,int(list.size())-rows));
    for(int i=view.first;i<std::min(int(list.size()),view.first+rows);i++){
        int x=25,y=top+38+(i-view.first)*cardH,a=side-18;
        bool over=w.hit(x,y,a,cardH-7);
        if(over){linkHover=true;if(w.click){view.player=i;w.click=false;}}
        w.rect(x,y,a,cardH-7,8,i==view.player?primary:over?muted:line);
        w.rect(x+1,y+1,a-2,cardH-9,7,i==view.player?selectedFill:rosterBg);
        int iw=std::min(a-10,(cardH-44)*16/9);
        view.image(w,i,view.catalog.cover,x+(a-iw)/2,y+5,iw,iw*9/16);
        label(x+10,y+cardH-18,list[i].name,a-66,white,16);
        if(opts.profile==list[i].id) w.text(x+a-48,y+cardH-18,"Active",primary,12);
        else if(view.downloaded.count(list[i].id)) w.icon(Icon::Disk,x+a-18,y+cardH-23,muted);
    }
    if(button(26,bottom-41,side-20,"My backups")) attempt([&]{
        view.copies=configs::backups(opts.root);view.backupPage=true;view.confirm.clear();
    });
    auto& profile=list[view.player];
    auto& scene=scenes[view.scene];
    w.rect(mid,top,mw,height,10,panel);
    label(mid+14,top+29,profile.name,mw/2,white,22);
    if(!profile.fov.empty()) w.text(mid+28+w.measure(profile.name,22),top+28,"FOV "+profile.fov,muted,13);
    string info=scene.map+"   /   "+scene.title;
    w.text(mid+mw-14-w.measure(info,13),top+27,info,muted,13);
    int count=int(scenes.size()),gap=10;
    int b=std::min(height-104,(mw-24-gap)*15/32);
    int th=(b-4*gap)/5,tw=th*16/9,a=b*16/9;
    int x=mid+(mw-a-gap-tw)/2,y=top+42+(height-104-b)/2;
    view.image(w,view.player,view.scene,x,y,a,b);
    if(w.hit(x,y,a,b)){
        linkHover=true;
        if(w.click){view.zoom=true;w.click=false;}
        if(w.wheel) view.step(w.wheel>0?-1:1);
    }
    int tx=x+a+gap;
    for(int i=0;i<count;i++){
        int ty=y+i*(b-th)/4;
        bool over=w.hit(tx,ty,tw,th);
        if(i==view.scene || over) w.rect(tx-2,ty-2,tw+4,th+4,4,i==view.scene?primary:muted);
        view.image(w,view.player,i,tx,ty,tw,th);
        if(over){linkHover=true;if(w.click){view.scene=i;w.click=false;}}
    }
    int actions=mid+mw-264;
    std::istringstream words(profile.description);
    string word,row;
    vector<string> lines;
    while(words>>word){
        if(!row.empty() && w.measure(row+" "+word,15)>actions-mid-30){
            lines.push_back(row);row.clear();
        }
        row+=(row.empty()?"":" ")+word;
    }
    if(!row.empty()) lines.push_back(row);
    int ty=bottom-(lines.size()>1?33:24);
    for(auto& text:lines){
        if(ty>=bottom-6) break;
        label(mid+14,ty,text,actions-mid-30,body,15);
        ty+=18;
    }
    bool saved=view.downloaded.count(profile.id);
    if(button(actions,bottom-44,116,saved?"Downloaded":"Download",false,!saved)) attempt([&]{
        configs::install(opts.root,profile);view.downloaded.insert(profile.id);note="Saved "+profile.name+" locally";
    });
    bool active=opts.profile==profile.id;
    if(button(actions+124,bottom-44,128,running?"Game running":active?"Edit selection":"Use profile",false,editable,true)){
        focus(0);
        view.beginSelection(opts);
    }
}
