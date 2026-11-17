/* Canvas compositor: renders a project at a timeline time into a float canvas target. */
#ifndef UW_COMPOSE_H
#define UW_COMPOSE_H

#include "../gfx/gfx.h"
#include "../project/project.h"

#define UW_CANVAS_FORMAT DXGI_FORMAT_R16G16B16A16_FLOAT

typedef struct ComposeClip {
    const UwClip     *clip;
    const VideoFrame *frame;     /* NULL while decoding */
    f32  opacity;                /* crossfade weight     */
    f32  local;                  /* seconds since this clip started */
    bool crossfade;              /* opacity is a cross-fade in progress */
    bool hidden;                 /* decode it, do not draw it (the other half of a whole-screen transition) */
    int  slot;                   /* history slot (0..1)  */
    bool reset_history;          /* new clip / after seek */
} ComposeClip;

typedef struct ComposeFrame {
    const UwProject *proj;
    f64  t;                      /* timeline time (wraps when the playlist loops) */
    f64  t_free;                 /* never wraps: wall effects / loop animations run on through video loops */
    ComposeClip clips[2];
    int  nclips;
    f32  black;                  /* 0..1 fade-to-black on the center wall */
    bool draft;                  /* cheaper blur (editor while scrubbing)  */
    i64  iteration;              /* playlist loop count (entrance animations) */
    struct { const char *asset; const VideoFrame *frame; } aux[8];   /* wall / layer videos */
    int  naux;
    struct { const UwTrackClip *clip; const VideoFrame *frame; f32 opacity; } overlays[8];   /* V2.. (bottom first) */
    int  noverlays;
} ComposeFrame;

typedef struct Composer Composer;

Composer *composer_create(void);
void      composer_destroy(Composer *c);
void      composer_render(Composer *c, const ComposeFrame *in, GfxTarget *canvas);
struct LayerRes *composer_res(Composer *c);

/* Geometry of the sharp center video for a clip (canvas px). */
UwRect    composer_video_rect(const UwProject *p, const UwClip *clip, int frame_w, int frame_h);

/* Draw the canvas into an 8-bit target (swapchain or readback), fit into dst (px). */
void      composer_present(GfxTarget *canvas, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect dst, bool dither);

/* Same, showing only the canvas sub-rectangle `src` (canvas px). */
void      composer_present_region(GfxTarget *canvas, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect dst, UwRect src);
/* The same with corner correction (project_warp_params); src in the picture's own pixels. wp off = plain present. */
void      composer_present_warp(GfxTarget *canvas, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect dst, UwRect src, const UwWarpParams *wp);
bool      composer_readback_warp(GfxTarget *canvas, const UwWarpParams *wp, u8 *rgba);

/* Render canvas to RGBA8 memory (w*h*4) - used for --render-frame and AI snapshots. */
bool      composer_readback(GfxTarget *canvas, u8 *rgba);

#endif
