/* Centre video frame and the extra tracks (V2.. overlay videos, A2.. audio). */
#include "api.h"
#include "../app/editor.h"
#include "../project/project_json.h"
#include "../project/refl.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)

static yyjson_mut_val *rect_px(yyjson_mut_doc *d, UwRect r, UwRect C) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, o, "x", (i64)lroundf(r.x - C.x));
    yyjson_mut_obj_add_int(d, o, "y", (i64)lroundf(r.y - C.y));
    yyjson_mut_obj_add_int(d, o, "w", (i64)lroundf(r.w));
    yyjson_mut_obj_add_int(d, o, "h", (i64)lroundf(r.h));
    return o;
}

static void frame_info(ApiCall *c) {
    UwProject *p = E->proj;
    UwRect C = project_wall_rect(p, UW_WALL_CENTER);
    OUT_VAL("video_frame", rect_px(c->doc, project_video_frame(p), C));
    yyjson_mut_obj_add_bool(c->doc, c->out, "manual", project_video_frame_manual(p));
    yyjson_mut_obj_add_int(c->doc, c->out, "bar_left_width", (i64)lroundf(project_wall_rect(p, UW_ZONE_BAR_LEFT).w));
    yyjson_mut_obj_add_int(c->doc, c->out, "bar_right_width", (i64)lroundf(project_wall_rect(p, UW_ZONE_BAR_RIGHT).w));
    yyjson_mut_obj_add_str(c->doc, c->out, "bars_follow", p->bars_follow ? "clip" : "frame");
    if (p->bars_follow) {
        yyjson_mut_obj_add_str(c->doc, c->out, "bars_transition", p->bars_trans == 1 ? "timed" : p->bars_trans == 2 ? "cut" : "transition");
        yyjson_mut_obj_add_real(c->doc, c->out, "bars_duration", p->bars_trans_dur);
        yyjson_mut_obj_add_str(c->doc, c->out, "bars_ease", p->bars_ease == 1 ? "linear" : p->bars_ease == 2 ? "out" : p->bars_ease == 3 ? "back" : "smooth");
    }
    yyjson_mut_obj_add_str(c->doc, c->out, "note", "坐标相对中墙左上角 (像素)。中墙两侧区域填满画面框左右两边的空间。");
}

static bool cmd_get_video_frame(ApiCall *c) { frame_info(c); return true; }

static bool cmd_set_video_frame(ApiCall *c) {
    UwProject *p = E->proj;
    if (p->frame_lock && !api_bool(c, "unlock", false))
        return api_fail(c, "用户锁定了视频画面框（防止误拖）。确实需要改时先问用户，同意后加 unlock:true 再调用");
    UwRect C = project_wall_rect(p, UW_WALL_CENTER), r = project_video_frame(p);
    if (api_has(c, "x")) r.x = C.x + (f32)api_num(c, "x", 0);
    if (api_has(c, "y")) r.y = C.y + (f32)api_num(c, "y", 0);
    if (api_has(c, "w")) r.w = (f32)UW_MAX(api_num(c, "w", r.w), 16);
    if (api_has(c, "h")) r.h = (f32)UW_MAX(api_num(c, "h", r.h), 16);
    const char *ratio = api_str(c, "ratio");
    if (ratio) {
        f32 ar = 0;
        int a, b;
        if (!strcmp(ratio, "video")) ar = project_primary_aspect(p);
        else if (sscanf(ratio, "%d:%d", &a, &b) == 2 && a > 0 && b > 0) ar = (f32)a / (f32)b;
        if (ar <= 0) return api_fail(c, "ratio 需要 video (跟随视频) 或 W:H，例如 16:9、4:3、21:9");
        f32 cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, h = r.h, w = h * ar;
        if (w > C.w) { w = C.w; h = w / ar; }
        r = (UwRect){ cx - w * 0.5f, cy - h * 0.5f, w, h };
    }
    const char *fill = api_str(c, "fill");
    if (fill) {
        if (!strcmp(fill, "height")) { f32 ar = r.w / UW_MAX(r.h, 1.0f); r.h = C.h; r.w = C.h * ar; r.y = C.y; r.x = C.x + (C.w - r.w) * 0.5f; }
        else if (!strcmp(fill, "wall")) r = C;
        else return api_fail(c, "fill 需要 height (铺满高度) 或 wall (铺满中墙)");
    }
    const char *center = api_str(c, "center");
    if (api_bool(c, "center", false) || (center && (!strcmp(center, "both") || !strcmp(center, "horizontal")))) r.x = C.x + (C.w - r.w) * 0.5f;
    if (api_bool(c, "center", false) || (center && (!strcmp(center, "both") || !strcmp(center, "vertical")))) r.y = C.y + (C.h - r.h) * 0.5f;
    r = (UwRect){ roundf(r.x), roundf(r.y), roundf(r.w), roundf(r.h) };
    bool geo = api_has(c, "x") || api_has(c, "y") || api_has(c, "w") || api_has(c, "h") || ratio || fill || api_has(c, "center");
    if (geo) editor_set_video_frame_rect(r);   /* only bars_follow given: the frame stays as it is (auto / manual) */
    const char *bf = api_str(c, "bars_follow");
    if (bf) { p->bars_follow = !strcmp(bf, "clip") ? 1 : 0; editor_changed(false); }
    const char *bt = api_str(c, "bars_transition"), *be = api_str(c, "bars_ease");
    if (bt) { p->bars_trans = !strcmp(bt, "timed") ? 1 : !strcmp(bt, "cut") ? 2 : 0; editor_changed(false); }
    if (api_has(c, "bars_duration")) { p->bars_trans_dur = (f32)UW_CLAMP(api_num(c, "bars_duration", 0.8), 0.05, 10.0); editor_changed(false); }
    if (be) { p->bars_ease = !strcmp(be, "linear") ? 1 : !strcmp(be, "out") ? 2 : !strcmp(be, "back") ? 3 : 0; editor_changed(false); }
    frame_info(c);
    return true;
}

static bool cmd_reset_video_frame(ApiCall *c) {
    editor_set_video_frame(NULL);
    frame_info(c);
    return true;
}

#define S(x) x
static const ApiCmd k_frame[] = {
    { "get_video_frame", "中墙视频", API_READ, "查看中墙视频画面框 (所有片段共用的位置与大小) 和中墙两侧区域的宽度。", NULL, cmd_get_video_frame },
    { "set_video_frame", "中墙视频", 0,
      "设置中墙视频画面框 (像素，相对中墙左上角)：x / y / w / h 任意组合；ratio = video (跟随视频比例) 或 W:H (16:9、4:3、21:9、1:1)；"
      "fill = height (铺满高度，例如 720P 放大到 1080) / wall (铺满中墙)；center = both / horizontal / vertical；bars_follow = frame (两侧区域宽度不变，片段比例不同时空余部分用模糊延伸填充；默认) / clip (两侧区域宽度跟随当前片段的画面，例如横屏后接竖屏时两侧区域变宽)。"
      "bars_follow=clip 时宽度怎样变化：bars_transition = transition (跟随片段之间的转场，默认) / timed (片段开始后用 bars_duration 秒过渡) / cut (直接切换)；"
      "bars_ease = smooth / linear / out (减速) / back (回弹)。某一段不想让两侧区域变化时，用 update_clip 把它的 bars_keep 设为 true。"
      "中墙两侧区域会自动填满画面框外的空间；单个片段可用 update_clip 的 own_frame + frame 设置独立位置。",
      S("{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"w\":{\"type\":\"number\"},\"h\":{\"type\":\"number\"},"
        "\"ratio\":{\"type\":\"string\"},\"fill\":{\"type\":\"string\",\"enum\":[\"height\",\"wall\"]},\"center\":{\"type\":\"string\",\"enum\":[\"both\",\"horizontal\",\"vertical\"]},"
        "\"bars_follow\":{\"type\":\"string\",\"enum\":[\"frame\",\"clip\"]},"
        "\"bars_transition\":{\"type\":\"string\",\"enum\":[\"transition\",\"timed\",\"cut\"]},\"bars_duration\":{\"type\":\"number\"},"
        "\"bars_ease\":{\"type\":\"string\",\"enum\":[\"smooth\",\"linear\",\"out\",\"back\"]}}}"),
      cmd_set_video_frame },
    { "reset_video_frame", "中墙视频", 0, "一键还原中墙视频画面框为自动 (按第一段视频的比例放到最大)。", NULL, cmd_reset_video_frame },
};

/* ---- tracks --------------------------------------------------------------------------------------------- */
/* a track by id or by its label ("V2", "A3", or its name) */
static UwTrack *find_track_arg(ApiCall *c, const char *key) {
    const char *s = api_str(c, key);
    if (!s) return NULL;
    UwTrack *t = project_find_track(E->proj, s, NULL);
    if (t) return t;
    for (size_t i = 0; i < uw_vec_len(E->proj->tracks); i++)
        if (!uw_stricmp(project_track_label(E->proj, &E->proj->tracks[i]), s)) return &E->proj->tracks[i];
    return NULL;
}

static yyjson_mut_val *tclip_json(yyjson_mut_doc *d, const UwTrackClip *tc) {
    yyjson_mut_val *o = refl_to_json(d, &REFL_TCLIP, tc);
    const UwAsset *a = project_find_asset(E->proj, tc->asset);
    yyjson_mut_obj_add_strcpy(d, o, "asset_name", a && a->name ? a->name : "");
    yyjson_mut_obj_add_real(d, o, "duration", project_tclip_duration(E->proj, tc));
    yyjson_mut_obj_add_real(d, o, "end", tc->start + project_tclip_duration(E->proj, tc));
    return o;
}

static bool cmd_list_tracks(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    yyjson_mut_val *v1 = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_str(c->doc, v1, "label", "V1");
    yyjson_mut_obj_add_str(c->doc, v1, "kind", "video");
    yyjson_mut_obj_add_str(c->doc, v1, "note", "主视频 = 播放列表 (list_clips / add_clip)，A1 是它的声音 (update_clip 的 volume / muted)");
    yyjson_mut_obj_add_int(c->doc, v1, "clips", (i64)uw_vec_len(p->clips));
    yyjson_mut_arr_append(arr, v1);
    for (size_t i = 0; i < uw_vec_len(p->tracks); i++) {
        const UwTrack *t = &p->tracks[i];
        yyjson_mut_val *o = refl_to_json(c->doc, &REFL_TRACK, t);
        yyjson_mut_obj_add_strcpy(c->doc, o, "label", project_track_label(p, t));
        yyjson_mut_val *cl = yyjson_mut_arr(c->doc);
        for (size_t k = 0; k < uw_vec_len(p->tclips); k++)
            if (!strcmp(p->tclips[k].track, t->id)) yyjson_mut_arr_append(cl, tclip_json(c->doc, &p->tclips[k]));
        yyjson_mut_obj_add_val(c->doc, o, "clips", cl);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("tracks", arr);
    yyjson_mut_obj_add_real(c->doc, c->out, "timeline_duration", project_timeline_duration(p));
    return true;
}

static bool cmd_add_track(ApiCall *c) {
    const char *k = api_str(c, "kind");
    int kind = k ? refl_enum_parse(ENUM_TRACK_KIND, UW_TRACK_KIND_COUNT, k) : -1;
    if (kind < 0) return api_fail(c, "kind 需要 video (视频轨，画面叠在中墙视频上) 或 audio (音轨)");
    UwTrack *t = editor_add_track((UwTrackKind)kind);
    if (api_str(c, "name")) snprintf(t->name, sizeof t->name, "%s", api_str(c, "name"));
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "id", t->id);
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "label", project_track_label(E->proj, t));
    return true;
}

static bool cmd_update_track(ApiCall *c) {
    UwTrack *t = find_track_arg(c, "track");
    if (!t) return api_fail(c, "找不到轨道（list_tracks 查看；可用 V2 / A2 这样的编号）");
    yyjson_val *patch = api_val(c, "patch");
    char err[256];
    UwTrackKind kind = t->kind;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", t->id);
    if (patch && !refl_from_json(&REFL_TRACK, t, patch, err, sizeof err)) return api_fail(c, "%s", err);
    t->kind = kind;   /* fixed after creation */
    snprintf(t->id, UW_ID_LEN, "%s", id);
    editor_changed(true);
    OUT_VAL("track", refl_to_json(c->doc, &REFL_TRACK, t));
    return true;
}

static bool cmd_delete_track(ApiCall *c) {
    UwTrack *t = find_track_arg(c, "track");
    if (!t) return api_fail(c, "找不到轨道");
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", t->id);
    editor_delete_track(id);
    return true;
}

static bool cmd_add_track_clip(ApiCall *c) {
    UwTrack *t = find_track_arg(c, "track");
    if (!t && api_str(c, "kind")) {
        int kind = refl_enum_parse(ENUM_TRACK_KIND, UW_TRACK_KIND_COUNT, api_str(c, "kind"));
        if (kind >= 0) t = editor_track_for((UwTrackKind)kind);
    }
    if (!t) return api_fail(c, "需要 track (轨道 ID 或 V2 / A2)，或 kind=video / audio (使用第一条该类轨道，没有就新建)");
    const char *as = api_str(c, "asset");
    const UwAsset *a = project_find_asset(E->proj, as);
    for (size_t i = 0; !a && as && i < uw_vec_len(E->proj->assets); i++)   /* also by file name */
        if (E->proj->assets[i].name && !uw_stricmp(E->proj->assets[i].name, as)) a = &E->proj->assets[i];
    if (!a) return api_fail(c, "找不到素材 %s（list_assets 查看）", as ? as : "");
    f64 start = api_num(c, "start", editor_time());
    UwId tid;
    snprintf(tid, UW_ID_LEN, "%s", t->id);
    UwTrackClip *tc = editor_add_tclip(tid, a->id, start);
    if (!tc) return api_fail(c, t->kind == UW_TRACK_AUDIO ? "音轨只能放音频，或带声音的视频" : "视频轨只能放视频或图片");
    yyjson_val *patch = api_val(c, "patch");
    char err[256];
    if (patch && !refl_from_json(&REFL_TCLIP, tc, patch, err, sizeof err)) return api_fail(c, "%s", err);
    if (api_has(c, "in")) tc->in = UW_MAX(api_num(c, "in", 0), 0);
    if (api_has(c, "out")) tc->out = UW_MAX(api_num(c, "out", 0), 0);
    editor_changed(true);
    OUT_VAL("clip", tclip_json(c->doc, tc));
    return true;
}

/* a track clip by id, or by track + index (0-based, in time order on that track) */
static UwTrackClip *tclip_arg(ApiCall *c) {
    UwTrackClip *tc = project_find_tclip(E->proj, api_str(c, "id"), NULL);
    if (!tc && api_str(c, "track") && api_has(c, "index")) {
        UwTrack *t = find_track_arg(c, "track");
        int want = (int)api_num(c, "index", -1), k = 0;
        UwTrackClip *ord[256];
        int n = 0;
        for (size_t i = 0; t && i < uw_vec_len(E->proj->tclips) && n < 256; i++) if (!strcmp(E->proj->tclips[i].track, t->id)) ord[n++] = &E->proj->tclips[i];
        for (int a = 0; a < n; a++) for (int b = a + 1; b < n; b++) if (ord[b]->start < ord[a]->start) { UwTrackClip *x = ord[a]; ord[a] = ord[b]; ord[b] = x; }
        for (k = 0; k < n; k++) if (k == want) tc = ord[k];
    }
    if (!tc) api_fail(c, "找不到轨道片段（用 id，或 track + index；list_tracks 查看）");
    return tc;
}

static bool cmd_update_track_clip(ApiCall *c) {
    UwTrackClip *tc = tclip_arg(c);
    if (!tc) return false;
    yyjson_val *patch = api_val(c, "patch");
    if (!patch) return api_fail(c, "缺少 patch");
    UwTrackClip before = *tc;
    char err[256];
    if (!refl_from_json(&REFL_TCLIP, tc, patch, err, sizeof err)) return api_fail(c, "%s", err);
    snprintf(tc->id, UW_ID_LEN, "%s", before.id);
    if (!project_find_track(E->proj, tc->track, NULL)) { *tc = before; return api_fail(c, "track 不存在"); }
    tc->start = UW_MAX(tc->start, 0.0);
    editor_changed(true);
    OUT_VAL("clip", tclip_json(c->doc, tc));
    return true;
}

static bool cmd_split_track_clip(ApiCall *c) {
    UwTrackClip *tc = tclip_arg(c);
    if (!tc) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", tc->id);
    UwTrackClip *b = editor_split_tclip(id, api_num(c, "time", editor_time()));
    if (!b) return api_fail(c, "拆分时间需要在片段内部 (离两端至少 0.05 秒)");
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "second_id", b->id);
    return true;
}

/* playlist (V1) clip */
static bool cmd_split_clip(ApiCall *c) {
    UwProject *p = E->proj;
    UwClip *cl = NULL;
    if (api_str(c, "id")) cl = project_find_clip(p, api_str(c, "id"), NULL);
    else if (api_has(c, "index")) {
        int i = (int)api_num(c, "index", -1);
        if (i >= 0 && (size_t)i < uw_vec_len(p->clips)) cl = &p->clips[i];
    }
    if (!cl) return api_fail(c, "找不到片段（用 id 或 index；list_clips 查看）");
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", cl->id);
    UwClip *b = editor_split_clip(id, api_num(c, "time", editor_time()));
    if (!b) return api_fail(c, "拆分时间 time (时间轴秒) 需要在这个片段内部 (离两端至少 0.1 秒)");
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "second_id", b->id);
    return true;
}

static bool cmd_delete_track_clip(ApiCall *c) {
    UwTrackClip *tc = tclip_arg(c);
    if (!tc) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", tc->id);
    editor_delete_tclip(id);
    return true;
}

static const ApiCmd k_tracks[] = {
    { "list_tracks", "多轨", API_READ, "列出所有轨道和其中的片段：V1 = 主视频 (播放列表)，V2.. = 叠加在中墙上的视频轨，A2.. = 音轨。", NULL, cmd_list_tracks },
    { "add_track", "多轨", 0, "新建轨道：kind=video (视频轨，画面叠加在中墙视频之上，可以做画中画) / audio (音轨，放音乐或解说)。",
      S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"video\",\"audio\"]},\"name\":{\"type\":\"string\"}},\"required\":[\"kind\"]}"), cmd_add_track },
    { "update_track", "多轨", 0, "修改轨道：patch 可含 name / hidden (隐藏视频轨) / muted / locked / volume。track 为轨道 ID 或 V2 / A2。",
      S("{\"type\":\"object\",\"properties\":{\"track\":{\"type\":\"string\"},\"patch\":{\"type\":\"object\"}},\"required\":[\"track\",\"patch\"]}"), cmd_update_track },
    { "delete_track", "多轨", API_DANGER, "删除轨道及其中的全部片段。", S("{\"type\":\"object\",\"properties\":{\"track\":{\"type\":\"string\"}},\"required\":[\"track\"]}"), cmd_delete_track },
    { "add_track_clip", "多轨", API_MEDIA,
      "把素材放到轨道上：track (ID 或 V2 / A2) 或 kind (video / audio，用第一条该类轨道)；start 时间轴开始秒 (默认播放头)；in / out 素材入点出点；"
      "patch 可设 frame [x,y,w,h] (占中墙比例的画面位置，不设则用视频画面框)、fit、opacity、blend、volume、muted、fade_in、fade_out。",
      S("{\"type\":\"object\",\"properties\":{\"track\":{\"type\":\"string\"},\"kind\":{\"type\":\"string\",\"enum\":[\"video\",\"audio\"]},\"asset\":{\"type\":\"string\"},"
        "\"start\":{\"type\":\"number\"},\"in\":{\"type\":\"number\"},\"out\":{\"type\":\"number\"},\"patch\":{\"type\":\"object\"}},\"required\":[\"asset\"]}"), cmd_add_track_clip },
    { "update_track_clip", "多轨", API_MEDIA,
      "修改轨道片段 (移动 / 裁剪 / 换轨道 / 画面位置 / 音量 / 淡入淡出)：patch 字段 start、in、out、track、frame、fit、opacity、blend、volume、muted、fade_in、fade_out。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"track\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"},\"patch\":{\"type\":\"object\"}},\"required\":[\"patch\"]}"), cmd_update_track_clip },
    { "split_track_clip", "多轨", API_MEDIA, "在 time (时间轴秒，默认播放头) 处把轨道片段拆成两段。片段用 id，或 track + index。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"track\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"},\"time\":{\"type\":\"number\"}}}"), cmd_split_track_clip },
    { "delete_track_clip", "多轨", API_MEDIA, "删除轨道片段（id，或 track + index）。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"track\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"}}}"), cmd_delete_track_clip },
    { "split_clip", "播放列表", API_MEDIA, "在 time (时间轴秒，默认播放头) 处把主视频 (V1 播放列表) 的片段拆成两段，两段首尾相接、中间硬切。片段用 id 或 index。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"},\"time\":{\"type\":\"number\"}}}"), cmd_split_clip },
};

void api_register_tracks(void) {
    api_register(k_frame, (int)UW_ARRAY_COUNT(k_frame));
    api_register(k_tracks, (int)UW_ARRAY_COUNT(k_tracks));
}
