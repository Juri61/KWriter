/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "fbink_backend.h"
#include "fbink_rotation.h"
#include "fbink.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
enum { KW_FALLBACK_FONTS = 4 };
struct kw_fbink { int fd; unsigned width, height; uint8_t startup_rotation, software; FBInkConfig cfg; FBInkOTConfig ot, body, alternate, fallback[KW_FALLBACK_FONTS]; unsigned fallback_count; bool use_body, can_submit; kw_fbink_stats stats;
 kw_fbink_timing timing;
 bool binary;
 unsigned stride;
 uint32_t marker;
 FBInkRect pending; };
static kw_fbink *active;
int kw_internal_fbink_advance(const FBInkOTConfig *, unsigned);
int kw_internal_fbink_has_glyph(const FBInkOTConfig *, unsigned);
void kw_internal_fbink_reset_glyphs(void);
void kw_internal_fbink_keep_loaded_font(void);
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec*1000000000ULL+t.tv_nsec; }
int kw_internal_fbink_oriented_text(int fd,const FBInkOTConfig*,const FBInkOTConfig*,unsigned,unsigned,unsigned,unsigned,int,int,unsigned,unsigned,const char*,uint8_t,uint8_t,int);
static unsigned logical_width(const kw_fbink *c){return c->software%2?c->height:c->width;}
static unsigned logical_height(const kw_fbink *c){return c->software%2?c->width:c->height;}
static int rect(kw_fbink *c, int x, int y, unsigned w, unsigned h, FBInkRect *r) {
 if (!c || x < 0 || y < 0 || !w || !h || (unsigned)x >= logical_width(c) || (unsigned)y >= logical_height(c) || w > logical_width(c)-(unsigned)x || h > logical_height(c)-(unsigned)y) return -EINVAL;
 const kw_rotation_rect mapped=kw_to_framebuffer(c->width,c->height,c->software,
                                                 (kw_rotation_rect){(unsigned)x,(unsigned)y,w,h});
 *r=(FBInkRect){.left=mapped.x,.top=mapped.y,.width=mapped.width,.height=mapped.height};
 return 0;
}
#include "kindle_models.h"
int kw_fbink_check_display(char *report,size_t capacity) {
 const int fd=fbink_open();
 if(fd<0){snprintf(report,capacity,"Framebuffer open: %s",strerror(-fd));return fd;}
 FBInkConfig config={.no_refresh=true,.no_viewport=true,.is_quiet=true};
 const int rc=fbink_init(fd,&config);
 if(rc<0){
  snprintf(report,capacity,"Framebuffer initialization: %s",strerror(-rc));
  fbink_close(fd);
  return rc;
 }
 FBInkState state={0};
 fbink_get_state(&config,&state);
 fbink_close(fd);
 const char *target=kw_model(state.device_codename,state.is_mtk);
 snprintf(report,capacity,"Display: %s (%s), %ux%u, %u bpp, stride %u, rotation %u",
          target?target:"outside the test batch",state.device_codename,
          state.screen_width,state.screen_height,state.bpp,state.scanline_stride,state.current_rota);
 if(!target)return -ENOTSUP;
 if(state.screen_width<320||state.screen_height<320||state.current_rota>3)return -ERANGE;
 if(state.bpp!=8&&state.bpp!=16&&state.bpp!=24&&state.bpp!=32)return -ENOTSUP;
 if(state.scanline_stride<state.screen_width*(state.bpp/8u))return -ERANGE;
 return 0;
}
kw_fbink *kw_fbink_open(const char *path, unsigned px, char *error, size_t capacity) {
 int rc=-EINVAL; kw_fbink *c=NULL;
 if (active) { rc=-EBUSY; goto fail; }
 if (!path || !*path || !px || px>512) goto fail;
 c=calloc(1,sizeof(*c)); if (!c) {rc=-ENOMEM;goto fail;} c->fd=-1;
 c->cfg.no_refresh=true; c->cfg.no_viewport=true; c->cfg.is_quiet=true;
 c->fd=fbink_open(); if(c->fd<0) {rc=c->fd;goto fail;}
 rc=fbink_init(c->fd,&c->cfg); if(rc<0)goto fail;
 FBInkState state={0};fbink_get_state(&c->cfg,&state);c->width=state.screen_width;c->height=state.screen_height;
 c->startup_rotation=state.current_rota;
 c->can_submit=state.can_wait_for_submission;
 c->stride=state.scanline_stride;
 c->binary=state.bpp==8&&c->stride>=c->width&&state.is_mtk;
 if(!c->width || !c->height || c->width>32767 || c->height>32767){rc=-ERANGE;goto fail;}
 c->ot.size_px=px; rc=fbink_add_ot_font_v2(path,FNT_REGULAR,&c->ot);if(rc<0)goto fail;
 if(!kw_internal_fbink_has_glyph(&c->ot,0x4e2d) || !kw_internal_fbink_has_glyph(&c->ot,0x8d3a)){rc=-ENOTSUP;goto fail;}
 active=c;return c;
fail:
 if(error && capacity)snprintf(error,capacity,"FBInk: %s",strerror(-rc));
 if(c){if(c->ot.font)fbink_free_ot_fonts_v2(&c->ot);if(c->fd>=0)fbink_close(c->fd);free(c);}return NULL;
}
static int set_body_face(kw_fbink *c,FBInkOTConfig *slot,const char *path){
 FBInkOTConfig next={0};next.size_px=c->body.size_px;
 if(*path){
  int rc=fbink_add_ot_font_v2(path,FNT_REGULAR,&next);
  if(rc<0){if(next.font)fbink_free_ot_fonts_v2(&next);kw_internal_fbink_keep_loaded_font();return rc;}
 }
 kw_internal_fbink_reset_glyphs();
 if(slot->font)fbink_free_ot_fonts_v2(slot);
 *slot=next;
 kw_internal_fbink_keep_loaded_font();
 return 0;
}
int kw_fbink_set_font(kw_fbink *c,const char *path){
 return c&&path?set_body_face(c,&c->body,path):-EINVAL;
}
int kw_fbink_set_alternate(kw_fbink *c,const char *path){
 return c&&path?set_body_face(c,&c->alternate,path):-EINVAL;
}
int kw_fbink_add_fallback_font(kw_fbink *c,const char *path){
 if(!c||!path||!*path||c->fallback_count>=KW_FALLBACK_FONTS)return -EINVAL;
 FBInkOTConfig next={0};
 const int rc=fbink_add_ot_font_v2(path,FNT_REGULAR,&next);
 kw_internal_fbink_keep_loaded_font();
 if(rc<0){if(next.font)fbink_free_ot_fonts_v2(&next);return rc;}
 c->fallback[c->fallback_count++]=next;
 return 0;
}
void kw_fbink_set_interface_size(kw_fbink *c,unsigned px){
 if(c&&px)c->ot.size_px=px;
}
int kw_fbink_set_font_size(kw_fbink *c,unsigned px){
 if(!c||!px||px>512)return -EINVAL;
 c->body.size_px=px;
 return 0;
}
static void submit_barrier(kw_fbink *c,uint32_t marker){
 uint64_t start=now_ns();
 if(fbink_wait_for_submission(c->fd,marker)<0){
  c->can_submit=false;
  c->timing.wait_errors++;
  fbink_wait_for_complete(c->fd,marker);
 }
 uint64_t ns=now_ns()-start,us=ns/1000;
 c->stats.wait_ns+=ns;
 c->stats.refresh_ns+=ns;
 unsigned bin=0;
 while(bin<31&&(1ULL<<bin)<us)++bin;
 c->timing.waits[bin]++;
 if(us>c->timing.maximum_us)c->timing.maximum_us=us;
 c->timing.over100+=us>100000;
 c->timing.over200+=us>200000;
}
// One outstanding marker. Unrelated painting may overlap its submission.
// Drain before reusing the pixels or replacing FBInk's last marker.
static void drain(kw_fbink *c,const FBInkRect *r){
 if(!c->marker)return;
 FBInkRect p=c->pending;
 if(r&&(r->left>=p.left+p.width||r->top>=p.top+p.height||
        p.left>=r->left+r->width||p.top>=r->top+r->height))return;
 submit_barrier(c,c->marker);
 c->marker=0;
}
int kw_fbink_rotate(kw_fbink *c,unsigned canonical){
 if(!c||canonical>3)return -EINVAL;
 drain(c,NULL);
 // Some MediaTek Kindles can accept a mode switch while scanning out with an
 // incompatible stride. Keep the working startup mapping throughout.
 c->software=(canonical+4-c->startup_rotation)%4;
 fprintf(stderr,"KWriter rotation: native=%u software=%u framebuffer=%ux%u\n",
         c->startup_rotation,c->software,c->width,c->height);
 return 0;
}
void kw_fbink_close(kw_fbink *c){if(!c)return;
 drain(c,NULL);
kw_internal_fbink_reset_glyphs();
 for(unsigned i=0;i<c->fallback_count;++i)fbink_free_ot_fonts_v2(&c->fallback[i]);
 if(c->alternate.font)fbink_free_ot_fonts_v2(&c->alternate);
 if(c->body.font)fbink_free_ot_fonts_v2(&c->body);fbink_free_ot_fonts_v2(&c->ot);fbink_close(c->fd);if(active==c)active=NULL;free(c);}
unsigned kw_fbink_width(const kw_fbink *c){return c?logical_width(c):0;}
unsigned kw_fbink_height(const kw_fbink *c){return c?logical_height(c):0;}
void kw_fbink_use_body_font(kw_fbink *c, int body){
 if(c)c->use_body=body!=0;
}
static FBInkOTConfig selected_font(const kw_fbink *c){
 FBInkOTConfig selected=c->use_body&&c->body.font?c->body:c->ot;
 if(c->use_body)selected.size_px=c->body.size_px;
 return selected;
}
static FBInkOTConfig glyph_font(kw_fbink *c,uint32_t cp){
 FBInkOTConfig ot=selected_font(c);
 if(c->use_body&&!kw_internal_fbink_has_glyph(&ot,cp)){
  if(c->alternate.font&&kw_internal_fbink_has_glyph(&c->alternate,cp))ot.font=c->alternate.font;
  else if(ot.font!=c->ot.font&&kw_internal_fbink_has_glyph(&c->ot,cp))ot.font=c->ot.font;
  else for(unsigned i=0;i<c->fallback_count;++i){
   if(!kw_internal_fbink_has_glyph(&c->fallback[i],cp))continue;
   ot.font=c->fallback[i].font;
   break;
  }
 }
 return ot;
}
int kw_fbink_advance(kw_fbink *c,uint32_t cp){
 if(!c)return -EINVAL;
 FBInkOTConfig ot=glyph_font(c,cp);
 return kw_internal_fbink_advance(&ot,cp);
}
int kw_internal_fbink_ink_edge(const FBInkOTConfig *,unsigned,int);
int kw_fbink_ink_edge(kw_fbink *c,uint32_t cp,int right){
 if(!c)return -EINVAL;
 FBInkOTConfig ot=glyph_font(c,cp);
 return kw_internal_fbink_ink_edge(&ot,cp,right);
}
int kw_fbink_measure(kw_fbink *c,const char *s,unsigned *w,unsigned *h){
 if(!c||!s||!w||!h)return -EINVAL;if(!*s){*w=*h=0;return 0;}
 FBInkOTConfig ot=selected_font(c);ot.compute_only=true;ot.margins.left=0;ot.margins.top=0;ot.margins.right=0;ot.margins.bottom=0;
 FBInkOTFit fit={0};int rc=fbink_print_ot(c->fd,s,&ot,&c->cfg,&fit);if(rc<0)return rc;
 *w=fit.bbox.width;*h=fit.bbox.height;return fit.computed_lines>1 || fit.truncated?-E2BIG:0;
}
static int draw_text(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,uint8_t bg,int style){
 FBInkRect r;
 if(rect(c,x,y,w,h,&r)<0||!s)return -EINVAL;
 if(!*s)return 0;
 drain(c,&r);
 FBInkOTConfig ot=selected_font(c);
 if(c->use_body){
  FBInkOTConfig fallback[KW_FALLBACK_FONTS+2];
  unsigned count=0;
  if(c->alternate.font)fallback[count++]=c->alternate;
  if(ot.font!=c->ot.font)fallback[count++]=c->ot;
  for(unsigned i=0;i<c->fallback_count;++i)fallback[count++]=c->fallback[i];
  return kw_internal_fbink_oriented_text(c->fd,&ot,fallback,count,c->width,c->height,c->software,x,y,w,h,s,fg,bg,style);
 }
 if(c->software||style)
  return kw_internal_fbink_oriented_text(c->fd,&ot,NULL,0,c->width,c->height,c->software,x,y,w,h,s,fg,bg,style);
 ot.margins.left=x;ot.margins.top=y;
 ot.margins.right=c->width-x-w;ot.margins.bottom=c->height-y-h;
 FBInkConfig cfg=c->cfg;
 cfg.fg_color=(fg+8)/17;cfg.bg_color=15-(bg+8)/17;
 // The scene already painted the solid background.
 cfg.is_bgless=fg>bg;
 int rc=fbink_update_pen_colors(&cfg);
 if(rc<0)return rc;

 // A text box is a single visual row. Ink overhang and vertical metrics
 // can make a row rejected by FBInk even when its nominal advances fit.
 // Retry inside the original bounds at a slightly smaller font size.
 const unsigned original=ot.size_px;
 for(unsigned attempt=0;attempt<3;++attempt){
  ot.size_px=attempt==0?original:attempt==1?original*9/10:original*3/4;
  ot.no_truncation=attempt<2;
  FBInkOTFit fit={0};
  rc=fbink_print_ot(c->fd,s,&ot,&cfg,&fit);
  if(rc>=0)return 0;
  if(rc!=-ENOSPC&&rc!=-EXIT_FAILURE)return rc;
  if(fit.rendered_lines>0)return rc;
 }
 return rc;
}
int kw_fbink_text(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,uint8_t bg){
 return draw_text(c,x,y,w,h,s,fg,bg,0);
}
int kw_fbink_bold(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,uint8_t bg){
 return draw_text(c,x,y,w,h,s,fg,bg,1);
}
int kw_fbink_key_text(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,unsigned px,int corner){
 FBInkRect r;
 if(rect(c,x,y,w,h,&r)<0||!s||!px)return -EINVAL;
 drain(c,&r);
 FBInkOTConfig ot=c->ot;
 ot.size_px=px;
 return kw_internal_fbink_oriented_text(c->fd,&ot,NULL,0,c->width,c->height,c->software,x,y,w,h,s,fg,255,corner?16:8);
}
int kw_fbink_text_run(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,uint8_t bg,int bold,int italic){
 return draw_text(c,x,y,w,h,s,fg,bg,4|(italic?2:0)|(bold?1:0));
}
unsigned kw_fbink_touch_rotation(kw_fbink *c){
 return c?(c->startup_rotation+c->software)%4:0;
}
int kw_fbink_fill(kw_fbink *c,int x,int y,unsigned w,unsigned h,uint8_t gray){FBInkRect r;int rc=rect(c,x,y,w,h,&r);if(rc<0)return rc;drain(c,&r);return fbink_fill_rect_gray(c->fd,&c->cfg,&r,false,gray);}
int kw_fbink_refresh(kw_fbink *c,int x,int y,unsigned w,unsigned h,int mode,int wait){
 FBInkRect r;int rc=rect(c,x,y,w,h,&r);if(rc<0 || mode<0 || mode>KW_FBINK_SOFT_GRAY)return -EINVAL;
 drain(c,NULL);
 // DU is restricted to the opaque candidate interior on known MTK 8-bit layouts.
 if(mode==KW_FBINK_DU){
  size_t len=0;
  uint8_t *base=c->binary?fbink_get_fb_pointer(c->fd,&len):NULL;
  if(!base||len/c->stride<c->height){
   c->binary=false;mode=KW_FBINK_GC16;c->timing.fallback++;
  }else{
   for(unsigned j=0;j<r.height;++j){
    uint8_t *row=base+(r.top+j)*c->stride+r.left;
    for(unsigned i=0;i<r.width;++i)row[i]=row[i]<160?0:255;
   }
  }
 }
 FBInkConfig cfg=c->cfg;cfg.no_refresh=false;
 uint64_t start=now_ns();
 for(;;){
  cfg.wfm_mode=mode==KW_FBINK_SOFT_GRAY?WFM_GL16:mode>=KW_FBINK_GC16?WFM_GC16:mode==KW_FBINK_DU?WFM_DU:WFM_AUTO;
  cfg.is_flashing=mode==KW_FBINK_CLEAN;
  uint64_t before=now_ns();
  rc=fbink_refresh_rect(c->fd,&r,&cfg);
  c->timing.wave_ns[mode]+=now_ns()-before;
  if(rc>=0){c->timing.wave_count[mode]++;break;}
  if(mode!=KW_FBINK_SOFT_GRAY&&mode!=KW_FBINK_DU)return rc;
  if(mode==KW_FBINK_DU)c->binary=false;
  mode=KW_FBINK_GC16;c->timing.fallback++;
 }
 c->stats.updates++;c->stats.pixels+=(uint64_t)w*h;
 if(wait==KW_FBINK_DEFER&&c->can_submit&&fbink_get_last_marker()){
  c->marker=fbink_get_last_marker();c->pending=r;c->timing.deferred++;
 }else if(wait==KW_FBINK_WAIT_SUBMISSION||wait==KW_FBINK_DEFER){
  if(c->can_submit){c->stats.refresh_ns+=now_ns()-start;submit_barrier(c,LAST_MARKER);return rc;}
 }else if(wait)rc=fbink_wait_for_complete(c->fd,LAST_MARKER);
 c->stats.refresh_ns+=now_ns()-start;return rc;
}
int kw_fbink_wait(kw_fbink *c){if(!c)return -EINVAL;drain(c,NULL);return fbink_wait_for_complete(c->fd,LAST_MARKER);}
void kw_fbink_take_timing(kw_fbink *c,kw_fbink_timing *out){
 *out=c?c->timing:(kw_fbink_timing){0};
 if(c)c->timing=(kw_fbink_timing){0};
}
void kw_fbink_get_stats(const kw_fbink *c,kw_fbink_stats *out){if(out)*out=c?c->stats:(kw_fbink_stats){0};}
