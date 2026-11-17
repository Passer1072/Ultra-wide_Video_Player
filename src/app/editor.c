#include "editor.h"
#include "app_mode.h"
#include "player_app.h"
#include "ui_host.h"
#include "../project/package.h"
#include "../platform/dialogs.h"
#include "../gfx/image.h"
#include "../project/refl.h"
#include "../compose/layers.h"
#include "../vision/cutout.h"
#include "stb_image_write.h"
#include "../media/audio_out.h"
#include "settings.h"
#include "editor_ui.h"
#include "venue_adjust.h"
#include "live_link.h"
#include "debug_overlay.h"
#include "../project/venue.h"
#include "library.h"
#ifdef UW_HAS_AI
#include "../ai/agent.h"
#include "../ai/ai_sessions.h"
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

Editor *E;
static Editor g_editor;
/* debug: canvas composition cost (editor_debug_compose) */
static GfxTimer s_compose_gpu;
static f64 s_compose_cpu_ms;
static i64 s_compose_count;

#define UNDO_LIMIT 200

/* ---- status ------------------------------------------------------------------------------- */
void editor_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(E->status, sizeof E->status, fmt, ap);
    va_end(ap);
    ui_request_redraw();
}

/* ---- change tracking & undo ------------------------------------------------------------------- */
static char *snapshot(void) {
    char *s = project_to_json(E->proj, true);
    char *c = uw_strdup(s);
    free(s);
    return c;
}

static void clear_vec_strings(char ***v) {
    for (size_t i = 0; i < uw_vec_len(*v); i++) uw_free((*v)[i]);
    uw_vec_free(*v);
}

static void reset_history(void) {
    clear_vec_strings(&E->undo.undo);
    clear_vec_strings(&E->undo.redo);
    uw_free(E->clean_json);
    E->clean_json = snapshot();
    E->gesture_open = false;
}

void editor_changed(bool media_changed) {
    if (!E->gesture_open && E->ai_txn == 0) {
        /* first change of a gesture: remember the state before it */
        if (E->clean_json) {
            uw_vec_push(E->undo.undo, E->clean_json);
            E->clean_json = NULL;
            if (uw_vec_len(E->undo.undo) > UNDO_LIMIT) {
                uw_free(E->undo.undo[0]);
                uw_vec_remove(E->undo.undo, 0);
            }
        }
        clear_vec_strings(&E->undo.redo);
        E->gesture_open = true;
    }
    E->dirty = true;
    E->last_change = uw_time_now();
    E->canvas_dirty = true;
    if (media_changed) E->media_dirty = true;
    if (E->pb) playback_set_project(E->pb, E->proj, false);
    ui_request_redraw();
}

void editor_commit(void) {
    if (!E->gesture_open || E->ai_txn > 0) return;
    E->gesture_open = false;
    uw_free(E->clean_json);
    E->clean_json = snapshot();
}

void editor_txn_begin(void) {
    if (E->ai_txn++ == 0) {
        editor_commit();
        if (E->clean_json) {
            uw_vec_push(E->undo.undo, E->clean_json);
            E->clean_json = NULL;
        }
        clear_vec_strings(&E->undo.redo);
        E->gesture_open = true;
    }
}

void editor_txn_end(void) {
    if (E->ai_txn > 0 && --E->ai_txn == 0) {
        E->gesture_open = false;
        uw_free(E->clean_json);
        E->clean_json = snapshot();
    }
}

static void restore_json(const char *json) {
    UwProject *p = project_from_json(json, strlen(json), NULL, 0);
    if (!p) return;
    editor_replace_project(p, true);
}

void editor_replace_project(UwProject *p, bool keep_time) {
    f64 t = editor_time();
    UwProject *old = E->proj;
    E->proj = p;
    if (E->pb) {
        playback_set_project(E->pb, p, true);
        if (keep_time) playback_seek(E->pb, UW_MIN(t, project_timeline_duration(p) - 0.01));
    }
    project_free(old);
    if (!keep_time) { E->tl_zoom = 0; E->tl_scroll = 0; }   /* another project: show the whole timeline */
    E->canvas_dirty = true;
    E->media_dirty = false;
    /* drop a selection that no longer exists */
    if (E->sel == SEL_LAYER && !project_find_layer(p, E->sel_id, NULL, NULL)) E->sel = SEL_NONE;
    if ((E->sel == SEL_CLIP || E->sel == SEL_FILL) && !project_find_clip(p, E->sel_id, NULL)) E->sel = SEL_NONE;
    if (E->sel == SEL_TCLIP && !project_find_tclip(p, E->sel_id, NULL)) E->sel = SEL_NONE;
    if (E->sel == SEL_ASSET && !project_find_asset(p, E->sel_id)) E->sel = SEL_NONE;
    ui_request_redraw();
}

bool editor_can_undo(void) { return uw_vec_len(E->undo.undo) > 0 || E->gesture_open; }
bool editor_can_redo(void) { return uw_vec_len(E->undo.redo) > 0; }

void editor_undo(void) {
    editor_commit();
    if (!uw_vec_len(E->undo.undo)) return;
    char *prev = uw_vec_pop(E->undo.undo);
    uw_vec_push(E->undo.redo, snapshot());
    restore_json(prev);
    uw_free(E->clean_json);
    E->clean_json = prev;
    E->dirty = true;
    editor_status("已撤销");
}

void editor_redo(void) {
    editor_commit();
    if (!uw_vec_len(E->undo.redo)) return;
    char *next = uw_vec_pop(E->undo.redo);
    uw_vec_push(E->undo.undo, snapshot());
    restore_json(next);
    uw_free(E->clean_json);
    E->clean_json = next;
    E->dirty = true;
    editor_status("已重做");
}

/* ---- selection ---------------------------------------------------------------------------------- */
void editor_select(SelKind k, UwWallId wall, const char *id) {
    E->sel_from_list = false;              /* the layer list / timeline set it again after calling this */
    E->sel = k;
    E->sel_wall = wall;
    snprintf(E->sel_id, UW_ID_LEN, "%s", id ? id : "");
    if (k == SEL_WALL || k == SEL_LAYER) E->focus_wall = uw_region_is_bar(wall) ? UW_WALL_CENTER : (int)wall;
    ui_request_redraw();
}

UwLayer *editor_sel_layer(UwWallId *wall) {
    if (E->sel != SEL_LAYER) return NULL;
    return project_find_layer(E->proj, E->sel_id, wall, NULL);
}
UwClip *editor_sel_clip(int *index) {
    if (E->sel != SEL_CLIP) return NULL;
    return project_find_clip(E->proj, E->sel_id, index);
}
UwAsset *editor_sel_asset(void) {
    if (E->sel != SEL_ASSET) return NULL;
    return project_find_asset(E->proj, E->sel_id);
}
UwTrackClip *editor_sel_tclip(void) {
    if (E->sel != SEL_TCLIP) return NULL;
    return project_find_tclip(E->proj, E->sel_id, NULL);
}

/* ---- extra tracks ------------------------------------------------------------------------------------- */
UwTrack *editor_add_track(UwTrackKind kind) {
    UwTrack t;
    memset(&t, 0, sizeof t);
    project_new_id(E->proj, "t", t.id);
    t.kind = kind;
    t.volume = 1.0f;
    uw_vec_push(E->proj->tracks, t);
    editor_changed(true);
    return &E->proj->tracks[uw_vec_len(E->proj->tracks) - 1];
}

UwTrack *editor_track_for(UwTrackKind kind) {
    for (size_t i = 0; i < uw_vec_len(E->proj->tracks); i++) if (E->proj->tracks[i].kind == kind) return &E->proj->tracks[i];
    return editor_add_track(kind);
}

bool editor_delete_track(const char *id) {
    int ti;
    if (!project_find_track(E->proj, id, &ti)) return false;
    for (size_t i = uw_vec_len(E->proj->tclips); i-- > 0;)
        if (!strcmp(E->proj->tclips[i].track, id)) uw_vec_remove(E->proj->tclips, i);
    uw_vec_remove(E->proj->tracks, (size_t)ti);
    if (E->sel == SEL_TCLIP && !project_find_tclip(E->proj, E->sel_id, NULL)) E->sel = SEL_NONE;
    editor_changed(true);
    return true;
}

UwTrackClip *editor_add_tclip(const char *track_id, const char *asset_id, f64 start) {
    const UwTrack *t = project_find_track(E->proj, track_id, NULL);
    const UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!t || !a) return NULL;
    if (t->kind == UW_TRACK_AUDIO && a->type != UW_ASSET_AUDIO && (a->type != UW_ASSET_VIDEO || !a->info.has_audio)) return NULL;
    if (t->kind == UW_TRACK_VIDEO && a->type != UW_ASSET_VIDEO && a->type != UW_ASSET_IMAGE) return NULL;
    UwTrackClip c;
    project_defaults_tclip(&c);
    project_new_id(E->proj, "k", c.id);
    snprintf(c.track, UW_ID_LEN, "%s", track_id);
    snprintf(c.asset, UW_ID_LEN, "%s", asset_id);
    c.start = UW_MAX(start, 0.0);
    if (a->type == UW_ASSET_IMAGE) c.out = 5.0;   /* stills: 5 s by default */
    uw_vec_push(E->proj->tclips, c);
    editor_changed(true);
    return &E->proj->tclips[uw_vec_len(E->proj->tclips) - 1];
}

bool editor_delete_tclip(const char *id) {
    int i;
    if (!project_find_tclip(E->proj, id, &i)) return false;
    uw_vec_remove(E->proj->tclips, (size_t)i);
    if (E->sel == SEL_TCLIP && !strcmp(E->sel_id, id)) E->sel = SEL_NONE;
    editor_changed(true);
    return true;
}

UwTrackClip *editor_split_tclip(const char *id, f64 t) {
    int i;
    UwTrackClip *c = project_find_tclip(E->proj, id, &i);
    if (!c) return NULL;
    f64 d = project_tclip_duration(E->proj, c), local = t - c->start;
    if (local <= 0.05 || local >= d - 0.05) return NULL;
    UwTrackClip b = *c;
    project_new_id(E->proj, "k", b.id);
    f64 media_end = c->in + d;
    c->out = c->in + local;
    c->fade_out = 0;
    b.start = c->start + local;
    b.in = c->in + local;
    b.out = media_end;
    b.fade_in = 0;
    uw_vec_insert(E->proj->tclips, (size_t)i + 1, b);
    editor_changed(true);
    return &E->proj->tclips[i + 1];
}

UwTrackClip *editor_duplicate_tclip(const char *id) {
    int i;
    UwTrackClip *c = project_find_tclip(E->proj, id, &i);
    if (!c) return NULL;
    UwTrackClip b = *c;
    project_new_id(E->proj, "k", b.id);
    b.start = c->start + project_tclip_duration(E->proj, c);   /* right behind the original */
    uw_vec_insert(E->proj->tclips, (size_t)i + 1, b);
    editor_changed(true);
    return &E->proj->tclips[i + 1];
}

/* split a playlist clip (V1) at timeline time t: two clips of the same asset that play back to back */
UwClip *editor_split_clip(const char *id, f64 t) {
    int i;
    UwClip *c = project_find_clip(E->proj, id, &i);
    if (!c) return NULL;
    f64 s = project_clip_start(E->proj, i), d = project_clip_duration(E->proj, c), local = t - s;
    if (local <= 0.1 || local >= d - 0.1) return NULL;
    UwClip b = *c;                       /* keeps the original out point (0 = to the end) and the transition into the next clip */
    project_new_id(E->proj, "c", b.id);
    b.in = c->in + local;
    c->out = c->in + local;
    c->transition = UW_TR_CUT;          /* the two halves meet without a transition */
    c->transition_dur = 0;
    uw_vec_insert(E->proj->clips, (size_t)i + 1, b);
    editor_changed(true);
    return &E->proj->clips[i + 1];
}

bool editor_split_at_playhead(void) {
    f64 t = editor_time();
    if (E->sel == SEL_TCLIP) {
        UwTrackClip *b = editor_split_tclip(E->sel_id, t);
        if (!b) { ui_toast(UI_TOAST_INFO, "播放头不在选中的片段内部"); return false; }
        editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id);
        editor_commit();
        return true;
    }
    if (E->sel == SEL_CLIP) {
        UwClip *b = editor_split_clip(E->sel_id, t);
        if (!b) { ui_toast(UI_TOAST_INFO, "播放头不在选中的片段内部"); return false; }
        editor_select(SEL_CLIP, UW_WALL_CENTER, b->id);
        editor_commit();
        return true;
    }
    ui_toast(UI_TOAST_INFO, "先在时间轴上选中要拆分的片段，再把播放头移到切点");
    return false;
}

/* ---- thumbnails ---------------------------------------------------------------------------------- */
ID3D11ShaderResourceView *editor_thumb(const char *asset_id, int *w, int *h) {
    for (size_t i = 0; i < uw_vec_len(E->thumbs); i++) {
        Thumb *t = &E->thumbs[i];
        if (strcmp(t->asset, asset_id) == 0) {
            if (t->failed) return NULL;
            if (w) *w = t->tex.w;
            if (h) *h = t->tex.h;
            return t->tex.srv;
        }
    }
    const UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a) return NULL;
    Thumb th;
    memset(&th, 0, sizeof th);
    snprintf(th.asset, UW_ID_LEN, "%s", asset_id);
    if (a->type == UW_ASSET_IMAGE) {
        GfxTexture *tex = layers_image(composer_res(E->comp), E->proj, asset_id);
        if (tex) {
            /* share the layer texture (do not release twice): copy the handles with an extra ref */
            th.tex = *tex;
            ID3D11Texture2D_AddRef(th.tex.tex);
            ID3D11ShaderResourceView_AddRef(th.tex.srv);
        } else th.failed = true;
    } else if (a->type == UW_ASSET_VIDEO) {
        u8 *rgba;
        int tw, tht;
        UwMediaIo io;
        const char *path;
        bool have_io = asset_media_io(a, &io, &path);
        f64 at = a->info.duration > 4 ? 1.5 : 0;
        if (have_io && media_thumbnail(path, path ? NULL : &io, at, 320, 180, &rgba, &tw, &tht)) {
            gfx_texture_create_rgba8(&th.tex, tw, tht, rgba, tw * 4, false);
            uw_free(rgba);
        } else th.failed = true;
        if (have_io && !path && io.close) { /* io ownership was not taken by thumbnail */ }
    } else {
        th.failed = true;
    }
    uw_vec_push(E->thumbs, th);
    if (th.failed) return NULL;
    if (w) *w = th.tex.w;
    if (h) *h = th.tex.h;
    return th.tex.srv;
}

static void thumbs_clear(void) {
    for (size_t i = 0; i < uw_vec_len(E->thumbs); i++) gfx_texture_release(&E->thumbs[i].tex);
    uw_vec_clear(E->thumbs);
}

/* ---- operations ------------------------------------------------------------------------------------- */
static UwAssetType kind_of(const char *path, const MediaInfo *mi) {
    if (uw_is_media_ext(path, UW_FILES_FONT)) return UW_ASSET_FONT;
    if (uw_is_media_ext(path, UW_FILES_IMAGE)) return UW_ASSET_IMAGE;
    if (mi && mi->is_image) return UW_ASSET_IMAGE;
    if (mi && mi->has_video) return UW_ASSET_VIDEO;
    return UW_ASSET_AUDIO;
}

static void autosave_clear(void);
static bool s_import_quiet;
void editor_import_quiet(bool q) { s_import_quiet = q; }

int editor_import(char **paths, int n, bool add_videos) {
    int count = 0;
    bool any_video = false;
    for (int i = 0; i < n; i++) {
        const char *path = paths[i];
        if (!uw_is_media_ext(path, UW_FILES_MEDIA)) {
            ui_toast(UI_TOAST_WARNING, "不支持的文件类型: %s", uw_path_filename(path));
            continue;
        }
        UwAsset a;
        memset(&a, 0, sizeof a);
        MediaInfo mi;
        memset(&mi, 0, sizeof mi);
        bool font = uw_is_media_ext(path, UW_FILES_FONT);
        bool image = uw_is_media_ext(path, UW_FILES_IMAGE);
        if (!font && !image && !media_probe(path, NULL, &mi)) {
            ui_toast(UI_TOAST_ERROR, "无法读取: %s", uw_path_filename(path));
            continue;
        }
        a.type = kind_of(path, &mi);
        if (a.type == UW_ASSET_IMAGE) {
            int w, h;
            u8 *px;
            if (!image_load_rgba(path, &w, &h, &px)) {
                ui_toast(UI_TOAST_ERROR, "无法读取图片: %s", uw_path_filename(path));
                continue;
            }
            uw_free(px);
            a.img_w = w;
            a.img_h = h;
            mi.width = w;
            mi.height = h;
            mi.is_image = true;
        }
        project_new_id(E->proj, a.type == UW_ASSET_VIDEO ? "v" : a.type == UW_ASSET_IMAGE ? "img" : a.type == UW_ASSET_FONT ? "font" : "aud", a.id);
        a.name = uw_strdup(uw_path_filename(path));
        a.src_path = uw_strdup(path);
        a.size = uw_file_size(path);
        a.info = mi;
        uw_vec_push(E->proj->assets, a);
        count++;
        if (a.type == UW_ASSET_VIDEO && add_videos) {
            editor_add_clip(a.id, -1);
            any_video = true;
        }
    }
    if (count) {
        editor_changed(any_video);
        editor_commit();
        if (!s_import_quiet) ui_toast(UI_TOAST_SUCCESS, "已导入 %d 个素材", count);
    }
    return count;
}

/* Region widths can change (split, video frame, first clip's aspect): layouts follow proportionally - positions
   scale with the width (a centred title stays centred), sizes stay, full-wall effects stay full. */
static void regions_snapshot(UwRect old[UW_REGION_COUNT]) {
    for (int w = 0; w < UW_REGION_COUNT; w++) old[w] = project_wall_rect_design(E->proj, (UwWallId)w);
}

static void regions_relayout(const UwRect old[UW_REGION_COUNT]) {
    UwProject *p = E->proj;
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        UwRect nr = project_wall_rect_design(p, (UwWallId)w);
        if (old[w].w < 1 || nr.w < 1 || fabsf(nr.w - old[w].w) < 0.01f) continue;
        f32 sx = nr.w / old[w].w;
        UwLayer *ls = p->walls[w].layers;
        for (size_t i = 0; i < uw_vec_len(ls); i++) {
            ls[i].x *= sx;
            if (ls[i].type == UW_LAYER_EFFECT && fabsf(ls[i].w - old[w].w) < 2.0f) ls[i].w = nr.w;
            for (size_t k = 0; k < uw_vec_len(ls[i].keys[UW_PROP_X]); k++) ls[i].keys[UW_PROP_X][k].v *= sx;
        }
    }
}

void editor_set_video_frame(const f32 *fr) {
    UwRect old[UW_REGION_COUNT];
    regions_snapshot(old);
    if (fr) {
        for (int k = 0; k < 4; k++) E->proj->vframe[k] = fr[k];
        E->proj->vframe[2] = UW_MAX(E->proj->vframe[2], 0.01f);
        E->proj->vframe[3] = UW_MAX(E->proj->vframe[3], 0.01f);
    } else memset(E->proj->vframe, 0, sizeof E->proj->vframe);
    regions_relayout(old);
    editor_changed(false);
}

void editor_set_video_frame_rect(UwRect r) {
    f32 fr[4];
    project_rect_frac(E->proj, r, fr);
    editor_set_video_frame(fr);
}

UwClip *editor_add_clip(const char *asset_id, int index) {
    UwRect old[UW_REGION_COUNT];
    regions_snapshot(old);
    const UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a || a->type != UW_ASSET_VIDEO) return NULL;
    UwClip c;
    memset(&c, 0, sizeof c);
    project_new_id(E->proj, "c", c.id);
    snprintf(c.asset, UW_ID_LEN, "%s", asset_id);
    c.fit = UW_FIT_CONTAIN;
    c.scale = 1.0f;
    c.volume = 1.0f;
    c.transition = UW_TR_CROSSFADE;
    c.transition_dur = 1.0;
    c.fill = E->proj->fill;
    size_t n = uw_vec_len(E->proj->clips);
    if (index < 0 || (size_t)index > n) index = (int)n;
    uw_vec_insert(E->proj->clips, (size_t)index, c);
    regions_relayout(old);   /* the first clip decides the automatic video frame */
    editor_changed(true);
    return &E->proj->clips[index];
}

bool editor_remove_clip(const char *id) {
    int idx;
    if (!project_find_clip(E->proj, id, &idx)) return false;
    UwRect old[UW_REGION_COUNT];
    regions_snapshot(old);
    uw_vec_remove(E->proj->clips, (size_t)idx);
    regions_relayout(old);
    if ((E->sel == SEL_CLIP || E->sel == SEL_FILL) && !strcmp(E->sel_id, id)) E->sel = SEL_NONE;
    editor_changed(true);
    return true;
}

bool editor_move_clip(const char *id, int ni) {
    int idx;
    UwClip *c = project_find_clip(E->proj, id, &idx);
    if (!c) return false;
    int n = (int)uw_vec_len(E->proj->clips);
    ni = UW_CLAMP(ni, 0, n - 1);
    if (ni == idx) return true;
    UwRect old[UW_REGION_COUNT];
    regions_snapshot(old);
    UwClip tmp = *c;
    uw_vec_remove(E->proj->clips, (size_t)idx);
    uw_vec_insert(E->proj->clips, (size_t)ni, tmp);
    regions_relayout(old);
    editor_changed(true);
    return true;
}

const UwAsset *editor_asset_for_layer_default(UwAssetType type) {
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++)
        if (E->proj->assets[i].type == type) return &E->proj->assets[i];
    return NULL;
}

bool editor_region_locked(UwWallId w) {
    return E && (int)w >= 0 && w < UW_REGION_COUNT && E->proj->walls[w].mode == UW_REGION_LOCKED;
}

bool editor_region_guard(UwWallId w) {
    if (!editor_region_locked(w)) return true;
    ui_toast(UI_TOAST_WARNING, "「%s」已锁定，不能修改。可在它的属性面板“模板”分组中解锁。", project_wall_name(w));
    return false;
}

UwLayer *editor_add_layer(UwWallId wall, UwLayerType type, const char *asset_id, const char *text) {
    if ((int)wall < 0 || wall >= UW_REGION_COUNT) return NULL;
    UwRect wr = project_wall_rect(E->proj, wall);
    UwLayer l;
    project_defaults_layer(&l, type);
    project_new_id(E->proj, "L", l.id);
    l.x = wr.w * 0.5f;
    l.y = wr.h * 0.5f;
    static const char *names[] = { "图片", "文字", "视频", "动效", "形状", "互动组件" };
    l.name = uw_strdup(names[type]);
    switch (type) {
    case UW_LAYER_TEXT:
        l.text.text = uw_strdup(text && text[0] ? text : "双击编辑文字");
        l.text.font = uw_strdup("Noto Sans SC");
        l.anim_in = UW_IN_FADE;
        uw_free(l.name);
        l.name = uw_strdup(text && text[0] ? text : "文字");
        break;
    case UW_LAYER_IMAGE:
    case UW_LAYER_VIDEO: {
        const UwAsset *a = asset_id ? project_find_asset(E->proj, asset_id) : NULL;
        if (a) {
            snprintf(l.asset, UW_ID_LEN, "%s", a->id);
            f32 iw = (f32)(a->img_w ? a->img_w : a->info.width), ih = (f32)(a->img_h ? a->img_h : a->info.height);
            if (iw <= 0 || ih <= 0) { iw = 400; ih = 300; }
            f32 maxw = wr.w * 0.6f, maxh = wr.h * 0.35f;
            f32 sc = UW_MIN(maxw / iw, maxh / ih);
            l.w = iw * sc;
            l.h = ih * sc;
            uw_free(l.name);
            l.name = uw_strdup(a->name ? a->name : names[type]);
        } else {
            l.w = 400;
            l.h = 240;
        }
        l.fit = UW_FIT_CONTAIN;
        l.anim_in = UW_IN_FADE;
        break;
    }
    case UW_LAYER_EFFECT:
        l.w = wr.w;
        l.h = wr.h;
        l.effect = UW_FX_PARTICLES;
        l.blend = UW_BLEND_SCREEN;
        break;
    case UW_LAYER_SHAPE:
        l.w = wr.w * 0.6f;
        l.h = 280;
        break;
    case UW_LAYER_SCRIPT: {       /* interactive component: fills the region unless the script suggests a size */
        const UwAsset *a = asset_id ? project_find_asset(E->proj, asset_id) : NULL;
        if (a) {
            snprintf(l.asset, UW_ID_LEN, "%s", a->id);
            uw_free(l.name);
            l.name = uw_strdup(a->name ? a->name : names[type]);
        }
        l.w = wr.w;
        l.h = wr.h;
        break;
    }
    default: break;
    }
    uw_vec_push(E->proj->walls[wall].layers, l);
    UwLayer *res = &E->proj->walls[wall].layers[uw_vec_len(E->proj->walls[wall].layers) - 1];
    editor_select(SEL_LAYER, wall, res->id);
    editor_changed(false);
    return res;
}

UwLayer *editor_move_layer_to(const char *id, UwWallId target, bool quiet) {
    UwProject *p = E->proj;
    UwWallId w;
    int idx;
    UwLayer *l = project_find_layer(p, id, &w, &idx);
    if (!l || (int)target < 0 || target >= UW_REGION_COUNT) return NULL;
    if (target == w) return l;
    const char *why = NULL;
    if (project_region_source(p, target) != target) why = "它跟随另一侧（左右联动），不能单独放图层";
    else if (editor_region_locked(target) || editor_region_locked(w)) why = "区域已锁定";
    else if (project_wall_rect(p, target).w < 1) why = "这个区域现在没有宽度";
    if (why) {
        if (!quiet) ui_toast(UI_TOAST_WARNING, "不能移到「%s」：%s", project_wall_name(target), why);
        return NULL;
    }
    UwRect a = project_wall_rect(p, w), b = project_wall_rect(p, target);
    editor_changed(false);
    UwLayer moved = *l;                   /* owns its strings: removed from the old vec without freeing */
    uw_vec_remove(p->walls[w].layers, (size_t)idx);
    moved.x += a.x - b.x;                 /* same place on the canvas */
    moved.y += a.y - b.y;
    if (moved.x < 0 || moved.x > b.w) moved.x = b.w * 0.5f;    /* that place is not in the new region: its middle */
    if (moved.y < 0 || moved.y > b.h) moved.y = b.h * 0.5f;
    moved.from_template = false;          /* re-applying a template must not remove it from its new region */
    moved.role[0] = 0;
    uw_vec_push(p->walls[target].layers, moved);
    bool from_list = E->sel_from_list;
    editor_select(SEL_LAYER, target, id);
    E->sel_from_list = from_list;
    return &p->walls[target].layers[uw_vec_len(p->walls[target].layers) - 1];
}

bool editor_delete_layer(const char *id) {
    UwWallId w;
    int idx;
    UwLayer *l = project_find_layer(E->proj, id, &w, &idx);
    if (!l) return false;
    project_layer_free(l);
    uw_vec_remove(E->proj->walls[w].layers, (size_t)idx);
    if (E->sel == SEL_LAYER && !strcmp(E->sel_id, id)) editor_select(SEL_WALL, w, NULL);
    editor_changed(false);
    return true;
}

UwLayer *editor_duplicate_layer(const char *id) {
    UwWallId w;
    int idx;
    UwLayer *l = project_find_layer(E->proj, id, &w, &idx);
    if (!l) return NULL;
    /* deep copy through JSON so owned strings / keys are duplicated */
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(doc, layer_to_json(doc, l));
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    yyjson_doc *d = yyjson_read(s, strlen(s), 0);
    UwLayer c;
    project_defaults_layer(&c, l->type);
    layer_from_json(&c, yyjson_doc_get_root(d), NULL, 0);
    yyjson_doc_free(d);
    free(s);
    project_new_id(E->proj, "L", c.id);
    c.x += 40;
    c.y += 40;
    char *nm = uw_fmt("%s 副本", c.name ? c.name : "图层");
    uw_free(c.name);
    c.name = nm;
    uw_vec_insert(E->proj->walls[w].layers, (size_t)idx + 1, c);
    UwLayer *res = &E->proj->walls[w].layers[idx + 1];
    editor_select(SEL_LAYER, w, res->id);
    editor_changed(false);
    return res;
}

bool editor_move_layer(const char *id, int delta) {
    UwWallId w;
    int idx;
    UwLayer *l = project_find_layer(E->proj, id, &w, &idx);
    if (!l) return false;
    int n = (int)uw_vec_len(E->proj->walls[w].layers);
    int ni = UW_CLAMP(idx + delta, 0, n - 1);
    if (ni == idx) return true;
    UwLayer tmp = *l;
    uw_vec_remove(E->proj->walls[w].layers, (size_t)idx);
    uw_vec_insert(E->proj->walls[w].layers, (size_t)ni, tmp);
    editor_changed(false);
    return true;
}

/* the asset's data can be read: inside the open package, or its source file exists */
bool editor_asset_available(const UwAsset *a) {
    if (!a || a->type == UW_ASSET_SCRIPT) return true;
    if (a->blob && E->package && package_has_blob((UwPackage *)E->package, a->blob)) return true;
    return a->src_path && uw_file_exists(a->src_path);
}

/* point an asset at another file ("替换文件…"): layers, clips and backgrounds that use it follow */
bool editor_relink_asset(const char *id, const char *path) {
    UwAsset *a = project_find_asset(E->proj, id);
    if (!a || !path || !uw_file_exists(path)) return false;
    editor_changed(true);
    uw_free(a->src_path);
    a->src_path = uw_strdup(path);
    uw_free(a->blob);
    a->blob = NULL;               /* embedded again on the next save */
    a->size = uw_file_size(path);
    a->crc = 0;
    if (a->type == UW_ASSET_VIDEO || a->type == UW_ASSET_AUDIO) {
        MediaInfo mi;
        if (media_probe(path, NULL, &mi)) a->info = mi;
    }
    thumbs_clear();
    layers_res_purge(composer_res(E->comp));
    E->media_dirty = true;
    if (E->pb) playback_set_project(E->pb, E->proj, true);
    UW_LOGI("asset %s relinked to %s", id, path);
    return true;
}

bool editor_delete_asset(const char *id) {
    UwAsset *a = project_find_asset(E->proj, id);
    if (!a) return false;
    /* remove dependent clips; layers keep a dangling reference shown as a placeholder */
    for (int i = (int)uw_vec_len(E->proj->clips) - 1; i >= 0; i--)
        if (!strcmp(E->proj->clips[i].asset, id)) uw_vec_remove(E->proj->clips, (size_t)i);
    for (size_t i = 0; i < uw_vec_len(E->thumbs); i++)
        if (!strcmp(E->thumbs[i].asset, id)) { gfx_texture_release(&E->thumbs[i].tex); uw_vec_remove(E->thumbs, i); break; }
    /* director scripts that ran it go with it */
    for (int i = (int)uw_vec_len(E->proj->scripts) - 1; i >= 0; i--)
        if (!strcmp(E->proj->scripts[i].asset, id)) { uw_free(E->proj->scripts[i].params); uw_vec_remove(E->proj->scripts, (size_t)i); }
    bool media = a->type != UW_ASSET_SCRIPT;
    size_t idx = (size_t)(a - E->proj->assets);
    uw_free(a->name);
    uw_free(a->src_path);
    uw_free(a->blob);
    uw_free(a->code);
    uw_vec_remove(E->proj->assets, idx);
    if (E->sel == SEL_ASSET && !strcmp(E->sel_id, id)) E->sel = SEL_NONE;
    editor_changed(media);
    return true;
}

void editor_set_split(int a, int b) {
    UwProject *p = E->proj;
    a = UW_CLAMP(a, 0, p->canvas_w);
    b = UW_CLAMP(b, a, p->canvas_w);
    if (a == p->split[0] && b == p->split[1]) return;
    project_detach_corners(p);          /* the true corners are physical: they stay where they are */
    UwRect old[UW_REGION_COUNT];
    regions_snapshot(old);
    p->split[0] = a;
    p->split[1] = b;
    regions_relayout(old);
    editor_changed(false);
}

static int g_follow_clip = -2;

void editor_scene_follow(void) {
    UwProject *p = E->proj;
    if (!project_scene_count(p)) { g_follow_clip = -2; return; }
    int ci = project_clip_at(p, editor_time());
    if (ci == g_follow_clip) return;
    g_follow_clip = ci;
    if (ci < 0) return;
    int s = project_clip_scene(p, &p->clips[ci]);
    if (s == p->scene_cur) return;
    editor_commit();
    project_scene_activate(p, s);
    if (E->sel == SEL_LAYER && !project_find_layer(p, E->sel_id, NULL, NULL)) E->sel = SEL_NONE;
    E->canvas_dirty = true;
    library_invalidate_previews();
    ui_request_redraw();
}

void editor_scene_select(int idx) {
    UwProject *p = E->proj;
    if (idx < 0 || idx >= project_scene_count(p)) return;
    editor_commit();
    project_scene_activate(p, idx);
    g_follow_clip = project_clip_at(p, editor_time());        /* stays until the playhead enters another clip */
    if (E->sel == SEL_LAYER && !project_find_layer(p, E->sel_id, NULL, NULL)) E->sel = SEL_NONE;
    E->canvas_dirty = true;
    library_invalidate_previews();
    ui_request_redraw();
}

int editor_scene_new_for_clip(int clip_index, const char *name) {
    UwProject *p = E->proj;
    editor_commit();
    int idx = project_scene_add(p, name, -1);
    if (clip_index >= 0 && (size_t)clip_index < uw_vec_len(p->clips)) snprintf(p->clips[clip_index].scene, UW_ID_LEN, "%s", p->scenes[idx].id);
    editor_scene_select(idx);
    editor_changed(true);
    editor_commit();
    return idx;
}

void editor_clip_set_screen_fx(UwClip *c, const char *name, const char *code) {
    if (!c) return;
    const char *in = code && code[0] ? refl_intern(code) : NULL;
    snprintf(c->screen_fx, sizeof c->screen_fx, "%s", in ? "custom" : (name ? name : ""));
    c->screen_code = in;
    if (c->screen_fx[0]) {                 /* the whole-screen transition uses the cross-fade's overlap */
        c->transition = UW_TR_CROSSFADE;
        if (c->transition_dur < 0.1) c->transition_dur = 1.0;
    }
    editor_changed(true);
}

void editor_set_corners(int left, int right) {
    UwProject *p = E->proj;
    left = left <= 0 ? 0 : UW_CLAMP(left, 1, p->canvas_w - 1);
    right = right <= 0 ? 0 : UW_CLAMP(right, 1, p->canvas_w - 1);
    if (left == p->corner[0] && right == p->corner[1]) return;
    p->corner[0] = left;
    p->corner[1] = right;
    editor_changed(false);
}

static void png_sink(void *ctx, void *data, int size) {
    u8 **v = (u8 **)ctx;
    for (int i = 0; i < size; i++) uw_vec_push(*v, ((u8 *)data)[i]);
}

/* straight-alpha RGBA of an image asset (uw_free) */
static u8 *asset_pixels(const UwAsset *a, int *w, int *h) {
    void *data;
    size_t size;
    u8 *px = NULL;
    if (!a || !asset_read_all(a, &data, &size)) return NULL;
    if (!image_load_rgba_mem(data, size, w, h, &px)) px = NULL;
    uw_free(data);
    return px;
}

bool editor_layer_cutout(const char *layer_id, int method, f32 tolerance, char *summary, size_t sn, char *err, size_t errn) {
    UwLayer *l = project_find_layer(E->proj, layer_id, NULL, NULL);
    if (!l || l->type != UW_LAYER_IMAGE) { snprintf(err, errn, "需要一个图片图层"); return false; }
    const UwAsset *a = project_find_asset(E->proj, l->asset);
    int w = 0, h = 0;
    u8 *px = asset_pixels(a, &w, &h);
    if (!px) { snprintf(err, errn, "读不出这张图片"); return false; }
    CutoutInfo ci;
    if (!cutout_run(px, w, h, (CutoutMethod)UW_CLAMP(method, 0, 2), tolerance, &ci, err, errn)) { uw_free(px); return false; }
    u8 *png = NULL;
    stbi_write_png_to_func(png_sink, &png, w, h, 4, px, w * 4);
    uw_free(px);
    char *base = uw_localappdata_dir(), *dir = uw_path_join(base, "cutouts");
    uw_mkdirs(dir);
    char stem[96], nm[160];
    snprintf(stem, sizeof stem, "%s", a->name ? a->name : "图片");
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    snprintf(nm, sizeof nm, "%s_去背景_%08x.png", stem, uw_hash_bytes(png, uw_vec_len(png), 7));
    char *path = uw_path_join(dir, nm);
    bool ok = uw_vec_len(png) > 0 && uw_write_file(path, png, uw_vec_len(png));
    uw_vec_free(png);
    uw_free(base);
    uw_free(dir);
    if (!ok) { uw_free(path); snprintf(err, errn, "保存抠好的图片失败"); return false; }
    editor_commit();
    size_t before = uw_vec_len(E->proj->assets);
    char *one[1] = { path };
    editor_import_quiet(true);
    editor_import(one, 1, false);
    editor_import_quiet(false);
    uw_free(path);
    if (uw_vec_len(E->proj->assets) <= before) { snprintf(err, errn, "导入抠好的图片失败"); return false; }
    l = project_find_layer(E->proj, layer_id, NULL, NULL);          /* the asset list moved */
    if (!l) { snprintf(err, errn, "图层不见了"); return false; }
    snprintf(l->asset, UW_ID_LEN, "%s", E->proj->assets[uw_vec_len(E->proj->assets) - 1].id);
    editor_changed(true);
    editor_commit();
    if (summary) snprintf(summary, sn, "%s，去掉了 %.0f%% 的画面", ci.used == CUTOUT_AI ? "AI 抠图" : "按纯色背景去除", ci.removed * 100.0f);
    return true;
}

bool editor_layer_recolor(const char *layer_id, UwColor c, f32 amount, int mode) {
    UwLayer *l = project_find_layer(E->proj, layer_id, NULL, NULL);
    if (!l || l->type != UW_LAYER_IMAGE) return false;
    if (mode < 0) {            /* a picture with real transparency is a logo / icon: one flat colour; a photo keeps its shading */
        mode = 1;
        int w = 0, h = 0;
        u8 *px = asset_pixels(project_find_asset(E->proj, l->asset), &w, &h);
        if (px) {
            size_t n = (size_t)w * h, clear = 0;
            for (size_t i = 0; i < n; i += 7) if (px[i * 4 + 3] < 128) clear++;
            if (clear * 7 > n / 20) mode = 0;
            uw_free(px);
        }
    }
    l->adjust.tint = c;
    l->adjust.tint.a = 1;
    l->adjust.tint_amount = UW_CLAMP(amount, 0.0f, 1.0f);
    l->adjust.tint_mode = mode ? 1 : 0;
    editor_changed(false);
    return true;
}

void editor_apply_venue(const UwVenue *v) {
    venue_apply(E->proj, v);
    editor_changed(true);
    editor_commit();
    library_invalidate_previews();
    editor_status("已应用场地「%s」", v->name);
}

/* ---- templates ---------------------------------------------------------------------------------------- */
static void clear_side_layers(void) {
    for (int w = 0; w < UW_WALL_COUNT; w += 2) {
        for (size_t i = 0; i < uw_vec_len(E->proj->walls[w].layers); i++) project_layer_free(&E->proj->walls[w].layers[i]);
        uw_vec_clear(E->proj->walls[w].layers);
    }
}

static UwLayer *tpl_text(UwWallId w, const char *s, f32 x, f32 y, f32 size, int weight, UwColor c, const char *font, f32 ls) {
    UwLayer *l = editor_add_layer(w, UW_LAYER_TEXT, NULL, s);
    l->x = x;
    l->y = y;
    l->text.size = size;
    l->text.weight = weight;
    l->text.color = c;
    l->text.letter_spacing = ls;
    if (font) { uw_free(l->text.font); l->text.font = uw_strdup(font); }
    return l;
}

void editor_apply_template(int which) {
    UwProject *p = E->proj;
    clear_side_layers();
    UwRect L = project_wall_rect(p, UW_WALL_LEFT), R = project_wall_rect(p, UW_WALL_RIGHT);
    const UwAsset *logo = editor_asset_for_layer_default(UW_ASSET_IMAGE);
    UwWallBg *lb = &p->walls[UW_WALL_LEFT].bg, *rb = &p->walls[UW_WALL_RIGHT].bg;
    p->wall_link = UW_LINK_NONE;
    if (which == 0) {
        /* enterprise: deep gradient, logo + title on the left, slogan on the right */
        lb->type = UW_BG_EFFECT;
        lb->effect = UW_FX_FLOW_GRADIENT;
        lb->fx[0] = 0.6f; lb->fx[1] = 0.5f; lb->fx[2] = 0.5f; lb->fx[3] = 0.55f;
        lb->fx_colors[0] = uw_hex(0x1E4FD8, 1); lb->fx_colors[1] = uw_hex(0x0EA5E9, 1);
        lb->fx_colors[2] = uw_hex(0x312E81, 1); lb->fx_colors[3] = uw_hex(0x060B1A, 1);
        lb->ambient = 0.0f;              /* crisp wall split; ambient is opt-in */
        *rb = *lb;
        if (logo) {
            UwLayer *lg = editor_add_layer(UW_WALL_LEFT, UW_LAYER_IMAGE, logo->id, NULL);
            lg->x = L.w * 0.5f; lg->y = L.h * 0.32f;
            lg->anim_in = UW_IN_ZOOM; lg->in_dur = 1.0f; lg->loop = UW_LOOP_FLOAT; lg->loop_amount = 0.35f;
        }
        UwLayer *t = tpl_text(UW_WALL_LEFT, "欢迎莅临指导", L.w * 0.5f, L.h * 0.58f, 116, 900, uw_hex(0xFFFFFF, 1), NULL, 8);
        t->text.gradient = true; t->text.color2 = uw_hex(0xA5D8FF, 1);
        t->text.shadow = 16; t->text.shadow_color = uw_rgba(0, 0, 0, 0.55f); t->text.shadow_dy = 6;
        t->anim_in = UW_IN_SLIDE_UP; t->loop = UW_LOOP_SHINE; t->loop_speed = 0.8f;
        UwLayer *s = tpl_text(UW_WALL_LEFT, "WELCOME", L.w * 0.5f, L.h * 0.70f, 40, 500, uw_rgba(1, 1, 1, 0.7f), "Inter", 14);
        s->anim_in = UW_IN_FADE; s->in_dur = 1.4f;
        UwLayer *r1 = tpl_text(UW_WALL_RIGHT, "科技创新 · 引领未来", R.w * 0.5f, R.h * 0.46f, 96, 700, uw_hex(0xFFFFFF, 1), NULL, 6);
        r1->anim_in = UW_IN_TYPEWRITER; r1->in_dur = 2.0f;
        UwLayer *r2 = tpl_text(UW_WALL_RIGHT, "INNOVATION DRIVES THE FUTURE", R.w * 0.5f, R.h * 0.58f, 34, 500, uw_rgba(1, 1, 1, 0.65f), "Inter", 10);
        r2->anim_in = UW_IN_FADE; r2->in_dur = 2.5f;
    } else if (which == 1) {
        /* immersive: ambient light + particles, the centre video spills onto the side walls */
        lb->type = UW_BG_EFFECT;
        lb->effect = UW_FX_PARTICLES;
        lb->fx[0] = 0.8f; lb->fx[1] = 0.6f; lb->fx[2] = 0.5f; lb->fx[3] = 0.7f;
        lb->fx_colors[0] = uw_hex(0x7DD3FC, 1); lb->fx_colors[1] = uw_hex(0xC4B5FD, 1);
        lb->fx_colors[2] = uw_hex(0xFDE68A, 1); lb->fx_colors[3] = uw_hex(0x05070D, 1);
        lb->ambient = 0.85f;
        lb->ambient_reach = 0.7f;
        *rb = *lb;
        p->fill.mode = UW_FILL_BLUR;
        p->fill.blur = 0.8f;
        p->fill.brightness = 0.8f;
        UwLayer *t = tpl_text(UW_WALL_LEFT, "沉浸式体验", L.w * 0.5f, L.h * 0.5f, 88, 300, uw_rgba(1, 1, 1, 0.9f), NULL, 24);
        t->anim_in = UW_IN_BLUR; t->in_dur = 1.6f; t->loop = UW_LOOP_PULSE; t->loop_amount = 0.3f;
        UwLayer *r = tpl_text(UW_WALL_RIGHT, "IMMERSIVE", R.w * 0.5f, R.h * 0.5f, 72, 300, uw_rgba(1, 1, 1, 0.85f), "Inter", 30);
        r->anim_in = UW_IN_BLUR; r->in_dur = 1.6f; r->loop = UW_LOOP_PULSE; r->loop_amount = 0.3f;
    } else {
        /* minimal: calm solid colour, small logo and a single line */
        lb->type = UW_BG_GRADIENT;
        lb->c1 = uw_hex(0x101318, 1);
        lb->c2 = uw_hex(0x1A1F27, 1);
        lb->angle = 90;
        lb->ambient = 0;
        *rb = *lb;
        if (logo) {
            UwLayer *lg = editor_add_layer(UW_WALL_LEFT, UW_LAYER_IMAGE, logo->id, NULL);
            lg->x = L.w * 0.5f; lg->y = L.h * 0.42f;
            lg->w *= 0.7f; lg->h *= 0.7f;
        }
        tpl_text(UW_WALL_LEFT, "品牌名称", L.w * 0.5f, L.h * 0.62f, 56, 500, uw_rgba(1, 1, 1, 0.92f), NULL, 12);
        tpl_text(UW_WALL_RIGHT, "简约 · 专注 · 品质", R.w * 0.5f, R.h * 0.5f, 56, 400, uw_rgba(1, 1, 1, 0.85f), NULL, 16);
    }
    editor_select(SEL_WALL, UW_WALL_LEFT, NULL);
    editor_changed(false);
    editor_commit();
    static const char *names[] = { "企业展厅", "沉浸氛围", "极简" };
    ui_toast(UI_TOAST_SUCCESS, "已应用模板「%s」", names[UW_CLAMP(which, 0, 2)]);
}

/* ---- files ----------------------------------------------------------------------------------------------- */
static void set_package(UwPackage *pk) {
    if (E->package) package_close((UwPackage *)E->package);
    E->package = pk;
    package_set_asset_source(pk);
}

static void after_load(UwProject *p, const char *path) {
    thumbs_clear();
    layers_res_purge(composer_res(E->comp));
    uw_free(E->path);
    E->path = path ? uw_strdup(path) : NULL;
    editor_replace_project(p, false);
    if (E->pb) playback_seek(E->pb, 0);
    E->dirty = false;
    E->sel = SEL_NONE;
    reset_history();
}

bool editor_confirm_discard(void) {
    if (!E->dirty) return true;
    int r = MessageBoxW(E->win ? (HWND)uw_window_hwnd(E->win) : NULL, L"当前项目有未保存的修改，是否保存？", L"UltraWall Studio",
                        MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDCANCEL) return false;
    if (r == IDYES) return editor_save(false);
    return true;
}

bool editor_new(void) {
    if (!editor_confirm_discard()) return false;
    set_package(NULL);
    UwProject *np = project_new();
    UwVenue v;
    venue_get_default(&v);
    venue_apply(np, &v);
    after_load(np, NULL);
    editor_status("新建项目 · 场地「%s」", v.name);
    return true;
}

bool editor_open(const char *path) {
    char err[512] = { 0 };
    UwProject *p = NULL;
    UwPackage *pk = NULL;
    if (uw_str_ends_with_ci(path, ".json")) {
        void *data;
        size_t size;
        if (uw_read_file(path, &data, &size)) {
            p = project_from_json((const char *)data, size, err, sizeof err);
            uw_free(data);
        }
    } else {
        pk = package_open(path, err, sizeof err);
        if (pk) p = package_load_project(pk, err, sizeof err);
    }
    if (!p) {
        if (pk) package_close(pk);
        ui_toast(UI_TOAST_ERROR, "打开失败: %s", err[0] ? err : uw_path_filename(path));
        return false;
    }
    set_package(pk);
    after_load(p, pk ? path : NULL);
    ui_toast(UI_TOAST_SUCCESS, "已打开 %s", uw_path_filename(path));
    return true;
}

typedef struct SaveProg { f64 last; } SaveProg;
static void save_progress(void *user, f64 frac, const char *what) {
    SaveProg *sp = (SaveProg *)user;
    f64 now = uw_time_now();
    if (now - sp->last < 0.2) return;
    sp->last = now;
    editor_status("正在保存 %s … %d%%", what ? what : "", (int)(frac * 100));
    if (E->win) uw_window_set_title(E->win, E->status);
}

bool editor_save_to(const char *path) {
    editor_commit();
    char err[512] = { 0 };
    SaveProg sp = { 0 };
    bool same = E->package && !uw_stricmp(package_path((UwPackage *)E->package), path);
    if (!E->proj->title || !E->proj->title[0] || !strcmp(E->proj->title, "未命名项目")) {
        char *nm = uw_strdup(uw_path_filename(path));
        char *dot = strrchr(nm, '.');
        if (dot) *dot = 0;
        uw_free(E->proj->title);
        E->proj->title = nm;
    }
    bool ok = package_save(path, E->proj, (UwPackage *)E->package, false, save_progress, &sp, err, sizeof err);
    if (!ok) {
        ui_toast(UI_TOAST_ERROR, "保存失败: %s", err);
        editor_status("保存失败");
        return false;
    }
    /* reopen so blobs resolve from the saved file */
    UwPackage *pk = package_open(path, err, sizeof err);
    if (pk) set_package(pk);
    UW_UNUSED(same);
    uw_free(E->path);
    E->path = uw_strdup(path);
    E->dirty = false;
    uw_free(E->clean_json);
    E->clean_json = snapshot();
    editor_status("已保存 %s", uw_path_filename(path));
    if (package_save_warning()[0]) ui_toast(UI_TOAST_WARNING, "已保存到 %s。注意：%s", uw_path_filename(path), package_save_warning());
    else ui_toast(UI_TOAST_SUCCESS, "已保存到 %s", uw_path_filename(path));
    autosave_clear();
    return true;
}

bool editor_save(bool save_as) {
    char *path = NULL;
    if (!save_as && E->path) path = uw_strdup(E->path);
    else {
        char *def = uw_fmt("%s.uwv", E->proj->title && E->proj->title[0] ? E->proj->title : "未命名项目");
        path = uw_dialog_save(E->win ? uw_window_hwnd(E->win) : NULL, "保存项目", UW_FILES_PROJECT, def);
        uw_free(def);
    }
    if (!path) return false;
    bool ok = editor_save_to(path);
    uw_free(path);
    return ok;
}

/* ---- playback ------------------------------------------------------------------------------------------ */
void editor_seek(f64 t) {
    if (!E->pb) return;
    playback_seek(E->pb, UW_CLAMP(t, 0.0, project_timeline_duration(E->proj)));
    E->canvas_dirty = true;
}
f64 editor_time(void) {
    if (!E->pb) return 0;
    PlaybackStatus st;
    playback_status(E->pb, &st);
    return st.time;
}
bool editor_playing(void) {
    if (!E->pb) return false;
    PlaybackStatus st;
    playback_status(E->pb, &st);
    return st.playing;
}
void editor_toggle_play(void) {
    if (E->pb) playback_toggle(E->pb);
    E->canvas_dirty = true;
}

void editor_play_fullscreen(void) { E->want_play_fullscreen = true; }

static void run_fullscreen(void) {
    E->want_play_fullscreen = false;
    editor_ix_preview_stop();
    editor_commit();
    f64 t = editor_time();
    playback_destroy(E->pb);
    E->pb = NULL;
    PlayerOptions o;
    memset(&o, 0, sizeof o);
    o.monitor = -1;
    o.audio = true;
    UwMonitor mons[16];
    int nm = uw_monitors(mons, 16);
    if (uw_monitor_pick_ultrawide(mons, nm) < 0) o.windowed = true;   /* no exhibition display attached */
    player_run(E->proj, &o);
    E->pb = playback_create(E->proj, true, NULL);
    playback_seek(E->pb, t);
    E->canvas_dirty = true;
}

/* ---- crash recovery: periodic snapshot of unsaved work -------------------------------------------------------- */
static f64 s_autosave_t;
static bool s_autosave_enabled;      /* interactive editor only (not screenshots / scripts) */
static bool s_recover_offered;

static char *autosave_path(void) {
    char *d = uw_localappdata_dir();
    char *p = uw_path_join(d, "autosave.uwrecover");
    uw_free(d);
    return p;
}

static void autosave_clear(void) {
    char *p = autosave_path();
    wchar_t *w = uw_utf8_to_wide(p);
    DeleteFileW(w);
    uw_free(w);
    uw_free(p);
}

/* file = first line: original .uwv path (may be empty) + "\n" + project JSON */
static void autosave_tick(f64 now) {
    if (!s_autosave_enabled || !E->dirty || now - s_autosave_t < 30.0) return;
    s_autosave_t = now;
    char *js = project_to_json(E->proj, true);
    UwStr b = { 0 };
    uw_str_append(&b, E->path ? E->path : "");
    uw_str_append(&b, "\n");
    uw_str_append(&b, js);
    char *p = autosave_path();
    char *tmp = uw_fmt("%s.tmp", p);
    if (uw_write_file(tmp, b.ptr, b.len)) {
        wchar_t *wt = uw_utf8_to_wide(tmp), *wp = uw_utf8_to_wide(p);
        MoveFileExW(wt, wp, MOVEFILE_REPLACE_EXISTING);
        uw_free(wt);
        uw_free(wp);
    }
    uw_free(tmp);
    uw_free(p);
    uw_str_free(&b);
    free(js);
}

static void recover_now(void) {
    char *p = autosave_path();
    void *data;
    size_t size;
    if (uw_read_file(p, &data, &size)) {
        char *txt = (char *)data;
        char *nl = memchr(txt, '\n', size);
        if (nl) {
            *nl = 0;
            const char *orig = txt;
            const char *json = nl + 1;
            if (orig[0] && uw_file_exists(orig)) editor_open(orig);     /* package blobs live in the original file */
            char err[256];
            UwProject *rp = project_from_json(json, size - (size_t)(json - txt), err, sizeof err);
            if (rp) {
                editor_replace_project(rp, false);
                E->dirty = true;
                ui_toast(UI_TOAST_SUCCESS, "已恢复上次未保存的工作，请尽快保存");
            } else {
                ui_toast(UI_TOAST_ERROR, "恢复失败：%s", err);
            }
        }
        uw_free(data);
    }
    uw_free(p);
    autosave_clear();
}

static void recover_dialog(void) {
    if (!s_recover_offered && s_autosave_enabled) {
        s_recover_offered = true;
        char *p = autosave_path();
        if (uw_file_exists(p)) ui_modal_open("recover");
        uw_free(p);
    }
    if (!ui_modal_begin("recover", "恢复未保存的工作", 460)) return;
    ui_paragraph("recover-t", "上次编辑时程序意外退出，发现了尚未保存的修改。要恢复吗？", FONT_REGULAR, UI_FS_BODY, g_theme.text2, 1.5f);
    ui_modal_footer(); {
        ui_spacer();
        if (ui_button("recover-no", NULL, "丢弃", UI_BTN_SECONDARY)) { autosave_clear(); ui_modal_close(); }
        if (ui_button("recover-yes", ICON_HISTORY, "恢复", UI_BTN_PRIMARY)) { ui_modal_close(); recover_now(); }
    }
    ui_modal_end();
}

/* ---- host callbacks --------------------------------------------------------------------------------------- */
static void before_ui(void *u, f64 now) {
    UW_UNUSED(u);
    live_link_update(now);
    venue_adjust_prepare();
    editor_scene_follow();
    /* the open .uwv must stay the place assets are read from: on a machine without the original files (the exhibition
       PC) everything turns black the moment something else takes that role and does not give it back */
    if (E->package && g_asset_source.user != E->package) {
        UW_LOGW("editor: asset source was replaced - restoring the open package");
        package_set_asset_source((UwPackage *)E->package);
        E->media_dirty = true;
        thumbs_clear();
        layers_res_purge(composer_res(E->comp));
    }
#ifdef UW_HAS_AI
    ai_update();
#endif
    editor_export_tick();
    library_tick();
    editor_ix_tick();
    autosave_tick(now);
    debug_tick(now);
    if (E->want_play_fullscreen) run_fullscreen();
    /* close keyboard gestures after a short idle so typing becomes one undo step */
    if (E->gesture_open && !ui_mouse_captured() && !ui_mouse()->down[0] && now - E->last_change > 0.8) editor_commit();
    if (E->media_dirty && E->pb) {
        E->media_dirty = false;
        playback_set_project(E->pb, E->proj, true);
    }
    if (!E->pb) return;
    f64 t = playback_update(E->pb);
    bool playing = editor_playing();
    if (playing || E->canvas_dirty || fabs(t - E->preview_t) > 1e-6 || !playback_all_ready(E->pb) || editor_ix_preview_active()) {
        f64 tc = uw_time_now();
        ComposeFrame cf;
        playback_compose_input(E->pb, &cf);
        editor_ix_frame(cf.t_free);
        if (editor_ix_preview_active()) playback_compose_input(E->pb, &cf);    /* scripts may have jumped */
        cf.black = UW_MAX(cf.black, editor_ix_black());
        cf.draft = false;
        gfx_target_ensure(&E->canvas, E->proj->canvas_w, E->proj->canvas_h, UW_CANVAS_FORMAT, true);
        gfx_timer_begin(&s_compose_gpu);
        composer_render(E->comp, &cf, &E->canvas);
        ID3D11DeviceContext_GenerateMips(g_gfx->ctx, E->canvas.srv);
        gfx_timer_end(&s_compose_gpu);
        s_compose_cpu_ms = (uw_time_now() - tc) * 1000;
        s_compose_count++;
        E->preview_t = t;
        bool frames_ok = true;
        for (int i = 0; i < cf.nclips; i++) if (!cf.clips[i].frame) frames_ok = false;
        E->canvas_dirty = !frames_ok || !playback_all_ready(E->pb);
    }
}

/* ---- debug: canvas composition cost ------------------------------------------------------------------------- */

void editor_debug_compose(f64 *cpu_ms, f64 *gpu_ms, i64 *count) {
    *cpu_ms = s_compose_cpu_ms;
    *gpu_ms = gfx_timer_poll(&s_compose_gpu);
    *count = s_compose_count;
}

/* Synchronous canvas render at the current playhead (baking / snapshots after programmatic edits). */
void editor_render_canvas_now(bool settled) {
    if (!E || !E->pb) return;
    if (E->media_dirty) { E->media_dirty = false; playback_set_project(E->pb, E->proj, true); }
    ComposeFrame cf;
    playback_compose_input(E->pb, &cf);
    editor_ix_frame(cf.t_free);
    cf.draft = false;
    if (settled && cf.iteration < 1) cf.iteration = 1;   /* whole-timeline layers in their final pose (entrance done) */
    gfx_target_ensure(&E->canvas, E->proj->canvas_w, E->proj->canvas_h, UW_CANVAS_FORMAT, true);
    composer_render(E->comp, &cf, &E->canvas);
    ID3D11DeviceContext_GenerateMips(g_gfx->ctx, E->canvas.srv);
}

static bool wants_frame(void *u) {
    UW_UNUSED(u);
#ifdef UW_HAS_AI
    if (ai_busy()) return true;
#endif
    if (live_link_wants_frame()) return true;
    return editor_playing() || E->canvas_dirty || E->want_play_fullscreen || editor_export_running() || editor_ix_preview_active();
}

static void on_event(void *u, const UwEvent *e) {
    UW_UNUSED(u);
    if (e->type == UW_EV_DROP_FILES && e->nfiles > 0) {
        /* a dropped project opens it; media files are imported; onto the AI panel they become attachments */
#ifdef UW_HAS_AI
        if (E->ai_open && ai_panel_over()) { ai_panel_attach_files(e->files, e->nfiles); return; }
#endif
        if (e->nfiles == 1 && uw_is_media_ext(e->files[0], UW_FILES_PROJECT)) {
            if (editor_confirm_discard()) editor_open(e->files[0]);
        } else {
            editor_import(e->files, e->nfiles, true);
        }
    }
}

static bool on_close(void *u) {
    UW_UNUSED(u);
    if (live_link_is_host()) { live_link_shutdown(); return true; }   /* preview end: nothing of its own to save */
    venue_adjust_cancel();          /* unapplied venue adjustments are dropped, the window leaves fullscreen first */
    if (editor_confirm_discard()) { live_link_shutdown(); return true; }
    app_take_switch(NULL, 0);       /* the user cancelled: a pending "switch to play mode / start page" is off too */
    return false;
}

static void build(void *u, UwWindow *win, int w, int h) {
    UW_UNUSED(u);
    E->win = win;
    editor_build_ui(w, h);
    live_link_dialog();
    recover_dialog();
}

void editor_init(UwProject *initial, const char *path) {
    memset(&g_editor, 0, sizeof g_editor);
    E = &g_editor;
    if (!initial) {
        initial = project_new();
        UwVenue v;
        venue_get_default(&v);
        venue_apply(initial, &v);
    }
    E->proj = initial;
    E->path = path ? uw_strdup(path) : NULL;
    E->comp = composer_create();
    E->show_guides = true;
    E->focus_wall = UW_WALL_LEFT;
    E->pb = playback_create(E->proj, true, NULL);
    E->canvas_dirty = true;
    E->pro = g_settings.pro_mode;
    reset_history();
}

static void ai_start(bool persist_sessions) {
#ifdef UW_HAS_AI
    char *d = uw_exe_dir();
    char *a = uw_path_join(d, "assets");
    ai_init(a);
    ai_sessions_init(persist_sessions);   /* screenshots: memory only */
    uw_free(a);
    uw_free(d);
#else
    UW_UNUSED(persist_sessions);
#endif
}

static void ai_stop_all(void) {
#ifdef UW_HAS_AI
    ai_shutdown();
#endif
}

void editor_shutdown(void) {
    editor_ix_shutdown();
    gfx_timer_release(&s_compose_gpu);
    playback_destroy(E->pb);
    thumbs_clear();
    uw_vec_free(E->thumbs);
    composer_destroy(E->comp);
    gfx_target_release(&E->canvas);
    set_package(NULL);
    clear_vec_strings(&E->undo.undo);
    clear_vec_strings(&E->undo.redo);
    uw_free(E->clean_json);
    uw_free(E->path);
    project_free(E->proj);
    E = NULL;
}

int editor_shot(const char *open_path, int w, int h, f32 scale, bool dark, const char *out, int sel_kind) {
    editor_init(NULL, NULL);
    if (open_path) editor_open(open_path);
    ui_set_theme(dark);
    size_t nl = uw_vec_len(E->proj->walls[0].layers);
    if (sel_kind == 1 && nl) editor_select(SEL_LAYER, UW_WALL_LEFT, E->proj->walls[0].layers[nl > 1 ? 1 : 0].id);
    if (sel_kind == 2) editor_select(SEL_WALL, UW_WALL_RIGHT, NULL);
    if (sel_kind == 3 && uw_vec_len(E->proj->clips)) editor_select(SEL_CLIP, UW_WALL_CENTER, E->proj->clips[0].id);
    if (sel_kind == 4) E->pro = true;
    if (sel_kind == 5) E->left_tab = 2;
    if (sel_kind == 6) E->ai_open = true;
    if (sel_kind == 7) editor_select(SEL_WALL, UW_ZONE_BAR_LEFT, NULL);
    if (sel_kind == 8) editor_select(SEL_WALL, UW_WALL_CENTER, NULL);
    if (sel_kind == 9) editor_select(SEL_WALL, UW_WALL_LEFT, NULL);
    if (sel_kind >= 20 && sel_kind < 26) { E->left_tab = 3; library_ui_set_category(sel_kind - 20); }
    if (sel_kind == 26) library_open_gallery();
    if (sel_kind == 27) editor_export_open();
    if (sel_kind == 28) E->left_tab = 4;
    {   /* UW_SHOT_SCRIPT=<name or id>[:line] opens the script editor; UW_SHOT_IXPREVIEW=1 starts the interactive preview */
        const char *ss = getenv("UW_SHOT_SCRIPT");
        if (ss) {
            char nm[96];
            int line = 1;
            snprintf(nm, sizeof nm, "%s", ss);
            char *c = strrchr(nm, ':');
            if (c && c[1] >= '0' && c[1] <= '9') { line = atoi(c + 1); *c = 0; }
            UwAsset *a = project_find_script(E->proj, nm);
            if (a) editor_script_open(a->id, line);
        }
        if (getenv("UW_SHOT_IXPREVIEW")) editor_ix_preview_start();
        if (getenv("UW_SHOT_SYNC")) editor_ix_sync_start(getenv("UW_SHOT_SYNC"));
    }
    if (sel_kind >= 10 && sel_kind < 10 + SET_TAB_COUNT) editor_open_settings(sel_kind - 10);
    if (getenv("UW_SHOT_VENUE_ADJUST")) venue_adjust_open();
    if (live_link_host_requested() || getenv("UW_LIVE_HOST")) live_link_host_start();
    if (getenv("UW_SHOT_LIVE_DIALOG")) live_link_open_dialog();
    if (getenv("UW_SHOT_SCREEN_FX")) screen_fx_dialog_open();
    if (getenv("UW_SHOT_ANIM_CODE") && uw_vec_len(E->proj->walls[0].layers)) fx_code_open_animation(E->proj->walls[0].layers[0].id);
    if (getenv("UW_SHOT_FX_CODE")) fx_code_open_bg(UW_WALL_LEFT);
    if (getenv("UW_LIVE_CONNECT")) {                     /* tests: "ip,code" */
        char ip[64] = "", code[16] = "";
        if (sscanf(getenv("UW_LIVE_CONNECT"), "%63[^,],%15s", ip, code) == 2) live_link_connect(ip, code);
    }
    { const char *sc = getenv("UW_SHOT_SCROLL"); g_shot_scroll = sc ? (f32)atof(sc) : 0; }
    if (getenv("UW_DEBUG_OVERLAY")) debug_overlay_set(true);
    {   /* UW_SHOT_LAYER=<wall>:<index> selects that layer (layout checks of every inspector) */
        const char *sl = getenv("UW_SHOT_LAYER");
        int sw, si;
        if (sl && sscanf(sl, "%d:%d", &sw, &si) == 2 && sw >= 0 && sw < UW_REGION_COUNT && si >= 0 && si < (int)uw_vec_len(E->proj->walls[sw].layers))
            editor_select(SEL_LAYER, (UwWallId)sw, E->proj->walls[sw].layers[si].id);
    }
    ai_start(getenv("UW_SHOT_AI_SESSION") != NULL);   /* opening a saved conversation needs the stored list */
#ifdef UW_HAS_AI
    {   /* UW_SHOT_SESSIONS=1: a few demo conversations and the conversation list */
        static const char *demo[] = { "左墙改成科技风的企业欢迎页", "用视频主色统一左右墙配色", "开机自动全屏播放怎么设置？", "年会主题：红金配色 + 倒计时" };
        if (getenv("UW_SHOT_SESSIONS")) {
            for (int k = 0; k < 4; k++) { ai_sessions_new(); ai_debug_push(true, demo[k]); ai_debug_push(false, "好的，已完成。"); }
            ai_sessions_rename(ai_sessions_current(), "年会主题方案");
            ai_panel_show_sessions(true);
            E->ai_open = true;
        }
        const char *os = getenv("UW_SHOT_AI_SESSION");   /* UW_SHOT_AI_SESSION=<id>: open a saved conversation */
        if (os && ai_sessions_open(os)) E->ai_open = true;
        const char *at = getenv("UW_SHOT_ATTACH");      /* UW_SHOT_ATTACH=a|b|c: files attached to the next AI message */
        if (at && at[0]) {
            char buf[2048];
            snprintf(buf, sizeof buf, "%s", at);
            char *paths[12];
            int n = 0;
            for (char *s = strtok(buf, "|"); s && n < 12; s = strtok(NULL, "|")) paths[n++] = s;
            ai_panel_attach_files(paths, n);
            E->ai_open = true;
        }
    }
#endif
#ifdef UW_HAS_AI
    {   /* UW_SHOT_AI=<file>: UTF-8 text shown as one user message + one assistant reply (split at a line "---") */
        const char *f = getenv("UW_SHOT_AI");
        void *data;
        size_t n;
        if (f && uw_read_file(f, &data, &n)) {
            char *t = uw_alloc(n + 1);
            memcpy(t, data, n);
            t[n] = 0;
            uw_free(data);
            char *sep = strstr(t, "\n---\n");
            if (sep) { *sep = 0; ai_debug_push(true, t); ai_debug_push(false, sep + 5); }
            else ai_debug_push(false, t);
            uw_free(t);
            E->ai_open = true;
        }
    }
#endif
    {   /* UW_SHOT_SEEK=<seconds>: playhead position of the shot (default 5 s) */
        const char *ss = getenv("UW_SHOT_SEEK");
        editor_seek(ss && *ss ? atof(ss) : 5.0);
    }
    /* let decoders deliver the first frame */
    for (int i = 0; i < 200 && (!playback_all_ready(E->pb) || E->canvas_dirty); i++) { before_ui(NULL, uw_time_now()); uw_sleep_ms(10); }
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.before_ui = before_ui;
    int rc = ui_host_shot(&cb, w, h, scale, out);
    library_shutdown();
    ai_stop_all();
    editor_export_shutdown();
    library_shutdown();
    autosave_clear();          /* normal exit: the user already chose save / discard */
    s_autosave_enabled = false;
    editor_shutdown();
    return rc;
}

int editor_run(const char *open_path) {
    editor_init(NULL, NULL);
    ui_set_theme(g_settings.dark_theme);
    ai_start(true);
    s_autosave_enabled = true;
    s_autosave_t = uw_time_now();    /* first snapshot 30 s after start, not immediately */
    if (open_path) editor_open(open_path);
    /* development aids: UW_DEBUG_OVERLAY=1 opens the statistics panel, UW_AUTOPLAY=1 starts playback */
    if (getenv("UW_DEBUG_OVERLAY")) debug_overlay_set(true);
    if (getenv("UW_AUTOPLAY") && !editor_playing()) editor_toggle_play();
    if (!g_settings.assoc_nag_off && sys_file_assoc_elsewhere())
        ui_toast(UI_TOAST_WARNING, "双击 .uwv 文件会打开另一份 UltraWall（可能是旧版本）。可在 设置 › 展厅模式 改为这个版本");
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.before_ui = before_ui;
    cb.wants_frame = wants_frame;
    cb.on_event = on_event;
    cb.on_close = on_close;
    int rc = ui_host_run("UltraWall Studio", &cb, 1100, 640);
    g_settings.dark_theme = g_theme.dark;
    g_settings.pro_mode = E->pro;
    settings_save();
    ai_stop_all();
    editor_shutdown();
    return rc;
}
