#include "locale_ui.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "power_probe.hpp"
#include "fbink_backend.h"
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

namespace kwriter {
struct TimingBins {
    uint64_t bins[32]{},maximum=0;
    void add(uint64_t us){
        unsigned i=0;
        while(i<31&&(1ULL<<i)<us)++i;
        ++bins[i];maximum=std::max(maximum,us);
    }
    static void append(std::ostream& out,const uint64_t* data,uint64_t max){
        uint64_t total=0;
        for(int i=0;i<32;++i)total+=data[i];
        out<<','<<total;
        for(unsigned pct:{50,95}){
            out<<',';
            uint64_t sum=0;
            for(int i=0;total&&i<32;++i){
                sum+=data[i];
                if(sum*100>=total*pct){out<<std::min(max,uint64_t(1)<<i);break;}
            }
        }
        out<<',';
        if(total)out<<max;
    }
};
struct PowerCounters {
    uint64_t reordered=0,slash=0,question=0,del=0,back=0,decimal=0,modifiedSpecial=0;
    TimingBins interval,queue,dispatch,touch;
    uint64_t touchKeys=0,cancelled=0,candidateTaps=0,keyboardPixels=0;
    kw_fbink_timing timing{};
    uint64_t idlePixels=0,idleCount=0,partial=0,panelBudget=0,partialPixels=0,settles=0;
    uint64_t keys=0,wakes=0,updates=0,pixels=0,panelPixels=0,scrollPixels=0,quality=0,clean=0;
    uint64_t saves=0,bytes=0,saveUs=0,imeUs=0,drawUs=0;
    uint64_t merged=0,opens=0,edits=0,closes=0,driverUs=0,waitUs=0;
    uint64_t calls[5]{},area[5]{},hist[24]{},maxUs=0;
    void wave(int mode,int w,int h){++calls[mode];area[mode]+=uint64_t(w)*h;}
    uint64_t percentile(unsigned pct)const{
        uint64_t sum=0;
        for(unsigned i=0;i<24;++i){
            sum+=hist[i];
            if(sum*100>=keys*pct)return std::min(maxUs,uint64_t(1)<<i);
        }
        return maxUs;
    }
};
struct KeySpan {
    using Clock=std::chrono::steady_clock;
    PowerCounters* c;
    Clock::time_point start{};
    explicit KeySpan(PowerCounters* p):c(p){if(c)start=Clock::now();}
    ~KeySpan(){
        if(!c)return;
        uint64_t us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
        unsigned bin=0;
        while(bin<23&&(1ULL<<bin)<us)++bin;
        ++c->hist[bin];++c->keys;c->maxUs=std::max(c->maxUs,us);
    }
};
class PowerLog {
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    PowerProbe probe;
    int fd=-1;
    Time next=Time::max(),start{},last{};
    uint64_t previousCpu=0,previousBusy=0,previousTotal=0;
    bool error=false;
    static uint64_t cpu(){
        rusage r{};
        if(getrusage(RUSAGE_SELF,&r))return 0;
        return (uint64_t(r.ru_utime.tv_sec)+r.ru_stime.tv_sec)*1000000+r.ru_utime.tv_usec+r.ru_stime.tv_usec;
    }
    void systemLoad(std::ostream& out){
        std::ifstream stat("/proc/stat");
        std::string label;
        uint64_t user,nice,kernel,idle,wait,irq,soft;
        if(stat>>label>>user>>nice>>kernel>>idle>>wait>>irq>>soft&&label=="cpu"){
            const auto busy=user+nice+kernel+irq+soft,total=busy+idle+wait;
            if(previousTotal&&total>previousTotal&&busy>=previousBusy)
                out<<100.0*(busy-previousBusy)/(total-previousTotal);
            previousBusy=busy;previousTotal=total;
        }
    }
    std::optional<long long> previousCharge;
    std::optional<long long> sensors(std::ostream& out,const std::filesystem::path& capacity){
        std::optional<long long> charge;
        for(const char* name:{"status","current_now","voltage_now","charge_now"}){
            out<<',';
            if(capacity.empty())continue;
            std::ifstream file(capacity.parent_path()/name);
            if(name[0]=='s'){
                std::string value;
                if(std::getline(file,value)&&(value=="Charging"||value=="Discharging"||
                   value=="Full"||value=="Not charging"||value=="Unknown"))out<<value;
            }else{
                long long value;
                if(file>>value){out<<value;if(std::string_view(name)=="charge_now")charge=value;}
            }
        }
        return charge;
    }
    void finish(){
        if(fd>=0&&::close(fd))error=true;
        fd=-1;next=Time::max();
    }
public:
    PowerCounters counters;
    int source=0;
    int policy=1;bool fixed=false;
    PowerLog()=default;
    PowerLog(const PowerLog&)=delete;
    PowerLog& operator=(const PowerLog&)=delete;
    ~PowerLog(){finish();}
    bool active()const{return fd>=0;}
    Time deadline()const{return next;}
    const char* label()const{return error?kwriter::tr("记录失败 D","Log failed D"):active()?kwriter::tr("停止记录 D","Stop log D"):kwriter::tr("耗电诊断 D","Power log D");}
    void begin(const std::string& preferences){
        if(active())return;
        error=true;
        if(preferences.empty())return;
        const auto dir=std::filesystem::path(preferences).parent_path();
        std::tm local{};
        auto date=std::time(nullptr);
        char stamp[32]{};
        if(!localtime_r(&date,&local)||!std::strftime(stamp,sizeof(stamp),"power-%Y%m%d-%H%M%S",&local))return;
        for(int i=0;i<100;++i){
            auto path=dir/(std::string(stamp)+"-"+std::to_string(i)+".csv");
            fd=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
            if(fd>=0||errno!=EEXIST)break;
        }
        if(fd<0)return;
        error=false;
        counters={};previousTotal=previousBusy=0;
        last=start=Clock::now();previousCpu=cpu();
        next=start;
    }
    // Interval counters, except elapsed time, battery snapshots and screen area.
    void sample(Time now,std::optional<int> percent,const std::filesystem::path& capacity,
                uint64_t area,int input,bool stop=false,std::optional<int> full={},bool design=false){
        if(!active()||(!stop&&now<next))return;
        const bool first=next==start;
        const auto used=cpu();
        const auto& c=counters;
        std::ostringstream row;
        if(first)row<<"event,elapsed_ms,interval_ms,battery_pct,status,current_now,voltage_now,charge_now,system_cpu_pct,app_cpu_us,keys,poll_returns,refreshes,pixels,screen_area,candidate_pixels,scroll_pixels,quality,clean,saves,saved_bytes,save_us,ime_us,draw_us,input_mode,reference_uah,reference_source"<<PowerProbe::columns
           <<",refresh_policy,fixed_row,merged_frames,panel_open,panel_update,panel_close,driver_us,submission_wait_us,paint_us,key_p50_us,key_p95_us,key_max_us,auto_count,auto_pixels,du_count,du_pixels,gc16_count,gc16_pixels,flash_count,flash_pixels,gl16_count,gl16_pixels,net_uah_per_1000_keys,interval_samples,interval_p50_us,interval_p95_us,interval_max_us,queue_samples,queue_p50_us,queue_p95_us,queue_max_us,key_to_request_samples,key_to_request_p50_us,key_to_request_p95_us,key_to_request_max_us,wait_samples,wait_p50_us,wait_p95_us,wait_max_us,wait_over_100ms,wait_over_200ms,deferred_waits,wait_errors,wave_fallbacks,idle_pixels,idle_count,panel_partial_count,panel_partial_pixels,panel_full_equivalent_pixels,panel_settles,auto_driver_us,auto_accepted,du_driver_us,du_accepted,gc16_driver_us,gc16_accepted,flash_driver_us,flash_accepted,gl16_driver_us,gl16_accepted,modifier_reordered,slash_keys,question_decoded,delete_decoded,backspace_decoded,keypad_decimal,modified_special,input_source,touch_keys,touch_cancelled,candidate_taps,keyboard_pixels,touch_to_request_samples,touch_to_request_p50_us,touch_to_request_p95_us,touch_to_request_max_us\n";
        auto ms=[](Clock::duration d){return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();};
        row<<(first?"start":stop?"stop":"sample")<<','<<ms(now-start)<<','<<ms(now-last)<<',';
        if(percent)row<<*percent;
        auto charge=sensors(row,capacity);
        row<<',';systemLoad(row);
        row<<','<<(used>=previousCpu?used-previousCpu:0)<<','<<c.keys<<','<<c.wakes
           <<','<<c.updates<<','<<c.pixels<<','<<area<<','<<c.panelPixels<<','<<c.scrollPixels
           <<','<<c.quality<<','<<c.clean<<','<<c.saves<<','<<c.bytes<<','<<c.saveUs
           <<','<<c.imeUs<<','<<c.drawUs<<','<<input<<',';
        if(full)row<<*full<<','<<(design?"charge_full_design":"charge_full");
        else row<<',';
        probe.append(row,first);
        row<<','<<policy<<','<<fixed<<','<<c.merged<<','<<c.opens<<','<<c.edits<<','<<c.closes
           <<','<<c.driverUs<<','<<c.waitUs<<','<<(c.drawUs-std::min(c.drawUs,c.driverUs))
           <<','<<c.percentile(50)<<','<<c.percentile(95)<<','<<c.maxUs;
        for(int i=0;i<5;++i)row<<','<<c.calls[i]<<','<<c.area[i];
        row<<',';
        if(!first&&charge&&previousCharge&&c.keys)row<<(double(*previousCharge)-double(*charge))*1000/c.keys;
        for(auto t:{&c.interval,&c.queue,&c.dispatch})TimingBins::append(row,t->bins,t->maximum);
        const auto& t=c.timing;
        TimingBins::append(row,t.waits,t.maximum_us);
        row<<','<<t.over100<<','<<t.over200<<','<<t.deferred<<','<<t.wait_errors<<','<<t.fallback
           <<','<<c.idlePixels<<','<<c.idleCount<<','<<c.partial<<','<<c.partialPixels<<','<<c.panelBudget<<','<<c.settles;
        for(int i=0;i<5;++i)row<<','<<t.wave_ns[i]/1000<<','<<t.wave_count[i];
        row<<','<<c.reordered<<','<<c.slash<<','<<c.question<<','<<c.del<<','<<c.back<<','<<c.decimal<<','<<c.modifiedSpecial;
        row<<','<<source<<','<<c.touchKeys<<','<<c.cancelled<<','<<c.candidateTaps<<','<<c.keyboardPixels;
        TimingBins::append(row,c.touch.bins,c.touch.maximum);
        previousCharge=charge;
        row<<'\n';
        const auto data=row.str();
        size_t pos=0;
        while(pos<data.size()){
            const auto n=::write(fd,data.data()+pos,data.size()-pos);
            if(n<0&&errno==EINTR)continue;
            if(n<=0){error=true;finish();return;}
            pos+=size_t(n);
        }
        previousCpu=used;last=now;next=now+std::chrono::minutes(1);
        counters={};
        if(stop)finish();
    }
};
class PowerSpan {
    using Clock=std::chrono::steady_clock;
    uint64_t* dest;
    Clock::time_point from{};
public:
    explicit PowerSpan(uint64_t* counter):dest(counter){if(dest)from=Clock::now();}
    ~PowerSpan(){if(dest)*dest+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-from).count();}
};
}
