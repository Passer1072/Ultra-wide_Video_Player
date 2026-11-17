/*
 * Project data model. Everything the editor / AI / remote can change lives here and is
 * serialised to JSON (project_json.c). All times are seconds, all positions canvas pixels.
 */
#ifndef UW_PROJECT_H
#define UW_PROJECT_H

#include "../base/base.h"
#include "../media/media.h"

#define UW_ID_LEN 24
/* 2: layers record template roles (from_template / role); older files' layers all came from templates
   3: interactive content - script assets (code in the manifest), script layers, director scripts */
#define UW_PROJECT_VERSION 3
typedef char UwId[UW_ID_LEN];

/* Display regions. The three physical walls come first; regions 3/4 are the areas inside the centre wall
 * beside a 16:9 picture ("中墙左侧区域 / 中墙右侧区域"). Each region owns a background and a layer stack. */
typedef enum UwWallId { UW_WALL_LEFT, UW_WALL_CENTER, UW_WALL_RIGHT, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT, UW_REGION_COUNT } UwWallId;
#define UW_WALL_COUNT 3
static inline bool uw_region_is_bar(int w) { return w == UW_ZONE_BAR_LEFT || w == UW_ZONE_BAR_RIGHT; }

/* UW_ASSET_SCRIPT: an interactive script (Lua). Its source text lives in the project itself (UwAsset.code), not in a
   file or blob: scripts are small, travel inside the manifest and take part in undo like everything else. */
typedef enum UwAssetType { UW_ASSET_VIDEO, UW_ASSET_IMAGE, UW_ASSET_AUDIO, UW_ASSET_FONT, UW_ASSET_SCRIPT, UW_ASSET_TYPE_COUNT } UwAssetType;
#define UW_SCRIPT_MAX_BYTES (256 * 1024)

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
    char       *code;        /* scripts: the Lua source (UTF-8) */
} UwAsset;

/* original = the video's own pixels (1:1), centred */
typedef enum UwFit { UW_FIT_CONTAIN, UW_FIT_COVER, UW_FIT_STRETCH, UW_FIT_CUSTOM, UW_FIT_ORIGINAL, UW_FIT_COUNT } UwFit;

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
    bool bars_keep;          /* bars_follow = clip: the side areas do not adapt to this clip (they stay at the video frame) */
    UwId scene;              /* the wall design shown while this clip plays ("" = the first / default scene) */
    char screen_fx[32];      /* whole-screen transition into the next clip: a built-in name, "custom" (screen_code), "" = the
                                centre-only `transition`. It uses the cross-fade's overlap, so transition = crossfade with it. */
    const char *screen_code; /* custom transition source (HLSL body, interned; compose/fxcode.h kind FXK_TRANSITION) */
    bool own_frame;          /* own position / size instead of the project's video frame */
    f32  frame[4];           /* x, y, w, h as fractions of the centre wall */
} UwClip;

/* Non-destructive edits of an image layer. The picture is processed once when these change and drawn like any other
   picture afterwards; the asset itself is never touched. All zero = the picture as it is. */
typedef struct UwImgAdj {
    f32  crop_l, crop_t, crop_r, crop_b;   /* fraction of the picture cut off each side (0..0.9) */
    bool flip_h, flip_v, invert;
    f32  brightness, contrast, saturation; /* -1..1 */
    f32  hue;                              /* degrees, -180..180 */
    f32  tint_amount;                      /* recolour: 0 = off .. 1 = fully */
    UwColor tint;
    int  tint_mode;                        /* 0 solid (every pixel takes the colour, alpha kept: logos, icons), 1 colourise (light and dark kept: photos) */
    f32  radius;                           /* rounded corners, 0..0.5 of the shorter side */
} UwImgAdj;

typedef enum UwBlendMode { UW_BLEND_NORMAL, UW_BLEND_ADD, UW_BLEND_SCREEN, UW_BLEND_MULTIPLY, UW_BLEND_COUNT } UwBlendMode;

/* ---- extra tracks (Pr-style): V2.. overlay videos on the centre wall, A2.. audio ---------- */
typedef enum UwTrackKind { UW_TRACK_VIDEO, UW_TRACK_AUDIO, UW_TRACK_KIND_COUNT } UwTrackKind;

typedef struct UwTrack {
    UwId        id;
    UwTrackKind kind;
    char        name[32];       /* optional label ("" = V2 / A2 ...) */
    bool        hidden, muted, locked;
    f32         volume;
} UwTrack;

typedef struct UwTrackClip {
    UwId  id;
    UwId  track;
    UwId  asset;
    f64   start;               /* timeline seconds */
    f64   in, out;             /* media seconds; out <= 0 => to the end of the media */
    f32   frame[4];            /* video: x, y, w, h as fractions of the centre wall (w <= 0 => the video frame) */
    UwFit fit;                 /* how the picture sits in that rectangle */
    f32   opacity;
    UwBlendMode blend;
    f32   volume;
    bool  muted;
    f32   fade_in, fade_out;   /* seconds (picture and sound) */
} UwTrackClip;

/* ---- layers -------------------------------------------------------------- */
typedef enum UwLayerType {
    UW_LAYER_IMAGE, UW_LAYER_TEXT, UW_LAYER_VIDEO, UW_LAYER_EFFECT, UW_LAYER_SHAPE,
    UW_LAYER_SCRIPT,       /* interactive component: a script (asset) draws the w x h box and receives its touches */
    UW_LAYER_TYPE_COUNT
} UwLayerType;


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
    UW_FX_STARFIELD,       /* warp-speed star streaks     */
    UW_FX_PLEXUS,          /* nodes joined by lines       */
    UW_FX_WAVES,           /* flowing silk lines          */
    UW_FX_SMOKE,           /* drifting smoke / fog        */
    UW_FX_RAYS,            /* light rays from above       */
    UW_FX_GRID,            /* moving perspective grid     */
    UW_FX_RIPPLE,          /* water ripples               */
    UW_FX_HEX,             /* hexagon grid pulses         */
    UW_FX_CONFETTI,        /* falling confetti / petals   */
    UW_FX_DATASTREAM,      /* falling data columns        */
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
    const char *fx_code;       /* custom effect: HLSL body replacing `effect` (interned, see compose/fxcode.h) */
    UwImgAdj adjust;           /* image layers: crop / flip / colour / recolour (see UwImgAdj) */
    const char *anim_code;     /* custom animation: Lua run every frame after the built-in animation (interned; compose/animcode.h) */
    UwColor shape_color;       /* shape: rounded rect               */
    f32     shape_radius;
    /* templates: layers made by a template carry a content role ("title", "subtitle", "logo", ...). The user's
       own text / picture for a role survives switching to another template (see UwWall.content). */
    char   *params;            /* script layers: JSON object with the values of the script's parameters */
    UwId    role;
    bool    from_template;
    int     tpl_sig;           /* signature of the template's original content: differs => edited by the user */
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
    const char *fx_code;       /* custom effect source (interned); NULL = the built-in `effect` */
    f32      ambient;          /* 0..1 ambient light from main video   */
    f32      ambient_reach;    /* 0..1 fraction of the wall width      */
    UwBgType custom_type;      /* background restored when leaving video-blur mode */
    bool     blur_mirror;      /* video blur: mirror so the inner edge meets the centre picture */
} UwWallBg;

/* How a region reacts to templates: follow (switching templates restyles it, keeping the user's content),
   custom (its current look is the user's own - templates leave it alone), locked (no templates, no edits). */
typedef enum UwRegionMode { UW_REGION_FOLLOW, UW_REGION_CUSTOM, UW_REGION_LOCKED, UW_REGION_MODE_COUNT } UwRegionMode;

typedef struct UwRoleContent {
    UwId  role;
    char *text;                /* text layers  */
    UwId  asset;               /* image / video layers */
} UwRoleContent;

typedef struct UwWall {
    UwWallBg bg;
    UwLayer *layers;           /* vec, bottom -> top */
    UwRegionMode mode;
    bool     join;             /* centre side areas only: one picture with the neighbouring side wall (its background is
                                  drawn once across both, effects run through the border) */
    char     tpl_name[64];     /* template this region follows ("" = none) */
    UwRoleContent *content;    /* vec: the user's own content per role (kept across templates) */
} UwWall;

/* text / asset of a layer as one number (template signature) */
int  project_layer_content_sig(const UwLayer *l);
UwRoleContent *project_role_content(UwWall *w, const char *role);    /* NULL if none */
void project_role_content_set(UwWall *w, const char *role, const char *text, const char *asset);

/* A scene is one complete wall design (backgrounds and layers of all regions). A project without scenes has one design
   for every clip, as always. With scenes, each clip names the one shown while it plays; the walls of the scene being
   edited live in UwProject.walls (its entry in `scenes` is empty meanwhile), the others are parked in their entries. */
typedef struct UwScene {
    UwId   id;
    char   name[64];
    UwWall walls[UW_REGION_COUNT];
} UwScene;

typedef enum UwWallLink { UW_LINK_NONE, UW_LINK_COPY, UW_LINK_MIRROR } UwWallLink;

/* Plugins ("自定义功能"): a pixel shader run over the finished canvas (after every wall, video and layer, before the
   output correction) - 边界融合 is one. A plugin brings its own parameters (shown as sliders / switches / choices) and
   up to two colours; the code is HLSL (src/compose/plugins.c builds the shader around it). Built-in plugins keep
   code = NULL until their source is edited. */
#define UW_PLUGIN_PARAMS 8
typedef enum UwPluginParamType { UW_PP_SLIDER, UW_PP_TOGGLE, UW_PP_CHOICE } UwPluginParamType;
typedef struct UwPluginParam {
    char name[24];          /* identifier in the code */
    char label[40];
    char options[96];       /* choice: "模糊|渐变|光带" */
    u8   type;              /* UwPluginParamType */
    f32  min, max, def;
} UwPluginParam;
typedef struct UwPlugin {
    UwId  id;
    char  kind[32];         /* the built-in it comes from ("border_blend", "color_grade") or "custom" */
    const char *name;       /* interned */
    const char *desc;       /* interned */
    const char *code;       /* interned HLSL; NULL = the built-in code of `kind` */
    bool  enabled;
    int   nparams;
    UwPluginParam params[UW_PLUGIN_PARAMS];
    f32   values[UW_PLUGIN_PARAMS];
    int   ncolors;
    char  color_labels[2][24];
    UwColor colors[2];
} UwPlugin;

/* Director script: runs for the whole project without a picture of its own (flow control: idle loop -> touch ->
   chapter -> back). Interactive components are script *layers* instead. */
typedef struct UwScriptRef {
    UwId  asset;               /* script asset */
    bool  enabled;
    char *params;              /* JSON object: parameter values */
} UwScriptRef;

/* Corner correction (畸变矫正). Seen from the viewing position a level line bends where two walls meet. Around each
   true corner the picture is scaled vertically about the eye level - most at the corner, fading to nothing at the
   end of the range - which turns the kink into a smooth curve. Nothing changes outside the ranges. */
typedef struct UwWarp {
    bool on;
    f32  eye_dist;          /* viewing distance from the centre wall, in centre wall widths (between the true corners) */
    f32  eye_y;             /* eye level, 0..1 of the canvas height */
    f32  strength[2];       /* left / right corner: -2..2, 1 = what the geometry asks for */
    f32  range_in[2];       /* px on the centre wall side */
    f32  range_out[2];      /* px on the side wall side */
} UwWarp;

/* resolved for drawing (canvas px) */
typedef struct UwWarpParams {
    bool on;
    f32  eye_y;
    f32  c[2], rin[2], rout[2], amp[2];
    f32  cw, ch;            /* canvas size the values are in */
} UwWarpParams;

typedef struct UwProject {
    int   version;
    char *title;
    int   canvas_w, canvas_h;
    int   split[2];            /* x of left|center and center|right borders */
    int   safe_margin;         /* corner safe zone (px)                      */
    int   corner[2];           /* x of the physical wall corners; 0 = at the split (the side areas often cover the corner) */
    bool  corner_lock;         /* the true corner guide lines cannot be dragged */
    bool  corner_hide;         /* the true corner guide lines are not shown in the editor */
    bool  split_lock;          /* the region split lines (left | centre | right) cannot be dragged */
    bool  frame_lock;          /* the video frame (and the side area edges that follow it) cannot be dragged */
    UwWarp warp;
    UwAsset *assets;           /* vec */
    UwClip  *clips;            /* vec - center playlist */
    UwFill   fill;             /* default center fill   */
    UwWall   walls[UW_REGION_COUNT];
    UwScene *scenes;           /* vec; empty = one design for the whole project */
    UwPlugin *plugins;         /* vec; run over the finished canvas in this order */
    int      scene_cur;        /* the scene whose walls are in `walls` right now */
    int      bar_width;        /* centre side areas (px); 0 = auto = the space beside the video frame */
    f32      vframe[4];        /* video frame on the centre wall (fractions); w <= 0 => automatic */
    int      bars_follow;      /* centre side areas follow: 0 the video frame, 1 the clip that is playing */
    int      bars_trans;       /* how the width changes between clips: 0 with the clip transition, 1 own duration, 2 cut */
    f32      bars_trans_dur;   /* seconds (bars_trans = 1) */
    int      bars_ease;        /* 0 smooth, 1 linear, 2 decelerate, 3 overshoot */
    UwTrack     *tracks;       /* vec: V2.., A2.. (V1 = clips, A1 = their sound) */
    UwTrackClip *tclips;       /* vec */
    UwScriptRef *scripts;      /* vec: director scripts */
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
UwTrack   *project_find_track(const UwProject *p, const char *id, int *index);
UwTrackClip *project_find_tclip(const UwProject *p, const char *id, int *index);
int        project_track_number(const UwProject *p, const UwTrack *t);   /* 2, 3, ... within its kind */
const char *project_track_label(const UwProject *p, const UwTrack *t);   /* "V2" / "A3" or its name */
f64        project_tclip_duration(const UwProject *p, const UwTrackClip *c);
void       project_defaults_tclip(UwTrackClip *c);

/* ---- video frame -------------------------------------------------------------------------------------------
   The frame is where the centre video sits (canvas px). Automatic: the first clip's aspect, as large as the centre
   wall allows (or between fixed-width side areas). Clips are fitted into it unless they have an own frame. The
   centre side areas fill the space left and right of it. */
UwRect     project_video_frame(const UwProject *p);
bool       project_video_frame_manual(const UwProject *p);
f32        project_primary_aspect(const UwProject *p);                 /* first clip w/h, 16:9 without clips */
UwRect     project_frac_rect(const UwProject *p, const f32 fr[4]);     /* centre-wall fractions -> canvas px */
void       project_rect_frac(const UwProject *p, UwRect r, f32 out[4]);
UwRect     project_fit_rect(UwRect box, UwFit fit, int fw, int fh, f32 canvas_h);   /* picture of fw x fh in box */
UwRect     project_clip_rect(const UwProject *p, const UwClip *c, int fw, int fh);  /* where a V1 clip is drawn */
UwRect     project_tclip_box(const UwProject *p, const UwTrackClip *c);             /* an overlay clip's frame: its own rectangle or the video frame */
UwRect     project_tclip_rect(const UwProject *p, const UwTrackClip *c, int fw, int fh);   /* where the overlay picture is drawn */
/* bars_follow = 1: while composing, the side areas follow this video rect (NULL = back to the frame). */
void       project_set_bar_override(const UwRect *video);
UwRect     project_wall_rect_design(const UwProject *p, UwWallId w);  /* ignores the override */

/* Region rectangles in canvas pixels (walls and the centre side areas). */
UwRect     project_wall_rect(const UwProject *p, UwWallId w);
f32        project_bar_width(const UwProject *p);

/* ---- scenes ---------------------------------------------------------------------------------------------------- */
void       project_walls_defaults(UwWall *walls);                      /* UW_REGION_COUNT walls of a new project */
void       project_walls_free(UwWall *walls);
int        project_scene_count(const UwProject *p);                    /* 0 = no scenes (one design) */
int        project_scene_index(const UwProject *p, const char *id);    /* "" / unknown -> 0; -1 without scenes */
int        project_clip_scene(const UwProject *p, const UwClip *c);    /* the scene a clip shows, -1 without scenes */
void       project_scene_activate(UwProject *p, int idx);              /* its walls become UwProject.walls */
/* A new scene: a copy of scene `copy_from` (-1 = the one being edited, -2 = empty walls). The first call also turns the
   existing design into scene 0 ("默认"). Returns its index. */
int        project_scene_add(UwProject *p, const char *name, int copy_from);
bool       project_scene_remove(UwProject *p, int idx);                /* clips using it fall back to scene 0 */
const UwWall *project_scene_walls(const UwProject *p, int idx);        /* a scene's walls wherever they are right now */
int        project_layer_scene(const UwProject *p, const char *layer_id);   /* the scene a layer id lives in, -1 if nowhere */
void       project_walls_copy(UwWall *dst, const UwWall *src);        /* deep copy into uninitialised walls */

/* ---- joined regions (区域联动) -----------------------------------------------------------------------------------
   A centre side area with `join` shows the neighbouring side wall's background: one picture across both. */
UwWallId   project_join_wall(UwWallId w);                              /* the side wall of w's group (w itself for the centre) */
bool       project_region_joined(const UwProject *p, UwWallId w);     /* side wall or side area that is part of a joined pair */
UwRect     project_join_rect(const UwProject *p, UwWallId w);         /* wall + side area at its design width */
UwRect     project_join_rect_live(const UwProject *p, UwWallId w);    /* the same with the width drawn right now */

/* ---- true corners and corner correction --------------------------------------------------------------------- */
int        project_corner_x(const UwProject *p, int i);               /* 0 left, 1 right */
void       project_detach_corners(UwProject *p);                       /* corners that sat on a split keep their place when the split moves */
void       project_defaults_warp(UwWarp *w);
void       project_warp_params(const UwProject *p, UwWarpParams *out);
f32        project_warp_scale(const UwWarpParams *wp, f32 x);         /* vertical scale about the eye level at canvas x */
f32        project_warp_y(const UwWarpParams *wp, f32 x, f32 y);      /* canvas y -> where it is shown */
f32        project_unwarp_y(const UwWarpParams *wp, f32 x, f32 y);    /* shown y -> canvas y (touches, sampling) */
/* The picture rect the side areas follow for one clip (asset size when no frame size is known: fw / fh = 0). */
UwRect     project_bars_clip_rect(const UwProject *p, const UwClip *c, int fw, int fh);
f32        project_bars_ease(int ease, f32 x);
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
int        project_clip_at(const UwProject *p, f64 t);        /* the clip playing at t (the incoming one during an overlap), -1 without clips */

/* Effective layer time range on the timeline (resolves anchors & "whole timeline"). */
void       project_layer_range(const UwProject *p, const UwLayer *l, f64 *start, f64 *end);

const char *project_wall_name(UwWallId w);

/* Interactive content: the project carries scripts (interactive components or director scripts). */
bool       project_has_scripts(const UwProject *p);
UwAsset   *project_find_script(const UwProject *p, const char *id_or_name);   /* script asset by id or file name */

#endif
