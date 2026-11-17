/* Source-level editing for the assistant and scripts: the code of effects (HLSL) and the JSON source of templates. */
#include "api.h"
#include "../app/editor.h"
#include "../app/library.h"
#include "../compose/fxcode.h"
#include "../compose/animcode.h"
#include "../compose/plugins.h"
#include "shader_sources.h"     /* generated: every file of shaders/ as text */
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../project/template.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)
#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)

/* wall background or effect layer named by the arguments */
static bool fx_target(ApiCall *c, UwWallBg **bg, UwLayer **layer, bool required) {
    *bg = NULL;
    *layer = NULL;
    const char *lid = api_str(c, "layer"), *wall = api_str(c, "wall");
    if (lid && lid[0]) {
        UwLayer *l = project_find_layer(E->proj, lid, NULL, NULL);
        if (!l) return api_fail(c, "找不到图层 %s（list_layers 查看）", lid);
        if (l->type != UW_LAYER_EFFECT) return api_fail(c, "图层 %s 不是动效图层（add_effect_layer 添加）", lid);
        *layer = l;
        return true;
    }
    if (wall && wall[0]) {
        int w = refl_enum_parse(ENUM_WALL, UW_REGION_COUNT, wall);
        if (w < 0) return api_fail(c, "wall 需要 left / center / right / bar_left / bar_right");
        *bg = &E->proj->walls[project_region_source(E->proj, (UwWallId)w)].bg;
        return true;
    }
    if (required) return api_fail(c, "需要 wall（改这面墙 / 区域的背景动效）或 layer（动效图层 ID）");
    return true;
}

static bool cmd_get_effect_source(ApiCall *c) {
    UwWallBg *bg;
    UwLayer *layer;
    if (!fx_target(c, &bg, &layer, false)) return false;
    const char *name = api_str(c, "effect");
    int fx = -1;
    const char *custom = NULL;
    if (name && name[0]) {
        fx = refl_enum_parse(ENUM_EFFECT, UW_FX_COUNT, name);
        if (fx < 0) return api_fail(c, "没有名为 %s 的内置动效（get_catalog 查看）", name);
    } else if (bg) { custom = bg->fx_code; fx = bg->effect; }
    else if (layer) { custom = layer->fx_code; fx = layer->effect; }
    if (custom) {
        OUT_STR("code", custom);
        OUT_STR("kind", "custom");
        const char *e = fxcode_error(custom);
        if (e && e[0]) OUT_STR("compile_error", e);
    } else if (fx >= 0) {
        char *s = fxcode_builtin_source(fx);
        if (s) { OUT_STR("code", s); OUT_STR("kind", "builtin"); OUT_STR("effect", ENUM_EFFECT[fx]); }
        else OUT_STR("note", "这个内置动效（ambient 氛围光）不是着色器，没有可改的源码。");
        uw_free(s);
    }
    if (custom || (fx >= 0 && fx != UW_FX_AMBIENT)) {
        /* the complete shader around the code: every declaration and helper (palette, fbm, ...), the variables
           (base, inten, density, size, time, px, q ...) and main - it compiles on its own and can be given back as it is */
        char *full = fxcode_full_source_kind(FXK_EFFECT, custom, UW_MAX(fx, 0));
        if (full) { OUT_STR("full_source", full); uw_free(full); }
        OUT_STR("source_note", "code 是可编辑的部分（main 里的一段语句）；full_source 是包含全部声明、辅助函数和变量定义的完整着色器，"
                               "两种形式都可以修改后交给 set_effect_code（带 main 的完整着色器会原样编译）。");
    } else if (fx < 0) {
        yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
        for (int i = 0; i < UW_FX_COUNT; i++) if (i != UW_FX_AMBIENT) yyjson_mut_arr_add_str(c->doc, arr, ENUM_EFFECT[i]);
        OUT_VAL("builtin_effects", arr);
    }
    OUT_STR("guide", fxcode_guide());
    return true;
}

static bool cmd_set_effect_code(ApiCall *c) {
    UwWallBg *bg;
    UwLayer *layer;
    const char *code = api_str(c, "code");
    if (!code) return api_fail(c, "缺少 code（HLSL 源码；空字符串 = 用回内置动效）");
    bool check_only = api_bool(c, "check_only", false);
    if (!fx_target(c, &bg, &layer, !check_only)) return false;
    if (code[0]) {
        char err[700];
        if (!fxcode_check(code, err, sizeof err)) return api_fail(c, "代码无法编译，没有应用。请按行号修改后重试：\n%s", err);
    }
    if (check_only || (!bg && !layer)) { OUT_STR("status", "代码可以编译（check_only，没有应用）"); return true; }
    const char *in = refl_intern(code);
    if (bg) {
        bg->fx_code = in;
        if (in && bg->type != UW_BG_EFFECT) { if (bg->type != UW_BG_VIDEO_BLUR) bg->custom_type = bg->type; bg->type = UW_BG_EFFECT; }
    } else layer->fx_code = in;
    editor_changed(false);
    OUT_STR("status", in ? "已应用自定义动效。速度 / 密度 / 大小 / 强度 (fx) 和配色 (fx_colors) 仍然可以用 set_wall_background / update_layer 调整；用 look_at 看实际效果。"
                         : "已清除自定义代码，恢复内置动效。");
    return true;
}

/* ---- templates as source ----------------------------------------------------------------------------------- */
static bool cmd_get_template_source(ApiCall *c) {
    const char *name = api_str(c, "name");
    UwTemplateInfo ti;
    if (!name || !template_find(name, &ti)) return api_fail(c, "找不到模板 %s（list_library category=templates 查看）", name ? name : "");
    void *data = NULL;
    size_t len = 0;
    if (!uw_read_file(ti.path, &data, &len)) return api_fail(c, "读取模板文件失败");
    yyjson_doc *d = yyjson_read((char *)data, len, YYJSON_READ_ALLOW_INVALID_UNICODE);
    uw_free(data);
    if (!d) return api_fail(c, "模板文件不是合法的 JSON");
    yyjson_mut_val *src = yyjson_val_mut_copy(c->doc, yyjson_doc_get_root(d));
    yyjson_doc_free(d);
    /* embedded pictures are base64: not useful as text, and kept automatically when the source is saved back */
    yyjson_mut_val *emb = yyjson_mut_obj_get(src, "embedded");
    if (yyjson_mut_is_obj(emb)) {
        size_t i, m;
        yyjson_mut_val *k, *v;
        yyjson_mut_obj_foreach(emb, i, m, k, v) {
            char note[80];
            snprintf(note, sizeof note, "(内嵌图片，约 %d KB；保存时自动保留)", (int)(yyjson_mut_get_len(v) * 3 / 4 / 1024));
            yyjson_mut_obj_put(emb, k, yyjson_mut_strcpy(c->doc, note));
        }
    }
    if (api_bool(c, "include_code", false)) {
        /* the complete shader of every effect the template uses (built-in effects included), by region */
        yyjson_mut_val *eff = yyjson_mut_obj(c->doc);
        yyjson_mut_val *regs = yyjson_mut_obj_get(src, "regions"), *rk, *rv;
        size_t ri, rn;
        yyjson_mut_obj_foreach(regs, ri, rn, rk, rv) {
            yyjson_mut_val *bg = yyjson_mut_obj_get(rv, "bg");
            const char *code = yyjson_mut_get_str(yyjson_mut_obj_get(bg, "fx_code"));
            const char *en = yyjson_mut_get_str(yyjson_mut_obj_get(bg, "effect"));
            int fx = en ? refl_enum_parse(ENUM_EFFECT, UW_FX_COUNT, en) : -1;
            const char *ty = yyjson_mut_get_str(yyjson_mut_obj_get(bg, "type"));
            if (code || (fx >= 0 && fx != UW_FX_AMBIENT && ty && !strcmp(ty, "effect"))) {
                char *full = fxcode_full_source_kind(FXK_EFFECT, code, UW_MAX(fx, 0));
                if (full) { { char kb[80]; snprintf(kb, sizeof kb, "%s.bg", yyjson_mut_get_str(rk)); yyjson_mut_obj_put(eff, yyjson_mut_strcpy(c->doc, kb), yyjson_mut_strcpy(c->doc, full)); } uw_free(full); }
            }
            yyjson_mut_val *ls = yyjson_mut_obj_get(rv, "layers"), *lv;
            size_t li, ln;
            yyjson_mut_arr_foreach(ls, li, ln, lv) {
                const char *lt = yyjson_mut_get_str(yyjson_mut_obj_get(lv, "type"));
                if (!lt || strcmp(lt, "effect")) continue;
                code = yyjson_mut_get_str(yyjson_mut_obj_get(lv, "fx_code"));
                en = yyjson_mut_get_str(yyjson_mut_obj_get(lv, "effect"));
                fx = en ? refl_enum_parse(ENUM_EFFECT, UW_FX_COUNT, en) : -1;
                if (!code && (fx < 0 || fx == UW_FX_AMBIENT)) continue;
                char *full = fxcode_full_source_kind(FXK_EFFECT, code, UW_MAX(fx, 0));
                if (full) { { char kb[80]; snprintf(kb, sizeof kb, "%s.layers[%d]", yyjson_mut_get_str(rk), (int)li); yyjson_mut_obj_put(eff, yyjson_mut_strcpy(c->doc, kb), yyjson_mut_strcpy(c->doc, full)); } uw_free(full); }
            }
        }
        OUT_VAL("effect_sources", eff);
    }
    OUT_VAL("source", src);
    OUT_STR("id", ti.id);
    yyjson_mut_obj_add_bool(c->doc, c->out, "builtin", !ti.user);
    OUT_STR("note", "模板源码说明：regions 的键是 left / right / bar_left / bar_right / center；每个区域有 ref [设计时的宽, 高]（套用到别的场地时按它等比适配）、"
                    "bg（背景，字段同 set_wall_background，可带 fx_code 自定义动效源码）、layers（图层数组，字段同 update_layer 的 patch；x / y 是图层中心在区域内的像素坐标；"
                    "role = title / subtitle / logo / slogan 等，用户改过的文字按 role 保留）。asset 用 lib:backgrounds/文件名 或 lib:decor/文件名 引用预设库图片，"
                    "emb:键 引用 embedded 里的内嵌图片。改好后用 save_template_source 保存为用户模板（内置模板不会被覆盖），再 apply_template 套用查看效果。");
    return true;
}

static bool cmd_save_template_source(ApiCall *c) {
    const char *name = api_str(c, "name");
    yyjson_val *src = api_val(c, "source");
    if (!name || !name[0]) return api_fail(c, "缺少 name（新模板的名称）");
    if (!src) return api_fail(c, "缺少 source（模板源码，对象或 JSON 字符串）");
    char *js = NULL;
    const char *text;
    size_t len;
    if (yyjson_is_str(src)) { text = yyjson_get_str(src); len = yyjson_get_len(src); }
    else if (yyjson_is_obj(src)) { js = yyjson_val_write(src, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len); text = js; }
    else return api_fail(c, "source 需要是对象或 JSON 字符串");
    /* custom effect code inside the template has to compile */
    char err[800] = "";
    bool ok = true;
    if (yyjson_is_obj(src)) {
        yyjson_val *regs = yyjson_obj_get(src, "regions"), *k, *rv;
        size_t i, m;
        yyjson_obj_foreach(regs, i, m, k, rv) {
            const char *code = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(rv, "bg"), "fx_code"));
            char e2[600];
            if (ok && code && code[0] && !fxcode_check(code, e2, sizeof e2)) { ok = false; snprintf(err, sizeof err, "%s 背景的 fx_code 无法编译：\n%s", yyjson_get_str(k), e2); }
            yyjson_val *ls = yyjson_obj_get(rv, "layers"), *lv;
            size_t li, ln;
            yyjson_arr_foreach(ls, li, ln, lv) {
                code = yyjson_get_str(yyjson_obj_get(lv, "fx_code"));
                if (ok && code && code[0] && !fxcode_check(code, e2, sizeof e2)) { ok = false; snprintf(err, sizeof err, "%s 第 %d 个图层的 fx_code 无法编译：\n%s", yyjson_get_str(k), (int)li + 1, e2); }
            }
        }
    }
    char path[260] = "";
    UwTemplateInfo base;
    const char *bn = api_str(c, "based_on");
    bool have_base = bn && bn[0] && template_find(bn, &base);
    if (ok) ok = template_write_source(name, text, len, have_base ? base.path : NULL, path, sizeof path, err, sizeof err);
    free(js);
    if (!ok) return api_fail(c, "%s", err);
    library_reload_templates();
    OUT_STR("path", path);
    OUT_STR("name", name);
    OUT_STR("next", "已保存为用户模板。用 apply_template {name} 套用，再用 look_at / review_design 看效果。");
    return true;
}

/* ---- layer animation code ------------------------------------------------------------------------------------ */
static bool cmd_get_animation_source(ApiCall *c) {
    const char *id = api_str(c, "layer");
    if (!id) id = api_str(c, "id");
    if (id) {
        UwLayer *l = project_find_layer(E->proj, id, NULL, NULL);
        if (!l) return api_fail(c, "找不到图层 %s（list_layers 查看）", id);
        if (l->anim_code) {
            OUT_STR("code", l->anim_code);
            const char *e = animcode_error(l->anim_code);
            if (e && e[0]) OUT_STR("runtime_error", e);
        } else OUT_STR("note", "这个图层还没有自定义动画代码。");
    }
    {   /* the complete chunk: the prelude functions (clamp, ease, bounce, noise ...) and the wrapper; runnable as it is */
        const UwLayer *fl = id ? project_find_layer(E->proj, id, NULL, NULL) : NULL;
        char *full = animcode_full_source(fl && fl->anim_code ? fl->anim_code : "-- 你的代码\n");
        OUT_STR("full_source", full);
        uw_free(full);
    }
    OUT_STR("guide", animcode_guide());
    return true;
}

static bool cmd_set_animation_code(ApiCall *c) {
    const char *id = api_str(c, "layer"), *code = api_str(c, "code");
    if (!id) id = api_str(c, "id");
    if (!code) return api_fail(c, "缺少 code（Lua 源码；空字符串 = 去掉自定义动画）");
    if (code[0]) {
        char err[400];
        if (!animcode_check(code, err, sizeof err)) return api_fail(c, "动画代码有错误，没有应用。请修改后重试：\n%s", err);
    }
    if (api_bool(c, "check_only", false)) { OUT_STR("status", "代码可以运行（check_only，没有应用）"); return true; }
    if (!id) return api_fail(c, "缺少 layer（图层 ID）");
    UwLayer *l = project_find_layer(E->proj, id, NULL, NULL);
    if (!l) return api_fail(c, "找不到图层 %s（list_layers 查看）", id);
    l->anim_code = refl_intern(code);
    editor_changed(false);
    OUT_STR("status", l->anim_code ? "已应用。它在图层的内置动画（关键帧、入场、循环）之后运行；用 look_at 在两三个不同的 time 看一下位置是否合适。" : "已去掉自定义动画。");
    return true;
}

/* ---- raw source ------------------------------------------------------------------------------------------------ */
static bool cmd_get_source(ApiCall *c) {
    UwProject *p = E->proj;
    const char *t = api_str(c, "target"), *id = api_str(c, "id");
    if (!t) return api_fail(c, "缺少 target：layer / region / clip / canvas / project");
    if (!strcmp(t, "layer")) {
        UwLayer *l = id ? project_find_layer(p, id, NULL, NULL) : NULL;
        if (!l) return api_fail(c, "需要 id（图层 ID，list_layers 查看）");
        OUT_VAL("source", layer_to_json(c->doc, l));
        return true;
    }
    if (!strcmp(t, "shader")) {
        /* the program's own shaders, read only: how the canvas, the video, the blur, the fill, the layers are drawn */
        yyjson_mut_val *names = yyjson_mut_arr(c->doc);
        for (size_t i = 0; i < UW_ARRAY_COUNT(k_shader_sources); i++) {
            if (id && !strcmp(id, k_shader_sources[i].name)) {
                OUT_STR("name", k_shader_sources[i].name);
                OUT_STR("source", (const char *)k_shader_sources[i].src);
                OUT_STR("note", "程序内置的着色器源码（只读，随程序编译）。能改的部分：动效（set_effect_code）、全屏过渡（set_transition）、"
                                "插件（set_plugin_code / create_plugin，作用于整张画面）都可以拿这里的写法做参考。");
                return true;
            }
            yyjson_mut_arr_add_str(c->doc, names, k_shader_sources[i].name);
        }
        if (id) return api_fail(c, "没有着色器 %s", id);
        OUT_VAL("shaders", names);
        OUT_STR("note", "给 id = 文件名读取源码，例如 fill_ps.hlsl（中墙模糊填充）、yuv_ps.hlsl（视频）、fx_ps.hlsl（全部内置动效）、xfade_ps.hlsl（全屏过渡）、warp_ps.hlsl（畸变矫正）。");
        return true;
    }
    if (!strcmp(t, "plugin")) {
        UwPlugin *pl = NULL;
        for (size_t i = 0; id && i < uw_vec_len(p->plugins); i++) if (!strcmp(p->plugins[i].id, id) || !strcmp(p->plugins[i].kind, id)) pl = &p->plugins[i];
        if (!pl) return api_fail(c, "需要 id（项目里的插件 ID，list_plugins 查看）");
        OUT_VAL("source", plugin_to_json(c->doc, pl, true));
        char *full = plugins_full_source(pl, NULL);
        if (full) { OUT_STR("full_source", full); uw_free(full); }
        return true;
    }
    yyjson_mut_val *all = project_to_json_val(c->doc, p);
    if (!strcmp(t, "project")) { OUT_VAL("source", all); return true; }
    if (!strcmp(t, "canvas")) { OUT_VAL("source", yyjson_mut_obj_get(all, "canvas")); return true; }
    if (!strcmp(t, "region") || !strcmp(t, "wall")) {
        int w = refl_enum_parse(ENUM_WALL, UW_REGION_COUNT, id);
        if (w < 0) return api_fail(c, "region 需要 id = left / center / right / bar_left / bar_right");
        OUT_VAL("source", yyjson_mut_obj_get(yyjson_mut_obj_get(all, "walls"), ENUM_WALL[w]));
        return true;
    }
    if (!strcmp(t, "clip")) {
        int idx = -1;
        UwClip *cl = id ? project_find_clip(p, id, &idx) : NULL;
        if (!cl && api_has(c, "index")) { idx = (int)api_num(c, "index", -1); cl = idx >= 0 && (size_t)idx < uw_vec_len(p->clips) ? &p->clips[idx] : NULL; }
        if (!cl) return api_fail(c, "需要 id（片段 ID）或 index（片段序号，从 0 开始）");
        OUT_VAL("source", clip_to_json(c->doc, cl));
        return true;
    }
    return api_fail(c, "target 需要 layer / region / clip / canvas / project / plugin / shader");
}

static bool cmd_set_source(ApiCall *c) {
    UwProject *p = E->proj;
    const char *t = api_str(c, "target"), *id = api_str(c, "id");
    yyjson_val *src = api_val(c, "source");
    if (!t || !yyjson_is_obj(src)) return api_fail(c, "需要 target 和 source（对象：get_source 返回的 source，修改后原样传回）");
    char err[400] = "";
    if (!strcmp(t, "layer")) {
        UwWallId w;
        int li;
        UwLayer *l = id ? project_find_layer(p, id, &w, &li) : NULL;
        if (!l) return api_fail(c, "需要 id（图层 ID，list_layers 查看）");
        const char *ty = yyjson_get_str(yyjson_obj_get(src, "type"));
        int ti = ty ? refl_enum_parse(ENUM_LAYER_TYPE, UW_LAYER_TYPE_COUNT, ty) : (int)l->type;
        if (ti < 0) return api_fail(c, "type 需要 image / text / video / effect / shape / script");
        UwLayer nl;
        project_defaults_layer(&nl, (UwLayerType)ti);
        if (!layer_from_json(&nl, src, err, sizeof err)) { project_layer_free(&nl); return api_fail(c, "%s", err); }
        if (nl.anim_code && !animcode_check(nl.anim_code, err, sizeof err)) { project_layer_free(&nl); return api_fail(c, "anim_code 有错误：%s", err); }
        if (nl.fx_code && !fxcode_check(nl.fx_code, err, sizeof err)) { project_layer_free(&nl); return api_fail(c, "fx_code 无法编译：%s", err); }
        snprintf(nl.id, UW_ID_LEN, "%s", l->id);                 /* the layer keeps its identity */
        editor_commit();
        project_layer_free(l);
        *l = nl;
        editor_changed(true);
        editor_commit();
        OUT_VAL("source", layer_to_json(c->doc, l));
        return true;
    }
    if (!strcmp(t, "region") || !strcmp(t, "wall")) {
        int w = refl_enum_parse(ENUM_WALL, UW_REGION_COUNT, id);
        if (w < 0) return api_fail(c, "region 需要 id = left / center / right / bar_left / bar_right");
        const char *code = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(src, "bg"), "fx_code"));
        if (code && code[0] && !fxcode_check(code, err, sizeof err)) return api_fail(c, "背景的 fx_code 无法编译：%s", err);
        editor_commit();
        if (!project_wall_replace(p, (UwWallId)w, src, err, sizeof err)) return api_fail(c, "%s", err);
        editor_changed(true);
        editor_commit();
        yyjson_mut_obj_add_int(c->doc, c->out, "layer_count", (i64)uw_vec_len(p->walls[w].layers));
        return true;
    }
    if (!strcmp(t, "project")) {
        char *js = yyjson_val_write(src, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
        UwProject *np = js ? project_from_json(js, strlen(js), err, sizeof err) : NULL;
        free(js);
        if (!np) return api_fail(c, "项目源码无法载入：%s", err[0] ? err : "不是合法的项目");
        /* media stays what it is: the new description must not invent assets */
        for (size_t i = 0; i < uw_vec_len(np->assets); i++)
            if (!project_find_asset(p, np->assets[i].id)) { project_free(np); return api_fail(c, "source 里出现了项目中没有的素材 %s：素材只能通过导入添加，assets 请保持原样", np->assets[i].id); }
        editor_commit();
        /* files and blobs of the assets come from the open project (the description alone does not carry them) */
        for (size_t i = 0; i < uw_vec_len(np->assets); i++) {
            UwAsset *na = &np->assets[i];
            const UwAsset *oa = project_find_asset(p, na->id);
            uw_free(na->blob);
            na->blob = oa->blob ? uw_strdup(oa->blob) : NULL;
            uw_free(na->src_path);
            na->src_path = oa->src_path ? uw_strdup(oa->src_path) : NULL;
            na->size = oa->size;
            na->crc = oa->crc;
        }
        editor_replace_project(np, true);
        editor_changed(true);
        editor_commit();
        OUT_STR("status", "已用新的项目源码替换（可撤销）。用 get_project_overview / look_at 确认结果。");
        return true;
    }
    return api_fail(c, "set_source 的 target 需要 layer / region / project（clip 用 update_clip，canvas 用 set_wall_split / set_video_frame / set_project_settings）");
}

static const ApiCmd k_cmds[] = {
    { "get_effect_source", "源码", API_READ,
      "读取动效的源码 (HLSL)：effect 给内置动效的名字（plexus、dot_grid、aurora…）取它的源码作为改写的起点；或 wall / layer 取那面墙背景 / 那个动效图层当前使用的代码"
      "（自定义的或内置的）。code 是可编辑的语句，full_source 是完整、可单独编译的着色器（全部声明、palette 等辅助函数、base / inten 等变量和 main）。结果里的 guide 说明可用的变量、函数和规则。想要内置动效做不到的画面（新的图案、不同的运动方式、把两种动效合在一起）时，先读源码，改写后用 set_effect_code 应用。",
      "{\"type\":\"object\",\"properties\":{\"effect\":{\"type\":\"string\",\"description\":\"内置动效名\"},"
      "\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},\"layer\":{\"type\":\"string\",\"description\":\"动效图层 ID\"}}}",
      cmd_get_effect_source, NULL },
    { "set_effect_code", "源码", 0,
      "给一面墙 / 区域的背景 (wall) 或一个动效图层 (layer) 设置自定义动效源码 (HLSL，写法见 get_effect_source 的 guide)。程序先编译：有错误时不应用，并返回带行号的错误信息，"
      "改正后重试；编译通过才生效（背景会切换为动效类型）。code 为空字符串 = 清除自定义代码，用回内置动效。check_only=true 只检查能否编译。可撤销。",
      "{\"type\":\"object\",\"properties\":{\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},"
      "\"layer\":{\"type\":\"string\"},\"code\":{\"type\":\"string\"},\"check_only\":{\"type\":\"boolean\"}},\"required\":[\"code\"]}",
      cmd_set_effect_code, NULL },
    { "get_template_source", "源码", API_READ,
      "读取一个模板（内置或用户的）的完整源码 (JSON)：每个区域的背景、图层、动画、文字样式、配色。用于在现有模板的基础上精确修改，或学习内置模板的做法。"
      "include_code=true 时另外返回 effect_sources：模板用到的每个动效（内置的也包括）的完整着色器源码，按「区域.bg」「区域.layers[序号]」列出。",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"模板名称或 id\"},\"include_code\":{\"type\":\"boolean\"}},\"required\":[\"name\"]}",
      cmd_get_template_source, NULL },
    { "save_template_source", "源码", 0,
      "把模板源码 (get_template_source 的 source，修改后) 保存为用户模板。name 是新模板的名称（与已有的用户模板同名时覆盖；内置模板不会被改动）；"
      "based_on 填源码来自哪个模板，它内嵌的图片会自动带过来。源码里的自定义动效 (fx_code) 会先检查能否编译。保存后用 apply_template 套用。",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"source\":{\"type\":\"object\"},\"based_on\":{\"type\":\"string\"}},\"required\":[\"name\",\"source\"]}",
      cmd_save_template_source, NULL },
};

static const ApiCmd k_cmds2[] = {
    { "get_animation_source", "源码", API_READ,
      "读取图层的自定义动画代码 (Lua) 和写法说明。自定义动画每帧运行一次，直接修改 x / y / scale / rotation / opacity，能做出内置入场 / 循环动画做不到的运动（绕圈、弹跳、抖动、按公式运动、错开节奏的呼吸）。",
      "{\"type\":\"object\",\"properties\":{\"layer\":{\"type\":\"string\",\"description\":\"图层 ID；不给时只返回写法说明\"}}}",
      cmd_get_animation_source, NULL },
    { "set_animation_code", "源码", 0,
      "给图层设置自定义动画代码 (Lua，写法见 get_animation_source 的 guide)。程序先检查并试运行，有错误时不应用并返回带行号的错误。code 为空字符串 = 去掉。check_only=true 只检查。可撤销。",
      "{\"type\":\"object\",\"properties\":{\"layer\":{\"type\":\"string\"},\"code\":{\"type\":\"string\"},\"check_only\":{\"type\":\"boolean\"}},\"required\":[\"code\"]}",
      cmd_set_animation_code, NULL },
    { "get_source", "源码", API_READ,
      "读取项目里一个对象的完整源码 (JSON)：target = layer（id 图层 ID：全部属性、文字样式、关键帧、图片编辑 adjust、动画代码 anim_code、动效代码 fx_code）/ "
      "region（id = left / center / right / bar_left / bar_right：背景和全部图层）/ clip（id 或 index）/ canvas（画布、分区、画面框、真实转角、畸变矫正）/ project（整个项目）/ "
      "plugin（id：插件定义、参数和完整着色器）/ shader（程序内置着色器的源码，只读；不给 id 列出文件名）。"
      "需要一次改很多属性、整体调整一面墙的版式、或者普通命令没有覆盖到的细节时，读出来修改，再用 set_source 写回。",
      "{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"enum\":[\"layer\",\"region\",\"clip\",\"canvas\",\"project\",\"plugin\",\"shader\"]},\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"}},\"required\":[\"target\"]}",
      cmd_get_source, NULL },
    { "set_source", "源码", API_MEDIA,
      "把修改后的源码写回：target = layer（整体替换这个图层，ID 不变；source 里没写的属性回到默认值）/ region（替换这面墙 / 区域的背景和全部图层；图层缺少 id 或 id 重复时自动分配新的）/ "
      "project（替换整个项目的描述；assets 必须保持原样，素材只能通过导入添加）。写入前会检查：字段类型、枚举值、动效 / 动画代码能否编译。可撤销。"
      "能用 update_layer、set_wall_background 等普通命令完成的修改仍然优先用它们；set_source 用于大改和它们做不到的事。",
      "{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"enum\":[\"layer\",\"region\",\"project\"]},\"id\":{\"type\":\"string\"},\"source\":{\"type\":\"object\"}},\"required\":[\"target\",\"source\"]}",
      cmd_set_source, NULL },
};

void api_register_source(void) {
    api_register(k_cmds2, (int)UW_ARRAY_COUNT(k_cmds2)); api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds)); }
