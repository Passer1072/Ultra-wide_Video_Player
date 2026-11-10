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
void       layers_draw_bg(LayerRes *r, const UwProject *p, UwWallId w, UwRect rect, f64 t, bool mirror);
void       layers_draw_ambient(const UwProject *p, UwWallId w, UwRect rect, ID3D11ShaderResourceView *blur, f32 bright, f32 sat, f32 vignette);
void       layers_render(LayerRes *r, const UwProject *p, f64 t, i64 iteration, GfxTarget *canvas);

/* Evaluated on-canvas quad of a layer (for editor gizmos & layout checks). */
typedef struct LayerQuad { bool visible; f32 cx, cy, w, h, rot, scale, opacity; UwRect bounds; } LayerQuad;
void       layers_quad(LayerRes *r, const UwProject *p, UwWallId wall, const UwLayer *l, f64 t, i64 iteration, LayerQuad *q);

#endif
