// SPDX-License-Identifier: GPL-3.0-or-later
#include "../lan_export.hpp"
#include <cassert>
#include <vector>

int main(){
    using namespace kwriter;
    using namespace std::chrono;
    LanExport service;
    std::vector<pollfd> descriptors;
    service.appendPoll(descriptors);
    assert(descriptors.empty());
    assert(service.start("正文",true,seconds(5)));
    assert(service.url().find("http://127.0.0.1:")==0);
    service.appendPoll(descriptors);
    assert(descriptors.size()==1);
    assert(service.tick(LanExport::Clock::now()+seconds(6)));
    assert(!service.active()&&service.url().empty());
    descriptors.clear();
    service.appendPoll(descriptors);
    assert(descriptors.empty()&&service.next()==LanExport::Clock::time_point::max());
}
