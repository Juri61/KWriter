// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string_view>
#include <chrono>
namespace kw {
enum class InputSource { Physical, Screen, NoInput };
struct InputState {
    InputSource source=InputSource::NoInput;
    bool panelVisible=false;
    using Clock=std::chrono::steady_clock;
    Clock::time_point lostAt=Clock::time_point::max();
    unsigned attempts=0;
    Clock::time_point deadline()const{
        static constexpr unsigned delays[]={0,1,3,10,15};
        return source==InputSource::NoInput&&lostAt!=Clock::time_point::max()&&attempts<5?
            lostAt+std::chrono::seconds(delays[attempts]):Clock::time_point::max();
    }
    // Only successfully acquired devices count. Duplicate notifications preserve manual collapse.
    bool update(bool keyboard,bool touch,Clock::time_point now=Clock::now()){
        auto next=keyboard?InputSource::Physical:touch?InputSource::Screen:InputSource::NoInput;
        if(next==source)return false;
        source=next;
        lostAt=source==InputSource::NoInput?now:Clock::time_point::max();
        attempts=0;
        panelVisible=source==InputSource::Screen;
        return true;
    }
};
inline bool matchesKeyboard(std::string_view selector,std::string_view name,std::string_view path){
    return selector.empty()||selector==name||selector==path;
}
}
