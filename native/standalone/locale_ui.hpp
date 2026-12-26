// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdlib>
#include <fstream>
#include <string>

namespace kwriter {
inline bool englishUI=false;
inline const char* tr(const char* zh,const char* en){return englishUI?en:zh;}
inline bool useEnglish(const std::string& locale){
    auto pos=locale.find_first_not_of(" \t'\"");
    return pos!=locale.npos&&locale.compare(pos,2,"en")==0&&
        (pos+2==locale.size()||std::string("_-.'\" \r").find(locale[pos+2])!=std::string::npos);
}
inline bool deviceEnglish(bool headless){
    if(auto overrideLocale=std::getenv("KWRITER_LOCALE"))return useEnglish(overrideLocale);
    if(headless)return false;
    std::ifstream file("/var/local/system/locale");
    for(std::string line;std::getline(file,line);){
        if(line.empty()||line[0]=='#')continue;
        for(auto key:{"LANG=","LC_MESSAGES=","locale="}){
            auto pos=line.find(key);
            if(pos!=line.npos)return useEnglish(line.substr(pos+std::string(key).size()));
        }
        if(useEnglish(line))return true;
        if(line.rfind("zh",0)==0)return false;
    }
    for(auto key:{"LC_ALL","LC_MESSAGES","LANG"}){
        if(auto locale=std::getenv(key);locale&&*locale)return useEnglish(locale);
    }
    return false;
}
}
