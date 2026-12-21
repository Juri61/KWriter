// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "touch_decoder.hpp"
namespace kw {
class Touchscreen {
public:
    Touchscreen()=default;
    ~Touchscreen();
    Touchscreen(const Touchscreen&)=delete;
    Touchscreen& operator=(const Touchscreen&)=delete;
    static bool probe();
    bool attach();
    int descriptor() const{return fd_;}
    TouchBatch readGestures();
    void closeDevice();
private:
    int fd_=-1;
#ifdef __linux__
    TouchDecoder decoder_;
    bool monotonic_=false,resync_=false;
#endif
};
}
