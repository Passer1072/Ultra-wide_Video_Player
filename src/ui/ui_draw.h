/* Batched 2D renderer for the UI (SDF rounded rects, borders, shadows, text, images). */
#ifndef UW_UI_DRAW_H
#define UW_UI_DRAW_H

#include "../gfx/gfx.h"
#include "../font/font.h"

typedef struct UiRadius { f32 tl, tr, br, bl; } UiRadius;
static inline UiRadius ui_radius(f32 r) { UiRadius x = { r, r, r, r }; return x; }

bool uidraw_init(void);
void uidraw_shutdown(void);

void uidraw_begin(int w, int h);
void uidraw_set_text_gamma(f32 g);
void uidraw_rect(UwRect r, UwColor c, UiRadius rad);
void uidraw_rect_grad4(UwRect r, UwColor tl, UwColor tr, UwColor bl, UwColor br, UiRadius rad);
void uidraw_border(UwRect r, UwColor c, UiRadius rad, f32 width);
void uidraw_shadow(UwRect r, UwColor c, f32 radius, f32 softness, f32 spread, f32 dx, f32 dy);
void uidraw_image(UwRect r, ID3D11ShaderResourceView *srv, f32 u0, f32 v0, f32 u1, f32 v1, f32 alpha, UiRadius rad);
void uidraw_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 width, UwColor c);
void uidraw_circle(f32 cx, f32 cy, f32 r, UwColor c);

/* Text at a baseline. Returns the advance width. */
f32  uidraw_text(f32 x, f32 baseline, int style, int px, const char *s, int len, UwColor c, f32 letter_spacing);
/* Text inside a box: align 0 left / 1 center / 2 right, vertically centered. */
void uidraw_text_box(UwRect box, int style, int px, const char *s, int len, UwColor c, int align);
/* Draw text using any atlas (used for large wall text previews). */
f32  uidraw_text_atlas(FontAtlas *atlas, f32 x, f32 baseline, int style, int px, const char *s, int len, UwColor c, f32 ls);

/* 2x3 affine transform applied to subsequent quads (m = a b c d tx ty: x' = a*x + c*y + tx). NULL resets. */
void uidraw_set_transform(const f32 *m);
void uidraw_set_alpha(f32 a);            /* global alpha multiplier */
void uidraw_set_blend(int mode);         /* 0 normal 1 add 2 screen 3 multiply */

typedef struct UiTextStyle {
    FontAtlas *atlas;
    int  style, px;
    f32  ls;                  /* letter spacing */
    UwColor top, bottom;      /* vertical gradient (same colour = solid) */
    f32  grad_y0, grad_y1;    /* absolute y range of the gradient */
    f32  reveal;              /* typewriter: characters visible (fractional), < 0 = all */
    f32  shine_x, shine_w;    /* shine band centre / width, w <= 0 disables */
    UwColor shine_color;
    f32  dx, dy;              /* offset (shadows / strokes) */
} UiTextStyle;
f32  uidraw_text_styled(const UiTextStyle *ts, f32 x, f32 baseline, const char *s, int len, int *char_index);

void uidraw_push_scissor(UwRect r);
void uidraw_pop_scissor(void);
UwRect uidraw_current_scissor(void);

/* Submit everything queued so far to rtv (call before custom GPU drawing, and at the end). */
void uidraw_flush(ID3D11RenderTargetView *rtv);

#endif
