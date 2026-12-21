#include "input_source.hpp"
#include <ctime>
#include "input_evdev.hpp"
#include <utility>
#include <cstdlib>
#ifdef __linux__
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/inotify.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <cerrno>
#include <cstring>
#include <algorithm>
#endif

namespace kw {
void KeyDecoder::reset() {
    left_shift_=right_shift_=left_ctrl_=right_ctrl_=left_alt_=right_alt_=caps_=fn_=num_lock_=false;
    report_.clear();
    dropped_=false;
}
std::vector<KeyEvent> KeyDecoder::feed(unsigned type, unsigned code, int value) {
    if (type==0 && code==3) { reset(); dropped_=true; return {}; } // SYN_DROPPED
    if (dropped_) { if (type==0 && code==0) dropped_=false; return {}; }
    if (type!=1 || value<0 || value>2) return {};
    bool down=value!=0;
    switch(code) {
    case 42: left_shift_=down; break; case 54: right_shift_=down; break;
    case 29: left_ctrl_=down; break; case 97: right_ctrl_=down; break;
    case 56: left_alt_=down; break; case 100: right_alt_=down; break;
    case 69: if(value==1)num_lock_=!num_lock_;break;
    case 58: if(value==1) caps_=!caps_; break;
    case 464: fn_=down; return {}; // KEY_FN
    }
    KeyEvent e;
    e.code=code; e.shift=left_shift_||right_shift_; e.ctrl=left_ctrl_||right_ctrl_;
    e.alt=left_alt_||right_alt_; e.pressed=down; e.repeat=value==2;
    const char* name=nullptr;
    switch(code) {
    case 1:name="Escape";break;case 14:name=fn_?"Delete":"Backspace";break;case 15:name="Tab";break;
    case 28:name="Enter";break;case 102:name="Home";break;case 107:name="End";break;case 61:name="F3";break;case 104:name="PageUp";break;case 109:name="PageDown";break;
    case 103:name="Up";break;case 108:name="Down";break;case 105:name="Left";break;
    case 106:name="Right";break;case 111:name="Delete";break;case 116:name="Power";break;
    case 42:case 54:name="Shift";break;case 29:case 97:name="Control";break;
    case 56:case 100:name="Alt";break;case 58:name="CapsLock";break;
    }
    if(name) e.key=name;
    const char* letters="qwertyuiopasdfghjklzxcvbnm";
    const unsigned codes[]={16,17,18,19,20,21,22,23,24,25,30,31,32,33,34,35,36,37,38,44,45,46,47,48,49,50};
    char c=0;
    for(unsigned i=0;i<26;++i) if(code==codes[i]) {
        c=letters[i]; e.key=std::string(1,c);
        if(e.shift!=caps_) c=char(c-'a'+'A');
    }
    const unsigned symbols[]={2,3,4,5,6,7,8,9,10,11,12,13,26,27,39,40,41,43,51,52,53,57};
    const char* normal="1234567890-=[];'`\\,./ ";
    const char* shifted="!@#$%^&*()_+{}:\"~|<>? ";
    for(unsigned i=0;i<22;++i) if(code==symbols[i]) {c=e.shift?shifted[i]:normal[i]; e.key=std::string(1,normal[i]);}
    if(code==214){c='?';e.key="?";} // KEY_QUESTION
    if(code==98){c=e.shift?'?':'/';e.key="/";} // KEY_KPSLASH
    if(code==83&&!num_lock_)e.key="Delete"; // keypad decimal in navigation mode
    if(down && c && !e.ctrl && !e.alt) e.text=std::string(1,c);
    return {e};
}
void KeyDecoder::report(unsigned type,unsigned code,int value,uint64_t stamp,std::vector<KeyEvent>& out){
    auto decoded=feed(type,code,value);
    // Some compact layouts emit slash/backspace before the modifier in
    // the same HID report. Never infer a modifier across separate reports.
    if(type==1&&value==1&&(code==42||code==54||code==464)){
        for(auto& e:report_){
            if(!e.pressed||e.repeat||e.ctrl||e.alt)continue;
            if(code!=464&&(e.code==53||e.code==98)&&e.text=="/"){
                e.text="?";e.shift=true;e.reordered=true;
            }
            if(e.code==14&&e.key=="Backspace"){
                if(code==464)e.key="Delete";
                else e.shift=true;
                e.reordered=true;
            }
        }
    }
    for(auto& e:decoded){e.timeUs=stamp;report_.push_back(std::move(e));}
    if((type==0&&code==0)||report_.size()>=128){
        for(auto& e:report_)out.push_back(std::move(e));
        report_.clear();
    }
}
#ifdef __linux__
namespace {
bool bit(const unsigned long* bits,unsigned n) { return (bits[n/(8*sizeof(unsigned long))]>>(n%(8*sizeof(unsigned long))))&1UL; }
void syncKeyboardState(int fd,KeyDecoder& decoder){
    unsigned long keys[(KEY_MAX+8*sizeof(unsigned long))/(8*sizeof(unsigned long))]={};
    if(ioctl(fd,EVIOCGKEY(sizeof(keys)),keys)>=0){
        for(unsigned code:{42U,54U,29U,97U,56U,100U,464U})
            decoder.feed(EV_KEY,code,bit(keys,code)?1:0);
    }
    unsigned long leds=0;
    if(ioctl(fd,EVIOCGLED(sizeof(leds)),&leds)>=0)decoder.numLock(bit(&leds,LED_NUML));
}
int openPageButtons(){
    DIR* dir=opendir("/dev/input");
    if(!dir)return -1;
    int buttons=-1;
    while(auto* item=readdir(dir)){
        if(std::strncmp(item->d_name,"event",5))continue;
        int fd=open((std::string("/dev/input/")+item->d_name).c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if(fd<0)continue;
        unsigned long keys[(KEY_MAX+8*sizeof(unsigned long))/(8*sizeof(unsigned long))]={};
        input_id id{};
        if(ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(keys)),keys)>=0&&bit(keys,KEY_PAGEUP)&&bit(keys,KEY_PAGEDOWN)
           &&!bit(keys,KEY_A)&&!bit(keys,KEY_SPACE)&&ioctl(fd,EVIOCGID,&id)>=0
           &&id.bustype!=BUS_BLUETOOTH&&id.bustype!=BUS_USB){
            buttons=fd;
            break;
        }
        close(fd);
    }
    closedir(dir);
    return buttons;
}
bool keyboard(int fd,std::string& name) {
    unsigned long keys[(KEY_MAX+8*sizeof(unsigned long))/(8*sizeof(unsigned long))]={};
    unsigned long events[(EV_MAX+8*sizeof(unsigned long))/(8*sizeof(unsigned long))]={};
    char buffer[256]={};
    if(ioctl(fd,EVIOCGNAME(sizeof(buffer)),buffer)<0 || ioctl(fd,EVIOCGBIT(0,sizeof(events)),events)<0 || !bit(events,EV_KEY)) return false;
    if(ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(keys)),keys)<0) return false;
    // A power button, touch panel or five-way control must never be grabbed.
    if(!bit(keys,KEY_A)||!bit(keys,KEY_Z)||!bit(keys,KEY_SPACE)||!bit(keys,KEY_ENTER)) return false;
    name=buffer; return !name.empty();
}
}
std::vector<KeyboardInfo> Keyboard::enumerate() {
    std::vector<KeyboardInfo> out;
    DIR* dir=opendir("/dev/input"); if(!dir) return out;
    while(auto* item=readdir(dir)) {
        std::string entry=item->d_name;
        if(entry.compare(0,5,"event")!=0 || entry.size()==5 || entry.find_first_not_of("0123456789",5)!=std::string::npos) continue;
        std::string path="/dev/input/"+entry, name;
        int fd=open(path.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if(fd<0) continue;
        if(keyboard(fd,name)) out.push_back({name,path});
        close(fd);
    }
    closedir(dir);
    std::sort(out.begin(),out.end(),[](const KeyboardInfo& a,const KeyboardInfo& b){return a.path<b.path;});
    return out;
}
Keyboard::Keyboard(std::string selector,bool exclusive):selector_(std::move(selector)),exclusive_(exclusive) {
    attach();
}
void Keyboard::attach() {
    if(notify_fd_<0){
        notify_fd_=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
        if(notify_fd_<0 || inotify_add_watch(notify_fd_,"/dev/input",IN_CREATE|IN_DELETE|IN_ATTRIB|IN_MOVED_TO|IN_MOVED_FROM)<0) {
            status_="Cannot watch /dev/input for keyboard reconnects";
            if(notify_fd_>=0) close(notify_fd_);
            notify_fd_=-1;
        }
    }
    if(page_fd_<0&&std::getenv("KWRITER_OASIS"))page_fd_=openPageButtons();
    if(input_fd_>=0) return;

    std::vector<KeyboardInfo> matches;
    for(const auto& k:enumerate())
        if(matchesKeyboard(selector_,k.name,k.path)) matches.push_back(k);
    if(matches.size()!=1) {status_=matches.empty()?"Configured keyboard disconnected":"Ambiguous keyboard name; select a unique device";return;}
    auto& k=matches.front();
    int fd=open(k.path.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) {status_="Cannot open configured keyboard: "+std::string(strerror(errno));return;}
    std::string check;
    if(!keyboard(fd,check)||check!=k.name) {close(fd);status_="Keyboard identity changed while opening";return;}
    if(exclusive_ && ioctl(fd,EVIOCGRAB,1)<0) {
        status_="Cannot exclusively grab configured keyboard (mapper or another reader may own it): "+std::string(strerror(errno));close(fd);return;
    }
#ifdef EVIOCSCLOCKID
    int clockId=CLOCK_MONOTONIC;
    monotonic_=ioctl(fd,EVIOCSCLOCKID,&clockId)==0;
#endif
    input_fd_=fd; decoder_.reset(); syncKeyboardState(fd,decoder_); status_="Connected: "+check;
}
void Keyboard::detach() {
    if(input_fd_>=0) {if(exclusive_) ioctl(input_fd_,EVIOCGRAB,0);close(input_fd_);input_fd_=-1;}
    decoder_.reset();
}
void Keyboard::invalidate(int fd){
    if(fd==input_fd_)detach();
    else if(fd==page_fd_){close(fd);page_fd_=-1;}
    else if(fd==notify_fd_){close(fd);notify_fd_=-1;}
}
Keyboard::~Keyboard(){detach();if(page_fd_>=0)close(page_fd_);if(notify_fd_>=0)close(notify_fd_);}
std::vector<int> Keyboard::descriptors() const {std::vector<int> out;if(notify_fd_>=0)out.push_back(notify_fd_);if(input_fd_>=0)out.push_back(input_fd_);if(page_fd_>=0)out.push_back(page_fd_);return out;}
std::vector<KeyEvent> Keyboard::process(int ready_fd,unsigned rotation) {
    std::vector<KeyEvent> result;
    if(page_fd_>=0&&ready_fd==page_fd_){
        input_event batch[32];
        const auto bytes=read(page_fd_,batch,sizeof(batch));
        if(bytes<0&&(errno==EINTR||errno==EAGAIN))return result;
        if(bytes<=0){close(page_fd_);page_fd_=-1;return result;}
        for(ssize_t i=0;i<bytes/ssize_t(sizeof(input_event));++i){
            const auto& ev=batch[i];
            if(ev.type!=EV_KEY||ev.value!=1)continue;
            if(const auto* name=oasisPage(ev.code,rotation)){
                KeyEvent key;
                key.key=name;key.code=ev.code;key.pressed=true;
                result.push_back(key);
            }
        }
        return result;
    }
    if(ready_fd==notify_fd_) {
        alignas(inotify_event) char data[4096];
        while(read(notify_fd_,data,sizeof(data))>0) {}

        return result;
    }
    if(ready_fd!=input_fd_ || input_fd_<0) return result;
    input_event events[32];
    for(;;) {
        ssize_t bytes=read(input_fd_,events,sizeof(events));
        if(bytes<0 && errno==EINTR)continue;
        if(bytes<0 && (errno==EAGAIN||errno==EWOULDBLOCK))break;
        if(bytes<=0 || bytes%sizeof(input_event)!=0) {detach();status_="Keyboard disconnected; waiting for input";break;}
        for(ssize_t i=0;i<bytes/ssize_t(sizeof(input_event));++i) {
            const bool recovering=decoder_.dropped();
            uint64_t stamp=0;
            if(monotonic_){
#ifdef input_event_sec
                stamp=uint64_t(events[i].input_event_sec)*1000000+events[i].input_event_usec;
#else
                stamp=uint64_t(events[i].time.tv_sec)*1000000+events[i].time.tv_usec;
#endif
            }
            decoder_.report(events[i].type,events[i].code,events[i].value,stamp,result);
            if(recovering&&!decoder_.dropped())syncKeyboardState(input_fd_,decoder_);
        }
    }
    return result;
}
#else
std::vector<KeyboardInfo> Keyboard::enumerate(){return {};}
Keyboard::Keyboard(std::string selector,bool exclusive):selector_(std::move(selector)),exclusive_(exclusive){status_="evdev is available only on Linux";}
Keyboard::~Keyboard(){(void)exclusive_;(void)notify_fd_;(void)page_fd_;}
void Keyboard::attach(){}
void Keyboard::invalidate(int){}
void Keyboard::detach(){decoder_.reset();}
std::vector<int> Keyboard::descriptors()const{return {};}
std::vector<KeyEvent> Keyboard::process(int,unsigned){return {};}
#endif
}
