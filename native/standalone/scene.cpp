// SPDX-License-Identifier: GPL-3.0-or-later
#include "scene.hpp"
#include <map>
#include <sstream>
namespace kwriter {
bool Element::operator==(const Element& o)const{return icon==o.icon&&keyPx==o.keyPx&&corner==o.corner&&id==o.id&&text==o.text&&fg==o.fg&&bg==o.bg&&border==o.border&&bold==o.bold&&bodyFont==o.bodyFont&&italic==o.italic&&strike==o.strike&&exactAdvance==o.exactAdvance&&box.x==o.box.x&&box.y==o.box.y&&box.width==o.box.width&&box.height==o.box.height;}
// Shared monochrome scanlines for the preview and framebuffer. Use 45-degree
// diagonals so both sides stay symmetric at low resolutions.
std::vector<Rect> keyIconSpans(KeyIcon icon,Rect key){
    std::vector<Rect> spans;
    if(icon==KeyIcon::None)return spans;
    const int r=std::max(3,std::min(key.height/6,key.width/5));
    const int t=std::max(1,(r+3)/6);
    const int cx=key.x+key.width/2,cy=key.y+key.height/2;
    auto run=[&](int x,int y,int width,int height=1){
        spans.push_back({cx+x,cy+y,width,height});
    };
    if(icon==KeyIcon::Backspace){
        const int edge=r*8/5;
        run(-edge+r,-r,2*edge-r,t);
        run(-edge+r,r-t+1,2*edge-r,t);
        run(edge-t,-r,t,2*r+1);
        const int stroke=(t*14+5)/10;
        for(int y=-r;y<=r;++y){
            run(-edge+std::abs(y),y,stroke);
            if(std::abs(y)<=r/2){
                run(r/2-y-stroke/2,y,stroke);
                run(r/2+y-stroke/2,y,stroke);
            }
        }
    }else{
        const int edge=r*7/5,shaft=std::max(2,(r+2)/4);
        const int bend=r/3,tip=r*2/3;
        run(edge-shaft,-r,shaft,r+bend);
        run(-edge+shaft,bend-shaft/2,2*edge-shaft,shaft);
        for(int y=-tip;y<=tip;++y)run(-edge+std::abs(y),bend+y,(shaft*14+5)/10);
    }
    return spans;
}
bool intersects(Rect a,Rect b){return !a.empty()&&!b.empty()&&a.x<b.x+b.width&&b.x<a.x+a.width&&a.y<b.y+b.height&&b.y<a.y+a.height;}
bool joinableDamage(Rect a,Rect b){
    if(a.empty()||b.empty())return false;
    const bool vertical=a.x==b.x&&a.width==b.width&&(a.y+a.height==b.y||b.y+b.height==a.y);
    const bool horizontal=a.y==b.y&&a.height==b.height&&(a.x+a.width==b.x||b.x+b.width==a.x);
    return intersects(a,b)||vertical||horizontal;
}
static bool mergeDamage(std::vector<Rect>& dirty){
    bool merged=false;
    for(size_t i=0;i<dirty.size();++i)for(size_t j=i+1;j<dirty.size();){
        if(joinableDamage(dirty[i],dirty[j])){
            dirty[i]=unite(dirty[i],dirty[j]);
            dirty.erase(dirty.begin()+j);
            merged=true;
        }else ++j;
    }
    return merged;
}
std::vector<Rect> frameDamage(const Scene& before,const Scene& after,Rect screen,const ElementDamage& modified){
    // Static keyboard rows form a long identical suffix on most keystrokes.
    size_t a=before.size(),b=after.size();
    while(a&&b&&before[a-1]==after[b-1]){--a;--b;}
    std::map<std::string,const Element*> old;
    for(size_t i=0;i<a;++i)old[before[i].id]=&before[i];
    std::vector<Rect> dirty;
    for(size_t i=0;i<b;++i){
        const auto& e=after[i];
        auto previous=old.find(e.id);
        if(previous==old.end())dirty.push_back(clamp(e.box,screen));
        else{
            if(!(e==*previous->second))dirty.push_back(clamp(modified(*previous->second,e),screen));
            old.erase(previous);
        }
    }
    for(const auto& entry:old)dirty.push_back(clamp(entry.second->box,screen));
    while(mergeDamage(dirty)){}
    return dirty;
}
void closeDamage(std::vector<Rect>& dirty,const Scene& scene,Rect screen){
    // Draw complete elements into the framebuffer in painter order.
    // The physical refresh only needs to cover the original changed regions.
    bool changed=true;
    while(changed){
        changed=false;
        for(auto& d:dirty)for(const auto& e:scene)if(intersects(d,e.box)){
            const auto u=clamp(unite(d,e.box),screen);
            if(u.x!=d.x||u.y!=d.y||u.width!=d.width||u.height!=d.height){d=u;changed=true;}
        }
        changed=mergeDamage(dirty)||changed;
    }
}
namespace {std::string xml(std::string s){std::string out;for(char c:s){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='"')out+="&quot;";else out+=c;}return out;}}
std::string svgPreview(const Scene& s,int w,int h,int interfacePx,int bodyPx){
    std::ostringstream o;o<<"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\""<<w<<"\" height=\""<<h<<"\" viewBox=\"0 0 "<<w<<' '<<h<<"\"><rect width=\""<<w<<"\" height=\""<<h<<"\" fill=\"white\"/>";
    for(const auto& e:s){const int px=e.keyPx?e.keyPx:e.bodyFont?bodyPx:interfacePx;o<<"<rect data-id=\""<<xml(e.id)<<"\" x=\""<<e.box.x<<"\" y=\""<<e.box.y<<"\" width=\""<<e.box.width<<"\" height=\""<<e.box.height<<"\" fill=\"rgb("<<e.bg<<','<<e.bg<<','<<e.bg<<")\""<<(e.border?" stroke=\"black\"":"")<<"/>";
        if(e.icon!=KeyIcon::None)for(auto r:keyIconSpans(e.icon,e.box))
            o<<"<rect x=\""<<r.x<<"\" y=\""<<r.y<<"\" width=\""<<r.width<<"\" height=\""<<r.height<<"\" fill=\"rgb(0,0,0)\"/>";
        const int x=e.box.x+(e.corner?e.box.width:e.keyPx?e.box.width/2:0);
        const int y=e.box.y+(e.corner?e.box.height-px/8:e.keyPx?e.box.height/2+px*3/10:px);
        if(!e.text.empty())o<<"<text "<<(e.corner?"text-anchor='end' ":e.keyPx?"text-anchor='middle' ":"")<<"x=\""<<x<<"\" y=\""<<y<<"\" font-family=\"sans-serif\" font-size=\""<<px<<"\""<<(e.bold?" font-weight=\"bold\"":"")<<(e.italic?" font-style=\"italic\"":"")<<(e.strike?" text-decoration=\"line-through\"":"")<<" fill=\"rgb("<<e.fg<<','<<e.fg<<','<<e.fg<<")\">"<<xml(e.text)<<"</text>";
    }o<<"</svg>";return o.str();
}
}
