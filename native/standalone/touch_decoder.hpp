// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace kw {
struct TouchPoint { double x=0,y=0; };
struct TouchGesture {
    TouchPoint start,end;
    bool moved=false;
    long long heldMs=0;
    TouchPoint min=start,max=start;
    long long startUs=0,releaseUs=0;
};
struct TouchBatch {
    std::vector<TouchGesture> gestures;
    bool disconnected=false;
    unsigned cancelled=0;
};

// Linux event numbers, kept independent of Linux headers for host replay.
class TouchDecoder {
    struct Contact {TouchPoint point; bool active=false;};
public:
    static constexpr int capacity=64;
    TouchDecoder(bool slots=true,int x0=0,int x1=1000,int y0=0,int y1=1000)
        :slots_(slots),x0_(x0),x1_(x1),y0_(y0),y1_(y1){}
    // Seed cached axes (evdev suppresses unchanged values). A finger already
    // down at attach or resync must lift before it can generate a gesture.
    void seed(int slot,int x,int y,bool active){
        slot_=slot;
        contacts_[slot]={{scale(x,x0_,x1_),scale(y,y0_,y1_)},active};
        if(active){++count_;blocked_=true;}
    }
    void select(int slot){slot_=slot;}
    void feed(int type,int code,int value,long long us,TouchBatch& batch){
        if(type==0&&code==3){ // SYN_DROPPED
            cancel(batch);
            dropping_=true;
            return;
        }
        if(type==0&&code==0){
            if(dropping_){dropping_=false;return;}
            report(us,batch);
            return;
        }
        if(dropping_)return;
        if(type==3&&code==47&&slots_){
            if(value<0||value>=capacity){cancel(batch);return;}
            slot_=value;
            return;
        }
        auto& c=contacts_[slot_];
        if(type==3&&code==(slots_?53:0))c.point.x=scale(value,x0_,x1_);
        if(type==3&&code==(slots_?54:1))c.point.y=scale(value,y0_,y1_);
        // A type A driver with legacy axes reports one SYN_MT_REPORT per finger.
        if(!slots_&&type==0&&code==2&&++reports_>1)cancel(batch);
        if(!slots_&&type==1&&value&&(code==333||code==334||code==335||code==328))cancel(batch);
        if(!(slots_?(type==3&&code==57):(type==1&&code==330)))return;
        if(slots_?value>=0:value!=0){
            if(c.active&&!slots_)return;
            if(owner_>=0)cancel(batch);
            if(!c.active)++count_;
            c.active=true;
            if(!blocked_){
                owner_=slot_;
                gesture_={};
                gesture_.startUs=us;
                started_=false;
            }
        }else if(c.active){
            c.active=false;
            --count_;
        }
    }
    void disconnect(TouchBatch& batch){
        if(owner_>=0)cancel(batch);
        batch.disconnected=true;
        *this=TouchDecoder(slots_,x0_,x1_,y0_,y1_);
    }
private:
    static double scale(int n,int low,int high){
        return std::clamp((double(n)-low)/(double(high)-low),0.,1.);
    }
    void cancel(TouchBatch& batch){
        if(!blocked_)++batch.cancelled;
        blocked_=true;
        owner_=-1;
    }
    void report(long long us,TouchBatch& batch){
        reports_=0;
        if(blocked_){blocked_=count_!=0;return;}
        if(owner_<0)return;
        auto p=contacts_[owner_].point;
        auto& g=gesture_;
        if(!started_){g.min=g.max=g.start=p;started_=true;}
        g.min={std::min(g.min.x,p.x),std::min(g.min.y,p.y)};
        g.max={std::max(g.max.x,p.x),std::max(g.max.y,p.y)};
        g.end=p;
        g.moved=g.moved||std::abs(p.x-g.start.x)>.045||std::abs(p.y-g.start.y)>.045;
        if(!count_){
            g.releaseUs=us;
            g.heldMs=std::max(0LL,us-g.startUs)/1000;
            batch.gestures.push_back(g);
            owner_=-1;
        }
    }
    bool slots_;
    int x0_,x1_,y0_,y1_;
    std::array<Contact,capacity> contacts_{};
    int slot_=0,count_=0,owner_=-1,reports_=0;
    bool started_=false,blocked_=false,dropping_=false;
    TouchGesture gesture_{};
};
}
