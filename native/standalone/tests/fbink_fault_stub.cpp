// SPDX-License-Identifier: GPL-3.0-or-later
#include "../fbink_backend.h"
#include <cerrno>
#include <cstdio>
#include <cstring>

struct kw_fbink { bool failRefresh=false, inject=true; };
kw_fbink* kw_fbink_open(const char*,unsigned,char*,size_t){return new kw_fbink;}
void kw_fbink_close(kw_fbink* state){delete state;}
int kw_fbink_check_display(char*,size_t){return 0;}
unsigned kw_fbink_width(const kw_fbink*){return 1072;}
unsigned kw_fbink_height(const kw_fbink*){return 1448;}
int kw_fbink_rotate(kw_fbink*,unsigned){return 0;}
void kw_fbink_set_interface_size(kw_fbink*,unsigned){}
int kw_fbink_set_font_size(kw_fbink*,unsigned){return 0;}
int kw_fbink_advance(kw_fbink*,uint32_t cp){return cp<128?21:42;}
int kw_fbink_ink_edge(kw_fbink*,uint32_t,int right){return right?12:3;}
int kw_fbink_fill(kw_fbink*,int,int,unsigned,unsigned,uint8_t){return 0;}
int kw_fbink_text(kw_fbink* state,int,int,unsigned,unsigned,const char* text,uint8_t,uint8_t){
    if(state->inject&&std::strcmp(text,"84%")==0){
        state->inject=false;
        state->failRefresh=true;
        return -ENOSPC;
    }
    return 0;
}
int kw_fbink_refresh(kw_fbink* state,int,int,unsigned width,unsigned height,int mode,int wait){
    if(width<2||height<2)__builtin_trap();
    std::fprintf(stderr,"Wave %d wait %d\n",mode,wait);
    if(wait>=KW_FBINK_WAIT_SUBMISSION)std::fprintf(stderr,"Popup refresh %u %u\n",width,height);
    if(state->failRefresh&&mode!=KW_FBINK_CLEAN){
        state->failRefresh=false;
        return -EINVAL;
    }
    return 0;
}

unsigned kw_fbink_touch_rotation(kw_fbink*){return 0;}
int kw_fbink_bold(kw_fbink* c,int x,int y,unsigned w,unsigned h,const char* text,uint8_t fg,uint8_t bg){
    return kw_fbink_text(c,x,y,w,h,text,fg,bg);
}

int kw_fbink_key_text(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,unsigned,int){return kw_fbink_text(c,x,y,w,h,s,fg,255);}
int kw_fbink_text_run(kw_fbink* c,int x,int y,unsigned w,unsigned h,const char* text,uint8_t fg,uint8_t bg,int,int){
    return kw_fbink_text(c,x,y,w,h,text,fg,bg);
}

int kw_fbink_add_fallback_font(kw_fbink*,const char*){return 0;}
void kw_fbink_use_body_font(kw_fbink*,int){}
int kw_fbink_set_font(kw_fbink*,const char*){return 0;}
int kw_fbink_set_alternate(kw_fbink*,const char*){return 0;}

void kw_fbink_get_stats(const kw_fbink*,kw_fbink_stats* out){*out={};}

void kw_fbink_take_timing(kw_fbink*,kw_fbink_timing* out){*out={};}
