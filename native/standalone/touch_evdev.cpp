// SPDX-License-Identifier: GPL-3.0-or-later
#include "touch_evdev.hpp"
#ifdef __linux__
#include <algorithm>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace kw {
#ifdef __linux__
namespace {
bool marked(const unsigned long* flags,unsigned bit){
    constexpr unsigned word=8*sizeof(unsigned long);
    return (flags[bit/word]>>(bit%word))&1UL;
}
}
Touchscreen::Touchscreen(){
    DIR* directory=opendir("/dev/input");
    if(!directory)return;
    while(auto* entry=readdir(directory)){
        if(std::strncmp(entry->d_name,"event",5))continue;
        const auto path=std::string("/dev/input/")+entry->d_name;
        int fd=open(path.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if(fd<0)continue;
        unsigned long props=0;
        input_absinfo x{},y{};
        const bool direct=ioctl(fd,EVIOCGPROP(sizeof(props)),&props)>=0&&marked(&props,INPUT_PROP_DIRECT);
        const bool multi=ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),&x)==0&&ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),&y)==0;
        bool axes=multi||(ioctl(fd,EVIOCGABS(ABS_X),&x)==0&&ioctl(fd,EVIOCGABS(ABS_Y),&y)==0);
        if(direct&&axes&&x.maximum>x.minimum&&y.maximum>y.minimum){
            fd_=fd;xCode_=multi?ABS_MT_POSITION_X:ABS_X;yCode_=multi?ABS_MT_POSITION_Y:ABS_Y;
            minX_=x.minimum;maxX_=x.maximum;minY_=y.minimum;maxY_=y.maximum;
            break;
        }
        close(fd);
    }
    closedir(directory);
}
Touchscreen::~Touchscreen(){closeDevice();}
void Touchscreen::closeDevice(){if(fd_>=0){close(fd_);fd_=-1;}}
std::optional<TouchGesture> Touchscreen::readGesture(){
    std::optional<TouchGesture> result;
    input_event event{};
    while(read(fd_,&event,sizeof(event))==sizeof(event)){
        if(event.type==EV_ABS&&event.code==ABS_MT_SLOT){slot_=event.value;continue;}
        if(event.type==EV_ABS&&slot_!=0&&event.code==ABS_MT_TRACKING_ID&&event.value>=0)
            multiTouch_=true;
        if(event.type==EV_ABS&&slot_==0){
            if(event.code==xCode_)x_=event.value;
            else if(event.code==yCode_)y_=event.value;
            else if(event.code==ABS_MT_TRACKING_ID){
                if(event.value>=0){down_=true;started_=moved_=release_=multiTouch_=false;}
                else if(down_)release_=true;
            }
        }
        if(event.type==EV_KEY&&event.code==BTN_TOUCH){
            if(event.value&&!down_){down_=true;started_=moved_=release_=multiTouch_=false;}
            else if(!event.value&&down_)release_=true;
        }
        if(event.type!=EV_SYN)continue;
        if(event.code==SYN_DROPPED){down_=release_=started_=false;continue;}
        if(event.code!=SYN_REPORT||!down_)continue;
        if(!started_){firstX_=x_;firstY_=y_;started_=true;}
        moved_=moved_||std::abs(double(x_-firstX_))/(maxX_-minX_)>0.045||
                        std::abs(double(y_-firstY_))/(maxY_-minY_)>0.045;
        if(release_){
            auto position=[&](int x,int y){
                return TouchPoint{std::clamp(double(x-minX_)/(maxX_-minX_),0.0,1.0),
                                  std::clamp(double(y-minY_)/(maxY_-minY_),0.0,1.0)};
            };
            if(!multiTouch_)result=TouchGesture{position(firstX_,firstY_),position(x_,y_),moved_};
            down_=release_=started_=false;
        }
    }
    return result;
}
#else
Touchscreen::Touchscreen()=default;
Touchscreen::~Touchscreen()=default;
void Touchscreen::closeDevice(){}
std::optional<TouchGesture> Touchscreen::readGesture(){return std::nullopt;}
#endif
}
