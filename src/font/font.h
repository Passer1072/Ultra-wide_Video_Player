/*
 * Font system: FreeType rasteriser + dynamic glyph atlases.
 * A "style" is an ordered list of faces used for fallback (Latin -> CJK -> icons).
 */
#ifndef UW_FONT_H
#define UW_FONT_H

#include "../base/base.h"
#include "../gfx/gfx.h"

typedef enum UiFontStyle {
    FONT_REGULAR,
    FONT_MEDIUM,
    FONT_SEMIBOLD,
    FONT_BOLD,
    FONT_ICON,
    FONT_UI_STYLE_COUNT
} UiFontStyle;

#define FONT_MAX_STYLES 256

typedef struct FontAtlas FontAtlas;

typedef struct Glyph {
    f32 u0, v0, u1, v1;     /* atlas UV                      */
    i16 w, h;               /* bitmap size (px)              */
    i16 bx, by;             /* bearing: left, top (px)       */
    f32 advance;            /* px                            */
    u16 gen;                /* atlas generation              */
    bool empty;             /* whitespace etc.               */
} Glyph;

bool font_init(const char *assets_dir);
void font_shutdown(void);

/* Register a style from font files (first face = primary, then fallbacks). Returns style id or -1. */
int  font_add_style(const char *const *paths, int count);
/* Style for an arbitrary font file + the bundled CJK fallback (used for wall text). Cached by path. */
int  font_style_for_file(const char *path, int weight);

FontAtlas *font_atlas_create(int size);
void       font_atlas_destroy(FontAtlas *a);
FontAtlas *font_ui_atlas(void);
/* Upload pending glyph bitmaps to the GPU. Call once before drawing. */
ID3D11ShaderResourceView *font_atlas_srv(FontAtlas *a);
void       font_atlas_flush(FontAtlas *a);
/* Increments when the atlas was reset (all cached glyph UVs invalid). */
u16        font_atlas_generation(FontAtlas *a);

const Glyph *font_glyph(FontAtlas *a, int style, int px, u32 cp);

f32  font_measure(int style, int px, const char *text, int len, f32 letter_spacing);
f32  font_line_height(int style, int px);     /* ascender - descender (+ gap) */
f32  font_ascent(int style, int px);
/* Index of the character boundary nearest to x (for caret placement). */
int  font_hit_index(int style, int px, const char *text, int len, f32 x, f32 letter_spacing);
/* x offset of byte index idx. */
f32  font_x_of(int style, int px, const char *text, int len, int idx, f32 letter_spacing);

/* Wrap text into lines that fit max_w (CJK-aware). Returns number of lines; starts/lens filled up to max_lines. */
int  font_wrap(int style, int px, const char *text, int len, f32 max_w, f32 letter_spacing,
               int *starts, int *lens, int max_lines);

/* Installed system fonts (family name + file path) for the font picker. */
typedef struct FontFileInfo { char family[96]; char style[48]; char path[260]; } FontFileInfo;
int  font_list_system(FontFileInfo **out);   /* vec, caller frees with uw_vec_free */

bool font_is_cjk(u32 cp);

#endif
