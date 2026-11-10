/* Preset library, templates and venue profiles for the AI / scripts. */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../app/library.h"
#include "../app/settings.h"
#include "../project/venue.h"
#include "../project/project_json.h"
#include "../project/refl.h"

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

static void item_u(ApiCall *c, yyjson_mut_val *arr, const char *id, const char *name, const char *cat, const char *desc, bool user);
static void item(ApiCall *c, yyjson_mut_val *arr, const char *id, const char *name, const char *cat, const char *desc) { item_u(c, arr, id, name, cat, desc, false); }
static void item_u(ApiCall *c, yyjson_mut_val *arr, const char *id, const char *name, const char *cat, const char *desc, bool user) {
    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
    if (user) yyjson_mut_obj_add_bool(c->doc, o, "user", true);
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
    case LIB_TEMPLATES: for (int i = 0; i < L->ntemplates; i++) item_u(c, arr, L->templates[i].id, L->templates[i].name, L->templates[i].category, L->templates[i].desc, L->templates[i].user); break;
    case LIB_BACKGROUNDS: for (size_t i = 0; i < uw_vec_len(L->backgrounds); i++) item_u(c, arr, L->backgrounds[i].id, L->backgrounds[i].name, L->backgrounds[i].category, NULL, L->backgrounds[i].user); break;
    case LIB_DECOR: for (size_t i = 0; i < uw_vec_len(L->decor); i++) item(c, arr, L->decor[i].id, L->decor[i].name, L->decor[i].category, NULL); break;
    case LIB_EFFECTS: for (size_t i = 0; i < uw_vec_len(L->effects); i++) item_u(c, arr, L->effects[i].id, L->effects[i].name, L->effects[i].category, ENUM_EFFECT[L->effects[i].effect], L->effects[i].user); break;
    case LIB_MOTIONS: for (size_t i = 0; i < uw_vec_len(L->motions); i++) item_u(c, arr, L->motions[i].id, L->motions[i].name, NULL, L->motions[i].desc, L->motions[i].user); break;
    default: for (size_t i = 0; i < uw_vec_len(L->styles); i++) item_u(c, arr, L->styles[i].id, L->styles[i].name, L->styles[i].category, L->styles[i].font, L->styles[i].user); break;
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
    u32 mask = 0;
    yyjson_val *regs = api_val(c, "regions");
    if (yyjson_is_arr(regs)) {
        size_t ri, rn;
        yyjson_val *rv;
        yyjson_arr_foreach(regs, ri, rn, rv) {
            int w = wall_from_name(yyjson_get_str(rv));
            if (w < 0) return api_fail(c, "regions 中的区域需要 left / right / bar_left / bar_right / center");
            mask |= 1u << w;
        }
    }
    TplApplyReport r;
    if (!library_apply_template_regions(L->templates[idx].path, mask, &r, err, sizeof err)) return api_fail(c, "%s", err);
    yyjson_mut_val *ap = yyjson_mut_arr(c->doc), *sk = yyjson_mut_arr(c->doc);
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (r.applied & (1u << w)) yyjson_mut_arr_add_str(c->doc, ap, ENUM_WALL[w]);
        if (r.skipped & (1u << w)) yyjson_mut_arr_add_str(c->doc, sk, ENUM_WALL[w]);
    }
    OUT_STR("template", L->templates[idx].name);
    OUT_VAL("applied_regions", ap);
    OUT_VAL("skipped_regions", sk);
    yyjson_mut_obj_add_int(c->doc, c->out, "user_content_kept", r.carried);
    OUT_STR("summary", library_template_report(&r, L->templates[idx].name));
    OUT_STR("note", "模板已按当前场地尺寸适配。用户改过的文字/图片已按角色(role)保留；其余文字是示例内容，按用户需要用 update_layer 修改。"
                    "skipped_regions 是设为自定义/锁定的区域 (set_region_mode 可改)。");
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


/* ---- creating / editing presets ------------------------------------------------------------------------------ */
static bool read_fx_params(ApiCall *c, f32 fx[8]) {
    yyjson_val *v = api_val(c, "fx");
    if (yyjson_is_arr(v)) { for (int k = 0; k < 8; k++) { yyjson_val *e = yyjson_arr_get(v, (size_t)k); if (e) fx[k] = (f32)UW_CLAMP(yyjson_get_num(e), 0, 3); } }
    static const char *names[] = { "speed", "density", "size", "intensity" };
    for (int k = 0; k < 4; k++) if (api_has(c, names[k])) fx[k] = (f32)UW_CLAMP(api_num(c, names[k], fx[k]), 0, 3);
    return true;
}

static bool read_colors(ApiCall *c, const char *key, UwColor *cols, int n) {
    yyjson_val *v = api_val(c, key);
    if (!v) return true;
    if (!yyjson_is_arr(v)) return api_fail(c, "%s 需要颜色数组 [\"#RRGGBB\", ...]", key);
    for (int k = 0; k < n; k++) {
        const char *s = yyjson_get_str(yyjson_arr_get(v, (size_t)k));
        if (s && !refl_color_from_hex(s, &cols[k])) return api_fail(c, "颜色格式错误：%s", s);
    }
    return true;
}

static bool cmd_create_effect(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n || !n[0]) return api_fail(c, "缺少 name");
    LibEffect e;
    memset(&e, 0, sizeof e);
    const char *id = api_str(c, "id");
    const Library *L = library_get();
    e.fx[0] = 0.6f; e.fx[1] = 0.6f; e.fx[2] = 0.5f; e.fx[3] = 0.8f;
    e.colors[0] = uw_hex(0x3B82F6, 1); e.colors[1] = uw_hex(0x22D3EE, 1); e.colors[2] = uw_hex(0xA78BFA, 1); e.colors[3] = uw_hex(0x05070D, 1);
    e.blend = UW_BLEND_SCREEN;
    if (id) {   /* editing an existing preset: start from its values */
        int i = library_find(LIB_EFFECTS, id);
        if (i < 0) return api_fail(c, "找不到预设 %s；新建时不要传 id", id);
        if (!L->effects[i].user) return api_fail(c, "内置预设不能修改；不传 id 即可另存为新的预设");
        e = L->effects[i];
    }
    snprintf(e.name, sizeof e.name, "%s", n);
    if (api_str(c, "category")) snprintf(e.category, sizeof e.category, "%s", api_str(c, "category"));
    if (api_str(c, "effect")) {
        int fx = refl_enum_parse(ENUM_EFFECT, UW_FX_COUNT, api_str(c, "effect"));
        if (fx < 0 || fx == UW_FX_AMBIENT) return api_fail(c, "effect 无效，可选：flow_gradient particles light_sweep aurora dot_grid starfield plexus waves smoke rays grid ripple hexgrid confetti datastream");
        e.effect = (UwEffect)fx;
    }
    read_fx_params(c, e.fx);
    if (!read_colors(c, "colors", e.colors, 4)) return false;
    if (api_str(c, "blend")) { int b = refl_enum_parse(ENUM_BLEND, UW_BLEND_COUNT, api_str(c, "blend")); if (b >= 0) e.blend = (UwBlendMode)b; }
    int idx = library_user_save_effect(&e);
    OUT_STR("id", library_get()->effects[idx].id);
    OUT_STR("note", "已保存到预设库「特效」。用 apply_library_item (category=effects) 应用到区域背景或作为图层。");
    return true;
}

static bool cmd_create_text_style(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n || !n[0]) return api_fail(c, "缺少 name");
    LibTextStyle t;
    memset(&t, 0, sizeof t);
    const Library *L = library_get();
    const char *id = api_str(c, "id");
    snprintf(t.font, sizeof t.font, "Noto Sans SC");
    t.weight = 800; t.size = 120; t.color = uw_hex(0xFFFFFF, 1); t.color2 = t.color;
    t.stroke_color = uw_hex(0x000000, 1); t.shadow_color = uw_hex(0x000000, 0.6f);
    snprintf(t.sample, sizeof t.sample, "欢迎莅临");
    if (id) {
        int i = library_find(LIB_TEXTSTYLES, id);
        if (i < 0) return api_fail(c, "找不到预设 %s；新建时不要传 id", id);
        if (!L->styles[i].user) return api_fail(c, "内置预设不能修改；不传 id 即可另存为新的预设");
        t = L->styles[i];
    }
    snprintf(t.name, sizeof t.name, "%s", n);
    if (api_str(c, "category")) snprintf(t.category, sizeof t.category, "%s", api_str(c, "category"));
    if (api_str(c, "sample")) snprintf(t.sample, sizeof t.sample, "%s", api_str(c, "sample"));
    if (api_str(c, "font")) snprintf(t.font, sizeof t.font, "%s", api_str(c, "font"));
    if (api_has(c, "weight")) t.weight = (int)UW_CLAMP(api_num(c, "weight", 700), 100, 900);
    if (api_has(c, "size")) t.size = (f32)UW_CLAMP(api_num(c, "size", 120), 8, 1000);
    if (api_has(c, "letter_spacing")) t.spacing = (f32)api_num(c, "letter_spacing", 0);
    if (api_has(c, "stroke")) t.stroke = (f32)UW_CLAMP(api_num(c, "stroke", 0), 0, 40);
    if (api_has(c, "shadow")) t.shadow = (f32)UW_CLAMP(api_num(c, "shadow", 0), 0, 80);
    if (api_has(c, "shadow_dx")) t.sdx = (f32)api_num(c, "shadow_dx", 0);
    if (api_has(c, "shadow_dy")) t.sdy = (f32)api_num(c, "shadow_dy", 0);
    if (api_has(c, "gradient")) t.gradient = api_bool(c, "gradient", false);
    if (api_has(c, "italic")) t.italic = api_bool(c, "italic", false);
    const char *cs[] = { "color", "color2", "stroke_color", "shadow_color" };
    UwColor *cv[] = { &t.color, &t.color2, &t.stroke_color, &t.shadow_color };
    for (int k = 0; k < 4; k++) {
        const char *v = api_str(c, cs[k]);
        if (v && !refl_color_from_hex(v, cv[k])) return api_fail(c, "%s 颜色格式错误", cs[k]);
    }
    if (api_str(c, "color2") && !api_has(c, "gradient")) t.gradient = true;
    if (api_str(c, "loop")) { int lp = refl_enum_parse(ENUM_ANIM_LOOP, UW_LOOP_COUNT, api_str(c, "loop")); if (lp >= 0) t.loop = (UwAnimLoop)lp; }
    int idx = library_user_save_style(&t);
    OUT_STR("id", library_get()->styles[idx].id);
    OUT_STR("note", "已保存到预设库「艺术字」。用 apply_library_item (category=textstyles) 新建艺术字或套用到文字图层。");
    return true;
}

static bool cmd_create_motion(ApiCall *c) {
    const char *n = api_str(c, "name");
    if (!n || !n[0]) return api_fail(c, "缺少 name");
    LibMotion m;
    memset(&m, 0, sizeof m);
    const Library *L = library_get();
    const char *id = api_str(c, "id");
    m.in = UW_IN_FADE; m.in_dur = 1.0f; m.loop_speed = 0.6f; m.loop_amount = 0.4f; m.out_dur = 0.6f;
    if (id) {
        int i = library_find(LIB_MOTIONS, id);
        if (i < 0) return api_fail(c, "找不到预设 %s；新建时不要传 id", id);
        if (!L->motions[i].user) return api_fail(c, "内置预设不能修改；不传 id 即可另存为新的预设");
        m = L->motions[i];
    }
    snprintf(m.name, sizeof m.name, "%s", n);
    if (api_str(c, "desc")) snprintf(m.desc, sizeof m.desc, "%s", api_str(c, "desc"));
    int v;
    if (api_str(c, "anim_in") && (v = refl_enum_parse(ENUM_ANIM_IN, UW_IN_COUNT, api_str(c, "anim_in"))) >= 0) m.in = (UwAnimIn)v;
    if (api_str(c, "anim_out") && (v = refl_enum_parse(ENUM_ANIM_IN, UW_IN_COUNT, api_str(c, "anim_out"))) >= 0) m.out = (UwAnimIn)v;
    if (api_str(c, "loop") && (v = refl_enum_parse(ENUM_ANIM_LOOP, UW_LOOP_COUNT, api_str(c, "loop"))) >= 0) m.loop = (UwAnimLoop)v;
    if (api_has(c, "in_dur")) m.in_dur = (f32)UW_CLAMP(api_num(c, "in_dur", 1), 0, 30);
    if (api_has(c, "out_dur")) m.out_dur = (f32)UW_CLAMP(api_num(c, "out_dur", 0.6), 0, 30);
    if (api_has(c, "loop_speed")) m.loop_speed = (f32)UW_CLAMP(api_num(c, "loop_speed", 0.6), 0, 10);
    if (api_has(c, "loop_amount")) m.loop_amount = (f32)UW_CLAMP(api_num(c, "loop_amount", 0.4), 0, 1);
    int idx = library_user_save_motion(&m);
    OUT_STR("id", library_get()->motions[idx].id);
    return true;
}

static bool cmd_save_as_preset(ApiCall *c) {
    const char *kind = api_str(c, "kind"), *n = api_str(c, "name");
    if (!kind || !n || !n[0]) return api_fail(c, "需要 kind (textstyle / motion / effect) 和 name");
    const char *lid = api_str(c, "layer_id");
    UwLayer *l = lid ? project_find_layer(E->proj, lid, NULL, NULL) : NULL;
    if (lid && !l) return api_fail(c, "找不到图层 %s", lid);
    int idx;
    const Library *L;
    if (!strcmp(kind, "textstyle")) {
        if (!l || l->type != UW_LAYER_TEXT) return api_fail(c, "textstyle 需要文字图层的 layer_id");
        LibTextStyle t;
        library_style_from_layer(l, &t);
        snprintf(t.name, sizeof t.name, "%s", n);
        if (api_str(c, "category")) snprintf(t.category, sizeof t.category, "%s", api_str(c, "category"));
        idx = library_user_save_style(&t);
        L = library_get();
        OUT_STR("id", L->styles[idx].id);
    } else if (!strcmp(kind, "motion")) {
        if (!l) return api_fail(c, "motion 需要 layer_id");
        LibMotion m;
        library_motion_from_layer(l, &m);
        snprintf(m.name, sizeof m.name, "%s", n);
        if (api_str(c, "desc")) snprintf(m.desc, sizeof m.desc, "%s", api_str(c, "desc"));
        idx = library_user_save_motion(&m);
        L = library_get();
        OUT_STR("id", L->motions[idx].id);
    } else if (!strcmp(kind, "effect")) {
        LibEffect e;
        memset(&e, 0, sizeof e);
        if (l) {
            if (l->type != UW_LAYER_EFFECT) return api_fail(c, "这个图层不是动效图层");
            e.effect = l->effect; memcpy(e.fx, l->fx, sizeof e.fx); memcpy(e.colors, l->fx_colors, sizeof e.colors); e.blend = l->blend;
        } else {
            int w = wall_from_name(api_str(c, "wall"));
            if (w < 0) return api_fail(c, "effect 需要 layer_id (动效图层) 或 wall (背景为动效的区域)");
            const UwWallBg *bg = &E->proj->walls[w].bg;
            if (bg->type != UW_BG_EFFECT) return api_fail(c, "%s 的背景不是程序化动效", project_wall_name((UwWallId)w));
            e.effect = bg->effect; memcpy(e.fx, bg->fx, sizeof e.fx); memcpy(e.colors, bg->fx_colors, sizeof e.colors); e.blend = UW_BLEND_SCREEN;
        }
        snprintf(e.name, sizeof e.name, "%s", n);
        if (api_str(c, "category")) snprintf(e.category, sizeof e.category, "%s", api_str(c, "category"));
        idx = library_user_save_effect(&e);
        L = library_get();
        OUT_STR("id", L->effects[idx].id);
    } else return api_fail(c, "kind 需要 textstyle / motion / effect");
    return true;
}

static bool cmd_get_preset(ApiCall *c) {
    int cat = cat_from(api_str(c, "category"));
    int i = cat >= 0 ? library_find((LibCat)cat, api_str(c, "id")) : -1;
    if (i < 0) return api_fail(c, "找不到预设，请用 list_library 查看 id");
    const Library *L = library_get();
    yyjson_mut_doc *d = c->doc;
    yyjson_mut_val *o = yyjson_mut_obj(d);
    char hx[10];
    switch (cat) {
    case LIB_EFFECTS: {
        const LibEffect *e = &L->effects[i];
        yyjson_mut_obj_add_strcpy(d, o, "id", e->id); yyjson_mut_obj_add_strcpy(d, o, "name", e->name); yyjson_mut_obj_add_bool(d, o, "user", e->user);
        yyjson_mut_obj_add_str(d, o, "effect", ENUM_EFFECT[e->effect]); yyjson_mut_obj_add_str(d, o, "blend", ENUM_BLEND[e->blend]);
        yyjson_mut_val *fa = yyjson_mut_arr(d);
        for (int k = 0; k < 4; k++) yyjson_mut_arr_add_real(d, fa, e->fx[k]);
        yyjson_mut_obj_add_val(d, o, "fx", fa);
        yyjson_mut_val *ca = yyjson_mut_arr(d);
        for (int k = 0; k < 4; k++) { refl_color_to_hex(e->colors[k], hx); yyjson_mut_arr_add_strcpy(d, ca, hx); }
        yyjson_mut_obj_add_val(d, o, "colors", ca);
        break;
    }
    case LIB_TEXTSTYLES: {
        const LibTextStyle *t = &L->styles[i];
        yyjson_mut_obj_add_strcpy(d, o, "id", t->id); yyjson_mut_obj_add_strcpy(d, o, "name", t->name); yyjson_mut_obj_add_bool(d, o, "user", t->user);
        yyjson_mut_obj_add_strcpy(d, o, "font", t->font); yyjson_mut_obj_add_int(d, o, "weight", t->weight); yyjson_mut_obj_add_real(d, o, "size", t->size);
        refl_color_to_hex(t->color, hx); yyjson_mut_obj_add_strcpy(d, o, "color", hx);
        yyjson_mut_obj_add_bool(d, o, "gradient", t->gradient);
        refl_color_to_hex(t->color2, hx); yyjson_mut_obj_add_strcpy(d, o, "color2", hx);
        yyjson_mut_obj_add_real(d, o, "stroke", t->stroke); refl_color_to_hex(t->stroke_color, hx); yyjson_mut_obj_add_strcpy(d, o, "stroke_color", hx);
        yyjson_mut_obj_add_real(d, o, "shadow", t->shadow); refl_color_to_hex(t->shadow_color, hx); yyjson_mut_obj_add_strcpy(d, o, "shadow_color", hx);
        yyjson_mut_obj_add_real(d, o, "letter_spacing", t->spacing); yyjson_mut_obj_add_bool(d, o, "italic", t->italic);
        break;
    }
    case LIB_MOTIONS: {
        const LibMotion *m = &L->motions[i];
        yyjson_mut_obj_add_strcpy(d, o, "id", m->id); yyjson_mut_obj_add_strcpy(d, o, "name", m->name); yyjson_mut_obj_add_bool(d, o, "user", m->user);
        yyjson_mut_obj_add_str(d, o, "anim_in", ENUM_ANIM_IN[m->in]); yyjson_mut_obj_add_real(d, o, "in_dur", m->in_dur);
        yyjson_mut_obj_add_str(d, o, "loop", ENUM_ANIM_LOOP[m->loop]); yyjson_mut_obj_add_real(d, o, "loop_speed", m->loop_speed);
        yyjson_mut_obj_add_real(d, o, "loop_amount", m->loop_amount); yyjson_mut_obj_add_str(d, o, "anim_out", ENUM_ANIM_IN[m->out]);
        break;
    }
    case LIB_TEMPLATES: {
        const UwTemplateInfo *t = &L->templates[i];
        yyjson_mut_obj_add_strcpy(d, o, "id", t->id); yyjson_mut_obj_add_strcpy(d, o, "name", t->name); yyjson_mut_obj_add_strcpy(d, o, "category", t->category);
        yyjson_mut_obj_add_strcpy(d, o, "description", t->desc); yyjson_mut_obj_add_bool(d, o, "user", t->user);
        break;
    }
    default: {
        const LibImage *im = cat == LIB_BACKGROUNDS ? &L->backgrounds[i] : &L->decor[i];
        yyjson_mut_obj_add_strcpy(d, o, "id", im->id); yyjson_mut_obj_add_strcpy(d, o, "name", im->name); yyjson_mut_obj_add_bool(d, o, "user", im->user);
        yyjson_mut_obj_add_int(d, o, "width", im->w); yyjson_mut_obj_add_int(d, o, "height", im->h);
        break;
    }
    }
    OUT_VAL("preset", o);
    return true;
}

static bool cmd_delete_preset(ApiCall *c) {
    int cat = cat_from(api_str(c, "category"));
    if (cat < 0 || cat == LIB_DECOR) return api_fail(c, "category 需要 templates / backgrounds / effects / motions / textstyles");
    if (!library_user_delete((LibCat)cat, api_str(c, "id"))) return api_fail(c, "只能删除用户自己创建的预设 / 模板，或 id 不存在");
    return true;
}

static bool apply_bg_to(ApiCall *c, int idx) {
    yyjson_val *to = api_val(c, "apply_to");
    if (!yyjson_is_arr(to)) return true;
    size_t i, n;
    yyjson_val *it;
    yyjson_mut_val *done = yyjson_mut_arr(c->doc);
    yyjson_arr_foreach(to, i, n, it) {
        int w = wall_from_name(yyjson_get_str(it));
        if (w < 0 || w == UW_WALL_CENTER) return api_fail(c, "apply_to 中的区域需要 left / right / bar_left / bar_right");
        if (library_apply_background(idx, (UwWallId)w)) yyjson_mut_arr_add_str(c->doc, done, ENUM_WALL[w]);
    }
    OUT_VAL("applied_to", done);
    return true;
}

static bool cmd_bake_background(ApiCall *c) {
    int w = wall_from_name(api_str(c, "wall"));
    if (w < 0 || w == UW_WALL_CENTER) return api_fail(c, "wall 需要 left / right / bar_left / bar_right");
    char err[256];
    const char *name = api_str(c, "name");
    int idx = library_bake_region((UwWallId)w, api_bool(c, "include_layers", true), name ? name : "我的背景", err, sizeof err);
    if (idx < 0) return api_fail(c, "%s", err);
    OUT_STR("id", library_get()->backgrounds[idx].id);
    if (api_bool(c, "remove_layers", false)) {
        /* the layers are now part of the picture */
        UwWall *wall = &E->proj->walls[project_region_source(E->proj, (UwWallId)w)];
        for (size_t i = 0; i < uw_vec_len(wall->layers); i++) project_layer_free(&wall->layers[i]);
        uw_vec_clear(wall->layers);
        editor_changed(false);
    }
    return apply_bg_to(c, idx);
}

static bool cmd_generate_background(ApiCall *c) {
    LibEffect e;
    memset(&e, 0, sizeof e);
    e.fx[0] = 0.6f; e.fx[1] = 0.6f; e.fx[2] = 0.5f; e.fx[3] = 0.9f;
    e.colors[0] = uw_hex(0x3B82F6, 1); e.colors[1] = uw_hex(0x22D3EE, 1); e.colors[2] = uw_hex(0xA78BFA, 1); e.colors[3] = uw_hex(0x05070D, 1);
    int fx = refl_enum_parse(ENUM_EFFECT, UW_FX_COUNT, api_str(c, "effect"));
    if (fx < 0 || fx == UW_FX_AMBIENT) return api_fail(c, "effect 无效 (例如 flow_gradient / smoke / rays / waves / starfield / hexgrid)");
    read_fx_params(c, e.fx);
    if (!read_colors(c, "colors", e.colors, 4)) return false;
    const char *name = api_str(c, "name");
    int idx = library_generate_background((UwEffect)fx, e.fx, e.colors, api_num(c, "time", 6.0), (int)api_num(c, "width", 1920), (int)api_num(c, "height", 1080),
                                          name ? name : "我的背景");
    if (idx < 0) return api_fail(c, "生成失败");
    OUT_STR("id", library_get()->backgrounds[idx].id);
    return apply_bg_to(c, idx);
}

static bool cmd_delete_template(ApiCall *c) {
    if (!library_user_delete(LIB_TEMPLATES, api_str(c, "name"))) return api_fail(c, "只能删除用户保存的模板，或模板不存在");
    return true;
}

#define S(x) x
static const ApiCmd k_lib[] = {
    { "list_library", "预设库", API_READ, "列出预设库内容：templates 模板 / backgrounds 背景图片 / effects 程序化特效 / motions 动画组合 / textstyles 艺术字样式 / decor 装饰元素 (光晕、科技角框、分隔线、印章等)。返回 id、名称、分类。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"templates\",\"backgrounds\",\"effects\",\"motions\",\"textstyles\",\"decor\"]}},\"required\":[\"category\"]}"), cmd_list_library },
    { "apply_library_item", "预设库", API_MEDIA, "应用预设库内容：backgrounds 设为 target 区域背景；effects 设为背景 (as_layer=true 时作为图层叠加)；motions 应用到 layer_id 图层的动画；textstyles 套用到 layer_id 文字图层，或省略 layer_id 在 target 区域新建艺术字 (可给 text)；decor 作为图片图层添加到 target。target 为 left / right / bar_left / bar_right / center，省略时用当前选中区域。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"backgrounds\",\"effects\",\"motions\",\"textstyles\",\"decor\"]},\"id\":{\"type\":\"string\"},\"target\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"layer_id\":{\"type\":\"string\"},\"as_layer\":{\"type\":\"boolean\"},\"text\":{\"type\":\"string\"}},\"required\":[\"category\",\"id\"]}"), cmd_apply_library },
    { "apply_template", "预设库", API_MEDIA, "套用模板 (替换模板涉及区域的背景与图层，可撤销)。name 为模板名称或 id (list_library category=templates)。regions 可只套用部分区域，例如 [\"left\"] 只换左墙 (此时不改变左右墙联动和中墙填充)。模板会按当前场地尺寸自动适配。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"regions\":{\"type\":\"array\",\"items\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\",\"center\"]}}},\"required\":[\"name\"]}"), cmd_apply_template },
    { "save_template", "预设库", 0, "把当前设计保存为用户模板 (图片会打包进模板文件)。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"description\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_save_template },
    { "list_venues", "场地", API_READ, "列出场地配置 (展厅固定尺寸：画布、左/中/右墙宽度、安全边距、中墙两侧区域宽度)，以及默认场地和与当前项目一致的场地。", NULL, cmd_list_venues },
    { "apply_venue", "场地", 0, "把某个场地配置应用到当前项目 (改变画布与墙面尺寸，现有内容按比例自动调整)。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_apply_venue },
    { "save_venue", "场地", 0, "把当前项目的尺寸保存为场地配置 (独立的 .uwvenue 文件)。set_default=true 时设为新项目默认场地。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"note\":{\"type\":\"string\"},\"set_default\":{\"type\":\"boolean\"}},\"required\":[\"name\"]}"), cmd_save_venue },
    { "set_default_venue", "场地", API_DANGER, "设置新建项目默认使用的场地配置。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_set_default_venue },
};

static const ApiCmd k_lib2[] = {
    { "create_effect_preset", "预设库", 0, "新建或修改 (传 id) 用户特效预设：effect 动效类型 (flow_gradient 流动渐变 / particles 粒子光斑 / light_sweep 光带扫光 / aurora 极光 / dot_grid 点阵 / starfield 星空穿梭 / plexus 粒子连线 / waves 流光丝带 / smoke 烟雾云海 / rays 光束圣光 / grid 科技网格 / ripple 水波涟漪 / hexgrid 六边形脉冲 / confetti 彩纸花瓣 / datastream 数据流)，fx [速度,密度,大小,强度] (0~3)，colors 4 色 (3 主色 + 底色)，blend 作为图层时的混合模式。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"effect\":{\"type\":\"string\",\"enum\":[\"flow_gradient\",\"particles\",\"light_sweep\",\"aurora\",\"dot_grid\",\"starfield\",\"plexus\",\"waves\",\"smoke\",\"rays\",\"grid\",\"ripple\",\"hexgrid\",\"confetti\",\"datastream\"]},\"fx\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"[速度, 密度, 大小, 强度] 0~3\"},\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"4 个颜色：3 个主色 + 底色\"},\"blend\":{\"type\":\"string\",\"enum\":[\"normal\",\"add\",\"screen\",\"multiply\"]}},\"required\":[\"name\"]}"), cmd_create_effect },
    { "create_text_style", "预设库", 0, "新建或修改 (传 id) 用户艺术字样式：font 字体 (Noto Sans SC / Inter / Ma Shan Zheng 毛笔 / Zhi Mang Xing 行书 / ZCOOL QingKe HuangYou 粗标题 / ZCOOL XiaoWei 典雅 / Orbitron / Bebas Neue / Cinzel / Playfair Display 或系统字体)、weight、size、color、color2 (渐变底色)、stroke + stroke_color (描边)、shadow + shadow_color (阴影/发光，偏移 0 即发光)、letter_spacing、italic、loop (shine 扫光 / pulse 脉动)、sample 预览文字。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"sample\":{\"type\":\"string\"},\"font\":{\"type\":\"string\"},\"weight\":{\"type\":\"integer\"},\"size\":{\"type\":\"number\"},\"color\":{\"type\":\"string\"},\"color2\":{\"type\":\"string\"},\"gradient\":{\"type\":\"boolean\"},\"stroke\":{\"type\":\"number\"},\"stroke_color\":{\"type\":\"string\"},\"shadow\":{\"type\":\"number\"},\"shadow_color\":{\"type\":\"string\"},\"shadow_dx\":{\"type\":\"number\"},\"shadow_dy\":{\"type\":\"number\"},\"letter_spacing\":{\"type\":\"number\"},\"italic\":{\"type\":\"boolean\"},\"loop\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_create_text_style },
    { "create_motion_preset", "预设库", 0, "新建或修改 (传 id) 用户动效组合：anim_in 入场 (fade slide_up slide_down slide_left slide_right zoom typewriter blur none)、in_dur、loop 循环 (float breathe pulse sway rotate marquee shine none)、loop_speed、loop_amount、anim_out 出场、out_dur。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"desc\":{\"type\":\"string\"},\"anim_in\":{\"type\":\"string\"},\"in_dur\":{\"type\":\"number\"},\"loop\":{\"type\":\"string\"},\"loop_speed\":{\"type\":\"number\"},\"loop_amount\":{\"type\":\"number\"},\"anim_out\":{\"type\":\"string\"},\"out_dur\":{\"type\":\"number\"}},\"required\":[\"name\"]}"), cmd_create_motion },
    { "save_as_preset", "预设库", 0, "把现有内容存为用户预设：kind=textstyle (文字图层的样式) / motion (图层的动画) / effect (动效图层，或用 wall 指定背景为动效的区域)。", S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"textstyle\",\"motion\",\"effect\"]},\"layer_id\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"desc\":{\"type\":\"string\"}},\"required\":[\"kind\",\"name\"]}"), cmd_save_as_preset },
    { "get_preset", "预设库", API_READ, "查看某个预设的完整参数 (修改前先读取)。user=true 表示用户自己的预设，可以修改和删除。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"templates\",\"backgrounds\",\"effects\",\"motions\",\"textstyles\",\"decor\"]},\"id\":{\"type\":\"string\"}},\"required\":[\"category\",\"id\"]}"), cmd_get_preset },
    { "delete_preset", "预设库", API_DANGER, "删除用户自己的预设或模板 (内置内容不能删除)。", S("{\"type\":\"object\",\"properties\":{\"category\":{\"type\":\"string\",\"enum\":[\"templates\",\"backgrounds\",\"effects\",\"motions\",\"textstyles\"]},\"id\":{\"type\":\"string\"}},\"required\":[\"category\",\"id\"]}"), cmd_delete_preset },
    { "bake_background", "预设库", API_MEDIA, "把某个区域当前的画面 (背景 + 图层，可用 include_layers=false 只取背景) 烘焙成一张静态背景图片，保存到预设库「背景」。可用 apply_to 立即设为若干区域的背景；remove_layers=true 时同时移除该区域原来的图层 (它们已经画进图片)。适合：用多个形状、渐变、文字、装饰、特效组合设计出静态背景。", S("{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\"]},\"name\":{\"type\":\"string\"},\"include_layers\":{\"type\":\"boolean\"},\"remove_layers\":{\"type\":\"boolean\"},\"apply_to\":{\"type\":\"array\",\"items\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\"]}}},\"required\":[\"wall\",\"name\"]}"), cmd_bake_background },
    { "generate_background", "预设库", API_MEDIA, "用程序化特效生成一张静态背景图片 (定格在 time 秒的画面)，保存到预设库「背景」，可用 apply_to 立即应用。例如 smoke 云雾、rays 光束、flow_gradient 渐变、waves 丝带、starfield 星空、hexgrid 蜂巢。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"effect\":{\"type\":\"string\",\"enum\":[\"flow_gradient\",\"particles\",\"light_sweep\",\"aurora\",\"dot_grid\",\"starfield\",\"plexus\",\"waves\",\"smoke\",\"rays\",\"grid\",\"ripple\",\"hexgrid\",\"confetti\",\"datastream\"]},\"fx\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"[速度, 密度, 大小, 强度] 0~3\"},\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"4 个颜色：3 个主色 + 底色\"},\"time\":{\"type\":\"number\"},\"width\":{\"type\":\"integer\"},\"height\":{\"type\":\"integer\"},\"apply_to\":{\"type\":\"array\",\"items\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\"]}}},\"required\":[\"name\",\"effect\"]}"), cmd_generate_background },
    { "delete_template", "预设库", API_DANGER, "删除用户保存的模板 (内置模板不能删除)。", S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"), cmd_delete_template },
};

void api_register_lib(void) {
    api_register(k_lib, (int)UW_ARRAY_COUNT(k_lib));
    api_register(k_lib2, (int)UW_ARRAY_COUNT(k_lib2));
}
