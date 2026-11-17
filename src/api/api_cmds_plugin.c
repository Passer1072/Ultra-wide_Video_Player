/* Plugins ("自定义功能": shaders over the finished canvas) for the assistant and scripts: list, add, tune, read the
   complete source, write new ones, save to / import from the plugin library. */
#include "api.h"
#include "../app/editor.h"
#include "../app/plugin_lib.h"
#include "../compose/plugins.h"
#include "../project/project_json.h"
#include "../project/refl.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)
#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)

static yyjson_mut_val *plugin_out(ApiCall *c, const UwPlugin *pl) {
    yyjson_mut_val *o = plugin_to_json(c->doc, pl, false);
    yyjson_mut_obj_add_bool(c->doc, o, "custom_code", pl->code != NULL);
    const char *e = plugins_error(pl);
    if (e && e[0]) yyjson_mut_obj_add_strcpy(c->doc, o, "compile_error", e);
    return o;
}

static UwPlugin *plugin_arg(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (!id) { api_fail(c, "缺少 id（项目里的插件 ID，list_plugins 查看）"); return NULL; }
    UwPlugin *pl = editor_plugin_find(id, NULL);
    if (!pl) {     /* a kind or a name is accepted too */
        UwProject *p = E->proj;
        for (size_t i = 0; i < uw_vec_len(p->plugins) && !pl; i++)
            if (!strcmp(p->plugins[i].kind, id) || (p->plugins[i].name && !strcmp(p->plugins[i].name, id))) pl = &p->plugins[i];
    }
    if (!pl) api_fail(c, "项目里没有插件 %s（list_plugins 查看，add_plugin 添加）", id);
    return pl;
}

static bool cmd_list_plugins(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *pa = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(p->plugins); i++) yyjson_mut_arr_append(pa, plugin_out(c, &p->plugins[i]));
    OUT_VAL("project", pa);
    yyjson_mut_val *ba = yyjson_mut_arr(c->doc);
    for (int i = 0; i < plugins_builtin_count(); i++) {
        UwPlugin b;
        plugins_builtin(i, &b);
        yyjson_mut_arr_append(ba, plugin_to_json(c->doc, &b, false));
    }
    OUT_VAL("builtin", ba);
    const UwPlugin *lib;
    int nl = plugin_lib_list(&lib);
    yyjson_mut_val *la = yyjson_mut_arr(c->doc);
    for (int i = 0; i < nl; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", lib[i].name ? lib[i].name : "");
        if (lib[i].desc) yyjson_mut_obj_add_strcpy(c->doc, o, "description", lib[i].desc);
        yyjson_mut_arr_append(la, o);
    }
    OUT_VAL("library", la);
    OUT_STR("note", "插件在整张画布画好之后按顺序运行（作用于编辑器预览、全屏播放、展厅和导出）。builtin 用 add_plugin {kind} 添加，"
                    "library 是用户插件库里的（add_plugin {library: 名称}）；参数用 update_plugin {id, values:{参数名: 值}} 调整。");
    return true;
}

static bool apply_values(ApiCall *c, UwPlugin *pl) {
    yyjson_val *vals = api_val(c, "values");
    if (vals && !yyjson_is_obj(vals)) return api_fail(c, "values 需要是对象 {参数名: 值}");
    size_t i, n;
    yyjson_val *k, *v;
    yyjson_obj_foreach(vals, i, n, k, v) {
        int pi = plugins_param_index(pl, yyjson_get_str(k));
        if (pi < 0) {
            char names[200] = "";
            for (int q = 0, o = 0; q < pl->nparams && o < 180; q++) o += snprintf(names + o, sizeof names - o, "%s%s", q ? " / " : "", pl->params[q].name);
            return api_fail(c, "插件「%s」没有参数 %s（有：%s）", pl->name, yyjson_get_str(k), names);
        }
        f64 x = yyjson_is_bool(v) ? (yyjson_get_bool(v) ? 1 : 0) : yyjson_get_num(v);
        if (yyjson_is_str(v) && pl->params[pi].type == UW_PP_CHOICE) {     /* a choice may be given by its label */
            const char *want = yyjson_get_str(v), *o = pl->params[pi].options;
            int idx = 0;
            x = -1;
            while (*o) {
                const char *e = strchr(o, '|');
                size_t len = e ? (size_t)(e - o) : strlen(o);
                if (strlen(want) == len && !strncmp(o, want, len)) { x = idx; break; }
                idx++;
                if (!e) break;
                o = e + 1;
            }
            if (x < 0) return api_fail(c, "参数 %s 的选项是：%s", pl->params[pi].name, pl->params[pi].options);
        }
        pl->values[pi] = (f32)UW_CLAMP(x, pl->params[pi].min, pl->params[pi].max);
    }
    yyjson_val *cols = api_val(c, "colors");
    yyjson_arr_foreach(cols, i, n, v) {
        if ((int)i >= pl->ncolors) break;
        UwColor col;
        if (!refl_color_from_hex(yyjson_get_str(v), &col)) return api_fail(c, "颜色需要 #RRGGBB");
        pl->colors[i] = col;
    }
    return true;
}

static bool cmd_add_plugin(ApiCall *c) {
    const char *kind = api_str(c, "kind"), *lib = api_str(c, "library");
    UwPlugin pl;
    bool found = false;
    if (kind) found = plugins_builtin_find(kind, &pl);
    else if (lib) {
        const UwPlugin *ls;
        int n = plugin_lib_list(&ls);
        for (int i = 0; i < n && !found; i++) if (ls[i].name && !strcmp(ls[i].name, lib)) { pl = ls[i]; found = true; }
    } else return api_fail(c, "需要 kind（内置插件：border_blend / color_grade）或 library（插件库里的名称）；新写一个用 create_plugin");
    if (!found) return api_fail(c, "找不到插件 %s（list_plugins 查看）", kind ? kind : lib);
    editor_commit();
    UwPlugin *np = editor_plugin_add(&pl);
    if (!apply_values(c, np)) { editor_plugin_remove(np->id); return false; }
    if (api_has(c, "enabled")) np->enabled = api_bool(c, "enabled", true);
    editor_commit();
    OUT_VAL("plugin", plugin_out(c, np));
    OUT_STR("next", "已添加并开启。用 look_at 看效果，update_plugin 调参数。");
    return true;
}

static bool cmd_update_plugin(ApiCall *c) {
    UwPlugin *pl = plugin_arg(c);
    if (!pl) return false;
    editor_commit();
    UwPlugin keep = *pl;
    if (!apply_values(c, pl)) { *pl = keep; return false; }
    if (api_has(c, "enabled")) pl->enabled = api_bool(c, "enabled", true);
    if (api_str(c, "name") && api_str(c, "name")[0]) pl->name = refl_intern(api_str(c, "name"));
    const char *mv = api_str(c, "move");
    if (mv) {
        UwProject *p = E->proj;
        int i;
        editor_plugin_find(pl->id, &i);
        int n = (int)uw_vec_len(p->plugins), to = !strcmp(mv, "up") ? i - 1 : !strcmp(mv, "down") ? i + 1 : !strcmp(mv, "first") ? 0 : !strcmp(mv, "last") ? n - 1 : i;
        to = UW_CLAMP(to, 0, n - 1);
        UwPlugin t = p->plugins[i];
        if (to < i) for (int k = i; k > to; k--) p->plugins[k] = p->plugins[k - 1];
        else for (int k = i; k < to; k++) p->plugins[k] = p->plugins[k + 1];
        p->plugins[to] = t;
        pl = &p->plugins[to];
    }
    editor_changed(false);
    editor_commit();
    OUT_VAL("plugin", plugin_out(c, pl));
    return true;
}

static bool cmd_remove_plugin(ApiCall *c) {
    UwPlugin *pl = plugin_arg(c);
    if (!pl) return false;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", pl->id);
    editor_commit();
    editor_plugin_remove(id);
    editor_commit();
    OUT_STR("status", "已从项目移除（可撤销）");
    return true;
}

static bool cmd_get_plugin_source(ApiCall *c) {
    UwPlugin tmp, *pl = NULL;
    const char *kind = api_str(c, "kind");
    if (kind && !api_str(c, "id")) {
        if (!plugins_builtin_find(kind, &tmp)) return api_fail(c, "没有内置插件 %s（border_blend / color_grade）", kind);
        pl = &tmp;
    } else if (api_str(c, "id")) {
        if (!(pl = plugin_arg(c))) return false;
    }
    if (pl) {
        OUT_STR("code", plugins_code(pl));
        char *full = plugins_full_source(pl, NULL);
        if (full) { OUT_STR("full_source", full); uw_free(full); }
        OUT_VAL("definition", plugin_to_json(c->doc, pl, false));
        const char *e = plugins_error(pl);
        if (e && e[0]) OUT_STR("compile_error", e);
    }
    OUT_STR("guide", plugins_guide());
    return true;
}

/* parameters / colours of a new definition: "params" and "colors" in the arguments */
static bool definition_from_args(ApiCall *c, UwPlugin *pl, const UwPlugin *keep_values) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = plugin_to_json(d, pl, true);
    yyjson_mut_doc_set_root(d, o);
    yyjson_val *pa = api_val(c, "params"), *ca = api_val(c, "colors");
    if (pa) yyjson_mut_obj_put(o, yyjson_mut_str(d, "params"), yyjson_val_mut_copy(d, pa));
    if (pa) yyjson_mut_obj_put(o, yyjson_mut_str(d, "values"), yyjson_mut_obj(d));
    if (ca) yyjson_mut_obj_put(o, yyjson_mut_str(d, "colors"), yyjson_val_mut_copy(d, ca));
    yyjson_doc *idoc = yyjson_mut_doc_imut_copy(d, NULL);
    yyjson_mut_doc_free(d);
    char err[300];
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", pl->id);
    bool ok = plugin_from_json(pl, yyjson_doc_get_root(idoc), err, sizeof err);
    yyjson_doc_free(idoc);
    if (!ok) return api_fail(c, "%s", err);
    snprintf(pl->id, UW_ID_LEN, "%s", id);
    if (keep_values)       /* parameters that keep their name keep their value */
        for (int i = 0; i < pl->nparams; i++) {
            int k = plugins_param_index(keep_values, pl->params[i].name);
            if (k >= 0) pl->values[i] = UW_CLAMP(keep_values->values[k], pl->params[i].min, pl->params[i].max);
        }
    return true;
}

static bool cmd_set_plugin_code(ApiCall *c) {
    UwPlugin *pl = plugin_arg(c);
    if (!pl) return false;
    const char *code = api_str(c, "code");
    if (!code) return api_fail(c, "缺少 code（插件的 HLSL；空字符串 = 内置插件恢复原来的代码）");
    UwPlugin np = *pl;
    if ((api_val(c, "params") || api_val(c, "colors")) && !definition_from_args(c, &np, pl)) return false;
    if (code[0]) {
        char err[700];
        if (!plugins_check(&np, code, err, sizeof err)) return api_fail(c, "代码无法编译，没有应用。请按行号修改后重试：\n%s", err);
        np.code = refl_intern(code);
    } else {
        if (!plugins_builtin_code(np.kind)) return api_fail(c, "这是自己写的插件，没有内置代码可以恢复；不需要时用 remove_plugin");
        np.code = NULL;
    }
    if (api_bool(c, "check_only", false)) { OUT_STR("status", "代码可以编译（check_only，没有应用）"); return true; }
    editor_commit();
    *pl = np;
    editor_changed(false);
    editor_commit();
    OUT_VAL("plugin", plugin_out(c, pl));
    OUT_STR("status", "已应用。用 look_at 看效果。");
    return true;
}

static bool cmd_create_plugin(ApiCall *c) {
    const char *name = api_str(c, "name"), *code = api_str(c, "code");
    if (!name || !name[0]) return api_fail(c, "缺少 name（插件名称）");
    if (!code || !code[0]) return api_fail(c, "缺少 code（HLSL，写法见 get_plugin_source 的 guide）");
    UwPlugin pl;
    memset(&pl, 0, sizeof pl);
    snprintf(pl.kind, sizeof pl.kind, "custom");
    pl.name = refl_intern(name);
    pl.desc = api_str(c, "description") ? refl_intern(api_str(c, "description")) : NULL;
    pl.enabled = true;
    if (!definition_from_args(c, &pl, NULL)) return false;
    char err[700];
    if (!plugins_check(&pl, code, err, sizeof err)) return api_fail(c, "代码无法编译，没有添加。请按行号修改后重试：\n%s", err);
    pl.code = refl_intern(code);
    if (api_bool(c, "check_only", false)) { OUT_STR("status", "代码可以编译（check_only，没有添加）"); return true; }
    editor_commit();
    UwPlugin *np = editor_plugin_add(&pl);
    editor_commit();
    OUT_VAL("plugin", plugin_out(c, np));
    if (api_bool(c, "save", false)) {
        char path[400], e2[300];
        if (plugin_lib_save(np, path, sizeof path, e2, sizeof e2)) OUT_STR("saved_to", path);
        else OUT_STR("save_error", e2);
    }
    OUT_STR("next", "已添加到项目并开启。用 look_at 看效果；满意后可以 save_plugin 存进插件库，以后在别的项目里也能用。");
    return true;
}

static bool cmd_save_plugin(ApiCall *c) {
    UwPlugin *pl = plugin_arg(c);
    if (!pl) return false;
    UwPlugin cp = *pl;
    if (api_str(c, "name") && api_str(c, "name")[0]) cp.name = refl_intern(api_str(c, "name"));
    char path[400], err[300];
    const char *file = api_str(c, "path");
    bool ok = file && file[0] ? plugin_lib_write(&cp, file, err, sizeof err) : plugin_lib_save(&cp, path, sizeof path, err, sizeof err);
    if (!ok) return api_fail(c, "%s", err);
    OUT_STR("path", file && file[0] ? file : path);
    return true;
}

static bool cmd_import_plugin(ApiCall *c) {
    const char *file = api_str(c, "path");
    if (!file) return api_fail(c, "缺少 path（.uwplugin 文件）");
    UwPlugin pl;
    char err[700];
    if (!plugin_lib_read(file, &pl, err, sizeof err)) return api_fail(c, "%s", err);
    editor_commit();
    UwPlugin *np = editor_plugin_add(&pl);
    editor_commit();
    OUT_VAL("plugin", plugin_out(c, np));
    return true;
}

#define S(x) x
static const ApiCmd k_cmds[] = {
    { "list_plugins", "插件", API_READ,
      "列出插件：项目里正在用的（参数、当前值、是否自定义代码）、内置插件（border_blend 边界融合、color_grade 统一调色）和用户插件库里的。"
      "插件是作用于整张画面的功能（在所有墙面、视频、图层画好之后运行），例如让模糊扩展与两侧区域的分界柔和过渡。", NULL, cmd_list_plugins },
    { "add_plugin", "插件", 0,
      "把插件加到项目：kind = 内置插件（border_blend / color_grade），或 library = 插件库里的名称；可同时给 values {参数名: 值}、colors [\"#RRGGBB\"]。可撤销。",
      S("{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"border_blend\",\"color_grade\"]},\"library\":{\"type\":\"string\"},"
        "\"values\":{\"type\":\"object\"},\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"enabled\":{\"type\":\"boolean\"}}}"), cmd_add_plugin },
    { "update_plugin", "插件", 0,
      "调整项目里的插件：values {参数名: 值}（开关用 true/false 或 0/1，选项可以给序号或选项文字）、colors、enabled、name、move（up / down / first / last，插件按顺序执行）。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"values\":{\"type\":\"object\"},\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},"
        "\"enabled\":{\"type\":\"boolean\"},\"name\":{\"type\":\"string\"},\"move\":{\"type\":\"string\",\"enum\":[\"up\",\"down\",\"first\",\"last\"]}},\"required\":[\"id\"]}"), cmd_update_plugin },
    { "remove_plugin", "插件", 0, "从项目移除插件（可撤销）。", S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_remove_plugin },
    { "get_plugin_source", "插件", API_READ,
      "读取插件的源码：code 是可编辑的部分（函数体语句），full_source 是完整、可以单独编译的着色器（包含全部声明、辅助函数、参数变量和 main），"
      "definition 是参数和颜色的定义，guide 是写法说明。id = 项目里的插件，或 kind = 内置插件；都不给时只返回 guide。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"kind\":{\"type\":\"string\"}}}"), cmd_get_plugin_source },
    { "set_plugin_code", "插件", 0,
      "修改项目里插件的代码（code：函数体语句，或带 main 的完整着色器）；可同时给新的 params / colors 定义（同名参数保留当前值）。先编译，有错误不应用并返回带行号的错误。"
      "内置插件给空字符串 = 恢复原来的代码。check_only=true 只检查。可撤销。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"code\":{\"type\":\"string\"},\"params\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},"
        "\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},\"check_only\":{\"type\":\"boolean\"}},\"required\":[\"id\",\"code\"]}"), cmd_set_plugin_code },
    { "create_plugin", "插件", 0,
      "写一个新插件并加到项目（写法见 get_plugin_source 的 guide）：name、description、params（[{name 英文标识, label 中文名, type slider|toggle|choice, min, max, default, options \"甲|乙\"}]，"
      "最多 8 个，代码里用同名变量）、colors（[{label, value \"#RRGGBB\"}]，最多 2 个，代码里是 color1 / color2）、code。先编译，有错误不添加。save=true 同时存进插件库。",
      S("{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"description\":{\"type\":\"string\"},\"params\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},"
        "\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},\"code\":{\"type\":\"string\"},\"save\":{\"type\":\"boolean\"},\"check_only\":{\"type\":\"boolean\"}},\"required\":[\"name\",\"code\"]}"), cmd_create_plugin },
    { "save_plugin", "插件", API_MEDIA,
      "把项目里的插件存进用户插件库（以后在任何项目里都能添加），或给 path 导出成 .uwplugin 文件（可以发给别人导入）。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"name\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"}},\"required\":[\"id\"]}"), cmd_save_plugin },
    { "import_plugin", "插件", API_MEDIA,
      "导入 .uwplugin 文件（别人分享的插件）并加到项目；导入前检查代码能否编译。",
      S("{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}"), cmd_import_plugin },
};

void api_register_plugin(void) { api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds)); }
