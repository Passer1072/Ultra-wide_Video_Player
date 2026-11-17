/* Interactive content: scripts (Lua) for components and director scripts - read, write, edit, test, look up the API. */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../interact/interact.h"

#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)
#define OUT_INT(k, v) yyjson_mut_obj_add_int(c->doc, c->out, k, (i64)(v))
#define OUT_BOOL(k, v) yyjson_mut_obj_add_bool(c->doc, c->out, k, v)
#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)

static UwAsset *arg_script(ApiCall *c, const char *key) {
    const char *s = api_str(c, key);
    if (!s || !s[0]) { api_fail(c, "缺少 %s（脚本 ID 或文件名，见 list_scripts）", key); return NULL; }
    UwAsset *a = project_find_script(E->proj, s);
    if (!a) {
        /* "名字" without ".lua" */
        char nm[96];
        snprintf(nm, sizeof nm, "%s.lua", s);
        a = project_find_script(E->proj, nm);
    }
    if (!a) api_fail(c, "没有脚本「%s」（用 list_scripts 查看）", s);
    return a;
}

static yyjson_mut_val *params_json(yyjson_mut_doc *d, const ScriptInfo *si) {
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (size_t i = 0; si && i < uw_vec_len(si->params); i++) {
        const ScriptParam *p = &si->params[i];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "name", p->name);
        yyjson_mut_obj_add_strcpy(d, o, "type", p->type);
        if (p->label[0]) yyjson_mut_obj_add_strcpy(d, o, "label", p->label);
        yyjson_doc *dv = yyjson_read(p->def_json, strlen(p->def_json), 0);
        if (dv) { yyjson_mut_obj_add_val(d, o, "default", yyjson_val_mut_copy(d, yyjson_doc_get_root(dv))); yyjson_doc_free(dv); }
        if (p->max > p->min) { yyjson_mut_obj_add_real(d, o, "min", p->min); yyjson_mut_obj_add_real(d, o, "max", p->max); }
        if (p->options[0]) yyjson_mut_obj_add_strcpy(d, o, "options", p->options);
        yyjson_mut_arr_append(arr, o);
    }
    return arr;
}

/* compile check of a script: {ok, error, error_line, kind, title, params} */
static void check_json(ApiCall *c, const UwAsset *a, yyjson_mut_val *o) {
    ScriptInfo si;
    interact_probe(a->code ? a->code : "", a->name, &si);
    yyjson_mut_obj_add_bool(c->doc, o, "check_ok", si.ok);
    if (!si.ok) {
        yyjson_mut_obj_add_strcpy(c->doc, o, "error", si.error);
        if (si.error_line) yyjson_mut_obj_add_int(c->doc, o, "error_line", si.error_line);
    }
    yyjson_mut_obj_add_strcpy(c->doc, o, "kind", si.kind);
    if (si.title[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "title", si.title);
    if (si.description[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "description", si.description);
    yyjson_mut_obj_add_val(c->doc, o, "params", params_json(c->doc, &si));
    script_info_free(&si);
}

static int count_lines(const char *s) {
    int n = 1;
    for (; s && *s; s++) if (*s == '\n') n++;
    return n;
}

static bool cmd_list_scripts(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        const UwAsset *a = &p->assets[i];
        if (a->type != UW_ASSET_SCRIPT) continue;
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", a->id);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", a->name ? a->name : "");
        yyjson_mut_obj_add_int(c->doc, o, "lines", count_lines(a->code));
        check_json(c, a, o);
        yyjson_mut_val *uses = yyjson_mut_arr(c->doc);
        for (int w = 0; w < UW_REGION_COUNT; w++)
            for (size_t k = 0; k < uw_vec_len(p->walls[w].layers); k++) {
                const UwLayer *l = &p->walls[w].layers[k];
                if (l->type != UW_LAYER_SCRIPT || strcmp(l->asset, a->id)) continue;
                yyjson_mut_val *u = yyjson_mut_obj(c->doc);
                yyjson_mut_obj_add_strcpy(c->doc, u, "layer", l->id);
                yyjson_mut_obj_add_str(c->doc, u, "wall", ENUM_WALL[w]);
                if (l->params && strcmp(l->params, "{}")) {
                    yyjson_doc *pd = yyjson_read(l->params, strlen(l->params), 0);
                    if (pd) { yyjson_mut_obj_add_val(c->doc, u, "params", yyjson_val_mut_copy(c->doc, yyjson_doc_get_root(pd))); yyjson_doc_free(pd); }
                }
                yyjson_mut_arr_append(uses, u);
            }
        yyjson_mut_obj_add_val(c->doc, o, "used_by_layers", uses);
        for (size_t k = 0; k < uw_vec_len(p->scripts); k++)
            if (!strcmp(p->scripts[k].asset, a->id)) yyjson_mut_obj_add_bool(c->doc, o, "director_enabled", p->scripts[k].enabled);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("scripts", arr);
    OUT_INT("count", yyjson_mut_arr_size(arr));
    if (!yyjson_mut_arr_size(arr)) OUT_STR("hint", "项目里还没有脚本。可用 list_components 查看内置组件并 add_component，或 write_script 新写一个。");
    return true;
}

static bool cmd_read_script(ApiCall *c) {
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    OUT_STR("id", a->id);
    OUT_STR("name", a->name ? a->name : "");
    const char *code = a->code ? a->code : "";
    if (api_bool(c, "line_numbers", false)) {
        UwStr s = { 0 };
        int line = 1;
        const char *p = code;
        while (*p) {
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            uw_str_appendf(&s, "%4d| ", line++);
            uw_str_appendn(&s, p, n);
            uw_str_append(&s, "\n");
            p = e ? e + 1 : p + n;
        }
        OUT_STR("code", s.ptr ? s.ptr : "");
        uw_str_free(&s);
    } else {
        OUT_STR("code", code);
    }
    OUT_INT("lines", count_lines(code));
    check_json(c, a, c->out);
    return true;
}

static bool code_ok_size(ApiCall *c, const char *code) {
    if (strlen(code) > UW_SCRIPT_MAX_BYTES) return api_fail(c, "脚本超过 %d KB，请拆分成多个脚本（用 require 加载）", UW_SCRIPT_MAX_BYTES / 1024);
    return true;
}

/* unique "name.lua" */
static void script_name(const char *want, char *out, size_t n, const char *except_id) {
    char base[64];
    snprintf(base, sizeof base, "%s", want && want[0] ? want : "script");
    size_t bl = strlen(base);
    if (bl > 4 && !_stricmp(base + bl - 4, ".lua")) base[bl - 4] = 0;
    for (char *q = base; *q; q++) if (strchr("\\/:*?\"<>|", *q)) *q = '_';
    snprintf(out, n, "%s.lua", base);
    for (int k = 2; k < 1000; k++) {
        const UwAsset *o = project_find_script(E->proj, out);
        if (!o || (except_id && !strcmp(o->id, except_id))) break;
        snprintf(out, n, "%s_%d.lua", base, k);
    }
}

static void after_write(ApiCall *c, UwAsset *a) {
    OUT_STR("id", a->id);
    OUT_STR("name", a->name);
    OUT_INT("lines", count_lines(a->code));
    check_json(c, a, c->out);
    yyjson_mut_val *ok = yyjson_mut_obj_get(c->out, "check_ok");
    if (ok && !yyjson_mut_get_bool(ok))
        OUT_STR("next", "脚本已保存但有错误：用 edit_script 修正报错的那一行（或 write_script 重写），然后再 test_script。");
    else
        OUT_STR("next", "已保存。用 test_script 试运行（可注入触摸），没有错误后再告诉用户可以点「互动预览」试用。");
}

static bool cmd_write_script(ApiCall *c) {
    const char *code_in = api_str(c, "code");
    if (!code_in) return api_fail(c, "缺少 code（完整的 Lua 源码）");
    if (!code_ok_size(c, code_in)) return false;
    char *code = uw_strdup(code_in);
    UwAsset *a = NULL;
    const char *which = api_str(c, "script");
    if (which && which[0]) {
        a = project_find_script(E->proj, which);
        if (!a) { char nm[96]; snprintf(nm, sizeof nm, "%s.lua", which); a = project_find_script(E->proj, nm); }
    }
    bool created = false;
    if (!a) {
        const char *nm_in = api_str(c, "name") ? api_str(c, "name") : which;
        UwAsset n;
        memset(&n, 0, sizeof n);
        project_new_id(E->proj, "S", n.id);
        n.type = UW_ASSET_SCRIPT;
        char nm[64];
        script_name(nm_in && nm_in[0] ? nm_in : "script", nm, sizeof nm, NULL);
        n.name = uw_strdup(nm);
        n.code = code;
        n.size = (i64)strlen(code);
        uw_vec_push(E->proj->assets, n);
        a = &E->proj->assets[uw_vec_len(E->proj->assets) - 1];
        created = true;
    } else {
        uw_free(a->code);
        a->code = code;
        a->size = (i64)strlen(code);
        if (api_str(c, "name") && api_str(c, "name")[0]) {
            char nm[64];
            script_name(api_str(c, "name"), nm, sizeof nm, a->id);
            uw_free(a->name);
            a->name = uw_strdup(nm);
        }
    }
    editor_changed(false);
    OUT_BOOL("created", created);
    after_write(c, a);
    if (created) {
        const char *hint = "新脚本还没有用上：互动组件用 add_script_layer 放到区域里，总控脚本用 set_director_script 启用。";
        yyjson_mut_val *ok = yyjson_mut_obj_get(c->out, "check_ok");
        if (!ok || yyjson_mut_get_bool(ok)) OUT_STR("next", hint);
    }
    return true;
}

static bool cmd_edit_script(ApiCall *c) {
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    const char *find = api_str(c, "find"), *repl = api_str(c, "replace");
    if (!find || !find[0]) return api_fail(c, "缺少 find（要替换的原文，必须和脚本里的一模一样，包括缩进）");
    if (!repl) repl = "";
    const char *code = a->code ? a->code : "";
    int count = 0;
    for (const char *p = strstr(code, find); p; p = strstr(p + strlen(find), find)) count++;
    if (!count) return api_fail(c, "脚本里找不到 find 的原文（注意缩进和标点要完全一致；可用 read_script 查看当前内容）");
    bool all = api_bool(c, "all", false);
    if (count > 1 && !all) return api_fail(c, "find 的原文在脚本里出现了 %d 次：多带几行上下文让它唯一，或设 all=true 全部替换", count);
    UwStr s = { 0 };
    const char *p = code;
    int done = 0;
    for (const char *q = strstr(p, find); q && (all || done < 1); q = strstr(p, find)) {
        uw_str_appendn(&s, p, (size_t)(q - p));
        uw_str_append(&s, repl);
        p = q + strlen(find);
        done++;
    }
    uw_str_append(&s, p);
    if (!code_ok_size(c, s.ptr ? s.ptr : "")) { uw_str_free(&s); return false; }
    uw_free(a->code);
    a->code = uw_strdup(s.ptr ? s.ptr : "");
    a->size = (i64)strlen(a->code);
    uw_str_free(&s);
    editor_changed(false);
    OUT_INT("replaced", done);
    after_write(c, a);
    return true;
}

static bool cmd_delete_script(ApiCall *c) {
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", a->id);
    int removed = 0;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (int i = (int)uw_vec_len(E->proj->walls[w].layers) - 1; i >= 0; i--) {
            UwLayer *l = &E->proj->walls[w].layers[i];
            if (l->type == UW_LAYER_SCRIPT && !strcmp(l->asset, id)) { editor_delete_layer(l->id); removed++; }
        }
    editor_delete_asset(id);
    OUT_INT("layers_removed", removed);
    return true;
}

static bool set_params(ApiCall *c, char **params, const UwAsset *a) {
    yyjson_val *pv = api_val(c, "params");
    if (!pv) return true;
    if (!yyjson_is_obj(pv)) return api_fail(c, "params 需要是对象，例如 {\"color\":\"#FF8800\",\"radius\":400}");
    ScriptInfo si;
    interact_probe(a->code ? a->code : "", a->name, &si);
    yyjson_doc *old = *params && **params ? yyjson_read(*params, strlen(*params), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = old && yyjson_is_obj(yyjson_doc_get_root(old)) ? yyjson_val_mut_copy(d, yyjson_doc_get_root(old)) : yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_val *unknown = yyjson_mut_arr(c->doc);
    size_t i, n;
    yyjson_val *k, *v;
    yyjson_obj_foreach(pv, i, n, k, v) {
        const char *name = yyjson_get_str(k);
        bool known = false;
        for (size_t j = 0; j < uw_vec_len(si.params); j++) if (!strcmp(si.params[j].name, name)) known = true;
        if (!known) yyjson_mut_arr_add_strcpy(c->doc, unknown, name);
        yyjson_mut_obj_remove_key(o, name);
        if (!yyjson_is_null(v)) yyjson_mut_obj_add(o, yyjson_mut_strcpy(d, name), yyjson_val_mut_copy(d, v));
    }
    char *js = yyjson_mut_write(d, 0, NULL);
    uw_free(*params);
    *params = uw_strdup(js ? js : "{}");
    free(js);
    yyjson_mut_doc_free(d);
    if (old) yyjson_doc_free(old);
    if (yyjson_mut_arr_size(unknown)) {
        OUT_VAL("unknown_params", unknown);
        OUT_STR("warning", "有参数名没有在脚本的 uw.param 里声明，脚本读不到它们（P.名字 为 nil）。");
    }
    script_info_free(&si);
    return true;
}

static bool cmd_add_script_layer(ApiCall *c) {
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    int w = wall_from_name(api_str(c, "wall") ? api_str(c, "wall") : "left");
    if (w < 0) return api_fail(c, "wall 需要 left / right / center / bar_left / bar_right");
    UwLayer *l = editor_add_script_layer((UwWallId)w, a->id);
    if (!l) return api_fail(c, "无法添加（区域可能已锁定）");
    if (api_has(c, "width")) l->w = (f32)UW_MAX(api_num(c, "width", l->w), 8);
    if (api_has(c, "height")) l->h = (f32)UW_MAX(api_num(c, "height", l->h), 8);
    if (api_has(c, "x")) l->x = (f32)api_num(c, "x", l->x);
    if (api_has(c, "y")) l->y = (f32)api_num(c, "y", l->y);
    if (api_str(c, "name")) { uw_free(l->name); l->name = uw_strdup(api_str(c, "name")); }
    if (!set_params(c, &l->params, a)) return false;
    editor_changed(false);
    OUT_STR("id", l->id);
    OUT_STR("wall", ENUM_WALL[w]);
    UwRect wr = project_wall_rect(E->proj, (UwWallId)w);
    yyjson_mut_val *box = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_real(c->doc, box, "x", l->x);
    yyjson_mut_obj_add_real(c->doc, box, "y", l->y);
    yyjson_mut_obj_add_real(c->doc, box, "w", l->w);
    yyjson_mut_obj_add_real(c->doc, box, "h", l->h);
    OUT_VAL("box", box);
    OUT_STR("note", ui_fmt("x / y 是框中心在区域内的位置；区域大小 %.0f × %.0f。", wr.w, wr.h));
    return true;
}

static bool cmd_update_script_params(ApiCall *c) {
    const char *lid = api_str(c, "layer");
    if (lid && lid[0]) {
        UwWallId w;
        UwLayer *l = project_find_layer(E->proj, lid, &w, NULL);
        if (!l || l->type != UW_LAYER_SCRIPT) return api_fail(c, "layer 需要互动组件图层的 ID（见 list_scripts 的 used_by_layers）");
        UwAsset *a = project_find_asset(E->proj, l->asset);
        if (!a) return api_fail(c, "这个图层还没有选择脚本");
        if (api_bool(c, "reset", false)) { uw_free(l->params); l->params = NULL; }
        if (!set_params(c, &l->params, a)) return false;
        editor_changed(false);
        OUT_STR("params", l->params ? l->params : "{}");
        return true;
    }
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    for (size_t i = 0; i < uw_vec_len(E->proj->scripts); i++) {
        UwScriptRef *r = &E->proj->scripts[i];
        if (strcmp(r->asset, a->id)) continue;
        if (api_bool(c, "reset", false)) { uw_free(r->params); r->params = NULL; }
        if (!set_params(c, &r->params, a)) return false;
        editor_changed(false);
        OUT_STR("params", r->params ? r->params : "{}");
        return true;
    }
    return api_fail(c, "这个脚本不是已启用的总控脚本；组件的参数请用 layer 指定图层");
}

static bool cmd_set_director_script(ApiCall *c) {
    UwAsset *a = arg_script(c, "script");
    if (!a) return false;
    bool on = api_bool(c, "enabled", true);
    UwScriptRef *r = NULL;
    for (size_t i = 0; i < uw_vec_len(E->proj->scripts); i++) if (!strcmp(E->proj->scripts[i].asset, a->id)) r = &E->proj->scripts[i];
    if (!r) {
        UwScriptRef n;
        memset(&n, 0, sizeof n);
        snprintf(n.asset, UW_ID_LEN, "%s", a->id);
        uw_vec_push(E->proj->scripts, n);
        r = &E->proj->scripts[uw_vec_len(E->proj->scripts) - 1];
    }
    r->enabled = on;
    if (!set_params(c, &r->params, a)) return false;
    editor_changed(false);
    int en = 0;
    for (size_t i = 0; i < uw_vec_len(E->proj->scripts); i++) if (E->proj->scripts[i].enabled) en++;
    OUT_BOOL("enabled", on);
    OUT_INT("directors_enabled", en);
    if (en > 1) OUT_STR("warning", "同时启用了多个总控脚本：它们都会控制视频，可能互相冲突。通常一个项目只启用一个。");
    return true;
}

static bool cmd_list_components(ApiCall *c) {
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < editor_component_count(); i++) {
        const char *title, *desc, *kind;
        const char *file = editor_component_info(i, &title, &desc, &kind);
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "component", file);
        yyjson_mut_obj_add_strcpy(c->doc, o, "title", title);
        yyjson_mut_obj_add_strcpy(c->doc, o, "description", desc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "kind", kind);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("components", arr);
    OUT_STR("hint", "add_component 把组件放到区域（总控脚本会被启用）；之后可用 update_script_params 调参数，或 read_script / edit_script 改代码。");
    return true;
}

static bool cmd_add_component(ApiCall *c) {
    const char *which = api_str(c, "component");
    if (!which) return api_fail(c, "缺少 component（list_components 里的 component 或 title）");
    int w = api_str(c, "wall") ? wall_from_name(api_str(c, "wall")) : UW_WALL_LEFT;
    if (w < 0) return api_fail(c, "wall 需要 left / right / center / bar_left / bar_right");
    char id[64];
    if (!editor_add_component(which, w, id, sizeof id)) return api_fail(c, "没有这个内置组件「%s」，或者区域已锁定（用 list_components 查看）", which);
    UwWallId lw;
    UwLayer *l = project_find_layer(E->proj, id, &lw, NULL);
    if (l) {
        UwAsset *a = project_find_asset(E->proj, l->asset);
        if (a && !set_params(c, &l->params, a)) return false;
        OUT_STR("layer", l->id);
        OUT_STR("script", l->asset);
    } else {
        OUT_STR("script", id);
        OUT_BOOL("director_enabled", true);
    }
    editor_changed(false);
    return true;
}

static bool cmd_test_script(ApiCall *c) {
    int frames = (int)UW_CLAMP(api_num(c, "seconds", 2.0) * 60.0, 30, 600);
    const char *events = api_str(c, "events");
    char *report = NULL;
    interact_test_run(E->proj, frames, events ? events : "", NULL, 0, &report);
    yyjson_doc *d = report ? yyjson_read(report, strlen(report), 0) : NULL;
    if (d) OUT_VAL("report", yyjson_val_mut_copy(c->doc, yyjson_doc_get_root(d)));
    else OUT_STR("report", report ? report : "");
    if (d) yyjson_doc_free(d);
    uw_free(report);
    OUT_STR("events_format", "events 例子: \"0.5,tap,960,540;1.0,down,300,500;1.2,move,400,500;1.4,up,400,500;2,event,start\"（秒,类型,画布坐标 x,y）");
    return true;
}

static bool cmd_get_script_log(ApiCall *c) {
    int want = (int)UW_CLAMP(api_num(c, "count", 30), 1, 200);
    bool errors_only = api_bool(c, "errors_only", false);
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    int n = interact_log_count(), got = 0;
    for (int i = n - 1; i >= 0 && got < want; i--) {
        const IxLogEntry *e = interact_log_get(i);
        if (!e || (errors_only && e->level != IX_LOG_ERROR)) continue;
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_str(c->doc, o, "level", e->level == IX_LOG_ERROR ? "error" : e->level == IX_LOG_WARN ? "warn" : "info");
        yyjson_mut_obj_add_strcpy(c->doc, o, "script", e->source);
        if (e->line) yyjson_mut_obj_add_int(c->doc, o, "line", e->line);
        yyjson_mut_obj_add_strcpy(c->doc, o, "text", e->text);
        yyjson_mut_arr_insert(arr, o, 0);
        got++;
    }
    OUT_VAL("log", arr);
    return true;
}

static bool cmd_get_script_api(ApiCall *c) {
    const char *topic = api_str(c, "topic");
    static const char *topics[] = { "lifecycle", "param", "draw", "video", "layer", "time", "event", "misc" };
    if (!topic || !topic[0]) {
        yyjson_mut_val *t = yyjson_mut_arr(c->doc);
        for (size_t i = 0; i < UW_ARRAY_COUNT(topics); i++) yyjson_mut_arr_add_str(c->doc, t, topics[i]);
        OUT_VAL("topics", t);
        OUT_STR("hint", "lifecycle 回调与 self/P · param 组件信息与参数 · draw 绘图 g · video 视频控制 · layer 图层与区域 · time 时间动画流程 · event 事件遥控数据 · misc 其他。topic=all 返回全部。");
        return true;
    }
    bool all = !strcmp(topic, "all");
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < interact_api_count(); i++) {
        const IxApiDoc *d = interact_api_get(i);
        if (!all && strcmp(d->topic, topic)) continue;
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_str(c->doc, o, "api", d->sig);
        yyjson_mut_obj_add_str(c->doc, o, "desc", d->desc);
        if (all) yyjson_mut_obj_add_str(c->doc, o, "topic", d->topic);
        yyjson_mut_arr_append(arr, o);
    }
    if (!yyjson_mut_arr_size(arr)) return api_fail(c, "没有这个 topic：%s", topic);
    OUT_VAL("api", arr);
    OUT_INT("api_version", UW_SCRIPT_API_VERSION);
    return true;
}

static bool cmd_interactive_preview(ApiCall *c) {
    bool on = api_bool(c, "on", true);
    if (on) editor_ix_preview_start(); else editor_ix_preview_stop();
    OUT_BOOL("on", editor_ix_preview_active());
    return true;
}

#define S(x) x
static const ApiCmd k_ix_cmds[] = {
    { "list_scripts", "互动", API_READ,
      "列出项目里的互动脚本：id、文件名、类型 kind (component 互动组件 / director 总控脚本)、名称与说明、语法检查结果 (check_ok / error / error_line)、声明的参数、用在哪些图层 (及其参数值)、总控脚本是否启用。",
      NULL, cmd_list_scripts },
    { "read_script", "互动", API_READ, "读取一个脚本的完整源码。line_numbers=true 时每行前加行号 (只用于阅读，edit_script 的 find 不要带行号)。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\",\"description\":\"脚本 ID 或文件名\"},\"line_numbers\":{\"type\":\"boolean\"}},\"required\":[\"script\"]}"), cmd_read_script },
    { "write_script", "互动", 0,
      "新建或整体替换一个互动脚本 (Lua 5.4)。script = 要替换的脚本 ID / 文件名 (省略或不存在 = 新建)，name = 文件名，code = 完整源码。写入后立即做语法检查并返回 check_ok / error / error_line / 声明的参数。"
      "写之前先用 get_script_api 查接口；写完必须 test_script。新建的组件要用 add_script_layer 放到区域里，总控脚本用 set_director_script 启用。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"code\":{\"type\":\"string\"}},\"required\":[\"code\"]}"), cmd_write_script },
    { "edit_script", "互动", 0,
      "局部修改脚本：把 find 的原文 (必须与脚本中完全一致，包括缩进；要唯一) 替换为 replace。all=true 替换全部出现处。修改后自动做语法检查。适合改几行，比 write_script 省事。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"find\":{\"type\":\"string\"},\"replace\":{\"type\":\"string\"},\"all\":{\"type\":\"boolean\"}},\"required\":[\"script\",\"find\",\"replace\"]}"), cmd_edit_script },
    { "delete_script", "互动", API_DANGER, "删除一个脚本，以及使用它的所有互动组件图层。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"}},\"required\":[\"script\"]}"), cmd_delete_script },
    { "add_script_layer", "互动", 0,
      "把一个互动组件脚本放到区域里，成为可触摸的图层。wall = left / right / center / bar_left / bar_right；默认铺满区域 (或脚本 uw.meta 建议的尺寸)；x / y 是框中心在区域内的坐标，width / height 是框大小；params 设置参数值 (名字见脚本的 uw.param)。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"center\",\"bar_left\",\"bar_right\"]},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"width\":{\"type\":\"number\"},\"height\":{\"type\":\"number\"},\"name\":{\"type\":\"string\"},\"params\":{\"type\":\"object\"}},\"required\":[\"script\",\"wall\"]}"),
      cmd_add_script_layer },
    { "update_script_params", "互动", 0,
      "修改互动组件图层 (layer = 图层 ID) 或已启用的总控脚本 (script) 的参数值。params 只需包含要改的参数，例如 {\"color\":\"#FFB020\",\"radius\":500}；值为 null 表示恢复默认。reset=true 先全部恢复默认。",
      S("{\"type\":\"object\",\"properties\":{\"layer\":{\"type\":\"string\"},\"script\":{\"type\":\"string\"},\"params\":{\"type\":\"object\"},\"reset\":{\"type\":\"boolean\"}},\"required\":[\"params\"]}"), cmd_update_script_params },
    { "set_director_script", "互动", 0,
      "启用或停用一个总控脚本 (kind = director：负责整个项目的流程，例如待机循环、触摸后播放某段、无人操作自动返回)。可同时用 params 设置参数。通常一个项目只启用一个总控脚本。",
      S("{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"enabled\":{\"type\":\"boolean\"},\"params\":{\"type\":\"object\"}},\"required\":[\"script\"]}"), cmd_set_director_script },
    { "list_components", "互动", API_READ, "列出软件内置的互动组件 (点击涟漪、粒子跟随、触摸按钮、章节导航、图片轮播、时钟倒计时、数字滚动、小游戏、待机唤醒总控等)。", NULL, cmd_list_components },
    { "add_component", "互动", 0,
      "把一个内置互动组件加入项目并放到区域 wall (默认左墙)；总控脚本类的组件会被启用。params 可同时设置参数。",
      S("{\"type\":\"object\",\"properties\":{\"component\":{\"type\":\"string\"},\"wall\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"center\",\"bar_left\",\"bar_right\"]},\"params\":{\"type\":\"object\"}},\"required\":[\"component\"]}"), cmd_add_component },
    { "test_script", "互动", API_READ,
      "在后台用项目的副本试运行全部互动脚本若干秒 (seconds，默认 2，最多 10)，可注入触摸和事件 events = \"秒,tap,x,y;秒,down,x,y;秒,move,x,y;秒,up,x,y;秒,event,名字;秒,key,space\" (x / y 为画布像素，左墙在最左边)。"
      "返回是否有脚本出错被停用、错误 (带行号)、print 输出、每帧耗时。不会改动项目。",
      S("{\"type\":\"object\",\"properties\":{\"seconds\":{\"type\":\"number\"},\"events\":{\"type\":\"string\"}}}"), cmd_test_script },
    { "get_script_log", "互动", API_READ, "查看互动脚本的输出与错误 (编辑器画布、互动预览和试运行共用的控制台)，最新的在最后。",
      S("{\"type\":\"object\",\"properties\":{\"count\":{\"type\":\"integer\"},\"errors_only\":{\"type\":\"boolean\"}}}"), cmd_get_script_log },
    { "get_script_api", "互动", API_READ,
      "查询互动脚本接口 (写脚本前先查)。不带 topic 返回主题列表；topic = lifecycle / param / draw / video / layer / time / event / misc，或 all 返回全部。",
      S("{\"type\":\"object\",\"properties\":{\"topic\":{\"type\":\"string\"}}}"), cmd_get_script_api },
    { "interactive_preview", "互动", API_UI, "打开 (on=true) 或关闭编辑器的互动预览：打开后用户在画布上点击就像触摸墙面。只在用户要求试用时使用。",
      S("{\"type\":\"object\",\"properties\":{\"on\":{\"type\":\"boolean\"}}}"), cmd_interactive_preview },
};

void api_register_interact(void) {
    api_register(k_ix_cmds, (int)UW_ARRAY_COUNT(k_ix_cmds));
}
