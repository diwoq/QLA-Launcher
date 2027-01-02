auto& view=configsView;
const auto& profile=view.catalog.profiles[view.player];
const bool active=opts.profile==profile.id;
constexpr int width=380;
int height=view.selectionError.empty()?404:434;
int x=(W-width)/2,y=(H-height)/2;
SDL_SetRenderDrawBlendMode(w.r,SDL_BLENDMODE_BLEND);
SDL_SetRenderDrawColor(w.r,0,0,0,153);
SDL_RenderFillRect(w.r,nullptr);
SDL_SetRenderDrawBlendMode(w.r,SDL_BLENDMODE_NONE);
w.rect(x,y,width,height,13,popupBorder);
w.rect(x+1,y+1,width-2,height-2,12,panel);
label(x+21,y+37,(active?"Edit ":"Use ")+profile.name,width-42,white,22);
linkHover=false;
const char* captions[]={"Graphics","HUD","Crosshair","Models & POI","Sound","Mouse","Key binds"};
constexpr Icon icons[]={Icon::Monitor,Icon::Layout,Icon::Target,Icon::Cube,Icon::Speaker,Icon::Mouse,Icon::Keyboard};
for(int i=0;i<7;++i){
    int bit=1<<i,cy=y+74+i*41;
    bool enabled=profile.available&bit;
    if(enabled && w.hit(x+13,cy-20,width-26,40)){
        linkHover=true;
        w.rect(x+13,cy-19,width-26,38,7,hoverFill);
        if(selectionClick) *view.selection^=bit;
    }
    bool on=*view.selection&bit;
    w.icon(icons[i],x+33,cy,enabled?white:disabled);
    w.text(x+57,cy+5,captions[i],enabled?white:disabled,15);
    w.rect(x+width-43,cy-9,18,18,4,on?primary:enabled?muted:line);
    if(on) w.icon(Icon::Check,x+width-34,cy,ink);
    else w.rect(x+width-42,cy-8,16,16,3,panel);
    if(i<6) box(x+21,cy+20,width-42,1,line);
}
if(!view.selectionError.empty()) label(x+20,y+362,view.selectionError,width-40,white,13);
w.click=selectionClick;
if(button(x+width-238,y+height-50,86,"Cancel") || (w.click && !w.hit(x,y,width,height))){
    view.dismiss();
}else if(button(x+width-142,y+height-50,122,active?"Save":"Use profile",false,*view.selection!=0,true)){
    view.applySelection(opts,note);
}
w.click=false;
