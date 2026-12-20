#include "../input_evdev.hpp"
#include <cassert>
#include "../writing_timer.hpp"
#include <iostream>
using namespace kw;
int main() {
    using namespace std::chrono;
    kwriter::WritingTimer timer;
    const auto start=steady_clock::time_point{};
    timer.input(start);
    timer.input(start+seconds(179));
    assert(timer.elapsed(start+seconds(500))==seconds(359));
    timer.input(start+seconds(600));
    timer.pause(start+seconds(605));
    assert(timer.elapsed(start+seconds(700))==seconds(364));
    assert(timer.saveAt(start,start)==start+seconds(3));
    assert(timer.saveAt(start+seconds(29),start)==start+seconds(30));
    assert(std::string(oasisPage(104,0))=="PageDown");
    assert(std::string(oasisPage(109,0))=="PageUp");
    assert(std::string(oasisPage(104,2))=="PageUp");
    assert(std::string(oasisPage(109,3))=="PageDown");
    assert(!oasisPage(116,0));
    KeyDecoder d;
    assert(d.feed(1,214,1)[0].text=="?");
    for(unsigned shift:{42U,54U}){
        d.feed(1,shift,1);
        assert(d.feed(1,53,1)[0].text=="?");
        assert(d.feed(1,98,1)[0].text=="?");
        d.feed(1,shift,0);
    }
    assert(d.feed(1,83,1)[0].key=="Delete");
    d.feed(1,69,1);
    assert(d.feed(1,83,1)[0].key!="Delete");
    d.reset();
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
    for(unsigned code:{53U,98U,14U}){
        d.reset();
        std::vector<KeyEvent> keys;
        d.report(1,code,1,123,keys);
        assert(keys.empty());
        d.report(1,54,1,124,keys);
        d.report(0,0,0,125,keys);
        assert(keys[0].shift&&keys[0].reordered&&keys[0].timeUs==123);
        if(code!=14)assert(keys[0].text=="?");
    }
    d.reset();
    std::vector<KeyEvent> batch;
    d.report(1,53,1,1,batch);d.report(0,0,0,1,batch);
    d.report(1,14,1,2,batch);d.report(1,464,1,2,batch);d.report(0,0,0,2,batch);
    assert(batch[0].text=="/"&&batch[1].key=="Delete");
    d.report(1,14,1,3,batch);d.report(0,3,0,3,batch);d.report(0,0,0,3,batch);
    assert(batch.size()==2);
    std::cout<<"input decoder tests passed\n";
}
