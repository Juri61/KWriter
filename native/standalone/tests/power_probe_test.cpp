#include "../power_probe.hpp"
#include <cassert>
#include <cstdlib>
#include <iostream>
using namespace kwriter;
int main(int argc,char** argv){
    assert(argc==2);
    std::string base=argv[1];
    auto put=[&](std::string path,std::string text){
        std::filesystem::create_directories(std::filesystem::path(base+path).parent_path());
        std::ofstream(base+path)<<text;
    };
    PowerProbe p;
    auto read=[&](bool first){
        std::ostringstream out;p.append(out,first,base);
        auto line=out.str();
        assert(std::count(line.begin(),line.end(),',')==12);
        return line.substr(0,line.rfind(','));
    };
    assert(read(true)==std::string(11,','));
    std::string cpu="/sys/devices/system/cpu/cpu0/",idle=cpu+"cpuidle/state0/";
    auto sample=[&](int a){
        auto s=std::to_string(a);
        put(cpu+"cpufreq/scaling_cur_freq","600000");
        put(cpu+"cpufreq/stats/time_in_state","600000 "+s+"\n1200000 "+s+"\n");
        put(idle+"time",s+"000");put(idle+"usage",s);
        put("/sys/kernel/debug/wakeup_sources","name active_count event_count wakeup_count\nwlan0 0 "+s+" 5\nbt_host_wake 0 3 "+s+"\n");
        put("/proc/interrupts"," CPU0 CPU1\n7: "+s+" "+s+" wlan\n8: 4 3 BT_HOST_WAKE\n9: 33 8 sdhci0\n");
        put("/proc/net/dev","wlan0: "+s+" 1 2 3 4 5 6 7 "+s+"0\n");
    };
    sample(5);
    auto blank=",600000"+std::string(10,',');
    assert(read(true)==blank);
    sample(7);
    assert(read(false)==",600000,900000,0:2000:2,2,0,4,0,2,0,2,20");
    sample(2);
    assert(read(false)==",600000,,,,0,,0,,0,,");
    assert(read(true)==blank);
    std::filesystem::remove(base+"/sys/kernel/debug/wakeup_sources");
    std::string path="/sys/class/wakeup/wakeup3/";
    put(path+"name","bt_host_wake");put(path+"event_count","42");
    read(true);put(path+"event_count","45");
    assert(read(false)==",600000,,0:0:0,,,0,3,,0,0,0");

    std::cout<<"Power probe snapshots, missing sources and resets PASS\n";
}
