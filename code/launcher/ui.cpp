#include "launcher.h"
#include "config_center.h"
#include "feature_hints.h"
#include "server_model.h"
#include <json.hpp>
#include <miniz.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 4096
#include "stb_image.h"
#include <SDL3/SDL.h>
#include "../sdl/sdl_icon.h"
#include <atomic>
#include <future>
#include <mutex>
#include <cmath>
#include <map>
#include <tuple>
#include "font.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#ifdef _WIN32
void clipWindow(SDL_Window*,int,int,int);
#endif

namespace {
string mb(size_t bytes) {
    char text[64];
    SDL_snprintf(text,sizeof(text),"%.1f MB",bytes/1048576.);
    return text;
}

constexpr int width=720, margin=24, right=width-margin, content=right-margin;
constexpr int height=360, corner=12, header=48, rail=156;
float rounded(float x,float y,int w,int h,int radius) {
    float dx=std::max(0.f,radius-std::min(x,w-x));
    float dy=std::max(0.f,radius-std::min(y,h-y));
    return std::clamp(radius+.5f-std::sqrt(dx*dx+dy*dy),0.f,1.f);
}
enum class Icon { Close, Minimize, Maximize, Restore, Download, Disk, Clock, Play, Arrow, Folder, Chevron,
                  Monitor, Layout, Target, Cube, Speaker, Mouse, Keyboard, Check };
// Give the buttons priority over the resize border, including the top-right pixel.
enum class WindowButton { None, Minimize, Maximize, Close };
constexpr WindowButton windowButtonAt(int width,float x,float y) {
    if(y<0 || y>=42 || x<width-118 || x>=width) return WindowButton::None;
    if(x<width-81) return WindowButton::Minimize;
    if(x<width-43) return WindowButton::Maximize;
    return WindowButton::Close;
}
struct Glyph {SDL_Texture* texture; int x,y,w,h;};
struct Window {
    SDL_Window* window=nullptr;
    SDL_Renderer* r=nullptr;
    stbtt_fontinfo font{},display{};
    SDL_Texture* background=nullptr;
    SDL_Texture* mark=nullptr;
    SDL_Texture* cornerCut=nullptr;
    std::map<int,Glyph> glyphs;
    std::map<std::tuple<int,int,int>,SDL_Texture*> masks;
    int wheel=0;
    float mx=0,my=0;
    bool click=false,quit=false,enter=false,vsync=false;
    bool wizard=false;
    int step=0;
    int shapedW=0,shapedH=0;
    bool shapedMax=false;
    int paneX() const {return wizard?rail+24:margin;}
    int paneRight() const {return right;}
    int paneW() const {return paneRight()-paneX();}
    Window(bool browser=false,bool minimized=false) {
        require(SDL_Init(SDL_INIT_VIDEO),SDL_GetError());
        require(stbtt_InitFont(&font,fontData,0),"Roboto Mono");
        require(stbtt_InitFont(&display,displayData,0),"Outfit");
        if(browser) {
            SDL_WindowFlags flags=SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS;
            if(minimized) flags|=SDL_WINDOW_MINIMIZED;
            window=SDL_CreateWindow("QLA Launcher",1080,640,flags|SDL_WINDOW_TRANSPARENT);
            if(!window) window=SDL_CreateWindow("QLA Launcher",1080,640,flags);
            require(window,SDL_GetError());
            SDL_SetWindowMinimumSize(window,1040,560);
            QLA_SetWindowIcon(window);
            SDL_SetWindowHitTest(window,[](SDL_Window* win,const SDL_Point* p,void*){
                int W=0,H=0;
                SDL_GetWindowSize(win,&W,&H);
                if(windowButtonAt(W,p->x,p->y)!=WindowButton::None) return SDL_HITTEST_NORMAL;
                bool maximized=SDL_GetWindowFlags(win)&SDL_WINDOW_MAXIMIZED;
                constexpr int edge=6, bar=47, tabs=155, tabsEnd=620, chrome=122, actions=419;
                if(!maximized) {
                    bool left=p->x<edge, right=p->x>=W-edge, top=p->y<edge, bottom=p->y>=H-edge;
                    if(top && left) return SDL_HITTEST_RESIZE_TOPLEFT;
                    if(bottom && left) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
                    if(bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
                    if(top) return SDL_HITTEST_RESIZE_TOP;
                    if(bottom) return SDL_HITTEST_RESIZE_BOTTOM;
                    if(left) return SDL_HITTEST_RESIZE_LEFT;
                    if(right) return SDL_HITTEST_RESIZE_RIGHT;
                }
                if(p->y<bar && p->x<W-chrome && !(p->x>=tabs && p->x<tabsEnd) && p->x<W-actions)
                    return SDL_HITTEST_DRAGGABLE;
                return SDL_HITTEST_NORMAL;
            },nullptr);
            r=SDL_CreateRenderer(window,nullptr);
            require(r,SDL_GetError());
            loadMark();
            vsync=SDL_SetRenderVSync(r,1);
            if(!minimized) SDL_RaiseWindow(window);
            return;
        }
        window=SDL_CreateWindow("QLA Launcher",width,height,SDL_WINDOW_HIDDEN|SDL_WINDOW_TRANSPARENT|SDL_WINDOW_BORDERLESS);
        if(!window) window=SDL_CreateWindow("QLA Launcher",width,height,SDL_WINDOW_HIDDEN|SDL_WINDOW_BORDERLESS);
        require(window,SDL_GetError());
        QLA_SetWindowIcon(window);
        SDL_SetWindowHitTest(window,[](SDL_Window*,const SDL_Point* p,void*){
            return p->y<header && p->x<width-220?SDL_HITTEST_DRAGGABLE:SDL_HITTEST_NORMAL;
        },nullptr);
        r=SDL_CreateRenderer(window,nullptr);
        require(r,SDL_GetError());
        SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_NONE);
        auto surface=SDL_CreateSurface(width,height,SDL_PIXELFORMAT_ARGB8888);
        require(surface,SDL_GetError());
        for(int y=0;y<height;y++) {
            auto row=reinterpret_cast<Uint32*>(static_cast<Uint8*>(surface->pixels)+y*surface->pitch);
            for(int x=0;x<width;x++) {
                float edge=rounded(x+.5f,y+.5f,width,height,corner);
                row[x]=(Uint32(edge*255)<<24)|0x111111;
            }
        }
        background=SDL_CreateTextureFromSurface(r,surface);
        SDL_DestroySurface(surface);
        require(background,SDL_GetError());
        SDL_SetTextureBlendMode(background,SDL_BLENDMODE_NONE);
        loadMark();
        shape();
        SDL_ShowWindow(window);
        SDL_RaiseWindow(window);
    }
    void loadMark() {
        auto markSurface=SDL_LoadPNG_IO(SDL_IOFromConstMem(qlaMark,sizeof(qlaMark)-1),true);
        require(markSurface,SDL_GetError());
        mark=SDL_CreateTextureFromSurface(r,markSurface);
        SDL_DestroySurface(markSurface);
        require(mark,SDL_GetError());
        SDL_SetTextureBlendMode(mark,SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(mark,SDL_SCALEMODE_NEAREST);
    }
    void drawMark(int x,int y,int c) {
        SDL_SetTextureColorMod(mark,Uint8(c>>16),Uint8((c>>8)&255),Uint8(c&255));
        SDL_FRect dst{float(x),float(y),32,32};
        SDL_RenderTexture(r,mark,nullptr,&dst);
    }
    void frameBorder(int W,int H,int radius,int color) {
        SDL_BlendMode previous=SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(r,&previous);
        SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r,Uint8(color>>16),Uint8((color>>8)&255),Uint8(color&255),255);
        if(radius<=0) {
            SDL_FRect edge{0.5f,0.5f,float(W-1),float(H-1)};
            SDL_RenderRect(r,&edge);
            SDL_SetRenderDrawBlendMode(r,previous);
            return;
        }
        SDL_RenderLine(r,float(radius),0.5f,float(W-radius),0.5f);
        SDL_RenderLine(r,float(radius),float(H)-0.5f,float(W-radius),float(H)-0.5f);
        SDL_RenderLine(r,0.5f,float(radius),0.5f,float(H-radius));
        SDL_RenderLine(r,float(W)-0.5f,float(radius),float(W)-0.5f,float(H-radius));
        auto cornerArc=[&](int x,int y,int ox,int oy) {
            mask(x,y,radius,radius,-5000-radius*4-ox*2-oy,color,[=](float px,float py) {
                float cx=ox?0.f:float(radius), cy=oy?0.f:float(radius);
                return std::clamp(1.2f-std::abs(std::hypot(px-cx,py-cy)-(radius-0.5f)),0.f,1.f);
            });
        };
        cornerArc(0,0,0,0);
        cornerArc(W-radius,0,1,0);
        cornerArc(0,H-radius,0,1);
        cornerArc(W-radius,H-radius,1,1);
        SDL_SetRenderDrawBlendMode(r,previous);
    }
    void punchCorners(int W,int H,int radius) {
        if(radius<=0) return;
        if(!cornerCut) {
            vector<Uint32> pixels(radius*radius);
            for(int j=0;j<radius;j++) for(int i=0;i<radius;i++) {
                float inside=rounded(i+.5f,j+.5f,radius*2,radius*2,radius);
                Uint32 alpha=Uint32(255*(1.f-inside)+.5f);
                pixels[j*radius+i]=0xffffffu|(alpha<<24);
            }
            auto surface=SDL_CreateSurfaceFrom(radius,radius,SDL_PIXELFORMAT_ARGB8888,pixels.data(),radius*4);
            require(surface,SDL_GetError());
            cornerCut=SDL_CreateTextureFromSurface(r,surface);
            SDL_DestroySurface(surface);
            require(cornerCut,SDL_GetError());
        }
        static const SDL_BlendMode cut=SDL_ComposeCustomBlendMode(
            SDL_BLENDFACTOR_ZERO,SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,SDL_BLENDOPERATION_ADD,
            SDL_BLENDFACTOR_ZERO,SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,SDL_BLENDOPERATION_ADD);
        SDL_SetTextureBlendMode(cornerCut,cut);
        SDL_FRect dst{0,0,float(radius),float(radius)};
        SDL_RenderTexture(r,cornerCut,nullptr,&dst);
        dst.x=float(W-radius);
        SDL_RenderTextureRotated(r,cornerCut,nullptr,&dst,0,nullptr,SDL_FLIP_HORIZONTAL);
        dst.x=0;
        dst.y=float(H-radius);
        SDL_RenderTextureRotated(r,cornerCut,nullptr,&dst,0,nullptr,SDL_FLIP_VERTICAL);
        dst.x=float(W-radius);
        SDL_RenderTextureRotated(r,cornerCut,nullptr,&dst,0,nullptr,SDL_FLIP_HORIZONTAL_AND_VERTICAL);
        SDL_SetTextureBlendMode(cornerCut,SDL_BLENDMODE_BLEND);
    }
    void shape() {
#ifdef _WIN32
        // Region clips are binary and stair-step the rounded outline.
        clipWindow(window,width,height,0);
#endif
    }
    ~Window(){SDL_DestroyRenderer(r); SDL_DestroyWindow(window);}
    void lines(const string& message,int top,int rows,int& scroll) {
        auto parts=pathLines(message);
        int limit=std::max(0,int(parts.size())-rows);
        if(SDL_utf8strlen(message.c_str())>42)
            rect(paneX()-8,top-18,paneW()+16,18*std::min(rows,int(parts.size()))+10,7,0x1a1a1a);
        scroll=std::clamp(scroll-wheel,0,limit);
        for(int i=0;i<rows && scroll+i<int(parts.size());++i)
            text(paneX(),top+i*18,parts[scroll+i],0xf0f0f0,13);
        if(limit) rect(paneRight()-3,top-12+(rows*18-14)*scroll/limit,3,14,1,0xf0f0f0);
    }
    // Cache coverage at native resolution. Text keeps its own font rasterization.
    template<class Coverage>
    void mask(int x,int y,int w,int h,int shape,int color,Coverage coverage) {
        auto& texture=masks[{w,h,shape}];
        if(!texture) {
            vector<Uint32> pixels(w*h);
            for(int j=0;j<h;j++) for(int i=0;i<w;i++) {
                Uint32 alpha=Uint32(255*coverage(i+.5f,j+.5f)+.5f);
                pixels[j*w+i]=0xffffffu|(alpha<<24);
            }
            auto surface=SDL_CreateSurfaceFrom(w,h,SDL_PIXELFORMAT_ARGB8888,pixels.data(),w*4);
            require(surface,SDL_GetError());
            texture=SDL_CreateTextureFromSurface(r,surface);
            SDL_DestroySurface(surface);
            require(texture,SDL_GetError());
        }
        SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
        SDL_SetTextureColorMod(texture,color>>16,(color>>8)&255,color&255);
        SDL_FRect dst{float(x),float(y),float(w),float(h)};
        SDL_RenderTexture(r,texture,nullptr,&dst);
    }
    void rect(int x,int y,int w,int h,int radius,int c) {
        if(radius>0 && (w>64 || h>64) && w>radius*2+2 && h>radius*2+2) {
            SDL_BlendMode previous=SDL_BLENDMODE_NONE;
            SDL_GetRenderDrawBlendMode(r,&previous);
            SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(r,c>>16,(c>>8)&255,c&255,255);
            SDL_FRect body[]={{float(x+radius),float(y),float(w-2*radius),float(h)},
                {float(x),float(y+radius),float(radius),float(h-2*radius)},
                {float(x+w-radius),float(y+radius),float(radius),float(h-2*radius)}};
            SDL_RenderFillRects(r,body,3);
            auto corner=[&](int cx,int cy,int ox,int oy) {
                mask(cx,cy,radius,radius,-4000-radius*4-ox*2-oy,c,[=](float px,float py) {
                    float u=ox?radius+px:px, v=oy?radius+py:py;
                    return rounded(u,v,radius*2,radius*2,radius);
                });
            };
            corner(x,y,0,0);
            corner(x+w-radius,y,1,0);
            corner(x,y+h-radius,0,1);
            corner(x+w-radius,y+h-radius,1,1);
            SDL_SetRenderDrawBlendMode(r,previous);
            return;
        }
        mask(x,y,w,h,radius,c,[=](float px,float py){
            return rounded(px,py,w,h,radius);
        });
    }
    void icon(Icon id,int x,int y,int c) {
        mask(x-10,y-10,20,20,-1-int(id),c,[=](float u,float v){
            auto stroke=[&](float ax,float ay,float bx,float by){
                float dx=bx-ax,dy=by-ay;
                float t=std::clamp(((u-ax)*dx+(v-ay)*dy)/(dx*dx+dy*dy),0.f,1.f);
                return std::hypot(u-ax-t*dx,v-ay-t*dy);
            };
            float d=0;
            switch(id) {
            case Icon::Check: d=std::min(stroke(5,10,9,14),stroke(9,14,15,6)); break;
            case Icon::Monitor:
                d=std::min({stroke(2,3,18,3),stroke(18,3,18,14),stroke(18,14,2,14),
                    stroke(2,14,2,3),stroke(10,14,10,17),stroke(6,17,14,17)}); break;
            case Icon::Layout:
                d=std::min({stroke(2,3,18,3),stroke(18,3,18,17),stroke(18,17,2,17),
                    stroke(2,17,2,3),stroke(2,8,18,8),stroke(8,8,8,17)}); break;
            case Icon::Target:
                d=std::min({std::abs(std::hypot(u-10,v-10)-6.5f),stroke(1,10,6,10),stroke(14,10,19,10),
                    stroke(10,1,10,6),stroke(10,14,10,19)}); break;
            case Icon::Cube:
                d=std::min({stroke(10,2,17,6),stroke(17,6,17,14),stroke(17,14,10,18),stroke(10,18,3,14),
                    stroke(3,14,3,6),stroke(3,6,10,2),stroke(3,6,10,10),stroke(10,10,17,6),stroke(10,10,10,18)}); break;
            case Icon::Speaker:
                d=std::min({stroke(2,7,5,7),stroke(2,7,2,13),stroke(2,13,5,13),stroke(5,13,10,17),
                    stroke(10,17,10,3),stroke(10,3,5,7),stroke(14,7,15,10),stroke(15,10,14,13),
                    stroke(17,5,19,10),stroke(19,10,17,15)}); break;
            case Icon::Mouse:
                d=std::min(std::abs(std::hypot(u-10,std::max(0.f,std::abs(v-10)-2.5f))-6),stroke(10,5,10,8)); break;
            case Icon::Keyboard:
                d=std::min({stroke(1,4,19,4),stroke(19,4,19,16),stroke(19,16,1,16),stroke(1,16,1,4),
                    stroke(6,12,14,12),stroke(5,8,6,8),stroke(9,8,10,8),stroke(13,8,14,8)}); break;
            case Icon::Minimize: d=stroke(4,10,16,10); break;
            case Icon::Maximize:
                d=std::min({stroke(5,5,15,5),stroke(15,5,15,15),stroke(15,15,5,15),stroke(5,15,5,5)}); break;
            case Icon::Restore:
                d=std::min({stroke(7,4,16,4),stroke(16,4,16,13),stroke(4,7,13,7),
                    stroke(13,7,13,16),stroke(13,16,4,16),stroke(4,16,4,7)}); break;
            case Icon::Download:
                d=std::min({stroke(10,1,10,14),stroke(5,9,10,14),stroke(15,9,10,14),stroke(2,18,18,18)}); break;
            case Icon::Clock:
                d=std::min({std::abs(std::hypot(u-10,v-10)-8.5f),stroke(10,5,10,10),stroke(10,10,14,12)}); break;
            case Icon::Disk:
                d=std::min({std::abs(std::hypot(u-10,(v-5)*2)-7),stroke(3,5,3,15),stroke(17,5,17,15),
                    std::abs(std::hypot(u-10,std::max(0.f,v-15)*2)-7),
                    std::abs(std::hypot(u-10,std::max(0.f,v-10)*2)-7)}); break;
            case Icon::Close: d=std::min(stroke(5,5,15,15),stroke(5,15,15,5)); break;
            case Icon::Play:
                return std::clamp(.5f+std::min(u-5.f,(16.f-u-1.7f*std::abs(v-10.f))*.507f),0.f,1.f);
            case Icon::Arrow:
                d=std::min({stroke(3,10,17,10),stroke(12,5,17,10),stroke(12,15,17,10)}); break;
            case Icon::Chevron:
                d=std::min(stroke(8,5,13,10),stroke(8,15,13,10)); break;
            case Icon::Folder:
                d=std::min({stroke(2,16,2,4),stroke(2,4,8,4),stroke(8,4,11,7),
                            stroke(11,7,18,7),stroke(18,7,18,16),stroke(18,16,2,16)}); break;
            }
            return std::clamp(1.25f-d,0.f,1.f);
        });
    }
    int text(int x,int y,const string& msg,int c=0xf5f5f6,int size=14) {
        auto p=msg.c_str();
        auto face=size==14?&font:&display;
        float scale=stbtt_ScaleForMappingEmToPixels(face,float(size));
        while(*p) {
            int cp=SDL_StepUTF8(&p,nullptr);
            auto& g=glyphs[cp+size*0x110000];
            face=size==14 || (cp>127 && !stbtt_FindGlyphIndex(&display,cp))?&font:&display;
            scale=stbtt_ScaleForMappingEmToPixels(face,float(size));
            if(cp!=32 && !g.texture) {
                auto pixels=stbtt_GetCodepointBitmap(face,scale,scale,cp,&g.w,&g.h,&g.x,&g.y);
                if(pixels) {
                    vector<Uint32> rgba(g.w*g.h);
                    for(size_t j=0;j<rgba.size();j++) rgba[j]=0xffffffu|(Uint32(pixels[j])<<24);
                    auto s=SDL_CreateSurfaceFrom(g.w,g.h,SDL_PIXELFORMAT_ARGB8888,rgba.data(),g.w*4);
                    g.texture=SDL_CreateTextureFromSurface(r,s);
                    SDL_DestroySurface(s);
                    stbtt_FreeBitmap(pixels,nullptr);
                    if(g.texture) SDL_SetTextureScaleMode(g.texture,SDL_SCALEMODE_LINEAR);
                }
            }
            if(g.texture) {
                SDL_SetTextureColorMod(g.texture,c>>16,(c>>8)&255,c&255);
                SDL_FRect dst{float(x+g.x),float(y+g.y),float(g.w),float(g.h)};
                SDL_RenderTexture(r,g.texture,nullptr,&dst);
            }
            int advance;
            stbtt_GetCodepointHMetrics(face,cp,&advance,nullptr);
            x+=size==14?8:int(std::round(advance*scale));
        }
        return x;
    }
    int measure(const string& msg,int size=14) const {
        int width=0;
        auto p=msg.c_str();
        while(*p) {
            int cp=SDL_StepUTF8(&p,nullptr);
            auto face=size==14 || (cp>127 && !stbtt_FindGlyphIndex(&display,cp))?&font:&display;
            if(size==14) face=&font;
            float scale=stbtt_ScaleForMappingEmToPixels(face,float(size));
            int advance;
            stbtt_GetCodepointHMetrics(face,cp,&advance,nullptr);
            width+=size==14?8:int(std::round(advance*scale));
        }
        return width;
    }
    int footer() const {return height-52;}
    bool hit(int x,int y,int w,int h=34) const {
        return mx>=x && mx<x+w && my>=y && my<y+h;
    }
    void alignRight(int y,const string& label,int c=0xbcbec7) {
        text(right-int(SDL_utf8strlen(label.c_str()))*8,y,label,c);
    }
    bool action(const string& label,bool primary,bool alone=false) {
        int size=primary?108:96;
        int x=paneRight()-size-((primary||alone)?0:116),y=footer();
        bool hover=hit(x,y,size,32);
        if(primary) rect(x,y,size,32,8,hover?0xd4d4d4:0xf0f0f0);
        else {
            rect(x,y,size,32,8,hover?0x6e6e6e:0x333333);
            rect(x+1,y+1,size-2,30,7,hover?0x222222:0x1a1a1a);
        }
        int tw=measure(label,13);
        text(x+(size-tw)/2,y+21,label,primary?0x111111:0xf0f0f0,13);
        return click && hover;
    }
    bool toggle(int x,int y,const string& label,bool& enabled) {
        int tw=measure(label,13);
        bool over=hit(x,y,42+tw,24);
        if(click && over) enabled=!enabled;
        rect(x,y+2,34,20,10,enabled?0xf0f0f0:(over?0x6e6e6e:0x505159));
        rect(x+(enabled?17:3),y+5,14,14,7,enabled?0x111111:0xf0f0f0);
        text(x+42,y+17,label,0xf0f0f0,13);
        return click && over;
    }
    bool autoButton(Options& opts,bool save=true) {
        if(!toggle(width-214,12,"Autoupdate",opts.automatic)) return false;
        if(!save) return true;
        try {saveSettings(opts);}
        catch(const std::exception& e){opts.automatic=false;notify(e.what());}
        return true;
    }
    void versions(const Status& status) {
        text(paneX(),214,"Installed",0xa3a3a3,13);
        text(paneX()+220,214,"Latest",0xa3a3a3,13);
        text(paneX(),236,status.installed.substr(0,22),0xf0f0f0,15);
        text(paneX()+220,236,status.available.substr(0,22),0xf0f0f0,15);
    }
    void summary(const string& title,const string& detail,size_t bytes=0) {
        text(paneX(),78,title,0xf0f0f0,20);
        if(!detail.empty()) text(paneX(),104,detail,0xa3a3a3,13);
        if(bytes) {
            string size=mb(bytes);
            text(paneRight()-measure(size,13),78,size,0xf0f0f0,13);
        }
    }
    void progress(int percent,bool showPercent=false) {
        int x=paneX(), y=128, length=paneW()-(showPercent?56:0);
        rect(x,y,length,8,4,0x2a2a2a);
        if(showPercent) text(paneRight()-measure(std::to_string(percent)+"%",13),y+8,std::to_string(percent)+"%",0xf0f0f0,13);
        int filled=percent<0?length:(length)*std::clamp(percent,0,100)/100;
        int offset=percent<0?int(SDL_GetTicks()/5%(length+100))-100:0;
        if(filled) {
            SDL_Rect strip{x+std::max(0,offset),y,filled+std::min(0,offset),8};
            SDL_SetRenderClipRect(r,&strip);
            rect(x,y,length,8,4,0xf0f0f0);
        }
        SDL_SetRenderClipRect(r,nullptr);
    }
    bool minimized() const {
        return (SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED)!=0;
    }
    bool frame(bool closable=true) {
        if(minimized()) SDL_WaitEventTimeout(nullptr,100);
        else SDL_Delay(16);
        auto request=launcherEvent();
        if(request==LauncherEvent::Show) showLauncher(window);
        if(request==LauncherEvent::Replace) quit=true;
        click=enter=false;
        wheel=0;
        SDL_Event e;
        while(SDL_PollEvent(&e)) {
            if(e.type==SDL_EVENT_MOUSE_WHEEL) wheel+=int(e.wheel.y);
            if(e.type==SDL_EVENT_QUIT || e.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
                (e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_ESCAPE)) quit=true;
            if(e.type==SDL_EVENT_KEY_DOWN && e.key.key==SDLK_RETURN) enter=true;
            if(e.type==SDL_EVENT_MOUSE_BUTTON_UP && e.button.button==SDL_BUTTON_LEFT) {
                click=true;
                mx=e.button.x;
                my=e.button.y;
            }
        }
        if(minimized()) return false;
        if(!click) SDL_GetMouseState(&mx,&my);
        bool minimize=hit(width-88,8,36);
        if(click && minimize){
            click=false;
            if(SDL_MinimizeWindow(window)) return false;
        }
        SDL_SetRenderDrawColor(r,0,0,0,0);
        SDL_RenderClear(r);
        SDL_RenderTexture(r,background,nullptr,nullptr);
        rect(0,0,width,header,0,0x1a1a1a);
        drawMark(12,8,0xf0f0f0);
        text(50,32,"QLA",0xf0f0f0,20);
        text(98,31,wizard?"Install":"Launcher "+string(launcherVersion),0xa3a3a3,13);
        if(wizard) {
            rect(0,header,rail,height-header,0,0x161616);
            rect(rail,header,1,height-header,0,0x333333);
            const char* names[]={"Folder","Launcher","QLA","Q3A"};
            for(int i=0;i<4;i++) {
                int y=header+20+i*36;
                bool on=i==step, done=i<step;
                if(on) rect(12,y,rail-24,30,8,0x2a2a2a);
                text(24,y+20,names[i],on||done?0xf0f0f0:0xa3a3a3,13);
            }
        }
        if(minimize) rect(width-85,10,30,30,8,0x2a2a2a);
        icon(Icon::Minimize,width-70,25,0xf0f0f0);
        if(closable) {
            bool over=hit(width-46,8,36);
            if(over) rect(width-43,10,30,30,8,0x2a2a2a);
            if(click && over) {quit=true; click=false;}
            icon(Icon::Close,width-28,25,0xf0f0f0);
        }
        punchCorners(width,height,corner);
        frameBorder(width,height,corner,0x333333);
        return true;
    }
    void shade(int W,int H) {
        SDL_BlendMode previous=SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(r,&previous);
        SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r,8,8,10,196);
        SDL_FRect all{0,0,float(W),float(H)};
        SDL_RenderFillRect(r,&all);
        int cx=W/2, cy=H/2-18;
        float spin=float(SDL_GetTicks()%1400)/1400.f*6.283185f;
        float pulse=0.55f+0.45f*std::sin(float(SDL_GetTicks())/280.f);
        mask(cx-34,cy-34,68,68,-2100,0x2a2a2e,[](float px,float py){
            float d=std::abs(std::hypot(px-34.f,py-34.f)-26.f);
            return std::clamp(1.6f-d,0.f,1.f)*0.55f;
        });
        auto& dot=masks[{8,8,-2101}];
        if(!dot) {
            vector<Uint32> pixels(64);
            for(int j=0;j<8;j++) for(int i=0;i<8;i++) {
                Uint32 alpha=Uint32(255*std::clamp(1.35f-std::hypot(i+.5f-4.f,j+.5f-4.f),0.f,1.f)+.5f);
                pixels[j*8+i]=0xffffffu|(alpha<<24);
            }
            auto surface=SDL_CreateSurfaceFrom(8,8,SDL_PIXELFORMAT_ARGB8888,pixels.data(),32);
            require(surface,SDL_GetError());
            dot=SDL_CreateTextureFromSurface(r,surface);
            SDL_DestroySurface(surface);
            require(dot,SDL_GetError());
            SDL_SetTextureBlendMode(dot,SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(dot,SDL_SCALEMODE_LINEAR);
        }
        for(int i=0;i<28;++i) {
            float t=float(i)/28.f;
            float angle=spin-t*4.6f;
            float fade=(1.f-t)*(1.f-t);
            int x=cx+int(std::round(std::cos(angle)*26.f));
            int y=cy+int(std::round(std::sin(angle)*26.f));
            int glow=int(90+165*fade);
            SDL_SetTextureColorMod(dot,Uint8(glow),Uint8(glow),Uint8(glow));
            SDL_SetTextureAlphaMod(dot,Uint8(255*fade));
            SDL_FRect dst{float(x-4),float(y-4),8,8};
            SDL_RenderTexture(r,dot,nullptr,&dst);
        }
        SDL_SetTextureAlphaMod(dot,255);
        int core=int(180+50*pulse);
        mask(cx-7,cy-7,14,14,-2102,(core<<16)|(core<<8)|core,[](float px,float py){
            return std::clamp(1.2f-std::hypot(px-7.f,py-7.f),0.f,1.f);
        });
        const char* caption="Starting QLA";
        int tw=measure(caption,18);
        text(cx-tw/2,cy+58,caption,0xf4f4f5,18);
        SDL_SetRenderDrawBlendMode(r,previous);
    }
    void playSplash(int W,int H,const std::function<void()>& start) {
        Uint64 begin=SDL_GetTicks();
        bool launched=false;
        while(true) {
            SDL_PumpEvents();
            if(minimized()) break;
            SDL_SetRenderDrawColor(r,17,17,17,255);
            SDL_RenderClear(r);
            shade(W,H);
            SDL_RenderPresent(r);
            Uint64 now=SDL_GetTicks();
            if(!launched && now-begin>=90) {
                if(start) start();
                launched=true;
            }
            if(launched && now-begin>=640) break;
            if(!vsync) SDL_Delay(16);
        }
        if(!launched && start) start();
    }
};
// One native window for all screens. Create it lazily so forwarding and
// the self-update probe never initialize video or flash a window.
Window& screen() {
    static Window instance;
    instance.click=instance.enter=instance.quit=false;
    instance.wheel=0;
    return instance;
}

struct Choice {
    std::mutex mutex;
    bool busy=false;
    string folder;
};

bool folderBox(Window& w,fs::path& path,const string& prompt,int& scroll,bool& changed,int y=118) {
    static Choice choice;
    {
        std::lock_guard<std::mutex> guard(choice.mutex);
        if(choice.busy) return false;
        if(!choice.folder.empty()){
            path=fs::u8path(choice.folder);
            scroll=0;
            choice.folder.clear();
            changed=true;
            return true;
        }
    }
    if(w.quit) return true;
    auto lines=pathLines(path.empty()?prompt:path.u8string());
    constexpr int rows=2, boxHeight=46;
    int x=w.paneX(), a=w.paneW();
    bool over=w.hit(x,y,a,boxHeight);
    if(over) scroll=std::clamp(scroll-w.wheel,0,std::max(0,int(lines.size())-rows));
    w.rect(x,y,a,boxHeight,8,over?0x6e6e6e:0x333333);
    w.rect(x+1,y+1,a-2,boxHeight-2,7,0x161616);
    for(int i=0;i<rows && i+scroll<int(lines.size());i++)
        w.text(x+40,y+20+i*16+(lines.size()==1?8:0),lines[i+scroll],0xf0f0f0,13);
    int mid=y+boxHeight/2;
    w.icon(Icon::Folder,x+19,mid,0xa3a3a3);
    w.icon(Icon::Chevron,x+a-19,mid,0xa3a3a3);
    if(int(lines.size())>rows)
        w.rect(x+a-8,y+8+(boxHeight-24)*scroll/(int(lines.size())-rows),2,12,1,0xf0f0f0);
    if(over && w.click) {
        {std::lock_guard<std::mutex> guard(choice.mutex);choice.busy=true;}
        SDL_ShowOpenFolderDialog([](void*,const char* const* list,int){
            std::lock_guard<std::mutex> guard(choice.mutex);
            if(list && list[0]) choice.folder=list[0];
            choice.busy=false;
        },nullptr,w.window,nullptr,false);
    }
    return true;
}


}

void notify(const string& msg) {
    auto& w=screen();
    int scroll=0;
    string message=msg;
    for(char& c:message) if(c=='\n' || c=='\r' || c=='\t') c=' ';
    for(;;) {
        w.wizard=false;
        if(!w.frame()){if(w.quit) return; continue;}
        w.text(w.paneX(),78,"Something went wrong",0xf0f0f0,20);
        w.lines(message,118,6,scroll);
        if(w.quit || w.enter || w.action("OK",true)) {
            w.enter=w.click=false;
            return;
        }
        SDL_RenderPresent(w.r);
    }
}

void fontInfo() { notify(reinterpret_cast<const char*>(fontLicense)+" "s+reinterpret_cast<const char*>(displayLicense)); }

ImportResult importOffer(const fs::path& root,const fs::path& selected,bool manual) {
    auto& w=screen();
    w.wizard=true;
    w.step=3;
    PackPlan plan;
    fs::path choice=selected;
    bool scan=true,copying=false;
    Uint64 returnAt=0;
    int scroll=0;
    while(true) {
        if(scan || copying) {
            std::atomic<size_t> count{0};
            bool scanning=scan;
            auto job=std::async(std::launch::async,[&]{
                if(scanning) plan=findPacks(root,choice);
                else copyPacks(plan,[&](size_t n){count+=n;});
            });
            while(job.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) {
                if(!w.frame(scanning)) continue;
                w.summary(scanning?"Looking for original packs":"Importing Quake III Arena packs",
                    scanning?"Checking SHA-256":"Copying verified packs to q3a/");
                w.progress(scanning || !plan.bytes?-1:int(count.load()*100/plan.bytes));
                SDL_RenderPresent(w.r);
            }
            job.get();
            if(w.quit) return ImportResult::Closed;
            if(scanning) {
                scan=false;
                // Selecting a folder explicitly authorizes importing its verified packs.
                if(!plan.files.empty() && (!manual || !choice.empty())) {copying=true;continue;}
            } else {
                copying=false;
                if(!manual) return ImportResult::Done;
                returnAt=SDL_GetTicks()+1100;
            }
        }
        bool complete=plan.installed+plan.conflicts==9;
        if(!manual && complete) return ImportResult::Done;
        if(!w.frame()){if(w.quit) return ImportResult::Closed; continue;}
        if(w.quit) return ImportResult::Closed;
        if(returnAt || complete) {
            w.summary(returnAt?"Import complete":plan.conflicts?"Existing files kept":"All 9 packs verified",
                std::to_string(plan.installed+(returnAt?plan.files.size():0))+" of 9 packs verified in q3a/");
            w.progress(100);
            if((returnAt && SDL_GetTicks()>=returnAt) || w.action("Back",true)) return ImportResult::Done;
        } else {
            bool changed=false;
            if(!folderBox(w,plan.source,"Select Quake III Arena or baseq3",scroll,changed,128)) continue;
            if(w.quit) return ImportResult::Closed;
            if(changed) {choice=plan.source;scan=true;continue;}
            string list;
            for(int i:plan.files) list+=(list.empty()?"":" "s)+"pak"+std::to_string(i);
            w.summary("Quake III Arena packs","Needed for Q3A maps. This step can be skipped.");
            w.text(w.paneX(),184,list.empty()?"No matching original packs found":list,0xf0f0f0,13);
            w.text(w.paneX(),208,"Installed "+std::to_string(plan.installed)+"    Invalid "+
                std::to_string(plan.invalid)+"    Conflicts "+std::to_string(plan.conflicts),0xa3a3a3,13);
            if(!manual) {
                if(w.action("Skip",false,true)) return ImportResult::Skipped;
            } else {
                if(w.action("Back",false,list.empty())) return ImportResult::Done;
                if(!list.empty() && w.action("Import",true)) copying=true;
            }
        }
        SDL_RenderPresent(w.r);
    }
}

#include "browser_ui.inl"

Action home(const std::function<Status()>& poll,bool playable,Options& opts,
            const std::function<void()>& start,
            const std::function<void()>& recheck,
            const std::function<bool(Progress)>& install) {
    auto& w=screen();
    w.wizard=!playable;
    w.step=2;
    bool showImport=!hasStockPacks(opts.root);
    int errorScroll=0;
    Uint64 deadline=0;
    bool starting=false;
    bool installFailed=false;
    Status pending,installFailure;
    auto startInstall=[&](const Status& current)->std::optional<Action> {
        if(!install) return Action::Update;
        pending=current;
        bool restarted=false;
        try {
            bool complete=transfer([&](Progress progress){restarted=install(progress);},
                                   current.bytes,current,opts);
            if(!complete) {
                installFailed=true;
                installFailure=Status{"Update cancelled","No files were changed",true,false,
                    current.installed,current.available};
                return std::nullopt;
            }
            installFailed=false;
            if(restarted) {SDL_HideWindow(w.window); return Action::Quit;}
            // The outer loop reloads the installed version and starts the next check.
            return Action::Update;
        } catch(const CloseLauncher&) {
            SDL_HideWindow(w.window);
            return Action::Quit;
        } catch(const std::exception& e) {
            installFailed=true;
            installFailure=Status{current.fresh?"Installation failed":"Update failed",e.what(),true,false,
                current.installed,current.available};
            return std::nullopt;
        }
    };
    while(true) {
        auto status=installFailed?installFailure:poll();
        bool countdown=opts.automatic && status.update && !status.fresh && !status.error && !status.detail.empty();
        if(!countdown) deadline=0;
        else if(!deadline) deadline=SDL_GetTicks()+1000;
        auto now=SDL_GetTicks();
        int percent=deadline?int(100-std::min<Uint64>(1000,deadline>now?deadline-now:0)/10):0;
        if(!w.frame()){if(w.quit) return Action::Quit; continue;}
        if(w.quit) {SDL_HideWindow(w.window); return Action::Quit;}
        if(!playable && !status.error && status.update) {
            if(auto result=startInstall(status)) return *result;
            continue;
        }
        if(showImport) {
            int importW=w.measure("Import Q3A packs",13)+24;
            int importX=width-230-importW;
            bool over=w.hit(importX,10,importW,28);
            w.rect(importX,10,importW,28,8,over?0x2a2a2a:0x1a1a1a);
            w.text(importX+12,29,"Import Q3A packs",0xf0f0f0,13);
            if(over && w.click) {
                try {importOffer(opts.root,{},true);}
                catch(const std::exception& e){notify(e.what());}
                if(w.quit) {SDL_HideWindow(w.window); return Action::Quit;}
                showImport=!hasStockPacks(opts.root);
                deadline=0;
                continue;
            }
        }
        string title=countdown?"Updating in 1s":status.title;
        bool failed=status.error && !status.offline;
        if(failed) {
            w.text(w.paneX(),78,title,0xf0f0f0,20);
            w.lines(status.detail,118,4,errorScroll);
        } else {
            w.summary(title,status.detail,status.update?status.bytes:0);
            bool checking=status.detail.empty() && !status.error && !status.update;
            w.progress(checking?-1:countdown?percent:100);
            w.versions(status);
        }
        if(w.autoButton(opts)) deadline=0;
        if(w.quit) {SDL_HideWindow(w.window); return Action::Quit;}
        if(deadline && now>=deadline && status.update) {
            if(auto result=startInstall(status)) return *result;
            continue;
        }
        bool installing=status.fresh || !playable;
        if(status.update && (w.action(installing?"Install":"Update",installing) || (status.fresh && w.enter))) {
            if(auto result=startInstall(status)) return *result;
            continue;
        }
        if(status.error && w.action("Retry",false,!playable)) {
            errorScroll=0;
            if(installFailed) {
                installFailed=false;
                if(auto result=startInstall(pending)) return *result;
            } else if(recheck) recheck();
            continue;
        }
        if(playable && (w.action("Play",!(installing && status.update)) || (!status.fresh && w.enter))) starting=true;
        if(starting) {
            try { w.playSplash(width,height,start); }
            catch(const std::exception& e){starting=false;notify(e.what());continue;}
            SDL_HideWindow(w.window);
            return Action::Play;
        }
        SDL_RenderPresent(w.r);
    }
}

vector<string> pathLines(const string& path) {
    vector<string> lines;
    const char* start=path.c_str();
    while(*start) {
        const char* p=start;
        const char* separator=nullptr;
        for(int i=0;i<66 && *p;i++) {
            auto cp=SDL_StepUTF8(&p,nullptr);
            if(cp=='/' || cp=='\\') separator=p;
        }
        if(*p && separator && separator-start>8) p=separator;
        lines.emplace_back(start,p);
        start=p;
    }
    return lines;
}

bool confirmUpgrade(const fs::path& dest,const string& installed,const string& incoming) {
    auto& w=screen();
    auto label=[](const string& stamp) -> string {
        if(stamp.empty()) return "Legacy";
        return stamp.substr(0,4)+"-"+stamp.substr(4,2)+"-"+stamp.substr(6,2)+" "+
               stamp.substr(8,2)+":"+stamp.substr(10,2)+":"+stamp.substr(12,2);
    };
    int scroll=0;
    for(;;) {
        w.wizard=true;
        w.step=1;
        if(!w.frame()){if(w.quit) return false; continue;}
        if(w.quit || w.action("Cancel",false)) return false;
        w.summary("Update installed launcher?","The copy in the game folder will be replaced.");
        w.lines(dest.u8string(),128,2,scroll);
        w.text(w.paneX(),184,"Installed",0xa3a3a3,13);
        w.text(w.paneX()+120,184,label(installed),0xf0f0f0,13);
        w.text(w.paneX(),208,"New build",0xa3a3a3,13);
        w.text(w.paneX()+120,208,label(incoming),0xf0f0f0,13);
        if(w.action("OK",true) || w.enter) return true;
        SDL_RenderPresent(w.r);
    }
}

bool setupDialog(Options& opts) {
    auto& w=screen();
    w.wizard=true;
    w.step=0;
    int scroll=0;
    bool invalid=false;
    while(true) {
        if(!w.frame()){if(w.quit) return false; continue;}
        bool changed=false;
        w.summary("Install Launcher in this folder.","");
        if(!folderBox(w,opts.root,"Select your Quake Live or Quake Zero folder",scroll,changed,118)) continue;
        if(changed) {invalid=false;continue;}
        if(w.quit) return false;
        w.text(w.paneX(),184,invalid?"No Quake Live data found.":hasClient(opts.root)?"Client found":"Client and launcher will be installed",
            invalid?0xf0f0f0:0xa3a3a3,13);
        w.autoButton(opts,false);
        int y=228, x=w.paneX();
        w.text(x,y+21,"Renderer",0xa3a3a3,13);
        int selector=x+78, optionWidth=68;
        w.rect(selector,y,2*optionWidth+6,32,8,0x333333);
        w.rect(selector+1,y+1,2*optionWidth+4,30,7,0x161616);
        for(int i=0;i<2;i++) {
            int sx=selector+3+i*optionWidth;
            bool hover=w.hit(sx,y+3,optionWidth,26);
            if(hover && w.click) opts.vulkan=i!=0;
            bool selected=opts.vulkan==(i!=0);
            if(selected || hover) w.rect(sx,y+3,optionWidth,26,6,selected?0x2a2a2a:0x222222);
            string name=i?"Vulkan":"OpenGL";
            w.text(sx+(optionWidth-w.measure(name,13))/2,y+21,name,selected?0xf0f0f0:0xa3a3a3,13);
        }
        w.toggle(selector+2*optionWidth+20,y+4,"Desktop shortcut",opts.desktop);
        if(w.action("Cancel",false)) return false;
        if(w.action("Install",true) || w.enter) {
            if(hasGameData(opts.root)) return true;
            invalid=true;
        }
        SDL_RenderPresent(w.r);
    }
}

bool transfer(const std::function<void(Progress)>& task,size_t total,const Status& status,Options& opts) {
    auto& w=screen();
    w.wizard=true;
    w.step=2;
    std::atomic<size_t> count{0};
    std::atomic<bool> cancel{false},paused{false},commit{false};
    Uint64 last=SDL_GetTicks(),active=0;
    auto job=std::async(std::launch::async,[&]{
        task([&](size_t n){
            while(paused && !cancel) SDL_Delay(40);
            require(!cancel,"Download cancelled");
            if(!n) commit=true;
            count+=n;
        });
    });
    while(job.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) {
        size_t bytes=count;
        int pct=total?int(std::min(100.,100.*bytes/total)):100;
        bool installing=commit.load();
        auto now=SDL_GetTicks();
        if(!paused) active+=now-last;
        last=now;
        double rate=active?bytes*1000./active:0;
        if(!w.frame(!installing)){
            if(w.quit && !installing) cancel=true;
            continue;
        }
        w.summary(paused?"Paused":installing?"Installing":pct==100?"Verifying files":
            status.fresh?"Downloading":"Updating",status.detail.empty()?"Update files":status.detail);
        w.progress(pct,true);
        auto metric=[&](int x,Icon icon,const string& value,const string& label) {
            if(x!=w.paneX()) w.rect(x-16,168,1,40,0,0x333333);
            w.icon(icon,x+8,188,0xa3a3a3);
            w.text(x+24,180,label,0xa3a3a3,12);
            w.text(x+24,202,value,0xf0f0f0,13);
        };
        char remaining[48]="--:--";
        if(rate>0 && !paused && bytes<=total) {
            auto seconds=static_cast<unsigned long long>(std::ceil((total-bytes)/rate));
            SDL_snprintf(remaining,sizeof(remaining),"%02llu:%02llu",seconds/60,seconds%60);
        }
        metric(w.paneX(),Icon::Download,paused?"0 MB/s":mb(size_t(rate))+"/s","Speed");
        metric(w.paneX()+168,Icon::Disk,mb(bytes)+" / "+mb(total),"Size");
        metric(w.paneX()+336,Icon::Clock,remaining,"Remaining");
        if(!installing) {
            if(w.autoButton(opts)) paused=!opts.automatic;
            if(w.quit || w.action("Cancel",false)) cancel=true;
            if(w.action(paused?"Resume":"Pause",true)) paused=!paused;
        }
        SDL_RenderPresent(w.r);
    }
    try {job.get();}
    catch(...) {if(w.quit) throw CloseLauncher{}; if(cancel) return false; throw;}
    if(w.quit) throw CloseLauncher{};
    return true;
}
