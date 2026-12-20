// SPDX-License-Identifier: GPL-3.0-or-later
#include "rime_client.hpp"
#include "power_log.hpp"
#include <stdexcept>
#include <iostream>
#include <cstring>
#include <algorithm>
extern "C" {
int kwrime_init(const char*,const char*,char*,size_t);
void* kwrime_create(const char*,char*,size_t);
int kwrime_process(void*,int,int);int kwrime_select(void*,int);
void kwrime_clear(void*);int kwrime_schema(void*,const char*);
int kwrime_snapshot(void*,int,int,char*,size_t);int kwrime_take_commit(void*,char*,size_t);
void kwrime_destroy(void*);
}
namespace kwriter {
namespace {
const char* schemaId(InputScheme scheme){
    switch(scheme){
        case InputScheme::Sogou:return "kwriter_sogou";
        case InputScheme::Natural:return "kwriter_natural";
        case InputScheme::Flypy:return "kwriter_flypy";
        case InputScheme::Wubi98:return "kwriter_wubi98";
        case InputScheme::Wubi86:return "kwriter_wubi86";
        default:return "kwriter_full";
    }
}
std::string stringAt(const std::string& s,size_t& p) {
    if(p>=s.size()||s[p++]!='"')throw std::runtime_error("invalid Rime JSON string");
    std::string out;
    while(p<s.size()) {
        unsigned char c=s[p++];if(c=='"')return out;
        if(c=='\\') {
            if(p>=s.size())break;c=s[p++];
            if(c=='n')out+='\n';else if(c=='r')out+='\r';else if(c=='t')out+='\t';
            else if(c=='"'||c=='\\'||c=='/')out+=char(c);
            else if(c=='u') {
                // The bridge emits non-ASCII UTF-8 directly; only control bytes
                // are escaped as \u00xx. Do not silently invent Unicode data.
                if(p+4>s.size()||s.compare(p,2,"00"))throw std::runtime_error("unsupported Rime JSON escape");
                unsigned n=0;for(int i=0;i<4;i++){char h=s[p++];n=n*16+(h>='0'&&h<='9'?h-'0':h>='a'&&h<='f'?h-'a'+10:throw std::runtime_error("invalid escape"));}
                out+=char(n);
            } else throw std::runtime_error("invalid escape");
        } else {if(c<32)throw std::runtime_error("invalid JSON control");out+=char(c);}
    }
    throw std::runtime_error("unterminated Rime JSON");
}
std::string field(const std::string& s,const char* key) {
    const std::string tag=std::string("\"")+key+"\":";
    auto p=s.find(tag);if(p==std::string::npos)throw std::runtime_error("Rime field missing");
    p+=tag.size();return stringAt(s,p);
}
template<class F>std::string read(F fn) {
    std::vector<char> buffer(4096);int n=fn(buffer.data(),buffer.size());
    if(n<0||n>=1024*1024)throw std::runtime_error("Rime response failed");
    if(size_t(n)>=buffer.size()){buffer.resize(size_t(n)+1);n=fn(buffer.data(),buffer.size());}
    if(n<0||size_t(n)>=buffer.size())throw std::runtime_error("Rime response changed");
    return std::string(buffer.data(),size_t(n));
}
}
Composition parseComposition(const std::string& s) {
    Composition out;out.raw=field(s,"raw");out.preedit=field(s,"preedit");
    auto p=s.find("\"candidates\":[");if(p==std::string::npos)throw std::runtime_error("Rime candidates missing");p+=14;
    auto cursor=s.find("\"cursor\":");
    out.cursor=cursor==std::string::npos?out.preedit.size():
        std::min<size_t>(out.preedit.size(),std::stoul(s.substr(cursor+9)));
    bool ended=false;
    while(p<s.size()&&s[p]!=']'){
        if(s[p]==','){++p;continue;}
        if(out.candidates.size()>=64)throw std::runtime_error("Rime candidate limit");
        auto candidate=stringAt(s,p);
        // Candidate indices are absolute in Rime. An empty entry ends this page
        // without renumbering the choices that the user can select.
        if(candidate.empty())ended=true;
        if(!ended)out.candidates.push_back(std::move(candidate));
    }
    if(p>=s.size())throw std::runtime_error("invalid candidate list");
    out.more=!ended&&!out.candidates.empty()&&s.find("\"has_more\":true",p)!=std::string::npos;return out;
}
RimeClient::RimeClient(const std::string& shared,const std::string& user):shared_(shared),user_(user) {}
void RimeClient::restoreStrict(){
    if(!strict_)return;
    kwrime_destroy(session_);
    session_=strict_;strict_=nullptr;partial_=false;
}
bool RimeClient::toggleCorrection(InputScheme scheme,const std::string& raw){
    if(strict_){if(partial_)return false;restoreStrict();return true;}
    if(!session_||raw.empty()||isWubi(scheme))return false;
    auto current=snapshot();
    // Replaying raw keys would discard any prefix already chosen by the writer.
    if(current.cursor!=current.preedit.size()||current.preedit.find_first_not_of("abcdefghijklmnopqrstuvwxyz; '")!=std::string::npos)return false;
    char error[512]{};
    const auto id=std::string(schemaId(scheme))+"_correct";
    auto trial=kwrime_create(id.c_str(),error,sizeof(error));
    if(!trial)return false;
    for(unsigned char c:raw)if(kwrime_process(trial,c,0)!=1){kwrime_destroy(trial);return false;}
    strict_=session_;session_=trial;
    try{
        if(snapshot().raw==raw&&commit().empty())return true;
    }catch(...){restoreStrict();throw;}
    restoreStrict();return false;
}
bool RimeClient::restart(InputScheme scheme){
    restoreStrict();
    if(session_){kwrime_destroy(session_);session_=nullptr;}
    char error[4096]{};
    if(kwrime_init(shared_.c_str(),user_.c_str(),error,sizeof(error)))
        session_=kwrime_create(schemaId(scheme),error,sizeof(error));
    if(!session_)std::cerr<<"Rime: "<<error<<'\n';
    return session_!=nullptr;
}
RimeClient::~RimeClient(){restoreStrict();if(session_)kwrime_destroy(session_);}
bool RimeClient::process(int key){PowerSpan timer(elapsed_);if(strict_&&!partial_&&key!=0xff0d)restoreStrict();int n=kwrime_process(session_,key,0);if(n<0)throw std::runtime_error("Rime process failed");return n==1;}
bool RimeClient::select(int index){PowerSpan timer(elapsed_);int n=kwrime_select(session_,index);if(n<0)throw std::runtime_error("Rime selection failed");if(n==1&&strict_)partial_=true;return n==1;}
void RimeClient::clear(){PowerSpan timer(elapsed_);restoreStrict();kwrime_clear(session_);}
bool RimeClient::scheme(InputScheme scheme){PowerSpan timer(elapsed_);
    restoreStrict();return session_?kwrime_schema(session_,schemaId(scheme))==1:restart(scheme);
}
Composition RimeClient::snapshot(int offset,int count){PowerSpan timer(elapsed_);return parseComposition(read([&](char* b,size_t n){return kwrime_snapshot(session_,offset,count,b,n);}));}
std::string RimeClient::commit(){PowerSpan timer(elapsed_);return read([&](char* b,size_t n){return kwrime_take_commit(session_,b,n);});}
}
