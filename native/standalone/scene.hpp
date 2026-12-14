// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core.hpp"
#include <string>
#include <vector>
namespace kwriter {
struct Element {
    std::string id,text;Rect box;int fg=0,bg=255;bool border=false,bold=false,bodyFont=false;
    bool italic=false,strike=false,exactAdvance=false;
    bool operator==(const Element& other)const;
};
using Scene=std::vector<Element>;
std::vector<Rect> frameDamage(const Scene& before,const Scene& after,Rect screen);
bool intersects(Rect a,Rect b);
bool joinableDamage(Rect a,Rect b);
std::string svgPreview(const Scene&,int width,int height,int interfacePx,int bodyPx);
}
