/* Scenes (a wall design per clip) and whole-screen transitions, for the assistant and scripts. */
#include "api.h"
#include "../app/editor.h"
#include "../compose/fxcode.h"
#include "../project/project_json.h"
#include "../project/refl.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)
#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)

static UwClip *clip_arg(ApiCall *c, int *index) {
    UwProject *p = E->proj;
    const char *id = api_str(c, "clip_id");
    if (id) {
        UwClip *cl = project_find_clip(p, id, index);
        if (!cl) api_fail(c, "找不到片段 %s（get_playlist 查看）", id);
        return cl;
    }
    if (!api_has(c, "clip")) { api_fail(c, "缺少 clip（片段序号，从 0 开始）或 clip_id"); return NULL; }
    int i = (int)api_num(c, "clip", -1);
    if (i < 0 || (size_t)i >= uw_vec_len(p->clips)) { api_fail(c, "片段序号 %d 不存在（共 %d 段，从 0 开始）", i, (int)uw_vec_len(p->clips)); return NULL; }
    if (index) *index = i;
    return &p->clips[i];
}

/* a scene by id or name; -1 with a message */
static int scene_arg(ApiCall *c, const char *key) {
    UwProject *p = E->proj;
    const char *s = api_str(c, key);
    int n = project_scene_count(p);
    if (!s) { api_fail(c, "缺少 %s（场景 ID 或名称，list_scenes 查看）", key); return -1; }
    for (int i = 0; i < n; i++) if (!strcmp(p->scenes[i].id, s) || !strcmp(p->scenes[i].name, s)) return i;
    if (n && (!strcmp(s, "default") || !strcmp(s, "默认") || !s[0])) return 0;
    api_fail(c, n ? "找不到场景 %s（list_scenes 查看）" : "这个项目还没有场景（全部片段共用一套设计）；先用 add_scene 新建", s);
    return -1;
}

static void scenes_out(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    int n = project_scene_count(p);
    for (int i = 0; i < n; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", p->scenes[i].id);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", p->scenes[i].name);
        yyjson_mut_obj_add_bool(c->doc, o, "editing", i == p->scene_cur);
        const UwWall *W = project_scene_walls(p, i);
        int layers = 0;
        for (int w = 0; w < UW_REGION_COUNT; w++) layers += (int)uw_vec_len(W[w].layers);
        yyjson_mut_obj_add_int(c->doc, o, "layer_count", layers);
        if (W[UW_WALL_LEFT].tpl_name[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "template", W[UW_WALL_LEFT].tpl_name);
        yyjson_mut_val *cl = yyjson_mut_arr(c->doc);
        for (size_t k = 0; k < uw_vec_len(p->clips); k++) if (project_clip_scene(p, &p->clips[k]) == i) yyjson_mut_arr_add_int(c->doc, cl, (i64)k);
        yyjson_mut_obj_add_val(c->doc, o, "clips", cl);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("scenes", arr);
    OUT_STR("note", n ? "editing = 画布现在显示并编辑的场景：apply_template、set_wall_background、add_*_layer、update_layer 等都只作用在它上面。"
                        "换一个场景编辑用 select_scene；clips 是使用这个场景的片段序号。"
                      : "这个项目没有场景：全部片段共用一套墙面设计。需要某一段有自己的设计时用 add_scene {clip}。");
}

static bool cmd_list_scenes(ApiCall *c) { scenes_out(c); return true; }

static bool cmd_add_scene(ApiCall *c) {
    UwProject *p = E->proj;
    int from = -1;
    const char *cf = api_str(c, "copy_from");
    if (cf && (!strcmp(cf, "empty") || !strcmp(cf, "空白"))) from = -2;
    else if (cf && project_scene_count(p)) { from = scene_arg(c, "copy_from"); if (from < 0) return false; }
    int ci = -1;
    if (api_has(c, "clip") || api_str(c, "clip_id")) { if (!clip_arg(c, &ci)) return false; }
    const char *name = api_str(c, "name");
    editor_commit();
    int idx = project_scene_add(p, name, from);
    if (ci >= 0) snprintf(p->clips[ci].scene, UW_ID_LEN, "%s", p->scenes[idx].id);
    editor_scene_select(idx);
    editor_changed(true);
    editor_commit();
    OUT_STR("id", p->scenes[idx].id);
    scenes_out(c);
    OUT_STR("next", "新场景已经是正在编辑的场景：接着用 apply_template / set_wall_background / add_text_layer 等设计它（只影响这个场景）。"
                    "要让切到这一段时三面墙一起换过去，用 set_transition 给上一段设置全屏切屏过渡。");
    return true;
}

static bool cmd_set_clip_scene(ApiCall *c) {
    UwProject *p = E->proj;
    int ci = -1;
    UwClip *cl = clip_arg(c, &ci);
    if (!cl) return false;
    int si = scene_arg(c, "scene");
    if (si < 0) return false;
    snprintf(cl->scene, UW_ID_LEN, "%s", si == 0 ? "" : p->scenes[si].id);
    editor_changed(true);
    scenes_out(c);
    return true;
}

static bool cmd_select_scene(ApiCall *c) {
    int si = scene_arg(c, "scene");
    if (si < 0) return false;
    editor_scene_select(si);
    scenes_out(c);
    return true;
}

static bool cmd_delete_scene(ApiCall *c) {
    UwProject *p = E->proj;
    int si = scene_arg(c, "scene");
    if (si < 0) return false;
    if (si == 0) return api_fail(c, "默认场景不能删除（可以删除其它场景，使用它们的片段会回到默认场景）");
    editor_commit();
    project_scene_remove(p, si);
    editor_changed(true);
    editor_commit();
    scenes_out(c);
    return true;
}

static bool cmd_rename_scene(ApiCall *c) {
    UwProject *p = E->proj;
    int si = scene_arg(c, "scene");
    const char *name = api_str(c, "name");
    if (si < 0) return false;
    if (!name || !name[0]) return api_fail(c, "缺少 name");
    snprintf(p->scenes[si].name, sizeof p->scenes[si].name, "%s", name);
    editor_changed(false);
    scenes_out(c);
    return true;
}

/* ---- whole-screen transitions --------------------------------------------------------------------------------- */
static bool cmd_list_transitions(ApiCall *c) {
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < fxcode_transition_count(); i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_str(c->doc, o, "name", fxcode_transition_name(i));
        yyjson_mut_obj_add_str(c->doc, o, "title", fxcode_transition_title(i));
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("transitions", arr);
    UwProject *p = E->proj;
    yyjson_mut_val *cl = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        const UwClip *k = &p->clips[i];
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_int(c->doc, o, "clip", (i64)i);
        yyjson_mut_obj_add_str(c->doc, o, "transition", ENUM_TRANSITION[k->transition]);
        yyjson_mut_obj_add_strcpy(c->doc, o, "screen", k->screen_code ? "custom" : k->screen_fx);
        yyjson_mut_obj_add_real(c->doc, o, "duration", k->transition_dur);
        yyjson_mut_arr_append(cl, o);
    }
    OUT_VAL("clips", cl);
    OUT_STR("note", "screen 为空 = 这一段切到下一段时只有中墙的 transition (cut / crossfade / fade_black)；有名称 = 全屏切屏过渡（整张画布连同墙面设计一起过渡）。"
                    "用 set_transition 设置；想要这里没有的效果，用 get_transition_source 读一个内置过渡的源码，改写后用 set_transition 的 code 应用。");
    return true;
}

static bool cmd_get_transition_source(ApiCall *c) {
    const char *name = api_str(c, "name");
    const char *custom = NULL;
    int mode = -1;
    if (api_has(c, "clip") || api_str(c, "clip_id")) {
        UwClip *cl = clip_arg(c, NULL);
        if (!cl) return false;
        custom = cl->screen_code;
        mode = fxcode_transition_find(cl->screen_fx);
    }
    if (name && name[0]) {
        mode = fxcode_transition_find(name);
        custom = NULL;
        if (mode < 0) return api_fail(c, "没有名为 %s 的内置过渡（list_transitions 查看）", name);
    }
    if (custom) { OUT_STR("code", custom); OUT_STR("kind", "custom"); }
    else if (mode >= 0) {
        char *s = fxcode_builtin_source_kind(FXK_TRANSITION, mode);
        if (s) { OUT_STR("code", s); OUT_STR("kind", "builtin"); OUT_STR("name", fxcode_transition_name(mode)); }
        uw_free(s);
    }
    if (custom || mode >= 0) {      /* the complete shader: compiles on its own, can be edited anywhere and given back */
        char *full = fxcode_full_source_kind(FXK_TRANSITION, custom, UW_MAX(mode, 0));
        if (full) { OUT_STR("full_source", full); uw_free(full); }
    }
    OUT_STR("guide", fxcode_guide_kind(FXK_TRANSITION));
    return true;
}

static bool cmd_set_transition(ApiCall *c) {
    UwProject *p = E->proj;
    bool all = api_bool(c, "all", false);
    int ci = -1;
    UwClip *cl = NULL;
    if (!all) { cl = clip_arg(c, &ci); if (!cl) return false; }
    const char *name = api_str(c, "name"), *code = api_str(c, "code");
    if (!name && !code && !api_has(c, "duration")) return api_fail(c, "需要 name（内置过渡名称，none = 取消全屏过渡）、code（自定义过渡源码）或 duration");
    if (code && code[0]) {
        char err[700];
        if (!fxcode_check_kind(FXK_TRANSITION, code, err, sizeof err)) return api_fail(c, "代码无法编译，没有应用。请按行号修改后重试：\n%s", err);
    } else if (name && strcmp(name, "none") && fxcode_transition_find(name) < 0) return api_fail(c, "没有名为 %s 的内置过渡（list_transitions 查看）", name);
    editor_commit();
    size_t n = uw_vec_len(p->clips);
    for (size_t i = 0; i < n; i++) {
        UwClip *k = &p->clips[i];
        if (!all && k != cl) continue;
        if (code && code[0]) editor_clip_set_screen_fx(k, "custom", code);
        else if (name && !strcmp(name, "none")) { k->screen_fx[0] = 0; k->screen_code = NULL; }
        else if (name) editor_clip_set_screen_fx(k, name, NULL);
        if (api_has(c, "duration")) k->transition_dur = UW_CLAMP(api_num(c, "duration", 1.0), 0.1, 10.0);
    }
    editor_changed(true);
    editor_commit();
    OUT_STR("status", code && code[0] ? "已应用自定义全屏过渡。用 look_at 在过渡中间的时间点看一眼效果（过渡发生在这一段结尾的 duration 秒里）。"
                                      : name && !strcmp(name, "none") ? "已取消全屏过渡，回到中墙的 transition。" : "已设置。");
    if (cl) {
        f64 end = project_clip_start(p, ci) + project_clip_duration(p, cl);
        yyjson_mut_obj_add_real(c->doc, c->out, "transition_starts_at", UW_MAX(end - cl->transition_dur, 0.0));
        yyjson_mut_obj_add_real(c->doc, c->out, "transition_middle_at", UW_MAX(end - cl->transition_dur * 0.5, 0.0));
    }
    return true;
}

static const ApiCmd k_cmds[] = {
    { "list_scenes", "场景与切屏", API_READ,
      "列出场景。场景 = 一套完整的墙面设计（左右墙和中墙两侧区域的背景、图层）；每段主视频可以指定播放时显示哪个场景，不指定时全部片段共用一套。", NULL, cmd_list_scenes, NULL },
    { "add_scene", "场景与切屏", API_MEDIA,
      "新建场景并开始编辑它。默认复制当前正在编辑的设计；copy_from 可给另一个场景的 ID / 名称，或 empty 从空白开始。clip（片段序号，从 0 开始）让这一段使用新场景。"
      "之后的 apply_template、set_wall_background、add_*_layer 等只作用在新场景上——这就是“给第二段视频单独做一套模板”的做法。",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"copy_from\":{\"type\":\"string\"},\"clip\":{\"type\":\"integer\"},\"clip_id\":{\"type\":\"string\"}}}",
      cmd_add_scene, NULL },
    { "set_clip_scene", "场景与切屏", API_MEDIA, "指定一段主视频播放时显示哪个场景（scene 给场景 ID 或名称，default = 默认场景）。",
      "{\"type\":\"object\",\"properties\":{\"clip\":{\"type\":\"integer\"},\"clip_id\":{\"type\":\"string\"},\"scene\":{\"type\":\"string\"}},\"required\":[\"scene\"]}",
      cmd_set_clip_scene, NULL },
    { "select_scene", "场景与切屏", 0, "切换正在编辑的场景：画布显示它，之后的墙面修改都作用在它上面（播放头进入另一段视频时会自动换成那一段的场景）。",
      "{\"type\":\"object\",\"properties\":{\"scene\":{\"type\":\"string\"}},\"required\":[\"scene\"]}", cmd_select_scene, NULL },
    { "rename_scene", "场景与切屏", 0, "给场景改名。",
      "{\"type\":\"object\",\"properties\":{\"scene\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"}},\"required\":[\"scene\",\"name\"]}", cmd_rename_scene, NULL },
    { "delete_scene", "场景与切屏", API_MEDIA, "删除一个场景（默认场景不能删）；使用它的片段回到默认场景。可撤销。",
      "{\"type\":\"object\",\"properties\":{\"scene\":{\"type\":\"string\"}},\"required\":[\"scene\"]}", cmd_delete_scene, NULL },
    { "list_transitions", "场景与切屏", API_READ, "列出内置的全屏切屏过渡，以及每段主视频现在的转场设置。", NULL, cmd_list_transitions, NULL },
    { "get_transition_source", "场景与切屏", API_READ,
      "读取全屏切屏过渡的源码 (HLSL) 和写法说明：name 给内置过渡的名称，或 clip 取那一段现在使用的过渡。想要内置里没有的过渡时，读一个接近的，改写后用 set_transition 的 code 应用。",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"clip\":{\"type\":\"integer\"},\"clip_id\":{\"type\":\"string\"}}}",
      cmd_get_transition_source, NULL },
    { "set_transition", "场景与切屏", API_MEDIA,
      "设置一段主视频切到下一段时的全屏切屏过渡：整张画布（视频 + 三面墙的设计）一起过渡，下一段用了另一个场景时墙面设计也在过渡里换过去。"
      "clip 是片段序号（从 0 开始），或 all=true 应用到所有片段。name = 内置过渡名称 (list_transitions)，none = 取消全屏过渡；"
      "code = 自定义过渡源码（程序先编译，报错时不应用并返回带行号的错误）；duration = 过渡时长（秒）。",
      "{\"type\":\"object\",\"properties\":{\"clip\":{\"type\":\"integer\"},\"clip_id\":{\"type\":\"string\"},\"all\":{\"type\":\"boolean\"},\"name\":{\"type\":\"string\"},"
      "\"code\":{\"type\":\"string\"},\"duration\":{\"type\":\"number\"}}}",
      cmd_set_transition, NULL },
};

void api_register_scene(void) { api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds)); }
