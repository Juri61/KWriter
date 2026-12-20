// SPDX-License-Identifier: GPL-3.0-or-later
#include "writing_history.hpp"
#include "document_store.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

namespace kwriter {
namespace {
constexpr auto version="KWriterWriting3";
constexpr std::uint64_t maxValue=1000000000000ULL;
bool dateKey(const std::string& value){
    if(value.size()!=10||value[4]!='-'||value[7]!='-')return false;
    for(std::size_t i=0;i<value.size();++i){
        if(i!=4&&i!=7&&(value[i]<'0'||value[i]>'9'))return false;
    }
    return value.substr(5,2)>="01"&&value.substr(5,2)<="12"&&
        value.substr(8,2)>="01"&&value.substr(8,2)<="31";
}
}

std::string writingDate(std::time_t now,int offset){
    std::tm local{};
    if(!localtime_r(&now,&local))return {};
    local.tm_mday+=offset;
    local.tm_hour=12;
    local.tm_min=local.tm_sec=0;
    local.tm_isdst=-1;
    if(std::mktime(&local)==-1)return {};
    char date[16]{};
    std::strftime(date,sizeof(date),"%Y-%m-%d",&local);
    return date;
}
WritingMonth WritingMonth::local(std::time_t now){
    std::tm local{};
    return localtime_r(&now,&local)?WritingMonth{local.tm_year+1900,local.tm_mon+1}:WritingMonth{1970,1};
}
WritingMonth WritingMonth::offset(int months)const{
    const int index=12*year+month-1+months;
    return {index/12,index%12+1};
}
int WritingMonth::days()const{
    static constexpr int length[]={31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap=year%4==0&&(year%100!=0||year%400==0);
    return length[month-1]+(month==2&&leap);
}
int WritingMonth::firstWeekday()const{
    std::tm local{};
    local.tm_year=year-1900;
    local.tm_mon=month-1;
    local.tm_mday=1;
    local.tm_hour=12;
    local.tm_isdst=-1;
    return std::mktime(&local)==-1?0:(local.tm_wday+6)%7;
}
std::string WritingMonth::date(int day)const{
    char date[32]{};
    std::snprintf(date,sizeof(date),"%04d-%02d-%02d",year,month,day);
    return date;
}

WritingHistory::WritingHistory(std::string path):path_(std::move(path)){
    std::ifstream input(path_);
    std::string header;
    if(!(input>>header))return;
    if(header==version||header=="KWriterWriting2"){
        std::uint64_t undated=0;
        if(!(input>>undated)||undated>maxValue)return;
        undatedSeconds_=undated;
        std::string date;
        WritingDay day;
        while(days_.size()<40000&&input>>date>>day.seconds>>day.words){
            if(header==version&&!(input>>day.characters>>day.withPunctuation))break;
            if(dateKey(date)&&day.characters<=maxValue&&day.withPunctuation<=maxValue&&day.seconds<=maxValue&&day.words<=maxValue)days_[date]=day;
        }
    }else{
        // 0.1.10 stored one dated duration and a lifetime total.
        std::uint64_t daily=0,total=0;
        if(dateKey(header)&&input>>daily>>total&&daily<=total&&total<=maxValue){
            if(daily)days_[header]={daily,0};
            undatedSeconds_=total-daily;
        }
    }
}

WritingDay WritingHistory::at(const std::string& date)const{
    const auto found=days_.find(date);
    return found==days_.end()?WritingDay{}:found->second;
}
WritingDay WritingHistory::total()const{
    WritingDay result{undatedSeconds_,0};
    for(const auto& item:days_){
        result.seconds+=item.second.seconds;
        result.words+=item.second.words;
        result.characters+=item.second.characters;
        result.withPunctuation+=item.second.withPunctuation;
    }
    return result;
}
void WritingHistory::add(const std::string& date,WritingDay entry){
    if((!entry.seconds&&!entry.words&&!entry.characters&&!entry.withPunctuation)||!dateKey(date))return;
    auto& day=days_[date];
    day.seconds=std::min(maxValue,day.seconds+std::min(maxValue,entry.seconds));
    day.words=std::min(maxValue,day.words+std::min(maxValue,entry.words));
    day.characters=std::min(maxValue,day.characters+std::min(maxValue,entry.characters));
    day.withPunctuation=std::min(maxValue,day.withPunctuation+std::min(maxValue,entry.withPunctuation));
    dirty_=true;
}
bool WritingHistory::save(){
    if(path_.empty()||!dirty_)return true;
    std::ostringstream text;
    text<<version<<' '<<undatedSeconds_<<'\n';
    for(const auto& item:days_)text<<item.first<<' '<<item.second.seconds<<' '<<item.second.words<<' '<<item.second.characters<<' '<<item.second.withPunctuation<<'\n';
    std::string error;
    if(!atomicFile(path_,text.str(),error))return false;
    dirty_=false;
    return true;
}
}
