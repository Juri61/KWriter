#include "kanji.hpp"
#include "locale_ui.hpp"
#include "input_source.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.hpp"
#include "scene.hpp"
#include <tuple>
#include "screen_keyboard.hpp"
#include "rime_client.hpp"
#include "document_store.hpp"
#include "input_evdev.hpp"
#include "touch_evdev.hpp"
#include "lan_export.hpp"
#include "writing_history.hpp"
#include "writing_timer.hpp"
#include "power_log.hpp"
#include "third_party/qrcodegen/qrcodegen.hpp"
#include "fbink_backend.h"
#include <algorithm>
#include <set>
#include <array>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <ctime>
namespace {
using namespace kwriter;using Clock=std::chrono::steady_clock;
int signalWrite=-1;volatile sig_atomic_t signalled=0;
void stopped(int value){signalled=value;if(signalWrite>=0){const char c='x';(void)::write(signalWrite,&c,1);}}
enum class CountMode { Words, Characters, WithPunctuation };
constexpr const char* countModes[]={"words","characters","with-punctuation"};

CountMode readCountMode(const std::string& path){
    std::ifstream input(path);
    std::string value;
    if(std::getline(input,value)){
        for(int i=0;i<3;++i)if(value==countModes[i])return static_cast<CountMode>(i);
    }
    return CountMode::Words;
}

std::optional<int> batteryPercent(std::istream& input){
    int value;
    if(!(input>>value)||value<0||value>100)return std::nullopt;
    input>>std::ws;
    return input.eof()?std::optional<int>{value}:std::nullopt;
}

class Battery {
public:
    explicit Battery(bool useSystem):useSystem_(useSystem){
        if(const char* fallback=std::getenv("KWRITER_START_BATTERY")){
            std::istringstream input(fallback);
            if(auto value=batteryPercent(input))observe(*value);
        }
    }
    void sample(Clock::time_point now,bool force=false){
        if(!useSystem_||(!force&&now<nextSample_))return;
        nextSample_=now+std::chrono::seconds(30);
        if(!capacity_.empty()&&read())return;
        for(const char* path:{"/sys/class/power_supply/bd71827_bat/capacity","/sys/class/power_supply/battery/capacity",
                             "/sys/devices/system/wario_battery/wario_battery0/battery_capacity",
                             "/sys/devices/system/yoshi_battery/yoshi_battery0/battery_capacity"}){
            capacity_=path;
            if(read())return;
        }
        std::error_code error;
        const std::filesystem::directory_iterator end;
        for(std::filesystem::directory_iterator it("/sys/class/power_supply",error);!error&&it!=end;it.increment(error)){
            std::ifstream type(it->path()/"type");
            std::string name;
            if(std::getline(type,name)&&name=="Battery"){
                capacity_=it->path()/"capacity";
                if(read())return;
            }
        }
        capacity_.clear();
        if(query_>0||access("/usr/bin/lipc-get-prop",X_OK)!=0)return;
        int stream[2];
        if(pipe(stream)!=0)return;
        if(fcntl(stream[0],F_SETFL,O_NONBLOCK)<0){close(stream[0]);close(stream[1]);return;}
        query_=fork();
        if(query_==0){
            close(stream[0]);
            dup2(stream[1],STDOUT_FILENO);
            close(stream[1]);
            execl("/usr/bin/lipc-get-prop","lipc-get-prop","com.lab126.powerd","battLevel",static_cast<char*>(nullptr));
            _exit(127);
        }
        close(stream[1]);
        if(query_<0){close(stream[0]);return;}
        stream_=stream[0];
        queryDeadline_=now+std::chrono::seconds(2);
    }
    ~Battery(){stopQuery();}
    Clock::time_point deadline()const{return queryDeadline_;}
    bool collect(Clock::time_point now){
        if(query_<=0)return false;
        int state=0;
        const auto done=waitpid(query_,&state,WNOHANG);
        if(done==0){
            if(now>=queryDeadline_)stopQuery();
            return false;
        }
        if(done<0&&errno==EINTR)return false;
        const auto previous=level_;
        if(done>0&&WIFEXITED(state)&&WEXITSTATUS(state)==0){
            char value[32]{};
            if(::read(stream_,value,sizeof(value)-1)>0){
                std::istringstream input(value);
                if(auto percent=batteryPercent(input))observe(*percent);
            }
        }
        query_=-1;
        closeStream();
        return level_!=previous;
    }
    std::optional<int> level()const{return level_;}
    std::optional<int> recent()const{
        if(useSystem_&&Clock::now()-observed_>std::chrono::seconds(65))return {};
        return level_;
    }
    const std::filesystem::path& capacityPath()const{return capacity_;}
    std::optional<int> fullCharge()const{return fullCharge_;}
    bool designCapacity()const{return design_;}
    std::string chargeSummary(bool compact=false)const{
        if(!startCharge_||!charge_)return {};
        const auto diff=static_cast<long long>(*charge_)-*startCharge_;
        const auto mah=(std::abs(diff)+500)/1000;
        const std::string sign=diff<0?"−":diff>0?"+":"";
        std::string label=mah?std::string(diff<0?tr("净减约 ","Net loss ~"):tr("净增约 ","Net gain ~"))+std::to_string(mah)+" mAh":tr("净变化不足 1 mAh","Change under 1 mAh");
        if(fullCharge_&&*fullCharge_>0&&std::max(*charge_,*startCharge_)<=*fullCharge_){
            const auto tenths=(std::abs(diff)*1000+*fullCharge_/2)/ *fullCharge_;
            const auto pct=std::to_string(tenths/10)+"."+std::to_string(tenths%10)+"%";
            if(compact)return (design_?"≈":"")+sign+pct;
            label+=std::string(design_?tr(" · 设计值约 "," · Rated ~"):" · ")+pct;
        }
        if(compact)return sign+std::to_string(mah)+"mAh";
        return label;
    }
    std::string headerPower()const{
        auto net=chargeSummary(true);
        if(!net.empty())return net;
        return level_?std::to_string(*level_)+"%":"";
    }
    std::string summary(bool compact=false)const{
        if(auto net=chargeSummary(compact);!net.empty()){
            const auto minutes=std::chrono::duration_cast<std::chrono::minutes>(Clock::now()-chargeSince_).count();
            return tr("本次 ","Session ")+std::to_string(minutes)+tr(" 分钟  "," min  ")+net;
        }
        if(!level_)return tr("本次电量暂无数据","Battery unavailable");
        auto minutes=std::chrono::duration_cast<std::chrono::minutes>(Clock::now()-firstSample_).count();
        const auto delta=*level_-initial_;
        const auto time=tr("本次 ","Session ")+std::to_string(minutes)+tr(" 分钟  "," min  ");
        const auto change=std::string(delta>0?tr("升","up "):delta<0?tr("降","down "):tr("变化 ","change "))+std::to_string(std::abs(delta))+tr(" 个百分点"," points");
        if(compact)return time+tr("电量","Battery ")+change;
        return time+tr("电量 ","Battery ")+std::to_string(initial_)+"% → "+std::to_string(*level_)+"%  "+change;
    }
#ifdef KWRITER_HEADLESS
    void simulateFull(int value){design_=value<0;fullCharge_=std::abs(value);}
    void simulate(int value){observe(value);}
    void simulateCharge(int value){observeCharge(value);}
#endif
private:
    Clock::time_point firstSample_{},observed_{};
    int initial_=0;
    std::optional<int> startCharge_,charge_,fullCharge_;
    std::filesystem::path chargeSource_;
    Clock::time_point chargeSince_{};
    bool design_=false;
    void observeCharge(int value){
        if(value<0){charge_.reset();return;}
        if(!startCharge_||chargeSource_!=capacity_){
            chargeSource_=capacity_;startCharge_=value;fullCharge_.reset();
            chargeSince_=Clock::now();design_=false;
            if(!capacity_.empty())for(bool design:{false,true}){
                std::ifstream full(capacity_.parent_path()/(design?"charge_full_design":"charge_full"));
                int uAh;
                if(full>>uAh&&uAh>0&&uAh>=value){
                    fullCharge_=uAh;design_=design;break;
                }
            }
        }
        charge_=value;
    }
    void observe(int value){
        if(!level_){initial_=value;firstSample_=Clock::now();}
        observed_=Clock::now();level_=value;
    }
    void closeStream(){
        if(stream_>=0)close(stream_);
        stream_=-1;
        queryDeadline_=Clock::time_point::max();
    }
    void stopQuery(){
        if(query_>0){kill(query_,SIGKILL);while(waitpid(query_,nullptr,0)<0&&errno==EINTR){}query_=-1;}
        closeStream();
    }
    pid_t query_=-1;
    int stream_=-1;
    Clock::time_point queryDeadline_=Clock::time_point::max();
    bool read(){
        std::ifstream input(capacity_);
        auto value=batteryPercent(input);
        charge_.reset();
        if(value){
            observe(*value);
            // Same battery and cadence as capacity. No polling timer of its own.
            std::ifstream remaining(capacity_.parent_path()/"charge_now");
            int uAh;
            if(remaining>>uAh)observeCharge(uAh);
        }
        return value.has_value();
    }
    bool useSystem_;
    Clock::time_point nextSample_=Clock::time_point::min();
    std::filesystem::path capacity_;
    std::optional<int> level_;
};

constexpr std::array<int,3> interfaceFontSizes{28,34,40};

struct Options {
    std::string root=".",file="/mnt/us/KWriterNative/documents/native-test.md",keyboard,font,alternate,shared,user,preview,replay,settings,library,preferences;
    int fontPx=42,width=1072,height=1448,percent=50,typography=0,interfaceSize=0;
    bool explicitFontSize=false;
    bool compact()const{return std::min(width,height)==600&&std::max(width,height)==800;}
    void applyDisplayDefaults(){if(compact()&&!explicitFontSize)fontPx=28;}
    int interfacePx()const{
        static constexpr std::array<int,3> small{20,24,28};
        return (compact()?small:interfaceFontSizes)[size_t(interfaceSize)];
    }
    InputScheme scheme=InputScheme::Full;
    int refresh=1;
    bool fixed=false;
    const char* policyName()const{return refresh==0?tr("清晰优先","Clear"):refresh==1?tr("自适应","Adaptive"):tr("极速实验","Fast (beta)");}
    bool english=false,headless=false,focus=false,recover=false,typewriter=false,distraction=false;
};
constexpr std::array<const char*,3> systemChineseFonts{
    "/usr/java/lib/fonts/STHeitiMedium.ttf",
    "/usr/java/lib/fonts/STSongMedium.ttf",
    "/usr/java/lib/fonts/CJK.ttf",
};
std::vector<std::string> kindleFonts(const Options& o,bool ui=false){
    std::vector<std::string> found;
    auto add=[&](const std::string& path){
        if(!access(path.c_str(),R_OK)&&std::find(found.begin(),found.end(),path)==found.end())found.push_back(path);
    };
    if(!ui){add(o.root+"/font.ttf");add(o.root+"/fallback.ttf");}
    for(const auto* path:systemChineseFonts)add(path);
    if(ui)add(o.root+"/font.ttf");
    std::vector<std::string> installed;
    std::error_code error;
    const std::filesystem::directory_iterator end;
    for(std::filesystem::directory_iterator it("/mnt/us/fonts",error);!error&&it!=end;it.increment(error)){
        auto ext=it->path().extension().string();
        std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return char(std::tolower(c));});
        std::error_code itemError;
        if((ext==".ttf"||ext==".otf")&&it->is_regular_file(itemError))installed.push_back(it->path().string());
    }
    std::sort(installed.begin(),installed.end());
    for(const auto& path:installed)add(path);
    return found;
}
Options options(int argc,char** argv){
    Options o;for(int i=1;i<argc;i++){
        std::string key=argv[i];
        if(key=="--headless")o.headless=true;else if(key=="--line-focus")o.focus=true;else if(key=="--typewriter")o.typewriter=true;else if(key=="--recover")o.recover=true;
        else if(key=="--probe"){std::cout<<"KWriter Native 0.4.0 internal | independent evdev / FBInk / Rime | no device execution verified\n";std::exit(0);}
        else if(key=="--check-display"){
#ifdef KWRITER_HEADLESS
            std::cerr<<"Display check requires the Kindle build\n";
            std::exit(1);
#else
            char report[256]{};
            const int result=kw_fbink_check_display(report,sizeof(report));
            std::cout<<report<<'\n';
            std::exit(result<0?1:0);
#endif
        }
        else if(key=="--check-touch")std::exit(kw::Touchscreen::probe()?0:2);
        else if(key=="--list-keyboards"){for(const auto& k:kw::Keyboard::enumerate())std::cout<<k.path<<"\t"<<k.name<<'\n';std::exit(0);}
        else {if(++i>=argc)throw std::runtime_error("missing option value");std::string v=argv[i];
            if(key=="--root")o.root=v;else if(key=="--file")o.file=v;else if(key=="--keyboard")o.keyboard=v;else if(key=="--font")o.font=v;
            else if(key=="--rime-shared")o.shared=v;else if(key=="--rime-user")o.user=v;else if(key=="--preview")o.preview=v;else if(key=="--replay")o.replay=v;
            else if(key=="--font-px"){o.fontPx=std::stoi(v);o.explicitFontSize=true;}else if(key=="--width")o.width=std::stoi(v);else if(key=="--height")o.height=std::stoi(v);
            else if(key=="--preferences")o.preferences=v;else if(key=="--count-setting")o.settings=v;else if(key=="--library")o.library=v;
            else if(key=="--position")o.percent=std::stoi(v);else throw std::runtime_error("unknown option: "+key);
        }
    }
    englishUI=deviceEnglish(o.headless);
    o.english=englishUI;
    if(!o.preferences.empty()){
        int policy,fixed;
        std::ifstream prefs(o.preferences+".display");
        if(prefs>>policy>>fixed&&policy>=0&&policy<=2&&(fixed==0||fixed==1)){
            int revision=0;
            prefs>>revision;
            o.refresh=policy==2&&revision!=330?1:policy;o.fixed=fixed==1;
        }
        std::ifstream preferences(o.preferences);
        int mergeFont,mergePosition,mergeTypewriter,mergeLineFocus,mergeDistraction,mergeScheme;
        if(preferences>>mergeFont>>mergePosition>>mergeTypewriter>>mergeLineFocus>>mergeDistraction>>mergeScheme){
            if(mergeFont>=20&&mergeFont<=64){o.fontPx=mergeFont;o.explicitFontSize=true;}
            if(mergePosition>=0&&mergePosition<=100)o.percent=mergePosition;
            o.typewriter=mergeTypewriter==1;
            o.focus=mergeLineFocus==1;
            o.distraction=mergeDistraction==1;
            o.english=mergeScheme==2;
            int profile;
            if(preferences>>profile&&profile>=0&&profile<=2)o.typography=profile;
            int lastChinese;
            if(o.english&&preferences>>lastChinese)mergeScheme=lastChinese;
            std::string key;
            int size;
            if(preferences>>key>>size&&key=="ui"&&size>=0&&size<int(interfaceFontSizes.size()))o.interfaceSize=size;
            if(mergeScheme==int(InputScheme::Sogou)||mergeScheme==int(InputScheme::Flypy)||
               mergeScheme==int(InputScheme::Natural)||mergeScheme==int(InputScheme::Wubi86)||mergeScheme==int(InputScheme::Wubi98)||mergeScheme==int(InputScheme::Japanese))
                o.scheme=static_cast<InputScheme>(mergeScheme);
        }
    }
    if(o.shared.empty())o.shared=o.root+"/rime/shared";
    if(o.user.empty())o.user="/mnt/us/KWriterNative/state/rime";
    if(!o.preferences.empty()){
        std::ifstream choice(o.preferences+".font");
        std::string path;
        if(std::getline(choice,path)&&!path.empty()&&!access(path.c_str(),R_OK))o.font=path;
        if(std::getline(choice,path)&&!path.empty()&&!access(path.c_str(),R_OK))o.alternate=path;
    }
    if(o.fontPx<16||o.fontPx>64||o.percent<0||o.percent>100||o.width<320||o.height<std::max(320,64+4*((o.fontPx*14+9)/10)))throw std::runtime_error("font, position or screen range invalid");

    return o;
}
class Display {
public:
    PowerLog power;
    explicit Display(Options& o):o_(o){
#ifndef KWRITER_TEST_FBINK
        if(o.headless){o.applyDisplayDefaults();return;}
#endif
#ifdef KWRITER_HEADLESS
        throw std::runtime_error("host build supports --headless only");
#else
        auto fonts=kindleFonts(o,true);
        if(!o.font.empty())fonts.push_back(o.font);
        const auto chosen=o.font;
        char error[512]{};
        for(const auto& path:fonts){
            fb_=kw_fbink_open(path.c_str(),unsigned(o.interfacePx()),error,sizeof(error));
            if(fb_){o.font=path;break;}
            std::cerr<<"Font rejected: "<<path<<": "<<error<<'\n';
        }
        if(!fb_)throw std::runtime_error(*error?error:"Chinese TTF/OTF required in Kindle fonts folder");
        for(const auto* path:systemChineseFonts){
            if(o.font!=path&&!access(path,R_OK))kw_fbink_add_fallback_font(fb_,path);
        }
        const auto fallback=o.root+"/fallback.ttf";
        if(o.font!=fallback&&!access(fallback.c_str(),R_OK))kw_fbink_add_fallback_font(fb_,fallback.c_str());
        o.width=int(kw_fbink_width(fb_));o.height=int(kw_fbink_height(fb_));
        o.applyDisplayDefaults();
        kw_fbink_set_interface_size(fb_,unsigned(o.interfacePx()));
        kw_fbink_set_font_size(fb_,unsigned(o.fontPx));
        if(!chosen.empty()&&chosen!=o.font){
            if(!setFont(chosen))std::cerr<<"Body font rejected: "<<chosen<<'\n';
        }else if(chosen.empty()&&!access((o.root+"/font.ttf").c_str(),R_OK))setFont(o.root+"/font.ttf");
        if(!o.alternate.empty()&&!setAlternate(o.alternate))o.alternate.clear();
        if(o.height<64+4*((o.fontPx*14+9)/10)){
            kw_fbink_close(fb_);fb_=nullptr;
            throw std::runtime_error("screen is too short for the selected font");
        }
#endif
    }
    ~Display(){
#ifndef KWRITER_HEADLESS
        if(fb_)kw_fbink_close(fb_);
#endif
    }
    int measure(std::string_view scalar,bool body=false){
        if(scalar=="\t")return 4*measure(" ",body);
        auto& cache=body?bodyWidths_:widths_;
        std::string text(scalar);auto it=cache.find(text);if(it!=cache.end())return it->second;
        const int px=body?o_.fontPx:o_.interfacePx();
        int width=scalar.size()==1?px/2:px;
#ifndef KWRITER_HEADLESS
        if(fb_){
            const auto cp=scalarValue(scalar);
            kw_fbink_use_body_font(fb_,body);
            width=kw_fbink_advance(fb_,cp);
        }
#endif
        return cache[text]=std::max(0,width);
    }
    int caretPosition(const Row& row,size_t offset){
        auto stop=std::lower_bound(row.stops.begin(),row.stops.end(),offset,
            [](const Stop& point,size_t byte){return point.byte<byte;});
        if(stop==row.stops.end())return row.width;
        if(stop==row.stops.begin()||offset>=row.end)return stop->x;
        const auto source=std::string_view(row.text);
        const auto prev=stop-1;
        const auto left=source.substr(prev->byte-row.start,offset-prev->byte);
        const auto right=source.substr(offset-row.start,(stop+1)->byte-offset);
        // Full-width punctuation often leaves most of its cell blank. Place the
        // two-pixel caret in the visible gap between the marks.
        if(std::string_view("，。、！？；：,;:!?").find(left)==std::string_view::npos||
           std::string_view("）】」』》〉〕”’)]}").find(right)==std::string_view::npos)return stop->x;
        int end=prev->x+(stop->x-prev->x)/2;
        int start=stop->x;
#ifndef KWRITER_HEADLESS
        if(fb_){
            kw_fbink_use_body_font(fb_,true);
            end=prev->x+kw_fbink_ink_edge(fb_,scalarValue(left),1);
            start+=kw_fbink_ink_edge(fb_,scalarValue(right),0);
        }
#endif
        return start-end>=4?(end+start-2)/2:stop->x;
    }
    bool setFont(const std::string& path){
#ifndef KWRITER_HEADLESS
        if(fb_&&kw_fbink_set_font(fb_,path.c_str())<0)return false;
#endif
        o_.font=path;bodyWidths_.clear();return true;
    }
    bool setAlternate(const std::string& path){
#ifndef KWRITER_HEADLESS
        if(fb_&&kw_fbink_set_alternate(fb_,path.c_str())<0)return false;
#endif
        o_.alternate=path;bodyWidths_.clear();return true;
    }
    bool setFontSize(int px){
        if(o_.height<64+4*((px*14+9)/10))return false;
#ifndef KWRITER_HEADLESS
        if(fb_&&kw_fbink_set_font_size(fb_,unsigned(px))<0)return false;
#endif
        o_.fontPx=px;
        bodyWidths_.clear();
        return true;
    }
    void setInterfaceSize(int size){
        o_.interfaceSize=size;
        widths_.clear();
#ifndef KWRITER_HEADLESS
        if(fb_)kw_fbink_set_interface_size(fb_,unsigned(o_.interfacePx()));
#endif
    }
    bool rotate(unsigned direction){
        bool applied=true;
#ifndef KWRITER_HEADLESS
        if(fb_){
            applied=kw_fbink_rotate(fb_,direction)==0;
            o_.width=int(kw_fbink_width(fb_));o_.height=int(kw_fbink_height(fb_));
        }else
#endif
        if((o_.width>o_.height)!=(direction%2==1))std::swap(o_.width,o_.height);
        pending_.clear();
        queuedKey_=0;
        queued_.reset();
        return applied;
    }
    unsigned touchRotation()const{
#ifndef KWRITER_HEADLESS
        if(fb_)return kw_fbink_touch_rotation(fb_);
#endif
        return 0;
    }
    std::optional<std::string> hit(int x,int y)const{
        for(auto it=last_.rbegin();it!=last_.rend();++it){
            if(it->id.rfind("decoration-",0)==0)continue;
            const auto& box=it->target();
            if(x>=box.x&&y>=box.y&&x<box.x+box.width&&y<box.y+box.height)return it->id;
        }
        return std::nullopt;
    }
#ifdef KWRITER_HEADLESS
    kw::TouchPoint center(const std::string& id)const{
        for(const auto& e:last_)if(e.id==id)return {(e.target().x+e.target().width*.5)/o_.width,(e.target().y+e.target().height*.5)/o_.height};
        throw std::runtime_error("missing touch target "+id);
    }
#endif
    struct KeyScope {
        uint64_t& current;
        ~KeyScope(){current=0;}
    };
    static uint64_t micros(){
        return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
    }
    KeyScope key(uint64_t stamp){
        const auto now=micros();
        currentKey_=stamp&&stamp<=now?stamp:0;
        if(currentKey_&&power.active()){
            power.counters.queue.add(now-currentKey_);
            if(previousKey_&&currentKey_>=previousKey_)power.counters.interval.add(currentKey_-previousKey_);
        }
        previousKey_=currentKey_;
        return {currentKey_};
    }
    void queue(Scene scene,bool clean=false,Rect scrollBand={},bool typing=false){
        for(auto& item:scene){
            size_t tab=item.text.find('\t');
            if(tab!=std::string::npos)item.exactAdvance=true;
            while(tab!=std::string::npos){
                item.text.replace(tab,1,4,' ');
                tab=item.text.find('\t',tab+4);
            }
        }
        // Throttle only spelling edits on an already visible popup. New keys
        // replace the pending frame without pushing the deadline back.
        typingQueued_=typing&&composing(last_)&&composing(scene);
        if(queued_&&power.active())++power.counters.merged;
        if(currentKey_)queuedKey_=currentKey_;
        if(currentTouch)queuedTouch=currentTouch;
        if(o_.refresh&&typing&&composing(scene)){
            const auto now=currentKey_?currentKey_:micros();
            if(lastSpelling_&&now>=lastSpelling_&&now-lastSpelling_<400000){
                const auto gap=now-lastSpelling_;
                average_=average_?(average_*2+gap)/3:gap;
                rapid_=average_<(rapid_?185000u:130000u);
            }else{rapid_=false;average_=0;}
            lastSpelling_=now;
        }
        queued_=std::move(scene);
        cleanQueued_=cleanQueued_||clean;
        if(!scrollBand.empty())scrollQueued_=unite(scrollQueued_,scrollBand);
    }
    Clock::time_point frameDeadline()const{
        if(!queued_||cleanQueued_)return Clock::time_point::max();
        if(!scrollQueued_.empty())return nextScroll_;
        return typingQueued_?nextTyping_:Clock::time_point::max();
    }
    void flush(bool force=false){
        if(!queued_)return;
        const auto now=Clock::now();
        if(!force&&!cleanQueued_){
            if(!scrollQueued_.empty()){if(now<nextScroll_)return;}
            else if(typingQueued_&&now<nextTyping_)return;
        }
        if(composing(*queued_))nextTyping_=now+std::chrono::milliseconds(o_.refresh==0?10:o_.refresh==1?(rapid_?28:16):16);
        PowerSpan timer(power.active()?&power.counters.drawUs:nullptr);
        const auto changedChoice=[&](const Scene& a,const Scene& b){
            for(const auto& e:a)if(e.id=="pre"||e.id.rfind("candidate",0)==0||e.id=="choice-page"){
                if(std::find(b.begin(),b.end(),e)==b.end())return true;
            }
            return false;
        };
        const bool changed=changedChoice(last_,*queued_)||changedChoice(*queued_,last_);
        present(*queued_,cleanQueued_,true,scrollQueued_);
        if(changed)shownCandidates=micros();
        queuedTouch=0;
        if(!scrollQueued_.empty())nextScroll_=now+std::chrono::milliseconds(135);
        queuedKey_=0;
        queued_.reset();
        cleanQueued_=false;
        scrollQueued_={};
    }
    std::chrono::milliseconds idleDelay()const{
        return std::chrono::milliseconds(o_.refresh==0?420:o_.refresh==1?(rapid_?620:500):1800);
    }
    bool qualityPending()const{return !pending_.empty()||!dockCleanup_.empty();}
    Rect safeRefresh(Rect d)const{
        // FBInk rejects 1xN and Nx1. Extend the submission, never the erase.
        if(d.width==1){d.x=std::min(d.x,o_.width-2);d.width=2;}
        if(d.height==1){d.y=std::min(d.y,o_.height-2);d.height=2;}
        return d;
    }
    void quality(){
        heat_[0]=heat_[1]=0;
        if(!dockCleanup_.empty()){
            deferQuality(dockCleanup_);
            dockCleanup_={};
            dockWrites_=0;
        }
        PowerSpan timer(power.active()?&power.counters.drawUs:nullptr);
        for(auto d:pending_){
            d=safeRefresh(d);
#ifndef KWRITER_HEADLESS
            if(fb_){
                // Restore antialiasing after binary DU updates, inside the panel only.
                const auto p=panelBox(last_);
                if(o_.refresh==2&&d.x>p.x&&d.y>p.y&&d.x+d.width<p.x+p.width&&d.y+d.height<p.y+p.height)
                    redraw(last_,d,true);
                int rc=kw_fbink_refresh(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),KW_FBINK_QUALITY,0);
                if(rc<0)reportRefreshFailure(d,rc);
            }
#endif
            if(power.active())power.counters.wave(KW_FBINK_QUALITY,d.width,d.height);
            if(power.active()){power.counters.idlePixels+=area(d);++power.counters.idleCount;}
            count(d);
            ++quality_;if(power.active())++power.counters.quality;
        }
        pending_.clear();
    }
    void preview(){if(!o_.preview.empty()){std::string error;if(!atomicFile(o_.preview,svgPreview(last_,o_.width,o_.height,o_.interfacePx(),o_.fontPx),error))throw std::runtime_error(error);}}
    void driverStats(bool first){
#ifndef KWRITER_HEADLESS
        kw_fbink_stats stats{};
        kw_fbink_get_stats(fb_,&stats);
        kw_fbink_timing timing{};
        kw_fbink_take_timing(fb_,&timing);
        if(!first)power.counters.timing=timing;
        else previousKey_=0;
        if(!first){
            power.counters.driverUs=(stats.refresh_ns-prevStats_.refresh_ns)/1000;
            power.counters.waitUs=(stats.wait_ns-prevStats_.wait_ns)/1000;
        }
        prevStats_=stats;
#else
        (void)first;
#endif
    }
    int keyboardY=0;
    uint64_t keyboardPixels=0,shownCandidates=0;
    uint64_t currentTouch=0,queuedTouch=0;
    void metrics()const{std::cerr<<"keyboard_refresh_pixels="<<keyboardPixels<<" render_updates="<<updates_<<" requested_pixels="<<pixels_<<" quality_passes="<<quality_<<" clean_passes="<<cleanPasses_<<" width_cache="<<widths_.size()<<"\n";}
private:
    void count(Rect d,bool candidate=false,bool scroll=false){
        const auto area=uint64_t(d.width)*uint64_t(d.height);
        ++updates_;pixels_+=area;
        if(keyboardY){
            auto overlap=uint64_t(d.width)*std::max(0,d.y+d.height-std::max(keyboardY,d.y));
            keyboardPixels+=overlap;
            if(power.active())power.counters.keyboardPixels+=overlap;
        }
        if(power.active()){
            ++power.counters.updates;
            power.counters.pixels+=area;
            if(candidate)power.counters.panelPixels+=area;
            if(scroll)power.counters.scrollPixels+=area;
        }
    }
    void deferQuality(Rect d){
        for(auto it=pending_.begin();it!=pending_.end();){
            if(joinableDamage(*it,d)){d=unite(*it,d);it=pending_.erase(it);it=pending_.begin();}
            else ++it;
        }
        pending_.push_back(d);
    }
    static bool composing(const Scene& scene){
        return std::any_of(scene.begin(),scene.end(),[](const auto& e){return e.id=="pre"&&!e.text.empty();});
    }
    static Rect panelBox(const Scene& frame){
        auto item=std::find_if(frame.begin(),frame.end(),[](const auto& e){return e.id=="panel";});
        return item==frame.end()?Rect{}:item->box;
    }
    Rect changedElement(const Element& before,const Element& after){
        if(after.id=="pre"&&before.box.x==after.box.x&&before.box.y==after.box.y){
            auto bounds=unite(before.box,after.box);
            // Preedit has a wide fixed hit box. Cover both strings including
            // the old tail on deletion, allowing an em for ink overhang.
            auto textWidth=[&](std::string_view text){
                int width=0;
                for(size_t i=0;i<text.size();){
                    const auto length=scalarSize(text,i);
                    if(!length)return bounds.width;
                    width+=measure(text.substr(i,length),after.bodyFont);
                    i+=length;
                }
                return width;
            };
            bounds.width=std::min(bounds.width,(after.bodyFont?o_.fontPx:o_.interfacePx())+
                std::max(textWidth(before.text),textWidth(after.text)));
            return bounds;
        }
        if(!after.exactAdvance||!after.bodyFont||after.id.rfind("row",0)!=0||
           before.text.empty()||after.text.empty())return unite(before.box,after.box);
        auto same=after;
        same.text=before.text;
        if(!(same==before))return unite(before.box,after.box);

        const std::string_view old=before.text,next=after.text;
        size_t prefix=0;
        int px=0;
        while(prefix<old.size()&&prefix<next.size()){
            const auto length=scalarSize(old,prefix);
            if(!length)return unite(before.box,after.box);
            const auto glyph=old.substr(prefix,length);
            if(glyph!=next.substr(prefix,length))break;
            px+=measure(glyph,true);
            prefix+=length;
        }
        const int left=std::clamp(px-o_.fontPx,0,after.box.width);
        int right=px;
        for(const auto value:{old,next}){
            int width=px;
            for(size_t i=prefix;i<value.size();){
                const auto length=scalarSize(value,i);
                if(!length)return unite(before.box,after.box);
                width+=measure(value.substr(i,length),true);
                i+=length;
            }
            right=std::max(right,width);
        }
        right=std::clamp(right+o_.fontPx,left,after.box.width);
        return {after.box.x+left,after.box.y,right-left,after.box.height};
    }
#ifndef KWRITER_HEADLESS
    void redraw(const Scene& scene,Rect d,bool overlayOnly){
        check(kw_fbink_fill(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),255));
        bool drawing=!overlayOnly;
        for(const auto& e:scene){
            if(e.id=="panel"){drawing=true;if(overlayOnly)continue;}
            if(!drawing||!intersects(e.box,d))continue;
            check(kw_fbink_fill(fb_,e.box.x,e.box.y,unsigned(e.box.width),unsigned(e.box.height),uint8_t(e.bg)));
            if(e.border){for(Rect r:std::vector<Rect>{{e.box.x,e.box.y,e.box.width,1},{e.box.x,e.box.y+e.box.height-1,e.box.width,1},{e.box.x,e.box.y,1,e.box.height},{e.box.x+e.box.width-1,e.box.y,1,e.box.height}})check(kw_fbink_fill(fb_,r.x,r.y,unsigned(r.width),unsigned(r.height),0));}
            if(e.icon!=KeyIcon::None)for(auto r:keyIconSpans(e.icon,e.box))
                check(kw_fbink_fill(fb_,r.x,r.y,unsigned(r.width),unsigned(r.height),0));
            if(!e.text.empty()){
                kw_fbink_use_body_font(fb_,e.bodyFont);
                auto draw=e.bold?kw_fbink_bold:kw_fbink_text;
                const auto& box=e.box;
                const int rc=e.keyPx
                    ?kw_fbink_key_text(fb_,box.x,box.y,unsigned(box.width),unsigned(box.height),e.text.c_str(),uint8_t(e.fg),unsigned(e.keyPx),e.corner)
                    :e.exactAdvance
                    ?kw_fbink_text_run(fb_,box.x,box.y,unsigned(box.width),unsigned(box.height),e.text.c_str(),uint8_t(e.fg),uint8_t(e.bg),e.bold,e.italic)
                    :draw(fb_,box.x,box.y,unsigned(box.width),unsigned(box.height),e.text.c_str(),uint8_t(e.fg),uint8_t(e.bg));
                if(e.strike&&rc>=0){
                    const int px=e.bodyFont?o_.fontPx:o_.interfacePx();
                    check(kw_fbink_fill(fb_,box.x,box.y+px/2,unsigned(box.width),unsigned(std::max(1,px/16)),uint8_t(e.fg)));
                }
                if(rc<0)reportTextFailure(e,rc);
            }
        }
    }
#endif
    void present(const Scene& scene,bool clean,bool retry=true,Rect scrollBand={}){
#ifdef KWRITER_HEADLESS
        (void)retry;
#endif
        const Rect screen{0,0,o_.width,o_.height};
        auto damage=clean?std::vector<Rect>{screen}:frameDamage(last_,scene,screen,
            [&](const auto& before,const auto& after){return changedElement(before,after);});
        // Heatmap cells are separated by tiny gaps. Submit their combined
        // bounds once instead of hundreds of individual e-ink requests.
        const auto stats=[](const Scene& frame){
            return !frame.empty()&&frame.front().id=="stats-title";
        };
        const bool denseStats=damage.size()>32&&(stats(last_)||stats(scene));
        if(denseStats){
            Rect bounds{};
            for(auto box:damage)bounds=unite(bounds,box);
            damage.assign(1,bounds);
        }
        if(clean){pending_.clear();++cleanPasses_;if(power.active())++power.counters.clean;}
        if(!clean&&!scrollBand.empty()){
            Rect body;
            auto rest=std::remove_if(damage.begin(),damage.end(),[&](Rect area){
                if(!intersects(area,scrollBand))return false;
                body=unite(body,area);return true;
            });
            damage.erase(rest,damage.end());
            if(!body.empty())damage.push_back(body);
        }
        const auto oldPanel=panelBox(last_),panel=panelBox(scene);
        const bool dock=o_.refresh&&std::any_of(scene.begin(),scene.end(),[](const auto& e){return e.id=="dock-rule";});
        const bool stable=!clean&&!panel.empty()&&(scrollBand.empty()||dock)&&panel.x==oldPanel.x&&
            panel.y==oldPanel.y&&panel.width==oldPanel.width&&panel.height==oldPanel.height;
        // Only reuse the opaque backing if every change is strictly inside
        // the border. Opening, moving and underlying edits use the full path.
        const bool overlayOnly=stable&&!damage.empty()&&std::all_of(damage.begin(),damage.end(),[&](Rect d){
            return d.x>panel.x&&d.y>panel.y&&d.x+d.width<panel.x+panel.width&&d.y+d.height<panel.y+panel.height;
        });
        if(!stable||!dock||o_.refresh!=2){
            dockWrites_=0;dockCleanup_={};
        }
        if(!stable)heat_[0]=heat_[1]=0;
        if(power.active()&&!damage.empty()){
            auto& c=power.counters;
            if(composing(last_)&&!composing(scene))++c.closes;
            else if(composing(scene)){
                if(!composing(last_))++c.opens;
                else ++c.edits;
            }
        }
        const int middle=panel.y+panel.height/2;
        if(overlayOnly){
            auto pad=[&](Rect d){
                if(d.empty())return d;
                int right=std::min(panel.x+panel.width-1,d.x+d.width+o_.fontPx);
                d.x=std::max(panel.x+1,d.x-o_.fontPx);
                d.width=right-d.x;
                return d;
            };
            Rect upper{},lower{};
            for(auto d:damage){
                if(d.y<middle)upper=unite(upper,d);
                else lower=unite(lower,d);
            }
            upper=pad(upper);lower=pad(lower);
            auto both=unite(upper,lower);
            // Two markers cost more than one. Split only for substantial savings.
            if(o_.refresh&&!upper.empty()&&!lower.empty()&&upper.y+upper.height<=lower.y&&
               (area(upper)+area(lower))*10<area(both)*(keyboardY?5:7))damage={upper,lower};
            else damage.assign(1,both);
            if(power.active())power.counters.panelBudget+=area(panel);
        }else if(stable&&dock){
            // On commit the body and toolbar also change. Coalesce nearby
            // dock updates instead of sending separate e-ink requests per label.
            Rect bounds{};
            uint64_t pixels=0;
            for(auto d:damage)if(intersects(d,panel)){
                bounds=unite(bounds,d);pixels+=area(d);
            }
            // The idle punctuation row has nine separate ink boxes. A single
            // strip request is cheaper than waking the driver for every mark.
            const bool toggle=keyboardY&&composing(scene)!=composing(last_);
            if(!bounds.empty()&&(toggle||uint64_t(area(bounds))*4<=pixels*5)){
                damage.erase(std::remove_if(damage.begin(),damage.end(),[&](Rect d){
                    return intersects(d,panel);
                }),damage.end());
                damage.push_back(bounds);
            }
        }else if(!panel.empty()&&!clean){
            auto popup=panel;
            bool changed=false;
            for(auto it=damage.begin();it!=damage.end();){
                if(!intersects(*it,popup)){++it;continue;}
                popup=unite(popup,*it);
                damage.erase(it);
                it=damage.begin();
                changed=true;
            }
            if(changed)damage.push_back(popup);
        }
        // A closing or moving popup can intersect part of a text run.
        // Submit all pixels that will be repainted, including the caret row.
        const bool restorePopup=!clean&&!oldPanel.empty()&&!stable;
        if(restorePopup)closeDamage(damage,scene,screen);
        auto refresh=damage;
#ifndef KWRITER_HEADLESS
        if(fb_){
            if(!overlayOnly&&!restorePopup)closeDamage(damage,scene,screen);
            for(auto d:damage)if(!d.empty()){
                redraw(scene,d,overlayOnly);
            }
        }
#endif
        for(auto d:refresh)if(!d.empty()){
            d=safeRefresh(d);
            const bool candidate=intersects(d,panel)||intersects(d,oldPanel);
            const bool closingPopup=(panel.empty()||(dock&&!composing(scene)))&&intersects(d,oldPanel);
            auto rowDamage=[&](const Scene& frame){
                return std::any_of(frame.begin(),frame.end(),[&](const Element& item){
                    return item.id.rfind("row",0)==0&&item.bodyFont&&intersects(item.box,d);
                });
            };
            const bool body=rowDamage(scene)||rowDamage(last_)||intersects(d,scrollBand);
            const bool gray=std::any_of(scene.begin(),scene.end(),[&](const auto& item){
                return item.fg!=0&&item.fg!=255&&intersects(item.box,d);
            });
            // Keep the strip binary across words, including paging and erasure.
            // Never apply DU to text restored underneath a floating popup.
            const bool stripInterior=dock&&stable&&d.x>panel.x&&d.y>panel.y&&
                d.x+d.width<panel.x+panel.width&&d.y+d.height<panel.y+panel.height;
            const bool binary=o_.refresh==2&&(overlayOnly||stripInterior);
            const bool soft=binary||(overlayOnly&&typingQueued_&&o_.refresh==1&&rapid_);
            if(binary&&stripInterior){
                dockWrites_=std::min(24u,dockWrites_+1);
                // Wait for a genuinely idle empty dock. Do not change an active glyph.
                if(composing(scene))dockCleanup_={};
                else if(dockWrites_>=24) dockCleanup_=unite(dockCleanup_,d);
            }
            bool settle=false;
            if(overlayOnly&&o_.refresh==1){
                // Track repeated writes independently on the two rows.
                for(int i=0;i<2;++i){
                    if(i==0?d.y>=middle:d.y+d.height<=middle)continue;
                    if(soft)settle|=++heat_[i]>=5;
                    else heat_[i]=0;
                }
                if(settle){
                    if(d.y<middle)heat_[0]=0;
                    if(d.y+d.height>middle)heat_[1]=0;
                    if(power.active())++power.counters.settles;
                }
            }
            if(overlayOnly&&power.active()){
                ++power.counters.partial;power.counters.partialPixels+=area(d);
            }
            const int mode=clean?KW_FBINK_CLEAN:
                soft&&!settle?(o_.refresh==2?KW_FBINK_DU:KW_FBINK_SOFT_GRAY):
                (closingPopup||denseStats||intersects(d,scrollBand)||candidate||(body&&restorePopup))?KW_FBINK_QUALITY:
                body?KW_FBINK_SOFT_GRAY:gray?KW_FBINK_QUALITY:KW_FBINK_FAST;
            if(power.active()){
                power.counters.wave(mode,d.width,d.height);
                if(queuedKey_)power.counters.dispatch.add(micros()-queuedKey_);
                const auto now=micros();
                if(queuedTouch&&queuedTouch<=now)power.counters.touch.add(now-queuedTouch);
            }
            queuedTouch=queuedKey_=0;
#ifndef KWRITER_HEADLESS
            if(fb_){
                const int wait=soft&&!settle?KW_FBINK_DEFER:(candidate||(restorePopup&&body))&&!clean?KW_FBINK_WAIT_SUBMISSION:0;
                int rc=kw_fbink_refresh(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),mode,wait);
                if(rc<0){
                    reportRefreshFailure(d,rc);
                    if(!clean&&retry){present(scene,true,false);return;}
                    last_=scene;pending_.clear();
                    return;
                }
            }
#endif
            count(d,!clean&&candidate,!clean&&intersects(d,scrollBand));
            if(!clean&&!binary&&(closingPopup||denseStats||intersects(d,scrollBand)||settle)){
                // This region already received a grayscale pass.
                ++quality_;if(power.active())++power.counters.quality;
                pending_.erase(std::remove_if(pending_.begin(),pending_.end(),[&](Rect pending){
                    return pending.x>=d.x&&pending.y>=d.y&&pending.x+pending.width<=d.x+d.width&&
                           pending.y+pending.height<=d.y+d.height;
                }),pending_.end());
            }else if((overlayOnly&&!binary&&(soft||o_.refresh==0))||(!clean&&!gray&&!candidate&&!body))deferQuality(d);
            if(!o_.refresh&&restorePopup&&body&&!candidate&&scrollBand.empty())deferQuality(d);
        }
        if(!clean&&!oldPanel.empty()&&!panel.empty()&&(panel.x!=oldPanel.x||panel.y!=oldPanel.y||
            panel.width!=oldPanel.width||panel.height!=oldPanel.height))deferQuality(oldPanel);
        last_=scene;
    }
    Options& o_;
    Scene last_;
    std::optional<Scene> queued_;
    bool cleanQueued_=false;
    Rect scrollQueued_{};
    Clock::time_point nextScroll_{},nextTyping_{};
    bool typingQueued_=false,rapid_=false;
    uint64_t currentKey_=0,previousKey_=0,queuedKey_=0,lastSpelling_=0,average_=0;
    unsigned heat_[2]{},dockWrites_=0;
    Rect dockCleanup_{};
    static uint64_t area(Rect d){return uint64_t(d.width)*d.height;}
    std::vector<Rect> pending_;
    std::unordered_map<std::string,int> widths_,bodyWidths_;
    uint64_t updates_=0,pixels_=0,quality_=0,cleanPasses_=0;
#ifndef KWRITER_HEADLESS
    kw_fbink_stats prevStats_{};
    kw_fbink* fb_=nullptr;
    std::optional<std::pair<std::string,int>> lastTextFailure_;
    int lastRefreshFailure_=0;
    void reportRefreshFailure(Rect box,int rc){
        if(lastRefreshFailure_==rc)return;
        std::cerr<<"FBInk refresh failed ("<<rc<<"), box "<<box.x<<','<<box.y<<' '
                 <<box.width<<'x'<<box.height<<'\n';
        lastRefreshFailure_=rc;
    }
    void reportTextFailure(const Element& element,int rc){
        auto failure=std::make_pair(element.id,rc);
        if(lastTextFailure_==failure)return;
        std::cerr<<"FBInk text element "<<element.id<<" failed ("<<rc<<"), box "
                 <<element.box.x<<','<<element.box.y<<' '<<element.box.width<<'x'<<element.box.height<<'\n';
        lastTextFailure_=std::move(failure);
    }
    static void check(int rc){if(rc<0)throw std::runtime_error("FBInk drawing/refresh failed: "+std::to_string(rc));}
#endif
};
class App {
public:
    App(Options& o,Display& display):o(o),display(display),store(o.file),doc(store.original()),rime(o.shared,o.user),typewriter(o.typewriter),countMode(readCountMode(o.settings)),battery(!o.headless){
        if(!o.preferences.empty()){
            int order;
            if(std::ifstream(o.preferences+".sort")>>order&&order>=0&&order<4)libraryOrder=order;
        }
        distractionFree=o.distraction;
        english=o.english;
        auto pending=store.pendingRecovery();if(pending){
            if(o.recover){doc.setText(*pending);recoveryBytes=*pending;modified=true;}
            else if(o.library.empty())throw std::runtime_error("pending recovery exists; launch explicit recovery entry; original preserved");
        }
        doc.setCaret(doc.text().size());if(o.recover)resumePosition();
        else {state=loadState(currentFile());state.opened=0;}
        updateLayout();
        if(!o.library.empty()&&!o.recover){
            showLibrary();
            if(pending){pendingPath=o.file;view=View::Recover;}
        }
        paint(true);
    }
    ~App(){if(shutDown)return;try{writeRecovery();if(modified)store.save(doc.text());}catch(...){}}
    void event(kw::KeyEvent e){
        if(e.pressed&&e.code==83&&e.key.empty()&&display.power.active())++display.power.counters.decimal;
        if(!e.pressed||e.key=="Shift"||e.key=="Control"||e.key=="Alt"||e.key=="CapsLock"||
           (e.key.empty()&&e.text.empty()))return;
        if(display.power.active()){
            auto& c=display.power.counters;
            c.reordered+=e.reordered;
            c.slash+=e.code==53||e.code==98;
            c.question+=e.text=="?";
            c.del+=e.key=="Delete"||(e.shift&&e.key=="Backspace");
            c.back+=e.key=="Backspace"&&!e.shift;
            c.decimal+=e.code==83;
            if((e.ctrl||e.alt)&&(e.code==53||e.code==98||e.code==14||e.code==111||e.code==214))++c.modifiedSpecial;
        }
        auto keyScope=display.key(e.timeUs);
        KeySpan keyTime(display.power.active()?&display.power.counters:nullptr);
        if(!e.ctrl&&!e.alt&&e.shift&&e.key=="Backspace"&&(view==View::Editor||inputField()))
            e.key="Delete";
        if(e.ctrl&&e.shift&&!e.alt&&e.key=="u"&&(view==View::Editor||view==View::Library)){
            if(!e.repeat)cycleInterfaceSize();
            return;
        }
        const bool zoomKey=e.ctrl&&(e.key=="-"||e.key=="=");
        if(!zoomKey&&e.key!="Shift"&&e.key!="Control"&&e.key!="Alt"){
            applyZoom();
            if(view==View::Editor)browseOrigin.reset();
        }
        if(e.ctrl&&!e.alt&&!e.shift&&e.key=="."&&(view==View::Editor||inputField())){
            e.ctrl=false;
            e.text="·";
        }
        lastInput=Clock::now();
        const bool writing=view==View::Editor&&!e.ctrl&&!e.alt&&
            (!e.text.empty()||e.key=="Backspace"||e.key=="Delete"||e.key=="Enter");
        if(writing)focusTimer.input(lastInput);
        battery.sample(lastInput);
        bool ui=false;const auto text=e.text,key=e.key;
        if(e.ctrl&&!raw.empty()&&(key==" "||key=="o"||key=="n"||key=="p"||key=="f"||key=="h")){
            flashStatus(tr("请先选词或取消","Select or cancel first"));paint();return;
        }
        if(e.ctrl&&inputField()){
            if(key==" "&&!e.repeat){latinWord=false;finishLiteral();fieldEnglish=!fieldEnglish;paint();}
            if(key=="Enter"&&!e.repeat&&view==View::ReplaceWith){finishLiteral();replaceAll();paint();}
            if(key!="q")return;
            rime.clear();raw.clear();view=View::Editor;
        }
        if(view==View::Read&&!previewPath.empty()&&key!="Power"&&!(e.ctrl&&key=="q")){
            reviewKey(e);
            return;
        }
        if(!batchActions.empty()&&e.ctrl&&key!="q")return;
        if(view==View::Library&&e.ctrl&&e.shift&&key=="e"){
            if(!e.repeat)pickAction(picking?"e":"b");
            return;
        }
        if(view==View::Library&&picking&&e.ctrl&&key!="q"){
            if(key=="a"&&!e.repeat)pickAction("a");
            return;
        }
        if(e.ctrl&&!e.repeat){
            if(view==View::Editor&&key=="/"){finishLiteral();showReading(false,true);paint();return;}
            if(view==View::Editor&&!documentTrashed&&key=="k"){bookmarks(!e.shift);paint();return;}
            if(view==View::Editor&&!documentTrashed&&key=="d"){revisions();paint();return;}
            if(view==View::Editor&&key=="PageUp"){adjacent(-1);paint();return;}
            if(view==View::Editor&&key=="PageDown"){adjacent(1);paint();return;}
            if(documentTrashed&&key!="j"&&key!="o"&&key!="n"&&key!="q")return;
            if(key=="j"){showStats();paint();return;}
            if(key=="e"&&e.shift){if(view!=View::Export||!lan.batchOnly)showExport();paint();return;}
            if(key=="f"&&!e.shift){showSearch(View::Find);paint();return;}
            if(key=="h"){showSearch(View::ReplaceQuery);paint();return;}
            if(key=="o"&&e.shift){finishLiteral();showOutline();paint();return;}
            if(key=="s"&&e.shift){beginNew(true);paint();return;}
            if(key=="m"&&e.shift){showLibrary(true);paint();return;}
            if(key=="b"){
                if(view==View::Read){helpOpen=false;view=View::Editor;}
                else {finishLiteral();showReading();}
                paint();return;
            }
            if(key=="c"&&e.shift){beginCard();paint();return;}
            if(key=="p"){view=view==View::Commands?View::Editor:View::Commands;selected=0;menuGroup=0;notice.clear();paint();return;}
            if(key=="o"){showLibrary();paint();return;}
            if(key=="n"){
                if(e.shift&&view!=View::Library){showLibrary();if(view!=View::Library){paint();return;}}
                beginNew();
                if(e.shift)view=View::NewFolder;
                paint();return;
            }
            if(key=="g"){view=View::Rotation;selected=0;notice.clear();paint();return;}
        }
        if(view!=View::Editor&&!inputField()&&!(e.ctrl&&key=="q")&&key!="Power"){
            if(!e.ctrl&&!e.alt)panelEvent(e);
            return;
        }
        if(e.ctrl){
            if(key=="q"){if(persistExit(false)){std::cerr<<"Exit: Ctrl+Q\n";quit=true;}else paint();return;}
            if(key=="s"){save();paint();return;}
            if(key=="r"){paint(true);return;}
            if(key=="f"&&e.shift){distractionFree=!distractionFree;battery.sample(lastInput);preferences();paint();return;}
            if(key=="-"||key=="="){resize(key=="-"?-2:2);return;}
            if(key=="a"||key=="c"||key=="x"||key=="v"){
                finishLiteral();
                if(key=="a"){selection=0;doc.setCaret(doc.text().size());}
                else if(key=="v")insert(clipboard);
                else if(selection&&*selection!=doc.caret()){
                    const auto range=std::minmax({*selection,doc.caret()});
                    clipboard=doc.text().substr(range.first,range.second-range.first);
                    if(key=="x"&&editorRange({}))edited();
                }
                paint();return;
            }
            if(key=="w"){
                const auto next=(static_cast<int>(countMode)+1)%3;
                countMode=static_cast<CountMode>(next);
                libraryDetails.clear();
                if(!o.settings.empty()){
                    std::string error;
                    if(!atomicFile(o.settings,std::string(countModes[next])+"\n",error))
                        status=tr("统计设置无法保存","Could not save stats settings");
                }
                paint();
                return;
            }
            if(key=="t"){typewriter=!typewriter;preferences();paint(true);return;}
            if(key=="l"){o.focus=!o.focus;preferences();paint(true);return;}
            if(key=="["||key=="]"){o.percent=std::clamp(o.percent+(key=="["?-5:5),0,100);preferences();paint();return;}
            if(key=="z"||key=="y"){finishLiteral();selection.reset();bool changed=key=="y"||e.shift?doc.redo():doc.undo();if(changed)edited();paint();return;}
            if(key==" "){
                latinWord=false;
                finishLiteral();
                if(e.shift){if(selectInputScheme(nextInputScheme()))english=false;}
                else english=!english;
                preferences();paint();return;
            }
            return;
        }
        if(e.alt){
            if(view==View::Editor&&(key=="Up"||key=="Down")){
                finishLiteral();moveParagraph(key=="Up"?-1:1);paint();
            }
            return;
        }
        if(key=="Power"){std::cerr<<"Exit: power key\n";quit=true;return;}
        if(key=="Escape"){
            latinWord=false;
            if((view==View::Query||view==View::Rename)&&raw.empty())showLibrary();
            else if(inputField()&&raw.empty()){view=naming()&&view!=View::NewCard?newFileBack:View::Editor;notice.clear();}
            else if(!raw.empty())clear();
            else selection.reset();
            paint();return;
        }
        if(key=="F3"&&!inputField()){finishLiteral();findNext(false,e.shift);paint();return;}
        try {
            NativeDocument& target=inputField()?field:doc;
            if(view==View::Editor&&!english&&text=="_"){
                finish();
                latinWord=false;
                insert("——");
                paint();
                return;
            }
            if(latinWord){
                if(key=="Backspace"){
                    if(inputField())field.backspace();
                    else if(selection&&*selection!=doc.caret()){if(editorRange({}))edited();}
                    else if(doc.backspace())edited();
                    paint();return;
                }
                if(text.size()==1&&(std::isalnum(static_cast<unsigned char>(text[0]))||text=="_"||text=="'")){insert(text);paint();return;}
                latinWord=false;
            }
            if(!directInput()&&o.scheme==InputScheme::Japanese){
                if(text.size()==1&&((text[0]>='a'&&text[0]<='z')||text=="-"||(text=="'"&&!raw.empty()))){
                    if(raw.empty())radicalCursor=0;
                    if(raw.size()<96)raw.insert(radicalCursor++,text);
                    else flashStatus(tr("请先选字","Select a candidate first"));
                    resetCandidates();changed();paint(false,false,true);return;
                }
                if(!raw.empty()){
                    bool edit=true;
                    if(key=="Left"){if(radicalCursor)--radicalCursor;}
                    else if(key=="Right"){if(radicalCursor<raw.size())++radicalCursor;}
                    else if(key=="Home")radicalCursor=0;
                    else if(key=="End")radicalCursor=raw.size();
                    else if(key=="Delete"){if(radicalCursor<raw.size())raw.erase(radicalCursor,1);}
                    else if(key=="Backspace"){if(radicalCursor)raw.erase(--radicalCursor,1);}
                    else if(key=="Enter"){finishLiteral();paint();return;}
                    else if(text.size()==1&&text[0]>='1'&&text[0]<='5'){
                        select(text[0]-'1');paint();return;
                    }else if(key=="Tab"){
                        const auto& words=japanese.lookup(o.root,raw);
                        if(words.size()>2&&candidatePages.back()<2){
                            resetCandidates();candidatePages.push_back(2);
                        }else turnCandidates(true);
                        paint();return;
                    }
                    else if(text==" "){select(0);paint();return;}
                    else if(key=="PageUp"||key=="PageDown"||key=="Up"||key=="Down"||text=="="){
                        turnCandidates(key=="PageDown"||key=="Down"||text=="=");paint();return;
                    }else {edit=false;finishLiteral();}
                    if(edit){
                        resetCandidates();changed();paint(false,false,true);return;
                    }
                }
            }
            if(!directInput()&&raw.empty()&&isWubi(o.scheme)&&text=="z"&&loadWubiHints()){
                raw="z";radicalCursor=1;resetCandidates();changed();paint();return;
            }
            if(!directInput()&&raw.empty()&&o.scheme!=InputScheme::Japanese&&!isWubi(o.scheme)&&e.shift&&text=="U"&&loadRadicals()){
                raw="U";radicalCursor=1;resetCandidates();changed();paint();return;
            }
            if(radicalActive()){
                if(text.size()==1&&text[0]>='a'&&text[0]<='z'){
                    if(raw.size()<256)raw.insert(radicalCursor++,text);
                    else flashStatus(tr("请先选字","Select a candidate first"));
                }else if(key=="Left"){if(radicalCursor>1)--radicalCursor;}
                else if(key=="Right"){if(radicalCursor<raw.size())++radicalCursor;}
                else if(key=="Home")radicalCursor=1;
                else if(key=="End")radicalCursor=raw.size();
                else if(key=="Delete"){if(radicalCursor<raw.size())raw.erase(radicalCursor,1);}
                else if(key=="Backspace"){if(radicalCursor>1||raw.size()==1)raw.erase(--radicalCursor,1);}
                else if(key=="Enter"){finishLiteral();paint();return;}
                else if(key=="PageUp"||key=="PageDown"||key=="Up"||key=="Down"||text=="-"||text=="="){
                    turnCandidates(key=="PageDown"||key=="Down"||text=="=");paint();return;
                }else if(text==" "||(text.size()==1&&text[0]>='1'&&text[0]<='5')){
                    if(composition.candidates.empty())flashStatus(tr("请修正部件拼音，回车输入原文","Check spelling or press Enter for raw text"));
                    else select(text==" "?0:text[0]-'1');
                    paint();return;
                }else {finishLiteral();}
                if(radicalActive()||key=="Backspace"){resetCandidates();changed();paint(false,false,true);return;}
            }
            if(!directInput()&&e.shift&&text.size()==1&&text[0]>='A'&&text[0]<='Z'){
                finish();
                // In double pinyin Shift is a one-character override.
                latinWord=o.scheme!=InputScheme::Natural&&o.scheme!=InputScheme::Sogou&&o.scheme!=InputScheme::Flypy;
                insert(text);paint();return;
            }
            const bool separator=text=="'"&&!isWubi(o.scheme)&&!raw.empty();
            const bool sogouSemicolon=text==";"&&o.scheme==InputScheme::Sogou&&
                spellingCaret()%2==1;
            if(!directInput()&&text.size()==1&&((text[0]>='a'&&text[0]<='z')||sogouSemicolon||separator)){
                if(raw.empty()&&!available){
                    const auto start=Clock::now();
                    available=rime.scheme(o.scheme);
                    std::cerr<<"IME initialization ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count()<<'\n';
                    if(!available)status=tr("输入引擎不可用，回车可保留拼写","IME unavailable. Enter keeps spelling");
                }
                if(raw.size()>=256){flashStatus(tr("请先选词，再继续输入","Select before typing more"));paint();return;}
                raw.insert(spellingCaret(),text);resetCandidates();
                if(available&&rime.process(int(text[0])))drain();else available=false;
                changed();paint(false,false,true);return;
            }
            if(!raw.empty()){
                if(available&&!isWubi(o.scheme)){
                    if(key=="Tab"){
                        if(!e.repeat){
                            if(rime.toggleCorrection(o.scheme,raw))resetCandidates();
                            else flashStatus(tr("请在完整拼写末尾切换纠错","Move to the end to toggle correction"));
                        }
                        paint();return;
                    }
                    if(key=="Up"||key=="Down"){
                        turnCandidates(key=="Down");paint();return;
                    }
                    const int code=key=="Left"?0xff51:key=="Right"?0xff53:
                        key=="Home"?0xff50:key=="End"?0xff57:key=="Delete"?0xffff:0;
                    if(code){
                        rime.process(code);drain();resetCandidates();
                        if(key=="Delete")changed();
                        paint();return;
                    }
                }
                if(key=="Backspace"){
                    if(available){rime.process(0xff08);drain();}else raw.pop_back();resetCandidates();changed();paint(false,false,true);return;
                }
                if(key=="Enter"){finishLiteral();paint();return;}
                if(text==" "){
                    if(e.shift){finishLiteral();insert(" ");}
                    else if(available){if(!composition.candidates.empty())select(0);else flashStatus(tr("请修正拼音，回车输入原文","Check spelling or press Enter for raw text"));}
                    else finishLiteral();
                    paint();return;
                }
                if(text.size()==1&&text[0]>='1'&&text[0]<='5'){select(text[0]-'1');paint();return;}
                if(text=="-"||text=="="||key=="PageUp"||key=="PageDown"){
                    turnCandidates(text=="="||key=="PageDown");
                    paint();return;
                }
                finish();
            }
            const bool movement=key=="Left"||key=="Right"||key=="Up"||key=="Down"||key=="Home"||key=="End"||key=="PageUp"||key=="PageDown";
            if(movement&&!inputField()){
                if(e.shift){if(!selection)selection=doc.caret();}
                else selection.reset();
            }
            if(key=="Backspace"||key=="Delete"){
                if(!inputField()&&selection&&*selection!=doc.caret())ui=editorRange({});
                else ui=key=="Backspace"?target.backspace():target.deleteForward();
            }else if(key=="Enter"){
                if(naming()){fileName=field.text();createDocument();paint();return;}
                if(inputField()){submitField();paint();return;}
                ui=insertNewline(e.shift);
            }else if(key=="Left")target.moveLeft();
            else if(key=="Right")target.moveRight();
            else if(key=="Home")target.setCaret(inputField()?0:layout.rows[layout.caretRow(doc.caret())].start);
            else if(key=="End")target.setCaret(inputField()?field.text().size():layout.rows[layout.caretRow(doc.caret())].end);
            else if(!inputField()&&(key=="Up"||key=="Down"||key=="PageUp"||key=="PageDown")){
                const int visibleBodyLines=std::max(1,(o.height-70-2*lh())/bodyLine());
                int lines=(key=="PageUp"||key=="PageDown")?visibleBodyLines:1;
                for(int i=0;i<lines;++i){
                    if(key=="Up"||key=="PageUp")doc.moveUp(layout);
                    else doc.moveDown(layout);
                }
            }else if(!text.empty()){insert(directInput()?text:punctuation(text));paint();return;}
            else if(key=="Tab"&&!inputField())ui=editorRange("  ");
            else return;
            if(ui&&!inputField())edited();
            paint();
        }catch(const std::exception& error){std::cerr<<"Input: "<<error.what()<<'\n';available=false;status="IME ERROR: Enter keeps code; next word retries";changed();paint();}
    }
    kw::TouchPoint screenPoint(kw::TouchPoint point)const{
        switch(display.touchRotation()){
            case 1:return {point.y,1-point.x};
            case 2:return {1-point.x,1-point.y};
            case 3:return {1-point.y,point.x};
            default:return point;
        }
    }
    void screenKey(const std::string& key){
        if(key=="Refresh"){paint(true);return;}
        if(key=="Library"){if(raw.empty()&&!inputField())showLibrary();paint();return;}
        if(key=="Hide"){input.panelVisible=false;browseOrigin.reset();paint();return;}
        if(key=="Symbols"){symbols=!symbols;shiftOnce=false;paint();return;}
        if(key=="Shift"){shiftOnce=!shiftOnce;paint();return;}
        if(!raw.empty()&&(key=="Menu"||key=="Scheme"||key=="Language"||key=="Undo")){
            flashStatus(tr("请先选词或取消","Select or cancel first"));paint();return;
        }
        kw::KeyEvent e;
        e.pressed=true;
        e.key=key;
        if(key=="Scheme"){openSchemes();paint();return;}
        if(key=="Language"){e.key=" ";e.ctrl=true;}
        else if(key=="Undo"){
            if(inputField()){field.undo();paint();return;}
            e.key="z";e.ctrl=true;
        }else if(key=="Menu"){
            if(inputField()){e.key="Escape";event(e);return;}
            e.key="p";e.ctrl=true;
        }else if(key.size()==1){
            e.text=key;
            if(shiftOnce&&key[0]>='a'&&key[0]<='z'){
                e.shift=true;e.text[0]=char(key[0]-'a'+'A');
            }
        }
        shiftOnce=false;
        event(e);
    }
    void touch(const kw::TouchGesture& gesture){
        if(!gesture.moved&&!expanded())display.flush(true);
        const auto start=screenPoint(gesture.start),end=screenPoint(gesture.end);
        auto px=[&](double x){return std::clamp(int(x*o.width),0,o.width-1);};
        auto py=[&](double y){return std::clamp(int(y*o.height),0,o.height-1);};
        auto target=[&](kw::TouchPoint point){
            return display.hit(px(point.x),py(point.y)).value_or("");
        };
        const auto id=target(start);
        const auto stamp=uint64_t(gesture.startUs);
        auto cancel=[&]{if(display.power.active())++display.power.counters.cancelled;};
        Display::KeyScope touchScope{display.currentTouch};
        if(display.power.active()&&gesture.releaseUs>0)display.currentTouch=uint64_t(gesture.releaseUs);
        if(stamp&&stamp<layoutSince)return cancel();
        if(expanded()&&py(start.y)>=board.candidates.y+board.candidates.height){
            const auto key=board.hit(px(start.x),py(start.y));
            auto same=[&](kw::TouchPoint p){return board.hit(px(p.x),py(p.y))==key;};
            if(!key.empty()&&same(end)&&same(screenPoint(gesture.min))&&same(screenPoint(gesture.max))){
                if(display.power.active())++display.power.counters.touchKeys;
                screenKey(key);
            }else cancel();
            return;
        }
        if(!gesture.moved){
            if(id!=target(end)||id!=target(screenPoint(gesture.min))||id!=target(screenPoint(gesture.max)))return cancel();
            if((expanded()&&py(start.y)>=board.candidates.y)||id.rfind("candidate",0)==0||id.rfind("choice-",0)==0){
                display.flush(true);
                if(stamp&&stamp<display.shownCandidates){
                    // Repeated page taps are safe only while the same arrow is still live.
                    if((id!="choice-next"&&id!="choice-prev")||target(start)!=id||target(end)!=id)return cancel();
                }
                if(display.power.active()&&id.rfind("candidate",0)==0)++display.power.counters.candidateTaps;
            }
            tap(start);return;
        }
        if(view!=View::Editor||!raw.empty())return;
        const int dy=int((start.y-end.y)*o.height);
        if(start.y*o.height<editorTop||start.y*o.height>=editorBottom||
           std::abs(dy)<std::max(24,bodyLh()/2)||
           std::abs(dy)<=std::abs(start.x-end.x)*o.width)return;
        applyZoom();
        const int maxOrigin=std::max(0,bodyOffsets.back()+bodyLh()-(editorBottom-editorTop));
        if(!maxOrigin)return;
        const int limit=*std::lower_bound(bodyOffsets.begin(),bodyOffsets.end(),maxOrigin);
        const int desired=std::clamp(visibleOrigin+dy,0,limit);
        auto at=std::lower_bound(bodyOffsets.begin(),bodyOffsets.end(),desired);
        if(dy<0&&at!=bodyOffsets.begin()&&*at!=desired)--at;
        if(*at==visibleOrigin)return;
        browseOrigin=*at;
        lastInput=Clock::now();
        paint();
    }
    void tap(kw::TouchPoint point){
        display.flush(true);
        lastInput=Clock::now();
        battery.sample(lastInput);
        const auto coords=point;
        const int sx=std::min(o.width-1,int(coords.x*o.width));
        const int sy=std::min(o.height-1,int(coords.y*o.height));
        const std::string id=display.hit(sx,sy).value_or("");
        if(id.rfind("punct-",0)==0&&raw.empty()){screenKey(id.substr(6));return;}
        if(id=="expand"){input.panelVisible=true;browseOrigin.reset();paint();return;}
        if(!raw.empty()&&(view==View::Editor||inputField())&&id.rfind("candidate",0)!=0&&
           id.rfind("choice-",0)!=0&&id!="nav-back"){
            flashStatus(tr("请先选词或取消","Select or cancel first"));paint();return;
        }
        if(id=="font-slot"&&view==View::Fonts){showFonts(!alternateSlot);paint();return;}
        if(id=="interface-size"&&(view==View::Editor||view==View::Library)){cycleInterfaceSize();return;}
        auto press=[&](const std::string& key){kw::KeyEvent e;e.key=key;e.pressed=true;event(e);};
        if(id.rfind("digit-",0)==0){
            kw::KeyEvent key;key.pressed=true;key.key=key.text=id.substr(6);event(key);return;
        }
        if(id=="nav-backspace"){press("Backspace");return;}
        if(id=="nav-prev"){press("PageUp");return;}
        if(id=="nav-next"){press("PageDown");return;}
        if(id=="nav-back"){press("Escape");return;}
        if(id=="nav-copy"){press("c");return;}
        if(id=="nav-confirm"){press(view==View::MoveDocument?"Space":"Enter");return;}
        if(id=="save-retry"){if(save())flashStatus(tr("正文已保存","Text saved"));paint();return;}
        if(id=="save-copy"){beginNew(true);paint();return;}
        if(id=="nav-exit"){kw::KeyEvent e;e.key="q";e.ctrl=e.pressed=true;event(e);return;}
        if(screenMode()&&view==View::Recover&&id=="window-footer")return;
        if(view==View::Position&&id=="window-row-1"){press(sx<o.width/2?"Down":"Up");return;}
        if(id=="choice-prev"||id=="choice-next"){turnCandidates(id=="choice-next");paint();return;}
        if(id.rfind("candidate",0)==0&&id.size()>9){
            const int slot=id[9]-'0';
            if(slot>=0&&slot<int(composition.candidates.size())){select(slot);paint();}
            return;
        }
        if(id.rfind("window-row-",0)==0&&!inputField()&&view!=View::Recover&&view!=View::TrashDocument){
            auto suffix=id.substr(11);
            const bool openFolder=view==View::Library&&picking&&suffix.size()>5&&suffix.substr(suffix.size()-5)=="-open";
            if(openFolder)suffix.resize(suffix.size()-5);
            if(suffix.empty()||suffix.find_first_not_of("0123456789")!=suffix.npos)return;
            const int offset=std::stoi(suffix);
            const int capacity=view==View::Shelf?shelfCapacity():visiblePanelRows();
            selected=(selected/capacity)*capacity+offset;
            press(openFolder?"Right":"Enter");return;
        }
        if(view==View::Library&&id=="window-title"){press("Tab");return;}
        if(view==View::Shelf&&id=="window-footer"){press("Escape");return;}
        if(view==View::Library&&(id=="library-move"||id=="library-trash")){
            press(id=="library-move"?"m":"Delete");return;
        }
        if(view==View::Export&&id=="batch-add"){press("b");return;}
        if(view==View::Export&&id=="batch-folder"){press("f");return;}
        if(view==View::Export&&id=="export-0"){press("u");return;}
        if(view==View::Export&&(id=="receive-toggle"||id=="inbox-open")){
            press(id=="receive-toggle"?"i":"o");return;
        }
        if(!batchActions.empty()&&id=="batch-cancel"){press("Escape");return;}
        if(!batchActions.empty()&&id=="batch-confirm"){press(finalTrash&&view==View::TrashDocument?"y":view==View::MoveDocument?"Space":"Enter");return;}
        if(view==View::MoveDocument&&id=="window-footer"){press("Space");return;}
        if((view==View::Recover||view==View::Export||view==View::Position||view==View::Goal||view==View::TrashDocument)&&id=="window-footer"){press("Enter");return;}
        if(view==View::Library&&id=="library-pick"){press("b");return;}
        if(view==View::Library&&picking){
            if(id=="pick-all")press("a");
            if(id=="pick-cancel")press("Escape");
            if(id=="pick-send")press("e");
            if(id=="pick-open")press("Right");
            return;
        }
        if(view==View::Library&&id=="library-stats"){showStats();paint();return;}
        if(view==View::Stats&&id=="stats-back"){press("Enter");return;}
        if(view==View::Stats){
            if(id=="stats-diag"){togglePower();return;}
            if(id=="stats-goal"){press("g");return;}
            if(id=="stats-week"||id=="stats-month"){
                chartMonthly=id=="stats-month";chartMonth=0;paint();
            }else if(id=="stats-month-prev"||id=="stats-month-next"){
                press(id=="stats-month-prev"?"Left":"Right");
            }else if(id=="stats-year-prev"||id=="stats-year-next"){
                press(id=="stats-year-prev"?"[":"]");
            }
            return;
        }
        if(view==View::Editor&&id.rfind("task-hit-",0)==0){
            toggleTask(size_t(std::stoull(id.substr(9))));
            return;
        }
        if(view==View::Editor&&(id=="count"||id=="time"||id=="battery")){
            showStats();paint();return;
        }
        if(view==View::Library){
            if(id=="library-sort"){changeOrder();return;}
            if(id=="library-manage"){press("Tab");return;}
            if(id=="library-new-file"||id=="library-new-folder"){
                beginNew();
                if(id=="library-new-folder")view=View::NewFolder;
                paint();return;
            }
        }
        if((view==View::Library||view==View::MoveDocument)&&id.empty())return;
        if(view==View::Read&&helpOpen&&id=="read-title"){press("Right");return;}
        if(view==View::Read&&id=="read-footer"){press("Escape");return;}
        if(view==View::Read){press(coords.y<0.5?"PageUp":"PageDown");return;}
        if(view!=View::Editor){
            if(id.empty()&&!screenMode())press("Escape");
            return;
        }
        if(id=="footer-input"){kw::KeyEvent toggle;toggle.key=" ";toggle.ctrl=toggle.pressed=true;event(toggle);return;}
        if(id=="footer-library"){showLibrary();paint();return;}
        if(id=="title"||id=="footer"||id=="footer-menu"||sy<24){view=View::Commands;selected=0;menuGroup=0;notice.clear();paint();return;}
        if(id.rfind("row",0)==0||id=="caret"){
            const auto row=id=="caret"?layout.caretRow(doc.caret()):
                firstVisible+static_cast<size_t>(std::stoi(id.substr(3)));
            if(row<layout.rows.size()){
                doc.setCaret(layout.nearestCaret(row,std::max(0,sx-firstBodyX)));
                if(browseOrigin&&!typewriter)scrollOrigin=*browseOrigin;
                browseOrigin.reset();
                selection.reset();paint();
            }
        }
    }
#ifdef KWRITER_HEADLESS
    void simulateFailure(bool fail){failWrites=fail;}
    void simulateCharge(int value){battery.simulateCharge(value);}
    void simulateFull(int value){battery.simulateFull(value);}
    void simulateBattery(int percent){battery.simulate(percent);}
#endif
    void firstFrameReady(){
        std::cerr<<"First frame displayed\n";
        battery.sample(Clock::now());if(!distractionFree)paint();
    }
    void appendNetwork(std::vector<pollfd>& fds)const{lan.appendPoll(fds);}
    bool networkEvent(const pollfd& fd){
        const bool handled=lan.process(fd);
        if(receiptChanged){
            receiptChanged=false;
            if(view==View::Library&&libraryFolder==libraryRoot/"收件箱")showLibrary();
            paint();
        }
        return handled;
    }
    void devices(bool physical,bool touch){
        if(quit||!input.update(physical,touch))return;
        rescuedBody=false;
        layoutSince=Display::micros();
        browseOrigin.reset();

        std::cerr<<"Input: "<<(screenMode()?"screen":physical?"physical":"none")<<'\n';
        paint();
    }
    bool screenMode()const{return input.source==kw::InputSource::Screen;}
    bool awaitingBattery=false;
    void powerSample(bool stop=false,bool first=false){
        auto& log=display.power;
        if(!log.active())return;
        if(!awaitingBattery)battery.sample(Clock::now(),true);
        awaitingBattery=!stop&&!first&&battery.deadline()!=Clock::time_point::max();
        if(awaitingBattery)return;
        display.driverStats(first);
        log.source=int(input.source);
        log.policy=o.refresh;log.fixed=o.fixed;
        log.sample(Clock::now(),battery.recent(),battery.capacityPath(),
                   uint64_t(o.width)*o.height,english?2:int(o.scheme),stop,battery.fullCharge(),battery.designCapacity());
        if(!log.active())rime.monitor(nullptr);
    }
    void togglePower(){
        auto& log=display.power;
        if(log.active())powerSample(true);
        else{
            log.begin(o.preferences);
            powerSample(false,true);
            if(log.active())rime.monitor(&log.counters.imeUs);
        }
        paint();
    }
    void tick(Clock::time_point now=Clock::now()){
        if(input.source==kw::InputSource::NoInput){
            if(now<input.deadline()||quit)return;
            if(persistExit(true)){
                std::cerr<<"Exit: no input; saved\n";
                quit=true;
            }else{
                ++input.attempts;
                std::cerr<<"No input: persistence failed "<<input.attempts<<'\n';
                if(input.attempts>=5){
                    std::cerr<<"UNSAVED: all rescue attempts failed\n";
                    exitResult=false;quit=true;
                }
            }
            return;
        }
        if(now>=focusTimer.deadline()){
            focusTimer.pause(now);
            recordWriting();
            if(!history.save())flashStatus(tr("写作统计保存失败","Could not save stats"));
            paint();
        }
        if(zoomAt&&now>=*zoomAt)applyZoom();
        if(battery.collect(now))paint();
        if(now>=display.power.deadline()){
            powerSample();
            if(!display.power.active())flashStatus(tr("耗电记录写入失败","Power log write failed"));
        }
        if(statusUntil&&now>=*statusUntil){statusUntil.reset();transientStatus.clear();paint();}
        if(lan.tick(now)){
            if(view==View::Export)view=View::Editor;
            flashStatus(tr("局域网互传已到期","Sharing expired"));
            paint();
        }
        if(display.qualityPending()&&now>=lastInput+display.idleDelay())display.quality();
        if(now>=autosaveAt()){save();paint();}
    }
    bool retryDevices()const{return input.attempts&&Clock::now()>=input.deadline();}
    int timeout()const{
        if(input.source==kw::InputSource::NoInput)return int(std::max<long long>(0,
            std::chrono::ceil<std::chrono::milliseconds>(input.deadline()-Clock::now()).count()));
        auto next=std::min(lan.next(),battery.deadline());
        next=std::min(next,display.frameDeadline());
        if(!awaitingBattery)next=std::min(next,display.power.deadline());
        if(zoomAt)next=std::min(next,*zoomAt);
        if(statusUntil)next=std::min(next,*statusUntil);
        if(display.qualityPending())next=std::min(next,lastInput+display.idleDelay());
        next=std::min({next,autosaveAt(),focusTimer.deadline(),input.deadline()});
        if(next==Clock::time_point::max())return -1;
        auto ms=std::chrono::ceil<std::chrono::milliseconds>(next-Clock::now()).count();return int(std::clamp<long long>(ms,0,60000));
    }
    bool shutdown(){
        applyZoom();
        lan.stop();
        bool saved=exitResult.has_value()?*exitResult:persistExit(true);
        if(saved&&!modified)checkpoint();
        if(!saved)std::cerr<<"UNSAVED: shutdown failed\n";
        if(o.headless){display.flush(true);display.quality();display.preview();}
        powerSample(true);
        display.metrics();
        shutDown=true;
        return saved;
    }
    bool quit=false;
private:
    Options& o;Display& display;DocumentStore store;NativeDocument doc;RimeClient rime;Layout layout;Composition composition;
    std::string raw,status,transientStatus;
    std::optional<Clock::time_point> statusUntil;
    void flashStatus(std::string message){
        transientStatus=std::move(message);
        statusUntil=Clock::now()+std::chrono::seconds(3);
    }
    LanExport lan;
    kw::InputState input{kw::InputSource::Physical,false};
    std::optional<bool> exitResult;
    bool rescuedBody=false;
#ifdef KWRITER_HEADLESS
    bool failWrites=false;
#endif
    std::optional<std::string> recoveryBytes;std::vector<int> candidatePages{0};bool english=false,available=false,latinWord=false,typewriter=false,modified=false,recoveryDirty=false;
    bool saveBlocked=false,shutDown=false;
    bool distractionFree=false;
    enum class View { Editor, Commands, Position, Stats, NewFolder, Library, MoveDocument, TrashDocument, NewFile, CopyFile, Rotation, Recover, Find, ReplaceQuery, ReplaceWith, Outline, Cards, NewCard, Read, Typography, Fonts, Schemes, Export, Shelf, Query, Rename, Split, Goal };
    View view=View::Editor,newFileBack=View::Editor;
    View schemeBack=View::Editor;
    int schemeBackSelection=0;
    std::vector<std::filesystem::path> files;
    std::filesystem::path pendingPath,managedFile,moveOrigin;
    bool documentTrashed=false;
    std::string fileName,notice,search,clipboard,cardText;
    NativeDocument field;
    bool fieldEnglish=false;
    bool directInput()const{return inputField()?fieldEnglish:english;}
    std::optional<std::size_t> selection;
    struct Heading {std::size_t offset;std::string title;};
    std::vector<Heading> headings;
    struct ReadingRow {
        Row layout;
        std::vector<std::pair<size_t,unsigned>> styles;
        std::string marker;
        int inset=0, heading=0, task=0, quoteX=0;
        bool quote=false;
    };
    std::vector<ReadingRow> readingRows;
    std::vector<std::string> fontChoices;
    bool alternateSlot=false;
    void showFonts(bool alternate){
        alternateSlot=alternate;
        view=View::Fonts;
        fontChoices=kindleFonts(o);
        if(alternate)fontChoices.emplace_back();
        auto it=std::find(fontChoices.begin(),fontChoices.end(),alternate?o.alternate:o.font);
        selected=it==fontChoices.end()?0:int(it-fontChoices.begin());
        notice.clear();
    }
    std::vector<size_t> readingPages;
    std::vector<int> bodyOffsets;
    int firstBodyX=24;
    int bodyLine()const{
        const int scale[]={140,128,153};
        return (o.fontPx*scale[o.typography]+99)/100;
    }
    int paragraphGap()const{
        const int scale[]={24,12,38};
        return o.fontPx*scale[o.typography]/100;
    }
    Measure bodyMeasure(){return [&](std::string_view s){return display.measure(s,true);};}
    int paragraphIndent(bool body=true){
        return o.typography==1?0:2*std::max(1,display.measure("中",body));
    }
    int rowAdvance(const std::vector<Row>& rows,size_t at)const{
        const auto& row=rows[at];
        return bodyLine()+(row.paragraphEnd?paragraphGap():0);
    }
    int readingPage=0;
    int selected=0;
    int menuGroup=0;
    std::string positionInput;
    std::filesystem::path libraryFolder;
    size_t firstVisible=0;
    int scrollOrigin=0;
    int visibleOrigin=0,editorTop=24,editorBottom=24;
    std::optional<int> browseOrigin;
    std::optional<int> lastFocusOrigin;
    WritingHistory history{o.preferences.empty()?std::string{}:o.preferences+".writing"};
    std::uint64_t accountedSeconds=0;
    WritingCounts savedCounts=countWriting(store.original());
    template<typename Counts> uint64_t amount(const Counts& value)const{
        return countMode==CountMode::Words?value.words:
            countMode==CountMode::Characters?value.characters:value.withPunctuation;
    }
    const char* unit()const{
        return countMode==CountMode::Words?tr("字","words"):countMode==CountMode::Characters?tr("字符","chars"):tr("含标点","incl. punctuation");
    }
    bool chartMonthly=false;
    int chartMonth=0,chartYear=0;
    View statsBack=View::Editor;
    void recordWriting(WritingCounts gain={}){
        const auto seconds=std::chrono::duration_cast<std::chrono::seconds>(focusTimer.elapsed(Clock::now())).count();
        const auto duration=std::uint64_t(seconds)-accountedSeconds;
        if(!duration&&!gain.words&&!gain.characters&&!gain.withPunctuation)return;
        const auto date=writingDate(std::time(nullptr));
        if(date.empty())return;
        history.add(date,{duration,gain.words,gain.characters,gain.withPunctuation});
        accountedSeconds=std::uint64_t(seconds);
    }
    unsigned dailyGoal=0;
    void showStats(){
        focusTimer.pause(Clock::now());
        if(view==View::Editor&&modified&&raw.empty()&&!save()){view=View::Editor;return;}
        if(!o.preferences.empty()){
            std::ifstream goals(o.preferences+".goal");
            unsigned value=0;
            if(goals>>value&&value<=999999)dailyGoal=value;
        }
        if(view!=View::Stats)statsBack=view==View::Library?View::Library:View::Editor;
        recordWriting();
        view=View::Stats;notice.clear();
    }
    CountMode countMode;
    std::optional<WritingCounts> counts;
    const std::filesystem::path libraryRoot=initialDirectory(o);
    Battery battery;
    WritingTimer focusTimer;
    Clock::time_point lastInput=Clock::now(),lastSave=lastInput;
    Clock::time_point autosaveAt()const{
        if(!modified||saveBlocked)return Clock::time_point::max();
        return WritingTimer::saveAt(lastInput,lastSave);
    }
    int lh()const{return (o.interfacePx()*14+9)/10;}
    int bodyLh()const{return (o.fontPx*14+9)/10;}
    Measure measure(){return [&](std::string_view s){return display.measure(s);};}
    void changed(){lastInput=Clock::now();if(!inputField()){recoveryDirty=true;}}
    void edited(){if(!modified)lastSave=Clock::now();modified=true;saveBlocked=false;changed();updateEditedLayout();}
    bool naming()const{return view==View::Query||view==View::Rename||view==View::Split||view==View::NewFile||view==View::CopyFile||view==View::NewCard||view==View::NewFolder;}
    bool inputField()const{return naming()||view==View::Find||view==View::ReplaceQuery||view==View::ReplaceWith;}
    bool editorRange(std::string_view text){
        const size_t replaced=selection?std::max(*selection,doc.caret())-std::min(*selection,doc.caret()):0;
        const size_t bytes=doc.text().size()-replaced+text.size();
        if(bytes>1024*1024){flashStatus(tr("已达 1 MiB，未插入，请先分章","1 MiB limit. Split the chapter"));return false;}
        if(bytes>=960*1024&&doc.text().size()<960*1024)flashStatus(tr("已接近 1 MiB，建议分章","Close to 1 MiB. Split soon"));
        if(selection&&*selection!=doc.caret()){
            const auto range=std::minmax({*selection,doc.caret()});
            if(doc.replaceRange(range.first,range.second,text)){selection.reset();return true;}
            return false;
        }
        return doc.insert(text);
    }
    void insert(const std::string& text){
        if(text.empty())return;
        if(inputField()){
            if(field.text().size()+text.size()<=(naming()?120U:480U)){field.insert(text);notice.clear();}
            else notice=tr("输入过长，请缩短","Text too long");
        }else if(editorRange(text))edited();
    }
    static constexpr std::array<InputScheme,7> schemes{
        InputScheme::Full,InputScheme::Sogou,InputScheme::Flypy,InputScheme::Natural,
        InputScheme::Wubi86,InputScheme::Wubi98,InputScheme::Japanese
    };
    int schemeIndex()const{
        return int(std::find(schemes.begin(),schemes.end(),o.scheme)-schemes.begin());
    }
    void openSchemes(){
        schemeBack=inputField()?view:View::Editor;
        schemeBackSelection=selected;
        selected=directInput()?int(schemes.size()):schemeIndex();
        view=View::Schemes;
    }
    void closeSchemes(){
        view=schemeBack;
        selected=schemeBackSelection;
    }
    InputScheme nextInputScheme()const{
        return schemes[(schemeIndex()+1)%schemes.size()];
    }
    bool selectInputScheme(InputScheme scheme){
        if(scheme!=InputScheme::Japanese&&rime.ready()&&!rime.scheme(scheme)){status=tr("输入方案切换失败","Could not change input method");return false;}
        o.scheme=scheme;
        return true;
    }
    Element interfaceSizeButton(int x,int y){
        static const std::array<const char*,3> labels{tr("字号 小","Size S"),tr("字号 中","Size M"),tr("字号 大","Size L")};
        const std::string label=labels[o.interfaceSize];
        const int width=layoutText(label,o.width,measure()).rows.front().width+12;
        return {"interface-size",label,{x,y,width,lh()},68};
    }
    void cycleInterfaceSize(){
        display.setInterfaceSize((o.interfaceSize+1)%int(interfaceFontSizes.size()));
        preferences();
        paint();
    }
    void preferences(){
        if(o.preferences.empty())return;
        std::string error;
        std::ostringstream values;
        const int scheme=int(o.scheme);
        values<<o.fontPx<<' '<<o.percent<<' '<<typewriter<<' '<<o.focus<<' '<<distractionFree<<' '
              <<(english?2:scheme)<<' '<<o.typography;
        if(english)values<<' '<<scheme;
        if(o.interfaceSize)values<<" ui "<<o.interfaceSize;
        values<<'\n';
        if(!atomicFile(o.preferences,values.str(),error))status=tr("写作设置无法保存","Could not save preferences");
    }
    std::optional<Clock::time_point> zoomAt;
    int pendingFontPx=0;
    Clock::time_point zoomBatchStart{};
    void resize(int step){
        const auto now=Clock::now();
        if(!zoomAt)zoomBatchStart=now;
        pendingFontPx=std::clamp((zoomAt?pendingFontPx:o.fontPx)+step,20,64);
        if(pendingFontPx==o.fontPx){zoomAt.reset();return;}
        zoomAt=std::min(now+std::chrono::milliseconds(130),zoomBatchStart+std::chrono::milliseconds(350));
    }
    void applyZoom(){
        if(!zoomAt)return;
        zoomAt.reset();
        browseOrigin.reset();
        if(display.setFontSize(pendingFontPx)){
            updateLayout();preferences();paint(false,true);
        }
    }
    void showSearch(View target){
        finishLiteral();
        view=target;
        fieldEnglish=english;
        field.setText({});
        notice.clear();
        latinWord=false;
    }
    bool findNext(bool fromStart,bool backward=false){
        if(search.empty())return false;
        const auto& body=doc.text();
        std::size_t offset=std::string::npos;
        if(backward){
            auto limit=selection?std::min(*selection,doc.caret()):doc.caret();
            if(limit)offset=body.rfind(search,limit-1);
            if(offset==std::string::npos)offset=body.rfind(search);
        }else{
            offset=body.find(search,fromStart?0:doc.caret());
            if(offset==std::string::npos)offset=body.find(search);
        }
        if(offset==std::string::npos){status=tr("没有找到匹配文字","No matches");return false;}
        selection=offset;
        doc.setCaret(offset+search.size());
        status.clear();
        return true;
    }
    void replaceAll(){
        if(search.empty())return;
        const auto& body=doc.text();
        const auto& replacement=field.text();
        std::string revised;
        size_t from=0, count=0;
        constexpr size_t maxBytes=1024*1024;
        while(true){
            const auto found=body.find(search,from);
            const size_t chunk=(found==std::string::npos?body.size():found)-from;
            if(revised.size()+chunk+(found==std::string::npos?0:replacement.size())>maxBytes){
                notice=tr("替换后的文稿超出大小限制","Replacement exceeds size limit");return;
            }
            revised.append(body,from,chunk);
            if(found==std::string::npos)break;
            revised+=replacement;
            from=found+search.size();
            ++count;
        }
        if(!count){notice=tr("没有找到匹配文字","No matches");return;}
        if(revised!=body&&doc.replaceRange(0,body.size(),revised))edited();
        selection.reset();view=View::Editor;
        status=tr("已替换 ","Replaced ")+std::to_string(count)+tr(" 处"," matches");
    }
    void submitField(){
        if(view==View::ReplaceWith){
            if(!selection||*selection==doc.caret()){notice=tr("没有找到匹配文字","No matches");return;}
            if(editorRange(field.text()))edited();
            else {notice=tr("替换后的文稿超出大小限制","Replacement exceeds size limit");return;}
            view=View::Editor;
            findNext(false);
            return;
        }
        if(field.text().empty()){notice=tr("请输入要查找的文字","Enter search text");return;}
        search=field.text();
        if(!findNext(true)){notice=status;return;}
        if(view==View::ReplaceQuery){view=View::ReplaceWith;field.setText({});notice.clear();}
        else view=View::Editor;
    }
    void showOutline(){
        headings.clear();
        const std::string_view text=doc.text();
        char fence=0;
        size_t fenceWidth=0;
        for(size_t at=0;at<text.size();){
            auto end=text.find('\n',at);
            if(end==std::string_view::npos)end=text.size();
            auto line=text.substr(at,end-at);
            if(!markdownFence(line,fence,fenceWidth)&&!fence){
                const auto indent=line.find_first_not_of(' ');
                if(indent<4){
                    const auto content=line.substr(indent);
                    const auto heading=markdownHeading(content);
                    if(heading.level)
                        headings.push_back({at,std::string((heading.level-1)*2,' ')+
                            std::string(content.substr(heading.start,heading.end-heading.start))});
                }
            }
            at=end+1;
        }
        view=View::Outline;selected=0;notice.clear();
    }
    enum MarkdownStyle : unsigned { Bold=1, Italic=2, Strike=4 };
    struct MarkdownSpan {size_t from,to;unsigned style;};
    struct MarkdownList {
        size_t indent=0,markerEnd=0,body=0,taskBegin=0,taskEnd=0;
        int task=0;
        bool numbered=false;
    };
    static MarkdownList markdownList(std::string_view line){
        MarkdownList item;
        item.indent=std::min(line.find_first_not_of(" \t"),line.size());
        auto content=line.substr(item.indent);
        const auto number=content.find_first_not_of("0123456789");
        size_t mark=0;
        if(!content.empty()&&std::string_view("-*+").find(content.front())!=content.npos)mark=1;
        else if(number>0&&number<=9&&(content[number]=='.'||content[number]==')')){
            mark=number+1;
            item.numbered=true;
        }
        if(!mark||(mark<content.size()&&content[mark]!=' '&&content[mark]!='\t'))return {};
        item.markerEnd=item.indent+mark;
        auto skipSpace=[&](size_t from){return std::min(line.find_first_not_of(" \t",from),line.size());};
        item.body=skipSpace(item.markerEnd);
        const auto task=line.substr(item.body);
        const auto markEnd=task.find(']');
        if(!task.empty()&&task.front()=='['&&markEnd!=task.npos&&
           (markEnd+1==task.size()||task[markEnd+1]==' '||task[markEnd+1]=='\t')){
            const auto state=task.substr(1,markEnd-1);
            if(state=="x"||state=="X")item.task=2;
            else if(state.find_first_not_of(" \t")==state.npos)item.task=1;
            if(item.task){
                item.taskBegin=item.body+1;
                item.taskEnd=item.body+markEnd;
                item.body=skipSpace(item.taskEnd+1);
            }
        }
        return item;
    }
    bool insertNewline(bool plain){
        if(plain||(selection&&*selection!=doc.caret())||markdownRows.empty())return editorRange("\n");
        const std::string_view text=doc.text();
        const auto caret=doc.caret();
        const auto before=text.substr(0,caret);
        const auto newline=before.rfind('\n');
        const auto start=newline==text.npos?0:newline+1;
        const auto line=text.substr(start,text.find('\n',start)-start);
        const auto item=markdownList(line);
        if(!item.markerEnd||caret-start<item.body)return editorRange("\n");

        if(before.find("```")!=text.npos||before.find("~~~")!=text.npos){
            char fence=0;
            size_t width=0;
            for(size_t at=0;at<start;){
                const auto end=text.find('\n',at);
                markdownFence(text.substr(at,end-at),fence,width);
                at=end+1;
            }
            if(fence)return editorRange("\n");
        }
        if(item.body==line.size())return doc.replaceRange(start,start+line.size(),"\n");

        std::string next="\n"+std::string(line.substr(0,item.indent));
        if(item.numbered){
            const auto marker=line.substr(item.indent,item.markerEnd-item.indent);
            const auto number=std::stoul(std::string(marker.substr(0,marker.size()-1)));
            if(number==999999999)return editorRange("\n");
            next+=std::to_string(number+1);
            next+=marker.back();
        }else next+=line[item.indent];
        next+=item.task?" [ ] ":" ";
        return editorRange(next);
    }
    void toggleTask(size_t start){
        // Commit composition before moving any document offsets.
        if(!raw.empty())return;
        const std::string_view text=doc.text();
        if(start>=text.size()||(start&&text[start-1]!='\n'))return;
        const auto item=markdownList(text.substr(start,text.find('\n',start)-start));
        if(!item.task)return;
        const size_t from=start+item.taskBegin,to=start+item.taskEnd;
        const auto caret=doc.caret();
        if(doc.replaceRange(from,to,item.task==2?" ":"x")){
            doc.setCaret(caret>=to?caret-(to-from)+1:caret);
            selection.reset();
            edited();
            paint();
        }
    }
    static int taskBoxSize(int em){return std::max(9,em*3/5);}
    static int taskGutter(int em){return taskBoxSize(em)+std::max(5,em/4);}
    static void paintTaskBox(Scene& frame,const std::string& id,int x,int y,int height,int em,int task,int gray){
        const int side=taskBoxSize(em),top=y+std::max(0,(em-side)/2);
        const int stroke=std::max(1,side/10);
        if(id.rfind("task-hit-",0)==0)
            frame.push_back({id,"",{x, y, taskGutter(em), height}});
        const auto prefix="decoration-"+id;
        frame.push_back({prefix+"-outline","",{x,top,side,side},gray,255,true});
        auto mark=[&](const std::string& part,int left,int upper,int w,int h){
            frame.push_back({prefix+part,"",{x+left,top+upper,w,h},gray,gray});
        };
        mark("-top",0,0,side,stroke);
        mark("-bottom",0,side-stroke,side,stroke);
        mark("-left",0,stroke,stroke,side-2*stroke);
        mark("-right",side-stroke,stroke,stroke,side-2*stroke);
        if(task==2){
            for(int col=side/5;col<side*4/5;++col){
                const int markY=side*2/3-std::abs(col-side/3);
                mark("-check-"+std::to_string(col),col,markY,1,stroke+1);
            }
        }
    }
    struct MarkdownRow {
        std::vector<std::pair<std::string,unsigned>> spans;
        bool quote=false;
        int task=0, boxX=0;
    };
    struct MarkdownHeading {size_t level=0, start=0, end=0;};
    static MarkdownHeading markdownHeading(std::string_view line){
        const auto hashes=std::min(line.find_first_not_of('#'),line.size());
        if(hashes==0||hashes>6||hashes==line.size())return {};
        if(line[hashes]!=' '&&line[hashes]!='\t')return {};
        const auto start=line.find_first_not_of(" \t",hashes);
        if(start==line.npos)return {};
        auto end=line.find_last_not_of(" \t\r")+1;
        auto tail=end;
        while(tail>start&&line[tail-1]=='#')--tail;
        if(tail>start&&(line[tail-1]==' '||line[tail-1]=='\t'))end=line.find_last_not_of(" \t",tail-1)+1;
        return {hashes,start,end};
    }
    static bool escaped(std::string_view text,size_t at){
        size_t count=0;
        while(at&&text[at-1]=='\\'){--at;++count;}
        return count%2!=0;
    }
    static void markdownSpans(std::string_view text,size_t start,size_t end,unsigned style,
                              std::vector<MarkdownSpan>& spans,unsigned depth=0){
        auto emit=[&](size_t from,size_t to){if(from<to)spans.push_back({from,to,style});};
        if(depth==8){emit(start,end);return;}
        size_t plain=start;
        for(size_t i=start;i<end;){
            const char c=text[i];
            if(c=='\\'&&i+1<end&&std::ispunct(static_cast<unsigned char>(text[i+1]))){
                emit(plain,i);plain=++i;++i;continue;
            }
            if(c!='*'&&c!='_'&&c!='~'&&c!='`'){++i;continue;}
            auto open=i++;
            while(i<end&&text[i]==c)++i;
            const auto count=i-open;
            const bool code=c=='`';
            if((!code&&(count>3||(c=='~'&&count<2)))||i==end||
               (!code&&std::isspace(static_cast<unsigned char>(text[i]))))continue;
            if(c=='_'&&open>start&&std::isalnum(static_cast<unsigned char>(text[open-1])))continue;
            const auto token=text.substr(open,count);
            auto close=text.find(token,i);
            while(close!=text.npos&&close+count<=end){
                if(close>i&&text[close-1]!=c&&(close+count==end||text[close+count]!=c)&&
                   (code||(!escaped(text,close)&&!std::isspace(static_cast<unsigned char>(text[close-1]))&&
                   !(c=='_'&&close+count<end&&std::isalnum(static_cast<unsigned char>(text[close+count]))))))break;
                close=text.find(token,close+count);
            }
            if(close==text.npos||close+count>end)continue;
            emit(plain,open);
            if(code)emit(i,close);
            else{
                const unsigned flags=c=='~'?Strike:count==1?Italic:count==2?Bold:Bold|Italic;
                markdownSpans(text,i,close,style|flags,spans,depth+1);
            }
            plain=i=close+count;
        }
        emit(plain,end);
    }
    static bool markdownFence(std::string_view line,char& fence,size_t& width){
        const auto lead=line.find_first_not_of(' ');
        if(lead>=4||lead>=line.size())return false;
        const char marker=line[lead];
        if(marker!='`'&&marker!='~')return false;
        const auto end=std::min(line.find_first_not_of(marker,lead),line.size());
        const size_t run=end-lead;
        if(run<3)return false;
        const auto rest=line.substr(end);
        if(fence){
            if(marker!=fence||run<width||rest.find_first_not_of(" \t\r")!=rest.npos)return false;
            fence=0;
        }else{
            if(rest.find(line.substr(lead,run))!=rest.npos)return false;
            fence=marker;width=run;
        }
        return true;
    }
    std::vector<MarkdownRow> markdownRows;
    std::string laidOut;
    void updateEditedLayout(){
        const std::string_view before=laidOut,after=doc.text();
        // Fence state can propagate past an edit. Reparse those documents in full.
        const auto fenced=[](std::string_view text){
            return text.find("```")!=text.npos||text.find("~~~")!=text.npos;
        };
        if(fenced(before)||fenced(after)){counts.reset();updateLayout();return;}
        size_t prefix=0,start=0;
        while(prefix<std::min(before.size(),after.size())&&before[prefix]==after[prefix]){
            if(before[prefix++]=='\n')start=prefix;
        }
        size_t tail=0,keep=0;
        while(tail<std::min(before.size(),after.size())-prefix&&
              before[before.size()-1-tail]==after[after.size()-1-tail]){
            if(before[before.size()-1-tail]=='\n')keep=tail+1;
            ++tail;
        }
        const auto oldEnd=before.size()-keep,newEnd=after.size()-keep;
        const auto part=after.substr(start,newEnd-start);
        if(counts){
            const auto removed=countWriting(before.substr(start,oldEnd-start)),added=countWriting(part);
            counts->words=counts->words-removed.words+added.words;
            counts->characters=counts->characters-removed.characters+added.characters;
            counts->withPunctuation=counts->withPunctuation-removed.withPunctuation+added.withPunctuation;
        }
        auto& rows=layout.rows;
        size_t first=0;
        while(first<rows.size()&&rows[first].start<start)++first;
        size_t end=first;
        while(end<rows.size()&&rows[end].start<=oldEnd)++end;
        auto chunk=layoutText(part,o.width-72,bodyMeasure(),{paragraphIndent(),display.measure("中",true),true,false});
        auto shift=[](Row& row,size_t from,size_t to){
            row.start=row.start-from+to;row.end=row.end-from+to;
            for(auto& stop:row.stops)stop.byte=stop.byte-from+to;
        };
        for(auto& row:chunk.rows)shift(row,0,start);
        if(newEnd!=oldEnd)for(size_t i=end;i<rows.size();++i)shift(rows[i],oldEnd,newEnd);
        rows.erase(rows.begin()+first,rows.begin()+end);
        rows.insert(rows.begin()+first,std::make_move_iterator(chunk.rows.begin()),std::make_move_iterator(chunk.rows.end()));
        const size_t from=first?first-1:0;
        int y=bodyOffsets[from];
        bodyOffsets.resize(rows.size());
        for(size_t i=from;i<rows.size();++i){bodyOffsets[i]=y;y+=rowAdvance(rows,i);}
        laidOut=doc.text();
        if(!markdownRows.empty()){
            markdownRows.erase(markdownRows.begin()+first,markdownRows.begin()+end);
            markdownRows.insert(markdownRows.begin()+first,chunk.rows.size(),MarkdownRow{});
            formatMarkdown(first,first+chunk.rows.size());
        }
    }
    void updateLayout(){
        laidOut=doc.text();
        layout=layoutText(doc.text(),o.width-72,bodyMeasure(),{paragraphIndent(),display.measure("中",true),true,false});
        bodyOffsets.clear();
        int y=0;
        for(size_t i=0;i<layout.rows.size();++i){bodyOffsets.push_back(y);y+=rowAdvance(layout.rows,i);}
        markdownRows.clear();
        auto ext=std::filesystem::path(o.file).extension().string();
        if(ext!=".md")return;
        markdownRows.resize(layout.rows.size());
        formatMarkdown(0,layout.rows.size());
    }
    void formatMarkdown(size_t begin,size_t limit){
        char fence=0;
        size_t fenceWidth=0;
        const std::string_view source=doc.text();
        for(size_t i=begin;i<limit;){
            const size_t start=layout.rows[i].start;
            auto end=source.find('\n',start);
            if(end==std::string_view::npos)end=source.size();
            size_t next=i+1;
            while(next<layout.rows.size()&&layout.rows[next].start<=end&&layout.rows[next].start>start)++next;
            auto line=source.substr(start,end-start);
            if(!markdownFence(line,fence,fenceWidth)&&!fence){
                const auto lead=std::min(line.find_first_not_of(" \t"),line.size());
                const auto content=line.substr(lead);
                const auto heading=markdownHeading(content);
                const bool quote=!content.empty()&&content.front()=='>';
                size_t from=heading.level?lead+heading.start:0;
                size_t to=heading.level?lead+heading.end:line.size();
                if(quote)from=std::min(lead+1+(content.substr(1,1)==" "),to);
                const auto list=markdownList(content);
                const bool task=!quote&&!heading.level&&list.task&&lead+list.body<=layout.rows[i].end-start;
                if(task)from=lead+list.body;
                std::vector<MarkdownSpan> spans;
                markdownSpans(line,from,to,heading.level?Bold:0u,spans);
                const bool styled=quote||heading.level||task||spans.size()>1||
                    (!spans.empty()&&(spans.front().style||spans.front().from!=from||spans.front().to!=to));
                if(styled)for(size_t n=i;n<next;++n){
                    auto& target=markdownRows[n];
                    target.quote=quote;
                    const auto& row=layout.rows[n];
                    if(task&&n==i){
                        const auto xAt=[&](size_t offset){
                            const auto stop=std::lower_bound(row.stops.begin(),row.stops.end(),start+offset,
                                [](const Stop& point,size_t byte){return point.byte<byte;});
                            return stop==row.stops.end()?row.width:stop->x;
                        };
                        target.task=list.task;
                        target.boxX=xAt(lead)-row.indent;
                    }
                    for(const auto& span:spans){
                        const size_t first=std::max(span.from,row.start-start),last=std::min(span.to,row.end-start);
                        if(first<last)target.spans.emplace_back(line.substr(first,last-first),span.style);
                    }
                }
            }
            i=next;
        }
    }
    // A capital U is never passed to the ordinary pinyin or Wubi speller.
    bool learning()const{return isWubi(o.scheme)&&!raw.empty()&&raw.front()=='z'&&!wubiHints.empty();}
    KanjiDictionary japanese;
    bool japaneseActive()const{return o.scheme==InputScheme::Japanese&&!raw.empty();}
    bool radicalActive()const{return japaneseActive()||(!raw.empty()&&raw.front()=='U')||learning();}
    std::vector<std::string> wubiHints;
    bool loadWubiHints(){
        if(!wubiHints.empty())return true;
        std::ifstream file(o.shared+"/wubi-hints.tsv");
        std::string row;
        while(std::getline(file,row))wubiHints.push_back(row);
        if(!file.eof())wubiHints.clear();
        return !wubiHints.empty();
    }
    size_t radicalCursor=1;
    std::vector<std::string> radicals,readingHints;
    bool loadRadicals(){
        if(!radicals.empty())return true;
        std::ifstream file(o.shared+"/radicals.tsv");
        std::string row;
        while(std::getline(file,row))radicals.push_back(row);
        if(!file.eof())radicals.clear();
        return !radicals.empty();
    }
    Composition radicalPage(int offset,int count){
        Composition page{raw,raw,{},false,radicalCursor};
        readingHints.clear();
        if(japaneseActive()){
            const auto& words=japanese.lookup(o.root,raw);
            for(int i=offset;i<int(words.size())&&i<offset+count;++i)page.candidates.push_back(words[i]);
            page.more=offset+count<int(words.size());
            return page;
        }
        if(raw.size()==1)return page;
        const auto prefix=raw.substr(1)+"\t";
        const auto& table=learning()?wubiHints:radicals;
        auto it=std::lower_bound(table.begin(),table.end(),prefix,[](const auto& row,const auto& key){
            return row.compare(0,key.size(),key)<0;
        });
        for(;it!=table.end()&&it->compare(0,prefix.size(),prefix)==0;++it){
            const auto split=it->find('\t',prefix.size());
            if(split==std::string::npos)continue;
            auto hint=it->substr(split+1);
            if(learning()){
                const auto tab=hint.find('\t');
                if(tab==hint.npos)continue;
                hint=o.scheme==InputScheme::Wubi86?hint.substr(0,tab):hint.substr(tab+1);
                if(hint.empty())continue;
            }
            if(offset>0){--offset;continue;}
            if(int(page.candidates.size())==count){page.more=true;break;}
            page.candidates.push_back(it->substr(prefix.size(),split-prefix.size()));
            readingHints.push_back(hint);
        }
        return page;
    }
    size_t spellingCaret()const{
        // Rime leaves the unedited suffix verbatim after the UTF-8 display cursor.
        if(!available||composition.raw!=raw)return raw.size();
        return raw.size()-std::min(raw.size(),composition.preedit.size()-composition.cursor);
    }
    void resetCandidates(){candidatePages.resize(1);}
    void turnCandidates(bool forward){
        if(forward){
            const auto next=candidatePages.back()+int(composition.candidates.size());
            if(composition.more&&next>candidatePages.back()&&next<=4096&&
               (radicalActive()||(available&&!rime.snapshot(next,1).candidates.empty())))candidatePages.push_back(next);
        }else if(candidatePages.size()>1)candidatePages.pop_back();
    }
    void clear(){rime.clear();raw.clear();resetCandidates();changed();}
    void drain(){auto s=rime.snapshot();auto text=rime.commit();raw=s.raw;if(raw.empty()&&rime.correcting())rime.clear();insert(text);}
    void select(int slot){
        if(slot<0||slot>=int(composition.candidates.size()))return;
        if(radicalActive()){
            const auto glyph=composition.candidates[slot];
            raw.clear();resetCandidates();insert(glyph);changed();return;
        }
        if(!available)return;
        const auto& picked=composition.candidates[slot];
        if(!rime.select(candidatePages.back()+slot))return;
        drain();resetCandidates();
        if(!raw.empty()&&!isWubi(o.scheme)){
            // Rime may keep a converted phrase plus an unrecognised suffix.
            // Split only when the suffix matches the original keys byte for byte.
            auto pending=rime.snapshot();
            if(pending.candidates.empty()&&pending.preedit.rfind(picked,0)==0){
                auto tail=pending.preedit.substr(picked.size());
                if(tail.size()<raw.size()&&raw.compare(raw.size()-tail.size(),tail.size(),tail)==0){
                    insert(picked);
                    rime.clear();raw=tail;
                    for(unsigned char c:tail){
                        if(!rime.process(c)){rime.clear();available=false;break;}
                    }
                    if(available)drain();
                }
            }
        }
        changed();
    }
    void finishLiteral(){
        if(raw.empty())return;
        if(japaneseActive()){auto value=kana(raw);clear();insert(value);return;}
        // ExpressEditor preserves already confirmed segments on Return.
        if(!radicalActive()&&available&&!isWubi(o.scheme)&&rime.process(0xff0d)){
            drain();resetCandidates();if(raw.empty())return;
        }
        auto text=raw;rime.clear();raw.clear();resetCandidates();insert(text);
    }
    void finish(){if(radicalActive()){finishLiteral();return;}for(int i=0;i<64&&!raw.empty()&&available;i++){composition=rime.snapshot();if(composition.candidates.empty())break;if(!rime.select(0))break;drain();}if(!raw.empty())finishLiteral();}
    const std::vector<std::string>& commands()const{
        static const std::vector<std::string> values={
            tr("打开文稿    Ctrl+O","Open    Ctrl+O"),tr("新建文稿    Ctrl+N","New    Ctrl+N"),tr("屏幕方向    Ctrl+G","Orientation    Ctrl+G"),
            tr("专注模式","Focus mode"),tr("打字机滚动","Typewriter scrolling"),tr("淡化非当前行","Dim other lines"),tr("输入方案","Input method"),tr("保存文稿","Save"),
            tr("清屏刷新    Ctrl+R","Refresh    Ctrl+R"),tr("保存并退出    Ctrl+Q","Save & quit    Ctrl+Q"),
            tr("查找文字    Ctrl+F","Find    Ctrl+F"),tr("查找并替换    Ctrl+H","Replace    Ctrl+H"),tr("文稿大纲    Ctrl+Shift+O","Outline    Ctrl+Shift+O"),
            tr("另存一份    Ctrl+Shift+S","Save as    Ctrl+Shift+S"),tr("放大字号    Ctrl+=","Larger text    Ctrl+="),tr("缩小字号    Ctrl+-","Smaller text    Ctrl+-"),tr("重新连接输入引擎","Restart input engine"),
            tr("素材卡片库    Ctrl+Shift+M","Cards    Ctrl+Shift+M"),tr("保存选区或当前段为素材","Save selection or paragraph as card"),tr("阅读预览    Ctrl+B","Read    Ctrl+B"),tr("排版样式","Typography"),tr("字体 · Kindle 已安装字体","Fonts"),tr("Obsidian 局域网互传","Obsidian Wi-Fi transfer"),
            tr("打字机位置 (%)","Typing position (%)"),tr("写作统计","Writing stats"),tr("文稿工具  ›","Document tools  ›"),tr("显示与输入  ›","Display & input  ›"),tr("维护  ›","Maintenance  ›"),tr("历史版本","History"),tr("保存重要版本","Save version"),tr("章节顺序与合稿","Arrange & merge chapters"),tr("从光标处分章","Split at cursor"),tr("对照回传稿    Ctrl+D","Compare revision    Ctrl+D"),tr("添加书签    Ctrl+K","Bookmark    Ctrl+K"),tr("文稿书签    Ctrl+Shift+K","Bookmarks    Ctrl+Shift+K"),tr("使用帮助    Ctrl+/","Help    Ctrl+/"),tr("删除当前文稿…","Delete document…"),tr("刷新策略","Refresh mode"),tr("候选位置","Candidates")
        };
        return values;
    }
    const std::vector<int>& menuItems()const{
        static const std::vector<int> groups[]={
            {0,1,7,22,24,25,26,27,35,9},
            {10,11,12,13,17,18,19,28,29,30,31,32,33,34,36},
            {2,3,4,23,5,6,14,15,20,21,37,38},
            {8,16}
        };
        return groups[menuGroup];
    }
    int shelfCapacity()const{return std::max(1,visiblePanelRows()-2);}
    bool libraryWorkspace()const{return view==View::Library||view==View::MoveDocument;}
    int libraryRowStep()const{return lh()+24;}
    int visiblePanelRows()const{
        const int height=o.height-(screenMode()?lh()+24:0);
        if(libraryWorkspace())return std::max(1,(height-80-3*lh())/libraryRowStep());
        return std::max(1,(height-2*24)/lh()-3);
    }
    static std::filesystem::path initialDirectory(const Options& options){
        auto path=options.library.empty()?std::filesystem::path(options.file).parent_path():
            std::filesystem::path(options.library);
        path=std::filesystem::absolute(path.empty()?".":path).lexically_normal();
        return path.filename().empty()&&path.has_relative_path()?path.parent_path():path;
    }
    std::filesystem::path documentDirectory()const{
        return libraryFolder.empty()?libraryRoot:libraryFolder;
    }
    std::filesystem::path cardDirectory()const{
        return o.library.empty()?libraryRoot/"素材":libraryRoot.parent_path()/"cards";
    }
    bool safeFolder(const std::filesystem::path& path)const{
        const auto relative=path.lexically_relative(libraryRoot);
        if(relative.empty()||*relative.begin()=="..")return false;
        std::error_code error;
        const auto root=std::filesystem::canonical(libraryRoot,error);
        if(error)return false;
        const auto actual=std::filesystem::canonical(path,error);
        return !error&&(path==libraryRoot?actual==root:actual.lexically_relative(root)==relative);
    }
#include "workspace.inc"
    static bool folder(const Path& path){
        std::error_code error;
        return std::filesystem::is_directory(std::filesystem::symlink_status(path,error));
    }
    static bool under(const Path& path,const Path& parent){
        const auto relative=path.lexically_relative(parent);
        return !relative.empty()&&*relative.begin()!="..";
    }
    void relocateOpenFile(const Path& from,const Path& to,bool trash){
        const auto active=currentFile();
        if(active!=from&&!(folder(to)&&under(active,from)))return;
        if(!trash&&documentTrashed)return;
        o.file=(active==from?to:to/active.lexically_relative(from)).string();
        store.setPath(o.file);
        if(trash){
            documentTrashed=true;
            doc.setText({});counts.reset();selection.reset();recoveryBytes.reset();recoveryDirty=false;
            updateLayout();
        }
    }
    bool manageable()const{
        if(view!=View::Library||size_t(selected)>=files.size())return false;
        std::error_code error;
        const auto& path=files[size_t(selected)];
        if(path==libraryFolder.parent_path())return false;
        const auto kind=std::filesystem::symlink_status(path,error);
        return std::filesystem::is_regular_file(kind)||std::filesystem::is_directory(kind);
    }
    void manageSelected(bool trash){
        if(!manageable())return;
        managedFile=files[size_t(selected)];
        if(trash){trashBack=View::Library;view=View::TrashDocument;notice.clear();return;}
        moveOrigin=libraryFolder;
        showLibrary(false,true);
    }
    View trashBack=View::Library;
    std::vector<Path> batchActions;
    bool finalTrash=false;
    void beginBatchAction(bool trash){
        if(picked.empty()){notice=tr("请先勾选文稿或文件夹","Select files or folders first");return;}
        // Moving a directory carries all descendants, including recovery files.
        for(const auto& path:picked){
            auto parent=path.parent_path();
            while(parent!=libraryRoot&&parent.has_relative_path()&&!picked.count(parent))
                parent=parent.parent_path();
            if(!picked.count(parent))batchActions.push_back(path);
        }
        moveOrigin=libraryFolder;
        picking=false;notice.clear();finalTrash=false;
        if(trash){view=View::TrashDocument;selected=0;}
        else showLibrary(false,true);
    }
    void returnToPicks(){
        libraryFolder=moveOrigin;
        batchActions.clear();picking=true;showLibrary();
    }
    bool moveItem(const Path& source,bool trash){
        const bool directory=folder(source);
        if(directory&&!trash&&under(libraryFolder,source)){notice=tr("不能移入自身或子文件夹","Cannot move into itself or a subfolder");return false;}
        if(!documentTrashed&&under(currentFile(),source))checkpoint();
        auto destination=trash?source.parent_path():libraryFolder;
        if(trash){
            const auto trashRoot=libraryRoot/".trash";
            std::error_code error;
            std::filesystem::create_directory(trashRoot,error);
            if(!safeFolder(trashRoot)){notice=tr("无法打开废纸篓","Cannot open Trash");return false;}
            std::string pattern=(trashRoot/"文稿-XXXXXX").string();
            if(!mkdtemp(pattern.data())){notice=tr("无法创建废纸篓项目","Cannot create Trash entry");return false;}
            destination=pattern;
        }
        const auto target=destination/source.filename();
        std::string error;
        if(trash&&!atomicFile((destination/".origin").string(),source.parent_path().lexically_relative(libraryRoot).string(),error)){
            std::error_code ignored;std::filesystem::remove(destination,ignored);
            notice=tr("无法保存恢复路径","Cannot save restore path");return false;
        }
        if(!(directory?moveFolder:moveDocument)(source.string(),target.string(),error)){
            if(trash){
                std::error_code ignored;
                std::filesystem::remove(destination/".origin",ignored);
                std::filesystem::remove(destination,ignored);
            }
            notice=error;return false;
        }

        relocateOpenFile(source,target,trash);
        return true;
    }
    void completeFileAction(bool trash){
        if(!preserveCurrent())return;
        if(!safeFolder(libraryFolder)){notice=tr("无法访问文稿目录","Folder unavailable");return;}
        if(batchActions.empty()){
            if(!safeFolder(managedFile.parent_path())){notice=tr("无法访问文稿目录","Folder unavailable");return;}
            if(!moveItem(managedFile,trash))return;
            if(trash)libraryFolder=managedFile.parent_path();
            showLibrary();
            notice=trash?tr("已移入废纸篓","Moved to Trash"):tr("文稿已移动","Moved");
            return;
        }
        std::set<std::string> names;
        for(const auto& path:batchActions){
            if(!safeFolder(path.parent_path())||(!regular(path)&&!folder(path))){
                notice=tr("所选项目已变动，请取消后重选","Selection changed. Select again");return;
            }
            if(trash)continue;
            if(folder(path)&&under(libraryFolder,path)){notice=tr("不能移入自身或子文件夹","Cannot move into itself or a subfolder");return;}
            auto name=path.filename().string();
            for(auto& ch:name)if(ch>='A'&&ch<='Z')ch=char(ch-'A'+'a');
            if(!names.insert(name).second||(path.parent_path()!=libraryFolder&&reservedName(libraryFolder/path.filename()))){
                notice=tr("同名冲突，未移动：","Name in use. Skipped ")+path.filename().string();return;
            }
        }
        size_t done=0,skipped=0;
        for(const auto& path:batchActions){
            if(!trash&&path.parent_path()==libraryFolder){++skipped;continue;}
            if(!moveItem(path,trash)){
                auto error=notice;
                if(!safeFolder(moveOrigin))moveOrigin=libraryRoot;
                returnToPicks();
                notice=tr("完成 ","Completed ")+std::to_string(done)+tr(" 项，已停止："," items. Stopped at ")+error;
                return;
            }
            ++done;
            for(auto it=picked.begin();it!=picked.end();){
                if(under(*it,path))it=picked.erase(it);else ++it;
            }
        }
        batchActions.clear();picked.clear();
        if(!safeFolder(libraryFolder))libraryFolder=libraryRoot;
        showLibrary();
        notice=std::string(trash?tr("已移入废纸篓 ","Trashed "):tr("已移动 ","Moved "))+std::to_string(done)+tr(" 项"," items");
        if(skipped)notice+=tr("，原位跳过 ",", already here ")+std::to_string(skipped)+tr(" 项"," items");
    }
    struct LibraryDetails {
        bool directory=false;
        uint64_t files=0,folders=0,words=0;
        std::size_t snapshots=0;
        std::string modified;
        bool complete=true;
    };
    std::map<Path,LibraryDetails> libraryDetails;
    static bool documentEntry(const Path& path){
        return path.extension()==".md"||path.extension()==".txt";
    }
    void addDocumentWords(LibraryDetails& details,const Path& path){
        try{details.words+=amount(countWriting(DocumentStore(path.string()).original()));}
        catch(const std::exception&){details.complete=false;}
    }
    const LibraryDetails& detailsFor(const Path& path){
        auto [it,inserted]=libraryDetails.try_emplace(path);
        auto& details=it->second;
        if(!inserted)return details;
        details.directory=folder(path);
        if(details.directory){
            std::error_code error;
            const auto flags=std::filesystem::directory_options::skip_permission_denied;
            for(std::filesystem::recursive_directory_iterator entry(path,flags,error),end;
                !error&&entry!=end;entry.increment(error)){
                const auto& child=entry->path();
                const auto name=child.filename().string();
                if(name.empty()||name.front()=='.'||!validUtf8(name)){
                    entry.disable_recursion_pending();
                    continue;
                }
                std::error_code kindError;
                const auto kind=entry->symlink_status(kindError);
                if(kindError){details.complete=false;entry.disable_recursion_pending();}
                else if(std::filesystem::is_directory(kind))++details.folders;
                else if(std::filesystem::is_regular_file(kind)&&documentEntry(child)){
                    ++details.files;
                    addDocumentWords(details,child);
                }
            }
            if(error)details.complete=false;
        }else{
            addDocumentWords(details,path);
            details.snapshots=versions(loadState(path).id).size();
            struct stat info{};
            if(lstat(path.c_str(),&info)==0&&S_ISREG(info.st_mode)){
                std::tm edited{},today{};
                const auto now=std::time(nullptr);
                if(localtime_r(&info.st_mtime,&edited)&&localtime_r(&now,&today)){
                    char stamp[24]{};
                    if(std::strftime(stamp,sizeof(stamp),edited.tm_year==today.tm_year?"%m-%d %H:%M":"%Y-%m-%d",&edited))
                        details.modified=stamp;
                }
            }
        }
        return details;
    }
    enum class LibraryIcon { Page, Folder, Words, Clock, Snapshots };
    static void paintLibraryIcon(Scene& frame,const std::string& id,LibraryIcon icon,int x,int y,int size,int gray){
        int piece=0;
        auto bar=[&](int left,int top,int right,int bottom){
            const int dx=left*size/12,dy=top*size/12;
            frame.push_back({id+"-icon-"+std::to_string(piece++),"",
                {x+dx,y+dy,std::max(1,right*size/12-dx),std::max(1,bottom*size/12-dy)},gray,gray});
        };
        auto outline=[&](int left,int top,int right,int bottom){
            bar(left,top,right,top+1);bar(left,bottom-1,right,bottom);
            bar(left,top+1,left+1,bottom-1);bar(right-1,top+1,right,bottom-1);
        };
        switch(icon){
            case LibraryIcon::Folder:outline(0,3,12,11);bar(1,1,6,2);bar(1,2,2,3);bar(5,2,6,3);break;
            case LibraryIcon::Page:outline(2,0,10,12);bar(4,4,8,5);bar(4,7,8,8);break;
            case LibraryIcon::Words:bar(1,2,11,3);bar(1,5,9,6);bar(1,8,7,9);break;
            case LibraryIcon::Clock:
                bar(3,0,9,1);bar(3,11,9,12);bar(0,3,1,9);bar(11,3,12,9);
                bar(1,1,3,3);bar(9,1,11,3);bar(1,9,3,11);bar(9,9,11,11);
                bar(5,3,6,7);bar(6,6,9,7);break;
            case LibraryIcon::Snapshots:outline(0,3,9,12);bar(3,0,12,1);bar(11,1,12,9);break;
        }
    }
    void paintLibraryRow(Scene& frame,const std::string& id,const std::string& title,Rect box,
                         const LibraryDetails* details,bool selected){
        const int fg=0,bg=selected?221:255;
        frame.push_back({id,"",box,fg,bg});
        const auto decoration="decoration-"+id;
        const int y=box.y+(box.height-o.interfacePx())/2;
        const int textHeight=box.y+box.height-y;
        const int nameWidth=details?box.width/2:box.width;
        const auto name=layoutText(title,std::max(1,nameWidth-20),measure()).rows.front();
        const int nameX=box.x+10;
        frame.push_back({decoration+"-title",name.text,{nameX,y,box.x+nameWidth-nameX,textHeight},fg,bg});
        if(!details)return;
        using Icon=LibraryIcon;
        const auto words=details->complete?std::to_string(details->words):"—";
        const std::array<std::pair<Icon,std::string>,3> values=details->directory
            ?std::array<std::pair<Icon,std::string>,3>{{{Icon::Page,std::to_string(details->files)},
                                                      {Icon::Folder,std::to_string(details->folders)},{Icon::Words,words}}}
            :std::array<std::pair<Icon,std::string>,3>{{{Icon::Words,words},
                                                      {Icon::Clock,details->modified.empty()?"—":details->modified},
                                                      {Icon::Snapshots,std::to_string(details->snapshots)}}};
        const int icon=std::max(10,o.interfacePx()*3/5),gap=std::max(5,icon/3);
        const int right=box.x+box.width;
        const int area=box.width-nameWidth;
        const int edges[]={box.x+nameWidth, right-area*7/10, right-area/4, right};
        for(size_t i=0;i<values.size();++i){
            const int span=edges[i+1]-edges[i];
            if(span<icon+gap+12)continue;
            const auto& [kind,value]=values[i];
            const auto fitted=layoutText(value,span-icon-gap-8,measure()).rows.front();
            if(fitted.text!=value)continue;
            const int left=edges[i]+(span-icon-gap-fitted.width)/2;
            const auto key=decoration+"-value-"+std::to_string(i);
            paintLibraryIcon(frame,key,kind,left,box.y+(box.height-icon)/2,icon,fg);
            frame.push_back({key,value,{left+icon+gap,y,edges[i+1]-left-icon-gap,textHeight},fg,bg});
        }
    }
    int libraryOrder=0;
    void changeOrder(){
        const Path current=size_t(selected)<files.size()?files[size_t(selected)]:Path{};
        libraryOrder=(libraryOrder+1)%4;
        showLibrary();
        auto pos=std::find(files.begin(),files.end(),current);
        if(pos!=files.end())selected=int(pos-files.begin());
        std::string error;
        if(!o.preferences.empty()&&!atomicFile(o.preferences+".sort",std::to_string(libraryOrder)+"\n",error))
            notice=tr("排序设置无法保存","Could not save sort order");
        paint();
    }
    void showLibrary(bool cards=false,bool moving=false){
        finishLiteral();
        if(!cards&&modified&&!save()){view=View::Editor;return;}
        if(view==View::Editor)checkpoint();
        view=moving?View::MoveDocument:cards?View::Cards:View::Library;selected=0;notice.clear();files.clear();
        libraryDetails.clear();
        std::error_code error;
        const auto current=std::filesystem::absolute(o.file).lexically_normal();
        if(!cards&&libraryFolder.empty())libraryFolder=libraryRoot;
        const auto directory=cards?cardDirectory():documentDirectory();
        if(cards){
            std::filesystem::create_directories(directory,error);
            if(error){notice=tr("无法访问素材卡片目录","Cards folder unavailable");return;}
        }
        std::vector<std::filesystem::path> folders;
        const std::filesystem::directory_iterator end;
        for(std::filesystem::directory_iterator it(directory.empty()?".":directory,error);!error&&it!=end;it.increment(error)){
            const auto& path=it->path();
            const auto name=path.filename().string();
            std::error_code itemError;
            if(name.empty()||name[0]=='.'||!validUtf8(name))continue;
            const auto kind=it->symlink_status(itemError);
            if(!cards&&std::filesystem::is_directory(kind))folders.push_back(path);
            else if(!moving&&std::filesystem::is_regular_file(kind)&&documentEntry(path))
                files.push_back(path);
        }
        // Read timestamps once, never perform file I/O inside the comparator.
        const int order=cards?0:libraryOrder;
        auto sortGroup=[order](std::vector<Path>& entries){
            using Time=std::filesystem::file_time_type;
            std::map<Path,Time> modified;
            if(order==1||order==2)for(const auto& entry:entries){
                std::error_code ec;
                auto stamp=std::filesystem::last_write_time(entry,ec);
                if(!ec)modified.emplace(entry,stamp);
            }
            std::sort(entries.begin(),entries.end(),[&](const Path& a,const Path& b){
                if(!modified.empty()){
                    auto x=modified.find(a),y=modified.find(b);
                    if((x==modified.end())!=(y==modified.end()))return x!=modified.end();
                    if(x!=modified.end()&&x->second!=y->second)
                        return order==1?x->second>y->second:x->second<y->second;
                }
                return order==3?a>b:a<b;
            });
        };
        sortGroup(files);
        sortGroup(folders);
        files.insert(files.begin(),folders.begin(),folders.end());
        if(!cards&&directory!=libraryRoot)files.insert(files.begin(),directory.parent_path());
        auto active=std::find(files.begin(),files.end(),current);
        if(active!=files.end())selected=static_cast<int>(active-files.begin());
        if(error)notice=cards?tr("无法读取素材卡片目录","Cannot read cards folder"):tr("无法读取文稿目录","Cannot read documents");
    }
    struct Paragraph {std::size_t start,end;};
    std::vector<Paragraph> paragraphs()const{
        const std::string_view text=doc.text();
        std::vector<Paragraph> result;
        bool open=false;
        for(size_t at=0;at<text.size();){
            auto end=text.find('\n',at);
            if(end==std::string_view::npos)end=text.size();
            const bool blank=text.substr(at,end-at).find_first_not_of(" \t\r")==std::string_view::npos;
            if(!blank){
                if(open)result.back().end=end;
                else result.push_back({at,end});
            }
            open=!blank;
            at=end+1;
        }
        return result;
    }
    void moveParagraph(int direction){
        auto blocks=paragraphs();
        auto block=std::find_if(blocks.begin(),blocks.end(),[&](const Paragraph& item){
            return item.start<=doc.caret()&&doc.caret()<=item.end;
        });
        if(block==blocks.end())return;
        const auto index=block-blocks.begin();
        const auto other=index+direction;
        if(other<0||static_cast<size_t>(other)>=blocks.size())return;
        const auto first=blocks[size_t(std::min(index,other))],second=blocks[size_t(std::max(index,other))];
        const auto& text=doc.text();
        const auto gap=text.substr(first.end,second.start-first.end);
        const auto replacement=text.substr(second.start,second.end-second.start)+gap+text.substr(first.start,first.end-first.start);
        const auto position=doc.caret()-block->start+(direction<0?first.start:first.start+second.end-second.start+gap.size());
        if(doc.replaceRange(first.start,second.end,replacement)){
            doc.setCaret(position);selection.reset();edited();
        }
    }
    void beginCard(){
        finishLiteral();
        cardText.clear();
        if(selection&&*selection!=doc.caret()){
            const auto bounds=std::minmax({*selection,doc.caret()});
            cardText=doc.text().substr(bounds.first,bounds.second-bounds.first);
        }else{
            const auto blocks=paragraphs();
            auto block=std::find_if(blocks.begin(),blocks.end(),[&](const Paragraph& item){
                return item.start<=doc.caret()&&doc.caret()<=item.end;
            });
            if(block!=blocks.end())cardText=doc.text().substr(block->start,block->end-block->start);
        }
        view=View::NewCard;latinWord=false;fieldEnglish=true;field.setText({});notice.clear();
        if(cardText.empty())notice=tr("当前段为空","Empty paragraph");
    }
    void insertCard(const std::filesystem::path& path){
        try{
            DocumentStore card(path.string());
            if(card.original().empty()){notice=tr("此素材为空","Empty card");return;}
            if(!editorRange(card.original())){notice=tr("无法插入素材，文稿可能已达大小限制","Cannot insert. Check document size");return;}
            view=View::Editor;
            edited();
        }catch(const std::exception& error){
            notice=tr("无法读取此素材","Cannot read card");
            std::cerr<<"Read material card: "<<error.what()<<'\n';
        }
    }
    void beginNew(bool copy=false){
        finishLiteral();
        newFileBack=view==View::Library?View::Library:View::Editor;
        view=copy?View::CopyFile:View::NewFile;latinWord=false;fieldEnglish=true;field.setText({});notice.clear();
    }
    bool preserveCurrent(){
        finishLiteral();
        if(!modified||save())return true;
        notice=tr("当前文稿保存失败","Cannot save current file");
        return false;
    }
    void openDocument(const std::filesystem::path& path,bool recover=false){
        if(!preserveCurrent())return;
        checkpoint();
        try{
            DocumentStore next(path.string());
            const auto pending=next.pendingRecovery();
            if(pending&&!recover){
                pendingPath=path;view=View::Recover;notice.clear();return;
            }
            doc.setText(pending?*pending:next.original());
            doc.setCaret(doc.text().size());
            store=std::move(next);
            savedCounts=countWriting(store.original());
            o.file=path.string();
            documentTrashed=false;
            recoveryBytes=pending;
            modified=pending.has_value();
            recoveryDirty=false;
            status.clear();notice.clear();counts.reset();selection.reset();search.clear();focusTimer.pause(Clock::now());scrollOrigin=0;
            lastSave=Clock::now();
            resumePosition();view=View::Editor;updateLayout();
            std::cerr<<"Editor document loaded; bytes="<<doc.text().size()<<'\n';
        }catch(const std::exception& error){
            std::cerr<<"Open document: "<<error.what()<<'\n';
            notice=tr("无法打开此文稿","Cannot open file");
        }
    }
    void createDocument(){
        if(view==View::Query&&fileName.empty()){notice=tr("请输入关键词","Enter keywords");return;}
        if(view==View::Query){browse(Shelf::Results,fileName);return;}
        if(fileName.empty()){notice=tr("请输入名称","Enter a name");return;}
        if(fileName.size()>156){notice=tr("名称过长，请缩短后重试","Shorten the name");return;}
        // Use the portable filename rules for Kindle's shared document storage.
        // Leave the field intact so the writer can choose the replacement.
        const auto unsupported=fileName.find_first_of("/\\:*?\"<>|");
        if(unsupported!=std::string::npos){
            notice=tr("名称不支持「","Remove “")+fileName.substr(unsupported,1)+tr("」，请修改","” from the name");
            return;
        }
        if(std::any_of(fileName.begin(),fileName.end(),[](unsigned char c){return c<32||c==127;})){
            notice=tr("名称含控制字符，请删除后重试","Remove control characters");return;
        }
        if(fileName.front()=='.'||fileName.back()=='.'||fileName.back()==' '){
            notice=tr("名称不能以句点开头，或以句点、空格结尾","No leading dot or trailing dots or spaces");return;
        }
        const bool card=view==View::NewCard;
        if(card&&cardText.empty()){notice=tr("当前段为空","Empty paragraph");return;}
        const bool rescue=view==View::CopyFile&&modified&&!save();
        if(!card&&!rescue&&!preserveCurrent())return;
        const auto directory=card?cardDirectory():documentDirectory();
        if(card){
            std::error_code error;
            std::filesystem::create_directories(directory,error);
            if(error){notice=tr("无法创建素材卡片目录","Cannot create cards folder");return;}
        }
        auto path=directory/fileName;
        if(view==View::NewFolder){
            std::error_code error;
            if(!std::filesystem::create_directory(path,error)){notice=tr("无法创建文件夹，名称可能已存在","Cannot create folder. Check name");return;}
            libraryFolder=path;showLibrary();return;
        }
        if(!(view==View::Rename&&folder(managedFile))&&path.extension()!=".md"&&path.extension()!=".txt")path+=view==View::Rename?managedFile.extension().string():".md";
        if(view!=View::Rename&&reservedName(path)){notice=regular(path)?tr("文件名已存在","Name already in use"):tr("有同名恢复资料，请换名","Recovery file exists. Rename");return;}
        if(view==View::Split){splitChapter(path);return;}
        if(view==View::Rename){
            std::string error;
            auto order=chapterFiles();
            if(!safeFolder(directory)||!(folder(managedFile)?moveFolder:moveDocument)(managedFile.string(),path.string(),error)){notice=error.empty()?tr("重命名失败","Rename failed"):error;return;}
            relocateOpenFile(managedFile,path,false);
            std::replace(order.begin(),order.end(),managedFile,path);
            showLibrary();notice=saveOrder(order)?tr("已重命名","Renamed"):tr("已重命名，排序保存失败","Renamed. Sort order not saved");return;
        }
        std::string error;
        if(!createFileExclusive(path.string(),card?cardText:view==View::CopyFile?doc.text():std::string{},error)){
            notice=errno==EEXIST?tr("文件名已存在","Name already in use"):tr("无法保存文稿","Save failed");
            std::cerr<<"Create document: "<<error<<'\n';
            return;
        }
        if(rescue){
            // Switch only after the independent copy has been written and read back.
            try{
                DocumentStore copy(path.string());
                if(copy.original()!=doc.text()||copy.pendingRecovery()){notice=tr("副本校验失败，请换名","Copy verification failed. Rename");return;}
                if(recoveryBytes)store.clearRecoveryIfMatches(*recoveryBytes);
                store=std::move(copy);o.file=path.string();state={};state.opened=std::time(nullptr);
                recoveryBytes.reset();recoveryDirty=saveBlocked=modified=false;
                savedCounts=countWriting(doc.text());rememberedPage=0;snapshotDue=true;
                view=View::Editor;status.clear();updateLayout();flashStatus(tr("已切换至副本，原文件未改动","Editing copy. Original unchanged"));
            }catch(const std::exception&){notice=tr("无法校验副本，请换名","Cannot verify copy. Rename");}
            return;
        }
        if(card){view=View::Editor;status=tr("素材卡片已保存","Card saved");cardText.clear();}
        else openDocument(path);
    }
    std::string snapshotName,lastReceipt;
    bool snapshotUpdated=false;
    bool receiptChanged=false;
    void acknowledge(const Path& file,bool duplicate){
        lastReceipt=(duplicate?tr("已有 ","Already present "):tr("收到 ","Received "))+file.filename().string();
        flashStatus(lastReceipt);receiptChanged=true;
    }
    std::string receiveNote(const std::string& payload){
        auto cut=payload.find('\n');
        if(lan.received>=100||cut==0||cut>1024||payload.size()-cut-1>1024*1024||
           payload.find('\0')!=payload.npos||!validUtf8(payload))return {};
        auto name=payload.substr(0,cut);
        State link;
        auto split=name.find('\t');
        if(split!=name.npos){
            std::istringstream fields(name.substr(split+1));
            if(!(fields>>link.source>>link.base>>link.sent)||link.source.size()!=7||
               link.source.front()!='v'||link.sent<0||link.sent>32503680000LL)return {};
            for(unsigned char c:link.source)if(!std::isalnum(c))return {};
            name.resize(split);
        }
        std::vector<std::string> dirs;
        for(auto slash=name.find('/');slash!=name.npos;slash=name.find('/')){
            auto part=name.substr(0,slash);
            if(part.empty()||part.size()>140||part.front()=='.'||part.back()==' '||part.back()=='.'||
               part.find_first_of("\\:*?\"<>|")!=part.npos||dirs.size()>=16)return {};
            for(unsigned char c:part)if(c<32)return {};
            dirs.push_back(part);name.erase(0,slash+1);
        }
        if(name.empty()||name.size()>140)return {};
        if(name[0]=='.'||name.find_first_of("/\\:*?\"<>|")!=name.npos||Path(name).extension()!=".md")return {};
        for(unsigned char c:name)if(c<32)return {};
        auto content=payload.substr(cut+1);
        auto dest=libraryRoot/"收件箱";
        std::error_code ec;
        std::filesystem::create_directory(dest,ec);
        if(!safeFolder(dest))return {};
        for(const auto& part:dirs){
            dest/=part;
            std::filesystem::create_directory(dest,ec);
            if(ec||!safeFolder(dest))return {};
        }
        for(int i=1;i<=999;++i){
            auto file=dest/(i==1?name:Path(name).stem().string()+" "+std::to_string(i)+".md");
            if(regular(file)){
                try{
                    const auto prior=loadState(file);
                    if((link.source.empty()||(prior.source==link.source&&prior.base==link.base))&&
                       DocumentStore(file.string()).original()==content){
                        acknowledge(file,true);return file.filename().string();
                    }
                }catch(const std::exception&){}
                continue;
            }
            // Never bind a received file to orphaned local recovery data.
            auto hidden=dest/("."+file.filename().string());
            if(regular(metadata(file))||regular(hidden.string()+".native-recovery")||
               regular(hidden.string()+".native-backup"))continue;
            std::string error;
            if(!createFileExclusive(file.string(),content,error))return {};
            ++lan.received;
            if(!link.source.empty()&&!writeState(file,link)){
                lastReceipt=tr("已另存，关联失败","Saved separately. Link failed");receiptChanged=true;return {};
            }
            acknowledge(file,false);
            return file.filename().string();
        }
        return {};
    }
    Path sharedFile;
    bool confirmFolder=false;
    std::string batchMessage;
    bool picking=false;
    std::set<Path> picked;
    bool startTransfer(const std::string& body){
        if(lan.active())return true;
#ifdef KWRITER_HEADLESS
        if(!lan.start(body,true))return false;
        std::cout<<lan.url()<<std::endl;
#else
        if(!lan.start(body))return false;
#endif
        lastReceipt.clear();
        return true;
    }
    void stageBatch(bool wholeFolder,bool fromList=false){
        std::set<Path> roots,paths;
        if(fromList)roots=picked;
        else roots.insert(wholeFolder?currentFile().parent_path():currentFile());
        unsigned scanned=0;
        std::error_code ec;
        for(const auto& root:roots){
            if(!folder(root)){
                if(!regular(root)){batchMessage=tr("所选项目已变动","Selection changed");return;}
                paths.insert(root);
                continue;
            }
            if(!safeFolder(root)){batchMessage=tr("请从文稿目录选择","Select from Documents");return;}
            for(std::filesystem::recursive_directory_iterator it(root,ec),end;!ec&&it!=end;it.increment(ec)){
                const auto file=it->path();
                if(++scanned>3000){batchMessage=tr("目录过大，请选子目录","Too many files. Pick a subfolder");return;}
                if(file.filename().string().front()=='.'){it.disable_recursion_pending();continue;}
                if(it.depth()>12){batchMessage=tr("目录过深，请选子目录","Too many levels. Pick a subfolder");return;}
                if((file.extension()==".md"||(fromList&&documentEntry(file)))&&regular(file))paths.insert(file);
                if(paths.size()>100){batchMessage=tr("超过 100 篇，请减少选择","Select up to 100 files");return;}
            }
            if(ec){batchMessage=tr("目录读取失败","Cannot read folder");return;}
        }
        if(paths.empty()){batchMessage=tr("没有可传输的文稿","No files to share");return;}
        // Build the replacement off to the side. A failed scan leaves the old set intact.
        auto next=(wholeFolder||fromList)?decltype(lan.batch){}:lan.batch;
        size_t total=0;
        for(const auto& pair:next)total+=pair.second.size();
        for(const auto& path:paths){
            const auto rel=path.lexically_relative(libraryRoot).generic_string();
            if(!validUtf8(rel)||!safeFolder(path.parent_path())||!regular(path)){batchMessage=tr("无法读取所选稿件","Cannot read selection");return;}
            if(next.size()>=100&&!next.count(rel)){batchMessage=tr("最多 100 篇","100 files maximum");return;}
            auto& text=next[rel];
            total-=text.size();
            if(std::filesystem::file_size(path,ec)>8*1024*1024-total||ec){batchMessage=tr("批量上限 8 MiB","8 MiB batch limit");return;}
            try{text=DocumentStore(path.string()).original();}
            catch(...){batchMessage=tr("读取失败，清单未变","Read failed. List unchanged");return;}
            total+=text.size();
            if(total>8*1024*1024){batchMessage=tr("批量上限 8 MiB","8 MiB batch limit");return;}
        }
        if(fromList){
            if(!startTransfer("")){batchMessage=lan.error();return;}
            // A list-only session must never expose the editor buffer.
            lan.batchOnly=true;lan.revision.clear();lan.stale={};
            lan.updateSnapshot("",tr("批量清单","Transfer list"));
            confirmFolder=false;
            picked.clear();picking=false;view=View::Export;
        }
        lan.batch.swap(next);++lan.generation;batchMessage.clear();
    }
    void showExport(){
        if(view!=View::Editor&&view!=View::Commands&&view!=View::Export)return;
        if(!raw.empty()){view=View::Editor;status=tr("请先完成或取消当前组词","Select or cancel first");return;}
        if(!save()){view=View::Editor;return;}
        const bool reuse=lan.active();
        if(!startTransfer(doc.text())){view=View::Editor;status=lan.error();return;}
        lan.batchOnly=false;
        sharedFile=currentFile();snapshotName=sharedFile.filename().string();
        lan.stale=[this]{return documentTrashed||currentFile()!=sharedFile;};
        lan.updateSnapshot(doc.text(),snapshotName);tagSnapshot();
        confirmFolder=false;batchMessage.clear();
        snapshotUpdated=reuse;view=View::Export;
    }
    void paintExport(bool clean){
        const int width=std::min(o.width-48,std::max(880,20*o.interfacePx()));
        const int row=lh();
        const auto url=lan.url();
        const auto slash=url.find('/',7);
        const std::string base=url.substr(0,slash+1),secret=url.substr(slash+1);
        std::vector<std::string> lines={lan.batchOnly?tr("Obsidian 点「取回清单」","Fetch the list in Obsidian"):(snapshotUpdated?tr("已更新  ","Updated  "):tr("更新快照 U  ","Update U  "))+snapshotName,base};
        // Keep the 32-character token and its trailing slash intact. Narrow
        // screens wrap on scalar boundaries, with no inserted path characters.
        for(auto& part:layoutText(secret,width-48,measure()).rows)lines.push_back(std::move(part.text));
        if(lan.firewallUnavailable())lines.push_back(tr("防火墙放行未确认，请检查连接","Check firewall and connection"));
        const auto batchRow=lines.size();
        if(lan.batchOnly)lines.push_back(tr("已共享 ","Sharing ")+std::to_string(lan.batch.size())+tr(" 篇   Esc 返回文稿"," files   Esc Back"));
        else lines.push_back(batchMessage.empty()?tr("清单 ","List ")+std::to_string(lan.batch.size())+tr(" 篇   B 加入本篇   C 清空"," files   B Add   C Clear"):batchMessage);
        if(!lan.batchOnly)lines.push_back(confirmFolder?tr("再按 F 替换清单并共享子目录","Press F again to replace and share subfolders"):tr("F 共享本目录及子目录 .md","F Share .md files including subfolders"));
        const auto toggle=lines.size();
        lines.push_back(lan.inbox?tr("已允许接收   I 关闭","Receiving on   I Disable"):tr("接收已关   I 允许接收","Receiving off   I Enable"));
        const auto inboxRow=lines.size();
        lines.push_back(tr("收件箱 O   ","Inbox O   ")+(lastReceipt.empty()?tr("本次新增 ","New ")+std::to_string(lan.received)+tr(" 篇"," files"):lastReceipt));
        lines.push_back(lan.batchOnly?tr("停止共享 Enter   返回 Esc","Enter Stop   Esc Back"):tr("对照 D   停止 Enter   返回 Esc","D Compare   Enter Stop   Esc Back"));
        const auto qr=qrcodegen::QrCode::encodeText(url.c_str(),qrcodegen::QrCode::Ecc::MEDIUM);
        const int modules=qr.getSize()+8;
        const int textHeight=(int(lines.size())+1)*row+22;
        const int module=std::min({8,(width-32)/modules,(o.height-48-textHeight)/modules});
        const int qrHeight=module>=3?modules*module:0;
        const int height=textHeight+qrHeight;
        const int x=(o.width-width)/2,y=(o.height-height)/2;
        Scene frame{
            {"export-window","",{x,y,width,height},0,255,true},
            {"export-title",tr("Obsidian 互传 · 5 分钟","Obsidian · 5 min"),{x+16,y+8,width-32,row},0,255,true}
        };
        if(qrHeight){
            const int qrX=(o.width-qrHeight)/2+4*module,qrY=y+row+10+4*module;
            for(int py=0;py<qr.getSize();++py){
                for(int px=0;px<qr.getSize();){
                    if(!qr.getModule(px,py)){++px;continue;}
                    const int start=px++;
                    while(px<qr.getSize()&&qr.getModule(px,py))++px;
                    frame.push_back({"qr-"+std::to_string(py)+"-"+std::to_string(start),"",
                        {qrX+start*module,qrY+py*module,(px-start)*module,module},0,0,false});
                }
            }
        }
        for(size_t i=0;i<lines.size();++i){
            auto fitted=layoutText(lines[i],width-40,measure()).rows.front().text;
            frame.push_back({i==batchRow?"batch-add":!lan.batchOnly&&i==batchRow+1?"batch-folder":i==toggle?"receive-toggle":i==inboxRow?"inbox-open":i+1==lines.size()?"window-footer":"export-"+std::to_string(i),
                             std::move(fitted),{x+16,y+qrHeight+10+int(i+1)*row,width-32,row},0,255,false});
        }
        if(screenMode()){
            const auto area=frame.back().box;
            frame.pop_back();
            button(frame,"nav-confirm",tr("停止共享","Stop sharing"),{area.x,area.y,area.width/2,area.height});
            button(frame,"nav-back",tr("返回","Back"),{area.x+area.width/2,area.y,area.width/2,area.height});
        }
        display.queue(std::move(frame),clean);
    }
    void copyRecovery(){
        try{
            if(!safeFolder(std::filesystem::absolute(pendingPath).parent_path())){notice=tr("无法访问原目录","Original folder unavailable");return;}
            DocumentStore source(pendingPath.string());
            auto recovery=source.pendingRecovery();
            if(!recovery){notice=tr("恢复资料已变化，请重新打开","Recovery data changed. Reopen");return;}
            std::string error;
            for(int i=1;i<=999;++i){
                auto name="恢复稿-"+std::to_string(i)+(pendingPath.extension()==".txt"?".txt":".md");
                auto copy=pendingPath.parent_path()/name;
                if(reservedName(copy))continue;
                if(!createFileExclusive(copy.string(),*recovery,error)||
                   DocumentStore(copy.string()).original()!=*recovery){
                    notice=tr("另存失败，恢复资料仍保留","Copy failed. Recovery data kept");return;
                }
                source.clearRecoveryIfMatches(*recovery);
                libraryFolder=copy.parent_path();
                openDocument(copy);
                if(view==View::Editor)flashStatus(tr("已打开 ","Opened ")+name+tr("，原稿保留",". Original kept"));
                return;
            }
            notice=tr("恢复稿名称已用满","No free recovery name");
        }catch(const std::exception&){notice=tr("无法读取或校验恢复稿","Cannot verify draft");}
    }
    void pickAction(const std::string& key){
        notice.clear();
        if(key=="Escape"||key=="b"){
            picking=!picking;picked.clear();
        }else if(key=="a"){
            picking=true;
            const auto parent=libraryFolder.parent_path();
            const bool all=std::all_of(files.begin(),files.end(),[&](const Path& p){return p==parent||picked.count(p);});
            for(const auto& p:files)if(p!=parent){
                if(all)picked.erase(p);else picked.insert(p);
            }
        }else if(key=="e"){
            if(picked.empty())notice=tr("请先勾选文稿或文件夹","Select files or folders first");
            else{stageBatch(false,true);notice=batchMessage;}
        }else if(key=="Left"&&libraryFolder!=libraryRoot){
            libraryFolder=libraryFolder.parent_path();showLibrary();
        }else if(size_t(selected)<files.size()){
            const auto path=files[size_t(selected)];
            if(key=="Right"||(key=="Enter"&&path==libraryFolder.parent_path())){
                if(safeFolder(path)&&folder(path)){libraryFolder=path;showLibrary();}
                else notice=tr("请先定位到文件夹","Select a folder");
            }else if(manageable()){
                picking=true;
                if(!picked.erase(path))picked.insert(path);
            }
        }
        paint();
    }
    void panelEvent(const kw::KeyEvent& key){
        if(view==View::Fonts&&key.key=="Tab"){showFonts(!alternateSlot);paint();return;}
        if(view==View::Library){
            const auto& k=key.key;
            if(k=="b"||k==" "||k=="Space"||(picking&&(k=="a"||k=="e"||k=="Enter"||k=="Escape"||k=="Right"||k=="Left"))){
                if(!key.repeat||k=="Right"||k=="Left")pickAction(k);
                return;
            }
            if(picking&&(k=="Delete"||k=="m")){
                if(!key.repeat){beginBatchAction(k=="Delete");paint();}
                return;
            }
            if(picking&&k=="Tab")return;
        }
        if(view==View::Export&&lan.batchOnly){
            if(key.key=="Escape"||key.key=="Enter"){
                if(key.key=="Enter")lan.stop();
                showLibrary();paint();return;
            }
            if(key.key!="i"&&key.key!="o")return;
        }
        if(view==View::Shelf){shelfKey(key);paint();return;}
        if(view==View::Library&&key.key=="s"&&!key.ctrl&&!key.alt){
            if(!key.repeat)changeOrder();
            return;
        }
        if(view==View::Library&&key.key=="Tab"){
            if(key.repeat)return;
            managedFile=manageable()?files[size_t(selected)]:Path{};
            labels={tr("章节顺序与合稿","Arrange & merge chapters"),tr("最近打开","Recent"),tr("废纸篓","Trash"),tr("搜索文件名和正文","Search names and text")};
            if(!managedFile.empty()){
                labels.push_back(folder(managedFile)?tr("删除文件夹…","Delete folder…"):tr("删除文件…","Delete file…"));
                labels.push_back(tr("重命名  ","Rename  ")+managedFile.filename().string());
            }
            shelf=Shelf::Tools;shelfTitle=tr("文稿管理","Manage files");selected=0;view=View::Shelf;notice.clear();paint();return;
        }
        if(view==View::Recover&&key.key=="Escape"){showLibrary();paint();return;}
        if(view==View::TrashDocument){
            if(!batchActions.empty()){
                if(key.key=="Escape")returnToPicks();
                else if(!finalTrash){
                    if(key.key=="Enter"&&!key.repeat)finalTrash=true;
                    if(key.key=="Down"&&selected+1<int(batchActions.size()))++selected;
                    if(key.key=="Up"&&selected>0)--selected;
                }else if(key.key=="y"&&!key.repeat)completeFileAction(true);
                paint();return;
            }
            if(key.key=="Escape"){if(trashBack==View::Library)showLibrary();else view=trashBack;}
            else if(key.key=="Enter"&&!key.repeat)completeFileAction(true);
            paint();return;
        }
        if(view==View::MoveDocument){
            if(key.key=="Escape"){
                if(!batchActions.empty())returnToPicks();
                else{libraryFolder=moveOrigin;showLibrary();}
                paint();return;
            }
            if(key.key=="Space"||key.key==" "){if(!key.repeat)completeFileAction(false);paint();return;}
        }
        if(view==View::Library&&!key.repeat&&(key.key=="Delete"||key.key=="m")){
            manageSelected(key.key=="Delete");paint();return;
        }
        if(view==View::Goal){
            if(key.key=="Escape"){view=View::Stats;notice.clear();}
            else if(key.key=="Enter"){
                std::string error;
                if(positionInput.empty()){view=View::Stats;}
                else if(o.preferences.empty()||atomicFile(o.preferences+".goal",positionInput+"\n",error)){
                    dailyGoal=unsigned(std::stoi(positionInput));view=View::Stats;
                }else notice=tr("无法保存目标","Cannot save goal");
            }else if(key.key=="Backspace"){
                if(!positionInput.empty())positionInput.pop_back();
            }else if(key.text.size()==1&&key.text[0]>='0'&&key.text[0]<='9'&&positionInput.size()<6){
                if(positionInput=="0")positionInput.clear();
                positionInput+=key.text;
            }
            paint();return;
        }
        if(view==View::Schemes&&key.key=="Escape"){closeSchemes();paint();return;}
        if(view==View::Commands&&key.key=="Escape"&&menuGroup){menuGroup=0;selected=0;paint();return;}
        if(key.key=="Escape"){helpOpen=false;view=view==View::Stats?statsBack:view==View::Recover?View::Library:(view==View::NewFile||view==View::CopyFile||view==View::NewFolder)?newFileBack:View::Editor;notice.clear();paint();return;}
        if(view==View::Position){
            if(key.key=="Enter"){
                if(!positionInput.empty()&&std::stoi(positionInput)<=100){
                    o.percent=std::stoi(positionInput);view=View::Editor;preferences();paint();
                }else{notice=tr("请输入 0 到 100","Enter 0 to 100");paint();}
            }else if(key.key=="Backspace"){
                if(!positionInput.empty())positionInput.pop_back();
                paint();
            }else if(key.key=="Up"||key.key=="Down"){
                const int value=positionInput.empty()?o.percent:std::stoi(positionInput);
                positionInput=std::to_string(std::clamp(value+(key.key=="Up"?5:-5),0,100));paint();
            }else if(key.text.size()==1&&key.text[0]>='0'&&key.text[0]<='9'){
                if(positionInput.size()>=3||positionInput=="0")positionInput.clear();
                positionInput+=key.text;paint();
            }
            return;
        }
        if(view==View::Stats){
            if(key.key=="d"&&!key.repeat){togglePower();return;}
            if(key.key=="g"){
                view=View::Goal;notice.clear();positionInput.clear();paint();return;
            }
            if(key.key=="Enter"){view=statsBack;paint();}
            else if(key.key=="m"){chartMonthly=!chartMonthly;paint();}
            else if(chartMonthly&&(key.key=="Left"||key.key=="Right"||key.key=="PageUp"||key.key=="PageDown")){
                const bool previous=key.key=="Left"||key.key=="PageUp";
                chartMonth=std::clamp(chartMonth+(previous?-1:1),-1200,0);paint();
            }else if(key.key=="["||key.key=="]"){
                chartYear=std::clamp(chartYear+(key.key=="["?-1:1),-100,0);paint();
            }
            return;
        }
        if(view==View::Export){
            if(key.key=="f"&&!key.repeat){
                if(confirmFolder){confirmFolder=false;stageBatch(true);}
                else confirmFolder=true;
                paint();return;
            }
            confirmFolder=false;
            if(key.key=="b"&&!key.repeat){stageBatch(false);paint();return;}
            if(key.key=="c"&&!key.repeat){lan.batch.clear();++lan.generation;batchMessage.clear();paint();return;}
            if(key.key=="d"&&!key.repeat){revisions();paint();return;}
            if(key.key=="u"&&!key.repeat){
                if(!save()){view=View::Editor;paint();return;}
                snapshotName=Path(o.file).filename().string();
                lan.updateSnapshot(doc.text(),snapshotName);tagSnapshot();snapshotUpdated=true;
                paint();return;
            }
            if(key.key=="o"&&!key.repeat){
                auto dest=libraryRoot/"收件箱";
                if(safeFolder(dest)){libraryFolder=dest;showLibrary();}
                else lastReceipt=tr("尚未收到文稿","No files received");
                paint();return;
            }
            if(key.key=="i"&&!key.repeat){
                if(lan.inbox)lan.inbox={};
                else lan.inbox=[this](const std::string& body){return receiveNote(body);};
                paint();
            }
            if(key.key=="Enter"){lan.stop();view=View::Editor;flashStatus(tr("局域网互传已停止","Sharing stopped"));paint();}
            return;
        }
        if(view==View::Read){
            if(helpOpen&&(key.key=="Left"||key.key=="Right")){
                helpTopic=(helpTopic+(key.key=="Left"?2:1))%3;
                showReading(false,true);paint();return;
            }
            if(key.key=="Down"||key.key=="PageDown"||key.key==" ")++readingPage;
            else if(key.key=="Up"||key.key=="PageUp")--readingPage;
            else return;
            readingPage=std::clamp(readingPage,0,int(readingPages.size())-1);
            if(previewPath.empty()&&!helpOpen)rememberedPage=readingPage;
            paint();return;
        }
        if(view==View::Recover){
            if(key.key=="Enter"&&!key.repeat)openDocument(pendingPath,true);
            else if(key.key=="c"&&!key.repeat)copyRecovery();
            paint();return;
        }
        const int length=view==View::Commands?int(menuItems().size()):(view==View::Rotation||view==View::Typography)?3:view==View::Outline?int(headings.size()):view==View::Schemes?int(schemes.size()+1):view==View::Fonts?int(fontChoices.size()):int(files.size());
        const int step=key.key=="Up"?-1:key.key=="Down"?1:
            key.key=="PageUp"?-visiblePanelRows():key.key=="PageDown"?visiblePanelRows():0;
        if(step){
            const bool menu=view==View::Commands||view==View::Rotation||view==View::Typography||view==View::Fonts||view==View::Schemes;
            if(menu&&length>0&&std::abs(step)==1&&(key.key=="Up"||key.key=="Down"))
                selected=(selected+step+length)%length;
            else selected=std::clamp(selected+step,0,std::max(0,length-1));
            paint();return;
        }
        if(key.key!="Enter"||selected<0||selected>=length||key.repeat)return;
        if(view==View::Library||view==View::MoveDocument){
            const auto path=files[size_t(selected)];
            const bool moving=view==View::MoveDocument;
            std::error_code error;
            if(std::filesystem::is_directory(std::filesystem::symlink_status(path,error))){
                if(safeFolder(path)){libraryFolder=path;showLibrary(false,moving);}
            }else if(!moving&&!error&&std::filesystem::is_regular_file(std::filesystem::symlink_status(path,error)))openDocument(path);
        }
        else if(view==View::Cards)insertCard(files[size_t(selected)]);
        else if(view==View::Outline){doc.setCaret(headings[size_t(selected)].offset);selection.reset();view=View::Editor;}
        else if(view==View::Schemes){
            const bool direct=selected==int(schemes.size());
            if(!direct&&!selectInputScheme(schemes[size_t(selected)])){paint();return;}
            closeSchemes();
            (inputField()?fieldEnglish:english)=direct;
            shiftOnce=symbols=latinWord=false;
            preferences();
        }
        else if(view==View::Fonts){
            const auto& path=fontChoices[size_t(selected)];
            if(!(alternateSlot?display.setAlternate(path):display.setFont(path))){notice=tr("无法打开字体，请重新选择","Cannot open font. Choose another");paint();return;}
            if(!o.preferences.empty()){
                std::string error;
                if(!atomicFile(o.preferences+".font",o.font+"\n"+o.alternate+"\n",error))status=tr("字体选择无法保存","Cannot save font choice");
            }
            view=View::Editor;updateLayout();paint(true);return;
        }
        else if(view==View::Typography){o.typography=selected;view=View::Editor;updateLayout();preferences();paint(true);return;}
        else if(view==View::Rotation){
            const unsigned directions[]={0,1,3};
            if(!display.rotate(directions[selected])){
                status=tr("当前固件拒绝旋转","Rotation unavailable");
            }
            view=View::Editor;
            updateLayout();paint(true);return;
        }else{
            view=View::Editor;
            switch(menuItems()[size_t(selected)]){
                case 0:showLibrary();break;
                case 1:beginNew();break;
                case 2:view=View::Rotation;selected=0;break;
                case 3:distractionFree=!distractionFree;preferences();break;
                case 4:typewriter=!typewriter;preferences();break;
                case 5:o.focus=!o.focus;preferences();break;
                case 6:
                    finishLiteral();
                    openSchemes();
                    break;
                case 7:save();break;
                case 8:paint(true);return;
                case 9:if(persistExit(false)){std::cerr<<"Exit: menu\n";quit=true;}break;
                case 10:showSearch(View::Find);break;
                case 11:showSearch(View::ReplaceQuery);break;
                case 12:finishLiteral();showOutline();break;
                case 13:beginNew(true);break;
                case 14:resize(2);return;
                case 15:resize(-2);return;
                case 16:
                    finishLiteral();
                    available=rime.restart(o.scheme);
                    status=available?tr("输入引擎已连接","Input connected"):tr("输入引擎连接失败","Input connection failed");
                    break;
                case 17:showLibrary(true);break;
                case 18:beginCard();break;
                case 19:finishLiteral();showReading();break;
                case 20:view=View::Typography;selected=o.typography;break;
                case 21:
                    showFonts(false);
                    break;
                case 22:showExport();break;
                case 23:view=View::Position;positionInput.clear();break;
                case 24:showStats();break;
                case 36:
                    if(regular(currentFile())){
                        managedFile=currentFile();libraryFolder=managedFile.parent_path();
                        trashBack=View::Editor;view=View::TrashDocument;notice.clear();
                    }
                    break;
                case 35:finishLiteral();showReading(false,true);break;
                case 32:revisions();break;
                case 33:bookmarks(true);break;
                case 34:bookmarks(false);break;
                case 28:showVersions();break;
                case 29:if(preserveCurrent())flashStatus(snapshot(true)?tr("已保存重要版本","Version saved"):tr("版本保存失败","Version save failed"));break;
                case 30:if(preserveCurrent()){checkpoint();libraryFolder=currentFile().parent_path();chapters(currentFile());}break;
                case 31:if(preserveCurrent()){libraryFolder=currentFile().parent_path();beginNew();view=View::Split;}break;
                case 37:case 38:{
                    if(menuItems()[size_t(selected)]==37)o.refresh=(o.refresh+1)%3;
                    else o.fixed=!o.fixed;
                    view=View::Commands;
                    std::string error;
                    if(!o.preferences.empty()&&!atomicFile(o.preferences+".display",
                        std::to_string(o.refresh)+" "+std::to_string(o.fixed)+" 330\n",error))notice=tr("显示设置无法保存","Cannot save display settings");
                    break;
                }
                case 25:case 26:case 27:
                    menuGroup=menuItems()[size_t(selected)]-24;selected=0;view=View::Commands;break;
            }
        }
        paint();
    }
    void paintPanel(Scene& frame){
        const int rowh=lh();
        const bool cards=view==View::Cards;
        const bool moving=view==View::MoveDocument;
        const bool library=view==View::Library||cards||moving;
        const bool workspace=libraryWorkspace();
        const bool list=library||view==View::Commands||view==View::Rotation||view==View::Outline||view==View::Typography||view==View::Fonts||view==View::Schemes;
        std::string title=view==View::Goal?tr("每日写作目标","Daily goal"):view==View::Query?tr("搜索文稿","Search"):view==View::Rename?tr("重命名","Rename"):view==View::Split?tr("新章节名称","Chapter name"):view==View::TrashDocument?tr("移入废纸篓","Move to Trash"):moving?tr("移动到 ","Move to ")+libraryFolder.filename().string():cards?tr("素材卡片库","Cards"):library?tr("文稿","Files"):view==View::Commands?tr("KWriter 菜单","KWriter menu"):
                          view==View::Schemes?commands()[6]:view==View::Fonts?tr("字体","Fonts"):view==View::Typography?tr("排版样式","Typography"):view==View::Rotation?tr("屏幕方向","Orientation"):view==View::NewFile?tr("新建文稿","New file"):view==View::CopyFile?tr("另存一份","Save as"):
                          view==View::NewCard?tr("新建素材卡片","New card"):view==View::NewFolder?tr("新建文件夹","New folder"):
                          view==View::Position?tr("打字机位置","Typing position"):view==View::Outline?tr("文稿大纲","Outline"):view==View::Find?tr("查找文字","Find"):
                          view==View::ReplaceQuery?tr("查找要替换的文字","Find text"):view==View::ReplaceWith?tr("输入替换文字","Replace with"):tr("恢复未保存的草稿","Recover draft");
        if(view==View::Commands&&menuGroup)title=commands()[size_t(menuGroup+24)];
        if(view==View::Library&&libraryFolder!=libraryRoot)title=libraryFolder.filename().string();
        std::vector<std::string> rows;
        int highlight=-1;
        if(view==View::Goal){
            rows={dailyGoal?tr("当前 ","Current ")+std::to_string(dailyGoal)+" "+unit():tr("当前未设目标","No goal"),
                  positionInput.empty()?tr("输入字数，0 关闭","Enter count, 0 disables"):positionInput+" "+unit()};
        }else if(view==View::Shelf){
            title=shelfTitle;
            const int cap=shelfCapacity(),first=selected/cap*cap;
            for(int i=first;i<std::min(first+cap,int(labels.size()));++i)rows.push_back(labels[size_t(i)]);
            if(rows.empty())rows.push_back(tr("暂无记录","No entries"));
            else highlight=selected-first;
        }else if(view==View::TrashDocument){
            if(!batchActions.empty()){
                const auto dirs=std::count_if(batchActions.begin(),batchActions.end(),folder);
                title=finalTrash?tr("再次确认删除","Confirm deletion"):tr("核对删除清单","Review selection");
                rows.push_back(std::to_string(batchActions.size()-dirs)+tr(" 篇文稿，"," files, ")+std::to_string(dirs)+tr(" 个文件夹"," folders"));
                if(dirs)rows.push_back(tr("包含文件夹内全部内容","Includes all contents"));
                if(finalTrash)rows.push_back(notice.empty()?tr("移入废纸篓后可恢复","Recoverable from Trash"):notice);
                else{
                    const int cap=std::max(1,std::min(6,visiblePanelRows()-3));
                    const int first=selected/cap*cap;
                    for(int i=first;i<std::min(first+cap,int(batchActions.size()));++i){
                        if(i==selected)highlight=int(rows.size());
                        rows.push_back(std::to_string(i+1)+" "+batchActions[i].lexically_relative(libraryRoot).string());
                    }
                }
            }else rows={managedFile.filename().string(),folder(managedFile)?tr("整个文件夹将移入废纸篓","Moves the whole folder to Trash"):tr("可在文稿管理 → 废纸篓恢复","Restore from Manage → Trash")};
        }else if(view==View::Position){
            rows={tr("当前 ","Current ")+std::to_string(o.percent)+"%","−     "+positionInput+"%     +"};
        }else if(list){
            const int count=library?int(files.size()):view==View::Commands?int(menuItems().size()):view==View::Outline?int(headings.size()):view==View::Schemes?int(schemes.size()+1):view==View::Fonts?int(fontChoices.size()):3;
            const int capacity=visiblePanelRows();
            const int first=(selected/capacity)*capacity;
            const std::string profiles[]={tr("舒展 · 两字缩进","Regular · indent"),tr("紧凑 · 无首行缩进","Compact · flush left"),tr("宽松 · 两字缩进","Loose · indent")};
            const std::string rotations[]={tr("竖屏","Portrait"),tr("横屏向右","Landscape right"),tr("横屏向左","Landscape left")};
            for(int i=first;i<std::min(first+capacity,count);++i){
                if(library){
                    const auto& path=files[size_t(i)];
                    std::error_code error;
                    if(!cards&&path==libraryFolder.parent_path())rows.push_back(tr("‹ 上一级","‹ Parent"));
                    else if(!cards&&std::filesystem::is_directory(std::filesystem::symlink_status(path,error)))
                        rows.push_back(path.filename().string()+"  /");
                    else rows.push_back(path.filename().string());
                }else if(view==View::Commands){
                    int action=menuItems()[size_t(i)];
                    std::string label=commands()[size_t(action)];
                    if(action==6)label+=std::string(" · ")+inputLabel();
                    if(action==37)label+=std::string(" · ")+o.policyName();
                    if(action==38)label+=o.fixed?tr(" · 固定行与候选栏"," · Fixed"):tr(" · 跟随光标"," · At cursor");
                    rows.push_back(label);
                }
                else if(view==View::Outline)rows.push_back(headings[size_t(i)].title);
                else if(view==View::Typography)rows.push_back(profiles[i]);
                else if(view==View::Schemes)rows.push_back(i==int(schemes.size())?tr("英文","English"):schemeName(schemes[size_t(i)]));
                else if(view==View::Fonts)rows.push_back(fontChoices[size_t(i)].empty()?tr("系统默认","System default"):std::filesystem::path(fontChoices[size_t(i)]).filename().string());
                else rows.push_back(rotations[i]);
            }
            if(count==0)rows.push_back(moving?tr("无子文件夹","No subfolders"):cards?tr("还没有素材卡片","No cards"):library?tr("还没有文稿，按 Ctrl+N 新建","Ctrl+N to create a file"):view==View::Fonts?tr("未找到可用字体","No fonts found"):tr("此文稿没有 Markdown 标题","No Markdown headings"));
            else{
                highlight=selected-first;
                if(library){
                    const int parent=workspace&&libraryFolder!=libraryRoot?1:0;
                    title+="   ";
                    if(selected>=parent)title+=std::to_string(selected+1-parent)+" / "+std::to_string(count-parent);
                    else title+=tr("共 ","Total ")+std::to_string(count-parent)+tr(" 项"," items");
                }
            }
        }else if(inputField()){
            rows={field.text()};
        }else rows={pendingPath.filename().string()};
        const std::string help=view==View::Goal?tr("保存 Enter   取消 Esc","Enter Save   Esc Cancel"):view==View::Query?tr("搜索 Enter   中英 Ctrl+空格","Enter Search   Ctrl+Space IME"):view==View::Shelf?(shelf==Shelf::Bookmarks?tr("跳转 Enter   删除 Delete   返回 Esc","Enter Jump   Delete Remove   Esc Back"):shelf==Shelf::Revisions?tr("查看差异 Enter   返回 Esc","Enter Compare   Esc Back"):shelf==Shelf::Chapters?tr("排序 ← →   进度 P   并下章 M   合稿 E","← → Sort   P Progress   M Merge next   E Combine"):shelf==Shelf::Trash?tr("恢复 Enter   返回 Esc","Enter Restore   Esc Back"):shelf==Shelf::Versions?tr("预览 Enter   返回 Esc","Enter Preview   Esc Back"):tr("选择 ↑↓   打开 Enter   返回 Esc","↑↓ Select   Enter Open   Esc Back")):view==View::TrashDocument?tr("Enter 移入废纸篓   Esc 取消","Enter Trash   Esc Cancel"):
                               moving?tr("空格 移动到这里   Esc 取消","Space Move here   Esc Cancel"):view==View::Position?tr("数字或 ↑↓   Enter 保存","Number or ↑↓   Enter Save"):naming()?(fieldEnglish?tr("Enter 保存   Ctrl+空格 中文","Enter Save   Ctrl+Space IME"):tr("Enter 保存   Ctrl+空格 英文","Enter Save   Ctrl+Space English")):
                               inputField()?(view==View::ReplaceWith?tr("Enter 替换当前项   Ctrl+Enter 全部","Enter Replace   Ctrl+Enter All"):tr("Enter 查找   Esc 返回","Enter Find   Esc Back")):view==View::Recover?tr("另存 C   恢复 Enter   返回 Esc","C Copy   Enter Restore   Esc Back"):
                               cards?tr("Enter 插入素材   Esc 返回","Enter Insert   Esc Back"):library?tr("管理 Tab   新建 Ctrl+N   文件夹 Ctrl+Shift+N","Tab Manage   Ctrl+N New   Ctrl+Shift+N Folder"):tr("↑↓ 选择   Enter 确认   Esc 返回","↑↓ Select   Enter OK   Esc Back");
        const int maxWidth=o.width-48;
        const auto textWidth=[&](const std::string& text){
            const auto lines=layoutText(text,maxWidth-32,measure()).rows;
            return lines.size()==1?lines.front().width+40:maxWidth;
        };
        int preferred=library?850:std::max(620,textWidth(help));
        if(view==View::Commands||view==View::Rotation||view==View::Typography)
            for(const auto& row:rows)preferred=std::max(preferred,textWidth(row));
        const int w=(workspace||view==View::Shelf||inputField())?maxWidth:std::min(maxWidth,preferred);
        const int inner=w-24;
        const bool bulk=!batchActions.empty();
        const auto footer=layoutText(screenMode()&&!bulk&&notice.empty()?" ":bulk?" ":notice.empty()?help:notice,inner-8,measure()).rows;
        const int x=(o.width-w)/2;
        auto batchButtons=[&](int top){
            const bool final=finalTrash&&!moving;
            const int half=inner/2;
            const auto caption=moving?tr("移到这里 空格","Space Move here"):final?tr("确认移入 Y","Y Confirm"):tr("继续 Enter","Enter Next");
            frame.push_back({"batch-cancel",tr("取消 Esc","Esc Cancel"),{x+12+(final?half:0),top,half-4,rowh},68});
            frame.push_back({"batch-confirm",caption,{x+12+(final?0:half),top,half-4,rowh}});
        };
        int fieldX=0,fieldRow=0;
        if(inputField()){
            const auto lines=layoutText(field.text(),inner-8,measure());
            const int at=int(lines.caretRow(field.caret()));
            const int space=expanded()?board.bottom:o.height-(screenMode()?lh()+14:0)-48;
            const int capacity=std::max(1,std::min(5,(space-20)/rowh-1-int(footer.size())));
            const int first=std::clamp(at-capacity/2,0,std::max(0,int(lines.rows.size())-capacity));
            rows.clear();
            for(int i=first;i<std::min(first+capacity,int(lines.rows.size()));++i)rows.push_back(lines.rows[i].text);
            fieldRow=at-first;
            fieldX=x+12+std::min(lines.caretX(field.caret()),inner-8);
        }
        const int h=(int(rows.size()+footer.size())+1)*rowh+16;
        const int y=expanded()?std::max(2,(board.bottom-h)/2):workspace?24:inputField()?std::max(24,(o.height-h)/4):(o.height-h)/2;
        auto line=[&](std::string id,const std::string& text,int top,int fg=0,int bg=255){
            auto fitted=layoutText(text,inner-8,measure()).rows.front().text;
            frame.push_back({std::move(id),std::move(fitted),{x+12,top,inner,rowh},fg,bg,false});
        };
        if(!workspace)frame.push_back({"window","",{x,y,w,h},0,255,true});
        if(workspace){
            const int navWidth=std::min(inner/3,4*o.interfacePx()+8);
            const bool actions=picking||manageable();
            if(moving&&bulk)title=tr("移动 ","Move ")+std::to_string(batchActions.size())+tr(" 项到 "," items to ")+libraryFolder.filename().string();
            if(picking)title=tr("已选 ","Selected ")+std::to_string(picked.size())+tr(" 项   "," items   ")+title;
            const int actionWidth=std::min(inner/6,3*o.interfacePx()+4);
            const int actionGap=14;
            int headerX=x+12;
            if(!moving){
                auto button=interfaceSizeButton(headerX,y+6);
                headerX+=button.box.width+12;
                frame.push_back(std::move(button));
            }
            const int contentWidth=inner-(headerX-x-12)-((moving||picking)?0:navWidth)-(actions?2*(actionWidth+actionGap):0);
            const auto header=layoutText(title,contentWidth-8,measure()).rows.front();
            frame.push_back({"window-title",header.text,{headerX,y+6,std::min(contentWidth,header.width+12),rowh},0,255,false,true});
            if(actions){
                const int actionsX=headerX+contentWidth+actionGap;
                frame.push_back({"library-move",tr("移动","Move"),{actionsX,y+6,actionWidth,rowh},68});
                frame.push_back({"library-trash",tr("删除","Del"),{actionsX+actionWidth+actionGap,y+6,actionWidth,rowh},68});
            }
            if(!picking&&!moving)frame.push_back({"library-stats",tr("写作总览","Overview"),{x+12+inner-navWidth,y+6,navWidth,rowh}});
        }else if(view==View::Fonts){
            frame.push_back({"window-title",alternateSlot?tr("备选字体","Fallback"):tr("首选字体","Primary"),{x+12,y+6,inner/2,rowh}});
            button(frame,"font-slot",alternateSlot?tr("首选 Tab","Primary Tab"):tr("备选 Tab","Fallback Tab"),{x+12+inner/2,y+6,inner/2,rowh},false);
        }else line("window-title",title,y+6);
        frame.push_back({"window-rule","",{x+12,y+rowh+5,inner,2},0,0,false});
        if(workspace){
            const int footerY=o.height-24-rowh-(screenMode()?lh()+18:0);
            const int stride=libraryRowStep();
            for(size_t i=0;i<rows.size();++i){
                const int top=y+rowh+20+int(i)*stride;
                const int capacity=visiblePanelRows();
                const size_t index=size_t(selected/capacity*capacity)+i;
                const LibraryDetails* details=nullptr;
                const bool entry=!moving&&index<files.size()&&files[index]!=libraryFolder.parent_path();
                int openWidth=0;
                if(picking&&entry){
                    rows[i]=(picked.count(files[index])?"[x] ":"[ ] ")+rows[i];
                    if(folder(files[index]))openWidth=4*o.interfacePx();
                }else if(entry)details=&detailsFor(files[index]);
                auto id=files.empty()?"library-empty":"window-row-"+std::to_string(i);
                paintLibraryRow(frame,id,rows[i],{x+12,top,inner-openWidth,stride-8},details,int(i)==highlight);
                if(openWidth)frame.push_back({id+"-open",tr("进入 ›","Open ›"),{x+12+inner-openWidth,top,openWidth,stride-8},68});
            }
            frame.push_back({"library-footer-rule","",{x+12,footerY-10,inner,1},128,128});
            if(!notice.empty())line("library-notice",notice,footerY-rowh-14,68);
            if(moving&&bulk)batchButtons(footerY);
            else if(moving)line("window-footer",help,footerY,68);
            else{
                const std::array<const char*,5> ids=picking?
                    std::array<const char*,5>{"pick-cancel","pick-all","pick-open","library-sort","pick-send"}:
                    std::array<const char*,5>{"library-manage","library-new-file","library-new-folder","library-sort","library-pick"};
                const std::array<const char*,4> orderNames{tr("名称↑","Name↑"),tr("最新","Newest"),tr("最早","Oldest"),tr("名称↓","Name↓")};
                const std::array<std::string,5> captions=picking?
                    std::array<std::string,5>{tr("取消 Esc","Esc Cancel"),tr("全选 A","All A"),tr("进入 →","Open →"),tr("排序 S","Sort S"),tr("传输 E","Share E")}:
                    std::array<std::string,5>{tr("管理 Tab","Manage Tab"),tr("新建 Ctrl+N","New Ctrl+N"),tr("文件夹 Ctrl+Shift+N","Folder Ctrl+Shift+N"),
                    std::string(tr("排序 S ","Sort S "))+orderNames[libraryOrder],tr("多选 B","Pick B")};
                const std::array<const char*,5> compact=picking?
                    std::array<const char*,5>{tr("取消","Cancel"),tr("全选","All"),tr("进入","Open"),tr("排序","Sort"),tr("传输","Share")}:
                    std::array<const char*,5>{tr("管理","Manage"),tr("新建","New"),tr("文件夹","Folder"),orderNames[libraryOrder],tr("多选","Pick")};
                int left=x+12;
                for(size_t i=0;i<ids.size();++i){
                    const auto caption=layoutText(captions[i],inner,measure()).rows.front();
                    const int budget=(x+12+inner-left)/int(ids.size()-i);
                    const bool fits=caption.text==captions[i]&&caption.width+20<=budget;
                    const auto fitted=fits?caption:layoutText(compact[i],budget-12,measure()).rows.front();
                    const int span=std::min(budget,fitted.width+20);
                    frame.push_back({ids[i],fitted.text,{left,footerY,span-8,rowh},68});
                    left+=span;
                }
            }
        }else{
            for(size_t i=0;i<rows.size();++i)
                line("window-row-"+std::to_string(i),rows[i],y+8+(int(i)+1)*rowh,
                     int(i)==highlight?255:0,int(i)==highlight?0:255);
            if(bulk)batchButtons(y+8+(int(rows.size())+1)*rowh);
            else for(size_t i=0;i<footer.size();++i)
                frame.push_back({"window-footer"+std::to_string(i),footer[i].text,{x+12,y+8+(int(rows.size()+i)+1)*rowh,inner,rowh}});
        }
        if(screenMode()&&!expanded()){
            const int bar=lh()+14;
            auto nav=[&](int n,int count,const char* id,const char* label){
                button(frame,id,label,{n*o.width/count,o.height-bar,o.width/count,bar});
            };
            if(view==View::Goal){
                for(int n=0;n<10;++n)button(frame,"digit-"+std::to_string(n),std::to_string(n),
                    {n*o.width/10,o.height-2*bar,o.width/10,bar});
                nav(0,3,"nav-back",tr("取消","Cancel"));nav(1,3,"nav-backspace",tr("退格","Del"));nav(2,3,"nav-confirm",tr("保存","Save"));
            }else if(view==View::Recover){
                nav(0,3,"nav-copy",tr("另存副本","Copy"));nav(1,3,"nav-confirm",tr("恢复","Restore"));nav(2,3,"nav-back",tr("返回","Back"));
            }else if(inputField()){
                nav(0,3,"nav-back",tr("取消","Cancel"));nav(1,3,"expand",tr("键盘","Keys"));nav(2,3,"nav-confirm",tr("确认","OK"));
            }else{
                nav(0,4,"nav-back",tr("返回","Back"));nav(1,4,"nav-prev",tr("上页","Prev"));nav(2,4,"nav-next",tr("下页","Next"));
                if(view==View::Library||view==View::Commands)nav(3,4,"nav-exit",tr("保存退出","Save & quit"));
                else nav(3,4,"nav-confirm",tr("确认","OK"));
            }
        }
        if(inputField()){
            const int fieldY=y+8+(fieldRow+1)*rowh;
            frame.push_back({"field-caret","",{fieldX,fieldY,2,rowh-6},0,0,false});
            if(!screenMode()&&!raw.empty())paintCandidates(frame,fieldX,fieldY,24,o.height-24);
        }
    }
    std::string punctuation(const std::string& s)const{
        if(o.scheme==InputScheme::Japanese&&s==",")return "、";
        if(s=="\""||s=="'"){
            const auto& target=inputField()?field:doc;
            const std::string_view before(target.text().data(),target.caret());
            const auto row=before.rfind('\n');
            const auto context=before.substr(row==std::string_view::npos?0:row+1);
            const std::string_view open=s=="\""? "“":"‘", close=s=="\""? "”":"’";
            const auto left=context.rfind(open),right=context.rfind(close);
            return std::string(left!=std::string_view::npos&&(right==std::string_view::npos||left>right)?close:open);
        }
        static const std::map<std::string,std::string> p={{",","，"},{".","。"},{"?","？"},{"!","！"},{":","："},{";","；"},{"(","（"},{")","）"},{"[","【"},{"]","】"},{"<","《"},{">","》"},{"\\","、"},{"^","……"},{"`","·"}};
        auto f=p.find(s);return f==p.end()?s:f->second;
    }
    bool rescueFile(const std::string& prefix,const std::string& bytes){
        for(int i=1;i<=999;++i){
            const auto path=libraryRoot/(prefix+std::to_string(i)+".md");
            if(reservedName(path))continue;
            std::string error;
            if(!createFileExclusive(path.string(),bytes,error)){
                if(errno==EEXIST)continue;
                return false;
            }
            try{return DocumentStore(path.string()).original()==bytes;}
            catch(...){return false;}
        }
        return false;
    }
    bool persistExit(bool forced){
        if(exitResult)return *exitResult;
#ifdef KWRITER_HEADLESS
        if(failWrites)return false;
#endif
        const bool saved=save();
        const bool pending=!inputField()&&!raw.empty();
        if(saved&&(!pending||writeRecovery())){exitResult=true;return true;}
        if(!forced){
            if(view==View::Commands||view==View::Library)view=View::Editor;
            status=tr("保存失败，请重试或在文稿工具中另存","Save failed. Retry or save a copy");
            return false;
        }
        if(!saved&&!rescuedBody)rescuedBody=rescueFile("救援稿-",doc.text());
        if((saved||rescuedBody)&&(!pending||rescueFile("待选编码-",raw))){
            std::cerr<<"Rescue copy verified\n";
            exitResult=true;
            return true;
        }
        return false;
    }
    bool save(){lastSave=Clock::now();
        PowerSpan timer(display.power.active()&&modified?&display.power.counters.saveUs:nullptr);
        if(modified&&!store.save(doc.text())){saveBlocked=true;status=tr("保存失败，另存 Ctrl+Shift+S","Save failed. Ctrl+Shift+S for copy");writeRecovery();return false;}
        if(display.power.active()&&modified){
            ++display.power.counters.saves;
            display.power.counters.bytes+=doc.text().size();
        }
        const auto current=modified?(counts?*counts:countWriting(doc.text())):savedCounts;
        auto gain=[](size_t after,size_t before){return after>before?after-before:0;};
        recordWriting({gain(current.words,savedCounts.words),gain(current.characters,savedCounts.characters),
                       gain(current.withPunctuation,savedCounts.withPunctuation)});
        savedCounts=current;
        if(modified){
            snapshotDue=true;
            if(!state.opened)state.opened=std::time(nullptr);
            if(lastSave-lastSnapshot>=std::chrono::minutes(10)&&!snapshot(false)){
                flashStatus(tr("正文已保存，历史版本写入失败","Text saved. History failed"));lastSnapshot=lastSave;
            }
        }
        modified=false;saveBlocked=false;status.clear();
        if(!history.save())flashStatus(tr("写作统计保存失败","Could not save stats"));
        if(raw.empty()&&!documentTrashed){
            store.clearRecoveryIfMatches(recoveryBytes.value_or(doc.text()));
            recoveryBytes.reset();
            recoveryDirty=false;
        }
        return true;
    }
    bool writeRecovery(){
        if(!recoveryDirty&&!modified&&(raw.empty()||inputField()))return true;
        std::string bytes=doc.text();
        if(!inputField()&&bytes.size()+raw.size()>1024*1024&&!raw.empty()){
            status=tr("恢复稿过大，请重连键盘","Draft too big. Reconnect keyboard");return false;
        }
        if(!inputField()&&bytes.size()+raw.size()<=1024*1024)bytes.insert(doc.caret(),raw);
        if(!store.recovery(bytes,recoveryBytes)){status=tr("恢复稿写入失败，另存 Ctrl+Shift+S","Draft failed. Ctrl+Shift+S for copy");return false;}
        recoveryBytes=std::move(bytes);recoveryDirty=false;return true;
    }
    int candidateHeight()const{return 2*bodyLh()+16;}
    void paintCandidates(Scene& frame,int caretX,int caretY,int top,int bottom,bool docked=false){
        const bool touchPanel=expanded();
        const int w=o.width,rowh=touchPanel?(board.candidates.height-8)/2:bodyLh();
        const auto metrics=touchPanel?measure():bodyMeasure();
        const Rect screen{0,0,o.width,o.height};
        auto add=[&](std::string id,std::string text,Rect box,int fg=0,int bg=255,bool border=false){
            box=clamp(box,screen);
            if(!box.empty())frame.push_back({std::move(id),std::move(text),box,fg,bg,border,false,!touchPanel});
        };
        const int inset=o.compact()?10:24;
        const bool strip=touchPanel||(docked&&o.refresh);
        const int paneW=strip?w-20:std::min(w-2*inset,900);
        const int arrow=touchPanel?std::min(w/8,std::max(w/12,lh()*2)):0;
        const int pageSlot=touchPanel?std::min(w/9,lh()*2):0;
        const int inner=paneW-20-(raw.empty()?0:2*arrow+pageSlot);
        constexpr int maxChoices=5;
        if(!raw.empty())composition=radicalActive()?radicalPage(candidatePages.back(),maxChoices):available?rime.snapshot(candidatePages.back(),maxChoices):Composition{raw,raw,{},false};
        const int paneH=touchPanel?board.candidates.height:candidateHeight();
        const int x=docked?10:std::clamp(caretX-10,inset,w-paneW-inset);
        const int y=docked?bottom-paneH:std::clamp(caretY+rowh<=bottom-paneH?caretY+rowh:caretY-paneH-4,top,std::max(top,bottom-paneH));
        add("panel","",{x,y,paneW,paneH},0,255,!docked);
        if(docked)add("dock-rule","",{x+10,y,paneW-20,2},0,touchPanel?0:144);
        const auto fit=[&](const std::string& text,int width){
            auto rows=layoutText(text,std::max(1,width),metrics).rows;
            if(rows.size()==1)return rows.front().text;
            return layoutText(text,std::max(1,width-display.measure("…",!touchPanel)),metrics).rows.front().text+"…";
        };
        if(strip&&raw.empty()){
            if(touchPanel){
                const std::string keys="?!:;\"'()/";
                const char* labels[]={"？","！","：","；","“ ”","‘ ’","（","）","/"};
                const int n=int(keys.size());
                for(int i=0;i<n;++i)
                    button(frame,"punct-"+keys.substr(i,1),directInput()?keys.substr(i,1):labels[i],
                           {x+10+i*inner/n,y+3,inner/n,paneH-6},false);
            }else add("pre","",{x+10,y+4,inner,rowh},68);
            return;
        }
        const int inkHeight=touchPanel?std::min(rowh,lh()):rowh;
        const int choiceY=y+rowh+(touchPanel?5:9);
        int used=0,visible=0;
        for(const auto& candidate:composition.candidates){
            auto label=std::to_string(visible+1)+". "+candidate;
            if(radicalActive()&&!japaneseActive())label+=" "+readingHints.at(size_t(visible));
            const auto measured=layoutText(label,inner,metrics).rows;
            const int width=measured.front().width;
            // Leave space for a longer first conversion on narrow screens.
            const int minSlot=touchPanel?std::min(inner/maxChoices,3*lh()):strip?std::min(144,inner/maxChoices):o.compact()?inner/(maxChoices+1):inner/maxChoices;
            const int slot=std::max(width+16,minSlot);
            const int remaining=inner-used;
            if(visible&&(measured.size()>1||slot>remaining))break;
            if(visible==0&&measured.size()>1)label=fit(label,remaining-8);
            const int left=x+10+used;
            add("candidate"+std::to_string(visible),label,{left,choiceY,std::min(slot,remaining),inkHeight});
            if(touchPanel)frame.back().touchBox={left,choiceY,std::min(slot,remaining),rowh};
            if(!visible)add(touchPanel?"decoration-first-choice":"first-choice","",{left,choiceY+inkHeight-3,std::min(width,remaining-4),2},0,touchPanel?0:96);
            used+=std::min(slot,remaining);
            ++visible;
        }
        composition.more=composition.more||visible<int(composition.candidates.size());
        composition.candidates.resize(size_t(visible));
        if(!visible)add("empty",radicalActive()?(raw.size()==1?(learning()?tr("输入单字全拼，如 ni","Spell one character, e.g. ni"):tr("部件全拼，如 liyu","Spell parts, e.g. liyu")):tr("无匹配，回车输入原文","No match. Enter keeps spelling")):tr("回车输入原文","Enter keeps spelling"),{x+10,choiceY,inner,rowh});
        const auto number=std::to_string(candidatePages.size());
        const int nav=std::min(inner/5,std::max(25,o.fontPx+8));
        const int pageWidth=std::max(32,display.measure("0",!touchPanel)*4+12);
        const int controls=x+10+inner-(touchPanel?0:2*nav+pageWidth);
        auto spelling=composition.preedit.empty()?raw:composition.preedit;
        const int budget=controls-x-18;
        if(radicalActive()||(available&&!isWubi(o.scheme))){
            const size_t cursor=composition.preedit.empty()?raw.size():composition.cursor;
            spelling.insert(cursor,"|");
            // Keep the insertion point visible even with a long converted prefix.
            const auto measureGlyph=metrics;
            const int reserve=measureGlyph("…")*2+measureGlyph("|");
            size_t start=cursor;
            int room=budget-reserve;
            while(start){
                size_t prev=start-1;
                while(prev&&(spelling[prev]&0xc0)==0x80)--prev;
                const int width=measureGlyph(std::string_view(spelling).substr(prev,start-prev));
                if(width>room)break;
                room-=width;start=prev;
            }
            if(start)spelling="…"+spelling.substr(start);
        }
        if(rime.correcting())spelling=tr("纠错 ","Correct ")+spelling;
        add("pre",fit(spelling,budget),{x+10,y+4+rowh-inkHeight,controls-x-14,inkHeight},touchPanel||(strip&&o.refresh==2)?0:68);
        auto centerText=[&](const char* id,const std::string& label,int left,int width){
            const int aligned=touchPanel?left:left+std::max(0,(width-layoutText(label,width,metrics).rows.front().width)/2);
            add(id,label,{aligned,y+4,left+width-aligned,rowh});
        };
        if(touchPanel){
            const int left=x+10+inner;
            // The page indicator and arrows share a baseline and never move between pages.
            button(frame,"choice-page",number,{left+arrow,y+3,pageSlot,paneH-6},false);
            if(candidatePages.size()>1)button(frame,"choice-prev","<",{left,y+3,arrow,paneH-6},false);
            if(composition.more)button(frame,"choice-next",">",{left+arrow+pageSlot,y+3,arrow,paneH-6},false);
            return;
        }
        if(candidatePages.size()>1)centerText("choice-prev","‹",controls,nav);
        if(visible)centerText("choice-page",number,controls+nav,pageWidth);
        if(composition.more)centerText("choice-next","›",controls+nav+pageWidth,nav);
        if(!docked)add("divider","",{x+10,y+rowh+5,inner,1},0,0);
    }
    bool helpOpen=false;
    int helpTopic=0;
    void showReading(bool preview=false,bool help=false){
        if(help&&!helpOpen)helpTopic=0;
        helpOpen=help;
        if(!preview)previewPath.clear();
        readingRows.clear();
        static const char* helpTopics[]={
        tr("打开文稿　Ctrl+O\n新建文稿　Ctrl+N\n保存退出　Ctrl+Q\n\n中英切换　Ctrl+空格\n拆字　Shift+U 后输入部件全拼，如 liyu → 翊\n切换方案　Ctrl+Shift+空格\n罗马音　Tab 汉字　数字选词\n人名间隔号 ·　Ctrl+.\n\n查找　Ctrl+F\n书签　Ctrl+K\n写作统计　Ctrl+J","Open   Ctrl+O\nNew   Ctrl+N\nSave and quit   Ctrl+Q\n\nToggle IME   Ctrl+Space\nComponents   Shift+U then liyu\nNext scheme   Ctrl+Shift+Space\nRomaji   Tab Kanji, 1-5 select\nMiddle dot   Ctrl+.\n\nFind   Ctrl+F\nBookmark   Ctrl+K\nStats   Ctrl+J"),
        tr("管理文件　文稿页按 Tab\n移动　M → 目标文件夹 → 空格\n删除　Delete → Enter\n恢复　管理 → 废纸篓\n\n保存失败　Ctrl+Shift+S 另存\n恢复草稿　提示页按 C 另存\n\n分章与历史　菜单 → 文稿工具","Manage   Tab in Files\nMove   M → folder → Space\nDelete   Delete → Enter\nRestore   Manage → Trash\n\nSave a copy   Ctrl+Shift+S\nRecover as a copy   C\n\nChapters and history   Document tools"),
        tr("打开互传　Ctrl+Shift+E\n两端连接同一 Wi-Fi\n\n允许接收　I\n更新快照　U\n打开收件箱　O\n\n回传稿对照　原稿按 Ctrl+D\n逐处合并　M → 空格选中 → V 预览\n保存合稿　R → Y","Open transfer   Ctrl+Shift+E\nUse the same Wi-Fi network\n\nEnable receiving   I\nUpdate snapshot   U\nInbox   O\n\nCompare   Ctrl+D in original\nMerge   M → Space to select → V to preview\nSave   R → Y")
    };
        const std::string_view body=help?helpTopics[helpTopic]:std::string_view(preview?(showingDiff?diffBody:previewText):doc.text());
        const bool markdown=!preview&&!help&&std::filesystem::path(o.file).extension()==".md";
        char fence=0;
        size_t fenceSize=0;
        for(size_t at=0;at<=body.size();){
            auto end=body.find('\n',at);
            if(end==std::string_view::npos)end=body.size();
            auto line=body.substr(at,end-at);
            if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
            if(markdown&&markdownFence(line,fence,fenceSize)){at=end+1;continue;}

            const int em=std::max(1,display.measure("中"));
            const int available=o.width-72;
            ReadingRow format;
            if(markdown){
                int columns=0;
                while(!line.empty()&&(line.front()==' '||line.front()=='\t')){
                    columns+=line.front()=='\t'?4-columns%4:1;
                    line.remove_prefix(1);
                }
                format.inset=std::min(available/3,columns*display.measure(" "));
            }
            bool prose=!preview&&!help&&!fence&&!format.inset;
            if(markdown&&!fence){
                if(!line.empty()&&line.front()=='>'){
                    format.quote=true;
                    line.remove_prefix(1+(line.substr(1,1)==" "));
                }
                const auto heading=markdownHeading(line);
                if(heading.level){
                    format.heading=int(heading.level);
                    line=line.substr(heading.start,heading.end-heading.start);
                }else{
                    const auto list=markdownList(line);
                    if(list.markerEnd){
                        format.task=list.task;
                        if(!list.task)format.marker=list.numbered?std::string(line.substr(0,list.markerEnd)):"•";
                        line.remove_prefix(list.body);
                    }
                }
                prose=prose&&!format.quote&&!format.heading&&!format.task&&format.marker.empty();
            }

            std::string rendered;
            if(markdown&&!fence){
                std::vector<MarkdownSpan> spans;
                markdownSpans(line,0,line.size(),format.heading?Bold:0u,spans);
                for(const auto& span:spans){
                    if(format.styles.empty()||format.styles.back().second!=span.style)
                        format.styles.emplace_back(rendered.size(),span.style);
                    rendered.append(line.substr(span.from,span.to-span.from));
                }
                if(format.styles.size()==1&&!format.styles.front().second)format.styles.clear();
            }else rendered=line;
            const int markerWidth=format.task?taskGutter(o.interfacePx()):format.marker.empty()?0:
                layoutText(format.marker,available,measure()).rows.front().width+display.measure(" ");
            const int gutter=(format.quote?std::max(8,em/2):0)+markerWidth;
            const ParagraphStyle style{prose?paragraphIndent(false):0,em,prose,prose};
            bool first=true;
            for(auto& row:layoutText(rendered,available-format.inset-gutter,measure(),style).rows){
                ReadingRow item;
                item.inset=format.inset+gutter;
                item.heading=format.heading;
                item.quote=format.quote;
                item.quoteX=32+format.inset;
                if(first){item.marker=format.marker;item.task=format.task;}
                for(size_t n=0;n<format.styles.size();++n){
                    const auto [offset,flags]=format.styles[n];
                    const auto stop=n+1<format.styles.size()?format.styles[n+1].first:rendered.size();
                    if(offset<row.end&&stop>row.start)
                        item.styles.emplace_back(std::max(offset,row.start)-row.start,flags);
                }
                std::vector<Stop>().swap(row.stops);
                item.layout=std::move(row);
                readingRows.push_back(std::move(item));
                first=false;
            }
            at=end+1;
        }
        if(readingRows.empty())readingRows.emplace_back();
        readingPages={0};
        const int capacity=o.height-64-2*lh();
        int used=0;
        for(size_t i=0;i<readingRows.size();++i){
            if(used&&used+lh()>capacity){readingPages.push_back(i);used=0;}
            used+=lh()+(helpOpen?4:int(readingRows[i].layout.paragraphEnd)*7);
        }
        readingPage=(preview||help)?0:std::min(rememberedPage,int(readingPages.size())-1);
        view=View::Read;
    }
    void paintReading(bool clean){
        const int width=o.width-48,row=lh();
        const size_t page=size_t(readingPage),first=readingPages[page];
        const size_t end=page+1<readingPages.size()?readingPages[page+1]:readingRows.size();
        static const char* helpNames[]={tr("写作","Writing"),tr("文稿","Files"),tr("互传","Transfer")};
        std::string title=helpOpen?tr("使用帮助 · ","Help · ")+std::string(helpNames[helpTopic]):previewPath.empty()?tr("阅读预览","Reading"):shelf==Shelf::Revisions?tr("M 逐处合并   R 整篇替换","M Merge   R Replace all"):tr("历史版本   R 恢复","History   R Restore");
        if(merging)title=mergePreview?tr("合稿预览   R 保存","Merge preview   R Save"):tr("修改 ","Change ")+std::to_string(editIndex+1)+"/"+std::to_string(edits.size())+tr("   空格切换","   Space Toggle");
        if(confirmUpdate)title=merging?tr("合并 ","Merge ")+std::to_string(chosenCount())+tr(" 处？Y 确认"," changes? Y Confirm"):tr("整篇替换？Y 确认","Replace all? Y Confirm");
        Scene frame{
            {"read-title",title,{24,24,width,row},0,255,false},
            {"read-rule","",{24,24+row,width,1},0,0,false}
        };
        int y=32+row;
        for(size_t i=first;i<end;++i){
            const auto& item=readingRows[i];
            const auto& line=item.layout;
            int x=32+item.inset+line.indent;
            const auto id="read-"+std::to_string(i-first);
            if(item.quote){
                frame.push_back({id+"-quote","",{item.quoteX,y+3,3,row-6},96,96});
            }
            if(!item.marker.empty()){
                const int span=layoutText(item.marker,width,measure()).rows.front().width+display.measure(" ");
                frame.push_back({id+"-marker",item.marker,{x-span,y,span,row}});
            }
            if(item.task){
                paintTaskBox(frame,id,x-taskGutter(o.interfacePx()),y,row,o.interfacePx(),item.task,0);
            }
            if(line.gaps.empty()&&item.styles.empty()){
                frame.push_back({id,line.text,{x,y,o.width-32-x,row}});
            }else{
                size_t from=0,part=0,styleAt=0,gapAt=0;
                unsigned flags=0;
                while(from<line.text.size()){
                    if(styleAt<item.styles.size()&&item.styles[styleAt].first==from)
                        flags=item.styles[styleAt++].second;
                    if(gapAt<line.gaps.size()&&line.gaps[gapAt].first==from)
                        x+=line.gaps[gapAt++].second;
                    size_t to=line.text.size();
                    if(styleAt<item.styles.size())to=std::min(to,item.styles[styleAt].first);
                    if(gapAt<line.gaps.size())to=std::min(to,line.gaps[gapAt].first);
                    const auto text=line.text.substr(from,to-from);
                    const int advance=layoutText(text,width,measure()).rows.front().width;
                    const int box=std::min(o.width-24-x,std::max(advance,1));
                    if(box>0)
                        frame.push_back({id+"-"+std::to_string(part++),text,{x,y,box,row},
                                         0,255,false,bool(flags&Bold),false,bool(flags&Italic),bool(flags&Strike),true});
                    x+=advance;
                    from=to;
                }
            }
            if(item.heading==1&&line.paragraphEnd)
                frame.push_back({id+"-heading-rule","",{32+item.inset,y+row+1,width-16-item.inset,1},153,153});
            y+=lh()+(helpOpen?4:int(line.paragraphEnd)*7);
        }
        const auto pages=readingPages.size();
        const auto help=helpOpen?tr("← → 换主题   ↑↓ 翻页   Esc 返回","← → Topic   ↑↓ Page   Esc Back"):std::to_string(readingPage+1)+" / "+std::to_string(pages)+(previewPath.empty()?tr("   ↑↓ 翻页   Esc 编辑","   ↑↓ Page   Esc Edit"):confirmUpdate?tr("   Esc 取消，保存前备份","   Esc Cancel. Back up before saving"):merging?(mergePreview?tr("   Esc 继续选择","   Esc Resume selection"):tr("  ← → 切换  V 预览  R 保存","  ← → Change  V Preview  R Save")):showingDiff?tr("   V 看全文   Esc 返回","   V Full text   Esc Back"):tr("   V 看差异   Esc 返回","   V Diff   Esc Back"));
        frame.push_back({"read-footer",layoutText(help,width-8,measure()).rows.front().text,{24,o.height-24-row,width,row},0,255,false});
        display.queue(std::move(frame),clean);
    }
    std::string writingTime()const{
        const auto minutes=std::chrono::duration_cast<std::chrono::minutes>(focusTimer.elapsed(Clock::now())).count();
        return std::to_string(minutes)+tr(" 分钟"," min");
    }
    void paintStats(bool clean){
        const int margin=o.compact()?12:32,row=lh(),width=o.width-2*margin;
        const Rect screen{0,0,o.width,o.height};
        Scene frame;
        auto fill=[&](std::string id,Rect box,int gray){
            box=clamp(box,screen);
            if(!box.empty())frame.push_back({std::move(id),"",box,0,gray});
        };
        auto line=[&](const char* id,const std::string& value,int x,int y,int w,int gray=0){
            const auto box=clamp({x,y,w,row},screen);
            if(!box.empty())frame.push_back({id,layoutText(value,w-6,measure()).rows.front().text,box,gray});
        };
        const auto now=std::time(nullptr);
        const auto today=history.at(writingDate(now)),total=history.total();
        const int back=std::min(width/3,3*o.interfacePx());
        const int titleWidth=5*o.interfacePx();
        line("stats-title",tr("写作总览","Overview"),margin,margin,titleWidth);
        int streak=0;
        const int skip=amount(today)?0:1;
        while(streak<40000&&amount(history.at(writingDate(now,-streak-skip))))++streak;
        const auto goal=dailyGoal?tr("目标 G  ","Goal G  ")+std::to_string(dailyGoal)+" "+unit():tr("设目标 G","Goal G");
        const int availableWidth=width-back-titleWidth;
        const auto detail=streak?goal+tr("   连续 ","   Streak ")+std::to_string(streak)+tr(" 天"," days"):goal;
        line("stats-goal",layoutText(detail,availableWidth-6,measure()).rows.size()==1?detail:goal,
             margin+titleWidth,margin,availableWidth,68);
        line("stats-back",tr("返回","Back"),o.width-margin-back,margin,back,68);
        fill("stats-rule",{margin,margin+row+5,width,1},136);
        const int summary=margin+row+16;
        const auto hours=std::to_string(total.seconds/3600);
        const auto minutes=std::to_string(total.seconds/60%60);
        auto summaryText=tr("今日  ","Today  ")+std::to_string(amount(today))+" "+unit()+"  ·  "+std::to_string(today.seconds/60)+tr(" 分钟"," min");
        if(dailyGoal){
            summaryText+=amount(today)>=dailyGoal?tr("   已达标","   Goal met"):tr("   还差 ","   Left ")+std::to_string(dailyGoal-amount(today))+" "+unit();
            if(amount(today))fill("stats-progress",{margin,summary+row+3,std::max(1,int(width*std::min<uint64_t>(amount(today),dailyGoal)/dailyGoal)),3},68);
        }
        line("stats-today",summaryText,margin,summary,width,68);

        const int powerY=summary+row+14;
        const int chartY=powerY+row+6;
        const int tabWidth=2*o.interfacePx()+8;
        const int monthX=o.width-margin-tabWidth;
        line("stats-week",tr("本周","Week"),margin,chartY,tabWidth,chartMonthly?102:0);
        line("stats-month",tr("本月","Month"),monthX,chartY,tabWidth,chartMonthly?0:76);
        const int powerX=margin;
        const int button=5*o.interfacePx()+16;
        line("stats-diag",display.power.label(),o.width-margin-button,powerY,button,68);
        const int powerWidth=o.width-margin-powerX-button;
        const auto power=battery.summary();
        auto fittedPower=power;
        if(layoutText(power,powerWidth-6,measure()).rows.size()>1)fittedPower=battery.summary(true);
        if(layoutText(fittedPower,powerWidth-6,measure()).rows.size()>1)
            fittedPower=tr("本次 ","Session ")+battery.headerPower();
        line("stats-power",fittedPower,powerX,powerY,powerWidth,68);
        fill("stats-period-tab",{chartMonthly?monthX:margin,chartY+row-2,2*o.interfacePx(),2},34);
        const auto month=WritingMonth::local(now);
        const auto displayedMonth=month.offset(chartMonth);
        const auto todayDate=writingDate(now);
        std::tm local{};
        const int mondayOffset=localtime_r(&now,&local)?(local.tm_wday+6)%7:0;
        const int days=chartMonthly?displayedMonth.days():7;
        const int year=month.year+chartYear;
        const WritingMonth january{year,1};
        const int weekday=january.firstWeekday();
        const int yearDays=337+WritingMonth{year,2}.days();
        const int weeks=(weekday+yearDays+6)/7;
        const int start=chartY+row+14;
        const int footer=o.height-margin;
        // Keep the weekly columns full width. On a short screen, use
        // shallower cells to leave room for the bar chart above.
        const int cellHeight=std::max(3,std::min(width/weeks,(footer-start-6*row-50)/7));
        const int chartSpace=footer-start-6*row-7*cellHeight-46;
        const int barHeight=std::clamp(chartSpace,row/2,4*row);
        const int baseline=start+2*row+barHeight+8;
        const int heatY=baseline+row+24;
        const int nav=std::min(3*o.interfacePx()+8,width/5);
        std::array<std::string,31> dates{};
        std::array<std::uint64_t,31> amounts{};
        std::uint64_t peak=0;
        for(int i=0;i<days;++i){
            dates[size_t(i)]=chartMonthly?displayedMonth.date(i+1):writingDate(now,i-mondayOffset);
            amounts[size_t(i)]=amount(history.at(dates[size_t(i)]));
            peak=std::max(peak,amounts[size_t(i)]);
        }

        const auto period=chartMonthly?std::to_string(displayedMonth.year)+tr(" 年 "," / ")+std::to_string(displayedMonth.month)+tr(" 月"," "):tr("写作统计","Writing stats");
        const int center=o.width/2;
        const int heading=std::min(width/3,10*o.interfacePx()+16);
        const int monthNav=std::min(width/9,2*o.interfacePx()+14);
        const int headingX=center-heading/2;
        auto aligned=[&](const char* id,const std::string& text,int x,int span,bool right=false,int gray=68){
            const auto fitted=layoutText(text,std::max(1,span-6),measure()).rows.front();
            const int space=std::max(0,span-fitted.width-6);
            const int inset=right?space:space/2;
            line(id,fitted.text,x+inset,start,span-inset,gray);
        };
        if(chartMonthly&&chartMonth>-1200)
            aligned("stats-month-prev","<",headingX-monthNav,monthNav);
        aligned("stats-bars-title",period,headingX,heading,false,0);
        if(chartMonthly&&chartMonth<0)
            aligned("stats-month-next",">",headingX+heading,monthNav);
        const int side=headingX-monthNav-margin;
        const auto wordCount=std::to_string(amount(total))+" "+unit();
        const auto timeCount=hours+tr(" 小时 "," h ")+minutes+tr(" 分钟"," min");
        const auto totalWordLabel=tr("累计 ","Total ")+wordCount;
        std::string totalTimeLabel=timeCount;
        if(layoutText(timeCount,side-6,measure()).rows.size()>1)
            totalTimeLabel=hours+tr("小时","h ")+minutes+tr("分钟","m");
        if(layoutText(totalTimeLabel,side-6,measure()).rows.size()>1){
            line("stats-total-time",timeCount,center,start+row,width/2,68);
        }else aligned("stats-total-time",totalTimeLabel,o.width-margin-side,side,true);
        line("stats-total-words",layoutText(totalWordLabel,side-6,measure()).rows.size()==1?totalWordLabel:wordCount,
             margin,start,side,68);
        const int controlsX=o.width-margin-2*nav;
        if(!peak)line("stats-empty",tr("暂无记录","No entries"),margin,start+row,width/2,68);
        const int chartX=margin,chartWidth=width;
        fill("stats-baseline",{chartX,baseline,chartWidth,1},153);
        for(int i=0;i<days;++i){
            const int x=chartX+i*chartWidth/days,next=chartX+(i+1)*chartWidth/days;
            const int slot=next-x,barWidth=std::max(1,slot*3/5);
            const auto value=amounts[size_t(i)];
            if(value&&dates[size_t(i)]<=todayDate){
                const int bar=std::max(2,int(value*std::uint64_t(barHeight)/peak));
                fill("stats-bar-"+std::to_string(i),{x+(slot-barWidth)/2,baseline-bar,barWidth,bar},
                    dates[size_t(i)]==todayDate?17:68);
            }
            if(dates[size_t(i)].size()==10&&(!chartMonthly||i==0||i==days-1||((i+1)%5==0&&i+3<days))){
                const auto day=dates[size_t(i)].substr(dates[size_t(i)][8]=='0'?9:8);
                const int label=layoutText(day,width,measure()).rows.front().width+6;
                const int labelX=std::clamp(x+(slot-label)/2,chartX,chartX+chartWidth-label);
                const auto id="stats-date-"+std::to_string(i);
                line(id.c_str(),day,labelX,baseline+4,label,68);
            }
        }

        const int heatGap=std::clamp(std::min(width/weeks,cellHeight)/6,1,3);
        const int headingWidth=width-2*nav;
        if(heatY+3*row+7*cellHeight+12<=footer){
            line("stats-heat-title",std::to_string(year)+tr(" 年热力图"," activity"),margin,heatY,headingWidth);
            if(chartYear>-100)line("stats-year-prev",tr("上年","Prev"),controlsX,heatY,nav,68);
            if(chartYear<0)line("stats-year-next",tr("下年","Next"),controlsX+nav,heatY,nav,68);
            const int gridY=heatY+2*row;
            auto columnX=[&](int column){return margin+column*(width+heatGap)/weeks;};
            std::array<std::uint64_t,366> heat{};
            std::uint64_t maximum=0;
            int yearDay=0,recordedDays=0;
            for(int m=1;m<=12;++m){
                const WritingMonth cellMonth{year,m};
                const int week=(weekday+yearDay)/7;
                if(m%2==1){
                    const auto id="stats-heat-month-"+std::to_string(m);
                    line(id.c_str(),std::to_string(m)+tr(" 月"," "),columnX(week),heatY+row,
                        std::min(8*width/weeks,o.width-margin-columnX(week)),68);
                }
                for(int day=1;day<=cellMonth.days();++day){
                    const auto date=cellMonth.date(day);
                    if(date>todayDate)break;
                    const auto value=amount(history.at(date));
                    heat[size_t(recordedDays++)]=value;
                    maximum=std::max(maximum,value);
                }
                yearDay+=cellMonth.days();
            }
            const int grayscale[]={238,187,136,85,34};
            for(int i=0;i<yearDays;++i){
                const auto value=heat[size_t(i)];
                const int shade=value&&maximum?int((value*4+maximum-1)/maximum):0;
                const int cell=weekday+i;
                const int column=cell/7;
                fill("stats-heat-"+std::to_string(i),
                    {columnX(column),gridY+(cell%7)*cellHeight,
                     columnX(column+1)-columnX(column)-heatGap,cellHeight-heatGap},
                    i<recordedDays?grayscale[shade]:254);
            }
            const int legendY=gridY+7*cellHeight+8;
            const int label=std::min(2*o.interfacePx(),width/6);
            const int chip=std::min(19,width/weeks);
            line("stats-heat-low",tr("少","Less"),margin,legendY,label,68);
            for(int i=0;i<5;++i)
                fill("stats-legend-"+std::to_string(i),
                    {margin+label+i*(chip+4),legendY+(row-chip)/2,chip,chip},grayscale[i]);
            line("stats-heat-high",tr("多","More"),margin+label+5*(chip+4),legendY,label,68);
        }
        display.queue(std::move(frame),clean);
    }
    uint64_t layoutSince=0;
    unsigned previousRotation=0;
    bool wasExpanded=false,wasSymbols=false,wasShift=false;
    KeyboardLayout board;
    Scene cachedKeys;
    std::tuple<int,int,int,int,bool,bool,bool,bool,bool,bool,InputScheme,std::string> keyboardState;
    bool symbols=false,shiftOnce=false;
    View previousView=View::Editor;
    bool expanded()const{return screenMode()&&input.panelVisible&&(view==View::Editor||inputField());}
    void button(Scene& frame,const std::string& id,std::string label,Rect box,bool border=true){
        auto fit=layoutText(label,std::max(1,box.width-4),measure()).rows.front();
        if(fit.text!=label&&id=="nav-exit")fit=layoutText(tr("退出","Quit"),box.width-4,measure()).rows.front();
        int dx=std::max(2,(box.width-fit.width)/2);
        // These controls sit on white backing. Only the label changes when
        // a composition starts or ends. Keep the full box for hit testing.
        if(!border&&(id.rfind("punct-",0)==0||id.rfind("choice-",0)==0||
                     id=="key-Escape"||id=="key-Library")){
            Rect ink{box.x+dx,box.y+std::max(1,(box.height-lh())/2),
                     std::min(box.width-dx-1,fit.width+4),std::min(lh(),box.height-2)};
            frame.push_back({id,fit.text,ink});
            frame.back().touchBox=box;
            return;
        }
        frame.push_back({id,"",box,0,255,border});
        frame.push_back({"decoration-"+id,fit.text,{box.x+dx,box.y+std::max(1,(box.height-lh())/2),
                         box.width-dx-1,std::min(lh(),box.height-2)}});
    }
    std::string inputLabel()const{
        return directInput()?tr("英文","English"):schemeName(o.scheme);
    }
    static const char* schemeName(InputScheme scheme){
        switch(scheme){
            case InputScheme::Sogou:return tr("搜狗双拼","Sogou");
            case InputScheme::Natural:return tr("自然码双拼","Ziranma");
            case InputScheme::Flypy:return tr("小鹤双拼","Flypy");
            case InputScheme::Wubi86:return tr("五笔86","Wubi 86");
            case InputScheme::Wubi98:return tr("五笔98","Wubi 98");
            case InputScheme::Japanese:return tr("ローマ字","Romaji");
            default:return tr("全拼","Pinyin");
        }
    }
    void paintBoard(Scene& frame){
        if(!expanded())return;
        paintCandidates(frame,0,0,board.top,board.candidates.y+board.candidates.height,true);
        if(cachedKeys.empty())buildKeys(cachedKeys);
        frame.insert(frame.end(),cachedKeys.begin(),cachedKeys.end());
    }
    void buildKeys(Scene& frame){
        for(const auto& key:board.keys){
            const auto id="key-"+key.id;
            const auto b=key.box;
            const bool tool=b.y+b.height==o.height;
            if(key.id=="Backspace"||(key.id=="Enter"&&!inputField())){
                frame.push_back({id,"",b});
                frame.back().icon=key.id=="Backspace"?KeyIcon::Backspace:KeyIcon::Return;
                continue;
            }
            const bool space=key.id==" ";
            const bool japanese=!directInput()&&o.scheme==InputScheme::Japanese;
            const auto label=japanese&&key.id=="Language"?tr("日","JP"):
                             japanese&&key.id==","?"、":key.label;
            const int ui=o.interfacePx();
            const int pad=std::max(3,b.height/10);
            Rect ink=b;
            if(space){
                ink={b.x+pad,b.y+pad,b.width-2*pad,b.height-2*pad};
                frame.push_back({"decoration-space-outline","",ink,0,255,true});
                ink={ink.x+2,ink.y+2,ink.width-4,ink.height-4};
            }
            // Keep the changing Files/Cancel label independent of the rule.
            if(tool){ink.y+=2;ink.height-=4;}
            const bool single=key.id.size()==1&&!space;
            const bool letter=single&&key.id[0]>='a'&&key.id[0]<='z';
            const int px=letter?std::max(18,(std::max(ui,b.height*2/5)*5+3)/6):
                         single?std::max(ui,b.height*2/5):std::max(ui,b.height/4);
            Rect legend=ink;
            if(space){legend.x+=ink.width/3;legend.width=ink.width-2*(ink.width/3);}
            frame.push_back({id,label,legend});
            frame.back().keyPx=std::min(px,legend.height*3/4);
            frame.back().touchBox=b;
            if(space){
                const int small=std::min(ink.height*2/5,std::max(13,ui*2/3));
                const int right=ink.x+ink.width-pad;
                const int width=ink.width/3-pad;
                frame.push_back({"decoration-scheme-hint",inputLabel(),
                                 {right-width,ink.y+ink.height-pad/2-small,width,small},102});
                frame.back().keyPx=small;
                frame.back().corner=true;
            }
            if(tool||b.y==board.candidates.y+board.candidates.height)
                frame.push_back({"decoration-top-"+id,"",{b.x,b.y,b.width,1},0,0});
        }
    }
    void paint(bool clean=false,bool zooming=false,bool typing=false){
        if(documentTrashed&&(view==View::Editor||view==View::Commands||view==View::Rotation))showLibrary();
        if(previousView!=view||wasExpanded!=expanded()||wasSymbols!=symbols||wasShift!=shiftOnce||
           previousRotation!=display.touchRotation()){
            layoutSince=Display::micros();
            previousRotation=display.touchRotation();
        }
        if(previousView!=view){
            previousView=view;
            if(screenMode())input.panelVisible=true;
            symbols=shiftOnce=false;
        }
        wasExpanded=expanded();wasSymbols=symbols;wasShift=shiftOnce;
        if(expanded()){
            const auto state=std::make_tuple(o.width,o.height,lh(),bodyLh(),symbols,shiftOnce,directInput(),inputField(),!raw.empty(),distractionFree,o.scheme,std::string(o.font));
            if(board.keys.empty()||state!=keyboardState){
                keyboardState=state;
                cachedKeys.clear();
                board=keyboardLayout(o.width,o.height,lh(),bodyLh(),symbols,shiftOnce,directInput(),inputField(),!raw.empty(),distractionFree);
            }
            if(board.bottom-board.top<2*bodyLh()){
                input.panelVisible=false;
                flashStatus(tr("空间不足，请缩小字号","Reduce font size"));
            }
        }else if(!board.keys.empty())board={};
        display.keyboardY=expanded()?board.candidates.y+board.candidates.height:0;
        if(view!=View::Editor)focusTimer.pause(Clock::now());
        if(view!=View::Editor)browseOrigin.reset();
        if(view!=View::Editor||!o.focus||!typewriter)lastFocusOrigin.reset();
        if(view==View::Export){paintExport(clean);return;}
        if(view==View::Stats){paintStats(clean);return;}
        if(view==View::Read){paintReading(clean);return;}
        const int w=o.width,h=o.height,rowh=lh(),bodyRow=bodyLh(),pad=24;const Rect screen{0,0,w,h};
        if(view!=View::Editor&&view!=View::Commands&&view!=View::Rotation){
            Scene libraryScene;
            paintPanel(libraryScene);
            paintBoard(libraryScene);
            display.queue(std::move(libraryScene),clean);
            return;
        }
        const bool showFooter=!distractionFree||!status.empty()||!transientStatus.empty()||input.source==kw::InputSource::NoInput;
        const bool retrySave=screenMode()&&view==View::Editor&&saveBlocked&&raw.empty();
        const int top=retrySave?rowh+12:expanded()?(distractionFree&&(!status.empty()||!transientStatus.empty())?rowh:board.top):distractionFree?pad:pad+rowh+14;
        const int footerTop=h-pad-rowh-8;
        const size_t current=layout.caretRow(doc.caret());
        // Keep the body viewport independent of composition and caret movement.
        const int dockSpace=candidateHeight()+6;
        const bool docked=!expanded()&&o.fixed&&footerTop-top>=bodyRow+dockSpace;
        const int bottom=expanded()?board.bottom:footerTop-(docked?dockSpace:0);
        const bool fixedLine=typewriter||o.fixed;
        const int target=fixedLine?std::clamp(h*o.percent/100-bodyRow/2,top,
            std::max(top,bottom-bodyRow)):bottom-bodyRow;
        if(!fixedLine)scrollOrigin=std::clamp(scrollOrigin,
            std::max(0,bodyOffsets[current]-(target-top)),bodyOffsets[current]);
        const int origin=browseOrigin.value_or(fixedLine?bodyOffsets[current]-(target-top):scrollOrigin);
        const bool viewportMoved=visibleOrigin!=origin;
        editorTop=top;editorBottom=bottom;visibleOrigin=origin;
        auto initial=std::lower_bound(bodyOffsets.begin(),bodyOffsets.end(),origin);
        const size_t first=size_t(initial-bodyOffsets.begin());
        Scene frame;auto add=[&](std::string id,std::string text,Rect box,int fg=0,int bg=255,bool border=false,bool bold=false,bool body=false){box=clamp(box,screen);if(!box.empty())frame.push_back({std::move(id),std::move(text),box,fg,bg,border,bold,body});};
        if(retrySave){
            button(frame,"save-retry",tr("保存失败 · 重试","Save failed · Retry"),{0,0,w/2,top});
            button(frame,"save-copy",tr("另存副本","Copy"),{w/2,0,w-w/2,top});
        }else if(expanded()&&distractionFree&&(!status.empty()||!transientStatus.empty())){
            add("title",layoutText(status.empty()?transientStatus:status,w-2*pad,measure()).rows.front().text,{pad,0,w-2*pad,rowh});
        }else if(expanded()&&!distractionFree){
            const auto title=std::filesystem::path(o.file).stem().string();
            if(!counts)counts=countWriting(doc.text());
            const int y=std::max(0,(top-rowh)/2);
            int right=w-pad;
            auto metric=[&](const char* id,const std::string& value){
                if(value.empty())return;
                const int span=layoutText(value,w,measure()).rows.front().width+6;
                if(right-span<pad+4*o.interfacePx())return;
                right-=span;
                add(id,value,{right,y,span,rowh},68);
                right-=o.interfacePx()/2;
            };
            metric("save-state",modified?tr("待保存","Unsaved"):tr("已保存","Saved"));
            if(lan.active())metric("transfer",lan.inbox?tr("可收稿","Receiving"):tr("可取稿","Sharing"));
            metric("battery",battery.headerPower());
            metric("count",std::to_string(amount(*counts))+" "+unit());
            metric("time",writingTime());
            const auto message=!status.empty()?status:!transientStatus.empty()?transientStatus:title;
            const auto lines=layoutText(message,right-pad,measure()).rows;
            add("title",lines.size()==1?message:layoutText(message,std::max(1,right-pad-o.interfacePx()),measure()).rows.front().text+"…",
                {pad,y,right-pad,rowh});
            add("topRule","",{pad,top-2,w-2*pad,1},0,144);
        }else if(!distractionFree){
            if(!counts)counts=countWriting(doc.text());
            const auto total=amount(*counts);
            const char* label=unit();
            const auto level=battery.headerPower();
            const int availableWidth=w-2*pad;
            const int gap=std::max(12,o.interfacePx()/2);
            auto button=interfaceSizeButton(pad,pad);
            const int titleX=pad+button.box.width+gap;
            frame.push_back(std::move(button));
            int right=w-pad;
            auto metric=[&](const char* id,const std::string& value,int budget){
                const auto rows=layoutText(value,budget,measure()).rows;
                if(rows.size()!=1||rows.front().width+8>budget)return;
                const int width=rows.front().width+8;
                right-=width;
                add(id,value,{right,pad,width,rowh},68);
                right-=gap;
            };
            auto titleBudget=[&]{return right-titleX-2*o.interfacePx()-gap;};
            if(!level.empty())metric("battery",level,std::min(availableWidth/3,titleBudget()));
            if(availableWidth>=20*o.interfacePx())
                metric("time",writingTime(),std::min(availableWidth/4,titleBudget()));
            metric("count",std::to_string(total)+" "+label,std::min(availableWidth/3,titleBudget()));
            const int titleWidth=right-titleX;
            const auto title=std::filesystem::path(o.file).stem().string();
            auto lines=layoutText(title,titleWidth-8,measure()).rows;
            std::string text=lines.front().text;
            if(lines.size()>1)
                text=layoutText(title,titleWidth-display.measure("…")-8,measure()).rows.front().text+"…";
            add("title",text,{titleX,pad,titleWidth,rowh});
            add("topRule","",{pad,top-5,availableWidth,1},0,170);
        }
        firstVisible=first;
        firstBodyX=32;
        int caretY=-1;
        const auto bounds=std::minmax({selection.value_or(doc.caret()),doc.caret()});
        for(size_t i=first;i<layout.rows.size();++i){
            const int y=top+bodyOffsets[i]-origin;
            if(y+bodyRow>bottom)break;
            const int bodyX=firstBodyX+layout.rows[i].indent;
            const std::string rowId="row"+std::to_string(i-size_t(first));
            const int fg=o.focus&&i!=current?153:0;
            const auto& row=layout.rows[i];
            const size_t start=std::max(bounds.first,row.start),end=std::min(bounds.second,row.end);
            const bool styled=i!=current&&start>=end&&i<markdownRows.size()&&
                (markdownRows[i].quote||markdownRows[i].task||!markdownRows[i].spans.empty());
            add(rowId,styled?std::string{}:layout.rows[i].text,{bodyX,y,w-32-bodyX,bodyRow},fg,255,false,false,true);
            if(!frame.empty()&&frame.back().id==rowId)frame.back().exactAdvance=true;
            if(styled){
                const auto& formatted=markdownRows[i];
                int x=bodyX;
                if(formatted.task){
                    paintTaskBox(frame,"task-hit-"+std::to_string(layout.rows[i].start),
                                 bodyX+formatted.boxX,y,bodyRow,o.fontPx,formatted.task,fg);
                    x+=formatted.boxX+taskGutter(o.fontPx);
                }
                if(formatted.quote){add(rowId+"-quote","",{x,y+5,3,bodyRow-10},0,96);x+=14;}
                for(size_t j=0;j<formatted.spans.size()&&x<w-pad-8;++j){
                    const auto& span=formatted.spans[j];
                    const auto portion=layoutText(span.first,w-pad-x-8,bodyMeasure()).rows.front();
                    const int slot=std::min(w-pad-x,std::max(1,portion.width));
                    const auto flags=span.second;
                    frame.push_back({rowId+"-span"+std::to_string(j),portion.text,{x,y,slot,bodyRow},
                                     fg,255,false,bool(flags&Bold),true,bool(flags&Italic),bool(flags&Strike),true});
                    x+=portion.width;
                }
            }
            if(start<end){
                const int left=display.caretPosition(row,start);
                const int right=display.caretPosition(row,end);
                add("selection"+std::to_string(i),"",{firstBodyX+left,y+bodyRow-3,right-left,2},0,96);
            }
            if(i==current)caretY=y;
        }
        int cx=firstBodyX+display.caretPosition(layout.rows[current],doc.caret());if(caretY>=0)add("caret","",{cx,caretY,2,o.fontPx+3},0,0);
        if(screenMode()&&view==View::Editor&&!expanded()){
            button(frame,"expand",tr("键盘","Keys"),{w-5*rowh,h-rowh-14,5*rowh-12,rowh+10});
            button(frame,"footer-menu",tr("菜单","Menu"),{12,h-rowh-14,5*rowh-12,rowh+10});
            const auto summary=inputLabel()+(modified?tr(" · 待保存"," · Unsaved"):tr(" · 已保存"," · Saved"));
            add("footer",layoutText(!status.empty()?status:transientStatus.empty()?summary:transientStatus,w-10*rowh,measure()).rows.front().text,
                    {5*rowh,h-rowh-8,w-10*rowh,rowh});
        }else if(showFooter&&!expanded()&&(!screenMode()||view==View::Editor)){
            add("bottomRule","",{pad,footerTop+5,w-48,1},0,136);
            const int y=h-pad-rowh;
            const auto message=input.source==kw::InputSource::NoInput?tr("输入设备失联","Keyboard disconnected"):!status.empty()?status:transientStatus;
            if(!message.empty()){
                add("footer",layoutText(message,w-56,measure()).rows.front().text,{pad,y,w-48,rowh});
            }else if(!distractionFree){
                const std::string mode=english?tr("英文","English"):o.scheme==InputScheme::Sogou?tr("搜狗双拼","Sogou"):
                    o.scheme==InputScheme::Natural?tr("自然码双拼","Ziranma"):o.scheme==InputScheme::Flypy?tr("小鹤双拼","Flypy"):o.scheme==InputScheme::Wubi86?tr("五笔86","Wubi 86"):o.scheme==InputScheme::Wubi98?tr("五笔98","Wubi 98"):o.scheme==InputScheme::Japanese?tr("ローマ字","Romaji"):tr("全拼","Pinyin");
                const std::string state=mode+"  ·  "+(modified?tr("待保存","Unsaved"):tr("已保存","Saved"))+(lan.active()?(lan.inbox?tr("  ·  可收稿","  ·  Receiving"):tr("  ·  可取稿","  ·  Sharing")):"");
                const int footerWidth=w-2*pad;
                const int gap=std::max(8,o.interfacePx()/2);
                const int stateWidth=layoutText(state,footerWidth,measure()).rows.front().width+8;
                int right=w-pad;
                auto shortcut=[&](const char* id,const std::string& caption){
                    const auto rows=layoutText(caption,footerWidth,measure()).rows;
                    if(rows.size()!=1)return false;
                    const int span=rows.front().width+8;
                    if(right-span-gap-pad<std::min(stateWidth,footerWidth/2))return false;
                    right-=span;
                    add(id,caption,{right,y,span,rowh},68);
                    right-=gap;
                    return true;
                };
                if(o.compact()||!shortcut("footer-menu",tr("菜单 Ctrl+P","Menu Ctrl+P")))shortcut("footer-menu",tr("菜单","Menu"));
                shortcut("footer-input",o.compact()?tr("输入法","IME"):tr("输入法 Ctrl+空格","IME Ctrl+Space"));
                shortcut("footer-library",o.compact()?tr("文稿","Files"):tr("文稿 Ctrl+O","Files Ctrl+O"));
                add("footer",layoutText(state,right-pad-8,measure()).rows.front().text,{pad,y,right-pad,rowh},68);
            }
        }
        if(raw.empty())resetCandidates();
        if(expanded())paintBoard(frame);
        else if(view==View::Editor&&((!raw.empty()&&caretY>=0)||(raw.empty()&&docked&&o.refresh)))
            paintCandidates(frame,cx,caretY,top,footerTop,docked);
        if(view==View::Commands||view==View::Rotation)paintPanel(frame);
        const bool jumped=lastFocusOrigin&&*lastFocusOrigin!=origin;
        if(view==View::Editor&&o.focus&&typewriter)lastFocusOrigin=origin;
        const bool regionUpdate=jumped||zooming||(view==View::Editor&&viewportMoved);
        display.queue(std::move(frame),clean,regionUpdate?Rect{24,top,w-48,bottom-top}:Rect{},typing);
    }
};
kw::KeyEvent replayEvent(std::string line){
    kw::KeyEvent e;e.pressed=true;
    while(true){
        if(line.compare(0,5,"Ctrl+")==0){e.ctrl=true;line.erase(0,5);}
        else if(line.compare(0,6,"Shift+")==0){e.shift=true;line.erase(0,6);}
        else if(line.compare(0,4,"Alt+")==0){e.alt=true;line.erase(0,4);}
        else break;
    }
    e.key=line=="Space"?" ":line;
    if(line=="Space")e.text=" ";else if(line.size()==1){e.text=e.ctrl?"":line;if(e.shift&&line[0]>='a'&&line[0]<='z')e.text=std::string(1,char(line[0]-32));else if(e.shift&&line=="-"&&!e.ctrl&&!e.alt)e.text="_";}
    return e;
}
}
int main(int argc,char** argv){
    try{
        auto o=options(argc,argv);Display display(o);
        if(!o.replay.empty()){
            App app(o,display);display.flush();
            std::ifstream replayFile;
            if(o.replay!="-"){
                replayFile.open(o.replay);
                if(!replayFile)throw std::runtime_error("cannot read replay");
            }
            std::istream& input=o.replay=="-"?std::cin:replayFile;
#ifdef KWRITER_HEADLESS
            bool physical=true,touch=true;
#endif
            std::string line;
            while(std::getline(input,line)&&!app.quit){
                if(line.empty()||line[0]=='#')continue;
#ifdef KWRITER_HEADLESS
                if(line.rfind("TapTarget ",0)==0||line.rfind("StaleTap ",0)==0){
                    display.flush(true);
                    const bool stale=line[0]=='S';
                    const auto point=display.center(line.substr(stale?9:10));
                    kw::TouchGesture gesture{point,point,false};
                    if(stale)gesture.startUs=display.shownCandidates-1;
                    app.touch(gesture);display.flush();continue;
                }
                if(line=="ResetDamage"){display.flush(true);display.quality();display.keyboardPixels=0;continue;}
                if(line=="FailWrites"||line=="WritesOK"){app.simulateFailure(line=="FailWrites");continue;}
                if(line.rfind("Retry",0)==0){app.tick(Clock::now()+std::chrono::seconds(std::stoi(line.substr(5))));continue;}
                if(line=="AfterFiveMinutes"){app.tick(Clock::now()+std::chrono::minutes(5));continue;}
                if(line=="Disconnect"){app.devices(physical=false,touch);app.tick();continue;}
                if(line=="Reconnect"){app.devices(physical=true,touch);continue;}
                if(line=="TouchLost"){app.devices(physical,touch=false);app.tick();continue;}
                if(line=="TouchFound"){app.devices(physical,touch=true);continue;}
                if(line=="AfterGrace"){app.tick(Clock::now()+std::chrono::seconds(16));continue;}
                if(line.compare(0,8,"Battery ")==0){app.simulateBattery(std::stoi(line.substr(8)));continue;}
                if(line.compare(0,5,"Full ")==0){app.simulateFull(std::stoi(line.substr(5)));continue;}
                if(line.compare(0,7,"Charge ")==0){app.simulateCharge(std::stoi(line.substr(7)));continue;}
#endif
#if defined(KWRITER_HEADLESS) || defined(KWRITER_TEST_FBINK)
                if(line.compare(0,5,"Wait ")==0){
                    const auto end=Clock::now()+std::chrono::milliseconds(std::stoi(line.substr(5)));
                    while(Clock::now()<end){
                        std::vector<pollfd> fds;
                        app.appendNetwork(fds);
                        poll(fds.data(),fds.size(),20);
                        for(const auto& fd:fds)if(fd.revents)app.networkEvent(fd);
                        app.tick();display.flush();
                    }
                    continue;
                }
#endif
                if(line.compare(0,6,"Swipe ")==0){
                    std::istringstream coords(line.substr(6));
                    kw::TouchGesture gesture{{},{},true};
                    if(coords>>gesture.start.x>>gesture.start.y>>gesture.end.x>>gesture.end.y)app.touch(gesture);
                }else if(line.compare(0,4,"Tap ")==0){
                    std::istringstream coords(line.substr(4));
                    kw::TouchPoint point{};
                    if(coords>>point.x>>point.y)app.touch({point,point,false});
                }else app.event(replayEvent(line));
                display.flush();
            }
            return app.shutdown()?0:1;
        }
        if(o.headless)throw std::runtime_error("headless mode requires --replay");
        kw::Keyboard keyboard(o.keyboard);
        kw::Touchscreen touchscreen;
        touchscreen.attach();
        if(!keyboard.connected()&&touchscreen.descriptor()<0)
            throw std::runtime_error("No exclusive input: "+keyboard.status());
        int signals[2];if(pipe(signals))throw std::runtime_error("signal pipe failed");
        fcntl(signals[0],F_SETFL,O_NONBLOCK);fcntl(signals[1],F_SETFL,O_NONBLOCK);signalWrite=signals[1];
        std::signal(SIGTERM,stopped);std::signal(SIGINT,stopped);std::signal(SIGHUP,stopped);
        App app(o,display);
        app.devices(keyboard.connected(),touchscreen.descriptor()>=0);
        display.flush();app.firstFrameReady();display.flush();
        std::cerr<<(touchscreen.descriptor()>=0?"Touchscreen detected":"No direct touchscreen detected; keyboard is available")<<'\n';
        int retries=keyboard.connected()?0:3;
        auto retryAt=Clock::now()+std::chrono::milliseconds(250);
        while(!app.quit&&!signalled){
            std::vector<pollfd> fds;fds.push_back({signals[0],POLLIN,0});for(int fd:keyboard.descriptors())fds.push_back({fd,POLLIN,0});
            if(touchscreen.descriptor()>=0)fds.push_back({touchscreen.descriptor(),POLLIN,0});
            app.appendNetwork(fds);
            int wait=app.timeout();
            if(retries){
                int remaining=int(std::max<long long>(0,std::chrono::ceil<std::chrono::milliseconds>(retryAt-Clock::now()).count()));
                wait=wait<0?remaining:std::min(wait,remaining);
            }
            int n=poll(fds.data(),fds.size(),wait);
            if(n<0){if(errno==EINTR)continue;throw std::runtime_error("input poll failed");}
            if(signalled||fds.front().revents)break;
            if(display.power.active())++display.power.counters.wakes;
            std::vector<kw::KeyEvent> keys;
            kw::TouchBatch batch;
            bool rescan=false;
            // Drain this poll generation before opening any replacement descriptor.
            for(size_t i=1;i<fds.size()&&!signalled;++i){
                const auto fd=fds[i];
                if(!fd.revents||app.networkEvent(fd))continue;
                const bool lost=fd.revents&(POLLERR|POLLHUP|POLLNVAL);
                if(fd.fd==touchscreen.descriptor()){
                    if(fd.revents&POLLIN)batch=touchscreen.readGestures();
                    if(lost||batch.disconnected){touchscreen.closeDevice();rescan=true;}
                }else{
                    rescan|=keyboard.watch(fd.fd)||lost;
                    if(fd.revents&POLLIN){
                        const bool hadKeyboard=keyboard.connected();
                        auto events=keyboard.process(fd.fd,display.touchRotation());
                        rescan|=hadKeyboard&&!keyboard.connected();
                        keys.insert(keys.end(),events.begin(),events.end());
                    }
                    if(lost)keyboard.invalidate(fd.fd);
                }
            }
            if(signalled)break;
            for(const auto& key:keys){if(app.quit||signalled)break;app.event(key);}
            if(display.power.active())display.power.counters.cancelled+=batch.cancelled;
            for(const auto& gesture:batch.gestures){if(app.quit||signalled)break;app.touch(gesture);}
            if(app.quit||signalled)break;
            if(app.retryDevices())rescan=true;
            if(rescan){retries=4;retryAt=Clock::now();}
            if(retries&&Clock::now()>=retryAt){
                keyboard.attach();
                if(touchscreen.descriptor()<0)touchscreen.attach();
                --retries;
                if(keyboard.connected()&&touchscreen.descriptor()>=0)retries=0;
                retryAt=Clock::now()+std::chrono::milliseconds(250);
            }
            app.devices(keyboard.connected(),touchscreen.descriptor()>=0);
            display.flush();
            app.tick();
            display.flush();
        }
        if(signalled)std::cerr<<"Exit: signal "<<signalled<<"\n";
        touchscreen.closeDevice();
        bool saved=app.shutdown();signalWrite=-1;close(signals[0]);close(signals[1]);return saved?0:1;
    }catch(const std::exception& e){std::cerr<<"KWriter Native: "<<e.what()<<'\n';return 1;}
}
