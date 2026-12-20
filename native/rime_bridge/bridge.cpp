// SPDX-License-Identifier: AGPL-3.0-only
// The only compiler-specific Rime structures stay inside this translation unit.
#include <rime_api.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <string>

namespace {
RimeApi* api = nullptr;
bool initialized = false;
std::string shared_dir, user_dir, build_dir, staging_dir;
struct Session { RimeSessionId id; std::string pending; };
std::set<Session*> sessions;
void message(char* out, size_t cap, const std::string& text) {
  if (out && cap) { const auto n=std::min(cap-1,text.size()); std::memcpy(out,text.data(),n);out[n]=0; }
}
Session* valid(void* h) {
  auto* s=static_cast<Session*>(h);
  if (!s || !sessions.count(s)) throw std::runtime_error("invalid Rime session");
  return s;
}
int copy(const std::string& text,char* out,size_t cap) {
  if (text.size()>1024*1024) return -1;
  if (out && cap>text.size()) { std::memcpy(out,text.data(),text.size());out[text.size()]=0; }
  return static_cast<int>(text.size());
}
std::string quote(const char* value) {
  std::string s="\"";
  for (const unsigned char c:std::string(value?value:"")) {
    if(c=='"'||c=='\\') {s+='\\';s+=c;}
    else if(c<32) {const char* hex="0123456789abcdef";s+="\\u00";s+=hex[c>>4];s+=hex[c&15];}
    else s+=c;
  }
  return s+'"';
}
void initialize(const char* shared,const char* user,bool deploying=false) {
  if(!shared||!user||!*shared||!*user)throw std::runtime_error("Rime directories required");
  if(initialized) {
    if(shared_dir==shared && user_dir==user)return;
    if(!sessions.empty())throw std::runtime_error("another Rime user directory is active");
    api->finalize();initialized=false;
  }
  shared_dir=shared;user_dir=user;build_dir=shared_dir+"/build";
  // A legacy user build must not shadow the dictionary from a newer install.
  // The deploy tool still writes generated assets to the user's build directory.
  const bool bundled=!deploying&&std::filesystem::is_regular_file(build_dir+"/default.yaml");
  staging_dir=bundled?build_dir:user_dir+"/build";
  std::filesystem::create_directories(user_dir);
  if(!bundled)std::filesystem::create_directories(staging_dir);
  api=rime_get_api();
  if(!api||!RIME_API_AVAILABLE(api,candidate_list_from_index))throw std::runtime_error("Rime API too old");
  RIME_STRUCT(RimeTraits,traits);
  traits.shared_data_dir=shared_dir.c_str();traits.user_data_dir=user_dir.c_str();
  traits.prebuilt_data_dir=build_dir.c_str();traits.staging_dir=staging_dir.c_str();
  traits.distribution_name="KindleWriter";traits.distribution_code_name="kindlewriter";
  traits.distribution_version="rime-experiment-1";traits.app_name="rime.kindlewriter";
  traits.min_log_level=3;traits.log_dir="";
  api->setup(&traits);api->initialize(&traits);initialized=true;
}
}
extern "C" {
int kwrime_init(const char* shared,const char* user,char* error,size_t cap) {
  try {initialize(shared,user);return 1;}catch(const std::exception& e){message(error,cap,e.what());return 0;}
}
void* kwrime_create(const char* schema,char* error,size_t cap) {
  try {
    if(!initialized||!schema)throw std::runtime_error("Rime not initialized");
    const auto id=api->create_session();
    if(!id)throw std::runtime_error("cannot create Rime session");
    if(!api->select_schema(id,schema)) {api->destroy_session(id);throw std::runtime_error("Rime schema not deployed");}
    auto* s=new Session{id,{}};sessions.insert(s);api->set_option(id,"ascii_mode",False);return s;
  }catch(const std::exception& e){message(error,cap,e.what());
    if(initialized&&sessions.empty()){api->finalize();initialized=false;}
    return nullptr;}
}
int kwrime_process(void* handle,int key,int mods) {
  try {auto* s=valid(handle);return api->process_key(s->id,key,mods)?1:0;}catch(...){return -1;}
}
int kwrime_select(void* handle,int index) {
  try {auto* s=valid(handle);if(index<0||index>4096)return 0;return api->select_candidate(s->id,index)?1:0;}catch(...){return -1;}
}
void kwrime_clear(void* handle) {
  try {auto* s=valid(handle);api->clear_composition(s->id);s->pending.clear();
    RIME_STRUCT(RimeCommit,c);if(api->get_commit(s->id,&c))api->free_commit(&c);
  }catch(...){}
}
int kwrime_schema(void* handle,const char* schema) {
  try {auto* s=valid(handle);return schema&&api->select_schema(s->id,schema)?1:0;}catch(...){return 0;}
}
int kwrime_take_commit(void* handle,char* out,size_t cap) {
  try {
    auto* s=valid(handle);
    if(s->pending.empty()) {RIME_STRUCT(RimeCommit,c);
      if(api->get_commit(s->id,&c)){s->pending=c.text?c.text:"";api->free_commit(&c);}}
    int size=copy(s->pending,out,cap);
    if(size>=0&&cap>static_cast<size_t>(size))s->pending.clear();
    return size;
  }catch(...){return -1;}
}
int kwrime_snapshot(void* handle,int offset,int limit,char* out,size_t cap) {
  try {
    auto* s=valid(handle);if(offset<0||offset>4096||limit<1||limit>64)return -1;
    std::string raw=api->get_input(s->id)?api->get_input(s->id):"",preedit;
    int cursor=0; RIME_STRUCT(RimeContext,ctx);
    if(api->get_context(s->id,&ctx)) {cursor=ctx.composition.cursor_pos;preedit=ctx.composition.preedit?ctx.composition.preedit:"";api->free_context(&ctx);}
    std::string json="{\"cursor\":"+std::to_string(cursor)+",\"raw\":"+quote(raw.c_str())+",\"preedit\":"+quote(preedit.c_str())+",\"candidates\":[";
    bool more=false;RimeCandidateListIterator it{};
    if(api->candidate_list_from_index(s->id,&it,offset)) {
      int count=0;
      while(api->candidate_list_next(&it)) {if(offset+count>4096)break;
        if(count==limit){more=true;break;}
        if(count++)json+=',';json+=quote(it.candidate.text);}
      api->candidate_list_end(&it);
    }
    json+="],\"has_more\":"+std::string(more?"true":"false")+",\"composing\":"+(raw.empty()?"false":"true")+"}";
    return copy(json,out,cap);
  }catch(...){return -1;}
}
int kwrime_sync() {
  try {if(!initialized)return 0;api->deployer_initialize(nullptr);
    const bool ok=api->sync_user_data();api->join_maintenance_thread();return ok?1:0;
  }catch(...){return 0;}
}
void kwrime_destroy(void* handle) {
  try {auto* s=valid(handle);api->destroy_session(s->id);sessions.erase(s);delete s;
    if(sessions.empty()){api->finalize();initialized=false;}
  }catch(...){}
}
int kwrime_deploy(const char* shared,const char* user,char* error,size_t cap) {
  try {if(!sessions.empty())throw std::runtime_error("close Rime sessions before deployment");
    initialize(shared,user,true);
    api->deployer_initialize(nullptr);
    const bool ok=api->deploy();api->finalize();initialized=false;
    if(!ok)throw std::runtime_error("Rime deployment failed");return 1;
  }catch(const std::exception& e){message(error,cap,e.what());return 0;}
}
const char* kwrime_version() {return rime_get_api()->get_version();}
}
