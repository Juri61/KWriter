// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
namespace kw {
struct TouchPoint { double x,y; };
struct TouchGesture { TouchPoint start,end; bool moved; long long heldMs=0; };
class Touchscreen {
public:
    Touchscreen();
    ~Touchscreen();
    Touchscreen(const Touchscreen&)=delete;
    Touchscreen& operator=(const Touchscreen&)=delete;
    int descriptor() const{return fd_;}
    std::optional<TouchGesture> readGesture();
    void closeDevice();
private:
    int fd_=-1;
#ifdef __linux__
    long long firstMs_=0;
    int xCode_=0,yCode_=0,minX_=0,minY_=0,maxX_=0,maxY_=0;
    int x_=0,y_=0,firstX_=0,firstY_=0,slot_=0;
    bool grabbed_=false,down_=false,release_=false,started_=false,moved_=false,multiTouch_=false;
#endif
};
}
