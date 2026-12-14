// SPDX-License-Identifier: AGPL-3.0-only
#include <cstdio>
#include <cstring>
#include <string>
extern "C" {
int kwrime_deploy(const char*,const char*,char*,size_t);
int kwrime_init(const char*,const char*,char*,size_t);
void* kwrime_create(const char*,char*,size_t);
int kwrime_process(void*,int,int);
int kwrime_snapshot(void*,int,int,char*,size_t);
int kwrime_select(void*,int);
int kwrime_take_commit(void*,char*,size_t);
void kwrime_destroy(void*);
const char* kwrime_version();
}
int main(int argc,char** argv) {
  if(argc==2&&!std::strcmp(argv[1],"--version")){std::puts(kwrime_version());return 0;}
  if(argc<4){std::fprintf(stderr,"Usage: kwrime-tool deploy|probe SHARED USER [SCHEMA INPUT]\n");return 2;}
  char error[4096]{};
  if(!std::strcmp(argv[1],"deploy")) {
    if(!kwrime_deploy(argv[2],argv[3],error,sizeof(error))){std::fprintf(stderr,"%s\n",error);return 1;}
    std::puts("Rime deployment PASS");return 0;
  }
  if(std::strcmp(argv[1],"probe")||argc!=6)return 2;
  if(!kwrime_init(argv[2],argv[3],error,sizeof(error))){std::fprintf(stderr,"%s\n",error);return 1;}
  void* session=kwrime_create(argv[4],error,sizeof(error));
  if(!session){std::fprintf(stderr,"%s\n",error);return 1;}
  for(const unsigned char c:std::string(argv[5]))if(kwrime_process(session,c,0)<0)return 1;
  char state[16384]{};int size=kwrime_snapshot(session,0,5,state,sizeof(state));
  if(size<0||size>=sizeof(state))return 1;
  std::puts(state);kwrime_destroy(session);return 0;
}
