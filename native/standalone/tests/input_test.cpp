#include "../input_evdev.hpp"
#include <cassert>
#include <iostream>
using namespace kw;
int main() {
    KeyDecoder d;
    assert(d.feed(1,30,1)[0].text=="a");
    assert(!d.feed(1,30,0)[0].pressed);
    d.feed(1,42,1);
    assert(d.feed(1,2,1)[0].text=="!");
    assert(d.feed(1,43,1)[0].text=="|");
    assert(d.feed(1,30,2)[0].repeat);
    d.feed(1,58,1);
    assert(d.feed(1,30,1)[0].text=="a");
    d.feed(1,42,0);
    assert(d.feed(1,30,1)[0].text=="A");
    d.feed(1,29,1);
    for (unsigned code : {31U,16U,19U}) {
        auto e=d.feed(1,code,1)[0]; assert(e.ctrl && e.text.empty());
    }
    d.feed(0,3,0); // Lost events: all modifiers discarded, skip to next frame.
    assert(d.feed(1,30,1).empty());
    d.feed(0,0,0);
    auto e=d.feed(1,30,1)[0]; assert(!e.ctrl && !e.shift && e.text=="a");
    assert(d.feed(1,105,1)[0].key=="Left");
    assert(d.feed(1,116,1)[0].key=="Power");
    assert(d.feed(1,14,1)[0].key=="Backspace");
    assert(d.feed(1,111,1)[0].key=="Delete");
    assert(d.feed(1,464,1).empty());
    assert(d.feed(1,14,1)[0].key=="Delete");
    assert(d.feed(1,14,2)[0].key=="Delete");
    d.feed(1,464,0);
    assert(d.feed(1,14,1)[0].key=="Backspace");
    d.feed(1,464,1);
    d.reset();
    assert(d.feed(1,14,1)[0].key=="Backspace");
    d.feed(1,42,1);
    auto dash=d.feed(1,12,1)[0];
    assert(dash.key=="-"&&dash.text=="_"&&dash.shift);
    assert(d.feed(3,0,1).empty());
    std::cout<<"input decoder tests passed\n";
}
