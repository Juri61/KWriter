// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.hpp"
#include "scene.hpp"
#include "rime_client.hpp"
#include "document_store.hpp"
#include "input_evdev.hpp"
#include "touch_evdev.hpp"
#include "lan_export.hpp"
#include "writing_history.hpp"
#include "third_party/qrcodegen/qrcodegen.hpp"
#ifndef KWRITER_HEADLESS
#include "fbink_backend.h"
#endif
#include <algorithm>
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
            level_=batteryPercent(input);
        }
    }
    void sample(Clock::time_point now){
        if(!useSystem_||now<nextSample_)return;
        nextSample_=now+std::chrono::seconds(30);
        if(!capacity_.empty()&&read())return;
        for(const char* path:{"/sys/class/power_supply/bd71827_bat/capacity","/sys/class/power_supply/battery/capacity"}){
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
                if(auto percent=batteryPercent(input))level_=percent;
            }
        }
        query_=-1;
        closeStream();
        return level_!=previous;
    }
    std::optional<int> level()const{return level_;}
private:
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
        if(value)level_=value;
        return value.has_value();
    }
    bool useSystem_;
    Clock::time_point nextSample_=Clock::time_point::min();
    std::filesystem::path capacity_;
    std::optional<int> level_;
};

constexpr std::array<int,3> interfaceFontSizes{28,34,40};

struct Options {
    std::string root=".",file="/mnt/us/KWriterNative/documents/native-test.md",keyboard,font,shared,user,preview,replay,settings,library,preferences;
    int fontPx=42,width=1072,height=1448,percent=50,typography=0,interfaceSize=0;
    int interfacePx()const{return interfaceFontSizes[size_t(interfaceSize)];}
    InputScheme scheme=InputScheme::Full;
    bool english=false,headless=false,focus=false,recover=false,typewriter=false,distraction=false;
};
std::vector<std::string> kindleFonts(const Options& o,bool ui=false){
    std::vector<std::string> found;
    auto add=[&](const std::string& path){
        if(!access(path.c_str(),R_OK)&&std::find(found.begin(),found.end(),path)==found.end())found.push_back(path);
    };
    if(!ui)add(o.root+"/font.ttf");
    add("/usr/java/lib/fonts/STHeitiMedium.ttf");
    add("/usr/java/lib/fonts/STSongMedium.ttf");
    add("/usr/java/lib/fonts/CJK.ttf");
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
        else if(key=="--probe"){std::cout<<"KWriter Native 0.3.11 | independent evdev / FBInk / Rime | no device execution verified\n";std::exit(0);}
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
        else if(key=="--list-keyboards"){for(const auto& k:kw::Keyboard::enumerate())std::cout<<k.path<<"\t"<<k.name<<'\n';std::exit(0);}
        else {if(++i>=argc)throw std::runtime_error("missing option value");std::string v=argv[i];
            if(key=="--root")o.root=v;else if(key=="--file")o.file=v;else if(key=="--keyboard")o.keyboard=v;else if(key=="--font")o.font=v;
            else if(key=="--rime-shared")o.shared=v;else if(key=="--rime-user")o.user=v;else if(key=="--preview")o.preview=v;else if(key=="--replay")o.replay=v;
            else if(key=="--font-px")o.fontPx=std::stoi(v);else if(key=="--width")o.width=std::stoi(v);else if(key=="--height")o.height=std::stoi(v);
            else if(key=="--preferences")o.preferences=v;else if(key=="--count-setting")o.settings=v;else if(key=="--library")o.library=v;
            else if(key=="--position")o.percent=std::stoi(v);else throw std::runtime_error("unknown option: "+key);
        }
    }
    if(!o.preferences.empty()){
        std::ifstream preferences(o.preferences);
        int mergeFont,mergePosition,mergeTypewriter,mergeLineFocus,mergeDistraction,mergeScheme;
        if(preferences>>mergeFont>>mergePosition>>mergeTypewriter>>mergeLineFocus>>mergeDistraction>>mergeScheme){
            if(mergeFont>=20&&mergeFont<=64)o.fontPx=mergeFont;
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
               mergeScheme==int(InputScheme::Wubi86))
                o.scheme=static_cast<InputScheme>(mergeScheme);
        }
    }
    if(o.shared.empty())o.shared=o.root+"/rime/shared";
    if(o.user.empty())o.user="/mnt/us/KWriterNative/state/rime";
    if(!o.preferences.empty()){
        std::ifstream choice(o.preferences+".font");
        std::string path;
        if(std::getline(choice,path)&&!path.empty()&&!access(path.c_str(),R_OK))o.font=path;
    }
    if(o.fontPx<16||o.fontPx>64||o.percent<0||o.percent>100||o.width<320||o.height<std::max(320,64+4*((o.fontPx*14+9)/10)))throw std::runtime_error("font, position or screen range invalid");
    if(!o.headless&&o.keyboard.empty())throw std::runtime_error("exact --keyboard required; use --list-keyboards");
    return o;
}
class Display {
public:
    explicit Display(Options& o):o_(o){
#ifndef KWRITER_TEST_FBINK
        if(o.headless)return;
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
        kw_fbink_set_font_size(fb_,unsigned(o.fontPx));
        if(!chosen.empty()&&chosen!=o.font){
            if(!setFont(chosen))std::cerr<<"Body font rejected: "<<chosen<<'\n';
        }else if(chosen.empty()&&!access((o.root+"/font.ttf").c_str(),R_OK))setFont(o.root+"/font.ttf");
        o.width=int(kw_fbink_width(fb_));o.height=int(kw_fbink_height(fb_));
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
    bool setFont(const std::string& path){
#ifndef KWRITER_HEADLESS
        if(fb_&&kw_fbink_set_font(fb_,path.c_str())<0)return false;
#endif
        o_.font=path;bodyWidths_.clear();return true;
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
            const auto& box=it->box;
            if(x>=box.x&&y>=box.y&&x<box.x+box.width&&y<box.y+box.height)return it->id;
        }
        return std::nullopt;
    }
    void queue(Scene scene,bool clean=false,Rect scrollBand={}){
        for(auto& item:scene){
            size_t tab=item.text.find('\t');
            if(tab!=std::string::npos)item.exactAdvance=true;
            while(tab!=std::string::npos){
                item.text.replace(tab,1,4,' ');
                tab=item.text.find('\t',tab+4);
            }
        }
        queued_=std::move(scene);
        cleanQueued_=cleanQueued_||clean;
        if(!scrollBand.empty())scrollQueued_=unite(scrollQueued_,scrollBand);
    }
    void flush(){
        if(!queued_)return;
        present(*queued_,cleanQueued_,true,scrollQueued_);
        queued_.reset();
        cleanQueued_=false;
        scrollQueued_={};
    }
    bool qualityPending()const{return !pending_.empty();}
    void quality(){
        for(const auto& d:pending_){
#ifndef KWRITER_HEADLESS
            if(fb_){
                int rc=kw_fbink_refresh(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),KW_FBINK_QUALITY,0);
                if(rc<0)reportRefreshFailure(d,rc);
            }
#endif
            count(d);
            ++quality_;
        }
        pending_.clear();
    }
    void preview(){if(!o_.preview.empty()){std::string error;if(!atomicFile(o_.preview,svgPreview(last_,o_.width,o_.height,o_.interfacePx(),o_.fontPx),error))throw std::runtime_error(error);}}
    void metrics()const{std::cerr<<"render_updates="<<updates_<<" requested_pixels="<<pixels_<<" quality_passes="<<quality_<<" clean_passes="<<cleanPasses_<<" width_cache="<<widths_.size()<<"\n";}
private:
    void count(Rect d){++updates_;pixels_+=uint64_t(d.width)*uint64_t(d.height);}
    void deferQuality(Rect d){
        for(auto it=pending_.begin();it!=pending_.end();){
            if(joinableDamage(*it,d)){d=unite(*it,d);it=pending_.erase(it);it=pending_.begin();}
            else ++it;
        }
        pending_.push_back(d);
    }
    void present(const Scene& scene,bool clean,bool retry=true,Rect scrollBand={}){
#ifdef KWRITER_HEADLESS
        (void)retry;
#endif
        Rect screen{0,0,o_.width,o_.height};auto damage=clean?std::vector<Rect>{screen}:frameDamage(last_,scene,screen);
        if(clean){pending_.clear();++cleanPasses_;}
        if(!clean&&!scrollBand.empty()){
            Rect body;
            auto rest=std::remove_if(damage.begin(),damage.end(),[&](Rect area){
                if(!intersects(area,scrollBand))return false;
                body=unite(body,area);return true;
            });
            damage.erase(rest,damage.end());
            if(!body.empty())damage.push_back(body);
        }
        for(auto d:damage){if(d.empty())continue;
            const bool gray=std::any_of(scene.begin(),scene.end(),[&](const auto& item){return item.fg!=0&&item.fg!=255&&intersects(item.box,d);});
            auto overlapsPanel=[&](const Scene& frame){
                return std::any_of(frame.begin(),frame.end(),[&](const Element& item){return item.id=="panel"&&intersects(item.box,d);});
            };
            const bool candidateDamage=overlapsPanel(scene)||overlapsPanel(last_);
            auto focusDamage=[&](const Scene& frame){
                return std::any_of(frame.begin(),frame.end(),[&](const Element& item){
                    return item.id.rfind("row",0)==0&&item.fg==153&&intersects(item.box,d);
                });
            };
            const bool focusGray=focusDamage(scene)||focusDamage(last_);
            const bool movingBody=intersects(d,scrollBand);
            if(focusGray)pending_.erase(std::remove_if(pending_.begin(),pending_.end(),
                [&](Rect pending){return intersects(pending,d);}),pending_.end());
#ifndef KWRITER_HEADLESS
            if(fb_){check(kw_fbink_fill(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),255));
                for(const auto& e:scene)if(intersects(e.box,d)){
                    check(kw_fbink_fill(fb_,e.box.x,e.box.y,unsigned(e.box.width),unsigned(e.box.height),uint8_t(e.bg)));
                    if(e.border){for(Rect r:std::vector<Rect>{{e.box.x,e.box.y,e.box.width,1},{e.box.x,e.box.y+e.box.height-1,e.box.width,1},{e.box.x,e.box.y,1,e.box.height},{e.box.x+e.box.width-1,e.box.y,1,e.box.height}})check(kw_fbink_fill(fb_,r.x,r.y,unsigned(r.width),unsigned(r.height),0));}
                    if(!e.text.empty()){
                        kw_fbink_use_body_font(fb_,e.bodyFont);
                        auto draw=e.bold?kw_fbink_bold:kw_fbink_text;
                        const auto& box=e.box;
                        const int rc=e.exactAdvance
                            ?kw_fbink_text_run(fb_,box.x,box.y,unsigned(box.width),unsigned(box.height),e.text.c_str(),uint8_t(e.fg),uint8_t(e.bg),e.bold,e.italic)
                            :draw(fb_,box.x,box.y,unsigned(box.width),unsigned(box.height),e.text.c_str(),uint8_t(e.fg),uint8_t(e.bg));
                        if(e.strike&&rc>=0){
                            const int px=e.bodyFont?o_.fontPx:o_.interfacePx();
                            check(kw_fbink_fill(fb_,box.x,box.y+px/2,unsigned(box.width),unsigned(std::max(1,px/16)),uint8_t(e.fg)));
                        }
                        // A problem with one glyph or label must not exit the editor.
                        if(rc<0)reportTextFailure(e,rc);
                    }
                }
                int rc=kw_fbink_refresh(fb_,d.x,d.y,unsigned(d.width),unsigned(d.height),clean?KW_FBINK_CLEAN:focusGray||movingBody?KW_FBINK_SOFT_GRAY:gray||candidateDamage?KW_FBINK_QUALITY:KW_FBINK_FAST,0);
                if(rc<0){
                    reportRefreshFailure(d,rc);
                    if(!clean&&retry){present(scene,true,false);return;}
                    last_=scene;pending_.clear();
                    return;
                }
            }
#endif
            count(d);
            if(!clean&&(movingBody||(!gray&&!candidateDamage&&!focusGray)))deferQuality(d);
        }
        last_=scene;
    }
    Options& o_;
    Scene last_;
    std::optional<Scene> queued_;
    bool cleanQueued_=false;
    Rect scrollQueued_{};
    std::vector<Rect> pending_;
    std::unordered_map<std::string,int> widths_,bodyWidths_;
    uint64_t updates_=0,pixels_=0,quality_=0,cleanPasses_=0;
#ifndef KWRITER_HEADLESS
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
        if(!e.pressed)return;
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
        if(writing){
            if(lastActivity&&lastInput-*lastActivity<=std::chrono::seconds(8))focusedTime+=lastInput-*lastActivity;
            lastActivity=lastInput;
        }else lastActivity.reset();
        if(!distractionFree)battery.sample(lastInput);
        bool ui=false;const auto text=e.text,key=e.key;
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
        if(e.ctrl&&!e.repeat){
            if(view==View::Editor&&key=="/"){finishLiteral();showReading(false,true);paint();return;}
            if(view==View::Editor&&!documentTrashed&&key=="k"){bookmarks(!e.shift);paint();return;}
            if(view==View::Editor&&!documentTrashed&&key=="d"){revisions();paint();return;}
            if(view==View::Editor&&key=="PageUp"){adjacent(-1);paint();return;}
            if(view==View::Editor&&key=="PageDown"){adjacent(1);paint();return;}
            if(documentTrashed&&key!="j"&&key!="o"&&key!="n"&&key!="q")return;
            if(key=="j"){showStats();paint();return;}
            if(key=="e"&&e.shift){showExport();paint();return;}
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
            if(key=="q"){finishLiteral();if(save())quit=true;return;}
            if(key=="s"){save();paint();return;}
            if(key=="r"){paint(true);return;}
            if(key=="f"&&e.shift){distractionFree=!distractionFree;if(!distractionFree)battery.sample(lastInput);preferences();paint();return;}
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
                if(!o.settings.empty()){
                    std::string error;
                    if(!atomicFile(o.settings,std::string(countModes[next])+"\n",error))
                        status="统计设置无法保存";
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
                if(e.shift)selectInputScheme(nextInputScheme());else english=!english;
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
        if(key=="Power"){quit=true;return;}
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
            if(!directInput()&&e.shift&&text.size()==1&&text[0]>='A'&&text[0]<='Z'){
                finish();
                // In double pinyin Shift is a one-character override.
                latinWord=o.scheme!=InputScheme::Sogou&&o.scheme!=InputScheme::Flypy;
                insert(text);paint();return;
            }
            const bool separator=text=="'"&&o.scheme!=InputScheme::Wubi86&&!raw.empty();
            const bool sogouSemicolon=text==";"&&o.scheme==InputScheme::Sogou&&raw.size()%2==1;
            if(!directInput()&&text.size()==1&&((text[0]>='a'&&text[0]<='z')||sogouSemicolon||separator)){
                if(raw.empty()&&!available){
                    const auto start=Clock::now();
                    available=rime.scheme(o.scheme);
                    std::cerr<<"IME initialization ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count()<<'\n';
                    if(!available)status="输入引擎不可用，回车可保留拼写";
                }
                if(raw.size()>=256)finishLiteral();
                raw+=text;resetCandidates();
                if(available&&rime.process(int(text[0])))drain();else available=false;
                changed();paint();return;
            }
            if(!raw.empty()){
                if(key=="Backspace"){
                    if(available){rime.process(0xff08);drain();}else raw.pop_back();resetCandidates();changed();paint();return;
                }
                if(key=="Enter"){finishLiteral();paint();return;}
                if(text==" "){
                    if(e.shift){finishLiteral();insert(" ");}
                    else if(available&&!composition.candidates.empty())select(0);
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
    void touch(const kw::TouchGesture& gesture){
        if(!gesture.moved){tap(gesture.end);return;}
        if(view!=View::Editor||!raw.empty())return;
        const auto start=screenPoint(gesture.start),end=screenPoint(gesture.end);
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
        lastInput=Clock::now();lastActivity.reset();
        paint();
    }
    void tap(kw::TouchPoint point){
        lastInput=Clock::now();
        lastActivity.reset();
        if(!distractionFree)battery.sample(lastInput);
        const auto coords=screenPoint(point);
        const int sx=std::min(o.width-1,int(coords.x*o.width));
        const int sy=std::min(o.height-1,int(coords.y*o.height));
        const std::string id=display.hit(sx,sy).value_or("");
        if(id=="interface-size"&&(view==View::Editor||view==View::Library)){cycleInterfaceSize();return;}
        auto press=[&](const std::string& key){kw::KeyEvent e;e.key=key;e.pressed=true;event(e);};
        if(view==View::Position&&id=="window-row-1"){press(sx<o.width/2?"Down":"Up");return;}
        if(id=="choice-prev"||id=="choice-next"){turnCandidates(id=="choice-next");paint();return;}
        if(id.rfind("candidate",0)==0&&id.size()>9){
            const int slot=id[9]-'0';
            if(slot>=0&&slot<int(composition.candidates.size())){select(slot);paint();}
            return;
        }
        if(id.rfind("window-row-",0)==0&&!inputField()&&view!=View::Recover&&view!=View::TrashDocument){
            const auto suffix=id.substr(11);
            if(suffix.empty()||suffix.find_first_not_of("0123456789")!=suffix.npos)return;
            const int offset=std::stoi(suffix);
            const int capacity=view==View::Shelf?shelfCapacity():visiblePanelRows();
            selected=(selected/capacity)*capacity+offset;
            press("Enter");return;
        }
        if(view==View::Library&&id=="window-title"){press("Tab");return;}
        if(view==View::Shelf&&id=="window-footer"){press("Escape");return;}
        if(view==View::Library&&(id=="library-move"||id=="library-trash")){
            press(id=="library-move"?"m":"Delete");return;
        }
        if(view==View::Export&&id=="export-0"){press("u");return;}
        if(view==View::Export&&(id=="receive-toggle"||id=="inbox-open")){
            press(id=="receive-toggle"?"i":"o");return;
        }
        if(view==View::MoveDocument&&id=="window-footer"){press("Space");return;}
        if((view==View::Recover||view==View::Export||view==View::Position||view==View::Goal||view==View::TrashDocument)&&id=="window-footer"){press("Enter");return;}
        if(view==View::Library&&id=="library-stats"){showStats();paint();return;}
        if(view==View::Stats&&id=="stats-back"){press("Enter");return;}
        if(view==View::Stats){
            if(id=="stats-goal"){press("g");return;}
            if(id=="stats-week"||id=="stats-month"){
                chartMonthly=id=="stats-month";paint();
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
            if(id.empty())press("Escape");
            return;
        }
        if(id=="footer-input"){kw::KeyEvent toggle;toggle.key=" ";toggle.ctrl=toggle.pressed=true;event(toggle);return;}
        if(id=="footer-library"){showLibrary();paint();return;}
        if(id=="title"||id=="footer"||id=="footer-menu"||sy<24){view=View::Commands;selected=0;menuGroup=0;notice.clear();paint();return;}
        if(id.rfind("row",0)==0||id=="caret"){
            if(!raw.empty())finishLiteral();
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
    void firstFrameReady(){
        std::cerr<<"First frame displayed\n";
        if(!distractionFree){battery.sample(Clock::now());paint();}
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
    void keyboardChanged(bool connected){
        keyboardConnected=connected;
        std::cerr<<(connected?"Keyboard reconnected":"Keyboard disconnected; waiting for reconnect")<<'\n';
        paint();
    }
    void tick(){
        auto now=Clock::now();
        if(zoomAt&&now>=*zoomAt)applyZoom();
        if(battery.collect(now))paint();
        if(statusUntil&&now>=*statusUntil){statusUntil.reset();transientStatus.clear();paint();}
        if(lan.tick(now)){
            if(view==View::Export)view=View::Editor;
            flashStatus("局域网互传已到期");
            paint();
        }
        if(display.qualityPending()&&now>=lastInput+std::chrono::milliseconds(850))display.quality();
        if(now>=autosaveAt()){save();paint();}
    }
    int timeout()const{
        auto next=std::min(lan.next(),battery.deadline());
        if(zoomAt)next=std::min(next,*zoomAt);
        if(statusUntil)next=std::min(next,*statusUntil);
        if(display.qualityPending())next=std::min(next,lastInput+std::chrono::milliseconds(850));
        next=std::min(next,autosaveAt());
        if(next==Clock::time_point::max())return -1;
        auto ms=std::chrono::ceil<std::chrono::milliseconds>(next-Clock::now()).count();return int(std::clamp<long long>(ms,0,60000));
    }
    bool shutdown(){
        applyZoom();
        lan.stop();
        bool saved=save();if(saved)checkpoint();
        if(saved&&!raw.empty()&&!inputField())writeRecovery();
        if(o.headless){display.flush();display.quality();display.preview();}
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
    bool keyboardConnected=true;
    std::optional<std::string> recoveryBytes;std::vector<int> candidatePages{0};bool english=false,available=false,latinWord=false,typewriter=false,modified=false,recoveryDirty=false;
    bool saveBlocked=false,shutDown=false;
    bool distractionFree=false;
    enum class View { Editor, Commands, Position, Stats, NewFolder, Library, MoveDocument, TrashDocument, NewFile, CopyFile, Rotation, Recover, Find, ReplaceQuery, ReplaceWith, Outline, Cards, NewCard, Read, Typography, Fonts, Export, Shelf, Query, Rename, Split, Goal };
    View view=View::Editor,newFileBack=View::Editor;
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
    std::size_t savedWords=countWriting(store.original()).words;
    bool chartMonthly=false;
    int chartMonth=0,chartYear=0;
    View statsBack=View::Editor;
    void recordWriting(std::size_t words){
        const auto seconds=std::chrono::duration_cast<std::chrono::seconds>(focusedTime).count();
        const auto duration=std::uint64_t(seconds)-accountedSeconds;
        if(!duration&&!words)return;
        const auto date=writingDate(std::time(nullptr));
        if(date.empty())return;
        history.add(date,{duration,words});
        accountedSeconds=std::uint64_t(seconds);
    }
    unsigned dailyGoal=0;
    void showStats(){
        if(view==View::Editor&&modified&&raw.empty()&&!save()){view=View::Editor;return;}
        if(!o.preferences.empty()){
            std::ifstream goals(o.preferences+".goal");
            unsigned value=0;
            if(goals>>value&&value<=999999)dailyGoal=value;
        }
        if(view!=View::Stats)statsBack=view==View::Library?View::Library:View::Editor;
        recordWriting(0);
        view=View::Stats;notice.clear();
    }
    CountMode countMode;
    std::optional<WritingCounts> counts;
    const std::filesystem::path libraryRoot=initialDirectory(o);
    Battery battery;
    std::optional<Clock::time_point> lastActivity;
    Clock::duration focusedTime{};
    Clock::time_point lastInput=Clock::now(),lastSave=lastInput;
    Clock::time_point autosaveAt()const{
        if(!modified||saveBlocked)return Clock::time_point::max();
        return std::min(lastInput+std::chrono::seconds(3),lastSave+std::chrono::minutes(1));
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
        if(bytes>1024*1024){flashStatus("已达 1 MiB，未插入，请先分章");return false;}
        if(bytes>=960*1024&&doc.text().size()<960*1024)flashStatus("已接近 1 MiB，建议分章");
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
            if(field.text().size()+text.size()<=(naming()?120U:480U))field.insert(text);
        }else if(editorRange(text))edited();
    }
    InputScheme nextInputScheme()const{
        switch(o.scheme){
            case InputScheme::Full:return InputScheme::Sogou;
            case InputScheme::Sogou:return InputScheme::Flypy;
            case InputScheme::Flypy:return InputScheme::Wubi86;
            default:return InputScheme::Full;
        }
    }
    bool selectInputScheme(InputScheme scheme){
        if(rime.ready()&&!rime.scheme(scheme)){status="输入方案切换失败";return false;}
        o.scheme=scheme;
        return true;
    }
    Element interfaceSizeButton(int x,int y){
        static constexpr std::array<const char*,3> labels{"字号 小","字号 中","字号 大"};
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
        if(!atomicFile(o.preferences,values.str(),error))status="写作设置无法保存";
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
        if(offset==std::string::npos){status="没有找到匹配文字";return false;}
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
                notice="替换后的文稿超出大小限制";return;
            }
            revised.append(body,from,chunk);
            if(found==std::string::npos)break;
            revised+=replacement;
            from=found+search.size();
            ++count;
        }
        if(!count){notice="没有找到匹配文字";return;}
        if(revised!=body&&doc.replaceRange(0,body.size(),revised))edited();
        selection.reset();view=View::Editor;
        status="已替换 "+std::to_string(count)+" 处";
    }
    void submitField(){
        if(view==View::ReplaceWith){
            if(!selection||*selection==doc.caret()){notice="没有找到匹配文字";return;}
            if(editorRange(field.text()))edited();
            else {notice="替换后的文稿超出大小限制";return;}
            view=View::Editor;
            findNext(false);
            return;
        }
        if(field.text().empty()){notice="请输入要查找的文字";return;}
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
        const auto first=static_cast<unsigned char>(line[hashes]);
        const auto next=(first&0xf0)==0xe0&&line.size()-hashes>=3?scalarValue(line.substr(hashes,3)):first;
        // Also accept the compact Chinese heading convention used in drafts.
        if(next!=' '&&next!='\t'&&!(next>=0x3400&&next<=0x9fff))return {};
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
    void resetCandidates(){candidatePages.resize(1);}
    void turnCandidates(bool forward){
        if(forward){
            const auto next=candidatePages.back()+int(composition.candidates.size());
            if(composition.more&&next>candidatePages.back()&&next<=4096)candidatePages.push_back(next);
        }else if(candidatePages.size()>1)candidatePages.pop_back();
    }
    void clear(){rime.clear();raw.clear();resetCandidates();changed();}
    void drain(){auto s=rime.snapshot();auto text=rime.commit();raw=s.raw;insert(text);}
    void select(int slot){if(!available||slot>=int(composition.candidates.size()))return;if(rime.select(candidatePages.back()+slot)){drain();resetCandidates();changed();}}
    void finishLiteral(){if(raw.empty())return;auto text=raw;rime.clear();raw.clear();resetCandidates();insert(text);}
    void finish(){for(int i=0;i<64&&!raw.empty()&&available;i++){composition=rime.snapshot();if(composition.candidates.empty())break;if(!rime.select(0))break;drain();}if(!raw.empty())finishLiteral();}
    const std::vector<std::string>& commands()const{
        static const std::vector<std::string> values={
            "打开文稿    Ctrl+O","新建文稿    Ctrl+N","屏幕方向    Ctrl+G",
            "专注模式","打字机滚动","淡化非当前行","输入方案","保存文稿",
            "清屏刷新    Ctrl+R","保存并退出    Ctrl+Q",
            "查找文字    Ctrl+F","查找并替换    Ctrl+H","文稿大纲    Ctrl+Shift+O",
            "另存一份    Ctrl+Shift+S","放大字号    Ctrl+=","缩小字号    Ctrl+-","重新连接输入引擎",
            "素材卡片库    Ctrl+Shift+M","保存选区或当前段为素材","阅读预览    Ctrl+B","排版样式","字体 · Kindle 已安装字体","Obsidian 局域网互传",
            "打字机位置 (%)","写作统计","文稿工具  ›","显示与输入  ›","维护  ›","历史版本","保存重要版本","章节顺序与合稿","从光标处分章","对照回传稿    Ctrl+D","添加书签    Ctrl+K","文稿书签    Ctrl+Shift+K","使用帮助    Ctrl+/","删除当前文稿…"
        };
        return values;
    }
    const std::vector<int>& menuItems()const{
        static const std::vector<int> groups[]={
            {0,1,7,22,24,25,26,27,35,9},
            {10,11,12,13,17,18,19,28,29,30,31,32,33,34,36},
            {2,3,4,23,5,6,14,15,20,21},
            {8,16}
        };
        return groups[menuGroup];
    }
    int shelfCapacity()const{return std::max(1,visiblePanelRows()-2);}
    bool libraryWorkspace()const{return view==View::Library||view==View::MoveDocument;}
    int libraryRowStep()const{return lh()+24;}
    int visiblePanelRows()const{
        if(libraryWorkspace())return std::max(1,(o.height-80-3*lh())/libraryRowStep());
        return std::max(1,(o.height-2*24)/lh()-3);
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
    void completeFileAction(bool trash){
        if(!preserveCurrent())return;
        if(!safeFolder(managedFile.parent_path())||!safeFolder(libraryFolder)){
            notice="无法访问文稿目录";return;
        }
        const bool directory=folder(managedFile);
        if(directory&&!trash&&under(libraryFolder,managedFile)){notice="不能移入自身或子文件夹";return;}
        if(!documentTrashed&&under(currentFile(),managedFile))checkpoint();
        auto destination=trash?managedFile.parent_path():libraryFolder;
        if(trash){
            const auto trashRoot=libraryRoot/".trash";
            std::error_code error;
            std::filesystem::create_directory(trashRoot,error);
            if(!safeFolder(trashRoot)){notice="无法打开废纸篓";return;}
            std::string pattern=(trashRoot/"文稿-XXXXXX").string();
            if(!mkdtemp(pattern.data())){notice="无法创建废纸篓项目";return;}
            destination=pattern;
        }
        const auto target=destination/managedFile.filename();
        std::string error;
        if(!(directory?moveFolder:moveDocument)(managedFile.string(),target.string(),error)){
            if(trash){std::error_code ignored;std::filesystem::remove(destination,ignored);}
            notice=error;return;
        }
        if(trash)atomicFile((destination/".origin").string(),managedFile.parent_path().lexically_relative(libraryRoot).string(),error);
        relocateOpenFile(managedFile,target,trash);
        if(trash)libraryFolder=managedFile.parent_path();
        showLibrary();
        notice=trash?"已移入废纸篓":"文稿已移动";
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
    static void addDocumentWords(LibraryDetails& details,const Path& path){
        try{details.words+=countWriting(DocumentStore(path.string()).original()).words;}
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
        const int nameX=box.x+std::max(0,(nameWidth-name.width)/2);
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
            if(error){notice="无法访问素材卡片目录";return;}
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
        std::sort(files.begin(),files.end());
        std::sort(folders.begin(),folders.end());
        files.insert(files.begin(),folders.begin(),folders.end());
        if(!cards&&directory!=libraryRoot)files.insert(files.begin(),directory.parent_path());
        auto active=std::find(files.begin(),files.end(),current);
        if(active!=files.end())selected=static_cast<int>(active-files.begin());
        if(error)notice=cards?"无法读取素材卡片目录":"无法读取文稿目录";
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
        if(cardText.empty())notice="当前段为空";
    }
    void insertCard(const std::filesystem::path& path){
        try{
            DocumentStore card(path.string());
            if(card.original().empty()){notice="此素材为空";return;}
            if(!editorRange(card.original())){notice="无法插入素材，文稿可能已达大小限制";return;}
            view=View::Editor;
            edited();
        }catch(const std::exception& error){
            notice="无法读取此素材";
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
        notice="当前文稿保存失败";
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
            savedWords=countWriting(store.original()).words;
            o.file=path.string();
            documentTrashed=false;
            recoveryBytes=pending;
            modified=pending.has_value();
            recoveryDirty=false;
            status.clear();notice.clear();counts.reset();selection.reset();search.clear();lastActivity.reset();scrollOrigin=0;
            lastSave=Clock::now();
            resumePosition();view=View::Editor;updateLayout();
            std::cerr<<"Editor document loaded; bytes="<<doc.text().size()<<'\n';
        }catch(const std::exception& error){
            std::cerr<<"Open document: "<<error.what()<<'\n';
            notice="无法打开此文稿";
        }
    }
    void createDocument(){
        if(view==View::Query&&fileName.empty()){notice="请输入关键词";return;}
        if(view==View::Query){browse(Shelf::Results,fileName);return;}
        if(fileName.empty()){notice="请输入名称";return;}
        if(fileName.size()>156){notice="名称过长，请缩短后重试";return;}
        // Use the portable filename rules for Kindle's shared document storage.
        // Leave the field intact so the writer can choose the replacement.
        const auto unsupported=fileName.find_first_of("/\\:*?\"<>|");
        if(unsupported!=std::string::npos){
            notice="名称不支持「"+fileName.substr(unsupported,1)+"」，请修改";
            return;
        }
        if(std::any_of(fileName.begin(),fileName.end(),[](unsigned char c){return c<32||c==127;})){
            notice="名称含控制字符，请删除后重试";return;
        }
        if(fileName.front()=='.'||fileName.back()=='.'||fileName.back()==' '){
            notice="名称不能以句点开头，或以句点、空格结尾";return;
        }
        const bool card=view==View::NewCard;
        if(card&&cardText.empty()){notice="当前段为空";return;}
        const bool rescue=view==View::CopyFile&&modified&&!save();
        if(!card&&!rescue&&!preserveCurrent())return;
        const auto directory=card?cardDirectory():documentDirectory();
        if(card){
            std::error_code error;
            std::filesystem::create_directories(directory,error);
            if(error){notice="无法创建素材卡片目录";return;}
        }
        auto path=directory/fileName;
        if(view==View::NewFolder){
            std::error_code error;
            if(!std::filesystem::create_directory(path,error)){notice="无法创建文件夹，名称可能已存在";return;}
            libraryFolder=path;showLibrary();return;
        }
        if(!(view==View::Rename&&folder(managedFile))&&path.extension()!=".md"&&path.extension()!=".txt")path+=view==View::Rename?managedFile.extension().string():".md";
        if(view!=View::Rename&&reservedName(path)){notice=regular(path)?"文件名已存在":"有同名恢复资料，请换名";return;}
        if(view==View::Split){splitChapter(path);return;}
        if(view==View::Rename){
            std::string error;
            auto order=chapterFiles();
            if(!safeFolder(directory)||!(folder(managedFile)?moveFolder:moveDocument)(managedFile.string(),path.string(),error)){notice=error.empty()?"重命名失败":error;return;}
            relocateOpenFile(managedFile,path,false);
            std::replace(order.begin(),order.end(),managedFile,path);
            showLibrary();notice=saveOrder(order)?"已重命名":"已重命名，排序保存失败";return;
        }
        std::string error;
        if(!createFileExclusive(path.string(),card?cardText:view==View::CopyFile?doc.text():std::string{},error)){
            notice=errno==EEXIST?"文件名已存在":"无法保存文稿";
            std::cerr<<"Create document: "<<error<<'\n';
            return;
        }
        if(rescue){
            // Switch only after the independent copy has been written and read back.
            try{
                DocumentStore copy(path.string());
                if(copy.original()!=doc.text()||copy.pendingRecovery()){notice="副本校验失败，请换名";return;}
                if(recoveryBytes)store.clearRecoveryIfMatches(*recoveryBytes);
                store=std::move(copy);o.file=path.string();state={};state.opened=std::time(nullptr);
                recoveryBytes.reset();recoveryDirty=saveBlocked=modified=false;
                savedWords=countWriting(doc.text()).words;rememberedPage=0;snapshotDue=true;
                view=View::Editor;status.clear();updateLayout();flashStatus("已切换至副本，原文件未改动");
            }catch(const std::exception&){notice="无法校验副本，请换名";}
            return;
        }
        if(card){view=View::Editor;status="素材卡片已保存";cardText.clear();}
        else openDocument(path);
    }
    std::string snapshotName,lastReceipt;
    bool snapshotUpdated=false;
    bool receiptChanged=false;
    void acknowledge(const Path& file,bool duplicate){
        lastReceipt=(duplicate?"已有 ":"收到 ")+file.filename().string();
        flashStatus(lastReceipt);receiptChanged=true;
    }
    std::string receiveNote(const std::string& payload){
        auto cut=payload.find('\n');
        if(lan.received>=20||cut==0||cut>220||payload.size()-cut-1>1024*1024||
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
        if(name.empty()||name.size()>140)return {};
        if(name[0]=='.'||name.find_first_of("/\\:*?\"<>|")!=name.npos||Path(name).extension()!=".md")return {};
        for(unsigned char c:name)if(c<32)return {};
        auto content=payload.substr(cut+1);
        auto dest=libraryRoot/"收件箱";
        std::error_code ec;
        std::filesystem::create_directory(dest,ec);
        if(!safeFolder(dest))return {};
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
                lastReceipt="已另存，关联失败";receiptChanged=true;return {};
            }
            acknowledge(file,false);
            return file.filename().string();
        }
        return {};
    }
    void showExport(){
        if(view!=View::Editor&&view!=View::Commands&&view!=View::Export)return;
        if(!raw.empty()){view=View::Editor;status="请先完成或取消当前组词";return;}
        if(!lan.active()){
            if(!save()){view=View::Editor;return;}
#ifdef KWRITER_HEADLESS
            if(!lan.start(doc.text(),true)){view=View::Editor;status=lan.error();return;}
            std::cout<<lan.url()<<std::endl;
#else
            if(!lan.start(doc.text())){view=View::Editor;status=lan.error();return;}
#endif
            lastReceipt.clear();snapshotName=Path(o.file).filename().string();
            lan.setFilename(snapshotName);tagSnapshot();
        }
        snapshotUpdated=false;view=View::Export;
    }
    void paintExport(bool clean){
        const int width=std::min(o.width-48,std::max(880,20*o.interfacePx()));
        const int row=lh();
        const auto url=lan.url();
        const auto slash=url.find('/',7);
        const std::string base=url.substr(0,slash+1),secret=url.substr(slash+1);
        std::vector<std::string> lines={(snapshotUpdated?"已更新  ":"更新快照 U  ")+snapshotName,base};
        // Keep the 32-character token and its trailing slash intact. Narrow
        // screens wrap on scalar boundaries, with no inserted path characters.
        for(auto& part:layoutText(secret,width-48,measure()).rows)lines.push_back(std::move(part.text));
        if(lan.firewallUnavailable())lines.push_back("防火墙放行未确认，请检查连接");
        const auto toggle=lines.size();
        lines.push_back(lan.inbox?"已允许接收   I 关闭":"接收已关   I 允许接收");
        const auto inboxRow=lines.size();
        lines.push_back("收件箱 O   "+(lastReceipt.empty()?"本次新增 "+std::to_string(lan.received)+" 篇":lastReceipt));
        lines.push_back("对照 D   停止 Enter   返回 Esc");
        const auto qr=qrcodegen::QrCode::encodeText(url.c_str(),qrcodegen::QrCode::Ecc::MEDIUM);
        const int modules=qr.getSize()+8;
        const int textHeight=(int(lines.size())+1)*row+22;
        const int module=std::min({8,(width-32)/modules,(o.height-48-textHeight)/modules});
        const int qrHeight=module>=3?modules*module:0;
        const int height=textHeight+qrHeight;
        const int x=(o.width-width)/2,y=(o.height-height)/2;
        Scene frame{
            {"export-window","",{x,y,width,height},0,255,true},
            {"export-title","Obsidian 互传 · 5 分钟",{x+16,y+8,width-32,row},0,255,true}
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
            frame.push_back({i==toggle?"receive-toggle":i==inboxRow?"inbox-open":i+1==lines.size()?"window-footer":"export-"+std::to_string(i),
                             std::move(fitted),{x+16,y+qrHeight+10+int(i+1)*row,width-32,row},0,255,false});
        }
        display.queue(std::move(frame),clean);
    }
    void copyRecovery(){
        try{
            if(!safeFolder(std::filesystem::absolute(pendingPath).parent_path())){notice="无法访问原目录";return;}
            DocumentStore source(pendingPath.string());
            auto recovery=source.pendingRecovery();
            if(!recovery){notice="恢复资料已变化，请重新打开";return;}
            std::string error;
            for(int i=1;i<=999;++i){
                auto name="恢复稿-"+std::to_string(i)+(pendingPath.extension()==".txt"?".txt":".md");
                auto copy=pendingPath.parent_path()/name;
                if(reservedName(copy))continue;
                if(!createFileExclusive(copy.string(),*recovery,error)||
                   DocumentStore(copy.string()).original()!=*recovery){
                    notice="另存失败，恢复资料仍保留";return;
                }
                source.clearRecoveryIfMatches(*recovery);
                libraryFolder=copy.parent_path();
                openDocument(copy);
                if(view==View::Editor)flashStatus("已打开 "+name+"，原稿保留");
                return;
            }
            notice="恢复稿名称已用满";
        }catch(const std::exception&){notice="无法读取或校验恢复稿";}
    }
    void panelEvent(const kw::KeyEvent& key){
        if(view==View::Shelf){shelfKey(key);paint();return;}
        if(view==View::Library&&key.key=="Tab"){
            if(key.repeat)return;
            managedFile=manageable()?files[size_t(selected)]:Path{};
            labels={"章节顺序与合稿","最近打开","废纸篓","搜索文件名和正文"};
            if(!managedFile.empty()){
                labels.push_back(folder(managedFile)?"删除文件夹…":"删除文件…");
                labels.push_back("重命名  "+managedFile.filename().string());
            }
            shelf=Shelf::Tools;shelfTitle="文稿管理";selected=0;view=View::Shelf;notice.clear();paint();return;
        }
        if(view==View::Recover&&key.key=="Escape"){showLibrary();paint();return;}
        if(view==View::TrashDocument){
            if(key.key=="Escape"){if(trashBack==View::Library)showLibrary();else view=trashBack;}
            else if(key.key=="Enter"&&!key.repeat)completeFileAction(true);
            paint();return;
        }
        if(view==View::MoveDocument){
            if(key.key=="Escape"){libraryFolder=moveOrigin;showLibrary();paint();return;}
            if(key.key=="Space"||key.key==" "){completeFileAction(false);paint();return;}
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
                }else notice="无法保存目标";
            }else if(key.key=="Backspace"){
                if(!positionInput.empty())positionInput.pop_back();
            }else if(key.text.size()==1&&key.text[0]>='0'&&key.text[0]<='9'&&positionInput.size()<6){
                if(positionInput=="0")positionInput.clear();
                positionInput+=key.text;
            }
            paint();return;
        }
        if(view==View::Commands&&key.key=="Escape"&&menuGroup){menuGroup=0;selected=0;paint();return;}
        if(key.key=="Escape"){helpOpen=false;view=view==View::Stats?statsBack:view==View::Recover?View::Library:(view==View::NewFile||view==View::CopyFile||view==View::NewFolder)?newFileBack:View::Editor;notice.clear();paint();return;}
        if(view==View::Position){
            if(key.key=="Enter"){
                if(!positionInput.empty()&&std::stoi(positionInput)<=100){
                    o.percent=std::stoi(positionInput);view=View::Editor;preferences();paint();
                }else{notice="请输入 0 到 100";paint();}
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
                else lastReceipt="尚未收到文稿";
                paint();return;
            }
            if(key.key=="i"&&!key.repeat){
                if(lan.inbox)lan.inbox={};
                else lan.inbox=[this](const std::string& body){return receiveNote(body);};
                paint();
            }
            if(key.key=="Enter"){lan.stop();view=View::Editor;flashStatus("局域网互传已停止");paint();}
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
        const int length=view==View::Commands?int(menuItems().size()):(view==View::Rotation||view==View::Typography)?3:view==View::Outline?int(headings.size()):view==View::Fonts?int(fontChoices.size()):int(files.size());
        const int step=key.key=="Up"?-1:key.key=="Down"?1:
            key.key=="PageUp"?-visiblePanelRows():key.key=="PageDown"?visiblePanelRows():0;
        if(step){
            const bool menu=view==View::Commands||view==View::Rotation||view==View::Typography||view==View::Fonts;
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
        else if(view==View::Fonts){
            const auto& path=fontChoices[size_t(selected)];
            if(!display.setFont(path)){notice="字体打不开或缺少中文，请选择其他字体";paint();return;}
            if(!o.preferences.empty()){
                std::string error;
                if(!atomicFile(o.preferences+".font",path+"\n",error))status="字体选择无法保存";
            }
            view=View::Editor;updateLayout();paint(true);return;
        }
        else if(view==View::Typography){o.typography=selected;view=View::Editor;updateLayout();preferences();paint(true);return;}
        else if(view==View::Rotation){
            const unsigned directions[]={0,1,3};
            if(!display.rotate(directions[selected])){
                status="当前固件拒绝旋转";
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
                case 6:{
                    finishLiteral();
                    if(english){if(selectInputScheme(InputScheme::Full))english=false;}
                    else if(o.scheme==InputScheme::Wubi86)english=true;
                    else selectInputScheme(nextInputScheme());
                    preferences();
                    break;
                }
                case 7:save();break;
                case 8:paint(true);return;
                case 9:if(preserveCurrent())quit=true;break;
                case 10:showSearch(View::Find);break;
                case 11:showSearch(View::ReplaceQuery);break;
                case 12:finishLiteral();showOutline();break;
                case 13:beginNew(true);break;
                case 14:resize(2);return;
                case 15:resize(-2);return;
                case 16:
                    finishLiteral();
                    available=rime.restart(o.scheme);
                    status=available?"输入引擎已连接":"输入引擎连接失败";
                    break;
                case 17:showLibrary(true);break;
                case 18:beginCard();break;
                case 19:finishLiteral();showReading();break;
                case 20:view=View::Typography;selected=o.typography;break;
                case 21:
                    view=View::Fonts;fontChoices=kindleFonts(o);selected=0;
                    if(auto it=std::find(fontChoices.begin(),fontChoices.end(),o.font);it!=fontChoices.end())selected=int(it-fontChoices.begin());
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
                case 29:if(preserveCurrent())flashStatus(snapshot(true)?"已保存重要版本":"版本保存失败");break;
                case 30:if(preserveCurrent()){checkpoint();libraryFolder=currentFile().parent_path();chapters(currentFile());}break;
                case 31:if(preserveCurrent()){libraryFolder=currentFile().parent_path();beginNew();view=View::Split;}break;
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
        const bool list=library||view==View::Commands||view==View::Rotation||view==View::Outline||view==View::Typography||view==View::Fonts;
        std::string title=view==View::Goal?"每日写作目标":view==View::Query?"搜索文稿":view==View::Rename?"重命名":view==View::Split?"新章节名称":view==View::TrashDocument?"移入废纸篓":moving?"移动到 "+libraryFolder.filename().string():cards?"素材卡片库":library?"文稿":view==View::Commands?"KWriter 菜单":
                          view==View::Fonts?"字体":view==View::Typography?"排版样式":view==View::Rotation?"屏幕方向":view==View::NewFile?"新建文稿":view==View::CopyFile?"另存一份":
                          view==View::NewCard?"新建素材卡片":view==View::NewFolder?"新建文件夹":
                          view==View::Position?"打字机位置":view==View::Outline?"文稿大纲":view==View::Find?"查找文字":
                          view==View::ReplaceQuery?"查找要替换的文字":view==View::ReplaceWith?"输入替换文字":"恢复未保存的草稿";
        if(view==View::Commands&&menuGroup)title=commands()[size_t(menuGroup+24)];
        if(view==View::Library&&libraryFolder!=libraryRoot)title=libraryFolder.filename().string();
        std::vector<std::string> rows;
        int highlight=-1;
        if(view==View::Goal){
            rows={dailyGoal?"当前 "+std::to_string(dailyGoal)+" 字":"当前未设目标",
                  positionInput.empty()?"输入字数，0 关闭":positionInput+" 字"};
        }else if(view==View::Shelf){
            title=shelfTitle;
            const int cap=shelfCapacity(),first=selected/cap*cap;
            for(int i=first;i<std::min(first+cap,int(labels.size()));++i)rows.push_back(labels[size_t(i)]);
            if(rows.empty())rows.push_back("暂无记录");
            else highlight=selected-first;
        }else if(view==View::TrashDocument){
            rows={managedFile.filename().string(),folder(managedFile)?"整个文件夹将移入废纸篓":"可在文稿管理 → 废纸篓恢复"};
        }else if(view==View::Position){
            rows={"当前 "+std::to_string(o.percent)+"%","−     "+positionInput+"%     +"};
        }else if(list){
            const int count=library?int(files.size()):view==View::Commands?int(menuItems().size()):view==View::Outline?int(headings.size()):view==View::Fonts?int(fontChoices.size()):3;
            const int capacity=visiblePanelRows();
            const int first=(selected/capacity)*capacity;
            const std::string profiles[]={"舒展 · 两字缩进","紧凑 · 无首行缩进","宽松 · 两字缩进"};
            const std::string rotations[]={"竖屏","横屏向右","横屏向左"};
            for(int i=first;i<std::min(first+capacity,count);++i){
                if(library){
                    const auto& path=files[size_t(i)];
                    std::error_code error;
                    if(!cards&&path==libraryFolder.parent_path())rows.push_back("‹ 上一级");
                    else if(!cards&&std::filesystem::is_directory(std::filesystem::symlink_status(path,error)))
                        rows.push_back(path.filename().string()+"  /");
                    else rows.push_back(path.filename().string());
                }else if(view==View::Commands)rows.push_back(commands()[size_t(menuItems()[size_t(i)])]);
                else if(view==View::Outline)rows.push_back(headings[size_t(i)].title);
                else if(view==View::Typography)rows.push_back(profiles[i]);
                else if(view==View::Fonts)rows.push_back(std::filesystem::path(fontChoices[size_t(i)]).filename().string());
                else rows.push_back(rotations[i]);
            }
            if(count==0)rows.push_back(moving?"无子文件夹":cards?"还没有素材卡片":library?"还没有文稿，按 Ctrl+N 新建":view==View::Fonts?"未找到可用字体":"此文稿没有 Markdown 标题");
            else{
                highlight=selected-first;
                if(library)title+="   "+std::to_string(selected+1)+" / "+std::to_string(count);
            }
        }else if(inputField()){
            rows={field.text()};
        }else rows={pendingPath.filename().string()};
        const std::string help=view==View::Goal?"保存 Enter   取消 Esc":view==View::Query?"搜索 Enter   中英 Ctrl+空格":view==View::Shelf?(shelf==Shelf::Bookmarks?"跳转 Enter   删除 Delete   返回 Esc":shelf==Shelf::Revisions?"查看差异 Enter   返回 Esc":shelf==Shelf::Chapters?"排序 ← →   进度 P   并下章 M   合稿 E":shelf==Shelf::Trash?"恢复 Enter   返回 Esc":shelf==Shelf::Versions?"预览 Enter   返回 Esc":"选择 ↑↓   打开 Enter   返回 Esc"):view==View::TrashDocument?"Enter 移入废纸篓   Esc 取消":
                               moving?"空格 移动到这里   Esc 取消":view==View::Position?"数字或 ↑↓   Enter 保存":naming()?(fieldEnglish?"Enter 保存   Ctrl+空格 中文":"Enter 保存   Ctrl+空格 英文"):
                               inputField()?(view==View::ReplaceWith?"Enter 替换当前项   Ctrl+Enter 全部":"Enter 查找   Esc 返回"):view==View::Recover?"另存 C   恢复 Enter   返回 Esc":
                               cards?"Enter 插入素材   Esc 返回":library?"管理 Tab   新建 Ctrl+N   文件夹 Ctrl+Shift+N":"↑↓ 选择   Enter 确认   Esc 返回";
        const int maxWidth=o.width-48;
        const auto textWidth=[&](const std::string& text){
            const auto lines=layoutText(text,maxWidth-32,measure()).rows;
            return lines.size()==1?lines.front().width+40:maxWidth;
        };
        int preferred=library?850:std::max(620,textWidth(help));
        if(view==View::Commands||view==View::Rotation||view==View::Typography)
            for(const auto& row:rows)preferred=std::max(preferred,textWidth(row));
        const int w=(workspace||view==View::Shelf)?maxWidth:std::min(maxWidth,preferred);
        const int inner=w-24;
        const auto footer=layoutText(notice.empty()?help:notice,inner-8,measure()).rows;
        const int h=(int(rows.size()+footer.size())+1)*rowh+16;
        const int x=(o.width-w)/2,y=workspace?24:inputField()?std::max(24,(o.height-h)/4):(o.height-h)/2;
        auto line=[&](std::string id,const std::string& text,int top,int fg=0,int bg=255){
            auto fitted=layoutText(text,inner-8,measure()).rows.front().text;
            frame.push_back({std::move(id),std::move(fitted),{x+12,top,inner,rowh},fg,bg,false});
        };
        if(!workspace)frame.push_back({"window","",{x,y,w,h},0,255,true});
        if(workspace){
            const int navWidth=std::min(inner/3,4*o.interfacePx()+8);
            const bool actions=manageable();
            const int actionWidth=std::min(inner/6,3*o.interfacePx()+4);
            const int actionGap=14;
            int headerX=x+12;
            if(!moving){
                auto button=interfaceSizeButton(headerX,y+6);
                headerX+=button.box.width+12;
                frame.push_back(std::move(button));
            }
            const int contentWidth=inner-(headerX-x-12)-(moving?0:navWidth)-(actions?2*(actionWidth+actionGap):0);
            const auto header=layoutText(title,contentWidth-8,measure()).rows.front();
            frame.push_back({"window-title",header.text,{headerX,y+6,std::min(contentWidth,header.width+12),rowh},0,255,false,true});
            if(actions){
                const int actionsX=headerX+contentWidth+actionGap;
                frame.push_back({"library-move","移动",{actionsX,y+6,actionWidth,rowh},68});
                frame.push_back({"library-trash","删除",{actionsX+actionWidth+actionGap,y+6,actionWidth,rowh},68});
            }
            if(!moving)frame.push_back({"library-stats","写作总览",{x+12+inner-navWidth,y+6,navWidth,rowh}});
        }else line("window-title",title,y+6);
        frame.push_back({"window-rule","",{x+12,y+rowh+5,inner,2},0,0,false});
        if(workspace){
            const int footerY=o.height-24-rowh;
            const int stride=libraryRowStep();
            for(size_t i=0;i<rows.size();++i){
                const int top=y+rowh+20+int(i)*stride;
                const int capacity=visiblePanelRows();
                const size_t index=size_t(selected/capacity*capacity)+i;
                const LibraryDetails* details=nullptr;
                if(!moving&&index<files.size()&&files[index]!=libraryFolder.parent_path())
                    details=&detailsFor(files[index]);
                paintLibraryRow(frame,files.empty()?"library-empty":"window-row-"+std::to_string(i),
                                rows[i],{x+12,top,inner,stride-8},details,int(i)==highlight);
            }
            frame.push_back({"library-footer-rule","",{x+12,footerY-10,inner,1},128,128});
            if(!notice.empty())line("library-notice",notice,footerY-rowh-14,68);
            if(moving)line("window-footer",help,footerY,68);
            else{
                constexpr std::array<const char*,3> ids{"library-manage","library-new-file","library-new-folder"};
                constexpr std::array<const char*,3> captions{"管理 Tab","新建 Ctrl+N","文件夹 Ctrl+Shift+N"};
                constexpr std::array<const char*,3> compact{"管理","新建","文件夹"};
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
            for(size_t i=0;i<footer.size();++i)
                frame.push_back({"window-footer",footer[i].text,{x+12,y+8+(int(rows.size()+i)+1)*rowh,inner,rowh}});
        }
        if(inputField()){
            auto fieldLayout=layoutText(field.text(),inner-8,measure());
            int caretX=x+12+std::min(fieldLayout.caretX(field.caret()),inner-8);
            frame.push_back({"field-caret","",{caretX,y+8+rowh,2,rowh-6},0,0,false});
            if(!raw.empty())paintCandidates(frame,caretX,y+8+rowh,24,o.height-24);
        }
    }
    std::string punctuation(const std::string& s)const{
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
    bool save(){lastSave=Clock::now();
        if(modified&&!store.save(doc.text())){saveBlocked=true;status="保存失败，另存 Ctrl+Shift+S";writeRecovery();return false;}
        const auto words=modified?(counts?counts->words:countWriting(doc.text()).words):savedWords;
        recordWriting(words>savedWords?words-savedWords:0);
        savedWords=words;
        if(modified){
            snapshotDue=true;
            if(!state.opened)state.opened=std::time(nullptr);
            if(lastSave-lastSnapshot>=std::chrono::minutes(10)&&!snapshot(false)){
                flashStatus("正文已保存，历史版本写入失败");lastSnapshot=lastSave;
            }
        }
        modified=false;saveBlocked=false;status.clear();
        if(!history.save())flashStatus("写作统计保存失败");
        if(raw.empty()&&!documentTrashed){
            store.clearRecoveryIfMatches(recoveryBytes.value_or(doc.text()));
            recoveryBytes.reset();
            recoveryDirty=false;
        }
        return true;
    }
    void writeRecovery(){
        if(!recoveryDirty&&!modified&&(raw.empty()||inputField()))return;
        std::string bytes=doc.text();
        if(!inputField()&&bytes.size()+raw.size()<=1024*1024)bytes.insert(doc.caret(),raw);
        if(!store.recovery(bytes)){status="恢复稿写入失败，另存 Ctrl+Shift+S";}else{recoveryBytes=std::move(bytes);recoveryDirty=false;}
    }
    void paintCandidates(Scene& frame,int caretX,int caretY,int top,int bottom){
        const int w=o.width,rowh=bodyLh();
        const Rect screen{0,0,o.width,o.height};
        auto add=[&](std::string id,std::string text,Rect box,int fg=0,int bg=255,bool border=false){
            box=clamp(box,screen);
            if(!box.empty())frame.push_back({std::move(id),std::move(text),box,fg,bg,border,false,true});
        };
        const int paneW=std::min(w-48,900),inner=paneW-20;
        constexpr int maxChoices=5;
        composition=available?rime.snapshot(candidatePages.back(),maxChoices):Composition{raw,raw,{},false};
        const int paneH=2*rowh+16;
        const int x=std::clamp(caretX-10,24,w-paneW-24);
        const int y=std::clamp(caretY+rowh<=bottom-paneH?caretY+rowh:caretY-paneH-4,top,std::max(top,bottom-paneH));
        add("panel","",{x,y,paneW,paneH},0,255,true);
        const auto fit=[&](const std::string& text,int width){
            auto rows=layoutText(text,std::max(1,width),bodyMeasure()).rows;
            if(rows.size()==1)return rows.front().text;
            return layoutText(text,std::max(1,width-display.measure("…",true)),bodyMeasure()).rows.front().text+"…";
        };
        const int choiceY=y+rowh+9;
        int used=0,visible=0;
        for(const auto& candidate:composition.candidates){
            auto label=std::to_string(visible+1)+". "+candidate;
            const auto measured=layoutText(label,inner,bodyMeasure()).rows;
            const int width=measured.front().width;
            const int slot=std::max(width+16,inner/maxChoices);
            const int remaining=inner-used;
            if(visible&&(measured.size()>1||slot>remaining))break;
            if(visible==0&&measured.size()>1)label=fit(label,remaining-8);
            const int left=x+10+used;
            add("candidate"+std::to_string(visible),label,{left,choiceY,std::min(slot,remaining),rowh});
            if(!visible)add("first-choice","",{left,choiceY+rowh-3,std::min(width,remaining-4),2},0,96);
            used+=std::min(slot,remaining);
            ++visible;
        }
        composition.more=composition.more||visible<int(composition.candidates.size());
        composition.candidates.resize(size_t(visible));
        if(!visible)add("empty","回车输入原文",{x+10,choiceY,inner,rowh});
        const auto number=std::to_string(candidatePages.size());
        const int nav=std::min(inner/5,std::max(25,o.fontPx+8));
        const int pageWidth=std::max(32,display.measure("0",true)*4+12);
        const int controls=x+10+inner-2*nav-pageWidth;
        add("pre",fit(composition.preedit.empty()?raw:composition.preedit,controls-x-18),{x+10,y+4,controls-x-14,rowh},68);
        auto centerText=[&](const char* id,const std::string& label,int left,int width){
            const int aligned=left+std::max(0,(width-layoutText(label,width,bodyMeasure()).rows.front().width)/2);
            add(id,label,{aligned,y+4,left+width-aligned,rowh});
        };
        if(candidatePages.size()>1)centerText("choice-prev","‹",controls,nav);
        centerText("choice-page",number,controls+nav,pageWidth);
        if(composition.more)centerText("choice-next","›",controls+nav+pageWidth,nav);
        add("divider","",{x+10,y+rowh+5,inner,1},0,0);
    }
    bool helpOpen=false;
    int helpTopic=0;
    static constexpr std::string_view helpNames[]={"写作","文稿","互传"};
    static constexpr std::string_view helpTopics[]={
        "打开文稿　Ctrl+O\n新建文稿　Ctrl+N\n保存退出　Ctrl+Q\n"
        "\n中英切换　Ctrl+空格\n切换方案　Ctrl+Shift+空格\n人名间隔号 ·　Ctrl+.\n"
        "\n查找　Ctrl+F\n书签　Ctrl+K\n写作统计　Ctrl+J",
        "管理文件　文稿页按 Tab\n移动　M → 目标文件夹 → 空格\n"
        "删除　Delete → Enter\n恢复　管理 → 废纸篓\n"
        "\n保存失败　Ctrl+Shift+S 另存\n恢复草稿　提示页按 C 另存\n"
        "\n分章与历史　菜单 → 文稿工具",
        "打开互传　Ctrl+Shift+E\n两端连接同一 Wi-Fi\n"
        "\n允许接收　I\n更新快照　U\n打开收件箱　O\n"
        "\n回传稿对照　原稿按 Ctrl+D\n逐处合并　M → 空格选中 → V 预览\n保存合稿　R → Y"
    };
    void showReading(bool preview=false,bool help=false){
        if(help&&!helpOpen)helpTopic=0;
        helpOpen=help;
        if(!preview)previewPath.clear();
        readingRows.clear();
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
        std::string title=helpOpen?"使用帮助 · "+std::string(helpNames[helpTopic]):previewPath.empty()?"阅读预览":shelf==Shelf::Revisions?"M 逐处合并   R 整篇替换":"历史版本   R 恢复";
        if(merging)title=mergePreview?"合稿预览   R 保存":"修改 "+std::to_string(editIndex+1)+"/"+std::to_string(edits.size())+"   空格切换";
        if(confirmUpdate)title=merging?"合并 "+std::to_string(chosenCount())+" 处？Y 确认":"整篇替换？Y 确认";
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
        const auto help=helpOpen?"← → 换主题   ↑↓ 翻页   Esc 返回":std::to_string(readingPage+1)+" / "+std::to_string(pages)+(previewPath.empty()?"   ↑↓ 翻页   Esc 编辑":confirmUpdate?"   Esc 取消，保存前备份":merging?(mergePreview?"   Esc 继续选择":"  ← → 切换  V 预览  R 保存"):showingDiff?"   V 看全文   Esc 返回":"   V 看差异   Esc 返回");
        frame.push_back({"read-footer",layoutText(help,width-8,measure()).rows.front().text,{24,o.height-24-row,width,row},0,255,false});
        display.queue(std::move(frame),clean);
    }
    std::string writingTime()const{
        const auto minutes=std::chrono::duration_cast<std::chrono::minutes>(focusedTime).count();
        return std::to_string(minutes)+" 分钟";
    }
    void paintStats(bool clean){
        const int margin=32,row=lh(),width=o.width-2*margin;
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
        line("stats-title","写作总览",margin,margin,titleWidth);
        int streak=0;
        const int skip=today.words?0:1;
        while(streak<40000&&history.at(writingDate(now,-streak-skip)).words)++streak;
        const auto goal=dailyGoal?"目标 G  "+std::to_string(dailyGoal)+" 字":"设目标 G";
        const int availableWidth=width-back-titleWidth;
        const auto detail=streak?goal+"   连续 "+std::to_string(streak)+" 天":goal;
        line("stats-goal",layoutText(detail,availableWidth-6,measure()).rows.size()==1?detail:goal,
             margin+titleWidth,margin,availableWidth,68);
        line("stats-back","返回",o.width-margin-back,margin,back,68);
        fill("stats-rule",{margin,margin+row+5,width,1},136);
        const int summary=margin+row+16;
        const auto hours=std::to_string(total.seconds/3600);
        const auto minutes=std::to_string(total.seconds/60%60);
        auto summaryText="今日  "+std::to_string(today.words)+" 字  ·  "+std::to_string(today.seconds/60)+" 分钟";
        if(dailyGoal){
            summaryText+=today.words>=dailyGoal?"   已达标":"   还差 "+std::to_string(dailyGoal-today.words)+" 字";
            if(today.words)fill("stats-progress",{margin,summary+row+3,std::max(1,int(width*std::min<uint64_t>(today.words,dailyGoal)/dailyGoal)),3},68);
        }
        line("stats-today",summaryText,margin,summary,width,68);

        const int chartY=summary+row+14;
        const int control=std::min(width/4,3*o.interfacePx()+10);
        const int monthX=margin+std::min(width/3,5*o.interfacePx()+14);
        line("stats-week","近 7 天",margin,chartY,monthX-margin,chartMonthly?102:0);
        line("stats-month","按月",monthX,chartY,control,chartMonthly?0:76);
        fill("stats-period-tab",{chartMonthly?monthX:margin,chartY+row-2,2*o.interfacePx(),2},34);
        const auto month=WritingMonth::local(now);
        const auto displayedMonth=month.offset(chartMonth);
        const auto todayDate=writingDate(now);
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
            dates[size_t(i)]=chartMonthly?displayedMonth.date(i+1):writingDate(now,i-6);
            amounts[size_t(i)]=history.at(dates[size_t(i)]).words;
            peak=std::max(peak,amounts[size_t(i)]);
        }

        const auto period=chartMonthly?std::to_string(displayedMonth.year)+" 年 "+std::to_string(displayedMonth.month)+" 月":"每日写作";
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
        const auto wordCount=std::to_string(total.words)+" 字";
        const auto timeCount=hours+" 小时 "+minutes+" 分钟";
        const auto totalWordLabel="累计 "+wordCount;
        std::string totalTimeLabel=timeCount;
        if(layoutText(timeCount,side-6,measure()).rows.size()>1)
            totalTimeLabel=hours+"小时"+minutes+"分钟";
        if(layoutText(totalTimeLabel,side-6,measure()).rows.size()>1){
            line("stats-total-time",timeCount,center,start+row,width/2,68);
        }else aligned("stats-total-time",totalTimeLabel,o.width-margin-side,side,true);
        line("stats-total-words",layoutText(totalWordLabel,side-6,measure()).rows.size()==1?totalWordLabel:wordCount,
             margin,start,side,68);
        const int controlsX=o.width-margin-2*nav;
        if(!peak)line("stats-empty","暂无记录",margin,start+row,width/2,68);
        else line("stats-peak",std::to_string(peak)+" 字",margin,start+row,width/2,68);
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
            line("stats-heat-title",std::to_string(year)+" 年热力图",margin,heatY,headingWidth);
            if(chartYear>-100)line("stats-year-prev","上年",controlsX,heatY,nav,68);
            if(chartYear<0)line("stats-year-next","下年",controlsX+nav,heatY,nav,68);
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
                    line(id.c_str(),std::to_string(m)+" 月",columnX(week),heatY+row,
                        std::min(8*width/weeks,o.width-margin-columnX(week)),68);
                }
                for(int day=1;day<=cellMonth.days();++day){
                    const auto date=cellMonth.date(day);
                    if(date>todayDate)break;
                    const auto value=history.at(date).words;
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
            line("stats-heat-low","少",margin,legendY,label,68);
            for(int i=0;i<5;++i)
                fill("stats-legend-"+std::to_string(i),
                    {margin+label+i*(chip+4),legendY+(row-chip)/2,chip,chip},grayscale[i]);
            line("stats-heat-high","多",margin+label+5*(chip+4),legendY,label,68);
        }
        display.queue(std::move(frame),clean);
    }
    void paint(bool clean=false,bool zooming=false){
        if(documentTrashed&&(view==View::Editor||view==View::Commands||view==View::Rotation))showLibrary();
        if(view!=View::Editor)browseOrigin.reset();
        if(view!=View::Editor||!o.focus||!typewriter)lastFocusOrigin.reset();
        if(view==View::Export){paintExport(clean);return;}
        if(view==View::Stats){paintStats(clean);return;}
        if(view==View::Read){paintReading(clean);return;}
        const int w=o.width,h=o.height,rowh=lh(),bodyRow=bodyLh(),pad=24;const Rect screen{0,0,w,h};
        if(view!=View::Editor&&view!=View::Commands&&view!=View::Rotation){
            Scene libraryScene;
            paintPanel(libraryScene);
            display.queue(std::move(libraryScene),clean);
            return;
        }
        const bool showFooter=!distractionFree||!status.empty()||!transientStatus.empty()||!keyboardConnected;
        const int top=distractionFree?pad:pad+rowh+14;
        const int bottom=h-pad-rowh-8;
        const size_t current=layout.caretRow(doc.caret());
        const int target=typewriter?std::clamp(h*o.percent/100-bodyRow/2,top,bottom-bodyRow):bottom-bodyRow;
        if(!typewriter)scrollOrigin=std::clamp(scrollOrigin,
            std::max(0,bodyOffsets[current]-(target-top)),bodyOffsets[current]);
        const int origin=browseOrigin.value_or(typewriter?bodyOffsets[current]-(target-top):scrollOrigin);
        const bool viewportMoved=visibleOrigin!=origin;
        editorTop=top;editorBottom=bottom;visibleOrigin=origin;
        auto initial=std::lower_bound(bodyOffsets.begin(),bodyOffsets.end(),origin);
        const size_t first=size_t(initial-bodyOffsets.begin());
        Scene frame;auto add=[&](std::string id,std::string text,Rect box,int fg=0,int bg=255,bool border=false,bool bold=false,bool body=false){box=clamp(box,screen);if(!box.empty())frame.push_back({std::move(id),std::move(text),box,fg,bg,border,bold,body});};
        if(!distractionFree){
            if(!counts)counts=countWriting(doc.text());
            const auto total=countMode==CountMode::Words?counts->words:
                countMode==CountMode::Characters?counts->characters:counts->withPunctuation;
            const char* label=countMode==CountMode::Words?"字":countMode==CountMode::Characters?"字符":"含标点";
            const auto level=battery.level();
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
            if(level)metric("battery",std::to_string(*level)+"%",std::min(availableWidth/4,titleBudget()));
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
        for(size_t i=first;i<layout.rows.size();++i){
            const int y=top+bodyOffsets[i]-origin;
            if(y+bodyRow>bottom)break;
            const int bodyX=firstBodyX+layout.rows[i].indent;
            const std::string rowId="row"+std::to_string(i-size_t(first));
            const int fg=o.focus&&i!=current?153:0;
            const bool styled=i!=current&&!selection&&i<markdownRows.size()&&
                (markdownRows[i].quote||markdownRows[i].task||!markdownRows[i].spans.empty());
            add(rowId,styled?std::string{}:layout.rows[i].text,{bodyX,y,w-32-bodyX,bodyRow},fg,255,false,false,true);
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
            if(selection&&*selection!=doc.caret()){
                const auto bounds=std::minmax({*selection,doc.caret()});
                const auto& row=layout.rows[i];
                const size_t start=std::max(bounds.first,row.start),end=std::min(bounds.second,row.end);
                if(start<end){
                    auto position=[&](size_t offset){
                        auto it=std::lower_bound(row.stops.begin(),row.stops.end(),offset,
                            [](const Stop& stop,size_t byte){return stop.byte<byte;});
                        return it!=row.stops.end()?it->x:row.width;
                    };
                    add("selection"+std::to_string(i),"",{firstBodyX+position(start),y+bodyRow-3,position(end)-position(start),2},0,96);
                }
            }
            if(i==current)caretY=y;
        }
        int cx=firstBodyX+layout.caretX(doc.caret());if(caretY>=0)add("caret","",{cx,caretY,2,o.fontPx+3},0,0);
        if(showFooter){
            add("bottomRule","",{pad,bottom+5,w-48,1},0,136);
            const int y=h-pad-rowh;
            const auto message=!keyboardConnected?"键盘已断开，等待自动重连":!status.empty()?status:transientStatus;
            if(!message.empty()){
                add("footer",layoutText(message,w-56,measure()).rows.front().text,{pad,y,w-48,rowh});
            }else if(!distractionFree){
                const std::string mode=english?"英文":o.scheme==InputScheme::Sogou?"搜狗双拼":
                    o.scheme==InputScheme::Flypy?"小鹤双拼":o.scheme==InputScheme::Wubi86?"五笔86":"全拼";
                const std::string state=mode+"  ·  "+(modified?"待保存":"已保存")+(lan.active()?(lan.inbox?"  ·  可收稿":"  ·  可取稿"):"");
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
                if(!shortcut("footer-menu","菜单 Ctrl+P"))shortcut("footer-menu","菜单");
                shortcut("footer-input","输入法 Ctrl+空格");
                shortcut("footer-library","文稿 Ctrl+O");
                add("footer",layoutText(state,right-pad-8,measure()).rows.front().text,{pad,y,right-pad,rowh},68);
            }
        }
        if(!raw.empty()&&view==View::Editor&&caretY>=0)paintCandidates(frame,cx,caretY,top,bottom);
        else if(raw.empty())resetCandidates();
        if(view==View::Commands||view==View::Rotation)paintPanel(frame);
        const bool jumped=lastFocusOrigin&&*lastFocusOrigin!=origin;
        if(view==View::Editor&&o.focus&&typewriter)lastFocusOrigin=origin;
        const bool regionUpdate=jumped||zooming||(view==View::Editor&&viewportMoved);
        display.queue(std::move(frame),clean,regionUpdate?Rect{24,top,w-48,bottom-top}:Rect{});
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
            std::string line;
            while(std::getline(input,line)&&!app.quit){
                if(line.empty()||line[0]=='#')continue;
#ifdef KWRITER_HEADLESS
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
                    if(coords>>point.x>>point.y)app.tap(point);
                }else app.event(replayEvent(line));
                display.flush();
            }
            return app.shutdown()?0:1;
        }
        if(o.headless)throw std::runtime_error("headless mode requires --replay");
        kw::Keyboard keyboard(o.keyboard);if(!keyboard.connected())throw std::runtime_error(keyboard.status());
        int signals[2];if(pipe(signals))throw std::runtime_error("signal pipe failed");
        fcntl(signals[0],F_SETFL,O_NONBLOCK);fcntl(signals[1],F_SETFL,O_NONBLOCK);signalWrite=signals[1];
        std::signal(SIGTERM,stopped);std::signal(SIGINT,stopped);std::signal(SIGHUP,stopped);
        App app(o,display);display.flush();app.firstFrameReady();display.flush();
        kw::Touchscreen touchscreen;
        std::cerr<<(touchscreen.descriptor()>=0?"Touchscreen detected":"No direct touchscreen detected; keyboard is available")<<'\n';
        bool wasConnected=keyboard.connected();
        while(!app.quit&&!signalled){
            std::vector<pollfd> fds;fds.push_back({signals[0],POLLIN,0});for(int fd:keyboard.descriptors())fds.push_back({fd,POLLIN,0});
            if(touchscreen.descriptor()>=0)fds.push_back({touchscreen.descriptor(),POLLIN,0});
            app.appendNetwork(fds);
            int n=poll(fds.data(),fds.size(),app.timeout());if(n<0){if(errno==EINTR)continue;throw std::runtime_error("input poll failed");}
            for(size_t i=1;i<fds.size()&&!app.quit&&!signalled;++i){
                if(!fds[i].revents||app.networkEvent(fds[i]))continue;
                if(fds[i].fd==touchscreen.descriptor()){
                    if(fds[i].revents&POLLIN){if(auto gesture=touchscreen.readGesture())app.touch(*gesture);}
                    if(fds[i].revents&(POLLERR|POLLHUP|POLLNVAL))touchscreen.closeDevice();
                    continue;
                }
                for(const auto& e:keyboard.process(fds[i].fd)){
                    if(app.quit||signalled)break;
                    app.event(e);
                }
            }
            if(app.quit||signalled)break;
            if(wasConnected!=keyboard.connected()){
                wasConnected=keyboard.connected();app.keyboardChanged(wasConnected);
            }
            display.flush();
            app.tick();
            display.flush();
        }
        bool saved=app.shutdown();signalWrite=-1;close(signals[0]);close(signals[1]);return saved?0:1;
    }catch(const std::exception& e){std::cerr<<"KWriter Native: "<<e.what()<<'\n';return 1;}
}
