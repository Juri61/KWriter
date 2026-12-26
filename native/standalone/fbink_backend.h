/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef KWRITER_FBINK_BACKEND_H
#define KWRITER_FBINK_BACKEND_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct kw_fbink kw_fbink;
typedef struct { uint64_t updates, pixels, refresh_ns, wait_ns; } kw_fbink_stats;
enum { KW_FBINK_AUTO = 0, KW_FBINK_DU = 1, KW_FBINK_GC16 = 2, KW_FBINK_FAST = 0, KW_FBINK_QUALITY = 2, KW_FBINK_CLEAN = 3 };
enum { KW_FBINK_SOFT_GRAY = 4 };
enum { KW_FBINK_WAIT_SUBMISSION = 2, KW_FBINK_DEFER = 3 };
/* Process singleton: FBInk itself has process-global framebuffer state.
 * Font must be an explicit readable TTF/OTF supporting required glyphs.
 * Functions return negative errno on failure. Coordinates are screen pixels.
 * All drawing is buffered; only refresh submits an eInk update. */
/* Identify the display and inspect the current framebuffer without drawing. */
int kw_fbink_check_display(char *report, size_t capacity);
kw_fbink *kw_fbink_open(const char *font_path, unsigned font_px, char *error, size_t error_capacity);
void kw_fbink_close(kw_fbink *ctx);
int kw_fbink_add_fallback_font(kw_fbink *ctx, const char *font_path);
void kw_fbink_use_body_font(kw_fbink *ctx, int body);
int kw_fbink_set_font(kw_fbink *ctx, const char *path);
int kw_fbink_set_alternate(kw_fbink *ctx, const char *path);
void kw_fbink_set_interface_size(kw_fbink *ctx, unsigned px);
int kw_fbink_set_font_size(kw_fbink *ctx, unsigned px);
int kw_fbink_rotate(kw_fbink *ctx, unsigned canonical);
unsigned kw_fbink_width(const kw_fbink *ctx);
unsigned kw_fbink_height(const kw_fbink *ctx);
int kw_fbink_advance(kw_fbink *ctx, uint32_t codepoint);
int kw_fbink_ink_edge(kw_fbink *ctx,uint32_t codepoint,int right);
int kw_fbink_measure(kw_fbink *ctx, const char *utf8, unsigned *width, unsigned *height);
int kw_fbink_text(kw_fbink *ctx, int x, int y, unsigned width, unsigned height, const char *utf8, uint8_t fg_gray, uint8_t bg_gray);
int kw_fbink_bold(kw_fbink *ctx,int x,int y,unsigned width,unsigned height,const char *utf8,uint8_t fg_gray,uint8_t bg_gray);
int kw_fbink_key_text(kw_fbink *c,int x,int y,unsigned w,unsigned h,const char *s,uint8_t fg,unsigned px,int corner);
int kw_fbink_text_run(kw_fbink *ctx,int x,int y,unsigned width,unsigned height,const char *utf8,uint8_t fg_gray,uint8_t bg_gray,int bold,int italic);
unsigned kw_fbink_touch_rotation(kw_fbink *ctx);
int kw_fbink_fill(kw_fbink *ctx, int x, int y, unsigned width, unsigned height, uint8_t gray);
int kw_fbink_refresh(kw_fbink *ctx, int x, int y, unsigned width, unsigned height, int mode, int wait);
int kw_fbink_wait(kw_fbink *ctx);
typedef struct {
 uint64_t waits[32], maximum_us, over100, over200, deferred, wait_errors, fallback;
 uint64_t wave_ns[5], wave_count[5];
} kw_fbink_timing;
void kw_fbink_take_timing(kw_fbink *ctx, kw_fbink_timing *out);
void kw_fbink_get_stats(const kw_fbink *ctx, kw_fbink_stats *out);
#ifdef __cplusplus
}
#endif
#endif
