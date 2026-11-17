/* Wall layers & backgrounds: images, text, shapes, procedural effects, ambient light. */
#ifndef UW_LAYERS_H
#define UW_LAYERS_H

#include "../gfx/gfx.h"
#include "../font/font.h"
#include "../project/project.h"
#include "anim.h"

typedef struct LayerRes LayerRes;

/* How assets are read (external files or blobs inside a .uwv package). */
typedef struct UwAssetSource {
    bool (*read_all)(void *user, const UwAsset *a, void **data, size_t *size);
    bool (*make_io)(void *user, const UwAsset *a, UwMediaIo *io);
    void *user;
} UwAssetSource;
extern UwAssetSource g_asset_source;
bool asset_read_all(const UwAsset *a, void **data, size_t *size);
bool asset_media_io(const UwAsset *a, UwMediaIo *io, const char **path);

LayerRes  *layers_res_create(void);
/* Procedural effect into the bound target (library previews). */
void       layers_draw_effect(UwRect r, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity);
/* code: custom effect source (interned) or NULL */
void       layers_draw_effect_code(UwRect r, UwEffect fx, const char *code, const f32 *params, const UwColor *cols, f64 t, f32 opacity);
void       layers_res_destroy(LayerRes *r);
void       layers_res_purge(LayerRes *r);                 /* drop cached textures (project switched) */
GfxTexture *layers_image(LayerRes *r, const UwProject *p, const char *asset_id);
FontAtlas *layers_atlas(LayerRes *r);
/* Current RGBA texture for a video asset (set by the composer each frame). */
void       layers_set_video(LayerRes *r, const char *asset_id, GfxTexture *tex);
void       layers_clear_videos(LayerRes *r);

/* Text block size in canvas px (auto-sized text layers). */
void       layers_text_size(LayerRes *r, const UwText *t, f32 *w, f32 *h);
/* Unscaled box of a layer (text: measured, others: w/h). */
void       layers_box(LayerRes *r, const UwLayer *l, f32 *w, f32 *h);
int        layers_font_style(const UwText *t);

/* Wall rect a layer is rendered into, honouring wall links (right wall copies/mirrors left). */
/* Applies an image layer's adjustments to a picture (straight alpha RGBA): returns a new buffer (uw_free) and its
   size - smaller than the source when cropped. */
u8        *layers_adjust_pixels(const u8 *rgba, int w, int h, const UwImgAdj *a, int *ow, int *oh);
void       layers_draw_bg(LayerRes *r, const UwProject *p, UwWallId w, UwRect rect, f64 t, bool mirror);
/* Joined regions: w's background as one picture over `group` (wall + side area at design width); `live` is what
   is on screen right now (wider or narrower while the side areas follow a clip) - effects keep their coordinates. */
void       layers_draw_bg_group(LayerRes *r, const UwProject *p, UwWallId w, UwRect group, UwRect live, f64 t, bool mirror);
void       layers_draw_ambient(const UwProject *p, UwWallId w, UwRect rect, ID3D11ShaderResourceView *blur, f32 bright, f32 sat, f32 vignette);
void       layers_render(LayerRes *r, const UwProject *p, f64 t, i64 iteration, GfxTarget *canvas);

/* Interactive components (script layers) are drawn by the interactive runtime (src/interact) through this hook.
   m maps the component's own box (0..w x 0..h, canvas px) onto the canvas. The hook returns false when no running
   script drew the layer; a placeholder is drawn then. */
typedef struct LayerScriptDraw {
    LayerRes *res;
    const UwProject *proj;
    const UwLayer *layer;
    UwWallId wall;          /* region the layer is drawn in (a linked right wall draws the left wall's layers again) */
    f32 m[6];               /* a b c d tx ty: x' = a*x + c*y + tx, y' = b*x + d*y + ty */
    f32 w, h;               /* box size */
    f32 opacity;            /* animated layer opacity */
    UwRect clip;            /* region rectangle (canvas px) */
    GfxTarget *canvas;
    f64 t;                  /* timeline time */
} LayerScriptDraw;
extern bool (*g_layer_script_draw)(const LayerScriptDraw *d);
/* Drawn over everything (director scripts' full-canvas drawing). */
extern void (*g_layer_script_overlay)(LayerRes *res, const UwProject *p, GfxTarget *canvas);

/* Evaluated on-canvas quad of a layer (for editor gizmos & layout checks). */
typedef struct LayerQuad { bool visible; f32 cx, cy, w, h, rot, scale, opacity; UwRect bounds; } LayerQuad;
void       layers_quad(LayerRes *r, const UwProject *p, UwWallId wall, const UwLayer *l, f64 t, i64 iteration, LayerQuad *q);
/* picking: (lx, ly) relative to the layer box centre, in unscaled layer pixels; pictures test their alpha */
bool       layers_hit_pixel(LayerRes *r, const UwProject *p, const UwLayer *l, f32 lx, f32 ly);

#endif
