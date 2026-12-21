// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <string>
#include <utility>
namespace kwriter {
class DocumentStore {
public:
    explicit DocumentStore(std::string path);
    const std::string& original()const{return original_;}
    const std::string& path()const{return path_;}
    void setPath(std::string path){path_=std::move(path);}
    bool save(const std::string& text);
    bool recovery(const std::string& text,const std::optional<std::string>& owned);
    std::optional<std::string> pendingRecovery()const;
    void clearRecoveryIfMatches(const std::string& text);
    const std::string& error()const{return error_;}
private:std::string path_,original_,error_;bool existed_=false;
};
bool createFileExclusive(const std::string& path,const std::string& bytes,std::string& error);
bool atomicFile(const std::string& path,const std::string& bytes,std::string& error);
bool moveFolder(const std::string& from,const std::string& to,std::string& error);
bool moveDocument(const std::string& from,const std::string& to,std::string& error);
}
