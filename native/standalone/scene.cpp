// SPDX-License-Identifier: GPL-3.0-or-later
#include "scene.hpp"
#include <map>
#include <sstream>
namespace kwriter {
bool Element::operator==(const Element& o)const{return id==o.id&&text==o.text&&fg==o.fg&&bg==o.bg&&border==o.border&&bold==o.bold&&bodyFont==o.bodyFont&&italic==o.italic&&strike==o.strike&&exactAdvance==o.exactAdvance&&box.x==o.box.x&&box.y==o.box.y&&box.width==o.box.width&&box.height==o.box.height;}
bool intersects(Rect a,Rect b){return !a.empty()&&!b.empty()&&a.x<b.x+b.width&&b.x<a.x+a.width&&a.y<b.y+b.height&&b.y<a.y+a.height;}
bool joinableDamage(Rect a,Rect b){
    if(a.empty()||b.empty())return false;
    const bool vertical=a.x==b.x&&a.width==b.width&&(a.y+a.height==b.y||b.y+b.height==a.y);
    const bool horizontal=a.y==b.y&&a.height==b.height&&(a.x+a.width==b.x||b.x+b.width==a.x);
    return intersects(a,b)||vertical||horizontal;
}
std::vector<Rect> frameDamage(const Scene& before,const Scene& after,Rect screen){
    std::map<std::string,Element> old,next;for(const auto& e:before)old[e.id]=e;for(const auto& e:after)next[e.id]=e;
    std::vector<Rect> dirty;
    for(const auto& e:before){auto f=next.find(e.id);if(f==next.end()||!(e==f->second))dirty.push_back(e.box);}
    for(const auto& e:after){auto f=old.find(e.id);if(f==old.end()||!(e==f->second))dirty.push_back(e.box);}
    // FBInk draws whole text rectangles. Close damage over intersecting nodes
    // before drawing, so repainting a body row never erases an unchanged pane
    // outside the submitted refresh rectangle. Keep disjoint status/body bands.
    bool changed=true;while(changed){changed=false;
        for(auto& d:dirty){for(const auto& e:after)if(intersects(d,e.box)){
            auto u=clamp(unite(d,e.box),screen);
            if(u.x!=d.x||u.y!=d.y||u.width!=d.width||u.height!=d.height){d=u;changed=true;}
        }}
        for(size_t i=0;i<dirty.size();++i)for(size_t j=i+1;j<dirty.size();){
            if(joinableDamage(dirty[i],dirty[j])){dirty[i]=unite(dirty[i],dirty[j]);dirty.erase(dirty.begin()+j);changed=true;}else ++j;
        }
    }
    for(auto& d:dirty)d=clamp(d,screen);
    return dirty;
}
namespace {std::string xml(std::string s){std::string out;for(char c:s){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='"')out+="&quot;";else out+=c;}return out;}}
std::string svgPreview(const Scene& s,int w,int h,int interfacePx,int bodyPx){
    std::ostringstream o;o<<"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\""<<w<<"\" height=\""<<h<<"\" viewBox=\"0 0 "<<w<<' '<<h<<"\"><rect width=\"100%\" height=\"100%\" fill=\"white\"/>";
    for(const auto& e:s){const int px=e.bodyFont?bodyPx:interfacePx;o<<"<rect x=\""<<e.box.x<<"\" y=\""<<e.box.y<<"\" width=\""<<e.box.width<<"\" height=\""<<e.box.height<<"\" fill=\"rgb("<<e.bg<<','<<e.bg<<','<<e.bg<<")\""<<(e.border?" stroke=\"black\"":"")<<"/>";
        if(!e.text.empty())o<<"<text x=\""<<e.box.x<<"\" y=\""<<e.box.y+px<<"\" font-family=\"sans-serif\" font-size=\""<<px<<"\""<<(e.bold?" font-weight=\"bold\"":"")<<(e.italic?" font-style=\"italic\"":"")<<(e.strike?" text-decoration=\"line-through\"":"")<<" fill=\"rgb("<<e.fg<<','<<e.fg<<','<<e.fg<<")\">"<<xml(e.text)<<"</text>";
    }o<<"</svg>";return o.str();
}
}
