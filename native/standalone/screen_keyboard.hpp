// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core.hpp"

namespace kwriter {
struct ScreenKey {
    std::string id,label;
    Rect box;
};
struct KeyboardLayout {
    int top=0,bottom=0; // Body occupies [top,bottom).
    Rect candidates;
    std::vector<ScreenKey> keys;
    std::string hit(int x,int y) const;
};
KeyboardLayout keyboardLayout(int w,int h,int uiLineHeight,int bodyLineHeight,
                              bool symbols,bool shift,bool english,bool field,bool composing,bool focus);
}
