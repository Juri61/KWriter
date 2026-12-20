// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace kwriter {
// Read cumulative kernel counters only when an existing CSV row is due.
// Missing/reset series have no delta until two valid readings are available.
class PowerProbe {
    using Value=std::optional<uint64_t>;
    using Counters=std::map<std::string,uint64_t>;
    std::string root,freq,table;
    struct Source { std::string path,radio; };
    std::vector<Source> sources;
    std::vector<std::string> idle;
    std::map<std::string,Counters> previous;
    static Value number(const std::string& s){
        if(s.empty()||s.size()>20)return {};
        uint64_t v=0;
        for(char c:s){
            if(c<'0'||c>'9'||v>(UINT64_MAX-unsigned(c-'0'))/10)return {};
            v=v*10+unsigned(c-'0');
        }
        return v;
    }
    static std::string token(const std::string& path){
        std::ifstream f(path);
        std::string s;f>>s;return s;
    }
    static std::string radio(std::string s){
        for(char& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));
        auto has=[&](const char* word){return s.find(word)!=std::string::npos;};
        const bool wifi=has("wlan")||has("wifi")||has("wi-fi")||has("brcmf")||has("ath6kl")||has("wmt_wlan");
        const bool bt=has("bluetooth")||has("bt_host")||has("bthost")||has("btwake")||
            has("bt_wake")||has("btif")||has("hci_uart")||has("btusb")||has("bt_eint")||has("bt_irq")||s=="hci0"||has(" hci0")||s=="bt";
        return wifi==bt?"":wifi?"wifi":"bt";
    }
    static void field(std::ostream& out,Value value){
        out<<',';if(value)out<<*value;
    }
    // Do not report spikes when a device is removed, added or reset.
    Value delta(const std::string& key,const Counters& now){
        auto& old=previous[key];
        bool ok=!now.empty()&&now.size()==old.size();
        uint64_t sum=0;
        for(const auto& pair:now){
            auto it=old.find(pair.first);
            if(it==old.end()||it->second>pair.second){ok=false;break;}
            sum+=pair.second-it->second;
        }
        old=now;
        return ok?Value(sum):Value{};
    }
    void discover(){
        const auto cpu=root+"/sys/devices/system/cpu/";
        for(auto path:{cpu+"cpu0/cpufreq/",cpu+"cpufreq/policy0/"}){
            if(std::ifstream(path+"scaling_cur_freq")||std::ifstream(path+"stats/time_in_state")){freq=path;break;}
        }
        for(int i=0;i<16;++i){
            auto dir=cpu+"cpu0/cpuidle/state"+std::to_string(i)+"/";
            if(!std::ifstream(dir+"time"))break;
            idle.push_back(dir);
        }
        for(auto name:{"/sys/kernel/debug/wakeup_sources","/sys/kernel/wakeup_sources"}){
            std::ifstream f(root+name);std::string line;
            if(std::getline(f,line)&&line.find("event_count")!=std::string::npos){table=root+name;break;}
        }
        if(table.empty()){
            std::error_code ec;
            std::filesystem::directory_iterator it(root+"/sys/class/wakeup",ec),end;
            for(;!ec&&it!=end;it.increment(ec)){
                auto path=it->path().string()+"/";
                auto kind=radio(token(path+"name"));
                if(!kind.empty())sources.push_back({path,kind});
            }
        }
    }
    void processor(std::ostream& out){
        field(out,freq.empty()?Value{}:number(token(freq+"scaling_cur_freq")));
        Counters times;
        if(!freq.empty()){
            std::ifstream in(freq+"stats/time_in_state");
            uint64_t khz,ticks;
            while(in>>khz>>ticks)times[std::to_string(khz)]=ticks;
        }
        auto& old=previous["freq"];
        uint64_t weighted=0;
        for(auto& pair:times){
            auto it=old.find(pair.first);
            if(it!=old.end()&&pair.second>=it->second)
                weighted+=*number(pair.first)*(pair.second-it->second);
        }
        auto ticks=delta("freq",times);
        field(out,ticks&&*ticks?Value(weighted/ *ticks):Value{});
        out<<',';
        bool sep=false;
        for(size_t i=0;i<idle.size();++i){
            auto us=number(token(idle[i]+"time")),entries=number(token(idle[i]+"usage"));
            auto id=std::to_string(i);
            auto elapsed=delta("idle"+id,us?Counters{{id,*us}}:Counters{});
            auto count=delta("usage"+id,entries?Counters{{id,*entries}}:Counters{});
            if(!elapsed&&!count)continue;
            if(sep)out<<';';
            sep=true;
            out<<id<<':';if(elapsed)out<<*elapsed;
            out<<':';if(count)out<<*count;
        }
    }
    void wireless(std::ostream& out){
        std::map<std::string,Counters> values;
        if(!table.empty()){
            std::ifstream file(table);
            std::string line,word;
            std::getline(file,line);
            std::istringstream header(line);
            std::vector<std::string> names;
            while(header>>word)names.push_back(word);
            while(std::getline(file,line)){
                std::istringstream row(line);
                std::string id;row>>id;
                auto kind=radio(id);
                if(kind.empty())continue;
                for(size_t i=1;i<names.size()&&row>>word;++i){
                    auto val=number(word);
                    if(!val)continue;
                    if(names[i]=="event_count")values[kind+"Events"][id]+=*val;
                    if(names[i]=="wakeup_count")values[kind+"Wake"][id]+=*val;
                }
            }
        }else for(auto& src:sources){
            if(auto v=number(token(src.path+"event_count")))values[src.radio+"Events"][src.path]=*v;
            if(auto v=number(token(src.path+"wakeup_count")))values[src.radio+"Wake"][src.path]=*v;
        }
        std::ifstream irq(root+"/proc/interrupts");
        std::string line,word;
        while(std::getline(irq,line)){
            auto kind=radio(line);
            if(kind.empty())continue;
            std::istringstream row(line);
            std::string id;row>>id;
            while(row>>word){
                auto val=number(word);if(!val)break;
                values[kind+"IRQ"][id]+=*val;
            }
        }
        for(std::string kind:{"wifi","bt"})for(auto suffix:{"Events","Wake","IRQ"}){
            auto key=kind+suffix;
            field(out,delta(key,values[key]));
        }
        std::ifstream net(root+"/proc/net/dev");
        while(std::getline(net,line)){
            auto colon=line.find(':');if(colon==std::string::npos)continue;
            std::istringstream device(line.substr(0,colon));device>>word;
            if(word.rfind("wlan",0)&&word.rfind("wlp",0)&&word.rfind("mlan",0))continue;
            std::istringstream counters(line.substr(colon+1));
            uint64_t rx,tx,skip;
            if(!(counters>>rx))continue;
            for(int i=0;i<7;++i)counters>>skip;
            if(counters>>tx){values["rx"][word]=rx;values["tx"][word]=tx;}
        }
        for(auto key:{"rx","tx"})field(out,delta(key,values[key]));
    }
public:
    static constexpr const char* columns=",cpu0_khz,cpu0_avg_khz,cpu0_idle_state_us_entries,wifi_events,wifi_wakeup_count,wifi_irqs,bt_events,bt_wakeup_count,bt_irqs,wifi_rx_bytes,wifi_tx_bytes,probe_us";
    void append(std::ostream& out,bool first,const std::string& base=""){
        const auto start=std::chrono::steady_clock::now();
        if(first){*this=PowerProbe{};root=base;discover();}
        processor(out);
        wireless(out);
        out<<','<<std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
    }
};
}
