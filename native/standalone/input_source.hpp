// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string_view>
namespace kw {
enum class InputSource { Physical, Screen, NoInput };
struct InputState {
    InputSource source=InputSource::NoInput;
    bool panelVisible=false;
    // Only successfully acquired devices count. Duplicate notifications preserve manual collapse.
    bool update(bool keyboard,bool touch){
        auto next=keyboard?InputSource::Physical:touch?InputSource::Screen:InputSource::NoInput;
        if(next==source)return false;
        source=next;
        panelVisible=source==InputSource::Screen;
        return true;
    }
};
inline bool matchesKeyboard(std::string_view selector,std::string_view name,std::string_view path){
    return selector.empty()||selector==name||selector==path;
}
}
