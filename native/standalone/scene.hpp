// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core.hpp"
#include <string>
#include <vector>
namespace kwriter {
enum class KeyIcon { None, Backspace, Return };
struct Element {
    std::string id,text;Rect box;int fg=0,bg=255;bool border=false,bold=false,bodyFont=false;
    bool italic=false,strike=false,exactAdvance=false;
    int keyPx=0;
    bool corner=false;
    KeyIcon icon=KeyIcon::None;
    Rect touchBox{}; // Optional larger target, independent of painted bounds.
    const Rect& target()const{return touchBox.empty()?box:touchBox;}
    bool operator==(const Element& other)const;
};
std::vector<Rect> keyIconSpans(KeyIcon icon,Rect key);
using Scene=std::vector<Element>;
using ElementDamage=std::function<Rect(const Element&,const Element&)>;
std::vector<Rect> frameDamage(const Scene& before,const Scene& after,Rect screen,const ElementDamage& modified);
void closeDamage(std::vector<Rect>& dirty,const Scene& scene,Rect screen);
bool intersects(Rect a,Rect b);
bool joinableDamage(Rect a,Rect b);
std::string svgPreview(const Scene&,int width,int height,int interfacePx,int bodyPx);
}
