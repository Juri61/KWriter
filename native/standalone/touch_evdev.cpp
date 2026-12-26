// SPDX-License-Identifier: GPL-3.0-or-later
#include "touch_evdev.hpp"
#ifdef __linux__
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace kw {
Touchscreen::~Touchscreen(){closeDevice();}
#ifdef __linux__
namespace {
constexpr unsigned word=8*sizeof(unsigned long);
bool marked(const unsigned long* flags,unsigned bit){
    return (flags[bit/word]>>(bit%word))&1UL;
}
using Keys=unsigned long[(KEY_MAX+word)/word];
bool fingerOnly(int fd){
    Keys keys{};
    if(ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(keys)),keys)<0)return false;
    for(unsigned k=1;k<=KEY_MAX;++k){
        if(!marked(keys,k))continue;
        switch(k){
            case BTN_TOUCH:case BTN_TOOL_FINGER:case BTN_TOOL_DOUBLETAP:
            case BTN_TOOL_TRIPLETAP:case BTN_TOOL_QUADTAP:case BTN_TOOL_QUINTTAP:break;
            default:return false; // pen, mouse or shared hardware buttons
        }
    }
    return true;
}

// Read current slot data instead of assuming the first events include all axes.
bool unsupportedQuery(){return errno==EINVAL||errno==ENOTTY;}
int snapshot(int fd,TouchDecoder& decoder,bool single=false){
    const char* mode=std::getenv("KWRITER_LEGACY_TOUCH");
    const bool legacy=mode&&std::strcmp(mode,"1")==0;
    unsigned long props=0,axes[(ABS_MAX+word)/word]={};
    if(ioctl(fd,EVIOCGPROP(sizeof(props)),&props)<0&&!(legacy&&unsupportedQuery()))return 0;
    if(marked(&props,INPUT_PROP_POINTER)||
       ioctl(fd,EVIOCGBIT(EV_ABS,sizeof(axes)),axes)<0)return 0;
    const bool direct=marked(&props,INPUT_PROP_DIRECT);
    if(legacy&&!direct){
        input_id id{};
        if(ioctl(fd,EVIOCGID,&id)<0||id.bustype==BUS_USB||id.bustype==BUS_BLUETOOTH)return 0;
    }
    const bool slots=!single&&marked(axes,ABS_MT_SLOT)&&marked(axes,ABS_MT_TRACKING_ID)&&
                     marked(axes,ABS_MT_POSITION_X)&&marked(axes,ABS_MT_POSITION_Y);
    const int xc=slots?ABS_MT_POSITION_X:ABS_X,yc=slots?ABS_MT_POSITION_Y:ABS_Y;
    input_absinfo x{},y{};
    if(!marked(axes,xc)||!marked(axes,yc)||ioctl(fd,EVIOCGABS(xc),&x)<0||
       ioctl(fd,EVIOCGABS(yc),&y)<0||x.maximum<=x.minimum||y.maximum<=y.minimum)return 0;
    decoder=TouchDecoder(slots,x.minimum,x.maximum,y.minimum,y.maximum);
    if(!slots){
        Keys keys{};
        if((!direct&&!legacy)||ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(keys)),keys)<0||!marked(keys,BTN_TOUCH))return 0;
        if(ioctl(fd,EVIOCGKEY(sizeof(keys)),keys)<0)return 0;
        decoder.seed(0,x.value,y.value,marked(keys,BTN_TOUCH));
        return 1;
    }
    input_absinfo slot{};
    if(ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slot)<0||slot.minimum!=0||slot.maximum>=TouchDecoder::capacity||
       slot.value<0||slot.value>slot.maximum)return 0;
    using Values=int[TouchDecoder::capacity+1];
    Values xs{xc},ys{yc},ids{ABS_MT_TRACKING_ID};
    for(auto values:{xs,ys,ids})if(ioctl(fd,EVIOCGMTSLOTS(sizeof(Values)),values)<0){
        // Older kernels may expose slots without the snapshot ioctl. Require
        // independent ABS_X/Y ranges and BTN_TOUCH state for single touch.
        if(legacy&&unsupportedQuery())return snapshot(fd,decoder,true);
        return 0;
    }
    for(int i=0;i<=slot.maximum;++i)decoder.seed(i,xs[i+1],ys[i+1],ids[i+1]>=0);
    decoder.select(slot.value);
    return direct?3:2;
}
bool scan(int* attached,TouchDecoder& decoder,bool& monotonic){
    DIR* directory=opendir("/dev/input");
    if(!directory)return false;
    int best=0;
    while(auto* entry=readdir(directory)){
        if(std::strncmp(entry->d_name,"event",5))continue;
        const auto path=std::string("/dev/input/")+entry->d_name;
        int fd=open(path.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if(fd<0)continue;
        int clockId=CLOCK_MONOTONIC;
        const bool useMonotonic=attached&&ioctl(fd,EVIOCSCLOCKID,&clockId)==0;
        TouchDecoder candidate;
        const int rank=fingerOnly(fd)?snapshot(fd,candidate):0;
        if(rank<=best){close(fd);continue;}
        if(!attached){close(fd);best=rank;break;}
        if(ioctl(fd,EVIOCGRAB,1)<0){close(fd);continue;}
        if(*attached>=0)close(*attached);
        *attached=fd;
        decoder=candidate;
        monotonic=useMonotonic;
        best=rank;
        if(best==3)break;
    }
    closedir(directory);
    return best!=0;
}
long long nowUs(clockid_t id){
    timespec t{};
    clock_gettime(id,&t);
    return t.tv_sec*1000000LL+t.tv_nsec/1000;
}
}
bool Touchscreen::probe(){
    TouchDecoder decoder;
    bool monotonic=false;
    return scan(nullptr,decoder,monotonic);
}
bool Touchscreen::attach(){return fd_>=0||scan(&fd_,decoder_,monotonic_);}
void Touchscreen::closeDevice(){
    if(fd_>=0){ioctl(fd_,EVIOCGRAB,0);close(fd_);fd_=-1;}
    resync_=false;
}
TouchBatch Touchscreen::readGestures(){
    TouchBatch batch;
    const long long offset=monotonic_?0:nowUs(CLOCK_MONOTONIC)-nowUs(CLOCK_REALTIME);
    input_event events[32];
    for(int pass=0;pass<8;++pass){
        const auto bytes=read(fd_,events,sizeof(events));
        if(bytes<0&&errno==EINTR)continue;
        if(bytes<0&&(errno==EAGAIN||errno==EWOULDBLOCK))break;
        if(bytes<=0||bytes%sizeof(input_event)){
            decoder_.disconnect(batch);
            closeDevice();
            break;
        }
        for(size_t i=0;i<size_t(bytes)/sizeof(input_event);++i){
            if(resync_)continue;
            const auto& e=events[i];
            const auto us=e.input_event_sec*1000000LL+e.input_event_usec+offset;
            decoder_.feed(e.type,e.code,e.value,us,batch);
            if(e.type==EV_SYN&&e.code==SYN_DROPPED)resync_=true;
        }
    }
    if(resync_){
        // A drop may occur in the very last read of the budget. Do not wait
        // for another tap to discover that the stale queue was already drained.
        pollfd pending{fd_,POLLIN,0};
        if(poll(&pending,1,0)==0){
            if(!snapshot(fd_,decoder_)){
                decoder_.disconnect(batch);
                closeDevice();
            }
            resync_=false;
        }
    }
    return batch;
}
#else
bool Touchscreen::probe(){return false;}
bool Touchscreen::attach(){return false;}
void Touchscreen::closeDevice(){}
TouchBatch Touchscreen::readGestures(){TouchBatch b;b.disconnected=true;return b;}
#endif
}
