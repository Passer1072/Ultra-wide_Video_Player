/*
 * Project data model. Everything the editor / AI / remote can change lives here and is
 * serialised to JSON (project_json.c). All times are seconds, all positions canvas pixels.
 */
#ifndef UW_PROJECT_H
#define UW_PROJECT_H

#include "../base/base.h"
#include "../media/media.h"

#define UW_ID_LEN 24
typedef char UwId[UW_ID_LEN];

/* Display regions. The three physical walls come first; regions 3/4 are the areas inside the centre wall
 * beside a 16:9 picture ("中墙左侧区域 / 中墙右侧区域"). Each region owns a background and a layer stack. */
typedef enum UwWallId { UW_WALL_LEFT, UW_WALL_CENTER, UW_WALL_RIGHT, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT, UW_REGION_COUNT } UwWallId;
#define UW_WALL_COUNT 3
static inline bool uw_region_is_bar(int w) { return w == UW_ZONE_BAR_LEFT || w == UW_ZONE_BAR_RIGHT; }

typedef enum UwAssetType { UW_ASSET_VIDEO, UW_ASSET_IMAGE, UW_ASSET_AUDIO, UW_ASSET_FONT, UW_ASSET_TYPE_COUNT } UwAssetType;

typedef struct UwAsset {
    UwId        id;
    UwAssetType type;
    char       *name;        /* display name */
    char       *src_path;    /* external file (until embedded) */
    char       *blob;        /* blob id inside the package, NULL if not embedded yet */
    i64         size;
    u32         crc;
    MediaInfo   info;
    int         img_w, img_h;   /* images */
} UwAsset;

typedef enum UwFit { UW_FIT_CONTAIN, UW_FIT_COVER, UW_FIT_STRETCH, UW_FIT_CUSTOM, UW_FIT_COUNT } UwFit;

typedef enum UwFillMode {
    UW_FILL_BLUR,          /* blurred, zoomed copy of the video (default)   */
    UW_FILL_MIRROR,        /* mirrored copies, blurred                      */
    UW_FILL_EDGE,          /* edge pixels stretched, lightly blurred        */
    UW_FILL_COLOR,
    UW_FILL_GRADIENT,
    UW_FILL_NONE,          /* black                                         */
    UW_FILL_COUNT
} UwFillMode;

typedef struct UwFill {
    UwFillMode mode;
    f32 blur;          /* 0..1 strength                         */
    f32 brightness;    /* 0..2, 1 = unchanged                   */
    f32 saturation;    /* 0..2                                  */
    f32 zoom;          /* 1..3 extra zoom for blurred copy      */
    f32 vignette;      /* 0..1                                  */
    f32 feather;       /* 0..0.2 sharp video edge feather       */
    f32 shadow;        /* 0..1 drop shadow under sharp video    */
    f32 smooth;        /* 0..0.95 temporal smoothing            */
    UwColor tint;      /* rgb + amount (a)                      */
    UwColor color1, color2;
    f32 angle;         /* gradient angle (deg)                  */
} UwFill;

typedef enum UwTransition { UW_TR_CUT, UW_TR_CROSSFADE, UW_TR_FADE_BLACK, UW_TR_COUNT } UwTransition;

typedef struct UwClip {
    UwId id;
    UwId asset;
    f64  in, out;            /* media seconds; out <= 0 => to end    */
    UwFit fit;
    f32  scale;              /* custom: multiplier on contain scale  */
    f32  offset_x, offset_y; /* custom: fraction of center wall size */
    bool fill_override;
    UwFill fill;
    f32  volume;             /* 0..2                                 */
    bool muted;
    UwTransition transition; /* into the next clip                   */
    f64  transition_dur;
} UwClip;

/* ---- layers -------------------------------------------------------------- */
typedef enum UwLayerType {
    UW_LAYER_IMAGE, UW_LAYER_TEXT, UW_LAYER_VIDEO, UW_LAYER_EFFECT, UW_LAYER_SHAPE, UW_LAYER_TYPE_COUNT
} UwLayerType;

typedef enum UwBlendMode { UW_BLEND_NORMAL, UW_BLEND_ADD, UW_BLEND_SCREEN, UW_BLEND_MULTIPLY, UW_BLEND_COUNT } UwBlendMode;

typedef enum UwAnimIn {
    UW_IN_NONE, UW_IN_FADE, UW_IN_SLIDE_UP, UW_IN_SLIDE_DOWN, UW_IN_SLIDE_LEFT, UW_IN_SLIDE_RIGHT,
    UW_IN_ZOOM, UW_IN_TYPEWRITER, UW_IN_BLUR, UW_IN_COUNT
} UwAnimIn;

typedef enum UwAnimLoop {
    UW_LOOP_NONE, UW_LOOP_FLOAT, UW_LOOP_BREATHE, UW_LOOP_PULSE, UW_LOOP_SWAY, UW_LOOP_ROTATE,
    UW_LOOP_MARQUEE, UW_LOOP_SHINE, UW_LOOP_COUNT
} UwAnimLoop;

typedef enum UwEase { UW_EASE_LINEAR, UW_EASE_IN, UW_EASE_OUT, UW_EASE_IN_OUT, UW_EASE_HOLD, UW_EASE_COUNT } UwEase;

typedef enum UwProp { UW_PROP_X, UW_PROP_Y, UW_PROP_SCALE, UW_PROP_ROTATION, UW_PROP_OPACITY, UW_PROP_COUNT } UwProp;

typedef struct UwKey { f64 t; f32 v; UwEase ease; } UwKey;

typedef enum UwEffect {
    UW_FX_FLOW_GRADIENT,   /* flowing mesh gradient       */
    UW_FX_PARTICLES,       /* bokeh light particles       */
    UW_FX_LIGHT_SWEEP,     /* moving light bands          */
    UW_FX_AURORA,          /* aurora / wave ribbons       */
    UW_FX_DOT_GRID,        /* animated dot matrix         */
    UW_FX_AMBIENT,         /* main video ambient light    */
    UW_FX_COUNT
} UwEffect;

typedef struct UwText {
    char   *text;
    char   *font;             /* font family name (bundled or system) */
    UwId    font_asset;       /* embedded font asset (optional)       */
    f32     size;             /* px                                   */
    int     weight;           /* 300..900                             */
    UwColor color;
    bool    gradient;
    UwColor color2;
    f32     letter_spacing;   /* px                                   */
    f32     line_height;      /* multiplier                           */
    int     align;            /* 0 left 1 center 2 right 3 justify    */
    int     box_mode;         /* 0 auto size, 1 fixed width (wrap), 2 fixed width + height (layer w / h) */
    int     valign;           /* fixed box: 0 top 1 middle 2 bottom   */
    f32     para_before;      /* paragraph spacing (px)               */
    f32     para_after;
    f32     indent;           /* first-line indent (em)               */
    bool    italic, underline, strike;
    bool    vertical;         /* vertical (top-to-bottom) layout      */
    f32     stroke;           /* px                                   */
    UwColor stroke_color;
    f32     shadow;           /* blur px, 0 = off                     */
    UwColor shadow_color;
    f32     shadow_dx, shadow_dy;
} UwText;

typedef struct UwLayer {
    UwId        id;
    char       *name;
    UwLayerType type;
    bool        visible, locked;
    /* transform (wall-local canvas pixels, x/y = center of the box) */
    f32 x, y, w, h;
    f32 scale, rotation, opacity;
    UwBlendMode blend;
    /* timing on the global timeline. end <= start => whole timeline */
    f64  start, end;
    UwId anchor_clip;          /* if set, start/end are relative to this clip */
    /* animation */
    UwAnimIn   anim_in, anim_out;
    f32        in_dur, out_dur;
    UwAnimLoop loop;
    f32        loop_speed, loop_amount;
    UwKey     *keys[UW_PROP_COUNT];   /* vec per property (pro mode) */
    /* type specific */
    UwId    asset;             /* image / video                  */
    UwFit   fit;               /* image / video inside its box   */
    bool    video_mute;
    f32     video_volume;
    UwText  text;
    UwEffect effect;
    f32     fx[8];             /* effect parameters (speed, density, size, ...) */
    UwColor fx_colors[4];
    UwColor shape_color;       /* shape: rounded rect               */
    f32     shape_radius;
} UwLayer;

/* UW_BG_VIDEO_BLUR = "视频模糊延伸": side walls show the main video blurred & cover-fitted; the centre side
 * areas simply let the centre fill (blur extension) show through. */
typedef enum UwBgType { UW_BG_COLOR, UW_BG_GRADIENT, UW_BG_IMAGE, UW_BG_VIDEO, UW_BG_EFFECT, UW_BG_VIDEO_BLUR, UW_BG_COUNT } UwBgType;

typedef struct UwWallBg {
    UwBgType type;
    UwColor  c1, c2;
    f32      angle;            /* gradient degrees                     */
    UwId     asset;            /* image / video                        */
    UwFit    fit;
    UwEffect effect;
    f32      fx[8];
    UwColor  fx_colors[4];
    f32      ambient;          /* 0..1 ambient light from main video   */
    f32      ambient_reach;    /* 0..1 fraction of the wall width      */
    UwBgType custom_type;      /* background restored when leaving video-blur mode */
    bool     blur_mirror;      /* video blur: mirror so the inner edge meets the centre picture */
} UwWallBg;

typedef struct UwWall {
    UwWallBg bg;
    UwLayer *layers;           /* vec, bottom -> top */
} UwWall;

typedef enum UwWallLink { UW_LINK_NONE, UW_LINK_COPY, UW_LINK_MIRROR } UwWallLink;

typedef struct UwProject {
    int   version;
    char *title;
    int   canvas_w, canvas_h;
    int   split[2];            /* x of left|center and center|right borders */
    int   safe_margin;         /* corner safe zone (px)                      */
    UwAsset *assets;           /* vec */
    UwClip  *clips;            /* vec - center playlist */
    UwFill   fill;             /* default center fill   */
    UwWall   walls[UW_REGION_COUNT];
    int      bar_width;        /* centre side areas (px); 0 = auto = space beside a 16:9 picture */
    UwWallLink wall_link;      /* right wall follows left */
    bool  loop;
    UwId  bgm_asset;
    f32   bgm_volume;
    f32   master_volume;
    u32   id_counter;
} UwProject;

UwProject *project_new(void);                       /* defaults: 7680x1080, splits at 1/4 and 3/4 */
void       project_free(UwProject *p);
void       project_defaults_fill(UwFill *f);
void       project_defaults_layer(UwLayer *l, UwLayerType type);
void       project_defaults_wallbg(UwWallBg *bg);
void       project_layer_free(UwLayer *l);
void       project_new_id(UwProject *p, const char *prefix, UwId out);

UwAsset   *project_find_asset(const UwProject *p, const char *id);
UwClip    *project_find_clip(const UwProject *p, const char *id, int *index);
UwLayer   *project_find_layer(const UwProject *p, const char *id, UwWallId *wall, int *index);

/* Region rectangles in canvas pixels (walls and the centre side areas). */
UwRect     project_wall_rect(const UwProject *p, UwWallId w);
f32        project_bar_width(const UwProject *p);
/* Region whose content is shown in w (right side follows the left one when walls are linked). */
UwWallId   project_region_source(const UwProject *p, UwWallId w);
bool       project_region_mirrored(const UwProject *p, UwWallId w);
/* true when a region shows its own background instead of the video blur extension */
bool       project_region_custom(const UwProject *p, UwWallId w);
/* Area centre videos are fitted into: the centre wall minus side areas that show custom content. */
UwRect     project_video_window(const UwProject *p);

/* Clip helpers (need asset durations). */
f64        project_clip_duration(const UwProject *p, const UwClip *c);
const UwFill *project_clip_fill(const UwProject *p, const UwClip *c);
f64        project_timeline_duration(const UwProject *p);    /* sum of clips minus overlaps (>= 1s) */
f64        project_clip_start(const UwProject *p, int index); /* timeline start of clip i */

/* Effective layer time range on the timeline (resolves anchors & "whole timeline"). */
void       project_layer_range(const UwProject *p, const UwLayer *l, f64 *start, f64 *end);

const char *project_wall_name(UwWallId w);

#endif
