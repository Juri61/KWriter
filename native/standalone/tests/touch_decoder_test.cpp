// SPDX-License-Identifier: GPL-3.0-or-later
#include "../touch_decoder.hpp"
#include <cassert>
#include <iostream>
using namespace kw;

int main(){
    TouchDecoder decoder;
    TouchBatch batch;
    long long t=0;
    auto event=[&](int type,int code,int value){
        decoder.feed(type,code,value,t+=1000,batch);
    };
    auto sync=[&]{event(0,0,0);};
    auto down=[&](int slot,int x){
        event(3,47,slot);event(3,57,slot+40);
        event(3,53,x);event(3,54,500);sync();
    };
    auto up=[&](int slot){event(3,47,slot);event(3,57,-1);sync();};
    auto tap=[&](int x){down(2,x);up(2);};
    tap(100);tap(200);tap(300);
    assert(batch.gestures.size()==3);
    for(int i=0;i<3;++i)assert(batch.gestures[i].start.x==(i+1)/10.);
    assert(batch.gestures[0].startUs==2000&&batch.gestures[0].releaseUs==8000);
    assert(batch.gestures[0].heldMs==6);
    auto split=batch.gestures;
    for(int i=3;i<1000;i++){
        event(3,57,i);
        sync(); // unchanged axes are omitted by evdev
        batch={};
        up(2);
        assert(batch.gestures.size()==1&&batch.gestures.front().start.x==.3);
        split.push_back(batch.gestures.front());
    }
    batch={};
    decoder=TouchDecoder();
    t=0;
    tap(100);tap(200);tap(300);
    for(int i=3;i<1000;i++){event(3,57,i);sync();up(2);}
    assert(batch.gestures.size()==1000);
    for(int i=0;i<1000;i++){
        const auto& a=batch.gestures[i];
        const auto& b=split[i];
        assert(a.start.x==b.start.x&&a.start.y==b.start.y&&a.end.x==b.end.x&&a.end.y==b.end.y);
        assert(a.startUs==b.startUs&&a.releaseUs==b.releaseUs);
    }
    batch={};
    down(0,100);event(3,53,400);sync();event(3,53,90);sync();up(0);
    const auto& g=batch.gestures.at(0);
    assert(g.moved&&g.min.x==.09&&g.max.x==.4&&g.end.x==.09);
    batch={};
    down(1,100);down(0,200);up(1);down(2,300);up(0);up(2);
    assert(batch.gestures.empty()&&batch.cancelled==1);
    down(0,100);event(0,3,0);event(3,57,-1);sync();
    down(2,300);up(2);up(0);
    assert(batch.gestures.empty()&&batch.cancelled==2);
    tap(100);down(0,500);decoder.disconnect(batch);
    assert(batch.disconnected&&batch.gestures.size()==1&&batch.cancelled==3);
    batch={};
    up(0);
    assert(batch.gestures.empty());
    decoder=TouchDecoder(false,0,1000,0,1000);
    event(1,330,1);event(3,0,100);event(3,1,800);sync();
    event(1,330,0);sync();
    assert(batch.gestures.size()==1&&batch.gestures.front().start.y==.8);
    // Kindle Touch uses a 12-bit coordinate range on its 600 x 800 panel.
    batch={};
    decoder=TouchDecoder(false,0,4095,0,4095);
    event(1,330,1);event(3,0,4095);event(3,1,2048);sync();
    event(1,330,0);sync();
    assert(batch.gestures.size()==1);
    const auto point=batch.gestures.front().start;
    assert(point.x==1.0&&point.y>.499&&point.y<.501);
    std::cout<<"touch decoder: 1000 taps and cancellation tests passed\n";
}
