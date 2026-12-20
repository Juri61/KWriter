// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <functional>
#include <cstdint>
#include <poll.h>
#include <string>
#include <vector>
#include <map>

namespace kwriter {
class LanExport {
public:
    using Clock=std::chrono::steady_clock;
    ~LanExport();
    LanExport()=default;
    LanExport(const LanExport&)=delete;
    LanExport& operator=(const LanExport&)=delete;
    bool start(std::string snapshot,bool loopback=false,
               std::chrono::seconds lifetime=std::chrono::minutes(5));
    void updateSnapshot(const std::string& text,const std::string& name){body_=text;setFilename(name);}
    void setFilename(const std::string& name);
    std::function<std::string(const std::string&)> inbox;
    std::function<bool()> stale;
    std::map<std::string,std::string> batch;
    bool batchOnly=false;
    unsigned generation=0;
    unsigned received=0;
    std::string revision;
    void stop();
    void appendPoll(std::vector<pollfd>& descriptors)const;
    bool process(const pollfd& descriptor);
    bool tick(Clock::time_point now);
    Clock::time_point next()const;
    bool active()const{return listener_>=0;}
    const std::string& url()const{return url_;}
    const std::string& error()const{return error_;}
    bool firewallUnavailable()const{return firewallUnavailable_;}
private:
    void closeClient();
    void acceptClient();
    void readClient();
    void sendClient();
    void respond(int status,const char* reason,const char* type,const std::string& body,bool download=false);
    int listener_=-1,client_=-1;
    std::uint32_t address_=0,mask_=0;
    std::string url_,prefix_,body_,filename_,request_,response_,error_;
    std::size_t sent_=0;
    Clock::time_point expires_{},clientExpires_{};
    std::vector<std::string> firewall_;
    bool firewallUnavailable_=false;
};
}
