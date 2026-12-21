// SPDX-License-Identifier: GPL-3.0-or-later
#include "../input_source.hpp"
#include <cassert>
#include <iostream>
using namespace kw;
int main(){
    InputState s;
    assert(s.update(false,true)&&s.source==InputSource::Screen&&s.panelVisible);
    s.panelVisible=false;
    for(int seconds:{1,16,300}){
        assert(s.deadline()>InputState::Clock::now()+std::chrono::seconds(seconds));
        assert(!s.update(false,true)&&!s.panelVisible);
    }
    for(int i=0;i<100;++i){
        assert(s.update(true,true)&&!s.panelVisible);
        assert(!s.update(true,false)&&s.source==InputSource::Physical);
        assert(s.update(false,true)&&s.panelVisible);
    }
    assert(s.update(false,false)&&s.source==InputSource::NoInput&&!s.panelVisible);
    const auto start=s.lostAt;
    for(int seconds:{0,1,3,10,15}){
        assert(!s.update(false,false));
        assert(s.deadline()==start+std::chrono::seconds(seconds));
        ++s.attempts;
    }
    assert(s.update(true,false));
    assert(matchesKeyboard("","A","/dev/input/event5"));
    assert(!matchesKeyboard("B","A","/dev/input/event5"));
    assert(matchesKeyboard("/dev/input/event5","A","/dev/input/event5"));
    std::cout<<"input_source: 100 reconnect cycles and 3 idle checks passed\n";
}
