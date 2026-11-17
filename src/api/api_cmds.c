/* Command implementations. Descriptions are written for the AI model (Chinese, precise units). */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../project/project_json.h"
#include "../compose/layers.h"
#include "../compose/anim.h"
#include "../gfx/image.h"
#include "../platform/dialogs.h"
#include "../font/font.h"

#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)
#define OUT_NUM(k, v) yyjson_mut_obj_add_real(c->doc, c->out, k, (f64)(v))
#define OUT_INT(k, v) yyjson_mut_obj_add_int(c->doc, c->out, k, (i64)(v))
#define OUT_BOOL(k, v) yyjson_mut_obj_add_bool(c->doc, c->out, k, v)
#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)

/* ---- shared helpers ---------------------------------------------------------------------------- */
static int arg_wall(ApiCall *c, const char *key, bool required) {
    const char *s = api_str(c, key);
    int w = wall_from_name(s);
    if (w < 0 && required) api_fail(c, "参数 %s 需要 left / center / right / bar_left / bar_right", key);
    return w;
}

static yyjson_mut_val *rect_json(yyjson_mut_doc *d, UwRect r) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_real(d, o, "x", roundf(r.x));
    yyjson_mut_obj_add_real(d, o, "y", roundf(r.y));
    yyjson_mut_obj_add_real(d, o, "w", roundf(r.w));
    yyjson_mut_obj_add_real(d, o, "h", roundf(r.h));
    return o;
}

static yyjson_mut_val *layer_summary(yyjson_mut_doc *d, UwWallId w, const UwLayer *l) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, o, "id", l->id);
    yyjson_mut_obj_add_strcpy(d, o, "name", l->name ? l->name : "");
    yyjson_mut_obj_add_str(d, o, "type", ENUM_LAYER_TYPE[l->type]);
    yyjson_mut_obj_add_str(d, o, "wall", ENUM_WALL[w]);
    yyjson_mut_obj_add_bool(d, o, "visible", l->visible);
    if (l->role[0]) yyjson_mut_obj_add_strcpy(d, o, "role", l->role);
    yyjson_mut_obj_add_str(d, o, "origin", l->from_template ? "template" : "user");
    LayerQuad q;
    layers_quad(composer_res(E->comp), E->proj, w, l, editor_time(), 1, &q);
    UwRect wr = project_wall_rect(E->proj, w);
    yyjson_mut_obj_add_real(d, o, "x", roundf(l->x));
    yyjson_mut_obj_add_real(d, o, "y", roundf(l->y));
    yyjson_mut_obj_add_real(d, o, "width", roundf(q.w * l->scale));
    yyjson_mut_obj_add_real(d, o, "height", roundf(q.h * l->scale));
    UwRect lb = { q.bounds.x - wr.x, q.bounds.y - wr.y, q.bounds.w, q.bounds.h };
    yyjson_mut_obj_add_val(d, o, "bounds_in_wall", rect_json(d, lb));
    if (l->type == UW_LAYER_TEXT) {
        yyjson_mut_obj_add_strcpy(d, o, "text", l->text.text ? l->text.text : "");
        yyjson_mut_obj_add_real(d, o, "font_size", l->text.size);
        char hex[10];
        refl_color_to_hex(l->text.color, hex);
        yyjson_mut_obj_add_strcpy(d, o, "color", hex);
    }
    if (l->asset[0]) yyjson_mut_obj_add_strcpy(d, o, "asset", l->asset);
    if (l->type == UW_LAYER_EFFECT) yyjson_mut_obj_add_str(d, o, "effect", ENUM_EFFECT[l->effect]);
    bool whole = !l->anchor_clip[0] && l->end <= l->start;
    if (!whole) {
        f64 s, e;
        project_layer_range(E->proj, l, &s, &e);
        yyjson_mut_obj_add_real(d, o, "start", s);
        yyjson_mut_obj_add_real(d, o, "end", e);
    }
    if (l->anim_in) {
        yyjson_mut_obj_add_str(d, o, "anim_in", ENUM_ANIM_IN[l->anim_in]);
        yyjson_mut_obj_add_real(d, o, "in_dur", l->in_dur);
    }
    if (l->loop) yyjson_mut_obj_add_str(d, o, "loop", ENUM_ANIM_LOOP[l->loop]);
    if (l->opacity < 0.999f) yyjson_mut_obj_add_real(d, o, "opacity", round(l->opacity * 100.0) / 100.0);
    if (l->blend) yyjson_mut_obj_add_str(d, o, "blend", ENUM_BLEND[l->blend]);
    {   /* what the audience sees of it at the playhead (first lap: entrance animations included) */
        LayerEval ev;
        f64 t = editor_time();
        anim_eval(E->proj, l, t, 0, &ev);
        yyjson_mut_val *sn = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, sn, "time", round(t * 100.0) / 100.0);
        yyjson_mut_obj_add_bool(d, sn, "visible", ev.visible && ev.opacity > 0.002f);
        yyjson_mut_obj_add_real(d, sn, "opacity", round(ev.opacity * 100.0) / 100.0);
        yyjson_mut_obj_add_val(d, o, "state_now", sn);
    }
    return o;
}

static UwLayer *arg_layer(ApiCall *c, UwWallId *w) {
    const char *id = api_str(c, "id");
    if (!id) id = api_str(c, "layer_id");
    if (!id && api_str(c, "role")) {   /* a template slot: wall + role ("title", "subtitle", "logo", ...) */
        int wi = wall_from_name(api_str(c, "wall"));
        if (wi < 0) { api_fail(c, "按 role 查找图层时需要 wall"); return NULL; }
        UwWall *wl = &E->proj->walls[wi];
        for (size_t i = 0; i < uw_vec_len(wl->layers); i++)
            if (!strcmp(wl->layers[i].role, api_str(c, "role"))) { if (w) *w = (UwWallId)wi; return &wl->layers[i]; }
        api_fail(c, "%s 没有角色为 %s 的图层（list_layers 可查看每个图层的 role）", project_wall_name((UwWallId)wi), api_str(c, "role"));
        return NULL;
    }
    if (!id) { api_fail(c, "缺少参数 id (图层 ID)，或 wall + role"); return NULL; }
    UwLayer *l = project_find_layer(E->proj, id, w, NULL);
    if (!l) {
        int sc = project_layer_scene(E->proj, id);
        if (sc >= 0 && project_scene_count(E->proj)) api_fail(c, "图层 %s 在场景「%s」里，而现在编辑的是「%s」。先 select_scene {scene:\"%s\"} 再操作", id, E->proj->scenes[sc].name,
                                                              E->proj->scenes[E->proj->scene_cur].name, E->proj->scenes[sc].id);
        else api_fail(c, "找不到图层 %s，请先调用 list_layers 获取正确的 ID", id);
    }
    return l;
}

static UwClip *arg_clip(ApiCall *c, int *idx) {
    const char *id = api_str(c, "id");
    if (!id) id = api_str(c, "clip_id");
    if (!id && api_has(c, "index")) {
        int i = (int)api_num(c, "index", -1);
        if (i >= 0 && i < (int)uw_vec_len(E->proj->clips)) { if (idx) *idx = i; return &E->proj->clips[i]; }
    }
    if (!id) { api_fail(c, "缺少参数 id (片段 ID) 或 index"); return NULL; }
    UwClip *cl = project_find_clip(E->proj, id, idx);
    if (!cl) api_fail(c, "找不到片段 %s", id);
    return cl;
}

static bool apply_patch(ApiCall *c, const ReflStruct *st, void *obj, const char *key) {
    yyjson_val *patch = api_val(c, key);
    if (!yyjson_is_obj(patch)) return api_fail(c, "参数 %s 需要是对象 (要修改的属性)", key);
    char err[256] = { 0 };
    /* never let patches change identity fields */
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mv = yyjson_val_mut_copy(md, patch);
    yyjson_mut_obj_remove_key(mv, "id");
    if (st == &REFL_LAYER) {
        yyjson_mut_obj_remove_key(mv, "type");
        /* friendly aliases the model tends to use (list_layers reports width / height) */
        static const char *alias[][2] = { { "width", "w" }, { "height", "h" } };
        for (int i = 0; i < 2; i++) {
            yyjson_mut_val *v = yyjson_mut_obj_get(mv, alias[i][0]);
            if (v && !yyjson_mut_obj_get(mv, alias[i][1])) {
                yyjson_mut_val *cp = yyjson_mut_val_mut_copy(md, v);
                yyjson_mut_obj_remove_key(mv, alias[i][0]);
                yyjson_mut_obj_add_val(md, mv, alias[i][1], cp);
            }
        }
    }
    yyjson_mut_doc_set_root(md, mv);
    yyjson_doc *idoc = yyjson_mut_doc_imut_copy(md, NULL);
    bool ok;
    if (st == &REFL_LAYER) ok = layer_from_json((UwLayer *)obj, yyjson_doc_get_root(idoc), err, sizeof err);
    else ok = refl_from_json(st, obj, yyjson_doc_get_root(idoc), err, sizeof err);
    yyjson_doc_free(idoc);
    yyjson_mut_doc_free(md);
    if (!ok) return api_fail(c, "%s", err[0] ? err : "属性格式错误");
    return true;
}

static void out_status(ApiCall *c) {
    PlaybackStatus st;
    playback_status(E->pb, &st);
    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_bool(c->doc, o, "playing", st.playing);
    yyjson_mut_obj_add_real(c->doc, o, "time", round(st.time * 100) / 100);
    yyjson_mut_obj_add_real(c->doc, o, "duration", round(st.duration * 100) / 100);
    yyjson_mut_obj_add_int(c->doc, o, "clip_index", st.clip_index);
    yyjson_mut_obj_add_real(c->doc, o, "volume", st.volume);
    yyjson_mut_obj_add_bool(c->doc, o, "muted", st.muted);
    OUT_VAL("playback", o);
}

/* ================================================================================================ */
/* ---- query -------------------------------------------------------------------------------------- */
static bool cmd_overview(ApiCall *c) {
    UwProject *p = E->proj;
    OUT_STR("title", p->title ? p->title : "");
    OUT_STR("file", E->path ? E->path : "(未保存)");
    OUT_BOOL("unsaved_changes", E->dirty);
    OUT_INT("canvas_width", p->canvas_w);
    OUT_INT("canvas_height", p->canvas_h);
    yyjson_mut_val *walls = yyjson_mut_obj(c->doc);
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        yyjson_mut_val *wo = rect_json(c->doc, r);
        yyjson_mut_obj_add_int(c->doc, wo, "layer_count", (i64)uw_vec_len(p->walls[w].layers));
        yyjson_mut_obj_add_str(c->doc, wo, "background", ENUM_BG[p->walls[w].bg.type]);
        if (w != UW_WALL_CENTER) yyjson_mut_obj_add_str(c->doc, wo, "display", project_region_custom(p, (UwWallId)w) ? "custom" : "video_blur");
        yyjson_mut_obj_add_val(c->doc, walls, ENUM_WALL[w], wo);
    }
    OUT_VAL("walls", walls);
    OUT_VAL("video_window", rect_json(c->doc, project_video_window(p)));
    OUT_STR("video_frame_mode", project_video_frame_manual(p) ? "manual" : "auto");
    OUT_STR("bars_follow", p->bars_follow ? "clip" : "frame");
    OUT_STR("regions_note", "video_window 是中墙里的视频画面框 (get_video_frame / set_video_frame 调整位置和大小)；bar_left / bar_right 是画面框左右两侧的区域，宽度跟随画面框；"
                            "display=video_blur 表示显示视频模糊延伸，custom 表示显示自定义背景。所有区域都可以放图层。");
    {   /* extra tracks: V2.. overlay videos and A2.. audio (V1 = the playlist) */
        yyjson_mut_val *tr = yyjson_mut_arr(c->doc);
        for (size_t i = 0; i < uw_vec_len(p->tracks); i++) {
            const UwTrack *t = &p->tracks[i];
            int n = 0;
            for (size_t k = 0; k < uw_vec_len(p->tclips); k++) if (!strcmp(p->tclips[k].track, t->id)) n++;
            yyjson_mut_val *o = yyjson_mut_obj(c->doc);
            yyjson_mut_obj_add_strcpy(c->doc, o, "label", project_track_label(p, t));
            yyjson_mut_obj_add_str(c->doc, o, "kind", t->kind == UW_TRACK_AUDIO ? "audio" : "video");
            yyjson_mut_obj_add_int(c->doc, o, "clip_count", n);
            if (t->hidden) yyjson_mut_obj_add_bool(c->doc, o, "hidden", true);
            if (t->muted) yyjson_mut_obj_add_bool(c->doc, o, "muted", true);
            if (t->locked) yyjson_mut_obj_add_bool(c->doc, o, "locked", true);
            yyjson_mut_arr_append(tr, o);
        }
        OUT_VAL("extra_tracks", tr);
    }
    OUT_STR("wall_link", ENUM_LINK[p->wall_link]);
    OUT_INT("safe_margin", p->safe_margin);
    {
        yyjson_mut_val *tc = yyjson_mut_arr(c->doc);
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 0));
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 1));
        OUT_VAL("true_corners", tc);
        if (p->split_lock || p->corner_lock || p->frame_lock) {
            yyjson_mut_val *lo = yyjson_mut_obj(c->doc);
            yyjson_mut_obj_add_bool(c->doc, lo, "split", p->split_lock);
            yyjson_mut_obj_add_bool(c->doc, lo, "corners", p->corner_lock);
            yyjson_mut_obj_add_bool(c->doc, lo, "video_frame", p->frame_lock);
            OUT_VAL("locks", lo);
        }
    }
    OUT_INT("asset_count", uw_vec_len(p->assets));
    OUT_INT("clip_count", uw_vec_len(p->clips));
    OUT_NUM("timeline_duration", round(project_timeline_duration(p) * 100) / 100);
    OUT_BOOL("loop", p->loop);
    OUT_STR("center_fill", ENUM_FILL[p->fill.mode]);
    OUT_STR("ui_mode", E->pro ? "pro" : "basic");
    static const char *sk[] = { "none", "wall", "clip", "layer", "asset", "track_clip" };
    yyjson_mut_val *sel = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_str(c->doc, sel, "kind", sk[E->sel]);
    if (E->sel == SEL_WALL || E->sel == SEL_LAYER) yyjson_mut_obj_add_str(c->doc, sel, "wall", ENUM_WALL[E->sel_wall]);
    if (E->sel_id[0] && E->sel != SEL_WALL) yyjson_mut_obj_add_strcpy(c->doc, sel, "id", E->sel_id);
    OUT_VAL("selection", sel);
    out_status(c);
    return true;
}

static bool cmd_list_assets(ApiCall *c) {
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        UwAsset *a = &E->proj->assets[i];
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", a->id);
        yyjson_mut_obj_add_str(c->doc, o, "type", ENUM_ASSET[a->type]);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", a->name ? a->name : "");
        if (a->type == UW_ASSET_VIDEO) {
            yyjson_mut_obj_add_int(c->doc, o, "width", a->info.width);
            yyjson_mut_obj_add_int(c->doc, o, "height", a->info.height);
            yyjson_mut_obj_add_real(c->doc, o, "duration", round(a->info.duration * 100) / 100);
            yyjson_mut_obj_add_bool(c->doc, o, "has_audio", a->info.has_audio);
        } else if (a->type == UW_ASSET_IMAGE) {
            yyjson_mut_obj_add_int(c->doc, o, "width", a->img_w);
            yyjson_mut_obj_add_int(c->doc, o, "height", a->img_h);
        }
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("assets", arr);
    return true;
}

static bool cmd_list_clips(ApiCall *c) {
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(E->proj->clips); i++) {
        UwClip *cl = &E->proj->clips[i];
        const UwAsset *a = project_find_asset(E->proj, cl->asset);
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_int(c->doc, o, "index", (i64)i);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", cl->id);
        yyjson_mut_obj_add_strcpy(c->doc, o, "asset", cl->asset);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", a && a->name ? a->name : "");
        yyjson_mut_obj_add_real(c->doc, o, "start", round(project_clip_start(E->proj, (int)i) * 100) / 100);
        yyjson_mut_obj_add_real(c->doc, o, "duration", round(project_clip_duration(E->proj, cl) * 100) / 100);
        yyjson_mut_obj_add_str(c->doc, o, "fit", ENUM_FIT[cl->fit]);
        yyjson_mut_obj_add_str(c->doc, o, "transition", ENUM_TRANSITION[cl->transition]);
        yyjson_mut_obj_add_bool(c->doc, o, "fill_override", cl->fill_override);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("clips", arr);
    return true;
}

static bool cmd_get_clip(ApiCall *c) {
    UwClip *cl = arg_clip(c, NULL);
    if (!cl) return false;
    OUT_VAL("clip", clip_to_json(c->doc, cl));
    return true;
}

static bool cmd_list_layers(ApiCall *c) {
    int only = arg_wall(c, "wall", false);
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (only >= 0 && w != only) continue;
        UwLayer *ls = E->proj->walls[w].layers;
        for (size_t i = 0; i < uw_vec_len(ls); i++) yyjson_mut_arr_append(arr, layer_summary(c->doc, (UwWallId)w, &ls[i]));
    }
    OUT_VAL("layers", arr);
    OUT_STR("order", "数组顺序 = 从底到顶 (后面的图层盖在前面的上面)");
    if (E->proj->wall_link != UW_LINK_NONE) OUT_STR("note", "右侧当前跟随左侧 (wall_link)：右墙与中墙右侧区域自己的图层不会显示");
    return true;
}

static bool cmd_get_layer(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    yyjson_mut_val *o = layer_to_json(c->doc, l);
    yyjson_mut_obj_add_str(c->doc, o, "wall", ENUM_WALL[w]);
    OUT_VAL("layer", o);
    return true;
}

static bool cmd_get_wall(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    OUT_VAL("background", refl_to_json(c->doc, &REFL_WALLBG, &E->proj->walls[w].bg));
    OUT_VAL("rect", rect_json(c->doc, project_wall_rect(E->proj, (UwWallId)w)));
    return true;
}

static bool cmd_get_fill(ApiCall *c) {
    OUT_VAL("fill", refl_to_json(c->doc, &REFL_FILL, &E->proj->fill));
    return true;
}

static bool cmd_get_schema(ApiCall *c) {
    const char *k = api_str(c, "kind");
    const ReflStruct *st = !k ? NULL : !strcmp(k, "layer") ? &REFL_LAYER : !strcmp(k, "clip") ? &REFL_CLIP
                         : !strcmp(k, "fill") ? &REFL_FILL : !strcmp(k, "wall_background") ? &REFL_WALLBG : !strcmp(k, "text") ? &REFL_TEXT
                         : !strcmp(k, "track_clip") ? &REFL_TCLIP : !strcmp(k, "track") ? &REFL_TRACK : NULL;
    if (!st) return api_fail(c, "kind 需要 layer / text / clip / fill / wall_background / track_clip / track");
    OUT_VAL("properties", refl_schema(c->doc, st));
    return true;
}

static bool cmd_catalog(ApiCall *c) {
    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
    yyjson_mut_val *a;
#define LIST(name, arr, n, zh)                                                 \
    a = yyjson_mut_arr(c->doc);                                              \
    for (int i = 0; i < (n); i++) {                                          \
        yyjson_mut_val *it = yyjson_mut_obj(c->doc);                         \
        yyjson_mut_obj_add_str(c->doc, it, "id", arr[i]);                    \
        yyjson_mut_obj_add_str(c->doc, it, "label", zh[i]);                  \
        yyjson_mut_arr_append(a, it);                                        \
    }                                                                        \
    yyjson_mut_obj_add_val(c->doc, o, name, a);
    static const char *fx_zh[] = { "流动渐变", "粒子光斑", "光带扫光", "极光", "点阵波动", "氛围光" };
    static const char *in_zh[] = { "无", "淡入", "上滑入", "下滑入", "左滑入", "右滑入", "缩放", "打字机逐字", "模糊淡入" };
    static const char *loop_zh[] = { "无", "上下漂浮", "呼吸缩放", "明暗脉动", "左右摇摆", "持续旋转", "跑马灯滚动(文字)", "扫光" };
    static const char *tpl[] = { "enterprise", "immersive", "minimal" };
    static const char *tpl_zh[] = { "企业展厅: Logo + 标题 + 标语, 深色流动渐变", "沉浸氛围: 粒子 + 主视频氛围光", "极简: 纯色 + 细字" };
    static const char *fonts[] = { "Noto Sans SC", "Inter", "微软雅黑", "黑体", "等线", "宋体", "楷体", "仿宋" };
    static const char *fonts_zh[] = { "思源黑体(内置, 中英文, 300~900 字重)", "Inter(内置, 英文/数字)", "系统字体", "系统字体", "系统字体", "系统字体", "系统字体", "系统字体" };
    LIST("effects", ENUM_EFFECT, 6, fx_zh);
    LIST("enter_animations", ENUM_ANIM_IN, 9, in_zh);
    LIST("loop_animations", ENUM_ANIM_LOOP, 8, loop_zh);
    LIST("templates", tpl, 3, tpl_zh);
    LIST("fonts", fonts, 8, fonts_zh);
#undef LIST
    OUT_VAL("catalog", o);
    return true;
}

static bool cmd_list_fonts(ApiCall *c) {
    const char *q = api_str(c, "query");
    static FontFileInfo *fonts;
    static bool loaded;
    if (!loaded) { font_list_system(&fonts); loaded = true; }
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    int n = 0;
    char last[96] = { 0 };
    for (size_t i = 0; i < uw_vec_len(fonts) && n < 60; i++) {
        if (!strcmp(fonts[i].family, last)) continue;
        if (q && q[0] && !strstr(fonts[i].family, q)) continue;
        snprintf(last, sizeof last, "%s", fonts[i].family);
        yyjson_mut_arr_add_strcpy(c->doc, arr, fonts[i].family);
        n++;
    }
    OUT_VAL("system_fonts", arr);
    OUT_STR("note", "text.font 可以填写这里的字体名, 或 'Noto Sans SC' / 'Inter'");
    return true;
}

/* textual description of what is on the walls */
static bool cmd_describe(ApiCall *c) {
    UwProject *p = E->proj;
    UwStr s = { 0 };
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < 1) continue;
        const UwWallBg *bg = &p->walls[w].bg;
        char c1[10], c2[10];
        refl_color_to_hex(bg->c1, c1);
        refl_color_to_hex(bg->c2, c2);
        uw_str_appendf(&s, "【%s】宽 %d 高 %d 像素。", project_wall_name((UwWallId)w), (int)r.w, (int)r.h);
        if (project_region_source(p, (UwWallId)w) != (UwWallId)w) { uw_str_appendf(&s, "内容%s左侧。\n", p->wall_link == UW_LINK_COPY ? "复制" : "镜像"); continue; }
        if (bg->type == UW_BG_VIDEO_BLUR) uw_str_append(&s, uw_region_is_bar(w) ? "显示方式：视频模糊延伸 (中墙模糊填充)。" : "显示方式：视频模糊延伸 (主视频的模糊画面)。");
        if (w == UW_WALL_CENTER && uw_vec_len(p->clips)) {
            uw_str_appendf(&s, "播放列表 %d 个视频, 黑边填充方式 %s。", (int)uw_vec_len(p->clips), ENUM_FILL[p->fill.mode]);
        } else {
            switch (bg->type) {
            case UW_BG_COLOR: uw_str_appendf(&s, "背景纯色 %s。", c1); break;
            case UW_BG_GRADIENT: uw_str_appendf(&s, "背景渐变 %s→%s (%.0f°)。", c1, c2, bg->angle); break;
            case UW_BG_IMAGE: uw_str_appendf(&s, "背景图片 %s。", bg->asset); break;
            case UW_BG_EFFECT: uw_str_appendf(&s, "背景动效 %s。", ENUM_EFFECT[bg->effect]); break;
            default: break;
            }
            if (bg->ambient > 0.01f) uw_str_appendf(&s, "氛围光强度 %.2f。", bg->ambient);
        }
        UwLayer *ls = p->walls[w].layers;
        if (!uw_vec_len(ls)) uw_str_append(&s, "没有图层。");
        for (size_t i = 0; i < uw_vec_len(ls); i++) {
            UwLayer *l = &ls[i];
            LayerQuad q;
            layers_quad(composer_res(E->comp), p, (UwWallId)w, l, editor_time(), 1, &q);
            const char *hpos = l->x < r.w * 0.33f ? "偏左" : l->x > r.w * 0.67f ? "偏右" : "水平居中";
            const char *vpos = l->y < r.h * 0.33f ? "上部" : l->y > r.h * 0.67f ? "下部" : "中部";
            uw_str_appendf(&s, "\n  - [%s] %s 图层「%s」位于%s%s (中心 %.0f,%.0f, 尺寸 %.0f×%.0f)%s", l->id, ENUM_LAYER_TYPE[l->type],
                           l->name ? l->name : "", vpos, hpos, l->x, l->y, q.w * l->scale, q.h * l->scale, l->visible ? "" : " [隐藏]");
            if (l->type == UW_LAYER_TEXT) {
                char tc[10];
                refl_color_to_hex(l->text.color, tc);
                uw_str_appendf(&s, " 文字「%s」字号 %.0f 颜色 %s", l->text.text ? l->text.text : "", l->text.size, tc);
            }
        }
        uw_str_append(&s, "\n");
    }
    OUT_STR("description", s.ptr ? s.ptr : "");
    uw_str_free(&s);
    return true;
}

/* sample the rendered canvas: average luminance inside a rect */
static u8 *g_rb;
static int g_rbw, g_rbh;
static bool readback_canvas(void) {
    if (!E->canvas.tex) return false;
    int w = E->canvas.w, h = E->canvas.h;
    if (g_rbw != w || g_rbh != h) { uw_free(g_rb); g_rb = (u8 *)uw_alloc((size_t)w * h * 4); g_rbw = w; g_rbh = h; }
    return composer_readback(&E->canvas, g_rb);
}
static f32 srgb_lin(f32 c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static f32 rel_lum(UwColor c) { return 0.2126f * srgb_lin(c.r) + 0.7152f * srgb_lin(c.g) + 0.0722f * srgb_lin(c.b); }
static f32 region_lum(UwRect r) {
    int x0 = UW_CLAMP((int)r.x, 0, g_rbw - 1), y0 = UW_CLAMP((int)r.y, 0, g_rbh - 1);
    int x1 = UW_CLAMP((int)(r.x + r.w), x0 + 1, g_rbw), y1 = UW_CLAMP((int)(r.y + r.h), y0 + 1, g_rbh);
    f64 acc = 0;
    int n = 0;
    int step = UW_MAX(1, (x1 - x0) / 48);
    for (int y = y0; y < y1; y += step)
        for (int x = x0; x < x1; x += step) {
            const u8 *p = g_rb + ((size_t)y * g_rbw + x) * 4;
            acc += rel_lum(uw_rgba(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, 1));
            n++;
        }
    return n ? (f32)(acc / n) : 0;
}

static const char *ENUM_BG_TYPE_ZH(UwBgType t) {
    switch (t) {
    case UW_BG_COLOR: return "纯色";
    case UW_BG_GRADIENT: return "渐变";
    case UW_BG_IMAGE: return "图片";
    case UW_BG_VIDEO: return "视频";
    case UW_BG_EFFECT: return "动效";
    default: return "底色";
    }
}

static bool cmd_check_layout(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    bool have_px = readback_canvas();
    LayerRes *res = composer_res(E->comp);
    f64 t = editor_time();
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (project_region_source(p, (UwWallId)w) != (UwWallId)w) continue;
        UwRect wr = project_wall_rect(p, (UwWallId)w);
        if (wr.w < 1) continue;
        UwLayer *ls = p->walls[w].layers;
        size_t n = uw_vec_len(ls);
        for (size_t i = 0; i < n; i++) {
            UwLayer *l = &ls[i];
            if (!l->visible || l->type == UW_LAYER_EFFECT) continue;
            LayerQuad q;
            layers_quad(res, p, (UwWallId)w, l, t, 1, &q);
            UwRect b = q.bounds;
            char msg[320];
            msg[0] = 0;
            f32 sm = (f32)p->safe_margin;
            if (b.x < wr.x - 1 || b.x + b.w > wr.x + wr.w + 1 || b.y < wr.y - 1 || b.y + b.h > wr.y + wr.h + 1)
                snprintf(msg, sizeof msg, "超出%s边界，会被裁切", project_wall_name((UwWallId)w));
            else if (w != UW_WALL_CENTER && sm > 0 && (b.x < wr.x + sm || b.x + b.w > wr.x + wr.w - sm))
                snprintf(msg, sizeof msg, "距离墙角少于安全边距 %.0f px，投影融合/墙角处可能变形", sm);
            if (msg[0]) {
                yyjson_mut_val *o = yyjson_mut_obj(c->doc);
                yyjson_mut_obj_add_strcpy(c->doc, o, "layer", l->id);
                yyjson_mut_obj_add_strcpy(c->doc, o, "issue", msg);
                yyjson_mut_arr_append(arr, o);
            }
            for (size_t k = i + 1; k < n; k++) {
                UwLayer *m = &ls[k];
                if (!m->visible || m->type == UW_LAYER_EFFECT || m->type == UW_LAYER_SHAPE || l->type == UW_LAYER_SHAPE) continue;
                LayerQuad q2;
                layers_quad(res, p, (UwWallId)w, m, t, 1, &q2);
                UwRect b2 = q2.bounds;
                f32 ix = UW_MIN(b.x + b.w, b2.x + b2.w) - UW_MAX(b.x, b2.x), iy = UW_MIN(b.y + b.h, b2.y + b2.h) - UW_MAX(b.y, b2.y);
                if (ix > 4 && iy > 4 && ix * iy > 0.08f * UW_MIN(b.w * b.h, b2.w * b2.h)) {
                    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
                    yyjson_mut_obj_add_strcpy(c->doc, o, "layer", l->id);
                    yyjson_mut_obj_add_strcpy(c->doc, o, "issue", ui_fmt("与图层 %s (%s) 重叠", m->id, m->name ? m->name : ""));
                    yyjson_mut_arr_append(arr, o);
                }
            }
            if (have_px && l->type == UW_LAYER_TEXT) {
                f32 bgl = region_lum((UwRect){ b.x - b.w * 0.05f, b.y - b.h * 0.3f, b.w * 1.1f, b.h * 0.25f });
                f32 tl = rel_lum(l->text.color);
                f32 ratio = (UW_MAX(bgl, tl) + 0.05f) / (UW_MIN(bgl, tl) + 0.05f);
                if (ratio < 3.0f) {
                    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
                    yyjson_mut_obj_add_strcpy(c->doc, o, "layer", l->id);
                    yyjson_mut_obj_add_strcpy(c->doc, o, "issue", ui_fmt("文字与背景对比度偏低 (%.1f:1，建议 ≥ 4.5:1)，远处观众可能看不清", ratio));
                    yyjson_mut_arr_append(arr, o);
                }
            }
        }
    }
    /* the opening: a layer that covers its whole region but fades / zooms in shows the region's own background first
       (at the very first frame, and at every start of its clip / every loop) */
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (project_region_source(p, (UwWallId)w) != (UwWallId)w) continue;
        UwRect wr = project_wall_rect(p, (UwWallId)w);
        if (wr.w < 1) continue;
        UwLayer *ls = p->walls[w].layers;
        for (size_t i = 0; i < uw_vec_len(ls); i++) {
            UwLayer *l = &ls[i];
            if (!l->visible || !l->anim_in || l->in_dur <= 0.05f) continue;
            if (l->type == UW_LAYER_TEXT || l->type == UW_LAYER_SCRIPT) continue;
            if (l->type == UW_LAYER_EFFECT && (l->blend != UW_BLEND_NORMAL || l->opacity < 0.8f)) continue;   /* screen / add or see-through: nothing is covered */
            LayerQuad q;
            layers_quad(res, p, (UwWallId)w, l, t, 1, &q);
            f32 ix = UW_MIN(q.bounds.x + q.bounds.w, wr.x + wr.w) - UW_MAX(q.bounds.x, wr.x);
            f32 iy = UW_MIN(q.bounds.y + q.bounds.h, wr.y + wr.h) - UW_MAX(q.bounds.y, wr.y);
            if (ix <= 0 || iy <= 0 || ix * iy < 0.9f * wr.w * wr.h) continue;
            f64 s, e;
            project_layer_range(p, l, &s, &e);
            yyjson_mut_val *o = yyjson_mut_obj(c->doc);
            yyjson_mut_obj_add_strcpy(c->doc, o, "layer", l->id);
            yyjson_mut_obj_add_strcpy(c->doc, o, "kind", "opening");
            yyjson_mut_obj_add_strcpy(c->doc, o, "issue",
                ui_fmt("开场露底：它铺满整个%s（像是这块区域的背景），却设置了入场动画「%s」%.1f 秒。在 %.1f 秒%s它还是透明的，"
                       "观众先看到区域自己的背景（%s），然后它才出现。改法：update_layer 把 anim_in 设为 none（背景层不需要入场动画），"
                       "或者把区域背景改成和它一致；改完用 look_at {time:%.1f} 确认。",
                       project_wall_name((UwWallId)w), ENUM_ANIM_IN[l->anim_in], l->in_dur, s, s < 0.05 ? "（开场首帧，每次循环开头也一样）" : "（这一段开始时）",
                       ENUM_BG_TYPE_ZH(p->walls[w].bg.type), s));
            yyjson_mut_arr_append(arr, o);
        }
    }
    OUT_INT("issue_count", yyjson_mut_arr_size(arr));
    OUT_VAL("issues", arr);
    return true;
}

/* k-means palette */
static void kmeans_palette(const u8 *rgba, int w, int h, int stride_px, UwColor *out, int k) {
    f32 cen[8][3];
    int n = 0;
    f32 (*pts)[3] = (f32(*)[3])uw_alloc(sizeof(f32) * 3 * 4096);
    int step = UW_MAX(1, (int)sqrtf((f32)w * h / 4096.0f));
    for (int y = 0; y < h && n < 4096; y += step)
        for (int x = 0; x < w && n < 4096; x += step) {
            const u8 *p = rgba + ((size_t)y * stride_px + x) * 4;
            if (p[3] < 128) continue;
            pts[n][0] = p[0] / 255.0f; pts[n][1] = p[1] / 255.0f; pts[n][2] = p[2] / 255.0f;
            n++;
        }
    for (int i = 0; i < k; i++) { int j = n ? (i * n) / k : 0; for (int d = 0; d < 3; d++) cen[i][d] = n ? pts[j][d] : 0; }
    int *asg = (int *)uw_alloc(sizeof(int) * (size_t)UW_MAX(n, 1));
    int cnt[8];
    for (int it = 0; it < 12; it++) {
        for (int i = 0; i < n; i++) {
            f32 best = 1e9f; int bi = 0;
            for (int j = 0; j < k; j++) {
                f32 dd = 0; for (int d = 0; d < 3; d++) { f32 t = pts[i][d] - cen[j][d]; dd += t * t; }
                if (dd < best) { best = dd; bi = j; }
            }
            asg[i] = bi;
        }
        f32 acc[8][3] = { 0 };
        memset(cnt, 0, sizeof cnt);
        for (int i = 0; i < n; i++) { cnt[asg[i]]++; for (int d = 0; d < 3; d++) acc[asg[i]][d] += pts[i][d]; }
        for (int j = 0; j < k; j++) if (cnt[j]) for (int d = 0; d < 3; d++) cen[j][d] = acc[j][d] / cnt[j];
    }
    /* sort by population */
    int ord[8];
    for (int j = 0; j < k; j++) ord[j] = j;
    for (int a = 0; a < k; a++) for (int b = a + 1; b < k; b++) if (cnt[ord[b]] > cnt[ord[a]]) { int t = ord[a]; ord[a] = ord[b]; ord[b] = t; }
    for (int j = 0; j < k; j++) out[j] = uw_rgba(cen[ord[j]][0], cen[ord[j]][1], cen[ord[j]][2], 1);
    uw_free(asg);
    uw_free(pts);
}

static bool cmd_palette(ApiCall *c) {
    const char *src = api_str(c, "source");
    if (!src) return api_fail(c, "缺少 source: 素材 ID，或 left/center/right (取当前画面)");
    UwColor pal[5];
    int w = wall_from_name(src);
    if (w >= 0) {
        if (!readback_canvas()) return api_fail(c, "画面尚未渲染");
        UwRect r = project_wall_rect(E->proj, (UwWallId)w);
        kmeans_palette(g_rb + (size_t)r.x * 4, (int)r.w, (int)r.h, g_rbw, pal, 5);
    } else {
        const UwAsset *a = project_find_asset(E->proj, src);
        if (!a) return api_fail(c, "找不到素材 %s", src);
        u8 *px = NULL;
        int iw = 0, ih = 0;
        if (a->type == UW_ASSET_IMAGE) {
            void *data;
            size_t size;
            if (asset_read_all(a, &data, &size)) { image_load_rgba_mem(data, size, &iw, &ih, &px); uw_free(data); }
        } else if (a->type == UW_ASSET_VIDEO) {
            UwMediaIo io;
            const char *path;
            if (asset_media_io(a, &io, &path)) media_thumbnail(path, path ? NULL : &io, a->info.duration * 0.3, 320, 180, &px, &iw, &ih);
        }
        if (!px) return api_fail(c, "无法读取素材图像");
        kmeans_palette(px, iw, ih, iw, pal, 5);
        uw_free(px);
    }
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < 5; i++) { char hex[10]; refl_color_to_hex(pal[i], hex); yyjson_mut_arr_add_strcpy(c->doc, arr, hex); }
    OUT_VAL("colors", arr);
    OUT_STR("note", "按占比从高到低排列");
    return true;
}

/* ---- canvas & walls ---------------------------------------------------------------------------------- */
static bool cmd_set_split(ApiCall *c) {
    UwProject *p = E->proj;
    int a = p->split[0], b = p->split[1];
    if (api_has(c, "left_width")) a = (int)api_num(c, "left_width", a);
    if (api_has(c, "right_width")) b = p->canvas_w - (int)api_num(c, "right_width", p->canvas_w - b);
    if (api_has(c, "split_left_center")) a = (int)api_num(c, "split_left_center", a);
    if (api_has(c, "split_center_right")) b = (int)api_num(c, "split_center_right", b);
    const char *preset = api_str(c, "preset");
    if (preset) {
        if (!strcmp(preset, "1:2:1")) { a = p->canvas_w / 4; b = p->canvas_w * 3 / 4; }
        else if (!strcmp(preset, "thirds")) { a = p->canvas_w / 3; b = p->canvas_w * 2 / 3; }
        else if (!strcmp(preset, "1:3:1")) { a = p->canvas_w / 5; b = p->canvas_w * 4 / 5; }
        else return api_fail(c, "preset 需要 1:2:1 / thirds / 1:3:1");
    }
    if (a < 0 || b > p->canvas_w || a > b) return api_fail(c, "分割位置无效 (0 ≤ 左 ≤ 右 ≤ %d)", p->canvas_w);
    /* locks: the user's protection against accidental drags - change locked lines only after asking, with unlock:true */
    yyjson_val *lk = api_val(c, "locks");
    if (yyjson_is_obj(lk)) {
        yyjson_val *v;
        if ((v = yyjson_obj_get(lk, "split")) && yyjson_is_bool(v)) p->split_lock = yyjson_get_bool(v);
        if ((v = yyjson_obj_get(lk, "corners")) && yyjson_is_bool(v)) p->corner_lock = yyjson_get_bool(v);
        if ((v = yyjson_obj_get(lk, "video_frame")) && yyjson_is_bool(v)) p->frame_lock = yyjson_get_bool(v);
        editor_changed(false);
    }
    bool unlock = api_bool(c, "unlock", false);
    if ((a != p->split[0] || b != p->split[1]) && p->split_lock && !unlock)
        return api_fail(c, "用户锁定了区域分界线（防止误拖）。确实需要改时先问用户，同意后加 unlock:true 再调用");
    editor_set_split(a, b);
    yyjson_val *cn = api_val(c, "corners");
    if (cn && p->corner_lock && !unlock) return api_fail(c, "用户锁定了真实转角辅助线。确实需要改时先问用户，同意后加 unlock:true 再调用");
    if (cn) {
        if (yyjson_arr_size(cn) != 2) return api_fail(c, "corners 需要 [左转角 x, 右转角 x]（画布像素；0 = 放在当前分界线上）");
        int c0 = (int)yyjson_get_num(yyjson_arr_get(cn, 0)), c1 = (int)yyjson_get_num(yyjson_arr_get(cn, 1));
        if (c0 <= 0) c0 = p->split[0];
        if (c1 <= 0) c1 = p->split[1];
        if (c0 < 1 || c1 < 1 || c0 >= p->canvas_w || c1 >= p->canvas_w || c0 >= c1) return api_fail(c, "转角位置无效 (0 < 左 < 右 < %d，或 0 表示放在分界线上)", p->canvas_w);
        editor_set_corners(c0, c1);
    }
    yyjson_val *cc = api_val(c, "corner_correction");
    if (yyjson_is_obj(cc)) { warp_from_json(&p->warp, cc); editor_changed(false); }
    {
        yyjson_mut_val *tc = yyjson_mut_arr(c->doc);
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 0));
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 1));
        yyjson_mut_obj_add_val(c->doc, c->out, "true_corners", tc);
        yyjson_mut_obj_add_val(c->doc, c->out, "corner_correction", warp_to_json(c->doc, &p->warp));
        yyjson_mut_val *lo = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_bool(c->doc, lo, "split", p->split_lock);
        yyjson_mut_obj_add_bool(c->doc, lo, "corners", p->corner_lock);
        yyjson_mut_obj_add_bool(c->doc, lo, "video_frame", p->frame_lock);
        yyjson_mut_obj_add_val(c->doc, c->out, "locks", lo);
    }
    OUT_INT("left_width", p->split[0]);
    OUT_INT("center_width", p->split[1] - p->split[0]);
    OUT_INT("right_width", p->canvas_w - p->split[1]);
    return true;
}

static bool cmd_set_project(ApiCall *c) {
    UwProject *p = E->proj;
    bool media = false;
    if (api_str(c, "title")) { uw_free(p->title); p->title = uw_strdup(api_str(c, "title")); }
    if (api_has(c, "loop")) { p->loop = api_bool(c, "loop", p->loop); media = true; }
    if (api_has(c, "master_volume")) p->master_volume = (f32)UW_CLAMP(api_num(c, "master_volume", 1), 0, 2);
    if (api_has(c, "safe_margin")) p->safe_margin = (int)UW_CLAMP(api_num(c, "safe_margin", 60), 0, 1000);
    if (api_str(c, "wall_link")) {
        int lk = refl_enum_parse(ENUM_LINK, 3, api_str(c, "wall_link"));
        if (lk < 0) return api_fail(c, "wall_link 需要 none / copy / mirror");
        p->wall_link = (UwWallLink)lk;
    }
    if (api_has(c, "canvas_width") || api_has(c, "canvas_height")) {
        int nw = (int)api_num(c, "canvas_width", p->canvas_w), nh = (int)api_num(c, "canvas_height", p->canvas_h);
        if (nw < 640 || nw > 16384 || nh < 240 || nh > 4320) return api_fail(c, "画布尺寸超出范围 (宽 640~16384，高 240~4320)");
        /* keep the wall proportions */
        int a = (int)lround((f64)p->split[0] * nw / p->canvas_w), b = (int)lround((f64)p->split[1] * nw / p->canvas_w);
        for (int k = 0; k < 2; k++) if (p->corner[k] > 0) p->corner[k] = UW_CLAMP((int)lround((f64)p->corner[k] * nw / p->canvas_w), 1, nw - 1);
        if (p->corner[0] <= 0) p->corner[0] = UW_CLAMP(a, 1, nw - 1);   /* corners on the splits scale with them */
        if (p->corner[1] <= 0) p->corner[1] = UW_CLAMP(b, 1, nw - 1);
        p->canvas_w = nw;
        p->canvas_h = nh;
        editor_set_split(a, b);
        media = true;
    }
    const char *bgm = api_str(c, "bgm");
    if (bgm) {
        if (!bgm[0]) p->bgm_asset[0] = 0;
        else {
            const UwAsset *a = project_find_asset(p, bgm);
            if (!a || (a->type != UW_ASSET_AUDIO && a->type != UW_ASSET_VIDEO)) return api_fail(c, "bgm 需要音频 (或带声音的视频) 素材 ID，传空字符串关闭背景音乐");
            snprintf(p->bgm_asset, sizeof p->bgm_asset, "%s", bgm);
        }
        media = true;
    }
    if (api_has(c, "bgm_volume")) p->bgm_volume = (f32)UW_CLAMP(api_num(c, "bgm_volume", 1), 0, 2);
    editor_changed(media);
    return true;
}

static bool cmd_set_fill(ApiCall *c) {
    if (!apply_patch(c, &REFL_FILL, &E->proj->fill, "fill")) return false;
    editor_changed(false);
    OUT_VAL("fill", refl_to_json(c->doc, &REFL_FILL, &E->proj->fill));
    return true;
}

static bool cmd_set_wall_bg(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    UwWallBg *bg = &E->proj->walls[w].bg;
    UwBgType before = bg->type;
    if (!apply_patch(c, &REFL_WALLBG, bg, "background")) return false;
    if (bg->type == UW_BG_VIDEO_BLUR && w == UW_WALL_CENTER) { bg->type = before; return api_fail(c, "中墙本身播放视频，video_blur 只能用于 left / right / bar_left / bar_right"); }
    if (bg->type == UW_BG_VIDEO_BLUR && before != UW_BG_VIDEO_BLUR) bg->custom_type = before;
    if ((bg->type == UW_BG_IMAGE) && !project_find_asset(E->proj, bg->asset)) return api_fail(c, "图片背景需要有效的 asset (图片素材 ID)");
    if (bg->type == UW_BG_VIDEO) {
        const UwAsset *va = project_find_asset(E->proj, bg->asset);
        if (!va || va->type != UW_ASSET_VIDEO) return api_fail(c, "视频背景需要有效的 asset (视频素材 ID)");
    }
    editor_changed(true);
    OUT_VAL("background", refl_to_json(c->doc, &REFL_WALLBG, bg));
    return true;
}

/* ---- playlist ----------------------------------------------------------------------------------------- */
static bool cmd_add_clip(ApiCall *c) {
    const char *a = api_str(c, "asset");
    if (!a) return api_fail(c, "缺少 asset (视频素材 ID)");
    const UwAsset *as = project_find_asset(E->proj, a);
    if (!as || as->type != UW_ASSET_VIDEO) return api_fail(c, "%s 不是视频素材", a);
    UwClip *cl = editor_add_clip(a, (int)api_num(c, "index", -1));
    if (!cl) return api_fail(c, "添加失败");
    OUT_STR("id", cl->id);
    return true;
}
static bool cmd_remove_clip(ApiCall *c) {
    UwClip *cl = arg_clip(c, NULL);
    if (!cl) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", cl->id);
    return editor_remove_clip(id);
}
static bool cmd_move_clip(ApiCall *c) {
    UwClip *cl = arg_clip(c, NULL);
    if (!cl) return false;
    if (!api_has(c, "to_index")) return api_fail(c, "缺少 to_index");
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", cl->id);
    return editor_move_clip(id, (int)api_num(c, "to_index", 0));
}
static bool cmd_update_clip(ApiCall *c) {
    UwClip *cl = arg_clip(c, NULL);
    if (!cl) return false;
    UwClip before = *cl;
    if (!apply_patch(c, &REFL_CLIP, cl, "patch")) return false;
    if (yyjson_obj_get(api_val(c, "patch"), "fill") && !yyjson_obj_get(api_val(c, "patch"), "fill_override")) cl->fill_override = true;
    bool media = before.in != cl->in || before.out != cl->out || strcmp(before.asset, cl->asset) || before.transition != cl->transition ||
                 before.transition_dur != cl->transition_dur;
    editor_changed(media);
    OUT_VAL("clip", clip_to_json(c->doc, cl));
    return true;
}

/* ---- layers ------------------------------------------------------------------------------------------- */
/* keep derived fields sensible after a patch (e.g. marquee needs a visible window) */
static void normalize_layer(UwLayer *l, UwWallId w) {
    if (l->type == UW_LAYER_TEXT && l->loop == UW_LOOP_MARQUEE && l->w <= 600.0f) {
        UwRect wr = project_wall_rect(E->proj, w);
        l->w = UW_MAX(wr.w - 2.0f * (f32)E->proj->safe_margin, 200.0f);
        l->x = wr.w * 0.5f;
    }
}

static void finish_layer(ApiCall *c, UwLayer *l, UwWallId w) {
    if (api_val(c, "properties")) apply_patch(c, &REFL_LAYER, l, "properties");
    normalize_layer(l, w);
    if (api_has(c, "x")) l->x = (f32)api_num(c, "x", l->x);
    if (api_has(c, "y")) l->y = (f32)api_num(c, "y", l->y);
    if (api_str(c, "name")) { uw_free(l->name); l->name = uw_strdup(api_str(c, "name")); }
    editor_changed(false);
    OUT_STR("id", l->id);
    OUT_VAL("layer", layer_summary(c->doc, w, l));
}

static bool cmd_add_text(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    const char *text = api_str(c, "text");
    if (!text || !text[0]) return api_fail(c, "缺少 text");
    UwLayer *l = editor_add_layer((UwWallId)w, UW_LAYER_TEXT, NULL, text);
    if (!l) return api_fail(c, "添加失败");
    if (api_has(c, "size")) l->text.size = (f32)UW_CLAMP(api_num(c, "size", 96), 8, 1000);
    if (api_has(c, "weight")) l->text.weight = (int)UW_CLAMP(api_num(c, "weight", 700), 100, 900);
    if (api_str(c, "color")) refl_color_from_hex(api_str(c, "color"), &l->text.color);
    if (api_str(c, "font")) { uw_free(l->text.font); l->text.font = uw_strdup(api_str(c, "font")); }
    finish_layer(c, l, (UwWallId)w);
    return !c->err[0];
}

static bool cmd_add_image(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    const char *a = api_str(c, "asset");
    const UwAsset *as = a ? project_find_asset(E->proj, a) : NULL;
    if (!as || as->type != UW_ASSET_IMAGE) return api_fail(c, "asset 需要图片素材 ID (先 list_assets，或让用户 request_user_file 选择)");
    UwLayer *l = editor_add_layer((UwWallId)w, UW_LAYER_IMAGE, a, NULL);
    if (api_has(c, "width") || api_has(c, "height")) {
        f32 ar = l->w / UW_MAX(l->h, 1.0f);
        if (api_has(c, "width")) { l->w = (f32)api_num(c, "width", l->w); if (!api_has(c, "height")) l->h = l->w / ar; }
        if (api_has(c, "height")) { l->h = (f32)api_num(c, "height", l->h); if (!api_has(c, "width")) l->w = l->h * ar; }
    }
    finish_layer(c, l, (UwWallId)w);
    return !c->err[0];
}

static bool cmd_add_video(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    const char *a = api_str(c, "asset");
    const UwAsset *as = a ? project_find_asset(E->proj, a) : NULL;
    if (!as || as->type != UW_ASSET_VIDEO) return api_fail(c, "asset 需要视频素材 ID");
    UwLayer *l = editor_add_layer((UwWallId)w, UW_LAYER_VIDEO, a, NULL);
    if (api_has(c, "width") || api_has(c, "height")) {
        f32 ar = l->w / UW_MAX(l->h, 1.0f);
        if (api_has(c, "width")) { l->w = (f32)api_num(c, "width", l->w); if (!api_has(c, "height")) l->h = l->w / ar; }
        if (api_has(c, "height")) { l->h = (f32)api_num(c, "height", l->h); if (!api_has(c, "width")) l->w = l->h * ar; }
    }
    editor_changed(true);
    finish_layer(c, l, (UwWallId)w);
    return !c->err[0];
}

static bool cmd_add_shape(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    UwLayer *l = editor_add_layer((UwWallId)w, UW_LAYER_SHAPE, NULL, NULL);
    if (api_has(c, "width")) l->w = (f32)api_num(c, "width", l->w);
    if (api_has(c, "height")) l->h = (f32)api_num(c, "height", l->h);
    if (api_str(c, "color")) refl_color_from_hex(api_str(c, "color"), &l->shape_color);
    if (api_has(c, "radius")) l->shape_radius = (f32)api_num(c, "radius", l->shape_radius);
    finish_layer(c, l, (UwWallId)w);
    return !c->err[0];
}

static bool cmd_add_effect(ApiCall *c) {
    int w = arg_wall(c, "wall", true);
    if (w < 0) return false;
    int fx = refl_enum_parse(ENUM_EFFECT, 5, api_str(c, "effect"));
    if (fx < 0) return api_fail(c, "effect 需要 flow_gradient / particles / light_sweep / aurora / dot_grid");
    UwLayer *l = editor_add_layer((UwWallId)w, UW_LAYER_EFFECT, NULL, NULL);
    l->effect = (UwEffect)fx;
    finish_layer(c, l, (UwWallId)w);
    return !c->err[0];
}

static bool cmd_update_layer(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    if (!apply_patch(c, &REFL_LAYER, l, "patch")) return false;
    normalize_layer(l, w);
    editor_changed(false);
    OUT_VAL("layer", layer_summary(c->doc, w, l));
    return true;
}

static bool cmd_delete_layer(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    return editor_delete_layer(id);
}

static bool cmd_duplicate_layer(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    UwLayer *n = editor_duplicate_layer(id);
    if (!n) return api_fail(c, "复制失败");
    OUT_STR("id", n->id);
    return true;
}

static bool cmd_move_layer(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    int t = wall_from_name(api_str(c, "wall"));
    if (t < 0) return api_fail(c, "wall 需要 left / center / right / bar_left / bar_right");
    if (t == (int)w) return api_fail(c, "图层已经在%s", project_wall_name(w));
    UwProject *p = E->proj;
    if (project_region_source(p, (UwWallId)t) != (UwWallId)t) return api_fail(c, "%s跟随另一侧（左右联动），不能单独放图层", project_wall_name((UwWallId)t));
    if (editor_region_locked((UwWallId)t) || editor_region_locked(w)) return api_fail(c, "区域已锁定（set_region_mode 可解锁）");
    if (project_wall_rect(p, (UwWallId)t).w < 1) return api_fail(c, "%s现在没有宽度", project_wall_name((UwWallId)t));
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    bool keep = api_bool(c, "keep_position", true);
    UwLayer *nl = editor_move_layer_to(id, (UwWallId)t, true);
    if (!nl) return api_fail(c, "无法移动");
    if (!keep) {                          /* centre it in the new region */
        UwRect r = project_wall_rect(p, (UwWallId)t);
        nl->x = r.w * 0.5f;
        nl->y = r.h * 0.5f;
    }
    OUT_STR("wall", ENUM_WALL[t]);
    OUT_VAL("layer", layer_summary(c->doc, (UwWallId)t, nl));
    return true;
}

static bool cmd_reorder_layer(ApiCall *c) {
    UwWallId w;
    int idx;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    project_find_layer(E->proj, l->id, &w, &idx);
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    const char *to = api_str(c, "to");
    int n = (int)uw_vec_len(E->proj->walls[w].layers);
    int delta = (int)api_num(c, "delta", 0);
    if (to && !strcmp(to, "top")) delta = n - 1 - idx;
    else if (to && !strcmp(to, "bottom")) delta = -idx;
    else if (!delta) return api_fail(c, "需要 to=top/bottom 或 delta=±n");
    return editor_move_layer(id, delta);
}

static bool cmd_align(ApiCall *c) {
    yyjson_val *ids = api_val(c, "ids");
    const char *al = api_str(c, "align");
    if (!yyjson_is_arr(ids) || !al) return api_fail(c, "需要 ids (图层 ID 数组) 与 align");
    bool safe = api_str(c, "reference") && !strcmp(api_str(c, "reference"), "safe_area");
    size_t i, n;
    yyjson_val *it;
    int count = 0;
    yyjson_arr_foreach(ids, i, n, it) {
        UwWallId w;
        UwLayer *l = project_find_layer(E->proj, yyjson_get_str(it), &w, NULL);
        if (!l) return api_fail(c, "找不到图层 %s", yyjson_get_str(it));
        UwRect wr = project_wall_rect(E->proj, w);
        f32 m = safe ? (f32)E->proj->safe_margin : 0;
        f32 bw, bh;
        layers_box(composer_res(E->comp), l, &bw, &bh);
        bw *= l->scale;
        bh *= l->scale;
        if (!strcmp(al, "center")) l->x = wr.w * 0.5f;
        else if (!strcmp(al, "left")) l->x = m + bw * 0.5f;
        else if (!strcmp(al, "right")) l->x = wr.w - m - bw * 0.5f;
        else if (!strcmp(al, "middle")) l->y = wr.h * 0.5f;
        else if (!strcmp(al, "top")) l->y = m + bh * 0.5f;
        else if (!strcmp(al, "bottom")) l->y = wr.h - m - bh * 0.5f;
        else return api_fail(c, "align 需要 left/center/right/top/middle/bottom");
        count++;
    }
    editor_changed(false);
    OUT_INT("aligned", count);
    return true;
}

static bool cmd_distribute(ApiCall *c) {
    yyjson_val *ids = api_val(c, "ids");
    if (!yyjson_is_arr(ids) || yyjson_arr_size(ids) < 2) return api_fail(c, "ids 至少需要 2 个同一面墙上的图层");
    const char *axis = api_str(c, "axis");
    bool vert = !axis || strcmp(axis, "horizontal") != 0;
    f32 gap = (f32)api_num(c, "gap", 40);
    /* stack along the axis, centred on the wall */
    UwLayer *ls[32];
    f32 sz[32];
    int n = 0;
    UwWallId w0 = UW_WALL_LEFT;
    size_t i, cnt;
    yyjson_val *it;
    f32 total = 0;
    yyjson_arr_foreach(ids, i, cnt, it) {
        if (n >= 32) break;
        UwWallId w;
        UwLayer *l = project_find_layer(E->proj, yyjson_get_str(it), &w, NULL);
        if (!l) return api_fail(c, "找不到图层 %s", yyjson_get_str(it));
        if (n && w != w0) return api_fail(c, "图层必须在同一面墙上");
        w0 = w;
        f32 bw, bh;
        layers_box(composer_res(E->comp), l, &bw, &bh);
        sz[n] = (vert ? bh : bw) * l->scale;
        total += sz[n];
        ls[n++] = l;
    }
    total += gap * (n - 1);
    UwRect wr = project_wall_rect(E->proj, w0);
    f32 pos = ((vert ? wr.h : wr.w) - total) * 0.5f;
    for (int k = 0; k < n; k++) {
        if (vert) ls[k]->y = pos + sz[k] * 0.5f; else ls[k]->x = pos + sz[k] * 0.5f;
        pos += sz[k] + gap;
    }
    editor_changed(false);
    return true;
}

static bool cmd_set_animation(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    int v;
    if (api_str(c, "enter")) { if ((v = refl_enum_parse(ENUM_ANIM_IN, UW_IN_COUNT, api_str(c, "enter"))) < 0) return api_fail(c, "enter 无效，见 get_catalog"); l->anim_in = (UwAnimIn)v; }
    if (api_str(c, "exit")) { if ((v = refl_enum_parse(ENUM_ANIM_IN, UW_IN_COUNT, api_str(c, "exit"))) < 0) return api_fail(c, "exit 无效"); l->anim_out = (UwAnimIn)v; }
    if (api_str(c, "loop")) { if ((v = refl_enum_parse(ENUM_ANIM_LOOP, UW_LOOP_COUNT, api_str(c, "loop"))) < 0) return api_fail(c, "loop 无效，见 get_catalog"); l->loop = (UwAnimLoop)v; }
    if (api_has(c, "enter_duration")) l->in_dur = (f32)UW_CLAMP(api_num(c, "enter_duration", 0.8), 0, 30);
    if (api_has(c, "exit_duration")) l->out_dur = (f32)UW_CLAMP(api_num(c, "exit_duration", 0.6), 0, 30);
    if (api_has(c, "loop_speed")) l->loop_speed = (f32)UW_CLAMP(api_num(c, "loop_speed", 1), 0, 10);
    if (api_has(c, "loop_amount")) l->loop_amount = (f32)UW_CLAMP(api_num(c, "loop_amount", 0.5), 0, 1);
    normalize_layer(l, w);
    editor_changed(false);
    OUT_VAL("layer", layer_summary(c->doc, w, l));
    return true;
}

static bool cmd_set_layer_time(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    if (api_bool(c, "whole_timeline", false)) { l->start = l->end = 0; l->anchor_clip[0] = 0; }
    else {
        if (api_str(c, "anchor_clip")) {
            const char *ac = api_str(c, "anchor_clip");
            if (ac[0] && !project_find_clip(E->proj, ac, NULL)) return api_fail(c, "找不到片段 %s", ac);
            snprintf(l->anchor_clip, UW_ID_LEN, "%s", ac);
        }
        if (!api_has(c, "start") || !api_has(c, "end")) return api_fail(c, "需要 start 与 end (秒)，或 whole_timeline=true");
        l->start = api_num(c, "start", 0);
        l->end = api_num(c, "end", 0);
        if (l->end <= l->start) return api_fail(c, "end 必须大于 start");
    }
    editor_changed(false);
    OUT_VAL("layer", layer_summary(c->doc, w, l));
    return true;
}

static bool cmd_keyframe(ApiCall *c) {
    UwWallId w;
    UwLayer *l = arg_layer(c, &w);
    if (!l) return false;
    int prop = refl_enum_parse(ENUM_PROP, UW_PROP_COUNT, api_str(c, "property"));
    if (prop < 0) return api_fail(c, "property 需要 x / y / scale / rotation / opacity");
    if (api_bool(c, "clear", false)) { uw_vec_clear(l->keys[prop]); editor_changed(false); return true; }
    if (!api_has(c, "time") || !api_has(c, "value")) return api_fail(c, "需要 time (相对图层开始的秒数) 与 value");
    UwKey k = { api_num(c, "time", 0), (f32)api_num(c, "value", 0), UW_EASE_IN_OUT };
    int e = refl_enum_parse(ENUM_EASE, UW_EASE_COUNT, api_str(c, "ease"));
    if (e >= 0) k.ease = (UwEase)e;
    size_t i = 0;
    while (i < uw_vec_len(l->keys[prop]) && l->keys[prop][i].t < k.t - 1e-6) i++;
    if (i < uw_vec_len(l->keys[prop]) && fabs(l->keys[prop][i].t - k.t) < 1e-6) l->keys[prop][i] = k;
    else uw_vec_insert(l->keys[prop], i, k);
    editor_changed(false);
    OUT_INT("keyframes", uw_vec_len(l->keys[prop]));
    return true;
}

/* ---- assets / files ---------------------------------------------------------------------------------------- */
static bool cmd_request_file(ApiCall *c) {
    const char *kind = api_str(c, "kind");
    UwFileKind fk = !kind ? UW_FILES_MEDIA : !strcmp(kind, "video") ? UW_FILES_VIDEO : !strcmp(kind, "image") ? UW_FILES_IMAGE
                  : !strcmp(kind, "audio") ? UW_FILES_AUDIO : !strcmp(kind, "font") ? UW_FILES_FONT : UW_FILES_MEDIA;
    const char *purpose = api_str(c, "purpose");
    char *title = uw_fmt("AI 助手请求选择文件%s%s", purpose ? "：" : "", purpose ? purpose : "");
    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, title, fk, api_bool(c, "multiple", false));
    uw_free(title);
    if (!paths) return api_fail(c, "用户取消了文件选择");
    size_t before = uw_vec_len(E->proj->assets);
    editor_import(paths, (int)uw_vec_len(paths), fk == UW_FILES_VIDEO && api_bool(c, "add_to_playlist", true));
    uw_free_paths(paths);
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t i = before; i < uw_vec_len(E->proj->assets); i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", E->proj->assets[i].id);
        yyjson_mut_obj_add_str(c->doc, o, "type", ENUM_ASSET[E->proj->assets[i].type]);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", E->proj->assets[i].name);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("imported", arr);
    return true;
}

/* files the user handed over (attachments in the chat): imported without a dialog */
static bool cmd_import_files(ApiCall *c) {
    yyjson_val *ps = api_val(c, "paths");
    if (!yyjson_is_arr(ps) || !yyjson_arr_size(ps)) return api_fail(c, "需要 paths（文件路径数组，例如对话里附件的路径）");
    char **paths = NULL;
    size_t i, n;
    yyjson_val *v;
    yyjson_arr_foreach(ps, i, n, v) {
        const char *s = yyjson_get_str(v);
        if (!s || !uw_file_exists(s)) { uw_free_paths(paths); return api_fail(c, "文件不存在：%s", s ? s : "?"); }
        if (!uw_is_media_ext(s, UW_FILES_MEDIA)) { uw_free_paths(paths); return api_fail(c, "%s 不是能导入的素材（视频 / 图片 / 音频 / 字体）", uw_path_filename(s)); }
        uw_vec_push(paths, uw_strdup(s));
    }
    size_t before = uw_vec_len(E->proj->assets);
    editor_import_quiet(true);
    editor_import(paths, (int)uw_vec_len(paths), api_bool(c, "add_to_playlist", false));
    editor_import_quiet(false);
    uw_free_paths(paths);
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t k = before; k < uw_vec_len(E->proj->assets); k++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", E->proj->assets[k].id);
        yyjson_mut_obj_add_str(c->doc, o, "type", ENUM_ASSET[E->proj->assets[k].type]);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", E->proj->assets[k].name);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("imported", arr);
    return true;
}

static bool cmd_delete_asset(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (!id || !project_find_asset(E->proj, id)) return api_fail(c, "找不到素材 %s", id ? id : "");
    return editor_delete_asset(id);
}

static bool cmd_rename_asset(ApiCall *c) {
    UwAsset *a = project_find_asset(E->proj, api_str(c, "id"));
    const char *nm = api_str(c, "name");
    if (!a || !nm) return api_fail(c, "需要 id 与 name");
    uw_free(a->name);
    a->name = uw_strdup(nm);
    editor_changed(false);
    return true;
}

static bool cmd_save(ApiCall *c) {
    bool as = api_bool(c, "save_as", false) || !E->path;
    if (!editor_save(as)) return api_fail(c, "保存失败或用户取消");
    OUT_STR("file", E->path ? E->path : "");
    return true;
}

static bool cmd_new(ApiCall *c) {
    if (!editor_new()) return api_fail(c, "用户取消");
    return true;
}

static bool cmd_open(ApiCall *c) {
    if (!editor_confirm_discard()) return api_fail(c, "用户取消");
    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "打开项目", UW_FILES_PROJECT, false);
    if (!paths) return api_fail(c, "用户取消");
    bool ok = editor_open(paths[0]);
    uw_free_paths(paths);
    return ok ? true : api_fail(c, "打开失败");
}

/* ---- playback / ui ----------------------------------------------------------------------------------------- */
static bool cmd_play(ApiCall *c) { if (!editor_playing()) editor_toggle_play(); out_status(c); return true; }
static bool cmd_pause(ApiCall *c) { if (editor_playing()) editor_toggle_play(); out_status(c); return true; }
static bool cmd_seek(ApiCall *c) {
    if (!api_has(c, "time")) return api_fail(c, "缺少 time (秒)");
    editor_seek(api_num(c, "time", 0));
    out_status(c);
    return true;
}
static bool cmd_step(ApiCall *c) { playback_step_clip(E->pb, (int)api_num(c, "delta", 1)); out_status(c); return true; }
static bool cmd_status(ApiCall *c) { out_status(c); return true; }
static bool cmd_volume(ApiCall *c) {
    if (api_has(c, "volume")) playback_set_volume(E->pb, (f32)api_num(c, "volume", 1));
    if (api_has(c, "muted")) playback_set_muted(E->pb, api_bool(c, "muted", false));
    out_status(c);
    return true;
}
static bool cmd_fullscreen(ApiCall *c) { UW_UNUSED(c); editor_play_fullscreen(); return true; }

static bool cmd_select(ApiCall *c) {
    const char *kind = api_str(c, "kind");
    const char *id = api_str(c, "id");
    if (!kind) return api_fail(c, "kind 需要 none / wall / clip / track_clip / layer / asset");
    if (!strcmp(kind, "none")) editor_select(SEL_NONE, UW_WALL_LEFT, NULL);
    else if (!strcmp(kind, "wall")) { int w = arg_wall(c, "wall", true); if (w < 0) return false; editor_select(SEL_WALL, (UwWallId)w, NULL); }
    else if (!strcmp(kind, "layer")) { UwWallId w; if (!project_find_layer(E->proj, id, &w, NULL)) return api_fail(c, "找不到图层"); editor_select(SEL_LAYER, w, id); }
    else if (!strcmp(kind, "clip")) { if (!project_find_clip(E->proj, id, NULL)) return api_fail(c, "找不到片段"); editor_select(SEL_CLIP, UW_WALL_CENTER, id); }
    else if (!strcmp(kind, "fill")) { if (!project_find_clip(E->proj, id, NULL)) return api_fail(c, "找不到片段（fill 的 id 是片段 ID）"); editor_select(SEL_FILL, UW_WALL_CENTER, id); }
    else if (!strcmp(kind, "track_clip")) { if (!project_find_tclip(E->proj, id, NULL)) return api_fail(c, "找不到轨道片段 (list_tracks 查看 id)"); editor_select(SEL_TCLIP, UW_WALL_CENTER, id); }
    else if (!strcmp(kind, "asset")) { if (!project_find_asset(E->proj, id)) return api_fail(c, "找不到素材"); editor_select(SEL_ASSET, UW_WALL_LEFT, id); }
    else return api_fail(c, "kind 无效");
    return true;
}

static bool cmd_ui(ApiCall *c) {
    if (api_str(c, "mode")) E->pro = !strcmp(api_str(c, "mode"), "pro");
    if (api_str(c, "theme")) ui_set_theme(strcmp(api_str(c, "theme"), "light") != 0);
    if (api_str(c, "focus_wall")) { int w = wall_from_name(api_str(c, "focus_wall")); if (w >= 0) E->focus_wall = uw_region_is_bar(w) ? UW_WALL_CENTER : w; }
    if (api_str(c, "left_tab")) { const char *t = api_str(c, "left_tab"); E->left_tab = !strcmp(t, "playlist") ? 1 : !strcmp(t, "layers") ? 2 : 0; }
    if (api_has(c, "show_guides")) E->show_guides = api_bool(c, "show_guides", true);
    ui_request_redraw();
    return true;
}

static bool cmd_undo(ApiCall *c) { UW_UNUSED(c); editor_undo(); return true; }
static bool cmd_redo(ApiCall *c) { UW_UNUSED(c); editor_redo(); return true; }

/* ---- batch ------------------------------------------------------------------------------------------------------- */
static bool cmd_batch(ApiCall *c) {
    yyjson_val *ops = api_val(c, "operations");
    if (!yyjson_is_arr(ops)) return api_fail(c, "operations 需要数组 [{\"name\":..., \"arguments\":{...}}]");
    yyjson_mut_val *results = yyjson_mut_arr(c->doc);
    size_t i, n;
    yyjson_val *it;
    int failed = 0;
    editor_txn_begin();   /* the whole batch is one undo step */
    yyjson_arr_foreach(ops, i, n, it) {
        const char *name = yyjson_get_str(yyjson_obj_get(it, "name"));
        yyjson_val *args = yyjson_obj_get(it, "arguments");
        if (!args) args = yyjson_obj_get(it, "args");
        const ApiCmd *cmd = name ? api_find(name) : NULL;
        yyjson_mut_val *r = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, r, "name", name ? name : "?");
        if (!cmd || (cmd->flags & (API_DANGER | API_UI)) || !strcmp(name, "apply_operations")) {
            yyjson_mut_obj_add_bool(c->doc, r, "ok", false);
            yyjson_mut_obj_add_str(c->doc, r, "error", "该命令不能在批量操作中执行");
            failed++;
        } else {
            yyjson_mut_val *res;
            char err[512];
            bool ok = api_exec(name, args, c->doc, &res, err, sizeof err);
            yyjson_mut_obj_add_bool(c->doc, r, "ok", ok);
            if (!ok) { yyjson_mut_obj_add_strcpy(c->doc, r, "error", err); failed++; }
            else if (res && yyjson_mut_obj_size(res)) yyjson_mut_obj_add_val(c->doc, r, "result", res);
        }
        yyjson_mut_arr_append(results, r);
    }
    editor_txn_end();
    OUT_VAL("results", results);
    OUT_INT("failed", failed);
    return true;
}

/* ================================================================================================================= */
#define S(x) x
static const ApiCmd k_cmds[] = {
    /* -- 查询 -- */
    { "get_project_overview", "查询", API_READ | API_REMOTE, "获取项目概览：画布尺寸、三面墙的位置与宽度、素材/片段/图层数量、当前选中项、播放状态。开始任何操作前先调用它了解现状。", NULL, cmd_overview },
    { "list_assets", "查询", API_READ, "列出项目中的所有素材 (视频/图片/音频/字体) 及其 ID、尺寸、时长。", NULL, cmd_list_assets },
    { "list_clips", "查询", API_READ, "列出中墙播放列表的所有片段：顺序、ID、对应素材、开始时间、时长、适配方式、转场。", NULL, cmd_list_clips },
    { "get_clip", "查询", API_READ, "获取单个片段的全部属性。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"片段 ID\"},\"index\":{\"type\":\"integer\",\"description\":\"或片段序号(从0开始)\"}}}"), cmd_get_clip },
    { "list_layers", "查询", API_READ, "列出图层 (可按墙过滤)：ID、名称、类型、所在墙、中心位置、尺寸、在墙内的包围盒、文字内容、动画。数组顺序为从底到顶。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]}}}"), cmd_list_layers },
    { "get_layer", "查询", API_READ, "获取单个图层的全部属性 (完整 JSON)。用 id，或用 wall + role 指定模板中的位置 (例如 wall=left, role=title)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\"},\"role\":{\"type\":\"string\"}}}"), cmd_get_layer },
    { "get_wall", "查询", API_READ, "获取某面墙的背景设置与矩形区域。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]}},\"required\":[\"wall\"]}"), cmd_get_wall },
    { "get_center_fill", "查询", API_READ, "获取中墙默认的黑边填充参数 (模糊延伸等)。", NULL, cmd_get_fill },
    { "get_property_schema", "查询", API_READ, "获取某类对象全部可修改属性的说明与取值范围 (layer / text / clip / fill / wall_background / track_clip / track)，用于 update_layer 等命令的 patch。", S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"layer\",\"text\",\"clip\",\"fill\",\"wall_background\",\"track_clip\",\"track\"]}},\"required\":[\"kind\"]}"), cmd_get_schema },
    { "get_catalog", "查询", API_READ, "获取可用的动效、入场动画、循环动画、模板与内置字体列表。", NULL, cmd_catalog },
    { "list_fonts", "查询", API_READ, "列出本机已安装的字体族名称 (可按关键词过滤)。", S("{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"}}}"), cmd_list_fonts },
    { "describe_canvas", "查询", API_READ, "用文字描述当前三面墙上的内容 (背景、每个图层的位置/尺寸/文字/颜色)，用于检查设计效果。", NULL, cmd_describe },
    { "check_layout_issues", "查询", API_READ, "检查排版问题：图层超出墙面、靠近墙角安全区、图层重叠、文字与背景对比度过低 (基于实际渲染画面采样)。完成设计后务必调用。", NULL, cmd_check_layout },
    { "extract_palette", "查询", API_READ, "从素材 (图片/视频) 或某面墙的当前画面提取 5 个主色 (#RRGGBB)，用于统一配色。", S("{\"type\":\"object\",\"properties\":{\"source\":{\"type\":\"string\",\"description\":\"素材 ID，或 left / center / right\"}},\"required\":[\"source\"]}"), cmd_palette },
    { "import_files", "素材与文件", API_MEDIA, "把指定路径的文件导入为素材（不弹窗）：用户贴进对话的附件就用它。视频 add_to_playlist=true 时同时加到播放列表末尾（默认不加）。",
      S("{\"type\":\"object\",\"properties\":{\"paths\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"add_to_playlist\":{\"type\":\"boolean\"}},\"required\":[\"paths\"]}"), cmd_import_files },
    /* -- 画布与墙面 -- */
    { "set_wall_split", "画布与墙面", 0, "设置三面墙的分割：可给出左墙宽度与右墙宽度 (像素)，或分割线位置，或预设 1:2:1 / thirds / 1:3:1。画布总宽 = 左 + 中 + 右。"
      "corners = [左, 右] 是墙面真正拐弯的画布 x 位置（真实转角，和分界线是两条独立的线，移动分界线不会带动转角；0 = 放在当前分界线上）。"
      "locks = {split, corners, video_frame} 锁定 / 解锁分界线、转角辅助线、视频画面框（用户防止误拖用）；被锁定的线默认拒绝修改，"
      "确实要改先问用户，同意后加 unlock:true。corner_correction 设置转角畸变矫正："
      "{enabled, eye_distance (观看距离，以中墙宽度为单位), eye_height (视线高度 0~1), left / right: {strength (-2~2), range_center, range_wall (像素)}}；"
      "矫正只影响全屏播放 / 展厅输出，需要用户在现场对着测试图调，不要自行开启。", S("{\"type\":\"object\",\"properties\":{\"left_width\":{\"type\":\"integer\"},\"right_width\":{\"type\":\"integer\"},\"split_left_center\":{\"type\":\"integer\"},\"split_center_right\":{\"type\":\"integer\"},\"preset\":{\"type\":\"string\",\"enum\":[\"1:2:1\",\"thirds\",\"1:3:1\"]},"
        "\"corners\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},\"minItems\":2,\"maxItems\":2},\"corner_correction\":{\"type\":\"object\"},"
        "\"locks\":{\"type\":\"object\",\"properties\":{\"split\":{\"type\":\"boolean\"},\"corners\":{\"type\":\"boolean\"},\"video_frame\":{\"type\":\"boolean\"}}},\"unlock\":{\"type\":\"boolean\"}}}"), cmd_set_split },
    { "set_project_settings", "画布与墙面", 0, "修改项目设置：标题、循环播放、总音量、墙角安全边距(px)、左右墙联动 (none 独立 / copy 右墙复制左墙 / mirror 右墙镜像左墙)、画布尺寸 canvas_width/canvas_height (按比例保持墙面分割)、背景音乐 bgm (音频素材 ID，空字符串关闭) 与 bgm_volume。", S("{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"},\"loop\":{\"type\":\"boolean\"},\"master_volume\":{\"type\":\"number\"},\"safe_margin\":{\"type\":\"integer\"},\"wall_link\":{\"type\":\"string\",\"enum\":[\"none\",\"copy\",\"mirror\"]},\"canvas_width\":{\"type\":\"integer\"},\"canvas_height\":{\"type\":\"integer\"},\"bgm\":{\"type\":\"string\"},\"bgm_volume\":{\"type\":\"number\"}}}"), cmd_set_project },
    { "set_center_fill", "画布与墙面", 0, "修改中墙默认的黑边填充 (16:9 视频两侧空白的填充效果)。fill 为要修改的字段，例如 {\"mode\":\"blur\",\"blur\":0.8,\"brightness\":0.7}。字段说明见 get_property_schema(kind=fill)。", S("{\"type\":\"object\",\"properties\":{\"fill\":{\"type\":\"object\"}},\"required\":[\"fill\"]}"), cmd_set_fill },
    { "set_wall_background", "画布与墙面", 0, "修改某面墙的背景。background 为要修改的字段，例如 {\"type\":\"effect\",\"effect\":\"aurora\",\"fx_colors\":[\"#2B6CFF\",\"#00D1C1\",\"#8A5CFF\",\"#05070D\"]} 或 {\"type\":\"gradient\",\"c1\":\"#0B1020\",\"c2\":\"#15203A\",\"angle\":90}，或 {\"ambient\":0.7} 开启主视频氛围光。字段见 get_property_schema(kind=wall_background)。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"background\":{\"type\":\"object\"}},\"required\":[\"wall\",\"background\"]}"), cmd_set_wall_bg },
    /* -- 播放列表 -- */
    { "add_clip", "播放列表", API_MEDIA, "把视频素材加入中墙播放列表 (index 省略则追加到末尾)。", S("{\"type\":\"object\",\"properties\":{\"asset\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"}},\"required\":[\"asset\"]}"), cmd_add_clip },
    { "remove_clip", "播放列表", API_MEDIA, "从播放列表移除片段 (素材保留)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"}}}"), cmd_remove_clip },
    { "move_clip", "播放列表", API_MEDIA, "调整片段在播放列表中的顺序。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"to_index\":{\"type\":\"integer\"}},\"required\":[\"id\",\"to_index\"]}"), cmd_move_clip },
    { "update_clip", "播放列表", API_MEDIA, "修改片段属性。patch 示例：{\"fit\":\"cover\"}、{\"transition\":\"crossfade\",\"transition_dur\":1.5}、{\"volume\":0.5}、{\"in\":2,\"out\":30}、{\"fill\":{\"mode\":\"mirror\"}} (设置 fill 会自动启用片段独立填充)。字段见 get_property_schema(kind=clip)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"},\"patch\":{\"type\":\"object\"}},\"required\":[\"patch\"]}"), cmd_update_clip },
    /* -- 图层 -- */
    { "add_text_layer", "图层", 0, "在某面墙添加文字图层。x/y 为文字中心相对该墙左上角的像素坐标 (墙高 1080)。可选 size 字号(px)、weight 字重、color、font、properties (其他任意图层属性，如 {\"text.gradient\":true,\"text.color2\":\"#8FD8FF\",\"anim_in\":\"slide_up\"})。返回新图层 ID。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"text\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"size\":{\"type\":\"number\"},\"weight\":{\"type\":\"integer\"},\"color\":{\"type\":\"string\"},\"font\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"}},\"required\":[\"wall\",\"text\"]}"), cmd_add_text },
    { "add_image_layer", "图层", 0, "在某面墙添加图片 / Logo 图层 (asset 为图片素材 ID)。width/height 只给一个时按比例缩放。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"asset\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"width\":{\"type\":\"number\"},\"height\":{\"type\":\"number\"},\"name\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"}},\"required\":[\"wall\",\"asset\"]}"), cmd_add_image },
    { "add_video_layer", "图层", API_MEDIA, "在某面墙添加循环播放的视频图层 (静音、与时间轴同步)，可设置位置与尺寸。若要铺满整面墙作为背景，更推荐 set_wall_background {\"type\":\"video\",\"asset\":ID}。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"asset\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"width\":{\"type\":\"number\"},\"height\":{\"type\":\"number\"},\"properties\":{\"type\":\"object\"}},\"required\":[\"wall\",\"asset\"]}"), cmd_add_video },
    { "add_shape_layer", "图层", 0, "添加圆角矩形形状 (常用作文字的半透明衬底卡片)。color 支持 #RRGGBBAA 透明度。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"width\":{\"type\":\"number\"},\"height\":{\"type\":\"number\"},\"color\":{\"type\":\"string\"},\"radius\":{\"type\":\"number\"},\"properties\":{\"type\":\"object\"}},\"required\":[\"wall\"]}"), cmd_add_shape },
    { "add_effect_layer", "图层", 0, "添加程序化动效图层 (默认铺满整面墙，叠加在背景上)。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"effect\":{\"type\":\"string\",\"enum\":[\"flow_gradient\",\"particles\",\"light_sweep\",\"aurora\",\"dot_grid\",\"starfield\",\"plexus\",\"waves\",\"smoke\",\"rays\",\"grid\",\"ripple\",\"hexgrid\",\"confetti\",\"datastream\"]},\"properties\":{\"type\":\"object\"}},\"required\":[\"wall\",\"effect\"]}"), cmd_add_effect },
    { "update_layer", "图层", 0, "修改图层属性。patch 只需包含要改的字段，支持点号路径，例如 {\"x\":960,\"y\":400,\"opacity\":0.9}、{\"text.text\":\"新标题\",\"text.size\":140,\"text.color\":\"#FFD27A\"}、{\"scale\":1.2,\"rotation\":-5}。全部字段见 get_property_schema(kind=layer)。图层用 id 指定，或用 wall + role 指定模板中的位置 (title 标题 / subtitle 副标题 / english / logo / statN …)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\"},\"role\":{\"type\":\"string\"},\"patch\":{\"type\":\"object\"}},\"required\":[\"patch\"]}"), cmd_update_layer },
    { "delete_layer", "图层", 0, "删除图层 (可撤销)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_delete_layer },
    { "duplicate_layer", "图层", 0, "复制图层 (副本偏移 40px)。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_duplicate_layer },
    { "move_layer", "图层", 0, "把图层移到另一个区域（左墙 / 右墙 / 中墙两侧区域 / 中墙叠加 center）。默认保持它在画布上的位置（原位置不在新区域里、或 keep_position=false 时放到新区域中央），放在新区域的最上层。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},"
        "\"keep_position\":{\"type\":\"boolean\"}},\"required\":[\"id\",\"wall\"]}"), cmd_move_layer },
    { "reorder_layer", "图层", 0, "调整图层叠放顺序：to=top 置顶 / bottom 置底，或 delta=+1 上移一层 / -1 下移一层。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"to\":{\"type\":\"string\",\"enum\":[\"top\",\"bottom\"]},\"delta\":{\"type\":\"integer\"}},\"required\":[\"id\"]}"), cmd_reorder_layer },
    { "align_layers", "图层", 0, "对齐图层到所在墙面 (或安全区)：left / center / right 水平，top / middle / bottom 垂直。", S("{\"type\":\"object\",\"properties\":{\"ids\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"align\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"top\",\"middle\",\"bottom\"]},\"reference\":{\"type\":\"string\",\"enum\":[\"wall\",\"safe_area\"]}},\"required\":[\"ids\",\"align\"]}"), cmd_align },
    { "distribute_layers", "图层", 0, "把同一面墙上的多个图层沿垂直 (vertical, 默认) 或水平方向依次排列并整体居中，gap 为间距像素。", S("{\"type\":\"object\",\"properties\":{\"ids\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"axis\":{\"type\":\"string\",\"enum\":[\"vertical\",\"horizontal\"]},\"gap\":{\"type\":\"number\"}},\"required\":[\"ids\"]}"), cmd_distribute },
    { "set_layer_animation", "图层", 0, "设置图层动画：enter 入场 / exit 出场 (fade, slide_up, slide_down, slide_left, slide_right, zoom, typewriter, blur, none)，loop 循环 (float, breathe, pulse, sway, rotate, marquee, shine, none)，以及时长、速度、幅度。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"enter\":{\"type\":\"string\"},\"enter_duration\":{\"type\":\"number\"},\"exit\":{\"type\":\"string\"},\"exit_duration\":{\"type\":\"number\"},\"loop\":{\"type\":\"string\"},\"loop_speed\":{\"type\":\"number\"},\"loop_amount\":{\"type\":\"number\"}},\"required\":[\"id\"]}"), cmd_set_animation },
    { "set_layer_time", "图层", 0, "设置图层出现的时间段 (秒)。whole_timeline=true 表示全程显示；anchor_clip 设置后 start/end 相对该片段开始计算，随播放列表顺序自动移动。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"whole_timeline\":{\"type\":\"boolean\"},\"start\":{\"type\":\"number\"},\"end\":{\"type\":\"number\"},\"anchor_clip\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_set_layer_time },
    { "set_keyframe", "图层", 0, "添加/更新关键帧 (专业动画)：property 为 x / y / scale / rotation / opacity，time 为相对图层开始的秒数，ease 为 linear / ease_in / ease_out / ease_in_out / hold。clear=true 清除该属性所有关键帧。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"property\":{\"type\":\"string\",\"enum\":[\"x\",\"y\",\"scale\",\"rotation\",\"opacity\"]},\"time\":{\"type\":\"number\"},\"value\":{\"type\":\"number\"},\"ease\":{\"type\":\"string\"},\"clear\":{\"type\":\"boolean\"}},\"required\":[\"id\",\"property\"]}"), cmd_keyframe },
    /* -- 素材与文件 -- */
    { "request_user_file", "素材与文件", API_UI, "弹出文件选择对话框，让用户自己选择要导入的素材 (AI 不能直接读取磁盘)。kind: video / image / audio / font / any；purpose 会显示在对话框标题，告诉用户为什么需要这个文件。返回导入的素材 ID。", S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"video\",\"image\",\"audio\",\"font\",\"any\"]},\"purpose\":{\"type\":\"string\"},\"multiple\":{\"type\":\"boolean\"},\"add_to_playlist\":{\"type\":\"boolean\"}},\"required\":[\"kind\"]}"), cmd_request_file },
    { "rename_asset", "素材与文件", 0, "重命名素材。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"}},\"required\":[\"id\",\"name\"]}"), cmd_rename_asset },
    { "delete_asset", "素材与文件", API_DANGER | API_MEDIA, "删除素材，同时移除引用它的播放列表片段。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_delete_asset },
    { "save_project", "素材与文件", API_DANGER | API_UI, "保存项目为 .uwv 单文件 (所有素材打包进去)。save_as=true 或从未保存过时会弹出另存为对话框。", S("{\"type\":\"object\",\"properties\":{\"save_as\":{\"type\":\"boolean\"}}}"), cmd_save },
    { "new_project", "素材与文件", API_DANGER | API_UI, "新建空白项目 (未保存的修改会提示用户)。", NULL, cmd_new },
    { "open_project", "素材与文件", API_DANGER | API_UI, "弹出对话框让用户选择并打开一个 .uwv 项目。", NULL, cmd_open },
    /* -- 播放 -- */
    { "play", "播放", API_REMOTE, "在编辑器预览中开始播放。", NULL, cmd_play },
    { "pause", "播放", API_REMOTE, "暂停预览播放。", NULL, cmd_pause },
    { "seek", "播放", API_REMOTE, "跳转到时间轴上的某个时间 (秒)。", S("{\"type\":\"object\",\"properties\":{\"time\":{\"type\":\"number\"}},\"required\":[\"time\"]}"), cmd_seek },
    { "step_clip", "播放", API_REMOTE, "跳到下一个 (delta=1) 或上一个 (delta=-1) 片段。", S("{\"type\":\"object\",\"properties\":{\"delta\":{\"type\":\"integer\"}}}"), cmd_step },
    { "get_playback_state", "播放", API_READ | API_REMOTE, "获取播放状态：是否播放、当前时间、总时长、当前片段、音量。", NULL, cmd_status },
    { "set_preview_volume", "播放", API_REMOTE, "设置预览音量 (0~2) 或静音。", S("{\"type\":\"object\",\"properties\":{\"volume\":{\"type\":\"number\"},\"muted\":{\"type\":\"boolean\"}}}"), cmd_volume },
    { "play_fullscreen", "播放", API_DANGER, "在超宽显示器上全屏播放当前项目 (会占用整个屏幕，按 Esc 退出)。", NULL, cmd_fullscreen },
    /* -- 界面 -- */
    { "select", "界面", 0, "在编辑器中选中对象，方便用户查看：kind=wall(需 wall) / layer / clip / track_clip (V2.. A2.. 上的片段) / asset (需 id) / none。", S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"none\",\"wall\",\"layer\",\"clip\",\"track_clip\",\"asset\"]},\"id\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]}},\"required\":[\"kind\"]}"), cmd_select },
    { "set_ui", "界面", 0, "调整编辑器界面：mode basic/pro，theme dark/light，focus_wall 聚焦视图显示的墙，left_tab assets/playlist/layers，show_guides。", S("{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\",\"enum\":[\"basic\",\"pro\"]},\"theme\":{\"type\":\"string\",\"enum\":[\"dark\",\"light\"]},\"focus_wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\"]},\"left_tab\":{\"type\":\"string\",\"enum\":[\"assets\",\"playlist\",\"layers\"]},\"show_guides\":{\"type\":\"boolean\"}}}"), cmd_ui },
    { "undo", "界面", 0, "撤销上一步修改。", NULL, cmd_undo },
    { "redo", "界面", 0, "重做。", NULL, cmd_redo },
    { "apply_operations", "批量", 0, "一次执行多个命令 (减少往返)，operations 为 [{\"name\":命令名,\"arguments\":{参数}}]，按顺序执行，单个失败不影响后续。不能包含危险命令或弹窗命令。", S("{\"type\":\"object\",\"properties\":{\"operations\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"arguments\":{\"type\":\"object\"}},\"required\":[\"name\"]}}},\"required\":[\"operations\"]}"), cmd_batch },
};

void api_register_sys(void);   /* api_cmds_sys.c */
void api_register_zones(void); /* api_cmds_zones.c */
void api_register_lib(void);   /* api_cmds_lib.c */
void api_register_ui(void);    /* api_cmds_ui.c */
void api_register_tracks(void); /* api_cmds_tracks.c */
void api_register_interact(void); /* api_cmds_interact.c */
void api_register_vision(void);   /* api_cmds_vision.c */
void api_register_source(void);   /* api_cmds_source.c */
void api_register_image(void);    /* api_cmds_image.c */
void api_register_scene(void);    /* api_cmds_scene.c */
void api_register_plugin(void);   /* api_cmds_plugin.c */
void api_register_all(void) {
    api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds));
    api_register_sys();
    api_register_zones();
    api_register_lib();
    api_register_ui();
    api_register_tracks();
    api_register_interact();
    api_register_vision();
    api_register_source();
    api_register_image();
    api_register_scene();
    api_register_plugin();
}
