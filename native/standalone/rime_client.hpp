// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include <cstddef>
namespace kwriter {
// Settings value 2 is reserved for English mode.
enum class InputScheme { Full=0, Sogou=1, Flypy=3, Wubi86=4 };
struct Composition { std::string raw, preedit; std::vector<std::string> candidates; bool more=false; };
class RimeClient {
public:
    RimeClient(const std::string& shared,const std::string& user);
    ~RimeClient();
    RimeClient(const RimeClient&)=delete;
    RimeClient& operator=(const RimeClient&)=delete;
    bool process(int code); bool select(int index); void clear();
    bool ready()const{return session_!=nullptr;}
    bool restart(InputScheme scheme);
    bool scheme(InputScheme scheme); Composition snapshot(int offset=0,int count=5);
    std::string commit();
private:
    std::string shared_, user_;
    void* session_=nullptr;
};
Composition parseComposition(const std::string& json);
}
