// SPDX-License-Identifier: GPL-3.0-or-later
#include "../screen_keyboard.hpp"
#include <cassert>
#include <iostream>
#include <set>
using namespace kwriter;

static void check(int w,int h,int ui,int body,bool focus){
    const auto idle=keyboardLayout(w,h,ui,body,false,false,false,false,false,focus);
    const Rect c=idle.candidates;
    assert(c.x==0 && c.width==w && c.y==idle.bottom && c.height>=2*ui);
    const int lines=(idle.bottom-idle.top)/body;
    assert(lines>=2 && idle.top+lines*body<=c.y);
    for(bool symbols:{false,true})for(bool shift:{false,true})
    for(bool field:{false,true})for(bool composing:{false,true}){
        auto layout=keyboardLayout(w,h,ui,body,symbols,shift,true,field,composing,focus);
        assert(layout.top==idle.top && layout.bottom==idle.bottom && layout.candidates.height==c.height);
        assert(layout.hit(w/2,c.y+c.height-1).empty());
        std::set<std::string> ids;
        for(const auto& key:layout.keys){
            assert(ids.insert(key.id).second && !key.label.empty());
            Rect b=key.box;
            assert(!b.empty() && b.x>=0 && b.y>=c.y+c.height && b.x+b.width<=w && b.y+b.height<=h);
            assert(layout.hit(b.x+b.width/2,b.y+b.height/2)==key.id);
            assert(layout.hit(b.x,b.y)==key.id);
            assert(layout.hit(b.x+b.width,b.y)!=key.id && layout.hit(b.x,b.y+b.height)!=key.id);
            for(const auto& other:layout.keys){
                if(&key==&other)continue;
                Rect a=other.box;
                assert(a.x+a.width<=b.x || b.x+b.width<=a.x || a.y+a.height<=b.y || b.y+b.height<=a.y);
            }
        }
        for(auto id:{"Shift","Backspace","Symbols","Language",","," ",".","Enter","Menu","Scheme","Left","Right","Undo","Refresh","Hide"})
            assert(ids.count(id));
        if(!symbols)assert(ids.count(";"));
        assert(ids.count("Escape")==unsigned(field||composing));
        if(!symbols)for(char letter:std::string("abcdefghijklmnopqrstuvwxyz"))assert(ids.count(std::string(1,letter)));
        if(symbols && !shift)for(char ch:std::string("1234567890;?/'\"()[]-*#_`!:+"))assert(ids.count(std::string(1,ch)));
    }
}

int main(){
    auto portrait=keyboardLayout(600,800,28,40,false,false,false,false,false,false);
    assert(portrait.top==44 && portrait.bottom==432 && portrait.candidates.height==84);
    assert(portrait.hit(30,546)=="q" && portrait.hit(60,546)=="w");
    assert(portrait.hit(555,666)=="Backspace" && portrait.hit(345,726)==" " && portrait.hit(540,778)=="Hide");
    assert(portrait.hit(150,778)=="Scheme" && portrait.hit(240,778)=="Left");
    assert(portrait.hit(488,778)=="Refresh");
    auto landscape=keyboardLayout(800,600,28,40,false,false,false,false,false,false);
    assert(landscape.top==36 && landscape.bottom==304 && landscape.candidates.height==64);
    assert(landscape.keys.front().box.height==48 && landscape.keys.back().box.height==40);
    for(int width:{600,1072,1272})for(int rotation=0;rotation<4;++rotation){
        const int height=width==600?800:width==1272?1696:1448;
        for(int px:{28,42,64})for(bool focus:{false,true})
            check(rotation%2?height:width,rotation%2?width:height,width==600?28:44,px*3/2,focus);
    }
    std::cout<<"screen_keyboard: 1152 layout and hit test cases passed\n";
}
