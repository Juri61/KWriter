// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <map>

namespace kwriter {
inline std::string kana(const std::string& input,bool katakana=false){
    static const auto syllables=[]{
        std::map<std::string,std::string> table{
            {"shi","し"},{"chi","ち"},{"tsu","つ"},{"fu","ふ"},{"ji","じ"},
            {"wo","を"},{"wa","わ"},{"wi","うぃ"},{"we","うぇ"},{"ye","いぇ"},
            {"ya","や"},{"yu","ゆ"},{"yo","よ"},{"xtu","っ"},{"ltu","っ"},
            {"xtsu","っ"},{"ltsu","っ"},{"-","ー"},{"vu","ゔ"},{"she","しぇ"},
            {"che","ちぇ"},{"je","じぇ"},{"fa","ふぁ"},{"fi","ふぃ"},{"fe","ふぇ"},{"fo","ふぉ"}
        };
        // Each entry in the rows below is a three-byte UTF-8 kana.
        auto row=[&](std::string prefix,std::string letters,std::string glyphs,std::string base=""){
            for(size_t i=0;i<letters.size();++i)table[prefix+letters[i]]=base+glyphs.substr(i*3,3);
        };
        const char* groups[]={"あいうえお","かきくけこ","さしすせそ","たちつてと","なにぬねの",
            "はひふへほ","まみむめも","らりるれろ","がぎぐげご","ざじずぜぞ","だぢづでど",
            "ばびぶべぼ","ぱぴぷぺぽ","ぁぃぅぇぉ","ぁぃぅぇぉ"};
        size_t i=0;
        for(auto prefix:{"","k","s","t","n","h","m","r","g","z","d","b","p","x","l"})
            row(prefix,"aiueo",groups[i++]);
        for(auto prefix:{"k","s","t","n","h","m","r","g","z","d","b","p","j"})
            row(std::string(prefix)+"y","auo","ゃゅょ",table.at(std::string(prefix)+"i"));
        for(auto prefix:{"sh","ch","j","xy","ly"})
            row(prefix,"auo","ゃゅょ",*prefix=='s'?"し":*prefix=='c'?"ち":*prefix=='j'?"じ":"");
        return table;
    }();
    std::string result;
    for(size_t i=0;i<input.size();){
        char c=input[i],next=input[i+1];
        if(c=='n'&&(!next||std::string("aiueoy").find(next)==std::string::npos)){
            result+="ん";
            i+=1+(next=='\''||(next=='n'&&i+2==input.size()));
        }else if((c==next&&std::string("bcdfghjkmprstvwxyz").find(c)!=std::string::npos)||input.compare(i,3,"tch")==0){
            result+="っ";++i;
        }else{
            size_t n=std::min<size_t>(4,input.size()-i);
            while(n&&!syllables.count(input.substr(i,n)))--n;
            if(n){result+=syllables.at(input.substr(i,n));i+=n;}
            else result+=input[i++];
        }
    }
    if(katakana){
        for(size_t i=0;i+2<result.size();++i){
            if((unsigned char)result[i]!=0xe3)continue;
            unsigned cp=((result[i+1]&63)<<6)|(result[i+2]&63);
            if(cp>=0x41&&cp<=0x96){
                cp+=0x60;
                result[i+1]=char(0x80|(cp>>6));result[i+2]=char(0x80|(cp&63));
            }
            i+=2;
        }
    }
    return result;
}
}
