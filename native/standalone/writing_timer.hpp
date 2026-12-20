// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <chrono>
#include <optional>

namespace kwriter {
class WritingTimer {
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    Clock::duration completed{};
    std::optional<Time> start;
    Time until{};
public:
    void input(Time now){
        if(start&&now>=until)pause(now);
        if(!start)start=now;
        until=now+std::chrono::minutes(3);
    }
    Clock::duration elapsed(Time now)const{
        return completed+(start?std::min(now,until)-*start:Clock::duration::zero());
    }
    void pause(Time now){
        completed=elapsed(now);
        start.reset();
    }
    Time deadline()const{return start?until:Time::max();}
    static Time saveAt(Time lastInput,Time dirtySince){
        return std::min(lastInput+std::chrono::seconds(3),dirtySince+std::chrono::seconds(30));
    }
};
}
