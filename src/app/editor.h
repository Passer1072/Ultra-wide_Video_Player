/* Editor application state and operations (shared by the UI, the Command API and the AI agent). */
#ifndef UW_EDITOR_H
#define UW_EDITOR_H

#include "../project/project.h"
#include "../project/project_json.h"
#include "../engine/playback.h"
#include "../compose/compose.h"
#include "../compose/layers.h"
#include "../ui/ui.h"

typedef enum SelKind { SEL_NONE, SEL_WALL, SEL_CLIP, SEL_LAYER, SEL_ASSET, SEL_TCLIP, SEL_FILL } SelKind;   /* TCLIP: clip on V2.. / A2..;
                         FILL: the blur extension (模糊扩展) beside a clip's picture on the centre wall, sel_id = the clip */

typedef struct Thumb {
    UwId asset;
    GfxTexture tex;
    bool failed;
} Thumb;

typedef struct UndoStack {
    char **undo;      /* vec of JSON snapshots */
    char **redo;
} UndoStack;

typedef struct Editor {
    UwProject *proj;
    char *path;               /* .uwv path, NULL = never saved */
    bool dirty;
    void *package;            /* open package handle (blobs) */

    /* selection */
    SelKind sel;
    UwWallId sel_wall;
    UwId sel_id;
    bool sel_from_list;       /* the layer was picked in the layer list / timeline: canvas drags move it wherever they start */

    /* UI state */
    bool pro;
    int  left_tab;
    bool ai_open;
    bool show_guides;
    int  focus_wall;          /* wall shown in the focus view */
    f32  tl_zoom;             /* px per second (dp) in the pro timeline, 0 = fit */
    f32  tl_scroll;
    bool want_play_fullscreen;
    bool want_quit;

    /* runtime */
    Playback *pb;
    Composer *comp;
    GfxTarget canvas;
    bool canvas_dirty;
    bool media_dirty;
    f64  preview_t;
    Thumb *thumbs;            /* vec */

    /* change tracking / undo */
    UndoStack undo;
    char *clean_json;         /* project state before the current gesture */
    bool gesture_open;
    f64  last_change;
    int  ai_txn;              /* >0 while an AI turn groups changes */

    /* status line */
    char status[256];
    UwWindow *win;
} Editor;

extern Editor *E;

/* lifecycle */
void editor_init(UwProject *initial, const char *path);
void editor_shutdown(void);
int  editor_run(const char *open_path);
int  editor_shot(const char *open_path, int w, int h, f32 scale, bool dark, const char *out, int sel_kind);

/* change tracking - call after mutating E->proj directly */
void editor_changed(bool media_changed);
void editor_commit(void);                     /* close the current gesture now */
void editor_set_corners(int left, int right);  /* true wall corners (canvas x); 0 = at the split */
/* Scenes: the canvas shows (and edits) the scene of the clip under the playhead. */
void editor_scene_follow(void);                /* every frame */
void editor_scene_select(int idx);             /* edit this scene until the playhead enters another clip */
int  editor_scene_new_for_clip(int clip_index, const char *name);   /* a copy of the current design, used by that clip; returns its index */
/* Whole-screen transition of a clip into the next one: a built-in name, "custom" + code, or "" for none. */
void editor_clip_set_screen_fx(UwClip *c, const char *name, const char *code);
/* Removes the background of an image layer's picture: a new picture asset with transparency replaces the layer's
   (the original stays in the project). method: 0 auto, 1 plain colour, 2 AI model; tolerance 0 = default.
   summary gets what was done ("AI 抠图，去掉了 63% 的画面"). One undo step. */
bool editor_layer_cutout(const char *layer_id, int method, f32 tolerance, char *summary, size_t sn, char *err, size_t errn);
/* One-click recolour: picks solid / colourise from the picture (transparent pictures become solid). */
bool editor_layer_recolor(const char *layer_id, UwColor c, f32 amount, int mode /* -1 auto */);
void editor_undo(void);
void editor_redo(void);
bool editor_can_undo(void);
bool editor_can_redo(void);
void editor_txn_begin(void);                  /* group many changes into one undo step */
void editor_txn_end(void);
void editor_replace_project(UwProject *p, bool keep_time);

/* selection */
void editor_select(SelKind k, UwWallId wall, const char *id);
UwLayer *editor_sel_layer(UwWallId *wall);
UwClip  *editor_sel_clip(int *index);
UwAsset *editor_sel_asset(void);

/* operations */
int      editor_import(char **paths, int n, bool add_videos_to_playlist);   /* returns imported count */
void     editor_import_quiet(bool quiet);                 /* suppress the "imported" toast (library / templates) */
UwClip  *editor_add_clip(const char *asset_id, int index);
/* extra tracks (V2.. overlay videos, A2.. audio) */
UwTrack *editor_add_track(UwTrackKind kind);
bool     editor_delete_track(const char *id);                 /* with its clips */
UwTrackClip *editor_add_tclip(const char *track_id, const char *asset_id, f64 start);
bool     editor_delete_tclip(const char *id);
UwTrackClip *editor_split_tclip(const char *id, f64 t);        /* t = timeline time; returns the second half */
UwTrackClip *editor_duplicate_tclip(const char *id);          /* copy right behind the original */
UwClip  *editor_split_clip(const char *id, f64 t);            /* playlist clip at timeline time t; returns the second half */
bool     editor_split_at_playhead(void);                       /* the selected clip (V1 or a track); toasts when it cannot */
UwTrackClip *editor_sel_tclip(void);
UwTrack *editor_track_for(UwTrackKind kind);                   /* first track of that kind (created if missing) */
bool     editor_remove_clip(const char *id);
bool     editor_move_clip(const char *id, int new_index);
/* Region locked (UwRegionMode): no template changes, no edits. guard() also tells the user. */
bool editor_region_locked(UwWallId w);
bool editor_region_guard(UwWallId w);
/* move a layer to another region (keeps its place on the canvas, goes on top there); NULL + toast when not possible */
UwLayer *editor_move_layer_to(const char *id, UwWallId target, bool quiet);
UwLayer *editor_add_layer(UwWallId wall, UwLayerType type, const char *asset_id, const char *text);
bool     editor_delete_layer(const char *id);
UwLayer *editor_duplicate_layer(const char *id);
bool     editor_move_layer(const char *id, int delta);    /* z-order within its wall */
bool     editor_delete_asset(const char *id);
bool     editor_asset_available(const UwAsset *a);       /* its data is in the package or its file exists */
bool     editor_relink_asset(const char *id, const char *path);   /* "替换文件…" */
void     editor_set_split(int a, int b);
/* video frame on the centre wall: fractions of the centre wall, NULL = automatic. Side-area layouts follow. */
void     editor_set_video_frame(const f32 *fr);
void     editor_set_video_frame_rect(UwRect r);
void     editor_apply_template(int which);                /* 0 enterprise 1 immersive 2 minimal */
struct UwVenue;
void     editor_apply_venue(const struct UwVenue *v);     /* geometry + proportional layer retarget, one undo step */
const UwAsset *editor_asset_for_layer_default(UwAssetType type);

/* files */
bool editor_new(void);
bool editor_open(const char *path);
bool editor_save(bool save_as);
bool editor_save_to(const char *path);
bool editor_confirm_discard(void);

/* playback helpers */
void editor_seek(f64 t);
f64  editor_time(void);
bool editor_playing(void);
void editor_toggle_play(void);
void editor_play_fullscreen(void);

/* thumbnails */
ID3D11ShaderResourceView *editor_thumb(const char *asset_id, int *w, int *h);

/* UI */
void editor_build_ui(int w, int h);
void editor_render_canvas_now(bool settled);
void editor_debug_compose(f64 *cpu_ms, f64 *gpu_ms, i64 *count);   /* last canvas compose: CPU submit ms, GPU ms; total count */  /* compose E->canvas now; settled = skip entrance animations (baking) */
void editor_status(const char *fmt, ...);

#endif
