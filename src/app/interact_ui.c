/*
 * Editor side of the interactive content:
 *   - the 「互动」 tab of the left panel (built-in components, the project's scripts, director switches, console),
 *   - the script editor dialog,
 *   - the inspector section of a script layer (parameters generated from the script's uw.param declarations),
 *   - the passive runtime that animates script layers on the canvas, and the interactive preview (互动预览), where
 *     clicks on the canvas go to the scripts like touches on the wall.
 */
#include "editor.h"
#include "editor_ui.h"
#include "../interact/interact.h"
#include "../platform/dialogs.h"
#ifdef UW_HAS_AI
#include "../ai/agent.h"
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#define PROBE_SLOTS 24

typedef struct Comp {
    char file[64];             /* "ripple.lua" */
    char *code;
    ScriptInfo si;
} Comp;

static struct {
    /* runtimes */
    Interact *ix;              /* passive: script layers draw and animate on the editor canvas */
    Playback *ix_pb;           /* the playback the passive runtime was made for (F5 recreates E->pb) */
    Interact *live;            /* interactive preview */
    UwProject *live_proj;      /* the preview's private copy of the project */
    UwProject *live_base;      /* E->proj when the preview started */
    f64  live_change;          /* E->last_change when the preview started */
    bool live_was_playing;
    int  ptr_view;             /* canvas view holding the mouse in the preview (-1 none) */
    /* built-in components */
    Comp *comps;               /* vec */
    bool comps_loaded;
    /* script editor */
    bool ed_open;
    UwId ed_id;
    char *ed_buf;
    int  ed_cap;
    char ed_name[64];
    bool ed_dirty, ed_checked, ed_confirm_cancel;
    f64  ed_changed_t;
    char ed_err[512];
    int  ed_err_line;
    int  ed_goto;
    UwId draft_id;             /* text of a dialog closed with unsaved changes */
    char *draft;
    /* new script dialog */
    char new_name[64];
    int  new_kind;             /* 0 component 1 director */
    /* list state */
    UwId expanded;             /* director script whose parameters are shown */
    UwId menu_id;              /* script of the open row menu */
    bool console_open;
} X = { .ptr_view = -1, .console_open = true };

static void sync_stop(void);
static char *normalize_code(const char *src);

static struct { u32 hash; bool used; ScriptInfo si; } g_probe[PROBE_SLOTS];
static int g_probe_next;

static const char *k_tpl_component =
    "-- 新的互动组件：在这里用一句话写清楚它做什么。\n"
    "uw.meta{ name = \"%s\", description = \"点一下，出现一个慢慢扩散的光圈。\", kind = \"component\" }\n"
    "\n"
    "uw.param{ name = \"color\", type = \"color\", default = \"#38BDF8\", label = \"颜色\" }\n"
    "uw.param{ name = \"life\", type = \"number\", default = 1.2, min = 0.3, max = 5, step = 0.1, label = \"持续秒数\" }\n"
    "\n"
    "local rings = {}\n"
    "\n"
    "function on_tap(e)\n"
    "    rings[#rings + 1] = { x = e.x, y = e.y, t = uw.time }\n"
    "    if #rings > 100 then table.remove(rings, 1) end\n"
    "end\n"
    "\n"
    "function draw(g)\n"
    "    for i = #rings, 1, -1 do\n"
    "        local r = rings[i]\n"
    "        local k = (uw.time - r.t) / P.life\n"
    "        if k >= 1 then\n"
    "            table.remove(rings, i)\n"
    "        else\n"
    "            g.alpha(1 - k)\n"
    "            g.ring(r.x, r.y, 40 + 260 * uw.ease.out(k), P.color, 6)\n"
    "        end\n"
    "    end\n"
    "    g.alpha(1)\n"
    "end\n";

static const char *k_tpl_director =
    "-- 总控脚本：负责整个项目的流程。\n"
    "uw.meta{ name = \"%s\", description = \"待机时循环第 1 段；有人触摸就播放第 2 段，播完回到待机。\", kind = \"director\" }\n"
    "\n"
    "uw.param{ name = \"idle\", type = \"number\", default = 1, min = 1, max = 50, step = 1, label = \"待机片段号\" }\n"
    "uw.param{ name = \"show\", type = \"number\", default = 2, min = 1, max = 50, step = 1, label = \"正片片段号\" }\n"
    "\n"
    "local busy = false\n"
    "\n"
    "function init()\n"
    "    uw.video.jump(P.idle, { hold = true })\n"
    "end\n"
    "\n"
    "-- 没有落在任何互动组件上的触摸会送到这里\n"
    "function on_tap(e)\n"
    "    if busy then return end\n"
    "    busy = true\n"
    "    uw.video.jump(P.show, { fade = 0.5, after = P.idle })\n"
    "end\n"
    "\n"
    "function on_video(e)\n"
    "    if e.type == \"clip\" and e.clip == P.idle then busy = false end\n"
    "end\n";

/* ---- helpers ---------------------------------------------------------------------------------------------------- */
static const ScriptInfo *probe_code(const char *code, const char *name) {
    u32 h = uw_hash_str(code ? code : "") * 31u + uw_hash_str(name ? name : "");
    for (int i = 0; i < PROBE_SLOTS; i++) if (g_probe[i].used && g_probe[i].hash == h) return &g_probe[i].si;
    int k = g_probe_next++ % PROBE_SLOTS;
    if (g_probe[k].used) script_info_free(&g_probe[k].si);
    interact_probe(code ? code : "", name, &g_probe[k].si);
    g_probe[k].hash = h;
    g_probe[k].used = true;
    return &g_probe[k].si;
}

static const ScriptInfo *probe_asset(const UwAsset *a) { return a ? probe_code(a->code, a->name) : NULL; }

static bool is_director(const UwAsset *a) {
    const ScriptInfo *si = probe_asset(a);
    return si && !strcmp(si->kind, "director");
}

static UwScriptRef *director_ref(const char *asset_id) {
    for (size_t i = 0; i < uw_vec_len(E->proj->scripts); i++) if (!strcmp(E->proj->scripts[i].asset, asset_id)) return &E->proj->scripts[i];
    return NULL;
}

static int script_uses(const char *asset_id) {
    int n = 0;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(E->proj->walls[w].layers); i++)
            if (E->proj->walls[w].layers[i].type == UW_LAYER_SCRIPT && !strcmp(E->proj->walls[w].layers[i].asset, asset_id)) n++;
    return n;
}

static bool script_name_taken(const char *name, const char *except_id) {
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        const UwAsset *a = &E->proj->assets[i];
        if (a->type == UW_ASSET_SCRIPT && a->name && !_stricmp(a->name, name) && (!except_id || strcmp(a->id, except_id))) return true;
    }
    return false;
}

/* "名字" -> "名字.lua", unique among the project's scripts */
static void unique_script_name(const char *want, char *out, size_t n, const char *except_id) {
    char base[64];
    snprintf(base, sizeof base, "%s", want && want[0] ? want : "script");
    size_t bl = strlen(base);
    if (bl > 4 && !_stricmp(base + bl - 4, ".lua")) base[bl - 4] = 0;
    for (char *p = base; *p; p++) if (strchr("\\/:*?\"<>|", *p)) *p = '_';
    snprintf(out, n, "%s.lua", base);
    for (int k = 2; script_name_taken(out, except_id) && k < 1000; k++) snprintf(out, n, "%s_%d.lua", base, k);
}

/* returns the new asset's id (the pointer would not survive the next push) */
static void add_script_asset(const char *name, const char *code, UwId out_id) {
    UwAsset a;
    memset(&a, 0, sizeof a);
    project_new_id(E->proj, "S", a.id);
    a.type = UW_ASSET_SCRIPT;
    char nm[64];
    unique_script_name(name, nm, sizeof nm, NULL);
    a.name = uw_strdup(nm);
    a.code = uw_strdup(code ? code : "");
    a.size = (i64)strlen(a.code);
    snprintf(out_id, UW_ID_LEN, "%s", a.id);
    uw_vec_push(E->proj->assets, a);
    editor_changed(false);
}

static UwWallId target_region(void) {
    if ((E->sel == SEL_WALL || E->sel == SEL_LAYER) && (int)E->sel_wall >= 0 && E->sel_wall < UW_REGION_COUNT) return E->sel_wall;
    return E->focus_wall == UW_WALL_RIGHT ? UW_WALL_RIGHT : UW_WALL_LEFT;
}

UwLayer *editor_add_script_layer(UwWallId w, const char *asset_id) {
    if (!editor_region_guard(w)) return NULL;
    UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a || a->type != UW_ASSET_SCRIPT) return NULL;
    const ScriptInfo *si = probe_asset(a);
    UwLayer *l = editor_add_layer(w, UW_LAYER_SCRIPT, asset_id, NULL);
    if (!l) return NULL;
    if (si && si->title[0]) { uw_free(l->name); l->name = uw_strdup(si->title); }
    UwRect wr = project_wall_rect(E->proj, w);
    if (si && si->size[0] > 0 && si->size[1] > 0 && (si->size[0] < wr.w || si->size[1] < wr.h)) {
        l->w = UW_MIN(si->size[0], wr.w);
        l->h = UW_MIN(si->size[1], wr.h);
    }
    editor_changed(false);
    return l;
}

/* adds a director script entry (enabled) */
static void enable_director(const char *asset_id, bool on) {
    UwScriptRef *r = director_ref(asset_id);
    if (!r && on) {
        UwScriptRef n;
        memset(&n, 0, sizeof n);
        snprintf(n.asset, UW_ID_LEN, "%s", asset_id);
        n.enabled = true;
        uw_vec_push(E->proj->scripts, n);
    } else if (r) {
        r->enabled = on;
    }
    editor_changed(false);
}

/* Puts a script into use: components get a layer in the current region, director scripts are switched on. */
static void use_script_at(const char *asset_id, UwWallId w, bool quiet) {
    UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a || is_director(a)) return;
    if (editor_add_script_layer(w, asset_id) && !quiet) ui_toast(UI_TOAST_SUCCESS, "已把「%s」放到%s", a->name, project_wall_name(w));
    editor_commit();
}

static void use_script(const char *asset_id, bool quiet) {
    UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a) return;
    if (is_director(a)) {
        enable_director(asset_id, true);
        if (!quiet) ui_toast(UI_TOAST_SUCCESS, "已启用总控脚本「%s」", a->name);
    } else {
        UwWallId w = target_region();
        if (editor_add_script_layer(w, asset_id) && !quiet) ui_toast(UI_TOAST_SUCCESS, "已把「%s」放到%s", a->name, project_wall_name(w));
    }
    editor_commit();
}

/* code from a chat answer: the first ```lua block when there is one */
static char *extract_lua(const char *text) {
    const char *b = strstr(text, "```lua");
    if (!b) b = strstr(text, "```Lua");
    if (!b) return uw_strdup(text);
    b = strchr(b, '\n');
    if (!b) return uw_strdup(text);
    b++;
    const char *e = strstr(b, "```");
    return uw_strndup(b, e ? (size_t)(e - b) : strlen(b));
}

static char *normalize_code(const char *src) {
    size_t n = strlen(src);
    char *o = uw_alloc(n + 2);
    size_t k = 0;
    const char *p = src;
    if ((u8)p[0] == 0xEF && (u8)p[1] == 0xBB && (u8)p[2] == 0xBF) p += 3;    /* BOM */
    for (; *p; p++) {
        if (*p == '\r') continue;
        if (*p == '\t') { o[k++] = ' '; continue; }        /* the editor indents with spaces */
        o[k++] = *p;
    }
    o[k] = 0;
    return o;
}

/* ---- built-in component library --------------------------------------------------------------------------------- */
static void comps_load(void) {
    if (X.comps_loaded) return;
    X.comps_loaded = true;
    char *exe = uw_exe_dir();
    char *dir = uw_path_join(exe, "assets\\interactive\\components");
    char *pat = uw_path_join(dir, "*.lua");
    wchar_t *wp = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            char *fn = uw_wide_to_utf8(fd.cFileName);
            char *path = uw_path_join(dir, fn);
            void *data;
            size_t size;
            if (uw_read_file(path, &data, &size) && size < UW_SCRIPT_MAX_BYTES) {
                Comp c;
                memset(&c, 0, sizeof c);
                snprintf(c.file, sizeof c.file, "%s", fn);
                char *raw = uw_strndup((const char *)data, size);
                c.code = normalize_code(raw);
                uw_free(raw);
                interact_probe(c.code, c.file, &c.si);
                if (!c.si.title[0]) snprintf(c.si.title, sizeof c.si.title, "%s", fn);
                uw_vec_push(X.comps, c);
                uw_free(data);
            }
            uw_free(path);
            uw_free(fn);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(wp);
    uw_free(pat);
    uw_free(dir);
    uw_free(exe);
    /* directors last, then by title */
    for (size_t i = 1; i < uw_vec_len(X.comps); i++)
        for (size_t j = i; j > 0; j--) {
            Comp *a = &X.comps[j - 1], *b = &X.comps[j];
            int ka = !strcmp(a->si.kind, "director"), kb = !strcmp(b->si.kind, "director");
            if (ka > kb || (ka == kb && strcmp(a->si.title, b->si.title) > 0)) { Comp t = *a; *a = *b; *b = t; }
        }
}

/* the project's copy of a built-in component (same code), or a new script asset */
static void comp_asset(const Comp *c, UwId out) {
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        const UwAsset *a = &E->proj->assets[i];
        if (a->type == UW_ASSET_SCRIPT && a->code && !strcmp(a->code, c->code)) { snprintf(out, UW_ID_LEN, "%s", a->id); return; }
    }
    add_script_asset(c->file, c->code, out);
}

int editor_component_count(void) { comps_load(); return (int)uw_vec_len(X.comps); }

const char *editor_component_info(int i, const char **title, const char **desc, const char **kind) {
    comps_load();
    if (i < 0 || i >= (int)uw_vec_len(X.comps)) return NULL;
    if (title) *title = X.comps[i].si.title;
    if (desc) *desc = X.comps[i].si.description;
    if (kind) *kind = X.comps[i].si.kind;
    return X.comps[i].file;
}

/* adds a built-in component (by file or title) to a region (director scripts: switched on). Returns the layer / asset id. */
bool editor_add_component(const char *which, int region, char *out_id, size_t out_n) {
    comps_load();
    for (size_t i = 0; i < uw_vec_len(X.comps); i++) {
        Comp *c = &X.comps[i];
        if (_stricmp(c->file, which) && strcmp(c->si.title, which)) continue;
        UwId aid;
        comp_asset(c, aid);
        if (!strcmp(c->si.kind, "director")) {
            enable_director(aid, true);
            if (out_id) snprintf(out_id, out_n, "%s", aid);
            return true;
        }
        UwWallId w = region >= 0 && region < UW_REGION_COUNT ? (UwWallId)region : target_region();
        UwLayer *l = editor_add_script_layer(w, aid);
        if (l && out_id) snprintf(out_id, out_n, "%s", l->id);
        return l != NULL;
    }
    return false;
}

/* ---- passive runtime + interactive preview ------------------------------------------------------------------------- */
void editor_ix_shutdown(void) {
    editor_ix_preview_stop();
    sync_stop();
    if (X.ix) interact_destroy(X.ix);
    X.ix = NULL;
    for (size_t i = 0; i < uw_vec_len(X.comps); i++) { uw_free(X.comps[i].code); script_info_free(&X.comps[i].si); }
    uw_vec_free(X.comps);
    X.comps_loaded = false;
    for (int i = 0; i < PROBE_SLOTS; i++) if (g_probe[i].used) { script_info_free(&g_probe[i].si); g_probe[i].used = false; }
    uw_free(X.ed_buf);
    X.ed_buf = NULL;
    uw_free(X.draft);
    X.draft = NULL;
}

bool editor_ix_preview_active(void) { return X.live != NULL; }
f32  editor_ix_black(void) { return X.live ? interact_black(X.live) : 0.0f; }

void editor_ix_preview_start(void) {
    if (X.live || !E->pb) return;
    editor_commit();
    UwProject *cp = project_clone(E->proj);
    if (!cp) { ui_toast(UI_TOAST_ERROR, "无法开始互动预览"); return; }
    PlaybackStatus st;
    playback_status(E->pb, &st);
    X.live_was_playing = st.playing;
    playback_set_project(E->pb, cp, false);
    InteractHost h;
    interact_host_for_playback(&h, E->pb);
    X.live = interact_create(cp, &h, IX_LIVE);
    if (!X.live) {
        playback_set_project(E->pb, E->proj, false);
        project_free(cp);
        ui_toast(UI_TOAST_ERROR, "脚本引擎启动失败");
        return;
    }
    X.live_proj = cp;
    X.live_base = E->proj;
    X.live_change = E->last_change;
    X.ptr_view = -1;
    playback_play(E->pb);
    E->canvas_dirty = true;
    editor_status("互动预览：点击画布就像观众触摸墙面 · Esc 退出");
}

void editor_ix_preview_stop(void) {
    if (!X.live) return;
    interact_destroy(X.live);
    X.live = NULL;
    if (E && E->pb) {
        playback_set_hold(E->pb, -1);
        playback_set_project(E->pb, E->proj, false);
        if (!X.live_was_playing) playback_pause(E->pb);
    }
    project_free(X.live_proj);
    X.live_proj = NULL;
    X.live_base = NULL;
    X.ptr_view = -1;
    if (E) { E->canvas_dirty = true; editor_status("已退出互动预览"); }
}

bool editor_ix_preview_pointer(int view, int phase, f32 cx, f32 cy) {
    if (!X.live) return false;
    if (phase == 0) X.ptr_view = view;
    else if (X.ptr_view != view) return false;
    bool r = interact_pointer(X.live, 0, phase, cx, cy);
    if (phase >= 2) X.ptr_view = -1;
    return r;
}

int editor_ix_pointer_view(void) { return X.ptr_view; }

void editor_ix_frame(f64 t_free) {
    if (!E || !E->pb) return;
    /* the preview ends when the project is edited or replaced */
    if (X.live && (E->proj != X.live_base || E->last_change != X.live_change)) {
        editor_ix_preview_stop();
        ui_toast(UI_TOAST_INFO, "项目有修改，已退出互动预览");
    }
    if (X.live && playback_project(E->pb) != X.live_proj) playback_set_project(E->pb, X.live_proj, false);
    bool want = project_has_scripts(E->proj);
    if (X.ix && (!want || X.ix_pb != E->pb)) { interact_destroy(X.ix); X.ix = NULL; }
    if (want && !X.ix) {
        InteractHost h;
        interact_host_for_playback(&h, E->pb);
        X.ix = interact_create(E->proj, &h, IX_PASSIVE);
        X.ix_pb = E->pb;
    }
    if (X.live) { interact_update(X.live, t_free); return; }
    if (X.ix) {
        interact_set_project(X.ix, E->proj);
        interact_update(X.ix, t_free);
    }
}

static Interact *status_rt(void) { return X.live ? X.live : X.ix; }

/* ---- parameter controls ------------------------------------------------------------------------------------------------- */
static void param_set(char **params, const char *name, int kind, f64 num, bool b, const char *str) {
    yyjson_doc *old = *params && **params ? yyjson_read(*params, strlen(*params), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = old && yyjson_is_obj(yyjson_doc_get_root(old)) ? yyjson_val_mut_copy(d, yyjson_doc_get_root(old)) : yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_remove_key(o, name);
    yyjson_mut_val *v;
    if (kind == 0) v = (num == floor(num) && fabs(num) < 1e15) ? yyjson_mut_sint(d, (i64)num) : yyjson_mut_real(d, num);
    else if (kind == 1) v = yyjson_mut_bool(d, b);
    else v = yyjson_mut_strcpy(d, str ? str : "");
    yyjson_mut_obj_add(o, yyjson_mut_strcpy(d, name), v);
    char *js = yyjson_mut_write(d, 0, NULL);
    uw_free(*params);
    *params = uw_strdup(js ? js : "{}");
    free(js);
    yyjson_mut_doc_free(d);
    if (old) yyjson_doc_free(old);
}

static bool parse_color(const char *s, UwColor *c) {
    if (!s || s[0] != '#') return false;
    size_t n = strlen(s + 1);
    unsigned v = 0;
    if (sscanf(s + 1, "%x", &v) != 1) return false;
    if (n == 3) { *c = uw_rgba(((v >> 8) & 15) / 15.0f, ((v >> 4) & 15) / 15.0f, (v & 15) / 15.0f, 1); return true; }
    if (n == 6) { *c = uw_hex(v, 1); return true; }
    if (n == 8) { *c = uw_rgba(((v >> 24) & 255) / 255.0f, ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f); return true; }
    return false;
}

static void format_color(UwColor c, char *out, size_t n) {
    int r = (int)lroundf(uw_saturate(c.r) * 255), g = (int)lroundf(uw_saturate(c.g) * 255), b = (int)lroundf(uw_saturate(c.b) * 255);
    int a = (int)lroundf(uw_saturate(c.a) * 255);
    if (a >= 255) snprintf(out, n, "#%02X%02X%02X", r, g, b);
    else snprintf(out, n, "#%02X%02X%02X%02X", r, g, b, a);
}

/* text fields keep their own buffer while they are being edited */
static struct { char key[96]; char buf[1024]; } g_tb[16];
static int g_tb_next;
static char *text_buf(const char *key, const char *value, bool refresh) {
    for (int i = 0; i < 16; i++)
        if (!strcmp(g_tb[i].key, key)) {
            if (refresh) snprintf(g_tb[i].buf, sizeof g_tb[i].buf, "%s", value ? value : "");
            return g_tb[i].buf;
        }
    int k = g_tb_next++ % 16;
    snprintf(g_tb[k].key, sizeof g_tb[k].key, "%s", key);
    snprintf(g_tb[k].buf, sizeof g_tb[k].buf, "%s", value ? value : "");
    return g_tb[k].buf;
}

static int split_options(const char *opts, char out[16][64]) {
    int n = 0;
    const char *p = opts;
    while (p && *p && n < 16) {
        const char *e = strchr(p, '|');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        snprintf(out[n++], 64, "%.*s", (int)UW_MIN(l, 63), p);
        p = e ? e + 1 : NULL;
    }
    return n;
}

/* One control per declared parameter. params = the layer's / director entry's JSON (changed in place). */
static bool param_controls(const char *pfx, const ScriptInfo *si, char **params) {
    if (!si || !uw_vec_len(si->params)) return false;
    bool changed = false;
    char *merged = interact_params_with_defaults(si, *params);
    yyjson_doc *doc = yyjson_read(merged, strlen(merged), 0);
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    for (size_t i = 0; i < uw_vec_len(si->params); i++) {
        const ScriptParam *sp = &si->params[i];
        yyjson_val *v = root ? yyjson_obj_get(root, sp->name) : NULL;
        const char *id = ui_fmt("%s-p%d", pfx, (int)i);
        const char *label = sp->label[0] ? sp->label : sp->name;
        if (sp->hint[0] && strcmp(sp->type, "text")) ui_prop_help(sp->hint);
        if (!strcmp(sp->type, "number")) {
            f32 x = (f32)(v && yyjson_is_num(v) ? yyjson_get_num(v) : 0);
            f32 lo = (f32)sp->min, hi = (f32)sp->max;
            f64 step = sp->step > 0 ? sp->step : (hi - lo > 50 ? 1 : 0.01);
            const char *fmt = step >= 1 ? "%.0f" : step >= 0.1 ? "%.1f" : "%.2f";
            ui_prop_begin(label);
            bool ch;
            if (hi > lo) ch = ui_slider(id, &x, lo, hi, (f32)atof(sp->def_json), fmt);
            else ch = ui_drag_float(id, &x, (f32)(step >= 1 ? 1 : 0.05), -1e9f, 1e9f, fmt);
            ui_prop_end();
            if (ch) {
                f64 q = step > 0 ? floor(x / step + 0.5) * step : x;
                if (step >= 1) q = floor(q + 0.5);
                param_set(params, sp->name, 0, q, false, NULL);
                changed = true;
            }
        } else if (!strcmp(sp->type, "bool")) {
            bool b = v && yyjson_is_bool(v) ? yyjson_get_bool(v) : false;
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 2, 2) } }) {      /* labels may be long */
                if (ui_checkbox(id, &b, label)) { param_set(params, sp->name, 1, 0, b, NULL); changed = true; }
            }
        } else if (!strcmp(sp->type, "color")) {
            UwColor c = uw_rgba(1, 1, 1, 1);
            parse_color(v && yyjson_is_str(v) ? yyjson_get_str(v) : NULL, &c);
            ui_prop_begin(label);
            if (ui_color_button(id, &c)) {
                char hex[16];
                format_color(c, hex, sizeof hex);
                param_set(params, sp->name, 2, 0, false, hex);
                changed = true;
            }
            ui_prop_end();
        } else if (!strcmp(sp->type, "choice")) {
            char opts[16][64];
            const char *items[16];
            int n = split_options(sp->options, opts), sel = 0;
            for (int k = 0; k < n; k++) { items[k] = opts[k]; if (v && yyjson_is_str(v) && !strcmp(yyjson_get_str(v), opts[k])) sel = k; }
            ui_prop_begin(label);
            if (n && ui_dropdown(id, &sel, items, n)) { param_set(params, sp->name, 2, 0, false, opts[sel]); changed = true; }
            ui_prop_end();
        } else if (!strcmp(sp->type, "image") || !strcmp(sp->type, "sound") || !strcmp(sp->type, "layer")) {
            const char *items[64];
            int n = 0, sel = 0;
            items[n++] = "（无）";
            const char *cur = v && yyjson_is_str(v) ? yyjson_get_str(v) : "";
            if (!strcmp(sp->type, "layer")) {
                for (int w = 0; w < UW_REGION_COUNT; w++)
                    for (size_t k = 0; k < uw_vec_len(E->proj->walls[w].layers) && n < 64; k++) {
                        const UwLayer *l = &E->proj->walls[w].layers[k];
                        if (!l->name || !l->name[0]) continue;
                        if (!strcmp(cur, l->name) || !strcmp(cur, l->id)) sel = n;
                        items[n++] = l->name;
                    }
            } else {
                UwAssetType t = !strcmp(sp->type, "image") ? UW_ASSET_IMAGE : UW_ASSET_AUDIO;
                for (size_t k = 0; k < uw_vec_len(E->proj->assets) && n < 64; k++) {
                    const UwAsset *a = &E->proj->assets[k];
                    if (a->type != t || !a->name) continue;
                    if (!strcmp(cur, a->name) || !strcmp(cur, a->id)) sel = n;
                    items[n++] = a->name;
                }
                if (sel == 0 && cur[0] && n < 64) { sel = n; items[n++] = cur; }      /* e.g. "lib:decor/..." */
            }
            ui_prop_begin(label);
            if (ui_dropdown(id, &sel, items, n)) { param_set(params, sp->name, 2, 0, false, sel ? items[sel] : ""); changed = true; }
            ui_prop_end();
        } else {   /* text */
            const char *cur = v && yyjson_is_str(v) ? yyjson_get_str(v) : (v && yyjson_is_num(v) ? ui_fmt("%g", yyjson_get_num(v)) : "");
            const char *key = ui_fmt("%s/%s", pfx, sp->name);
            char *buf = text_buf(key, cur, !ui_want_keyboard());     /* follows undo etc. while nobody types */
            ui_prop_begin(label);
            if (ui_text_input(id, buf, 1024, sp->hint[0] ? sp->hint : NULL)) { param_set(params, sp->name, 2, 0, false, buf); changed = true; }
            ui_prop_end();
        }
        if (sp->hint[0] && strcmp(sp->type, "text")) {      /* a row without a property line (checkbox): the (?) goes under it */
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 0, 0) } }) { ui_prop_help_flush(); }
        }
    }
    if (doc) yyjson_doc_free(doc);
    uw_free(merged);
    return changed;
}

/* ---- AI hand-off -------------------------------------------------------------------------------------------------- */
static void ask_ai(const char *script_name) {
#ifdef UW_HAS_AI
    E->ai_open = true;
    ai_panel_set_input(ui_fmt("修改互动脚本「%s」：", script_name));
#else
    UW_UNUSED(script_name);
    ui_toast(UI_TOAST_INFO, "这个版本没有内置 AI");
#endif
}

/* ---- script editor dialog -------------------------------------------------------------------------------------- */
static int err_line_of(const char *err) {
    int line = 0;
    const char *p = strstr(err ? err : "", "第 ");
    if (p && sscanf(p, "第 %d 行", &line) == 1) return line;
    return 0;
}

void editor_script_open(const char *asset_id, int line) {
    UwAsset *a = project_find_asset(E->proj, asset_id);
    if (!a || a->type != UW_ASSET_SCRIPT) return;
    if (!X.ed_buf) { X.ed_cap = UW_SCRIPT_MAX_BYTES + 1; X.ed_buf = uw_alloc((size_t)X.ed_cap); }
    bool draft = X.draft && !strcmp(X.draft_id, asset_id);
    snprintf(X.ed_buf, (size_t)X.ed_cap, "%s", draft ? X.draft : (a->code ? a->code : ""));
    if (draft) { uw_free(X.draft); X.draft = NULL; ui_toast(UI_TOAST_INFO, "已恢复上次没有保存的修改"); }
    snprintf(X.ed_id, UW_ID_LEN, "%s", asset_id);
    snprintf(X.ed_name, sizeof X.ed_name, "%s", a->name ? a->name : "script.lua");
    X.ed_dirty = draft;
    X.ed_checked = false;
    X.ed_changed_t = 0;
    X.ed_confirm_cancel = false;
    X.ed_err[0] = 0;
    X.ed_err_line = 0;
    X.ed_goto = line > 0 ? line : 1;
    X.ed_open = true;
    ui_code_editor_reset();
    ui_modal_open("ix-code");
}

static void ed_check(void) {
    const ScriptInfo *si = probe_code(X.ed_buf, X.ed_name);
    X.ed_checked = true;
    if (si->ok) { X.ed_err[0] = 0; X.ed_err_line = 0; }
    else { snprintf(X.ed_err, sizeof X.ed_err, "%s", si->error); X.ed_err_line = si->error_line ? si->error_line : err_line_of(si->error); }
}

static bool ed_save(void) {
    UwAsset *a = project_find_asset(E->proj, X.ed_id);
    if (!a) { ui_toast(UI_TOAST_ERROR, "脚本已经不在项目里了"); return false; }
    ed_check();
    char nm[64];
    unique_script_name(X.ed_name, nm, sizeof nm, a->id);
    bool renamed = !a->name || strcmp(a->name, nm);
    if (!a->code || strcmp(a->code, X.ed_buf) || renamed) {
        uw_free(a->code);
        a->code = uw_strdup(X.ed_buf);
        a->size = (i64)strlen(a->code);
        if (renamed) { uw_free(a->name); a->name = uw_strdup(nm); snprintf(X.ed_name, sizeof X.ed_name, "%s", nm); }
        editor_changed(false);
        editor_commit();
    }
    X.ed_dirty = false;
    if (X.ed_err[0]) ui_toast(UI_TOAST_WARNING, "已保存，但脚本有错误：%s", X.ed_err);
    else ui_toast(UI_TOAST_SUCCESS, "已保存「%s」", X.ed_name);
    return true;
}

static void code_dialog(void) {
    /* Esc while typing must not throw the dialog away */
    if (ui_modal_is_open("ix-code") && ui_want_keyboard() && ui_key_pressed(VK_ESCAPE)) ui_consume_key(VK_ESCAPE);
    if (!ui_modal_begin("ix-code", ui_fmt("编辑脚本 · %s", X.ed_name), 1000)) {
        if (X.ed_open) {             /* closed (title bar X / Esc) */
            X.ed_open = false;
            if (X.ed_dirty && X.ed_buf) {
                uw_free(X.draft);
                X.draft = uw_strdup(X.ed_buf);
                snprintf(X.draft_id, UW_ID_LEN, "%s", X.ed_id);
                ui_toast(UI_TOAST_INFO, "修改没有保存；再次打开这个脚本会恢复");
            }
        }
        return;
    }
    UwAsset *a = project_find_asset(E->proj, X.ed_id);
    const ScriptInfo *si_saved = probe_asset(a);
    f64 now = ui_time();
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text("文件名", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(220)), UI_FIT } } }) {
            if (ui_text_input("ix-code-name", X.ed_name, sizeof X.ed_name, "script.lua")) X.ed_dirty = true;
        }
        if (si_saved && si_saved->title[0]) ui_badge(!strcmp(si_saved->kind, "director") ? "总控脚本" : "互动组件", g_theme.panel3, g_theme.text2);
        int uses = a ? script_uses(a->id) : 0;
        if (uses) ui_text(ui_fmt("用在 %d 个图层", uses), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        ui_spacer();
        int line, col, lines;
        ui_code_editor_info(&line, &col, &lines);
        ui_text(ui_fmt("第 %d 行，第 %d 列 · 共 %d 行", line, col, lines), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
    ui_spacer_px(6);
    if (X.ed_goto > 0) { ui_code_editor_goto("ix-code-ed", X.ed_buf, X.ed_goto); X.ed_goto = 0; }
    bool save = false;
    f32 h = ui_modal_fit_h(ui_dp(560), ui_dp(150));
    if (ui_code_editor("ix-code-ed", X.ed_buf, X.ed_cap, X.ed_err_line, h, &save)) {
        X.ed_dirty = true;
        X.ed_checked = false;
        X.ed_changed_t = now;
        X.ed_confirm_cancel = false;
    }
    if (!X.ed_checked && now - X.ed_changed_t > 0.6) ed_check();
    else if (!X.ed_checked) ui_request_redraw_at(X.ed_changed_t + 0.62);
    ui_spacer_px(6);
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIT(ui_dp(22)) }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (X.ed_err[0]) {
            ui_icon(ICON_ALERT_CIRCLE, 14, g_theme.danger);
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) {
                ui_paragraph("ix-code-err", X.ed_err, FONT_MEDIUM, UI_FS_SMALL, g_theme.danger, 1.3f);
            }
            if (X.ed_err_line > 0 && ui_button_sized("ix-code-goerr", NULL, "跳到错误行", UI_BTN_GHOST, -1, 24)) X.ed_goto = X.ed_err_line;
        } else {
            ui_icon(ICON_CIRCLE_CHECK, 14, X.ed_checked ? g_theme.success : g_theme.text3);
            ui_text(X.ed_checked ? "没有发现语法错误" : "正在检查…", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            ui_spacer();
            ui_help("ix-code-keys", "Ctrl+S：保存\nTab：缩进\nCtrl+Z：撤销");
        }
    }
    if (save) ed_save();
    ui_modal_footer(); {
        if (ui_button("ix-code-ai", ICON_BOT, "让 AI 修改", UI_BTN_SECONDARY)) {
            if (X.ed_dirty) ed_save();
            ui_modal_close();
            X.ed_open = false;
            ask_ai(X.ed_name);
        }
        if (ui_button("ix-code-api", ICON_BOOK_OPEN, "接口说明", UI_BTN_GHOST)) editor_open_help();
        ui_spacer();
        if (ui_button("ix-code-cancel", NULL, X.ed_confirm_cancel ? "确定放弃修改" : (X.ed_dirty ? "取消" : "关闭"), X.ed_confirm_cancel ? UI_BTN_DANGER : UI_BTN_SECONDARY)) {
            if (X.ed_dirty && !X.ed_confirm_cancel) X.ed_confirm_cancel = true;
            else { X.ed_dirty = false; X.ed_open = false; ui_modal_close(); }
        }
        if (ui_button("ix-code-save", ICON_SAVE, "保存", UI_BTN_PRIMARY)) { if (ed_save()) { X.ed_open = false; ui_modal_close(); } }
    }
    ui_modal_end();
}

static void new_dialog(void) {
    if (!ui_modal_begin("ix-new", "新建脚本", 440)) return;
    static const char *kinds[] = { "互动组件", "总控脚本" };
    ui_segmented("ix-new-kind", &X.new_kind, kinds, NULL, 2);
    ui_spacer_px(8);
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) {
        ui_help("ix-new-desc", X.new_kind == 0 ? "互动组件放在某个区域的一个框里：自己画画面，接收落在框里的触摸。新建后会放到当前选中的区域。"
                                                    : "总控脚本负责整个项目的流程，例如待机循环、触摸后播放某段、无人操作自动返回。一个项目通常只需要一个。");
    }
    ui_spacer_px(8);
    ui_prop_begin("名称");
    bool submit = false;
    ui_text_input("ix-new-name", X.new_name, sizeof X.new_name, X.new_kind == 0 ? "例如：触摸亮星" : "例如：待机唤醒");
    if (ui_key_pressed(VK_RETURN)) { ui_consume_key(VK_RETURN); submit = true; }
    ui_prop_end();
    ui_modal_footer(); {
        ui_spacer();
        if (ui_button("ix-new-cancel", NULL, "取消", UI_BTN_SECONDARY)) ui_modal_close();
        if (ui_button("ix-new-ok", ICON_FILE_PLUS, "创建并编辑", UI_BTN_PRIMARY) || submit) {
            const char *nm = X.new_name[0] ? X.new_name : (X.new_kind == 0 ? "新组件" : "总控");
            char *code = uw_fmt(X.new_kind == 0 ? k_tpl_component : k_tpl_director, nm);
            UwId id;
            add_script_asset(nm, code, id);
            uw_free(code);
            use_script(id, true);
            ui_modal_close();
            editor_script_open(id, 1);
        }
    }
    ui_modal_end();
}

void editor_script_dialogs(void) {
    code_dialog();
    fx_code_dialog();
    screen_fx_dialog();
    new_dialog();
}

/* ---- import / export / paste -------------------------------------------------------------------------------------- */
static void import_code(const char *name, const char *text, bool use) {
    char *code = normalize_code(text);
    if (strlen(code) > UW_SCRIPT_MAX_BYTES) { ui_toast(UI_TOAST_ERROR, "「%s」超过 %d KB", name, UW_SCRIPT_MAX_BYTES / 1024); uw_free(code); return; }
    const ScriptInfo *si = probe_code(code, name);
    UwId id;
    add_script_asset(si->title[0] && (!name || !name[0]) ? si->title : (name && name[0] ? name : "粘贴的脚本"), code, id);
    uw_free(code);
    if (use) use_script(id, true);
    else editor_commit();
    UwAsset *a = project_find_asset(E->proj, id);
    if (!si->ok) ui_toast(UI_TOAST_WARNING, "已导入「%s」，但有错误：%s", a ? a->name : "", si->error);
    else ui_toast(UI_TOAST_SUCCESS, "已导入「%s」%s", a ? a->name : "", use ? (is_director(a) ? "并启用" : "并放到当前区域") : "");
}

static void action_import(void) {
    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "导入互动脚本 (.lua)", UW_FILES_SCRIPT, true);
    if (!paths) return;
    for (size_t i = 0; i < uw_vec_len(paths); i++) {
        void *data;
        size_t size;
        if (!uw_read_file(paths[i], &data, &size)) { ui_toast(UI_TOAST_ERROR, "读不了 %s", paths[i]); continue; }
        char *txt = uw_strndup((const char *)data, size);
        import_code(uw_path_filename(paths[i]), txt, true);
        uw_free(txt);
        uw_free(data);
    }
    uw_free_paths(paths);
}

static void action_paste(void) {
    char *clip = uw_clipboard_get();
    if (!clip || !clip[0]) { ui_toast(UI_TOAST_WARNING, "剪贴板里没有文字"); uw_free(clip); return; }
    char *code = extract_lua(clip);
    if (!strstr(code, "uw.") && !strstr(code, "function")) { ui_toast(UI_TOAST_WARNING, "剪贴板里的内容看起来不是互动脚本"); }
    else {
        const ScriptInfo *si = probe_code(code, "粘贴的脚本");
        import_code(si->title[0] ? si->title : "粘贴的脚本", code, true);
    }
    uw_free(code);
    uw_free(clip);
}

static void action_export(const UwAsset *a) {
    char *path = uw_dialog_save(E->win ? uw_window_hwnd(E->win) : NULL, "导出脚本", UW_FILES_SCRIPT, a->name);
    if (!path) return;
    const char *c = a->code ? a->code : "";
    if (uw_write_file(path, c, strlen(c))) ui_toast(UI_TOAST_SUCCESS, "已导出到 %s", path);
    else ui_toast(UI_TOAST_ERROR, "写入失败：%s", path);
    uw_free(path);
}

static void action_copy_guide(void) {
    char *g = interact_ai_guide();
    uw_clipboard_set(g);
    uw_free(g);
    ui_toast(UI_TOAST_SUCCESS, "已复制 AI 编程指南：粘贴给任意 AI，再说明你想要的效果；AI 写好后点「粘贴为新脚本」");
}

static void duplicate_script(const UwAsset *a) {
    char base[64];
    snprintf(base, sizeof base, "%s", a->name ? a->name : "script.lua");
    size_t l = strlen(base);
    if (l > 4 && !_stricmp(base + l - 4, ".lua")) base[l - 4] = 0;
    char *nm = uw_fmt("%s_副本", base);
    char *code = uw_strdup(a->code ? a->code : "");
    UwId id;
    add_script_asset(nm, code, id);
    uw_free(code);
    uw_free(nm);
    editor_commit();
}

static void delete_script(const char *id) {
    /* layers that use it go too (they would only show an empty box) */
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (int i = (int)uw_vec_len(E->proj->walls[w].layers) - 1; i >= 0; i--) {
            UwLayer *l = &E->proj->walls[w].layers[i];
            if (l->type == UW_LAYER_SCRIPT && !strcmp(l->asset, id)) editor_delete_layer(l->id);
        }
    editor_delete_asset(id);
    editor_commit();
}

/* ---- left panel ------------------------------------------------------------------------------------------------- */
static void group_title(const char *text, const char *extra, const char *help) {
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(26)) }, .padding = UI_PAD(4, 4, 6, 0), .childGap = (uint16_t)ui_dp(6),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text(text, FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        if (extra) ui_text(extra, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        if (help) ui_help(ui_fmt("ix-gt-%u", uw_hash_str(text)), help);
    }
}

/* the regions a component can go to, in the order people look for them */
static const UwWallId k_place_order[] = { UW_WALL_LEFT, UW_WALL_RIGHT, UW_WALL_CENTER, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT };
static const char *place_icon(UwWallId w) {
    return w == UW_WALL_LEFT || w == UW_ZONE_BAR_LEFT ? ICON_PANEL_LEFT : w == UW_WALL_RIGHT || w == UW_ZONE_BAR_RIGHT ? ICON_PANEL_RIGHT : ICON_PLUS;
}
static bool place_available(UwWallId w) { return project_wall_rect(E->proj, w).w >= 1; }

static void row_open(Clay_ElementId id, bool selected, f32 hover, f32 h_dp) {
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.id = id;
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), h_dp > 0 ? CLAY_SIZING_FIXED(ui_dp(h_dp)) : CLAY_SIZING_FIT(0) };
    d.layout.padding = UI_PAD(8, 6, 6, 6);
    d.layout.childGap = (uint16_t)ui_dp(9);
    d.layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    d.backgroundColor = ui_col(selected ? g_theme.accent_soft : ui_alpha(g_theme.panel3, hover * 0.7f));
    d.cornerRadius = UI_RADIUS_ALL(8);
    d.border = (Clay_BorderElementConfig){ ui_cola(g_theme.accent, selected ? 0.55f : 0.0f), { 1, 1, 1, 1, 0 } };
    Clay__ConfigureOpenElement(d);
}

static void icon_tile(const char *icon, UwColor c) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(30)), CLAY_SIZING_FIXED(ui_dp(30)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(ui_alpha(c, 0.14f)), .cornerRadius = UI_RADIUS_ALL(8) }) {
        ui_icon(icon, 15, c);
    }
}

static void preview_card(void) {
    int run = 0, fail = 0;
    interact_counts(status_rt(), &run, &fail);
    bool has = project_has_scripts(E->proj);
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD_ALL(10), .childGap = (uint16_t)ui_dp(7) },
           .backgroundColor = ui_col(X.live ? ui_alpha(g_theme.accent, 0.12f) : g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(10),
           .border = { ui_col(X.live ? ui_alpha(g_theme.accent, 0.6f) : g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        if (X.live) {
            if (ui_button_sized("ix-prev-stop", ICON_CIRCLE_STOP, "退出互动预览 (Esc)", UI_BTN_DANGER, -1, 34)) editor_ix_preview_stop();
        } else {
            if (ui_button_sized("ix-prev-start", ICON_POINTER, "互动预览", UI_BTN_PRIMARY, -1, 34)) editor_ix_preview_start();
        }
        ui_help("ix-prev-tip", X.live ? "现在点击画布，就像观众在触摸墙面。修改项目会自动退出预览。" : "预览时点击画布就像观众触摸墙面；视频跳转、图层变化只影响预览，不会改动项目。");
        if (has) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_icon(fail ? ICON_ALERT_TRIANGLE : ICON_ACTIVITY, 12, fail ? g_theme.danger : g_theme.success);
                ui_text(fail ? ui_fmt("运行中 %d 个 · 出错 %d 个", run, fail) : ui_fmt("运行中 %d 个脚本", run), FONT_MEDIUM, UI_FS_SMALL, fail ? g_theme.danger : g_theme.text2);
            }
        }
    }
}

static int s_comp_menu = -1;       /* built-in component whose "place on ..." menu is open */

static void components_list(void) {
    comps_load();
    group_title("内置组件", NULL, "点 +：选择放到左墙、右墙或中墙两侧。\n双击组件：直接放到当前选中的区域。\n鼠标停在组件上可以看它的说明。");
    if (!uw_vec_len(X.comps)) {
        ui_text("没有找到内置组件（assets\\interactive\\components）", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        return;
    }
    UwWallId tw = target_region();
    for (size_t i = 0; i < uw_vec_len(X.comps); i++) {
        Comp *c = &X.comps[i];
        bool dir = !strcmp(c->si.kind, "director");
        Clay_ElementId rid = ui_idi("ix-comp", (int)i);
        UiState s = ui_interact(rid, true);
        row_open(rid, false, s.hover_t, 0);
        icon_tile(dir ? ICON_WORKFLOW : ICON_MOUSE_POINTER_CLICK, dir ? g_theme.warning : g_theme.accent);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(c->si.title, FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            ui_text(dir ? "总控脚本" : "互动组件", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        const char *addid = ui_fmt("ix-comp-add-%d", (int)i);
        bool add = ui_icon_button_sized(addid, ICON_PLUS, dir ? "启用这个总控脚本" : "放到左墙 / 右墙 / 中墙两侧…", false, 26, 15);
        Clay__CloseElement();
        if (c->si.description[0]) ui_tooltip_for(rid, c->si.description);
        if (add && !dir) {              /* choose where it goes */
            s_comp_menu = (int)i;
            UwRect br = ui_rect_of(ui_id(addid));
            ui_popup_open_at("ix-comp-menu", br.x, br.y + br.h);
            add = false;
        }
        if (add || s.double_clicked) {
            char out[64];
            if (editor_add_component(c->file, -1, out, sizeof out)) {
                editor_commit();
                ui_toast(UI_TOAST_SUCCESS, dir ? "已启用「%s」" : "已把「%s」放到%s", c->si.title, project_wall_name(tw));
            }
        }
    }
}

static void component_menu(void) {
    if (!ui_popup_begin("ix-comp-menu", CLAY_ID("left"), 190)) return;
    if (s_comp_menu >= 0 && s_comp_menu < (int)uw_vec_len(X.comps)) {
        Comp *c = &X.comps[s_comp_menu];
        for (int k = 0; k < (int)UW_ARRAY_COUNT(k_place_order); k++) {
            UwWallId w = k_place_order[k];
            if (!place_available(w)) continue;
            if (ui_menu_item(ui_fmt("ixc-put-%d", k), place_icon(w), ui_fmt("放到%s", project_wall_name(w)), NULL, true)) {
                char out[64];
                if (editor_add_component(c->file, (int)w, out, sizeof out)) {
                    editor_commit();
                    ui_toast(UI_TOAST_SUCCESS, "已把「%s」放到%s", c->si.title, project_wall_name(w));
                }
            }
        }
    }
    ui_popup_end();
}

static void scripts_list(void) {
    UwProject *p = E->proj;
    int n = 0;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) if (p->assets[i].type == UW_ASSET_SCRIPT) n++;
    group_title("本项目的脚本", n ? ui_fmt("%d 个", n) : NULL, NULL);
    if (!n) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(4, 4, 0, 4) } }) {
            ui_paragraph("ix-noscr", "还没有脚本。从上面的内置组件开始，或者新建 / 导入一个，也可以让 AI 来写。", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
        }
        return;
    }
    Interact *rt = status_rt();
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        UwAsset *a = &p->assets[i];
        if (a->type != UW_ASSET_SCRIPT) continue;
        const ScriptInfo *si = probe_asset(a);
        bool dir = si && !strcmp(si->kind, "director");
        UwScriptRef *ref = dir ? director_ref(a->id) : NULL;
        int uses = dir ? 0 : script_uses(a->id);
        char err[300];
        int st = interact_status(rt, NULL, a->id, err, sizeof err);
        bool bad = (si && !si->ok) || st == 2;
        Clay_ElementId rid = ui_id(ui_fmt("ix-scr-%s", a->id));
        UiState s = ui_interact(rid, true);
        bool sel = E->sel == SEL_ASSET && !strcmp(E->sel_id, a->id);
        if (s.pressed) {
            editor_select(SEL_ASSET, UW_WALL_LEFT, a->id);
            if (dir) snprintf(X.expanded, UW_ID_LEN, "%s", strcmp(X.expanded, a->id) ? a->id : "");
        }
        if (s.double_clicked) editor_script_open(a->id, bad ? err_line_of(st == 2 ? err : si->error) : 1);
        if (s.right_clicked) { snprintf(X.menu_id, UW_ID_LEN, "%s", a->id); ui_popup_open_at("ix-scr-menu", ui_mouse()->x, ui_mouse()->y); }
        row_open(rid, sel, s.hover_t, 0);
        icon_tile(dir ? ICON_WORKFLOW : ICON_FILE_CODE, bad ? g_theme.danger : dir ? g_theme.warning : g_theme.accent);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(a->name ? a->name : "script.lua", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            const char *meta = bad ? (st == 2 ? "运行出错 · 双击查看" : "有语法错误 · 双击查看")
                             : dir ? (ref && ref->enabled ? "总控脚本 · 已启用" : "总控脚本 · 未启用")
                             : uses ? ui_fmt("互动组件 · 用在 %d 处", uses) : "互动组件 · 未使用";
            ui_text(meta, FONT_REGULAR, UI_FS_SMALL, bad ? g_theme.danger : g_theme.text3);
        }
        if (dir) {
            bool on = ref && ref->enabled;
            if (ui_toggle(ui_fmt("ix-scr-on-%s", a->id), &on)) { enable_director(a->id, on); editor_commit(); }
        }
        if (s.hover_t > 0.3f || sel) {
            if (ui_icon_button_sized(ui_fmt("ix-scr-ed-%s", a->id), ICON_PENCIL, "编辑代码", false, 24, 14)) editor_script_open(a->id, 1);
            const char *mid = ui_fmt("ix-scr-more-%s", a->id);
            if (ui_icon_button_sized(mid, ICON_ELLIPSIS, "更多", false, 24, 14)) {
                snprintf(X.menu_id, UW_ID_LEN, "%s", a->id);
                UwRect r = ui_rect_of(ui_id(mid));
                ui_popup_open_at("ix-scr-menu", r.x, r.y + r.h);
            }
        }
        Clay__CloseElement();
        if (bad) ui_tooltip_for(rid, st == 2 ? err : si->error);
        else if (si && si->description[0]) ui_tooltip_for(rid, si->description);
        /* director parameters */
        if (dir && ref && !strcmp(X.expanded, a->id) && si && uw_vec_len(si->params)) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(0, 0, 4, 8), .childGap = (uint16_t)ui_dp(4) } }) {
                if (param_controls(ui_fmt("ix-dp-%s", a->id), si, &ref->params)) editor_changed(false);
            }
        }
    }
    UwAsset *m = project_find_asset(p, X.menu_id);
    if (ui_popup_begin("ix-scr-menu", CLAY_ID("left"), 210)) {
        if (m) {
            bool dir = is_director(m);
            if (ui_menu_item("ixm-edit", ICON_PENCIL, "编辑代码", NULL, true)) editor_script_open(m->id, 1);
            if (!dir) {
                ui_menu_separator();
                for (int k = 0; k < (int)UW_ARRAY_COUNT(k_place_order); k++) {
                    UwWallId w = k_place_order[k];
                    if (!place_available(w)) continue;
                    if (ui_menu_item(ui_fmt("ixm-put-%d", k), place_icon(w), ui_fmt("放到%s", project_wall_name(w)), NULL, true)) use_script_at(m->id, w, false);
                }
                ui_menu_separator();
            }
            if (ui_menu_item("ixm-ai", ICON_BOT, "让 AI 修改", NULL, true)) ask_ai(m->name);
            ui_menu_separator();
            if (ui_menu_item("ixm-dup", ICON_COPY, "复制一份", NULL, true)) duplicate_script(m);
            if (ui_menu_item("ixm-exp", ICON_FILE_DOWN, "导出为 .lua…", NULL, true)) action_export(m);
            ui_menu_separator();
            int uses = script_uses(m->id);
            if (ui_menu_item("ixm-del", ICON_TRASH_2, uses ? ui_fmt("删除（连同 %d 个图层）", uses) : "删除", NULL, true)) delete_script(m->id);
        }
        ui_popup_end();
    }
}

static void console(void) {
    int n = interact_log_count();
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(28)) }, .padding = UI_PAD(4, 0, 6, 0), .childGap = (uint16_t)ui_dp(4),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        Clay_ElementId hid = CLAY_ID("ix-con-head");
        UiState hs = ui_interact(hid, true);
        if (hs.clicked) X.console_open = !X.console_open;
        CLAY({ .id = hid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(X.console_open ? ICON_CHEVRON_DOWN : ICON_CHEVRON_RIGHT, 12, g_theme.text3);
            ui_text("控制台", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
            if (n) ui_text(ui_fmt("%d 条", n), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        if (hs.hovered) ui_set_cursor(2);
        if (n && ui_icon_button_sized("ix-con-clear", ICON_ERASER, "清空控制台", false, 22, 13)) interact_log_clear();
    }
    if (!X.console_open) return;
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(8, 8, 6, 6), .childGap = (uint16_t)ui_dp(3) },
           .backgroundColor = ui_col(g_theme.dark ? uw_hex(0x0E1014, 1) : g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(8) }) {
        if (!n) ui_text("脚本的 print 输出和错误会显示在这里", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        int first = UW_MAX(0, n - 40);
        for (int i = first; i < n; i++) {
            const IxLogEntry *e = interact_log_get(i);
            if (!e) continue;
            UwColor c = e->level == IX_LOG_ERROR ? g_theme.danger : e->level == IX_LOG_WARN ? g_theme.warning : g_theme.text2;
            Clay_ElementId lid = ui_idi("ix-con-line", i);
            UiState ls = ui_interact(lid, true);
            const UwAsset *src = e->line > 0 ? project_find_script(E->proj, e->source) : NULL;
            CLAY({ .id = lid, .layout = { .sizing = { UI_GROW_X, UI_FIT } }, .backgroundColor = ui_col(ui_alpha(g_theme.panel3, src ? ls.hover_t * 0.6f : 0)),
                   .cornerRadius = UI_RADIUS_ALL(4) }) {
                const char *txt = e->line > 0 ? ui_fmt("[%s:%d] %s", e->source, e->line, e->text) : ui_fmt("[%s] %s", e->source, e->text);
                ui_paragraph(ui_fmt("ix-con-t%d", i), txt, FONT_REGULAR, UI_FS_SMALL, c, 1.3f);
            }
            if (src) {
                if (ls.hovered) ui_set_cursor(2);
                if (ls.clicked) editor_script_open(src->id, e->line);
            }
        }
    }
}

/* ---- sync folder: the project's scripts as .lua files for coding AIs (Cursor, VS Code, Claude Code, Codex ...) ---- */
typedef struct SyncEnt { char name[64]; u32 hash; } SyncEnt;
static struct {
    bool on;
    char dir[520];
    char path[520];            /* project file the sync belongs to ("" = unsaved) */
    f64  next_t;
    SyncEnt *ents;             /* vec: content hash of each file at the last sync */
} SY;

static SyncEnt *sync_ent(const char *name) {
    for (size_t i = 0; i < uw_vec_len(SY.ents); i++) if (!_stricmp(SY.ents[i].name, name)) return &SY.ents[i];
    return NULL;
}

static void sync_set(const char *name, u32 h) {
    SyncEnt *e = sync_ent(name);
    if (!e) {
        SyncEnt n;
        memset(&n, 0, sizeof n);
        snprintf(n.name, sizeof n.name, "%s", name);
        uw_vec_push(SY.ents, n);
        e = &SY.ents[uw_vec_len(SY.ents) - 1];
    }
    e->hash = h;
}

static char *read_text(const char *path) {
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) return NULL;
    char *raw = uw_strndup((const char *)data, size);
    uw_free(data);
    char *t = normalize_code(raw);
    uw_free(raw);
    return t;
}

static void write_text(const char *dir, const char *name, const char *text) {
    char *p = uw_path_join(dir, name);
    uw_write_file(p, text, strlen(text));
    uw_free(p);
}

static void sync_support_files(void) {
    char *guide = interact_ai_guide();
    UwStr s = { 0 };
    uw_str_append(&s,
        "# 这个文件夹是 UltraWall Studio 的互动脚本同步文件夹\n\n"
        "- 每个 `.lua` 文件就是项目里的一个互动脚本。UltraWall 每秒检查一次：在这里**保存**后，编辑器里的脚本会自动更新并重新运行；在编辑器里改了，这里的文件也会更新。\n"
        "- **新建**一个 `.lua` 文件 = 在项目里新建一个脚本（之后在 UltraWall 的「互动」分页里把它放到区域里，或启用为总控脚本）。\n"
        "- 删除文件不会删除项目里的脚本（防止误删）。\n"
        "- `uw.d.lua` 是接口的类型声明（VS Code 安装 Lua 扩展后可自动补全），不要修改，也不要在脚本里 require 它。\n"
        "- 检查语法：运行 `check.cmd`。\n"
        "- 文件使用 UTF-8 编码，缩进用 4 个空格。\n\n");
    uw_str_append(&s, guide);
    write_text(SY.dir, "AGENTS.md", s.ptr);
    uw_str_free(&s);
    uw_free(guide);
    char *decl = interact_api_luadecl();
    write_text(SY.dir, "uw.d.lua", decl);
    uw_free(decl);
    write_text(SY.dir, ".luarc.json",
               "{\n  \"runtime.version\": \"Lua 5.4\",\n  \"workspace.library\": [\".\"],\n"
               "  \"diagnostics.globals\": [\"uw\", \"self\", \"P\", \"init\", \"update\", \"draw\", \"on_pointer\", \"on_tap\", \"on_key\", \"on_event\", \"on_video\"],\n"
               "  \"runtime.builtin\": { \"io\": \"disable\", \"os\": \"disable\", \"debug\": \"disable\", \"package\": \"disable\" }\n}\n");
    char *exe = uw_exe_dir();
    char *cmd = uw_fmt("@echo off\r\nchcp 65001 >nul\r\nrem 检查本文件夹里所有互动脚本的语法\r\nfor %%%%f in (\"%%~dp0*.lua\") do (\r\n"
                       "  if /I not \"%%%%~nxf\"==\"uw.d.lua\" \"%s\\UltraWallCli.exe\" --script-check \"%%%%f\"\r\n)\r\npause\r\n", exe);
    /* uw_fmt took %%%% -> %% (cmd variables need %% inside a .cmd file) */
    write_text(SY.dir, "check.cmd", cmd);
    uw_free(cmd);
    uw_free(exe);
}

static bool sync_skip_file(const char *name) { return !_stricmp(name, "uw.d.lua"); }

static void sync_stop(void) {
    if (!SY.on) return;
    SY.on = false;
    uw_vec_free(SY.ents);
    SY.ents = NULL;
}

static void sync_start(const char *dir) {
    sync_stop();
    snprintf(SY.dir, sizeof SY.dir, "%s", dir);
    snprintf(SY.path, sizeof SY.path, "%s", E->path ? E->path : "");
    uw_mkdirs(dir);
    /* the project is the truth when the sync starts; files that exist only in the folder are imported */
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        const UwAsset *a = &E->proj->assets[i];
        if (a->type != UW_ASSET_SCRIPT || !a->name) continue;
        write_text(dir, a->name, a->code ? a->code : "");
        sync_set(a->name, uw_hash_str(a->code ? a->code : ""));
    }
    sync_support_files();
    SY.on = true;
    SY.next_t = 0;
    ui_toast(UI_TOAST_SUCCESS, "已同步到 %s：用任何编辑器或编程 AI 修改其中的 .lua 文件，保存后会自动更新", dir);
}

static void sync_tick(void) {
    if (!SY.on) return;
    if (strcmp(SY.path, E->path ? E->path : "") && SY.path[0]) { sync_stop(); ui_toast(UI_TOAST_INFO, "打开了另一个项目，已停止脚本文件夹同步"); return; }
    f64 now = uw_time_now();
    if (now < SY.next_t) { ui_request_redraw_at(SY.next_t); return; }
    SY.next_t = now + 1.0;
    ui_request_redraw_at(SY.next_t);
    if (!SY.path[0] && E->path) snprintf(SY.path, sizeof SY.path, "%s", E->path);   /* saved for the first time */
    bool changed = false;
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        UwAsset *a = &E->proj->assets[i];
        if (a->type != UW_ASSET_SCRIPT || !a->name) continue;
        u32 ah = uw_hash_str(a->code ? a->code : "");
        char *path = uw_path_join(SY.dir, a->name);
        char *ft = read_text(path);
        SyncEnt *e = sync_ent(a->name);
        if (!ft) {                                            /* new in the editor (or the file was deleted): write it */
            if (!e || e->hash != ah) { uw_write_file(path, a->code ? a->code : "", a->code ? strlen(a->code) : 0); sync_set(a->name, ah); }
        } else {
            u32 fh = uw_hash_str(ft);
            if (fh == ah) sync_set(a->name, ah);
            else if (e && e->hash == fh) {                    /* changed in the editor */
                uw_write_file(path, a->code ? a->code : "", a->code ? strlen(a->code) : 0);
                sync_set(a->name, ah);
            } else if (strlen(ft) <= UW_SCRIPT_MAX_BYTES) {    /* changed in the folder (wins when both changed) */
                bool both = e && e->hash != ah;
                uw_free(a->code);
                a->code = uw_strdup(ft);
                a->size = (i64)strlen(a->code);
                sync_set(a->name, fh);
                changed = true;
                const ScriptInfo *si = probe_code(a->code, a->name);
                if (!si->ok) ui_toast(UI_TOAST_WARNING, "已从文件夹更新 %s，但有错误：%s", a->name, si->error);
                else ui_toast(both ? UI_TOAST_WARNING : UI_TOAST_SUCCESS, both ? "%s 在编辑器和文件夹里都改了，已采用文件夹里的版本" : "已从文件夹更新 %s", a->name);
            }
            uw_free(ft);
        }
        uw_free(path);
    }
    /* files that are not scripts of the project yet */
    char *pat = uw_path_join(SY.dir, "*.lua");
    wchar_t *wp = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            char *fn = uw_wide_to_utf8(fd.cFileName);
            if (!sync_skip_file(fn) && !project_find_script(E->proj, fn) && strlen(fn) < 60) {
                char *path = uw_path_join(SY.dir, fn);
                char *ft = read_text(path);
                SyncEnt *e = sync_ent(fn);
                u32 fh = ft ? uw_hash_str(ft) : 0;
                /* a script deleted in the editor keeps its file; it comes back only when the file is edited again */
                if (ft && (!e || e->hash != fh) && strlen(ft) <= UW_SCRIPT_MAX_BYTES) {
                    UwAsset a;
                    memset(&a, 0, sizeof a);
                    project_new_id(E->proj, "S", a.id);
                    a.type = UW_ASSET_SCRIPT;
                    a.name = uw_strdup(fn);
                    a.code = uw_strdup(ft);
                    a.size = (i64)strlen(ft);
                    uw_vec_push(E->proj->assets, a);
                    sync_set(fn, fh);
                    changed = true;
                    ui_toast(UI_TOAST_SUCCESS, "文件夹里有新脚本 %s，已加入项目（在「互动」分页里把它放到区域）", fn);
                } else if (ft && !e) {
                    sync_set(fn, fh);
                }
                uw_free(ft);
                uw_free(path);
            }
            uw_free(fn);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(wp);
    uw_free(pat);
    if (changed) { editor_changed(false); editor_commit(); }
}

void editor_ix_tick(void) { if (E) sync_tick(); }
void editor_ix_sync_start(const char *dir) { if (E && dir && dir[0]) sync_start(dir); }

static void open_in_explorer(const char *dir) {
    wchar_t *w = uw_utf8_to_wide(dir);
    uw_shell_open(L"explorer.exe", w);
    uw_free(w);
}

static void action_sync(void) {
    char *dir = uw_dialog_folder(E->win ? uw_window_hwnd(E->win) : NULL, "选择用来同步互动脚本的文件夹（建议新建一个空文件夹）");
    if (!dir) return;
    sync_start(dir);
    uw_free(dir);
}

static void external_ai(void) {
    group_title("用外部 AI 编写", NULL,
                "聊天 AI（豆包、DeepSeek、ChatGPT 等）：点「复制编程指南」，发给它并说明想要的效果；再复制它的回答，点「粘贴为新脚本」。\n"
                "编程 AI（Cursor、VS Code、Claude Code、Codex 等）：点「同步到文件夹」，让 AI 直接改那个文件夹里的 .lua 文件，保存后这里自动更新；"
                "文件夹里的 AGENTS.md 是给编程 AI 的说明。");
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized("ix-guide", ICON_CLIPBOARD_COPY, "复制编程指南", UI_BTN_SECONDARY, -1, 30)) action_copy_guide();
        if (ui_button_sized("ix-paste", ICON_CLIPBOARD_PASTE, "粘贴为新脚本", UI_BTN_SECONDARY, -1, 30)) action_paste();
    }
    ui_spacer_px(2);
    if (SY.on) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(4, 4, 4, 4), .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .clip = { .horizontal = true } }) {
            ui_icon(ICON_FOLDER_SYNC, 13, g_theme.success);
            ui_text(ui_fmt("正在同步：%s", uw_path_filename(SY.dir)), FONT_MEDIUM, UI_FS_SMALL, g_theme.text2);
        }
    }
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (!SY.on) {
            if (ui_button_sized("ix-sync", ICON_FOLDER_SYNC, "同步到文件夹…", UI_BTN_SECONDARY, -1, 30)) action_sync();
        } else {
            if (ui_button_sized("ix-sync-open", ICON_FOLDER_OPEN, "打开文件夹", UI_BTN_SECONDARY, -1, 30)) open_in_explorer(SY.dir);
            if (ui_button_sized("ix-sync-stop", ICON_CIRCLE_STOP, "停止同步", UI_BTN_SECONDARY, -1, 30)) sync_stop();
        }
    }
}

void editor_panel_interact(void) {
    preview_card();
    ui_spacer_px(4);
    components_list();
    component_menu();
    ui_spacer_px(4);
    scripts_list();
    ui_spacer_px(4);
    external_ai();
    ui_spacer_px(4);
    console();
}

void editor_panel_interact_footer(void) {
    if (ui_button_sized("ix-new", ICON_FILE_PLUS, "新建脚本", UI_BTN_ACCENT_SOFT, -1, 32)) {
        X.new_name[0] = 0;
        ui_modal_open("ix-new");
    }
    if (ui_button_sized("ix-import", ICON_FILE_UP, "导入 .lua", UI_BTN_SECONDARY, -1, 32)) action_import();
}

/* ---- canvas header ------------------------------------------------------------------------------------------------- */
void editor_ix_header_controls(bool narrow) {
    if (!X.live && !project_has_scripts(E->proj)) return;
    if (X.live) {
        if (!narrow) ui_badge("互动预览中 · 点击画布 = 触摸", ui_alpha(g_theme.accent, 0.16f), g_theme.accent);
        if (ui_button_sized("cv-ix-stop", ICON_CIRCLE_STOP, "退出预览", UI_BTN_DANGER, 0, 26)) editor_ix_preview_stop();
    } else {
        if (ui_button_sized("cv-ix-start", ICON_POINTER, "互动预览", UI_BTN_ACCENT_SOFT, 0, 26)) editor_ix_preview_start();
        ui_tooltip_for(CLAY_ID("cv-ix-start"), "在画布上试用互动内容：点击画布就像观众触摸墙面");
    }
}

/* Esc ends the preview (before the editor's own shortcuts see it) */
void editor_ix_keys(void) {
    if (X.live && !ui_want_keyboard() && ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); editor_ix_preview_stop(); }
}

/* ---- inspector -------------------------------------------------------------------------------------------------------- */
bool editor_script_inspector(UwLayer *l, UwWallId w) {
    UW_UNUSED(w);
    bool changed = false;
    UwProject *p = E->proj;
    const char *names[65];
    UwId ids[64];
    int n = 0, sel = 0;
    names[n++] = "（未选择）";
    for (size_t i = 0; i < uw_vec_len(p->assets) && n < 65; i++) {
        const UwAsset *a = &p->assets[i];
        if (a->type != UW_ASSET_SCRIPT) continue;
        if (!strcmp(a->id, l->asset)) sel = n;
        snprintf(ids[n - 1], UW_ID_LEN, "%s", a->id);
        names[n++] = a->name ? a->name : a->id;
    }
    ui_prop_begin("脚本");
    if (ui_dropdown("ly-script", &sel, names, n)) {
        snprintf(l->asset, UW_ID_LEN, "%s", sel ? ids[sel - 1] : "");
        changed = true;
    }
    ui_prop_end();
    UwAsset *a = project_find_asset(p, l->asset);
    if (!a || a->type != UW_ASSET_SCRIPT) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 2, 6) } }) {
            ui_paragraph("ly-scr-none", "选择一个脚本，或者在左侧「互动」分页里新建 / 导入。", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f);
        }
        return changed;
    }
    const ScriptInfo *si = probe_asset(a);
    if (si->description[0]) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 2, 6) } }) {
            ui_help("ly-scr-desc", si->description);
        }
    }
    char err[300];
    int st = interact_status(status_rt(), l->id, NULL, err, sizeof err);
    const char *problem = !si->ok ? si->error : st == 2 ? err : NULL;
    if (problem) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 2, 8) } }) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD_ALL(9), .childGap = (uint16_t)ui_dp(6) },
                   .backgroundColor = ui_col(g_theme.danger_soft), .cornerRadius = UI_RADIUS_ALL(8) }) {
                CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    ui_icon(ICON_ALERT_CIRCLE, 13, g_theme.danger);
                    ui_text(!si->ok ? "脚本有错误" : "运行时出错，已停用", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.danger);
                }
                ui_paragraph("ly-scr-err", problem, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.35f);
                if (ui_button_sized("ly-scr-goerr", ICON_PENCIL, "查看代码", UI_BTN_SECONDARY, -1, 26)) editor_script_open(a->id, err_line_of(problem));
            }
        }
    }
    if (param_controls(ui_fmt("ly-sp-%s", l->id), si, &l->params)) changed = true;
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 6, 4), .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized("ly-scr-edit", ICON_CODE, "编辑代码", UI_BTN_SECONDARY, -1, 30)) editor_script_open(a->id, 1);
        if (ui_button_sized("ly-scr-ai", ICON_BOT, "让 AI 修改", UI_BTN_SECONDARY, -1, 30)) ask_ai(a->name);
    }
    if (l->params && strcmp(l->params, "{}") && uw_vec_len(si->params)) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 0, 4) } }) {
            if (ui_button_sized("ly-scr-reset", ICON_ROTATE_CCW, "恢复默认参数", UI_BTN_GHOST, -1, 26)) { uw_free(l->params); l->params = NULL; changed = true; }
        }
    }
    return changed;
}
