// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include <cstddef>
#include <cstdint>
namespace kwriter {
// Settings value 2 is reserved for English mode.
enum class InputScheme { Full=0, Sogou=1, Flypy=3, Wubi86=4, Natural=5, Wubi98=6, Japanese=7 };
constexpr bool isWubi(InputScheme s){return s==InputScheme::Wubi86||s==InputScheme::Wubi98;}
struct Composition { std::string raw, preedit; std::vector<std::string> candidates; bool more=false; size_t cursor=0; };
class RimeClient {
public:
    RimeClient(const std::string& shared,const std::string& user);
    ~RimeClient();
    RimeClient(const RimeClient&)=delete;
    RimeClient& operator=(const RimeClient&)=delete;
    void monitor(uint64_t* timer){elapsed_=timer;}
    bool process(int code); bool select(int index); void clear();
    bool correcting()const{return strict_!=nullptr;}
    bool toggleCorrection(InputScheme scheme,const std::string& raw);
    bool ready()const{return session_!=nullptr;}
    bool restart(InputScheme scheme);
    bool scheme(InputScheme scheme); Composition snapshot(int offset=0,int count=5);
    std::string commit();
private:
    std::string shared_, user_;
    uint64_t* elapsed_=nullptr;
    void restoreStrict();
    void* session_=nullptr;
    void* strict_=nullptr;
    bool partial_=false;
};
Composition parseComposition(const std::string& json);
}
