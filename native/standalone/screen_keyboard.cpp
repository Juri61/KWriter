// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen_keyboard.hpp"
#include <algorithm>
#include "locale_ui.hpp"

namespace kwriter {
std::string KeyboardLayout::hit(int x,int y) const {
    for(const auto& key:keys){
        const Rect b=key.box;
        if(x>=b.x && x<b.x+b.width && y>=b.y && y<b.y+b.height)return key.id;
    }
    return {};
}

KeyboardLayout keyboardLayout(int w,int h,int ui,int body,bool symbols,bool shift,
                              bool english,bool field,bool composing,bool focus){
    KeyboardLayout layout;
    const bool portrait=h>=w;
    const int side=std::min(w,h);
    const auto scaled=[side](int px){return (px*side+300)/600;};
    layout.top=focus?0:std::max(ui,scaled(portrait?44:36));
    const int tools=std::max(ui,scaled(portrait?44:40));
    const int dock=std::max(2*ui+4,std::min(scaled(portrait?84:64),std::max(84,scaled(64))));
    const int available=h-layout.top-dock-tools-2*body;
    const int row=std::max(ui,std::min(scaled(portrait?60:48),available/4));
    layout.bottom=h-tools-4*row-dock;
    layout.candidates={0,layout.bottom,w,dock};

    // Round shared boundaries once per position, including on odd-width screens.
    int y=layout.bottom+dock;
    auto add=[&](std::string id,std::string label,int left,int right,int units,int height){
        const int x=w*left/units;
        layout.keys.push_back({id,label,{x,y,w*right/units-x,height}});
    };
    auto letters=[&](std::string_view chars){
        int start=10-int(chars.size());
        for(char ch:chars){
            const char shown=shift && !symbols && ch>='a' && ch<='z'?char(ch-'a'+'A'):ch;
            add(std::string(1,ch),std::string(1,shown),start,start+2,20,row);
            start+=2;
        }
        y+=row;
    };
    letters(symbols?"1234567890":"qwertyuiop");
    letters(symbols?(shift?"{}<>\\|~^=&":";?/'\"()[]-"):"asdfghjkl;");
    add("Shift",symbols?(shift?"123":"#+="):(shift?"ABC":"↑"),0,3,20,row);
    add("Backspace",tr("退格","Del"),17,20,20,row);
    letters(symbols?(shift?"@$%*#_+":"*#_`!:+"):"zxcvbnm");
    add("Symbols",symbols?"ABC":"123",0,2,20,row);
    add("Language",english?tr("英","EN"):tr("中","ZH"),2,4,20,row);
    add(",",english?",":"，",4,6,20,row);
    add(" ",tr("空格","Space"),6,14,20,row);
    add(".",english?".":"。",14,16,20,row);
    add("Enter",field?tr("确认","OK"):tr("换行","Enter"),16,20,20,row);
    y+=row;
    const bool cancel=field||composing;
    constexpr int count=24;
    add("Menu",field?tr("返回","Back"):tr("菜单","Menu"),0,3,count,tools);
    add("Scheme",tr("输入法","IME"),3,8,count,tools);
    add("Left","←",8,10,count,tools);
    add("Right","→",10,12,count,tools);
    add("Undo",tr("撤销","Undo"),12,15,count,tools);
    add(cancel?"Escape":"Library",cancel?tr("取消","Esc"):tr("文稿","Files"),15,18,count,tools);
    add("Refresh",tr("刷新","Refresh"),18,21,count,tools);
    add("Hide",tr("收起","Hide"),21,count,count,tools);
    return layout;
}
}
