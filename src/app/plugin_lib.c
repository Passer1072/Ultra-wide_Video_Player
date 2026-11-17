#include "plugin_lib.h"
#include "editor.h"
#include "settings.h"
#include "../compose/plugins.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "yyjson.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ---- in the project ------------------------------------------------------------------------------------------- */
UwPlugin *editor_plugin_find(const char *id, int *index) {
    UwProject *p = E->proj;
    for (size_t i = 0; id && i < uw_vec_len(p->plugins); i++)
        if (!strcmp(p->plugins[i].id, id)) { if (index) *index = (int)i; return &p->plugins[i]; }
    return NULL;
}

UwPlugin *editor_plugin_of_kind(const char *kind) {
    UwProject *p = E->proj;
    for (size_t i = 0; kind && i < uw_vec_len(p->plugins); i++) if (!strcmp(p->plugins[i].kind, kind)) return &p->plugins[i];
    return NULL;
}

UwPlugin *editor_plugin_add(const UwPlugin *pl) {
    UwProject *p = E->proj;
    UwPlugin n = *pl;
    project_new_id(p, "P", n.id);
    uw_vec_push(p->plugins, n);
    editor_changed(false);
    return &p->plugins[uw_vec_len(p->plugins) - 1];
}

bool editor_plugin_remove(const char *id) {
    int i;
    if (!editor_plugin_find(id, &i)) return false;
    UwProject *p = E->proj;
    size_t n = uw_vec_len(p->plugins);
    for (size_t k = (size_t)i; k + 1 < n; k++) p->plugins[k] = p->plugins[k + 1];
    uw_vec_hdr(p->plugins)->len--;
    editor_changed(false);
    return true;
}

/* ---- library ---------------------------------------------------------------------------------------------------- */
static UwPlugin *g_lib;      /* vec */
static f64 g_lib_t = -100;

char *plugin_lib_dir(void) {
    char *s = settings_dir();
    char *d = uw_path_join(s, "plugins");
    uw_mkdirs(d);
    uw_free(s);
    return d;
}

void plugin_lib_invalidate(void) { g_lib_t = -100; }

bool plugin_lib_read(const char *file, UwPlugin *out, char *err, size_t errn) {
    void *data;
    size_t n;
    if (!uw_read_file(file, &data, &n)) { snprintf(err, errn, "无法读取文件"); return false; }
    yyjson_doc *d = yyjson_read((const char *)data, n, YYJSON_READ_ALLOW_INVALID_UNICODE | YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    if (!d) { snprintf(err, errn, "不是合法的 JSON"); return false; }
    yyjson_val *root = yyjson_doc_get_root(d);
    yyjson_val *pv = yyjson_obj_get(root, "plugin");     /* { "format": ..., "plugin": {...} } or the plugin itself */
    bool ok = plugin_from_json(out, pv ? pv : root, err, errn);
    yyjson_doc_free(d);
    if (!ok) return false;
    out->id[0] = 0;
    const char *code = plugins_code(out);
    if (!code) { snprintf(err, errn, "插件没有代码（code）"); return false; }
    char e2[600];
    if (!plugins_check(out, code, e2, sizeof e2)) { snprintf(err, errn, "插件代码无法编译：%s", e2); return false; }
    return true;
}

bool plugin_lib_write(const UwPlugin *pl, const char *file, char *err, size_t errn) {
    UwPlugin c = *pl;
    if (!c.code) c.code = plugins_code(pl);          /* a file always carries its code */
    c.id[0] = 0;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_str(d, root, "format", "UltraWall plugin");
    yyjson_mut_obj_add_int(d, root, "version", 1);
    yyjson_mut_obj_add_val(d, root, "plugin", plugin_to_json(d, &c, true));
    size_t len;
    char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(d);
    bool ok = js && uw_write_file(file, js, len);
    free(js);
    if (!ok) snprintf(err, errn, "无法写入 %s", file);
    return ok;
}

bool plugin_lib_save(const UwPlugin *pl, char *path, size_t pathn, char *err, size_t errn) {
    char name[64];
    int o = 0;
    for (const char *s = pl->name ? pl->name : "插件"; *s && o < (int)sizeof name - 1; s++)
        name[o++] = strchr("\\/:*?\"<>|", *s) ? '_' : *s;
    name[o] = 0;
    char *dir = plugin_lib_dir();
    char *fn = uw_fmt("%s.uwplugin", name[0] ? name : "插件");
    char *full = uw_path_join(dir, fn);
    bool ok = plugin_lib_write(pl, full, err, errn);
    if (ok && path) snprintf(path, pathn, "%s", full);
    uw_free(dir);
    uw_free(fn);
    uw_free(full);
    plugin_lib_invalidate();
    return ok;
}

int plugin_lib_list(const UwPlugin **out) {
    f64 now = uw_time_now();
    if (now - g_lib_t > 2.0) {
        g_lib_t = now;
        uw_vec_free(g_lib);
        g_lib = NULL;
        char *dir = plugin_lib_dir();
        char *pat = uw_path_join(dir, "*.uwplugin");
        wchar_t *wp = uw_utf8_to_wide(pat);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(wp, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char *nm = uw_wide_to_utf8(fd.cFileName);
                char *full = uw_path_join(dir, nm);
                UwPlugin pl;
                char err[300];
                if (plugin_lib_read(full, &pl, err, sizeof err)) uw_vec_push(g_lib, pl);
                else UW_LOGW("plugin library: %s skipped (%s)", nm, err);
                uw_free(full);
                uw_free(nm);
            } while (FindNextFileW(h, &fd) && uw_vec_len(g_lib) < 200);
            FindClose(h);
        }
        uw_free(wp);
        uw_free(pat);
        uw_free(dir);
    }
    *out = g_lib;
    return (int)uw_vec_len(g_lib);
}
