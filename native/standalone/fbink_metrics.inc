/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compiled inside the pinned FBInk translation unit to reuse its loaded font. */
#include "fbink_rotation.h"
#include <limits.h>
void kw_internal_fbink_keep_loaded_font(void)
{
    /* FBInk clears its global initialization flag when an alternate font
     * cannot be read. The previous local font and line-break tables remain. */
    otInit=true;
}
int kw_internal_fbink_advance(const FBInkOTConfig *cfg, unsigned cp)
{
    const FBInkOTFonts *fonts = cfg->font;
    const stbtt_fontinfo *font = fonts->otRegular;
    int advance, bearing;
    stbtt_GetCodepointHMetrics(font, (int)cp, &advance, &bearing);
    return iroundf(stbtt_ScaleForPixelHeight(font, (float)cfg->size_px) * (float)advance);
}

int kw_internal_fbink_ink_edge(const FBInkOTConfig *cfg,unsigned cp,int right)
{
    const FBInkOTFonts *fonts=cfg->font;
    const stbtt_fontinfo *font=fonts->otRegular;
    const float scale=stbtt_ScaleForPixelHeight(font,(float)cfg->size_px);
    int left,end;
    stbtt_GetCodepointBitmapBox(font,(int)cp,scale,scale,&left,NULL,&end,NULL);
    return right?end:left;
}

int kw_internal_fbink_has_glyph(const FBInkOTConfig *cfg, unsigned cp)
{
    const FBInkOTFonts *fonts = cfg->font;
    return stbtt_FindGlyphIndex(fonts->otRegular, (int)cp) != 0;
}

/* Glyph masks are cached by font pointer, size and glyph. The process serves a
 * single display and is single-threaded. No screen-sized buffer is required. */
typedef struct {
    const stbtt_fontinfo *font;
    unsigned size;
    int glyph, width, height, left, top;
    unsigned char *mask;
    bool used;
} KWGlyph;
static KWGlyph kw_glyphs[256];

void kw_internal_fbink_reset_glyphs(void)
{
    for(size_t i=0;i<256;++i){free(kw_glyphs[i].mask);kw_glyphs[i]=(KWGlyph){0};}
}
int kw_internal_fbink_oriented_text(int fd,const FBInkOTConfig *cfg,const FBInkOTConfig *fallback,unsigned fallback_count,
                                    unsigned physical_w,unsigned physical_h,
                                    unsigned rotation,int x,int y,unsigned w,unsigned h,
                                    const char *text,uint8_t fg,uint8_t bg,int style)
{
    if(!u8_isvalid2(text))return -EILSEQ;
    if(!isFbMapped&&memmap_fb(fd)!=EXIT_SUCCESS)return -EIO;
    const FBInkOTFonts *fonts=cfg->font;
    const stbtt_fontinfo *font=fonts->otRegular;
    const float scale=stbtt_ScaleForPixelHeight(font,(float)cfg->size_px);
    int asc,desc,gap;
    stbtt_GetFontVMetrics(font,&asc,&desc,&gap);
    int baseline=iceilf(scale*(float)asc);
    FBInkPixel levels[256];
    bool packed[256]={0};
    const bool bold=(style&1)!=0,italic=(style&2)!=0;
    int pen=0;
    // Key legends use ink bounds, independent of font ascender padding.
    if((style&24)&&*text){
        int left=INT_MAX,right=INT_MIN,top=INT_MAX,bottom=INT_MIN,advance=0;
        for(size_t at=0;text[at];){
            const int cp=(int)u8_nextchar2(text,&at);
            int l,t,r,b;
            stbtt_GetCodepointBitmapBox(font,cp,scale,scale,&l,&t,&r,&b);
            if(advance+l<left)left=advance+l;
            if(advance+r>right)right=advance+r;
            if(t<top)top=t;
            if(b>bottom)bottom=b;
            advance+=kw_internal_fbink_advance(cfg,(unsigned)cp);
        }
        // Align the x-height of lowercase keys, including ascenders and tails.
        if(text[0]>='a'&&text[0]<='z'&&!text[1]){
            int t,b;
            stbtt_GetCodepointBitmapBox(font,'x',scale,scale,NULL,&t,NULL,&b);
            baseline=((int)h-t-b)/2;
        }else baseline=(style&16)?(int)h-bottom:((int)h-top-bottom)/2;
        pen=(style&16)?(int)w-right:((int)w-left-right)/2;
        if(right-left>(int)w||bottom-top>(int)h){
            FBInkOTConfig smaller=*cfg;
            if(smaller.size_px<=8)return -ENOSPC;
            smaller.size_px-=1;
            return kw_internal_fbink_oriented_text(fd,&smaller,fallback,fallback_count,physical_w,physical_h,
                                                   rotation,x,y,w,h,text,fg,bg,style);
        }
    }
    for(size_t at=0;text[at]&&pen<(int)w;){
        const int cp=(int)u8_nextchar2(text,&at);
        FBInkOTConfig face=*cfg;
        const stbtt_fontinfo *glyph_font=font;
        int glyph=stbtt_FindGlyphIndex(font,cp);
        for(unsigned i=0;!glyph&&i<fallback_count;++i){
            const FBInkOTFonts *other=fallback[i].font;
            glyph=stbtt_FindGlyphIndex(other->otRegular,cp);
            if(glyph){glyph_font=other->otRegular;face.font=fallback[i].font;}
        }
        const unsigned bucket=((unsigned)glyph*31u+cfg->size_px+(unsigned)((uintptr_t)glyph_font>>4))%256u;
        KWGlyph *g=&kw_glyphs[bucket];
        if(!g->used||g->font!=glyph_font||g->size!=cfg->size_px||g->glyph!=glyph){
            free(g->mask);
            const float glyph_scale=stbtt_ScaleForPixelHeight(glyph_font,(float)cfg->size_px);
            *g=(KWGlyph){.font=glyph_font,.size=cfg->size_px,.glyph=glyph,.used=true};
            g->mask=stbtt_GetGlyphBitmap(glyph_font,glyph_scale,glyph_scale,glyph,&g->width,&g->height,&g->left,&g->top);
        }
        if(g->mask)for(int row=0;row<g->height;++row){
            const int dy=baseline+g->top+row;
            if(dy<0||dy>=(int)h)continue;
            const int slant=italic?(baseline-dy)/5:0;
            const unsigned char *mask=g->mask+row*g->width;
            for(int col=0;col<g->width+(bold?1:0);++col){
                const int dx=pen+g->left+col+slant;
                if(dx<0||dx>=(int)w)continue;
                unsigned alpha=col<g->width?mask[col]:0;
                if(bold&&col>0&&mask[col-1]>alpha)alpha=mask[col-1];
                if(!alpha)continue;
                const uint8_t gray=(uint8_t)((alpha*fg+(255-alpha)*bg+127)/255);
                if(!packed[gray]){
                    if(fbink_pack_pixel_gray(gray,&levels[gray].p)<0)return -EIO;
                    packed[gray]=true;
                }
                const unsigned lx=(unsigned)(x+dx),ly=(unsigned)(y+dy);
                const kw_rotation_rect mapped=kw_to_framebuffer(physical_w,physical_h,rotation,
                                                                (kw_rotation_rect){lx,ly,1,1});
                const FBInkCoordinates coords={.x=mapped.x,.y=mapped.y};
                put_pixel(coords,&levels[gray],true);
            }
        }
        pen+=kw_internal_fbink_advance(&face,(unsigned)cp);
    }
    return 0;
}
