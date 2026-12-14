/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compiled inside the pinned FBInk translation unit to reuse its loaded font. */
#include "fbink_rotation.h"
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

int kw_internal_fbink_has_glyph(const FBInkOTConfig *cfg, unsigned cp)
{
    const FBInkOTFonts *fonts = cfg->font;
    return stbtt_FindGlyphIndex(fonts->otRegular, (int)cp) != 0;
}

/* Glyph masks are cached by font pointer, size and glyph. The process serves a
 * single font and is single-threaded. No screen-sized buffer is required. */
typedef struct {
    int glyph, width, height, left, top;
    unsigned char *mask;
    bool used;
} KWGlyph;
static KWGlyph kw_glyphs[256];
static const stbtt_fontinfo *kw_mask_font;
static unsigned kw_mask_size;

void kw_internal_fbink_reset_glyphs(void)
{
    for(size_t i=0;i<256;++i){free(kw_glyphs[i].mask);kw_glyphs[i]=(KWGlyph){0};}
    kw_mask_font=NULL;kw_mask_size=0;
}
int kw_internal_fbink_oriented_text(int fd,const FBInkOTConfig *cfg,unsigned physical_w,unsigned physical_h,
                                    unsigned rotation,int x,int y,unsigned w,unsigned h,
                                    const char *text,uint8_t fg,uint8_t bg,int style)
{
    if(!u8_isvalid2(text))return -EILSEQ;
    if(!isFbMapped&&memmap_fb(fd)!=EXIT_SUCCESS)return -EIO;
    const FBInkOTFonts *fonts=cfg->font;
    const stbtt_fontinfo *font=fonts->otRegular;
    if(kw_mask_font!=font||kw_mask_size!=cfg->size_px){
        kw_internal_fbink_reset_glyphs();
        kw_mask_font=font;kw_mask_size=cfg->size_px;
    }
    const float scale=stbtt_ScaleForPixelHeight(font,(float)cfg->size_px);
    int asc,desc,gap;
    stbtt_GetFontVMetrics(font,&asc,&desc,&gap);
    const int baseline=iceilf(scale*(float)asc);
    FBInkPixel levels[256];
    bool packed[256]={0};
    const bool bold=(style&1)!=0,italic=(style&2)!=0;
    int pen=0;
    for(size_t at=0;text[at]&&pen<(int)w;){
        const int cp=(int)u8_nextchar2(text,&at);
        const int glyph=stbtt_FindGlyphIndex(font,cp);
        KWGlyph *g=&kw_glyphs[(unsigned)glyph%256];
        if(!g->used||g->glyph!=glyph){
            free(g->mask);
            *g=(KWGlyph){.glyph=glyph,.used=true};
            g->mask=stbtt_GetGlyphBitmap(font,scale,scale,glyph,&g->width,&g->height,&g->left,&g->top);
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
        pen+=kw_internal_fbink_advance(cfg,(unsigned)cp);
    }
    return 0;
}
