#include "locale_ui.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "document_store.hpp"
#include "core.hpp"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>
namespace kwriter {
namespace {
bool readFile(const std::string& path,std::string& bytes,bool& exists,std::string& error) {
    int fd=open(path.c_str(),O_RDONLY|O_NOFOLLOW);
    if(fd<0){exists=false;if(errno==ENOENT)return true;error=std::strerror(errno);return false;}
    struct stat s{};if(fstat(fd,&s)||!S_ISREG(s.st_mode)||s.st_size>1024*1024){close(fd);error="not a regular document or exceeds 1 MiB";return false;}
    exists=true;bytes.clear();char buf[8192];
    while(true){ssize_t n=::read(fd,buf,sizeof(buf));if(n<0&&errno==EINTR)continue;if(n<0){error=std::strerror(errno);close(fd);return false;}if(!n)break;bytes.append(buf,size_t(n));if(bytes.size()>1024*1024){close(fd);error="document too large";return false;}}
    close(fd);return true;
}
std::string hidden(const std::string& path,const char* suffix){auto p=path.find_last_of('/');return p==std::string::npos?'.'+path+suffix:path.substr(0,p+1)+'.'+path.substr(p+1)+suffix;}
int renameNoReplace(const std::string& from,const std::string& to){
#if defined(KWRITER_TEST_RENAME_FALLBACK)
    (void)from;(void)to;
    errno=ENOSYS;return -1;
#elif defined(__linux__) && defined(SYS_renameat2)
    return static_cast<int>(syscall(SYS_renameat2,AT_FDCWD,from.c_str(),AT_FDCWD,to.c_str(),1U)); // RENAME_NOREPLACE
#elif defined(__APPLE__)
    return renamex_np(from.c_str(),to.c_str(),RENAME_EXCL);
#else
    errno=ENOTSUP;return -1;
#endif
}
int renameExclusive(const std::string& from,const std::string& to){
    if(renameNoReplace(from,to)==0)return 0;
    if(errno!=ENOSYS&&errno!=EINVAL&&errno!=EOPNOTSUPP&&errno!=EPERM)return -1;

    // Older Kindle kernels and filesystems may only support plain rename.
    // Claim the destination before using it, and only clean up our own file.
    struct stat source{};
    if(lstat(from.c_str(),&source)<0)return -1;
    if(S_ISDIR(source.st_mode)){
        if(mkdir(to.c_str(),0700)<0)return -1;
        if(rename(from.c_str(),to.c_str())==0)return 0;
        const int failure=errno;
        rmdir(to.c_str());
        errno=failure;
        return -1;
    }
    const int fd=open(to.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0)return -1;
    struct stat reserved{},current{};
    const bool identified=fstat(fd,&reserved)==0;
    auto stillReserved=[&]{
        return identified&&lstat(to.c_str(),&current)==0&&
               current.st_dev==reserved.st_dev&&current.st_ino==reserved.st_ino;
    };
    int failure=identified?0:errno;
    if(!failure){
        if(!stillReserved())failure=EEXIST;
        else if(rename(from.c_str(),to.c_str())<0)failure=errno;
    }
    if(failure&&stillReserved())unlink(to.c_str());
    close(fd);
    if(!failure)return 0;
    errno=failure;
    return -1;
}
}
bool moveFolder(const std::string& from,const std::string& to,std::string& error){
    struct stat info{};
    if(lstat(from.c_str(),&info)<0||!S_ISDIR(info.st_mode)){error=kwriter::tr("原文件夹不可用","Source folder unavailable");return false;}
    if(renameExclusive(from,to)==0)return true;
    error=errno==EEXIST||errno==ENOTEMPTY?kwriter::tr("目标已有同名项目","Name already in use"):kwriter::tr("无法移动文件夹","Cannot move folder");
    return false;
}
bool moveDocument(const std::string& from,const std::string& to,std::string& error){
    const std::pair<std::string,std::string> paths[]={
        {hidden(from,".native-backup"),hidden(to,".native-backup")},
        {hidden(from,".native-recovery"),hidden(to,".native-recovery")},
        {hidden(from,".native-state"),hidden(to,".native-state")},
        {from,to}
    };
    bool present[4]={};
    struct stat info{};
    for(int i=0;i<4;++i){
        if(lstat(paths[i].second.c_str(),&info)==0){error=kwriter::tr("目标已有同名文稿或恢复文件","File or recovery data already exists");return false;}
        if(errno!=ENOENT){error=kwriter::tr("无法访问目标文件夹","Destination unavailable");return false;}
        const int result=lstat(paths[i].first.c_str(),&info);
        if(result==0&&S_ISREG(info.st_mode))present[i]=true;
        else if(i==3||result==0||errno!=ENOENT){error=kwriter::tr("无法读取原文稿或恢复文件","Cannot read source or recovery data");return false;}
    }
    for(int i=0;i<4;++i){
        if(!present[i]||renameExclusive(paths[i].first,paths[i].second)==0)continue;
        const int cause=errno;
        error=cause==EEXIST?kwriter::tr("目标已有同名文稿或恢复文件","File or recovery data already exists"):kwriter::tr("无法移动到目标文件夹","Cannot move to destination");
        std::fprintf(stderr,"Document move failed (%d): %s\n",cause,std::strerror(cause));
        while(i>0){
            --i;
            if(present[i]&&renameExclusive(paths[i].second,paths[i].first)<0){
                const int rollbackCause=errno;
                std::fprintf(stderr,"Document move rollback failed (%d): %s\n",rollbackCause,std::strerror(rollbackCause));
                error=kwriter::tr("移动未完成，部分恢复文件留在目标目录","Move incomplete. Check recovery data in destination");
            }
        }
        return false;
    }
    return true;
}
bool createFileExclusive(const std::string& path,const std::string& bytes,std::string& error){
    if(bytes.size()>1024*1024){error="document exceeds 1 MiB";return false;}
    int fd=open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0){error=std::strerror(errno);return false;}
    size_t at=0;
    int failure=0;
    while(at<bytes.size()){
        ssize_t n=::write(fd,bytes.data()+at,bytes.size()-at);
        if(n<0&&errno==EINTR)continue;
        if(n<=0){failure=n<0?errno:EIO;break;}
        at+=size_t(n);
    }
    if(!failure&&fsync(fd))failure=errno;
    if(close(fd)&&!failure)failure=errno;
    if(failure){
        unlink(path.c_str());
        error=std::strerror(failure);
        errno=failure;
        return false;
    }
    error.clear();
    return true;
}
bool atomicFile(const std::string& path,const std::string& bytes,std::string& error) {
    // mkstemp is exclusive and never follows a pre-existing temporary symlink.
    std::string pattern=path+".tmp-XXXXXX";std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);
    int fd=mkstemp(name.data());if(fd<0){error=std::strerror(errno);return false;}
    fchmod(fd,0600);size_t at=0;bool ok=true;
    while(at<bytes.size()){ssize_t n=::write(fd,bytes.data()+at,bytes.size()-at);if(n<0&&errno==EINTR)continue;if(n<=0){ok=false;break;}at+=size_t(n);}
    if(ok&&fsync(fd))ok=false;
    int saved=errno;if(close(fd)&&ok){ok=false;saved=errno;}
    if(ok&&rename(name.data(),path.c_str())){ok=false;saved=errno;}
    if(!ok){unlink(name.data());error=std::strerror(saved);return false;}
    // Some Kindle filesystems reject directory fsync. The file is already
    // published at this point, so keep the successful save state.
    auto slash=path.find_last_of('/');
    auto parent=slash==std::string::npos?".":path.substr(0,slash?slash:1);
    int dir=open(parent.c_str(),O_RDONLY|O_DIRECTORY);
    if(dir>=0){(void)fsync(dir);close(dir);}
    error.clear();return true;
}
DocumentStore::DocumentStore(std::string path):path_(std::move(path)) {
    auto slash=path_.find_last_of('/');const auto basename=path_.substr(slash==std::string::npos?0:slash+1);
    if(basename.empty()||basename.size()>160||basename[0]=='.')throw std::runtime_error("use a non-hidden document name of at most 160 UTF-8 bytes");
    if(!readFile(path_,original_,existed_,error_))throw std::runtime_error("cannot open document: "+error_);
    if(original_.find(char(0))!=std::string::npos||!validUtf8(original_))throw std::runtime_error("document is not valid UTF-8; original preserved");
}
bool DocumentStore::save(const std::string& text) {
    if(!validUtf8(text)||text.size()>1024*1024){error_="invalid UTF-8 or document exceeds 1 MiB";return false;}
    std::string disk;bool exists=false;
    if(!readFile(path_,disk,exists,error_))return false;
    if(exists!=existed_||(exists&&disk!=original_)){error_="document changed outside KWriter; recovery copy retained";return false;}
    if(exists&&disk==text){error_.clear();return true;}
    if(exists&&!atomicFile(hidden(path_,".native-backup"),disk,error_))return false;
    if(!atomicFile(path_,text,error_))return false;
    existed_=true;original_=text;error_.clear();return true;
}
bool DocumentStore::recovery(const std::string& text,const std::optional<std::string>& owned){
    const auto path=hidden(path_,".native-recovery");
    std::string prior;
    bool exists=false;
    if(!readFile(path,prior,exists,error_))return false;
    if(exists&&prior==text)return true;
    if(exists&&(!owned||prior!=*owned)){error_="unrelated recovery exists";return false;}
    if(!atomicFile(path,text,error_))return false;
    return readFile(path,prior,exists,error_)&&exists&&prior==text;
}
std::optional<std::string> DocumentStore::pendingRecovery()const{
    std::string bytes,error;bool exists=false;
    if(!readFile(hidden(path_,".native-recovery"),bytes,exists,error))throw std::runtime_error("cannot inspect recovery: "+error);
    if(exists&&(bytes.find(char(0))!=std::string::npos||!validUtf8(bytes)))throw std::runtime_error("recovery is not UTF-8; preserved");
    if(exists&&bytes!=original_)return bytes;
    return std::nullopt;
}
void DocumentStore::clearRecoveryIfMatches(const std::string& text){
    std::string bytes,error;bool exists=false;
    const auto path=hidden(path_,".native-recovery");
    if(readFile(path,bytes,exists,error)&&exists&&bytes==text)unlink(path.c_str());
}
}
