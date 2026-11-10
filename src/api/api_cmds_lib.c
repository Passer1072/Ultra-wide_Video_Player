/* Preset library, templates and venue profiles for the AI / scripts. */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../app/library.h"
#include "../app/settings.h"
#include "../project/venue.h"
#include "../project/project_json.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)
#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)

static int cat_from(const char *s) {
    static const char *names[] = { "templates", "backgrounds", "effects", "motions", "textstyles", "decor" };
    if (!s) return -1;
    for (int i = 0; i < LIB_CAT_COUNT; i++) if (!strcmp(s, names[i])) return i;
    if (!strcmp(s, "模板")) return LIB_TEMPLATES;
    if (!strcmp(s, "背景")) return LIB_BACKGROUNDS;
    if (!strcmp(s, "特效")) return LIB_EFFECTS;
    if (!strcmp(s, "动效")) return LIB_MOTIONS;
    if (!strcmp(s, "艺术字")) return LIB_TEXTSTYLES;
    if (!strcmp(s, "装饰")) return LIB_DECOR;
    return -1;
}

static void item(ApiCall *c, yyjson_mut_val *arr, const char *id, const char *name, const char *cat, const char *desc) {
    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_strcpy(c->doc, o, "id", id);
    yyjson_mut_obj_add_strcpy(c->doc, o, "name", name);
    if (cat && cat[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "category", cat);
    if (desc && desc[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "desc", desc);
    yyjson_mut_arr_append(arr, o);
}

static bool cmd_list_library(ApiCall *c) {
    int cat = cat_from(api_str(c, "category"));
    if (cat < 0) return api_fail(c, "category 需要 templates / backgrounds / effects / motions / textstyles / decor");
    const Library *L = library_get();
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    switch (cat) {
    case LIB_TEMPLATES: for (int i = 0; i < L->ntemplates; i++) item(c, arr, L->templates[i].id, L->templates[i].name, L->templates[i].category, L->templates[i].desc); break;
    case LIB_BACKGROUNDS: for (size_t i = 0; i < uw_vec_len(L->backgrounds); i++) item(c, arr, L->backgrounds[i].id, L->backgrounds[i].name, L->backgrounds[i].category, NULL); break;
    case LIB_DECOR: for (size_t i = 0; i < uw_vec_len(L->decor); i++) item(c, arr, L->decor[i].id, L->decor[i].name, L->decor[i].category, NULL); break;
    case LIB_EFFECTS: for (size_t i = 0; i < uw_vec_len(L->effects); i++) item(c, arr, L->effects[i].id, L->effects[i].name, L->effects[i].category, ENUM_EFFECT[L->effects[i].effect]); break;
    case LIB_MOTIONS: for (size_t i = 0; i < uw_vec_len(L->motions); i++) item(c, arr, L->motions[i].id, L->motions[i].name, NULL, L->motions[i].desc); break;
    default: for (size_t i = 0; i < uw_vec_len(L->styles); i++) item(c, arr, L->styles[i].id, L->styles[i].name, L->styles[i].category, L->styles[i].font); break;
    }
    OUT_VAL("items", arr);
    return true;
}

static bool cmd_apply_library(ApiCall *c) {
    int cat = cat_from(api_str(c, "category"));
    if (cat < 0 || cat == LIB_TEMPLATES) return api_fail(c, "category 需要 backgrounds / effects / motions / textstyles / decor (模板用 apply_template)");
    int idx = library_find((LibCat)cat, api_str(c, "id"));
    if (idx < 0) return api_fail(c, "找不到 %s，请先用 list_library 查看 id", api_str(c, "id") ? api_str(c, "id") : "(缺少 id)");
    const char *ts = api_str(c, "target");
    int w = ts ? wall_from_name(ts) : (int)library_default_target();
    if (w < 0) return api_fail(c, "target 需要 left / center / right / bar_left / bar_right");
    if (project_region_source(E->proj, (UwWallId)w) != (UwWallId)w) return api_fail(c, "%s 当前跟随左侧 (wall_link)，请改左侧或先取消联动", project_wall_name((UwWallId)w));
    const char *lid = api_str(c, "layer_id");
    UwLayer *l = lid ? project_find_layer(E->proj, lid, NULL, NULL) : NULL;
    if (lid && !l) return api_fail(c, "找不到图层 %s", lid);
    bool ok = false;
    switch (cat) {
    case LIB_BACKGROUNDS:
        if (w == UW_WALL_CENTER) return api_fail(c, "中墙播放视频，背景请应用到 left / right / bar_left / bar_right");
        ok = library_apply_background(idx, (UwWallId)w);
        break;
    case LIB_EFFECTS: ok = library_apply_effect(idx, (UwWallId)w, api_bool(c, "as_layer", w == UW_WALL_CENTER)); break;
    case LIB_MOTIONS:
        if (!l) return api_fail(c, "动效需要 layer_id (要应用动画的图层)");
        ok = library_apply_motion(idx, l);
        break;
    case LIB_TEXTSTYLES: {
        if (l && l->type != UW_LAYER_TEXT) return api_fail(c, "艺术字样式只能用于文字图层");
        UwLayer *nl = library_apply_textstyle(idx, l, (UwWallId)w);
        ok = nl != NULL;
        if (nl) {
            if (!l && api_str(c, "text")) { uw_free(nl->text.text); nl->text.text = uw_strdup(api_str(c, "text")); uw_free(nl->name); nl->name = uw_strdup(api_str(c, "text")); }
            OUT_STR("layer_id", nl->id);
        }
        break;
    }
    default: ok = library_add_decor(idx, (UwWallId)w); break;
    }
    if (!ok) return api_fail(c, "应用失败");
    OUT_STR("target", ENUM_WALL[w]);
    return true;
}

static bool cmd_apply_template(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n) return api_fail(c, "缺少 name (模板名称或 id，见 list_library category=templates)");
    /* names of the former built-in presets */
    if (!strcmp(n, "enterprise")) n = "01_enterprise_blue";
    else if (!strcmp(n, "immersive")) n = "13_immersive_blur";
    else if (!strcmp(n, "minimal")) n = "06_minimal_white";
    int idx = library_find(LIB_TEMPLATES, n);
    if (idx < 0) return api_fail(c, "找不到模板「%s」，请先用 list_library category=templates 查看", n);
    const Library *L = library_get();
    char err[256];
    if (!library_apply_template(L->templates[idx].path, err, sizeof err)) return api_fail(c, "%s", err);
    OUT_STR("applied", L->templates[idx].name);
    OUT_STR("note", "模板已按当前场地尺寸适配；文字为示例内容，请按用户需要用 update_layer 修改 (list_layers 查看图层)。");
    return true;
}

static bool cmd_save_template(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n || !n[0]) return api_fail(c, "缺少 name");
    char path[260], err[256];
    if (!template_save_from_project(E->proj, n, api_str(c, "category"), api_str(c, "description"), path, sizeof path, err, sizeof err)) return api_fail(c, "%s", err);
    library_reload_templates();
    OUT_STR("path", path);
    return true;
}

/* ---- venues ------------------------------------------------------------------------------------------------- */
static yyjson_mut_val *venue_json(yyjson_mut_doc *d, const UwVenue *v) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, o, "name", v->name);
    yyjson_mut_obj_add_int(d, o, "canvas_width", v->canvas_w);
    yyjson_mut_obj_add_int(d, o, "canvas_height", v->canvas_h);
    yyjson_mut_obj_add_int(d, o, "left_width", v->split[0]);
    yyjson_mut_obj_add_int(d, o, "center_width", v->split[1] - v->split[0]);
    yyjson_mut_obj_add_int(d, o, "right_width", v->canvas_w - v->split[1]);
    yyjson_mut_obj_add_int(d, o, "safe_margin", v->safe_margin);
    yyjson_mut_obj_add_int(d, o, "bar_width", v->bar_width);
    if (v->note[0]) yyjson_mut_obj_add_strcpy(d, o, "note", v->note);
    return o;
}

static bool cmd_list_venues(ApiCall *c) {
    UwVenue vs[64];
    int n = venue_list(vs, 64);
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < n; i++) {
        yyjson_mut_val *o = venue_json(c->doc, &vs[i]);
        yyjson_mut_obj_add_bool(c->doc, o, "is_default", !strcmp(g_settings.default_venue, vs[i].name) || (!g_settings.default_venue[0] && i == 0));
        yyjson_mut_obj_add_bool(c->doc, o, "matches_project", venue_matches(E->proj, &vs[i]));
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("venues", arr);
    return true;
}

static bool cmd_apply_venue(ApiCall *c) {
    UwVenue v;
    if (!venue_find(api_str(c, "name"), &v)) return api_fail(c, "找不到场地「%s」，先用 list_venues 查看", api_str(c, "name") ? api_str(c, "name") : "");
    editor_apply_venue(&v);
    OUT_VAL("venue", venue_json(c->doc, &v));
    return true;
}

static bool cmd_save_venue(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n || !n[0]) return api_fail(c, "缺少 name");
    UwVenue v;
    venue_from_project(E->proj, &v);
    snprintf(v.name, sizeof v.name, "%s", n);
    if (api_str(c, "note")) snprintf(v.note, sizeof v.note, "%s", api_str(c, "note"));
    char path[260];
    if (!venue_save(&v, path, sizeof path)) return api_fail(c, "保存失败");
    if (api_bool(c, "set_default", false)) { snprintf(g_settings.default_venue, sizeof g_settings.default_venue, "%s", v.name); settings_save(); }
    OUT_VAL("venue", venue_json(c->doc, &v));
    OUT_STR("path", path);
    return true;
}

static bool cmd_set_default_venue(ApiCall *c) {
    UwVenue v;
    if (!venue_find(api_str(c, "name"), &v)) return api_fail(c, "找不到场地，先用 list_venues 查看");
    snprintf(g_settings.default_venue, sizeof g_settings.default_venue, "%s", v.name);
    settings_save();
    return true;
}

#define S(x) x
static const ApiCmd k_lib[] = {
    { "list_library", "预设库", API_READ, "列出预设库内容：templates 模板 / backgrounds 背景图片 / effects 程序化特效 / motions 动画组合 / textstyles 艺术字样式 / decor 装饰元素 (光晕、科技角框、分隔线、印章等)。返回 id、名称、分类。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"templates\",\"backgrounds\",\"effects\",\"motions\",\"textstyles\",\"decor\"]}},\"required\":[\"category\"]}"), cmd_list_library },
    { "apply_library_item", "预设库", API_MEDIA, "应用预设库内容：backgrounds 设为 target 区域背景；effects 设为背景 (as_layer=true 时作为图层叠加)；motions 应用到 layer_id 图层的动画；textstyles 套用到 layer_id 文字图层，或省略 layer_id 在 target 区域新建艺术字 (可给 text)；decor 作为图片图层添加到 target。target 为 left / right / bar_left / bar_right / center，省略时用当前选中区域。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"backgrounds\",\"effects\",\"motions\",\"textstyles\",\"decor\"]},\"id\":{\"type\":\"string\"},\"target\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"layer_id\":{\"type\":\"string\"},\"as_layer\":{\"type\":\"boolean\"},\"text\":{\"type\":\"string\"}},\"required\":[\"category\",\"id\"]}"), cmd_apply_library },
    { "apply_template", "预设库", API_MEDIA, "套用模板 (替换左右墙、中墙两侧区域等模板涉及区域的背景与图层，可撤销)。name 为模板名称或 id (list_library category=templates)。模板会按当前场地尺寸自动适配。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_apply_template },
    { "save_template", "预设库", 0, "把当前设计保存为用户模板 (图片会打包进模板文件)。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"description\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_save_template },
    { "list_venues", "场地", API_READ, "列出场地配置 (展厅固定尺寸：画布、左/中/右墙宽度、安全边距、中墙两侧区域宽度)，以及默认场地和与当前项目一致的场地。", NULL, cmd_list_venues },
    { "apply_venue", "场地", 0, "把某个场地配置应用到当前项目 (改变画布与墙面尺寸，现有内容按比例自动调整)。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_apply_venue },
    { "save_venue", "场地", 0, "把当前项目的尺寸保存为场地配置 (独立的 .uwvenue 文件)。set_default=true 时设为新项目默认场地。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"note\":{\"type\":\"string\"},\"set_default\":{\"type\":\"boolean\"}},\"required\":[\"name\"]}"), cmd_save_venue },
    { "set_default_venue", "场地", API_DANGER, "设置新建项目默认使用的场地配置。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_set_default_venue },
};

void api_register_lib(void) { api_register(k_lib, (int)UW_ARRAY_COUNT(k_lib)); }
