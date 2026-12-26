// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "romaji.hpp"
#include <algorithm>
#include <fcntl.h>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace kwriter {
// The sorted TSV doubles as the index. Only pages touched by searches are read.
class KanjiDictionary {
    std::string_view bytes;
    bool tried=false;
    std::string last;
    std::vector<std::string> choices;
    void openOnce(const std::string& path){
        if(tried)return;
        tried=true;
        const int fd=::open(path.c_str(),O_RDONLY);
        if(fd<0)return;
        struct stat st{};
        if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_size>0&&st.st_size<=32*1024*1024){
            auto data=mmap(nullptr,st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
            if(data!=MAP_FAILED)bytes={static_cast<const char*>(data),size_t(st.st_size)};
        }
        ::close(fd);
    }
    std::string_view find(std::string_view key)const{
        size_t lo=0,hi=bytes.size();
        while(lo<hi){
            size_t start=lo+(hi-lo)/2;
            while(start>lo&&bytes[start-1]!='\n')--start;
            size_t end=bytes.find('\n',start);
            if(end==bytes.npos)end=bytes.size();
            const auto line=bytes.substr(start,end-start);
            size_t sep=line.find('\t');
            const auto cmp=line.substr(0,sep).compare(key);
            if(!cmp&&sep!=line.npos)return line.substr(sep+1);
            if(cmp<0)lo=end+1;
            else hi=start;
        }
        return {};
    }
    void append(std::string_view list,const std::string& tail={}){
        while(!list.empty()&&choices.size()<128){
            const auto n=list.find('\t');
            auto word=std::string(list.substr(0,n))+tail;
            if(!word.empty()&&std::find(choices.begin(),choices.end(),word)==choices.end())
                choices.push_back(std::move(word));
            if(n==list.npos)break;
            list.remove_prefix(n+1);
        }
    }
    // SKK marks the first kana of an inflection with its consonant.
    static char initial(std::string_view glyph){
        static const std::pair<char,std::string_view> groups[]={
            {'k',"かきくけこ"},{'g',"がぎぐげご"},{'s',"さしすせそ"},{'z',"ざじずぜぞ"},
            {'t',"たちつてとっ"},{'d',"だぢづでど"},{'n',"なにぬねのん"},{'h',"はひふへほ"},
            {'b',"ばびぶべぼ"},{'p',"ぱぴぷぺぽ"},{'m',"まみむめも"},{'r',"らりるれろ"},
            {'y',"やゆよ"},{'w',"わを"},{'a',"あ"},{'i',"い"},{'u',"う"},{'e',"え"},{'o',"お"}
        };
        for(auto& g:groups)if(g.second.find(glyph)!=glyph.npos)return g.first;
        return 0;
    }
public:
    KanjiDictionary()=default;
    KanjiDictionary(const KanjiDictionary&)=delete;
    KanjiDictionary& operator=(const KanjiDictionary&)=delete;
    ~KanjiDictionary(){if(!bytes.empty())munmap(const_cast<char*>(bytes.data()),bytes.size());}
    const std::vector<std::string>& lookup(const std::string& root,const std::string& raw){
        if(raw==last)return choices;
        last=raw;
        const auto reading=kana(raw);
        choices={reading,kana(raw,true)};
        // Incomplete roman syllables stay editable. Kana are three UTF-8 bytes each.
        if(reading.empty()||reading.size()%3||reading.find_first_of("abcdefghijklmnopqrstuvwxyz'")!=reading.npos)return choices;
        openOnce(root+"/kanji.tsv");
        if(bytes.empty())return choices;
        append(find(reading));
        // A polite verb can have both a noun homophone and an inflecting
        // stem. Match the i-row ending before the polite auxiliary.
        for(std::string_view ending:{"ます","ました","ません","ましょう","ませんでした"}){
            if(reading.size()<ending.size()+6||reading.compare(reading.size()-ending.size(),ending.size(),ending))continue;
            const auto cut=reading.size()-ending.size()-3;
            const auto glyph=std::string_view(reading).substr(cut,3);
            if(std::string_view("きぎしちにびみり").find(glyph)!=glyph.npos)
                append(find(reading.substr(0,cut)+initial(glyph)),reading.substr(cut));
        }
        for(size_t cut=reading.size()-3;cut>0&&reading.size()-cut<=24;cut-=3){
            auto suffix=reading.substr(cut);
            auto stem=reading.substr(0,cut);
            const char c=initial(std::string_view(suffix).substr(0,3));
            if(c)append(find(stem+c),suffix);
            // Preserve particles after an exact noun, e.g. 日本語を.
            if(suffix=="を"||suffix=="は"||suffix=="が"||suffix=="の"||suffix=="に"||
               suffix=="で"||suffix=="です"||suffix=="と"||suffix=="も")append(find(stem),suffix);
        }
        return choices;
    }
};
}
