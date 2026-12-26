#include "locale_ui.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "lan_export.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <ctime>
#include <cctype>
#include <fcntl.h>
#include <fstream>
#include <ifaddrs.h>
#include <iostream>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace kwriter {
namespace {
bool privateAddress(uint32_t a){
    return (a>>24)==10||(a>>20)==0xac1||(a>>16)==0xc0a8||(a>>16)==0xa9fe;
}
struct Network {uint32_t address=0,mask=0;};
Network wifi(){
    struct ifaddrs* all=nullptr;
    if(getifaddrs(&all)!=0)return {};
    Network result;
    for(auto* it=all;it;it=it->ifa_next){
        if(!it->ifa_addr||!it->ifa_netmask||it->ifa_addr->sa_family!=AF_INET||
           std::string_view(it->ifa_name)!="wlan0"||!(it->ifa_flags&IFF_UP))continue;
        auto a=reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr.s_addr;
        auto m=reinterpret_cast<sockaddr_in*>(it->ifa_netmask)->sin_addr.s_addr;
        if(privateAddress(ntohl(a))&&m){result={a,m};break;}
    }
    freeifaddrs(all);
    return result;
}
std::string printable(uint32_t address){
    in_addr input{address};
    char output[INET_ADDRSTRLEN]{};
    return inet_ntop(AF_INET,&input,output,sizeof(output))?output:"";
}
std::string urlEncode(std::string_view value){
    const char* hex="0123456789ABCDEF";
    std::string encoded;
    for(unsigned char byte:value){
        if((byte>='a'&&byte<='z')||(byte>='A'&&byte<='Z')||(byte>='0'&&byte<='9')||
           byte=='-'||byte=='_'||byte=='.'||byte=='~')encoded+=char(byte);
        else {encoded+='%';encoded+=hex[byte>>4];encoded+=hex[byte&15];}
    }
    return encoded;
}
bool nonblocking(int fd){
    return fcntl(fd,F_SETFL,O_NONBLOCK)==0&&fcntl(fd,F_SETFD,FD_CLOEXEC)==0;
}
void closeFd(int& fd){if(fd>=0){close(fd);fd=-1;}}
std::string token(){
    unsigned char bytes[16]{};
    std::ifstream random("/dev/urandom",std::ios::binary);
    if(!random.read(reinterpret_cast<char*>(bytes),sizeof(bytes)))return {};
    const char* digits="0123456789abcdef";
    std::string out;
    for(auto byte:bytes){out+=digits[byte>>4];out+=digits[byte&15];}
    return out;
}
// Called on explicit start/stop only. Use argv, a fixed interface and a
// kernel UTC cutoff; a stale rule cannot allow traffic after session expiry.
bool rule(const std::vector<std::string>& arguments,const char* action){
    const char* program=nullptr;
    for(const char* path:{"/usr/sbin/iptables","/sbin/iptables","/usr/bin/iptables"})
        if(!access(path,X_OK)){program=path;break;}
    if(!program)return false;
    std::vector<char*> argv{const_cast<char*>(program),const_cast<char*>(action)};
    for(auto& value:arguments)argv.push_back(const_cast<char*>(value.c_str()));
    argv.push_back(nullptr);
    const auto child=fork();
    if(child==0){execv(program,argv.data());_exit(127);}
    if(child<0)return false;
    int status=0;
    const auto cutoff=LanExport::Clock::now()+std::chrono::milliseconds(500);
    while(LanExport::Clock::now()<cutoff){
        const auto res=waitpid(child,&status,WNOHANG);
        if(res==child)return WIFEXITED(status)&&WEXITSTATUS(status)==0;
        if(res<0&&errno!=EINTR)return false;
        poll(nullptr,0,10);
    }
    kill(child,SIGKILL);
    while(waitpid(child,&status,0)<0&&errno==EINTR){}
    return false;
}
}
LanExport::~LanExport(){stop();}
bool LanExport::start(std::string snapshot,bool loopback,std::chrono::seconds duration){
    stop();
    error_.clear();
    firewallUnavailable_=false;
    const auto network=loopback?Network{htonl(INADDR_LOOPBACK),htonl(0xff000000)}:wifi();
    address_=network.address;mask_=network.mask;
    if(!address_){error_=kwriter::tr("请连接同一局域网 Wi-Fi，再开始导出","Connect to Wi-Fi before sharing");return false;}
    const auto secret=token();
    if(secret.empty()){error_=kwriter::tr("无法创建导出凭证","Cannot create access token");return false;}
    listener_=socket(AF_INET,SOCK_STREAM,0);
    sockaddr_in local{};
    local.sin_family=AF_INET;local.sin_addr.s_addr=address_;
    socklen_t size=sizeof(local);
    if(listener_<0||!nonblocking(listener_)||bind(listener_,reinterpret_cast<sockaddr*>(&local),size)<0||
       listen(listener_,4)<0||getsockname(listener_,reinterpret_cast<sockaddr*>(&local),&size)<0){
        closeFd(listener_);error_=kwriter::tr("无法启动局域网导出","Cannot start sharing");return false;
    }
    const auto host=printable(address_),port=std::to_string(ntohs(local.sin_port));
    if(!loopback){
        const std::time_t ending=std::time(nullptr)+static_cast<std::time_t>(duration.count());
        std::tm utc{};
        char deadline[32]{};
        if(gmtime_r(&ending,&utc)&&std::strftime(deadline,sizeof(deadline),"%Y-%m-%dT%H:%M:%S",&utc)){
            firewall_={"INPUT","-i","wlan0","-s",printable(address_&mask_)+"/"+printable(mask_),"-d",host,
                       "-p","tcp","--dport",port,"-m","time","--datestop",deadline,
                       "-m","comment","--comment","kwriter-native-"+std::to_string(getpid())+"-"+port,"-j","ACCEPT"};
            if(!rule(firewall_,"-I"))firewallUnavailable_=true;
        }else firewallUnavailable_=true;
    }
    prefix_="/"+secret+"/";
    url_="http://"+host+":"+port+prefix_;
    body_=std::move(snapshot);
    expires_=Clock::now()+duration;
    return true;
}
void LanExport::setFilename(const std::string& name){
    filename_=urlEncode(name);
}
void LanExport::closeClient(){
    closeFd(client_);request_.clear();response_.clear();sent_=0;
}
void LanExport::stop(){
    closeClient();closeFd(listener_);
    if(!firewall_.empty()){
        if(!rule(firewall_,"-D")&&!firewallUnavailable_)std::cerr<<"LAN rule cleanup deferred to expiration\n";
        firewall_.clear();
    }
    batchOnly=false;batch.clear();stale={};generation=0;
    revision.clear();received=0;inbox={};body_.clear();url_.clear();prefix_.clear();filename_.clear();
}
void LanExport::appendPoll(std::vector<pollfd>& fds)const{
    if(client_>=0)fds.push_back({client_,short(response_.empty()?POLLIN:POLLOUT),0});
    else if(active())fds.push_back({listener_,POLLIN,0});
}
LanExport::Clock::time_point LanExport::next()const{
    if(!active())return Clock::time_point::max();
    return client_>=0?std::min(expires_,clientExpires_):expires_;
}
bool LanExport::tick(Clock::time_point now){
    if(!active())return false;
    if(now>=expires_){stop();return true;}
    if(client_>=0&&now>=clientExpires_)closeClient();
    return false;
}
bool LanExport::process(const pollfd& descriptor){
    if(descriptor.fd!=listener_&&descriptor.fd!=client_)return false;
    if(Clock::now()>=expires_)return true;
    const auto events=descriptor.revents;
    if(descriptor.fd==listener_){
        if(events&(POLLERR|POLLHUP|POLLNVAL))expires_=Clock::time_point::min();
        else if(events&POLLIN)acceptClient();
        return true;
    }
    if(events&(POLLERR|POLLNVAL)){closeClient();return true;}
    if(events&POLLIN)readClient();
    else if(events&POLLOUT)sendClient();
    else if(events&POLLHUP)closeClient();
    return true;
}
void LanExport::acceptClient(){
    sockaddr_in peer{};
    socklen_t size=sizeof(peer);
    int fd=accept(listener_,reinterpret_cast<sockaddr*>(&peer),&size);
    if(fd<0)return;
    if(peer.sin_family!=AF_INET||(peer.sin_addr.s_addr&mask_)!=(address_&mask_)||!nonblocking(fd)){close(fd);return;}
#ifdef SO_NOSIGPIPE
    const int enabled=1;
    if(setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&enabled,sizeof(enabled))<0){close(fd);return;}
#endif
    client_=fd;
    clientExpires_=Clock::now()+std::chrono::seconds(3);
}
void LanExport::respond(int status,const char* reason,const char* type,const std::string& body,bool download){
    response_="HTTP/1.1 "+std::to_string(status)+" "+reason+"\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; frame-ancestors 'none'; base-uri 'none'\r\nContent-Type: ";
    response_+=type;
    response_+="\r\nContent-Length: "+std::to_string(body.size())+"\r\n";
    if(download){
        if(!revision.empty())response_+="X-KWriter-Revision: "+revision+"\r\n";
        response_+="Content-Disposition: attachment; filename=\"document.md\"";
        if(!filename_.empty())response_+="; filename*=UTF-8''"+filename_;
        response_+="\r\n";
    }
    if(status==405)response_+="Allow: GET\r\n";
    response_+="\r\n";
    response_+=body;
}
void LanExport::readClient(){
    constexpr size_t limit=8192;
    char bytes[2048];
    const auto n=recv(client_,bytes,sizeof(bytes),0);
    if(n<=0){if(n==0||(errno!=EAGAIN&&errno!=EINTR))closeClient();return;}
    request_.append(bytes,size_t(n));
    auto end=request_.find("\r\n");
    auto headers=request_.find("\r\n\r\n");
    if((headers==std::string::npos?request_.size():headers)>limit||(end>512&&(end!=std::string::npos||request_.size()>512))){
        respond(400,"Bad Request","text/plain","Bad request.\n");return;
    }
    if(headers==std::string::npos)return;
    const std::string_view row(request_.data(),end);
    auto space=row.find(' '),last=row.rfind(' ');
    if(space==std::string_view::npos||last==space||
       (row.substr(last+1)!="HTTP/1.1"&&row.substr(last+1)!="HTTP/1.0")){
        respond(400,"Bad Request","text/plain","Bad request.\n");return;
    }
    auto target=row.substr(space+1,last-space-1);
    if(row.substr(0,space)=="POST"&&target==prefix_+"inbox"&&inbox){
        size_t length=0;
        bool seen=false;
        auto reject=[&](){respond(400,"Bad Request","text/plain","Invalid note.\n");};
        for(size_t pos=end+2;pos<headers;){
            const size_t next=request_.find("\r\n",pos);
            auto line=request_.substr(pos,next-pos);
            pos=next+2;
            for(char& c:line)c=char(std::tolower(static_cast<unsigned char>(c)));
            const auto colon=line.find(':');
            if(colon==line.npos||line.find_first_of(" \t")<colon||line.substr(0,colon)=="transfer-encoding")return reject();
            if(line.substr(0,colon)!="content-length")continue;
            auto start=line.find_first_not_of(" \t",colon+1);
            if(seen||start==line.npos)return reject();
            seen=true;
            for(size_t i=start;i<line.size();++i){
                if(line[i]<'0'||line[i]>'9')return reject();
                length=10*length+size_t(line[i]-'0');
                if(length>1024*1024+1025)return reject();
            }
        }
        if(!seen||!length||request_.size()>headers+4+length)return reject();
        if(request_.size()<headers+4+length)return;
        auto result=inbox(request_.substr(headers+4));
        if(result.empty())return reject();
        respond(200,"OK","text/plain; charset=utf-8",result);
        return;
    }
    if(row.substr(0,space)!="GET"){respond(405,"Method Not Allowed","text/plain","Method not allowed.\n");return;}
    if(target==prefix_+"batch"){
        std::string manifest=std::to_string(generation);
        for(const auto& item:batch)manifest+="\n"+urlEncode(item.first);
        respond(200,"OK","text/plain; charset=utf-8",manifest);
        return;
    }
    const auto base=prefix_+"batch/"+std::to_string(generation)+"/";
    if(target.substr(0,base.size())==base){
        size_t i=0;
        for(const auto& item:batch){
            if(target==base+std::to_string(i++)){
                respond(200,"OK","text/markdown; charset=utf-8",item.second);
                return;
            }
        }
    }
    if(target==prefix_+"document.md"&&batchOnly)respond(404,"Not Found","text/plain","Use batch import.");
    else if(target==prefix_+"document.md"&&stale&&stale())
        respond(409,"Conflict","text/plain","Reopen transfer on Kindle.");
    else if(target==prefix_+"document.md")respond(200,"OK","text/markdown; charset=utf-8",body_,true);
    else if(target==prefix_+"status"){
        auto seconds=std::chrono::ceil<std::chrono::seconds>(expires_-Clock::now()).count();
        respond(200,"OK","text/plain; charset=utf-8",filename_+"\n"+(inbox?"1":"0")+"\n"+
            std::to_string(received>=20?0:20-received)+"\n"+std::to_string(seconds)+"\n"+(stale&&stale()?"1":"0")+"\n"+std::to_string(batch.size())+"\n"+std::to_string(100-received));
    }
    else if(target==prefix_)
        respond(200,"OK","text/html; charset=utf-8","<!doctype html><meta charset=utf-8><meta name=viewport content=width=device-width><title>KWriter</title>"
                "<h2>Kindle 与 Obsidian 互传</h2><p>请在装有 KWriter Keep 插件的电脑上打开此页。</p>"
                "<p>取回的是开启会话时的快照。回传前请在 Kindle 按 I 允许接收，按 O 查看收件箱。</p>"
                "<p><a href=\"obsidian://kwriter-import?url="+urlEncode(url_)+"\">打开 Obsidian 互传窗口</a></p>"
                "<p><a href=\"document.md\">直接下载 Kindle 文稿</a></p>");
    else respond(404,"Not Found","text/plain","Not found.\n");
    clientExpires_=Clock::now()+std::chrono::seconds(5);
}
void LanExport::sendClient(){
#ifdef MSG_NOSIGNAL
    constexpr int flags=MSG_NOSIGNAL;
#else
    constexpr int flags=0;
#endif
    const auto n=send(client_,response_.data()+sent_,std::min(size_t(65536),response_.size()-sent_),flags);
    if(n<=0){if(n==0||(errno!=EAGAIN&&errno!=EINTR))closeClient();return;}
    sent_+=size_t(n);
    if(sent_==response_.size())closeClient();
    else clientExpires_=Clock::now()+std::chrono::seconds(5);
}
}
