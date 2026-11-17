/* Interactive runtime: Lua sandbox, script instances, drawing, input, video control (see interact.h). */
#include "interact.h"
#include "../compose/layers.h"
#include "../ui/ui_draw.h"
#include "../font/font.h"
#include "../gfx/image.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../app/settings.h"
#include "yyjson.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lua_prelude.h"
#include <ctype.h>
#include <time.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define IX_MEM_LIMIT   ((size_t)64 << 20)   /* bytes per project */
#define IX_CALL_MS     60.0                 /* one callback (update / draw / on_tap ...) */
#define IX_LOAD_MS     1500.0               /* top level + init() */
#define IX_TICK_MS     400.0                /* the prelude's timer / tween round (each callback inside has IX_CALL_MS) */
#define IX_MAX_ERRORS  3                    /* consecutive errors before a script is switched off */

/* ---- log ----------------------------------------------------------------------------------------------------- */
#define LOG_CAP 256
static IxLogEntry g_log[LOG_CAP];
static int g_log_head, g_log_n;
static u32 g_log_serial;
static int g_log_mute;              /* > 0 while probing: syntax checks must not fill the console */

static void ix_log(IxLogLevel lv, const char *src, int line, const char *fmt, ...) {
    if (g_log_mute) return;
    IxLogEntry *e = &g_log[(g_log_head + g_log_n) % LOG_CAP];
    if (g_log_n < LOG_CAP) g_log_n++; else g_log_head = (g_log_head + 1) % LOG_CAP;
    memset(e, 0, sizeof *e);
    e->t = uw_time_now();
    e->level = lv;
    e->line = line;
    snprintf(e->source, sizeof e->source, "%s", src ? src : "");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->text, sizeof e->text, fmt, ap);
    va_end(ap);
    g_log_serial++;
    if (lv == IX_LOG_ERROR) UW_LOGW("script %s:%d: %s", e->source, line, e->text);
    else UW_LOGI("script %s: %s", e->source, e->text);
}

int interact_log_count(void) { return g_log_n; }
const IxLogEntry *interact_log_get(int i) { return i >= 0 && i < g_log_n ? &g_log[(g_log_head + i) % LOG_CAP] : NULL; }
void interact_log_clear(void) { g_log_n = 0; g_log_head = 0; g_log_serial++; }
u32 interact_log_serial(void) { return g_log_serial; }

/* ---- runtime ------------------------------------------------------------------------------------------------- */
typedef struct IxInst {
    int  uid;
    UwId layer;                /* "" = director script */
    UwId asset;
    char name[64];             /* script name (errors, log) */
    int  env;                  /* registry ref of its environment, LUA_NOREF = not loaded */
    bool failed;
    int  errors;               /* consecutive */
    u32  code_hash, params_hash;
    bool seen;
    char err[300];
    /* hit testing: box -> canvas transforms of the last draw (a linked right wall draws the layer a second time) */
    int  nxf;
    f32  xf[2][6];
    f32  w, h;
    u32  xf_frame;
    u32  order;                /* draw order of the last frame (topmost = largest) */
    int  dir_index;            /* director scripts: position in UwProject.scripts (1-based) */
} IxInst;

typedef struct IxEvent { char name[64]; char *data; } IxEvent;
typedef struct IxPtr { bool used; int id, uid, xf; f32 x0, y0, maxd; f64 t0; } IxPtr;
typedef struct IxLibImg { char key[160]; GfxTexture tex; bool failed; } IxLibImg;

struct Interact {
    lua_State *L;
    UwProject *proj;
    InteractHost host;
    InteractMode mode;
    bool probe;                /* interact_probe: only the top level of one script runs */
    size_t mem, mem_limit;
    bool limit_on;             /* memory limit only while scripts run (the runtime's own calls must not fail) */
    f64  deadline;
    bool aborting;
    char abort_msg[128];
    IxInst *insts;             /* vec */
    int  next_uid, cur_uid;
    int  G_ref, mt_ref, g_ref, pre_ref;
    f64  t;
    bool started;
    u32  frame, draw_seq;
    InteractVideo vid;
    bool have_vid;
    IxEvent *events;           /* vec: queued for the next update */
    IxPtr ptrs[16];
    int  fade_phase;           /* 1 going dark, 2 coming back */
    f64  fade_t0, fade_dur;
    int  fade_clip;
    bool fade_hold;
    f32  black;
    /* jump(clip, { after = other }): when `clip` ends, go to `other` and hold it */
    int  after_src, after_dst;
    bool after_armed;
    InteractButton buttons[16];
    int  nbuttons;
    IxLibImg *libimgs;         /* vec */
    char store_key[128];
};

static Interact *g_rts[8];
static int g_nrts;
static Interact *rt_for(const UwProject *p) {
    for (int i = 0; i < g_nrts; i++) if (g_rts[i]->proj == p) return g_rts[i];
    return NULL;
}

static Interact *IX(lua_State *L) { return *(Interact **)lua_getextraspace(L); }

static IxInst *inst_by_uid(Interact *ix, int uid) {
    for (size_t i = 0; i < uw_vec_len(ix->insts); i++) if (ix->insts[i].uid == uid) return &ix->insts[i];
    return NULL;
}
static IxInst *cur_inst(Interact *ix) { return ix->cur_uid ? inst_by_uid(ix, ix->cur_uid) : NULL; }

/* ---- sandbox limits ---------------------------------------------------------------------------------------------- */
static void *ix_alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    Interact *ix = (Interact *)ud;
    size_t old = ptr ? osize : 0;
    if (nsize == 0) {
        if (ptr) { ix->mem -= old; free(ptr); }
        return NULL;
    }
    if (ix->limit_on && nsize > old && ix->mem + (nsize - old) > ix->mem_limit) {
        if (!ix->aborting) {
            ix->aborting = true;
            snprintf(ix->abort_msg, sizeof ix->abort_msg, "脚本占用的内存超过 %d MB，已停止", (int)(ix->mem_limit >> 20));
        }
        return NULL;
    }
    void *np = realloc(ptr, nsize);
    if (!np) return NULL;
    ix->mem = ix->mem - old + nsize;
    return np;
}

static void ix_hook(lua_State *L, lua_Debug *ar) {
    UW_UNUSED(ar);
    Interact *ix = IX(L);
    if (!ix) return;
    if (!ix->aborting && ix->deadline > 0 && uw_time_now() > ix->deadline) {
        ix->aborting = true;
        snprintf(ix->abort_msg, sizeof ix->abort_msg, "运行超时：一次执行超过 %d 毫秒（可能是死循环）", (int)IX_CALL_MS);
    }
    if (ix->aborting) luaL_error(L, "%s", ix->abort_msg);
}

static int ix_msgh(lua_State *L) {
    if (!lua_isstring(L, 1)) {
        if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) return 1;
        lua_pushfstring(L, "(错误对象是 %s)", luaL_typename(L, 1));
    }
    return 1;
}

/* "name:12: message" -> line 12, message without the prefix */
static int split_error(const char *msg, const char *name, char *out, size_t n) {
    int line = 0;
    const char *p = msg;
    size_t nl = strlen(name);
    if (nl && !strncmp(p, name, nl) && p[nl] == ':' && isdigit((unsigned char)p[nl + 1])) {
        line = atoi(p + nl + 1);
        p = strchr(p + nl + 1, ':');
        p = p ? p + 1 : msg;
        while (*p == ' ') p++;
    }
    snprintf(out, n, "%s", p);
    return line;
}

static void drop_from_prelude(Interact *ix, IxInst *in);

static void inst_error(Interact *ix, IxInst *in, const char *msg, bool stopped) {
    char clean[400];
    int line = split_error(msg ? msg : "?", in ? in->name : "", clean, sizeof clean);
    ix_log(IX_LOG_ERROR, in ? in->name : "运行时", line, "%s", clean);
    if (!in) return;
    in->errors++;
    if (line) snprintf(in->err, sizeof in->err, "第 %d 行：%s", line, clean); else snprintf(in->err, sizeof in->err, "%s", clean);
    if (stopped || in->errors >= IX_MAX_ERRORS) {
        in->failed = true;
        ix_log(IX_LOG_ERROR, in->name, 0, "已停用这个脚本（%s）。修改脚本后会自动重新运行。", stopped ? "运行超时或内存超限" : "连续出错");
        drop_from_prelude(ix, in);
    }
}

/* Calls the function below `nargs` arguments on the stack as code of instance `in` (NULL: the runtime's own Lua).
   Returns the lua status; on error the error is logged and nothing is left on the stack. */
static int ix_pcall(Interact *ix, IxInst *in, int nargs, int nres, f64 ms) {
    lua_State *L = ix->L;
    int base = lua_gettop(L) - nargs;
    lua_pushcfunction(L, ix_msgh);
    lua_insert(L, base);
    int saved_uid = ix->cur_uid;
    f64 saved_dl = ix->deadline;
    bool saved_lim = ix->limit_on;
    ix->cur_uid = in ? in->uid : 0;
    f64 dl = uw_time_now() + ms / 1000.0;
    ix->deadline = saved_dl > 0 && saved_dl < dl ? saved_dl : dl;
    ix->limit_on = true;
    int rc = lua_pcall(L, nargs, nres, base);
    bool stopped = ix->aborting;
    ix->aborting = false;
    ix->limit_on = saved_lim;
    ix->deadline = saved_dl;
    ix->cur_uid = saved_uid;
    if (rc == LUA_OK) {
        lua_remove(L, base);
        return rc;
    }
    const char *msg = rc == LUA_ERRMEM ? (stopped ? ix->abort_msg : "内存不足") : lua_tostring(L, -1);
    char copy[512];
    snprintf(copy, sizeof copy, "%s", msg ? msg : "?");
    lua_settop(L, base - 1);
    inst_error(ix, in, copy, stopped);
    return rc;
}

/* ---- JSON <-> Lua -------------------------------------------------------------------------------------------------- */
static void lua_push_json(lua_State *L, yyjson_val *v, int depth) {
    if (!v || depth > 32) { lua_pushnil(L); return; }
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_BOOL: lua_pushboolean(L, yyjson_get_bool(v)); break;
    case YYJSON_TYPE_NUM:
        if (yyjson_is_int(v)) lua_pushinteger(L, (lua_Integer)yyjson_get_sint(v)); else lua_pushnumber(L, yyjson_get_num(v));
        break;
    case YYJSON_TYPE_STR: lua_pushlstring(L, yyjson_get_str(v), yyjson_get_len(v)); break;
    case YYJSON_TYPE_ARR: {
        lua_createtable(L, (int)yyjson_arr_size(v), 0);
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(v, i, n, it) { lua_push_json(L, it, depth + 1); lua_rawseti(L, -2, (lua_Integer)i + 1); }
        break;
    }
    case YYJSON_TYPE_OBJ: {
        lua_createtable(L, 0, (int)yyjson_obj_size(v));
        size_t i, n;
        yyjson_val *k, *it;
        yyjson_obj_foreach(v, i, n, k, it) { lua_push_json(L, it, depth + 1); lua_setfield(L, -2, yyjson_get_str(k)); }
        break;
    }
    default: lua_pushnil(L); break;
    }
}

static void lua_push_json_text(lua_State *L, const char *js) {
    yyjson_doc *d = js && js[0] ? yyjson_read(js, strlen(js), 0) : NULL;
    if (!d) { lua_pushnil(L); return; }
    lua_push_json(L, yyjson_doc_get_root(d), 0);
    yyjson_doc_free(d);
}

static yyjson_mut_val *lua_to_json(lua_State *L, int idx, yyjson_mut_doc *doc, int depth) {
    idx = lua_absindex(L, idx);
    switch (lua_type(L, idx)) {
    case LUA_TBOOLEAN: return yyjson_mut_bool(doc, lua_toboolean(L, idx));
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx)) return yyjson_mut_sint(doc, (i64)lua_tointeger(L, idx));
        { f64 x = lua_tonumber(L, idx); return isfinite(x) ? yyjson_mut_real(doc, x) : yyjson_mut_null(doc); }
    case LUA_TSTRING: { size_t n; const char *s = lua_tolstring(L, idx, &n); return yyjson_mut_strncpy(doc, s, n); }
    case LUA_TTABLE: {
        if (depth > 16) return yyjson_mut_null(doc);
        lua_Integer len = (lua_Integer)lua_rawlen(L, idx);
        size_t count = 0;
        lua_pushnil(L);
        while (lua_next(L, idx)) { count++; lua_pop(L, 1); }
        if (len > 0 && (size_t)len == count) {
            yyjson_mut_val *a = yyjson_mut_arr(doc);
            for (lua_Integer i = 1; i <= len; i++) {
                lua_rawgeti(L, idx, i);
                yyjson_mut_arr_append(a, lua_to_json(L, -1, doc, depth + 1));
                lua_pop(L, 1);
            }
            return a;
        }
        yyjson_mut_val *o = yyjson_mut_obj(doc);
        lua_pushnil(L);
        while (lua_next(L, idx)) {
            char key[64];
            if (lua_type(L, -2) == LUA_TSTRING) snprintf(key, sizeof key, "%s", lua_tostring(L, -2));
            else if (lua_type(L, -2) == LUA_TNUMBER) snprintf(key, sizeof key, "%g", lua_tonumber(L, -2));
            else { lua_pop(L, 1); continue; }
            yyjson_mut_obj_add(o, yyjson_mut_strcpy(doc, key), lua_to_json(L, -1, doc, depth + 1));
            lua_pop(L, 1);
        }
        return o;
    }
    default: return yyjson_mut_null(doc);
    }
}

static char *lua_to_json_text(lua_State *L, int idx) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, lua_to_json(L, idx, d, 0));
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;      /* free() */
}

/* ---- persistent store (uw.store) --------------------------------------------------------------------------------- */
static yyjson_mut_doc *g_store;
static bool g_store_dirty;
static f64 g_store_saved;

static char *store_path(void) {
    char *d = settings_dir();
    char *p = uw_path_join(d, "interactive_store.json");
    uw_free(d);
    return p;
}

static yyjson_mut_val *store_ns(const char *ns, bool create) {
    if (!g_store) {
        g_store = yyjson_mut_doc_new(NULL);
        char *p = store_path();
        void *data;
        size_t n;
        yyjson_doc *d = NULL;
        if (uw_read_file(p, &data, &n)) { d = yyjson_read((const char *)data, n, 0); uw_free(data); }
        uw_free(p);
        yyjson_mut_doc_set_root(g_store, d && yyjson_is_obj(yyjson_doc_get_root(d)) ? yyjson_val_mut_copy(g_store, yyjson_doc_get_root(d)) : yyjson_mut_obj(g_store));
        if (d) yyjson_doc_free(d);
    }
    yyjson_mut_val *root = yyjson_mut_doc_get_root(g_store);
    yyjson_mut_val *o = yyjson_mut_obj_get(root, ns);
    if (!o && create) {
        o = yyjson_mut_obj(g_store);
        yyjson_mut_obj_add(root, yyjson_mut_strcpy(g_store, ns), o);
    }
    return o;
}

static void store_flush(bool force) {
    if (!g_store || !g_store_dirty) return;
    if (!force && uw_time_now() - g_store_saved < 1.0) return;
    size_t n;
    char *js = yyjson_mut_write(g_store, YYJSON_WRITE_PRETTY_TWO_SPACES, &n);
    char *p = store_path();
    if (js) uw_write_file(p, js, n);
    free(js);
    uw_free(p);
    g_store_dirty = false;
    g_store_saved = uw_time_now();
}

/* ---- helpers -------------------------------------------------------------------------------------------------- */
static bool live(Interact *ix) { return ix->mode == IX_LIVE && !ix->probe && ix->proj; }

static int clip_by_ref(Interact *ix, lua_State *L, int idx) {
    UwProject *p = ix->proj;
    if (!p) return -1;
    int n = (int)uw_vec_len(p->clips);
    if (lua_type(L, idx) == LUA_TNUMBER) {
        int k = (int)lua_tointeger(L, idx) - 1;
        return k >= 0 && k < n ? k : -1;
    }
    const char *s = lua_tostring(L, idx);
    if (!s) return -1;
    for (int i = 0; i < n; i++) {
        if (!strcmp(p->clips[i].id, s)) return i;
        const UwAsset *a = project_find_asset(p, p->clips[i].asset);
        if (a && a->name) {
            if (!uw_stricmp(a->name, s)) return i;
            const char *dot = strrchr(a->name, '.');           /* the name without the extension works too */
            if (dot && (size_t)(dot - a->name) == strlen(s) && !_strnicmp(a->name, s, strlen(s))) return i;
        }
    }
    return -1;
}

static UwLayer *layer_by_ref(Interact *ix, const char *ref, UwWallId *wall) {
    if (!ix->proj || !ref || !ref[0]) return NULL;
    UwLayer *l = project_find_layer(ix->proj, ref, wall, NULL);
    if (l) return l;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(ix->proj->walls[w].layers); i++) {
            UwLayer *x = &ix->proj->walls[w].layers[i];
            if (x->name && !strcmp(x->name, ref)) { if (wall) *wall = (UwWallId)w; return x; }
        }
    return NULL;
}

static bool color_arg(lua_State *L, int idx, UwColor *c) {
    switch (lua_type(L, idx)) {
    case LUA_TSTRING: return refl_color_from_hex(lua_tostring(L, idx), c);
    case LUA_TNUMBER: *c = uw_hex((u32)lua_tointeger(L, idx), 1); return true;
    case LUA_TTABLE: {
        f32 v[4] = { 1, 1, 1, 1 };
        static const char *names[] = { "r", "g", "b", "a" };
        for (int i = 0; i < 4; i++) {
            lua_rawgeti(L, idx, i + 1);
            if (lua_isnumber(L, -1)) v[i] = (f32)lua_tonumber(L, -1);
            else { lua_pop(L, 1); lua_getfield(L, idx, names[i]); if (lua_isnumber(L, -1)) v[i] = (f32)lua_tonumber(L, -1); }
            lua_pop(L, 1);
        }
        *c = uw_rgba(v[0], v[1], v[2], v[3]);
        return true;
    }
    default: return false;
    }
}

static UwColor color_or(lua_State *L, int idx, UwColor def) {
    UwColor c;
    return color_arg(L, idx, &c) ? c : def;
}

/* ---- natives (N.*) -------------------------------------------------------------------------------------------------- */
static int n_current(lua_State *L) {
    Interact *ix = IX(L);
    IxInst *in = cur_inst(ix);
    if (!in || in->env == LUA_NOREF) { lua_pushnil(L); return 1; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, in->env);
    return 1;
}

static IxInst *inst_of_env(Interact *ix, lua_State *L, int idx) {
    if (!lua_istable(L, idx)) return NULL;
    lua_pushliteral(L, "__uid");
    lua_rawget(L, idx < 0 ? idx - 1 : idx);
    int uid = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    return uid ? inst_by_uid(ix, uid) : NULL;
}

static int n_alive(lua_State *L) {
    Interact *ix = IX(L);
    IxInst *in = inst_of_env(ix, L, 1);
    lua_pushboolean(L, in && !in->failed && in->env != LUA_NOREF);
    return 1;
}

static int n_invoke(lua_State *L) {
    Interact *ix = IX(L);
    IxInst *in = inst_of_env(ix, L, 1);
    if (!in || in->failed || !lua_isfunction(L, 2)) { lua_pushboolean(L, 0); return 1; }
    int nargs = lua_gettop(L) - 2;
    int top0 = lua_gettop(L);
    lua_pushvalue(L, 2);
    for (int i = 0; i < nargs; i++) lua_pushvalue(L, 3 + i);
    if (ix_pcall(ix, in, nargs, LUA_MULTRET, IX_CALL_MS) != LUA_OK) { lua_pushboolean(L, 0); return 1; }
    int nres = lua_gettop(L) - top0;
    lua_pushboolean(L, 1);
    lua_insert(L, top0 + 1);
    return nres + 1;
}

static int n_aborting(lua_State *L) { lua_pushboolean(L, IX(L)->aborting); return 1; }

static int n_log(lua_State *L) {
    Interact *ix = IX(L);
    IxInst *in = cur_inst(ix);
    int lv = (int)luaL_optinteger(L, 1, 0);
    lua_Debug ar;
    int line = 0;
    if (lua_getstack(L, 2, &ar) && lua_getinfo(L, "l", &ar)) line = ar.currentline;
    ix_log(lv == 1 ? IX_LOG_WARN : IX_LOG_INFO, in ? in->name : "运行时", line > 0 ? line : 0, "%s", luaL_optstring(L, 2, ""));
    return 0;
}

static int n_emit(lua_State *L) {
    Interact *ix = IX(L);
    if (uw_vec_len(ix->events) > 256) return luaL_error(L, "事件太多：一帧里发出的事件超过 256 个");
    IxEvent e;
    memset(&e, 0, sizeof e);
    snprintf(e.name, sizeof e.name, "%s", luaL_checkstring(L, 1));
    if (!lua_isnoneornil(L, 2)) { char *js = lua_to_json_text(L, 2); e.data = js ? uw_strdup(js) : NULL; free(js); }
    uw_vec_push(ix->events, e);
    return 0;
}

static void start_fade_jump(Interact *ix, int clip, f64 fade, bool hold) {
    ix->fade_phase = 1;
    ix->fade_t0 = ix->t;
    ix->fade_dur = UW_CLAMP(fade, 0.05, 5.0);
    ix->fade_clip = clip;
    ix->fade_hold = hold;
}

static int n_video(lua_State *L) {
    Interact *ix = IX(L);
    const char *op = luaL_checkstring(L, 1);
    if (!live(ix) || !ix->host.video) return 0;      /* editor canvas: scripts cannot move the video */
    if (!strcmp(op, "jump") || !strcmp(op, "hold")) {
        int k = clip_by_ref(ix, L, 2);
        if (k < 0) return luaL_error(L, "没有这个视频片段：%s（片段从 1 开始编号，也可以用文件名）", luaL_tolstring(L, 2, NULL));
        ix->after_src = -1;                    /* any explicit move cancels a pending "after" */
        if (!strcmp(op, "hold")) ix->host.video(ix->host.user, "hold", k, 0);
        else {
            if (!lua_isnoneornil(L, 5)) {
                int dst = lua_toboolean(L, 5) && lua_type(L, 5) == LUA_TBOOLEAN ? k : clip_by_ref(ix, L, 5);
                if (dst < 0) return luaL_error(L, "after：没有这个视频片段");
                ix->after_src = k;
                ix->after_dst = dst;
                ix->after_armed = false;
            }
            f64 fade = luaL_optnumber(L, 3, 0);
            bool hold = luaL_optinteger(L, 4, 0) != 0;
            if (fade > 0.01) start_fade_jump(ix, k, fade, hold);
            else ix->host.video(ix->host.user, "goto", k, hold ? 1 : 0);
        }
        lua_pushinteger(L, k + 1);
        return 1;
    }
    static const char *ok_ops[] = { "play", "pause", "toggle", "seek", "next", "prev", "release", "volume", "mute" };
    for (size_t i = 0; i < UW_ARRAY_COUNT(ok_ops); i++)
        if (!strcmp(op, ok_ops[i])) { ix->host.video(ix->host.user, op, luaL_optnumber(L, 2, 0), luaL_optnumber(L, 3, 0)); return 0; }
    return luaL_error(L, "未知的视频操作 %s", op);
}

static int n_clip_name(lua_State *L) {
    Interact *ix = IX(L);
    int k = clip_by_ref(ix, L, 1);
    if (k < 0) { lua_pushnil(L); return 1; }
    const UwAsset *a = project_find_asset(ix->proj, ix->proj->clips[k].asset);
    lua_pushstring(L, a && a->name ? a->name : "");
    return 1;
}

static int n_layer_find(lua_State *L) {
    Interact *ix = IX(L);
    UwLayer *l = layer_by_ref(ix, lua_tostring(L, 1), NULL);
    if (!l) { lua_pushnil(L); return 1; }
    lua_pushstring(L, l->id);
    return 1;
}

static int n_layer_list(lua_State *L) {
    Interact *ix = IX(L);
    int only = lua_isnoneornil(L, 1) ? -1 : wall_from_name(lua_tostring(L, 1));
    lua_newtable(L);
    if (!ix->proj) return 1;
    int k = 1;
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (only >= 0 && w != only) continue;
        for (size_t i = 0; i < uw_vec_len(ix->proj->walls[w].layers); i++) { lua_pushstring(L, ix->proj->walls[w].layers[i].id); lua_rawseti(L, -2, k++); }
    }
    return 1;
}

static int n_layer_get(lua_State *L) {
    Interact *ix = IX(L);
    UwWallId w = UW_WALL_LEFT;
    UwLayer *l = layer_by_ref(ix, lua_tostring(L, 1), &w);
    const char *k = luaL_checkstring(L, 2);
    if (!l) { lua_pushnil(L); return 1; }
    if (!strcmp(k, "x")) lua_pushnumber(L, l->x);
    else if (!strcmp(k, "y")) lua_pushnumber(L, l->y);
    else if (!strcmp(k, "w")) lua_pushnumber(L, l->w);
    else if (!strcmp(k, "h")) lua_pushnumber(L, l->h);
    else if (!strcmp(k, "scale")) lua_pushnumber(L, l->scale);
    else if (!strcmp(k, "rotation")) lua_pushnumber(L, l->rotation);
    else if (!strcmp(k, "opacity")) lua_pushnumber(L, l->opacity);
    else if (!strcmp(k, "visible")) lua_pushboolean(L, l->visible);
    else if (!strcmp(k, "text")) lua_pushstring(L, l->text.text ? l->text.text : "");
    else if (!strcmp(k, "name")) lua_pushstring(L, l->name ? l->name : "");
    else if (!strcmp(k, "id")) lua_pushstring(L, l->id);
    else if (!strcmp(k, "wall")) lua_pushstring(L, project_wall_name(w));
    else if (!strcmp(k, "color")) {
        char hex[10];
        refl_color_to_hex(l->type == UW_LAYER_SHAPE ? l->shape_color : l->text.color, hex);
        lua_pushstring(L, hex);
    } else lua_pushnil(L);
    return 1;
}

static int n_layer_set(lua_State *L) {
    Interact *ix = IX(L);
    UwLayer *l = layer_by_ref(ix, lua_tostring(L, 1), NULL);
    const char *k = luaL_checkstring(L, 2);
    if (!l) return luaL_error(L, "图层不存在了");
    if (!live(ix)) return 0;                         /* editor canvas: the project is not changed by scripts */
    if (!strcmp(k, "visible")) { l->visible = lua_toboolean(L, 3); return 0; }
    if (!strcmp(k, "text")) {
        if (l->type != UW_LAYER_TEXT) return luaL_error(L, "只有文字图层有 text");
        const char *s = luaL_checkstring(L, 3);
        uw_free(l->text.text);
        l->text.text = uw_strdup(s);
        return 0;
    }
    if (!strcmp(k, "color")) {
        UwColor c;
        if (!color_arg(L, 3, &c)) return luaL_error(L, "颜色写成 \"#RRGGBB\" 或 \"#RRGGBBAA\"");
        if (l->type == UW_LAYER_SHAPE) l->shape_color = c; else l->text.color = c;
        return 0;
    }
    f32 v = (f32)luaL_checknumber(L, 3);
    if (!isfinite(v)) return luaL_error(L, "%s 不能是无穷大或非数字", k);
    if (!strcmp(k, "x")) l->x = UW_CLAMP(v, -20000.0f, 20000.0f);
    else if (!strcmp(k, "y")) l->y = UW_CLAMP(v, -20000.0f, 20000.0f);
    else if (!strcmp(k, "w")) l->w = UW_CLAMP(v, 1.0f, 20000.0f);
    else if (!strcmp(k, "h")) l->h = UW_CLAMP(v, 1.0f, 20000.0f);
    else if (!strcmp(k, "scale")) l->scale = UW_CLAMP(v, 0.0f, 50.0f);
    else if (!strcmp(k, "rotation")) l->rotation = v;
    else if (!strcmp(k, "opacity")) l->opacity = UW_CLAMP(v, 0.0f, 1.0f);
    else return luaL_error(L, "图层没有可修改的属性 %s（可用：x y w h scale rotation opacity visible text color）", k);
    return 0;
}

static int n_sound(lua_State *L) {
    Interact *ix = IX(L);
    if (!live(ix) || !ix->host.sound) return 0;
    const char *name = luaL_checkstring(L, 1);
    const UwAsset *a = project_find_asset(ix->proj, name);
    for (size_t i = 0; !a && i < uw_vec_len(ix->proj->assets); i++) {
        const UwAsset *x = &ix->proj->assets[i];
        if ((x->type == UW_ASSET_AUDIO || x->type == UW_ASSET_VIDEO) && x->name && !uw_stricmp(x->name, name)) a = x;
    }
    if (!a) return luaL_error(L, "项目里没有声音素材 %s（先把音频文件导入素材）", name);
    ix->host.sound(ix->host.user, a->id, (f32)luaL_optnumber(L, 2, 1));
    return 0;
}

static int n_store_get(lua_State *L) {
    Interact *ix = IX(L);
    yyjson_mut_val *ns = store_ns(ix->store_key, false);
    yyjson_mut_val *v = ns ? yyjson_mut_obj_get(ns, luaL_checkstring(L, 1)) : NULL;
    if (!v) { lua_pushnil(L); return 1; }
    char *js = yyjson_mut_val_write(v, 0, NULL);
    lua_push_json_text(L, js);
    free(js);
    return 1;
}

static int n_store_set(lua_State *L) {
    Interact *ix = IX(L);
    const char *k = luaL_checkstring(L, 1);
    if (ix->probe || ix->mode != IX_LIVE) return 0;
    char *js = lua_to_json_text(L, 2);
    if (js && strlen(js) > 64 * 1024) { free(js); return luaL_error(L, "uw.store 每个值最多 64 KB"); }
    yyjson_mut_val *ns = store_ns(ix->store_key, true);
    yyjson_mut_obj_remove_key(ns, k);
    if (!lua_isnil(L, 2) && js) {
        yyjson_doc *d = yyjson_read(js, strlen(js), 0);
        if (d) { yyjson_mut_obj_add(ns, yyjson_mut_strcpy(g_store, k), yyjson_val_mut_copy(g_store, yyjson_doc_get_root(d))); yyjson_doc_free(d); }
    }
    free(js);
    g_store_dirty = true;
    return 0;
}

static int n_remote_button(lua_State *L) {
    Interact *ix = IX(L);
    const char *id = luaL_checkstring(L, 1);
    for (int i = 0; i < ix->nbuttons; i++) if (!strcmp(ix->buttons[i].id, id)) return 0;
    if (ix->nbuttons >= (int)UW_ARRAY_COUNT(ix->buttons)) return luaL_error(L, "遥控按钮最多 16 个");
    InteractButton *b = &ix->buttons[ix->nbuttons++];
    snprintf(b->id, sizeof b->id, "%s", id);
    snprintf(b->label, sizeof b->label, "%s", luaL_optstring(L, 2, id));
    snprintf(b->group, sizeof b->group, "%s", luaL_optstring(L, 3, ""));
    return 0;
}

static int n_clock(lua_State *L) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, st.wYear); lua_setfield(L, -2, "year");
    lua_pushinteger(L, st.wMonth); lua_setfield(L, -2, "month");
    lua_pushinteger(L, st.wDay); lua_setfield(L, -2, "day");
    lua_pushinteger(L, st.wHour); lua_setfield(L, -2, "hour");
    lua_pushinteger(L, st.wMinute); lua_setfield(L, -2, "min");
    lua_pushinteger(L, st.wSecond); lua_setfield(L, -2, "sec");
    lua_pushinteger(L, st.wMilliseconds); lua_setfield(L, -2, "ms");
    lua_pushinteger(L, st.wDayOfWeek == 0 ? 7 : st.wDayOfWeek); lua_setfield(L, -2, "wday");      /* 1 = Monday ... 7 = Sunday */
    return 1;
}

static int n_region(lua_State *L) {
    Interact *ix = IX(L);
    int w = wall_from_name(luaL_checkstring(L, 1));
    if (!ix->proj || w < 0) return 0;
    UwRect r = project_wall_rect(ix->proj, (UwWallId)w);
    lua_pushnumber(L, r.x); lua_pushnumber(L, r.y); lua_pushnumber(L, r.w); lua_pushnumber(L, r.h);
    return 4;
}

static GfxTexture *script_image(Interact *ix, LayerRes *res, const char *name);

static void native_done(Interact *ix, f64 t0);
static int n_image_size(lua_State *L) {
    Interact *ix = IX(L);
    f64 t0 = uw_time_now();
    GfxTexture *t = script_image(ix, NULL, luaL_checkstring(L, 1));
    native_done(ix, t0);
    if (!t) return 0;
    lua_pushinteger(L, t->w);
    lua_pushinteger(L, t->h);
    return 2;
}

static int text_style(const char *font, int weight) {
    UwText t;
    memset(&t, 0, sizeof t);
    t.font = (char *)(font && font[0] ? font : "Noto Sans SC");
    t.weight = weight > 0 ? weight : 500;
    return layers_font_style(&t);
}

static int n_text_width(lua_State *L) {
    const char *s = luaL_checkstring(L, 1);
    int px = (int)UW_CLAMP(luaL_optnumber(L, 2, 48), 6, 1000);
    int style = text_style(luaL_optstring(L, 3, NULL), (int)luaL_optinteger(L, 4, 500));
    lua_pushnumber(L, font_measure(style, px, s, (int)strlen(s), 0));
    return 1;
}

static int n_require(lua_State *L) {
    Interact *ix = IX(L);
    const char *name = luaL_checkstring(L, 1);
    /* cache: registry._LOADED_UW[name] */
    lua_getfield(L, LUA_REGISTRYINDEX, "uw_modules");
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setfield(L, LUA_REGISTRYINDEX, "uw_modules"); }
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    char want[96];
    snprintf(want, sizeof want, "%s.lua", name);
    const UwAsset *a = ix->proj ? project_find_script(ix->proj, name) : NULL;
    if (!a && ix->proj) a = project_find_script(ix->proj, want);
    if (!a || !a->code) return luaL_error(L, "require：项目里没有脚本 %s", name);
    if (luaL_loadbufferx(L, a->code, strlen(a->code), lua_pushfstring(L, "=%s", a->name), "t") != LUA_OK) return lua_error(L);
    lua_remove(L, -2);                                       /* the chunk name string */
    /* modules run in their own environment that sees the shared globals */
    lua_newtable(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ix->mt_ref);
    lua_setmetatable(L, -2);
    lua_setupvalue(L, -2, 1);
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 1); }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name);
    return 1;
}

/* ---- drawing (g.*) -------------------------------------------------------------------------------------------------- */
typedef struct DrawCtx {
    bool active;
    Interact *ix;
    LayerRes *res;
    f32  base_alpha, alpha;
    int  blend;
    f32  m[6];
    f32  stack[32][7];         /* matrix + alpha */
    int  sp;
    int  nclip;
} DrawCtx;
static DrawCtx g_dc;

static DrawCtx *dc(lua_State *L) {
    if (!g_dc.active) luaL_error(L, "g 只能在 draw(g) 里面使用");
    return &g_dc;
}
static void dc_apply(DrawCtx *d) {
    uidraw_set_transform(d->m);
    uidraw_set_alpha(d->base_alpha * d->alpha);
    uidraw_set_blend(d->blend);
}
static f32 num(lua_State *L, int i) { f64 v = luaL_checknumber(L, i); return isfinite(v) ? (f32)v : 0.0f; }
static f32 optnum(lua_State *L, int i, f32 def) { f64 v = luaL_optnumber(L, i, def); return isfinite(v) ? (f32)v : def; }

static int g_rect(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    uidraw_rect((UwRect){ num(L, 1), num(L, 2), num(L, 3), num(L, 4) }, color_or(L, 5, uw_rgba(1, 1, 1, 1)), ui_radius(optnum(L, 6, 0)));
    return 0;
}
static int g_border(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    uidraw_border((UwRect){ num(L, 1), num(L, 2), num(L, 3), num(L, 4) }, color_or(L, 5, uw_rgba(1, 1, 1, 1)), ui_radius(optnum(L, 7, 0)), optnum(L, 6, 2));
    return 0;
}
static int g_circle(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    f32 r = UW_MAX(num(L, 3), 0.0f);
    uidraw_rect((UwRect){ num(L, 1) - r, num(L, 2) - r, r * 2, r * 2 }, color_or(L, 4, uw_rgba(1, 1, 1, 1)), ui_radius(r));
    return 0;
}
static int g_ring(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    f32 r = UW_MAX(num(L, 3), 0.0f);
    uidraw_border((UwRect){ num(L, 1) - r, num(L, 2) - r, r * 2, r * 2 }, color_or(L, 4, uw_rgba(1, 1, 1, 1)), ui_radius(r), optnum(L, 5, 2));
    return 0;
}
static int g_line(lua_State *L) {
    DrawCtx *d = dc(L);
    f32 x0 = num(L, 1), y0 = num(L, 2), x1 = num(L, 3), y1 = num(L, 4), w = optnum(L, 6, 2);
    UwColor c = color_or(L, 5, uw_rgba(1, 1, 1, 1));
    f32 dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f) return 0;
    /* one rotated quad: m * T(x0, y0) * R(angle) */
    f32 cs = dx / len, sn = dy / len;
    f32 *m = d->m;
    f32 t[6] = { m[0] * cs + m[2] * sn, m[1] * cs + m[3] * sn, -m[0] * sn + m[2] * cs, -m[1] * sn + m[3] * cs,
                 m[0] * x0 + m[2] * y0 + m[4], m[1] * x0 + m[3] * y0 + m[5] };
    uidraw_set_transform(t);
    uidraw_set_alpha(d->base_alpha * d->alpha);
    uidraw_set_blend(d->blend);
    uidraw_rect((UwRect){ 0, -w * 0.5f, len, w }, c, ui_radius(w * 0.5f));
    return 0;
}
static int g_gradient(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    UwColor a = color_or(L, 5, uw_rgba(1, 1, 1, 1)), b = color_or(L, 6, uw_rgba(0, 0, 0, 1));
    const char *dir = luaL_optstring(L, 7, "v");
    bool h = dir[0] == 'h';
    uidraw_rect_grad4((UwRect){ num(L, 1), num(L, 2), num(L, 3), num(L, 4) }, a, h ? b : a, h ? a : b, b, ui_radius(optnum(L, 8, 0)));
    return 0;
}
static int g_glow(lua_State *L) {
    DrawCtx *d = dc(L);
    dc_apply(d);
    f32 blur = UW_MAX(optnum(L, 6, 24), 0.0f);
    uidraw_shadow((UwRect){ num(L, 1), num(L, 2), num(L, 3), num(L, 4) }, color_or(L, 5, uw_rgba(1, 1, 1, 0.6f)), optnum(L, 7, 0), blur, 0, 0, 0);
    return 0;
}

static GfxTexture *script_image(Interact *ix, LayerRes *res, const char *name) {
    if (!name || !name[0]) return NULL;
    if (!strncmp(name, "lib:", 4)) {
        for (size_t i = 0; i < uw_vec_len(ix->libimgs); i++)
            if (!strcmp(ix->libimgs[i].key, name)) return ix->libimgs[i].failed ? NULL : &ix->libimgs[i].tex;
        IxLibImg e;
        memset(&e, 0, sizeof e);
        snprintf(e.key, sizeof e.key, "%s", name);
        const char *rel = name + 4;
        if (strstr(rel, "..") || strchr(rel, ':')) e.failed = true;      /* stays inside assets\library */
        else {
            char *dir = uw_exe_dir();
            char *path = uw_fmt("%s\\assets\\library\\%s", dir, rel);
            for (char *p = path; *p; p++) if (*p == '/') *p = '\\';
            e.failed = !gfx_texture_load(&e.tex, path);
            uw_free(path);
            uw_free(dir);
        }
        uw_vec_push(ix->libimgs, e);
        return e.failed ? NULL : &ix->libimgs[uw_vec_len(ix->libimgs) - 1].tex;
    }
    if (!ix->proj || !res) return NULL;
    const UwAsset *a = project_find_asset(ix->proj, name);
    for (size_t i = 0; !a && i < uw_vec_len(ix->proj->assets); i++) {
        const UwAsset *x = &ix->proj->assets[i];
        if ((x->type == UW_ASSET_IMAGE || x->type == UW_ASSET_VIDEO) && x->name && !uw_stricmp(x->name, name)) a = x;
    }
    return a ? layers_image(res, ix->proj, a->id) : NULL;
}

static void native_done(Interact *ix, f64 t0);
static int g_image(lua_State *L) {
    DrawCtx *d = dc(L);
    f64 t0 = uw_time_now();
    GfxTexture *t = script_image(d->ix, d->res, luaL_checkstring(L, 1));
    native_done(d->ix, t0);
    if (!t || !t->srv) return 0;
    f32 x = num(L, 2), y = num(L, 3);
    f32 w = lua_isnoneornil(L, 4) ? (f32)t->w : num(L, 4), h = lua_isnoneornil(L, 5) ? (f32)t->h : num(L, 5);
    f32 a = optnum(L, 6, 1);
    const char *fit = luaL_optstring(L, 7, "stretch");
    f32 u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    if (strcmp(fit, "stretch") && t->w > 0 && t->h > 0 && w > 0 && h > 0) {
        f32 ba = w / h, ia = (f32)t->w / t->h;
        if (!strcmp(fit, "cover")) {
            if (ia > ba) { f32 k = ba / ia; u0 = 0.5f - k * 0.5f; u1 = 0.5f + k * 0.5f; }
            else { f32 k = ia / ba; v0 = 0.5f - k * 0.5f; v1 = 0.5f + k * 0.5f; }
        } else {          /* contain */
            if (ia > ba) { f32 nh = w / ia; y += (h - nh) * 0.5f; h = nh; }
            else { f32 nw = h * ia; x += (w - nw) * 0.5f; w = nw; }
        }
    }
    dc_apply(d);
    uidraw_image((UwRect){ x, y, w, h }, t->srv, u0, v0, u1, v1, a, ui_radius(optnum(L, 8, 0)));
    return 0;
}

typedef struct TextOpts { int px; UwColor color; int align, valign; const char *font; int weight; f32 spacing, line; } TextOpts;

static void text_opts(lua_State *L, int idx, TextOpts *o) {
    o->px = 48; o->color = uw_rgba(1, 1, 1, 1); o->align = 0; o->valign = 0; o->font = NULL; o->weight = 500; o->spacing = 0; o->line = 1.25f;
    if (lua_istable(L, idx)) {
        lua_getfield(L, idx, "size"); if (lua_isnumber(L, -1)) o->px = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        lua_getfield(L, idx, "color"); color_arg(L, -1, &o->color); lua_pop(L, 1);
        lua_getfield(L, idx, "align");
        if (lua_isstring(L, -1)) { const char *a = lua_tostring(L, -1); o->align = !strcmp(a, "center") ? 1 : !strcmp(a, "right") ? 2 : 0; }
        lua_pop(L, 1);
        lua_getfield(L, idx, "valign");
        if (lua_isstring(L, -1)) { const char *a = lua_tostring(L, -1); o->valign = !strcmp(a, "middle") || !strcmp(a, "center") ? 1 : !strcmp(a, "bottom") ? 2 : 0; }
        lua_pop(L, 1);
        lua_getfield(L, idx, "font"); if (lua_isstring(L, -1)) o->font = lua_tostring(L, -1); lua_pop(L, 1);   /* stays alive: the table is on the stack */
        lua_getfield(L, idx, "weight"); if (lua_isnumber(L, -1)) o->weight = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        lua_getfield(L, idx, "spacing"); if (lua_isnumber(L, -1)) o->spacing = (f32)lua_tonumber(L, -1); lua_pop(L, 1);
        lua_getfield(L, idx, "line_height"); if (lua_isnumber(L, -1)) o->line = (f32)lua_tonumber(L, -1); lua_pop(L, 1);
    } else {
        o->px = (int)luaL_optnumber(L, idx, 48);
        o->color = color_or(L, idx + 1, o->color);
        const char *a = luaL_optstring(L, idx + 2, "left");
        o->align = !strcmp(a, "center") ? 1 : !strcmp(a, "right") ? 2 : 0;
    }
    o->px = UW_CLAMP(o->px, 6, 1000);
}

/* Native work inside a script call (glyph rasterising, image decoding) must not count against the script's time limit. */
static void native_done(Interact *ix, f64 t0) { if (ix && ix->deadline > 0) ix->deadline += uw_time_now() - t0; }

/* Glyphs are rasterised per pixel size: large text is drawn at one of a few sizes (4 % apart) and scaled, so
   animated or odd sizes do not rasterise a new set of glyphs every frame. */
static int text_bucket(int px) {
    if (px <= 48) return px;
    int k = (int)lround(log((f64)px / 48.0) / log(1.04));
    return (int)lround(48.0 * pow(1.04, k));
}

static int g_text(lua_State *L) {
    DrawCtx *d = dc(L);
    f64 t0 = uw_time_now();
    size_t len;
    const char *s = luaL_tolstring(L, 1, &len);
    f32 x = num(L, 2), y = num(L, 3);
    TextOpts o;
    text_opts(L, 4, &o);
    int style = text_style(o.font, o.weight);
    int bpx = text_bucket(o.px);
    f32 k = (f32)o.px / (f32)bpx;
    f32 lh = font_line_height(style, bpx) * o.line * k, asc = font_ascent(style, bpx) * k;
    int nlines = 1;
    for (size_t i = 0; i < len; i++) if (s[i] == '\n') nlines++;
    f32 y0 = o.valign == 1 ? y - lh * nlines * 0.5f : o.valign == 2 ? y - lh * nlines : y;
    dc_apply(d);
    FontAtlas *atlas = layers_atlas(d->res);
    const f32 *m = d->m;
    const char *p = s;
    for (int li = 0; li < nlines; li++) {
        const char *e = memchr(p, '\n', len - (size_t)(p - s));
        int n = e ? (int)(e - p) : (int)(len - (size_t)(p - s));
        f32 w = font_measure(style, bpx, p, n, o.spacing / k) * k;
        f32 lx = o.align == 1 ? x - w * 0.5f : o.align == 2 ? x - w : x;
        f32 by = y0 + li * lh + asc;
        /* this line: translate to (lx, baseline), scale by k */
        f32 lm[6] = { m[0] * k, m[1] * k, m[2] * k, m[3] * k, m[0] * lx + m[2] * by + m[4], m[1] * lx + m[3] * by + m[5] };
        uidraw_set_transform(lm);
        uidraw_text_atlas(atlas, 0, 0, style, bpx, p, n, o.color, o.spacing / k);
        if (!e) break;
        p = e + 1;
    }
    uidraw_set_transform(d->m);
    native_done(d->ix, t0);
    return 0;
}

static int g_measure(lua_State *L) {
    size_t len;
    const char *s = luaL_tolstring(L, 1, &len);
    TextOpts o;
    text_opts(L, 2, &o);
    int style = text_style(o.font, o.weight);
    f32 w = 0;
    int nlines = 0;
    const char *p = s;
    for (;;) {
        const char *e = memchr(p, '\n', len - (size_t)(p - s));
        int n = e ? (int)(e - p) : (int)(len - (size_t)(p - s));
        w = UW_MAX(w, font_measure(style, o.px, p, n, o.spacing));
        nlines++;
        if (!e) break;
        p = e + 1;
    }
    lua_pushnumber(L, w);
    lua_pushnumber(L, font_line_height(style, o.px) * o.line * nlines);
    return 2;
}

static int g_push(lua_State *L) {
    DrawCtx *d = dc(L);
    if (d->sp >= 32) return luaL_error(L, "g.push 嵌套超过 32 层（是不是少了 g.pop？）");
    memcpy(d->stack[d->sp], d->m, sizeof d->m);
    d->stack[d->sp][6] = d->alpha;
    d->sp++;
    return 0;
}
static int g_pop(lua_State *L) {
    DrawCtx *d = dc(L);
    if (d->sp <= 0) return luaL_error(L, "g.pop 比 g.push 多");
    d->sp--;
    memcpy(d->m, d->stack[d->sp], sizeof d->m);
    d->alpha = d->stack[d->sp][6];
    return 0;
}
static int g_translate(lua_State *L) {
    DrawCtx *d = dc(L);
    f32 x = num(L, 1), y = num(L, 2), *m = d->m;
    m[4] += m[0] * x + m[2] * y;
    m[5] += m[1] * x + m[3] * y;
    return 0;
}
static int g_rotate(lua_State *L) {
    DrawCtx *d = dc(L);
    f32 a = num(L, 1) * UW_PI / 180.0f, cs = cosf(a), sn = sinf(a), *m = d->m;
    f32 a0 = m[0] * cs + m[2] * sn, b0 = m[1] * cs + m[3] * sn, c0 = -m[0] * sn + m[2] * cs, d0 = -m[1] * sn + m[3] * cs;
    m[0] = a0; m[1] = b0; m[2] = c0; m[3] = d0;
    return 0;
}
static int g_scale(lua_State *L) {
    DrawCtx *d = dc(L);
    f32 sx = num(L, 1), sy = optnum(L, 2, sx), *m = d->m;
    m[0] *= sx; m[1] *= sx; m[2] *= sy; m[3] *= sy;
    return 0;
}
static int g_alpha(lua_State *L) { dc(L)->alpha = UW_CLAMP(num(L, 1), 0.0f, 1.0f); return 0; }
static int g_blend(lua_State *L) {
    const char *b = luaL_checkstring(L, 1);
    dc(L)->blend = !strcmp(b, "add") ? 1 : !strcmp(b, "screen") ? 2 : !strcmp(b, "multiply") ? 3 : 0;
    return 0;
}
static int g_clip(lua_State *L) {
    DrawCtx *d = dc(L);
    f32 x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4), *m = d->m;
    f32 xs[4] = { x, x + w, x, x + w }, ys[4] = { y, y, y + h, y + h };
    f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < 4; i++) {
        f32 tx = m[0] * xs[i] + m[2] * ys[i] + m[4], ty = m[1] * xs[i] + m[3] * ys[i] + m[5];
        x0 = UW_MIN(x0, tx); y0 = UW_MIN(y0, ty); x1 = UW_MAX(x1, tx); y1 = UW_MAX(y1, ty);
    }
    if (d->nclip >= 16) return luaL_error(L, "g.clip 嵌套太多");
    uidraw_push_scissor((UwRect){ x0, y0, x1 - x0, y1 - y0 });
    d->nclip++;
    return 0;
}
static int g_unclip(lua_State *L) {
    DrawCtx *d = dc(L);
    if (d->nclip > 0) { uidraw_pop_scissor(); d->nclip--; }
    return 0;
}

static const luaL_Reg k_g_funcs[] = {
    { "rect", g_rect }, { "border", g_border }, { "circle", g_circle }, { "ring", g_ring }, { "line", g_line },
    { "gradient", g_gradient }, { "glow", g_glow }, { "image", g_image }, { "text", g_text }, { "measure", g_measure },
    { "push", g_push }, { "pop", g_pop }, { "translate", g_translate }, { "rotate", g_rotate }, { "scale", g_scale },
    { "alpha", g_alpha }, { "blend", g_blend }, { "clip", g_clip }, { "unclip", g_unclip }, { NULL, NULL },
};

static const luaL_Reg k_natives[] = {
    { "current", n_current }, { "alive", n_alive }, { "invoke", n_invoke }, { "aborting", n_aborting }, { "log", n_log },
    { "emit", n_emit }, { "video", n_video }, { "clip_name", n_clip_name }, { "layer_find", n_layer_find },
    { "layer_list", n_layer_list }, { "layer_get", n_layer_get }, { "layer_set", n_layer_set }, { "sound", n_sound },
    { "store_get", n_store_get }, { "store_set", n_store_set }, { "remote_button", n_remote_button }, { "clock", n_clock },
    { "region", n_region }, { "image_size", n_image_size }, { "text_width", n_text_width }, { "require", n_require },
    { NULL, NULL },
};

/* ---- state setup ------------------------------------------------------------------------------------------------ */
static int pc_setup(lua_State *L) {
    Interact *ix = IX(L);
    static const luaL_Reg libs[] = {
        { LUA_GNAME, luaopen_base }, { LUA_COLIBNAME, luaopen_coroutine }, { LUA_TABLIBNAME, luaopen_table },
        { LUA_STRLIBNAME, luaopen_string }, { LUA_MATHLIBNAME, luaopen_math }, { LUA_UTF8LIBNAME, luaopen_utf8 },
    };
    for (size_t i = 0; i < UW_ARRAY_COUNT(libs); i++) { luaL_requiref(L, libs[i].name, libs[i].func, 1); lua_pop(L, 1); }
    /* nothing that reads files or loads code / bytecode */
    lua_pushglobaltable(L);
    static const char *drop[] = { "dofile", "loadfile", "load", "collectgarbage" };
    for (size_t i = 0; i < UW_ARRAY_COUNT(drop); i++) { lua_pushnil(L); lua_setfield(L, -2, drop[i]); }
    lua_getfield(L, -1, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    int G = lua_gettop(L);
    lua_pushvalue(L, G);
    ix->G_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    /* metatable of every script environment: unknown names come from the shared globals */
    lua_createtable(L, 0, 1);
    lua_pushvalue(L, G);
    lua_setfield(L, -2, "__index");
    ix->mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    /* drawing table */
    luaL_newlib(L, k_g_funcs);
    ix->g_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    /* prelude */
    if (luaL_loadbufferx(L, (const char *)k_lua_prelude, sizeof k_lua_prelude - 1, "=prelude", "t") != LUA_OK) return lua_error(L);
    luaL_newlib(L, k_natives);
    lua_pushstring(L, UW_APP_VERSION);
    lua_setfield(L, -2, "version");
    lua_pushinteger(L, ix->proj ? ix->proj->canvas_w : 7680);
    lua_setfield(L, -2, "canvas_w");
    lua_pushinteger(L, ix->proj ? ix->proj->canvas_h : 1080);
    lua_setfield(L, -2, "canvas_h");
    lua_call(L, 1, 1);
    ix->pre_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

static void register_rt(Interact *ix);
static bool hook_draw(const LayerScriptDraw *d);
static void hook_overlay(LayerRes *res, const UwProject *p, GfxTarget *canvas);

static Interact *create_rt(UwProject *proj, const InteractHost *host, InteractMode mode, bool probe) {
    Interact *ix = UW_NEW(Interact);
    ix->proj = proj;
    if (host) ix->host = *host;
    ix->mode = mode;
    ix->probe = probe;
    ix->mem_limit = IX_MEM_LIMIT;
    ix->vid.clip = -1;
    ix->after_src = -1;
    snprintf(ix->store_key, sizeof ix->store_key, "%s", proj && proj->title && proj->title[0] ? proj->title : "default");
    ix->L = lua_newstate(ix_alloc, ix);
    if (!ix->L) { uw_free(ix); return NULL; }
    *(Interact **)lua_getextraspace(ix->L) = ix;
    lua_sethook(ix->L, ix_hook, LUA_MASKCOUNT, 1000);
    lua_pushcfunction(ix->L, pc_setup);
    if (lua_pcall(ix->L, 0, 0, 0) != LUA_OK) {
        UW_LOGE("interact: setup failed: %s", lua_tostring(ix->L, -1));
        lua_close(ix->L);
        uw_free(ix);
        return NULL;
    }
    if (!probe) register_rt(ix);
    return ix;
}

static void register_rt(Interact *ix) {
    g_layer_script_draw = hook_draw;
    g_layer_script_overlay = hook_overlay;
    if (g_nrts < (int)UW_ARRAY_COUNT(g_rts)) g_rts[g_nrts++] = ix;
}

Interact *interact_create(UwProject *proj, const InteractHost *host, InteractMode mode) {
    return create_rt(proj, host, mode, false);
}

InteractMode interact_mode(const Interact *ix) { return ix->mode; }

static void prelude_fn(Interact *ix, const char *name) {
    lua_rawgeti(ix->L, LUA_REGISTRYINDEX, ix->pre_ref);
    lua_getfield(ix->L, -1, name);
    lua_remove(ix->L, -2);
}

static void drop_from_prelude(Interact *ix, IxInst *in) {
    if (in->env == LUA_NOREF || ix->pre_ref == 0) return;
    prelude_fn(ix, "drop");
    lua_rawgeti(ix->L, LUA_REGISTRYINDEX, in->env);
    ix_pcall(ix, NULL, 1, 0, IX_TICK_MS);
}

static void inst_unload(Interact *ix, IxInst *in) {
    drop_from_prelude(ix, in);
    if (in->env != LUA_NOREF) luaL_unref(ix->L, LUA_REGISTRYINDEX, in->env);
    in->env = LUA_NOREF;
    for (int i = 0; i < 16; i++) if (ix->ptrs[i].used && ix->ptrs[i].uid == in->uid) ix->ptrs[i].used = false;
}

void interact_destroy(Interact *ix) {
    if (!ix) return;
    for (int i = 0; i < g_nrts; i++) if (g_rts[i] == ix) { g_rts[i] = g_rts[--g_nrts]; break; }
    lua_close(ix->L);
    for (size_t i = 0; i < uw_vec_len(ix->events); i++) uw_free(ix->events[i].data);
    uw_vec_free(ix->events);
    uw_vec_free(ix->insts);
    for (size_t i = 0; i < uw_vec_len(ix->libimgs); i++) gfx_texture_release(&ix->libimgs[i].tex);
    uw_vec_free(ix->libimgs);
    store_flush(true);
    uw_free(ix);
}

void interact_set_project(Interact *ix, UwProject *proj) { if (ix) ix->proj = proj; }

/* ---- instances -------------------------------------------------------------------------------------------------- */
/* Loads the instance's code into a fresh environment and runs its top level (+ init() unless probing). */
static void inst_load(Interact *ix, IxInst *in, const UwAsset *a, const char *params_json, UwWallId wall, const UwLayer *l) {
    lua_State *L = ix->L;
    in->failed = false;
    in->errors = 0;
    in->err[0] = 0;
    in->code_hash = a && a->code ? uw_hash_str(a->code) : 0;
    in->params_hash = uw_hash_str(params_json ? params_json : "");
    if (!a || a->type != UW_ASSET_SCRIPT) {
        in->failed = true;
        snprintf(in->err, sizeof in->err, "%s", a ? "选择的素材不是脚本" : "还没有选择脚本");
        return;
    }
    if (a->code && strlen(a->code) > UW_SCRIPT_MAX_BYTES) {
        in->failed = true;
        snprintf(in->err, sizeof in->err, "脚本超过 %d KB", UW_SCRIPT_MAX_BYTES / 1024);
        ix_log(IX_LOG_ERROR, in->name, 0, "%s", in->err);
        return;
    }
    /* environment */
    lua_createtable(L, 0, 8);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ix->mt_ref);
    lua_setmetatable(L, -2);
    lua_pushinteger(L, in->uid);
    lua_setfield(L, -2, "__uid");
    lua_newtable(L);
    lua_setfield(L, -2, "__params");
    lua_push_json_text(L, params_json);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); }
    lua_setfield(L, -2, "P");
    lua_createtable(L, 0, 6);
    lua_pushstring(L, in->layer[0] ? in->layer : "");
    lua_setfield(L, -2, "id");
    lua_pushstring(L, l && l->name ? l->name : in->name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, l ? ENUM_WALL[UW_CLAMP((int)wall, 0, UW_REGION_COUNT - 1)] : "");
    lua_setfield(L, -2, "wall");
    lua_pushnumber(L, l ? l->w : (ix->proj ? ix->proj->canvas_w : 7680));
    lua_setfield(L, -2, "w");
    lua_pushnumber(L, l ? l->h : (ix->proj ? ix->proj->canvas_h : 1080));
    lua_setfield(L, -2, "h");
    lua_pushboolean(L, l == NULL);
    lua_setfield(L, -2, "director");
    lua_setfield(L, -2, "self");
    in->env = luaL_ref(L, LUA_REGISTRYINDEX);
    /* code */
    char chunk[80];
    snprintf(chunk, sizeof chunk, "=%s", in->name);
    const char *code = a->code ? a->code : "";
    if (luaL_loadbufferx(L, code, strlen(code), chunk, "t") != LUA_OK) {
        char msg[512];
        snprintf(msg, sizeof msg, "%s", lua_tostring(L, -1));
        lua_pop(L, 1);
        inst_error(ix, in, msg, false);
        in->failed = true;
        return;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, in->env);
    lua_setupvalue(L, -2, 1);
    if (ix_pcall(ix, in, 0, 0, IX_LOAD_MS) != LUA_OK) { in->failed = true; return; }
    if (ix->probe) return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, in->env);
    lua_getfield(L, -1, "init");
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) { if (ix_pcall(ix, in, 0, 0, IX_LOAD_MS) != LUA_OK && in->errors) in->failed = true; }
    else lua_pop(L, 1);
}

static IxInst *inst_new(Interact *ix, const char *layer, const UwAsset *a) {
    IxInst in;
    memset(&in, 0, sizeof in);
    in.uid = ++ix->next_uid;
    in.env = LUA_NOREF;
    snprintf(in.layer, UW_ID_LEN, "%s", layer ? layer : "");
    snprintf(in.asset, UW_ID_LEN, "%s", a ? a->id : "");
    snprintf(in.name, sizeof in.name, "%s", a && a->name && a->name[0] ? a->name : "脚本");
    uw_vec_push(ix->insts, in);
    return &ix->insts[uw_vec_len(ix->insts) - 1];
}

static void sync_one(Interact *ix, const char *layer_id, const char *asset_id, const char *params, UwWallId wall, const UwLayer *l, int director_idx) {
    const UwAsset *a = project_find_asset(ix->proj, asset_id);
    u32 ch = a && a->code ? uw_hash_str(a->code) : 0, ph = uw_hash_str(params ? params : "");
    IxInst *in = NULL;
    for (size_t i = 0; i < uw_vec_len(ix->insts); i++) {
        IxInst *x = &ix->insts[i];
        if (x->seen) continue;
        if (layer_id ? !strcmp(x->layer, layer_id) : (!x->layer[0] && !strcmp(x->asset, asset_id) && x->dir_index == director_idx)) { in = x; break; }
    }
    bool fresh = false;
    if (!in) { in = inst_new(ix, layer_id, a); fresh = true; if (!layer_id) in->dir_index = director_idx; }
    in->seen = true;
    bool changed = fresh || strcmp(in->asset, a ? a->id : "") || in->code_hash != ch || in->params_hash != ph;
    if (!changed) return;
    int uid = in->uid;
    if (!fresh) inst_unload(ix, in);
    snprintf(in->asset, UW_ID_LEN, "%s", a ? a->id : "");
    snprintf(in->name, sizeof in->name, "%s", a && a->name && a->name[0] ? a->name : "脚本");
    inst_load(ix, in, a, params, wall, l);
    in = inst_by_uid(ix, uid);           /* the vec may have moved while scripts ran */
    if (in && !fresh && !in->failed) ix_log(IX_LOG_INFO, in->name, 0, "已重新加载");
}

static void sync_instances(Interact *ix) {
    if (!ix->proj) return;
    for (size_t i = 0; i < uw_vec_len(ix->insts); i++) ix->insts[i].seen = false;
    UwProject *p = ix->proj;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) {
            const UwLayer *l = &p->walls[w].layers[i];
            if (l->type != UW_LAYER_SCRIPT) continue;
            UwId lid;
            snprintf(lid, UW_ID_LEN, "%s", l->id);
            sync_one(ix, lid, l->asset, l->params, (UwWallId)w, l, 0);
            p = ix->proj;                 /* scripts do not replace the project, but keep the pointer fresh */
        }
    for (size_t i = 0; i < uw_vec_len(p->scripts); i++) {
        if (!p->scripts[i].enabled) continue;
        UwId aid;
        snprintf(aid, UW_ID_LEN, "%s", p->scripts[i].asset);
        sync_one(ix, NULL, aid, p->scripts[i].params, UW_WALL_CENTER, NULL, (int)i + 1);
    }
    for (size_t i = 0; i < uw_vec_len(ix->insts);) {
        if (ix->insts[i].seen) { i++; continue; }
        inst_unload(ix, &ix->insts[i]);
        uw_vec_remove(ix->insts, i);
    }
}

/* push env.<fn> of an instance; false (nothing pushed) when the instance has no such function */
static bool get_cb(Interact *ix, IxInst *in, const char *fn) {
    if (!in || in->failed || in->env == LUA_NOREF) return false;
    lua_rawgeti(ix->L, LUA_REGISTRYINDEX, in->env);
    lua_pushstring(ix->L, fn);
    lua_rawget(ix->L, -2);                /* only the script's own functions, not globals of the same name */
    lua_remove(ix->L, -2);
    if (lua_isfunction(ix->L, -1)) return true;
    lua_pop(ix->L, 1);
    return false;
}

static void call_all(Interact *ix, const char *fn, void (*push)(Interact *, void *), void *u, int nargs) {
    int n = (int)uw_vec_len(ix->insts);
    for (int i = 0; i < n && i < (int)uw_vec_len(ix->insts); i++) {
        IxInst *in = &ix->insts[i];
        int uid = in->uid;
        if (!get_cb(ix, in, fn)) continue;
        push(ix, u);
        if (ix_pcall(ix, in, nargs, 0, IX_CALL_MS) == LUA_OK) { IxInst *x = inst_by_uid(ix, uid); if (x) x->errors = 0; }
    }
}

/* ---- per frame ------------------------------------------------------------------------------------------------------- */
static void push_dt(Interact *ix, void *u) { lua_pushnumber(ix->L, *(f64 *)u); }

typedef struct VidEv { const char *type; int clip, prev; i64 loops; } VidEv;
static void push_video_event(Interact *ix, void *u) {
    VidEv *e = (VidEv *)u;
    lua_State *L = ix->L;
    lua_createtable(L, 0, 4);
    lua_pushstring(L, e->type); lua_setfield(L, -2, "type");
    lua_pushinteger(L, e->clip); lua_setfield(L, -2, "clip");
    lua_pushinteger(L, e->prev); lua_setfield(L, -2, "prev");
    lua_pushinteger(L, e->loops); lua_setfield(L, -2, "loops");
}

static void video_event(Interact *ix, VidEv *e) {
    call_all(ix, "on_video", push_video_event, e, 1);
    prelude_fn(ix, "video_event");
    push_video_event(ix, e);
    ix_pcall(ix, NULL, 1, 0, IX_TICK_MS);
}

typedef struct NamedEv { const char *name; const char *data; } NamedEv;
static void push_named(Interact *ix, void *u) {
    NamedEv *e = (NamedEv *)u;
    lua_pushstring(ix->L, e->name);
    lua_push_json_text(ix->L, e->data);
}

static void deliver_event(Interact *ix, const char *name, const char *data) {
    NamedEv e = { name, data };
    call_all(ix, "on_event", push_named, &e, 2);
    prelude_fn(ix, "dispatch");
    push_named(ix, &e);
    ix_pcall(ix, NULL, 2, 0, IX_TICK_MS);
}

void interact_update(Interact *ix, f64 t) {
    if (!ix || ix->probe) return;
    lua_State *L = ix->L;
    f64 dt = ix->started ? UW_CLAMP(t - ix->t, 0.0, 0.25) : 0.0;
    ix->t = t;
    ix->started = true;
    ix->frame++;
    sync_instances(ix);
    /* video state + events */
    InteractVideo v;
    memset(&v, 0, sizeof v);
    v.clip = -1;
    v.hold = -1;
    if (ix->host.video_status) ix->host.video_status(ix->host.user, &v);
    prelude_fn(ix, "set_video");
    lua_pushnumber(L, v.time);
    lua_pushnumber(L, v.duration);
    lua_pushinteger(L, v.clip + 1);
    lua_pushinteger(L, v.clip_count);
    lua_pushboolean(L, v.playing);
    lua_pushinteger(L, v.loop_count);
    lua_pushinteger(L, v.hold + 1);
    ix_pcall(ix, NULL, 7, 0, IX_TICK_MS);
    if (ix->have_vid && live(ix)) {
        if (v.clip != ix->vid.clip && v.clip >= 0) { VidEv e = { "clip", v.clip + 1, ix->vid.clip + 1, v.loop_count }; video_event(ix, &e); }
        else if (v.loop_count > ix->vid.loop_count) { VidEv e = { "loop", v.clip + 1, v.clip + 1, v.loop_count }; video_event(ix, &e); }
    }
    ix->vid = v;
    ix->have_vid = true;
    /* "after": leave the clip just before the next one would start (no flash of the next clip, no transition) */
    if (ix->after_src >= 0 && live(ix) && ix->host.video && ix->fade_phase == 0) {
        int k = ix->after_src, n = (int)uw_vec_len(ix->proj->clips);
        if (k >= n) ix->after_src = -1;
        else if (v.clip == k) {
            ix->after_armed = true;
            f64 next = k + 1 < n ? project_clip_start(ix->proj, k + 1) : project_timeline_duration(ix->proj);
            if (v.time >= next - 0.08) { ix->host.video(ix->host.user, "goto", ix->after_dst, 1); ix->after_src = -1; }
        } else if (ix->after_armed) {          /* it moved on between two frames */
            ix->host.video(ix->host.user, "goto", ix->after_dst, 1);
            ix->after_src = -1;
        }
    }
    /* jump with a fade to black */
    if (ix->fade_phase == 1) {
        f32 k = (f32)((t - ix->fade_t0) / ix->fade_dur);
        ix->black = UW_MIN(k, 1.0f);
        if (k >= 1.0f) {
            if (ix->host.video) ix->host.video(ix->host.user, "goto", ix->fade_clip, ix->fade_hold ? 1 : 0);
            ix->fade_phase = 2;
            ix->fade_t0 = t + 0.15;                    /* a moment for the decoder at the new position */
        }
    } else if (ix->fade_phase == 2) {
        f32 k = (f32)((t - ix->fade_t0) / ix->fade_dur);
        ix->black = 1.0f - UW_CLAMP(k, 0.0f, 1.0f);
        if (k >= 1.0f) { ix->fade_phase = 0; ix->black = 0; }
    }
    /* queued events (uw.emit, remote buttons) */
    IxEvent *evs = ix->events;
    ix->events = NULL;
    for (size_t i = 0; i < uw_vec_len(evs); i++) { deliver_event(ix, evs[i].name, evs[i].data); uw_free(evs[i].data); }
    uw_vec_free(evs);
    /* timers, coroutines, tweens */
    prelude_fn(ix, "tick");
    lua_pushnumber(L, t);
    lua_pushnumber(L, dt);
    ix_pcall(ix, NULL, 2, 0, IX_TICK_MS);
    /* update(dt) */
    call_all(ix, "update", push_dt, &dt, 1);
    store_flush(false);
}

f32 interact_black(const Interact *ix) { return ix ? ix->black : 0.0f; }

/* ---- input ------------------------------------------------------------------------------------------------------------- */
static bool inv_xf(const f32 *m, f32 cx, f32 cy, f32 *x, f32 *y) {
    f32 det = m[0] * m[3] - m[1] * m[2];
    if (fabsf(det) < 1e-9f) return false;
    f32 px = cx - m[4], py = cy - m[5];
    *x = (m[3] * px - m[2] * py) / det;
    *y = (-m[1] * px + m[0] * py) / det;
    return true;
}

typedef struct PtrEv { const char *phase; int id; f32 x, y, cx, cy; } PtrEv;
static void push_ptr(Interact *ix, void *u) {
    PtrEv *e = (PtrEv *)u;
    lua_State *L = ix->L;
    lua_createtable(L, 0, 6);
    lua_pushstring(L, e->phase); lua_setfield(L, -2, "phase");
    lua_pushinteger(L, e->id); lua_setfield(L, -2, "id");
    lua_pushnumber(L, e->x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, e->y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, e->cx); lua_setfield(L, -2, "cx");
    lua_pushnumber(L, e->cy); lua_setfield(L, -2, "cy");
}

static bool send_ptr(Interact *ix, IxInst *in, const char *fn, PtrEv *e) {
    if (!get_cb(ix, in, fn)) return false;
    push_ptr(ix, e);
    ix_pcall(ix, in, 1, 0, IX_CALL_MS);
    return true;
}

bool interact_pointer(Interact *ix, int id, int phase, f32 cx, f32 cy) {
    if (!ix || !live(ix)) return false;
    static const char *names[] = { "down", "move", "up", "cancel" };
    phase = UW_CLAMP(phase, 0, 3);
    IxPtr *pt = NULL;
    for (int i = 0; i < 16; i++) if (ix->ptrs[i].used && ix->ptrs[i].id == id) pt = &ix->ptrs[i];
    if (phase == 0) {
        if (pt) pt->used = false;
        /* topmost component under the point (drawn in the last two frames) */
        IxInst *best = NULL;
        int best_xf = 0;
        for (size_t i = 0; i < uw_vec_len(ix->insts); i++) {
            IxInst *in = &ix->insts[i];
            if (!in->layer[0] || in->failed || in->env == LUA_NOREF || in->xf_frame + 2 < ix->frame) continue;
            for (int k = 0; k < in->nxf; k++) {
                f32 x, y;
                if (inv_xf(in->xf[k], cx, cy, &x, &y) && x >= 0 && y >= 0 && x <= in->w && y <= in->h && (!best || in->order > best->order)) { best = in; best_xf = k; }
            }
        }
        /* every finger-down, wherever it lands: uw.on("touch", fn) (directors: "is anybody there?") */
        prelude_fn(ix, "dispatch");
        lua_pushstring(ix->L, "touch");
        lua_createtable(ix->L, 0, 3);
        lua_pushnumber(ix->L, cx); lua_setfield(ix->L, -2, "x");
        lua_pushnumber(ix->L, cy); lua_setfield(ix->L, -2, "y");
        lua_pushinteger(ix->L, id); lua_setfield(ix->L, -2, "id");
        ix_pcall(ix, NULL, 2, 0, IX_TICK_MS);
        for (int i = 0; i < 16; i++) if (!ix->ptrs[i].used) { pt = &ix->ptrs[i]; break; }
        if (!pt) return false;
        memset(pt, 0, sizeof *pt);
        pt->used = true;
        pt->id = id;
        pt->uid = best ? best->uid : 0;
        pt->xf = best_xf;
        pt->x0 = cx;
        pt->y0 = cy;
        pt->t0 = uw_time_now();
    }
    if (!pt) return false;
    pt->maxd = UW_MAX(pt->maxd, sqrtf((cx - pt->x0) * (cx - pt->x0) + (cy - pt->y0) * (cy - pt->y0)));
    bool handled = false;
    IxInst *target = pt->uid ? inst_by_uid(ix, pt->uid) : NULL;
    if (target) {
        PtrEv e = { names[phase], id, cx, cy, cx, cy };
        if (pt->xf < target->nxf) inv_xf(target->xf[pt->xf], cx, cy, &e.x, &e.y);
        int uid = target->uid;
        handled = send_ptr(ix, target, "on_pointer", &e) || true;
        target = inst_by_uid(ix, uid);
        if (phase == 2 && target && pt->maxd < 40 && uw_time_now() - pt->t0 < 0.8) { e.phase = "tap"; send_ptr(ix, target, "on_tap", &e); }
    } else {
        /* nothing under the finger: director scripts get it in canvas pixels */
        PtrEv e = { names[phase], id, cx, cy, cx, cy };
        for (size_t i = 0; i < uw_vec_len(ix->insts); i++) {
            IxInst *in = &ix->insts[i];
            if (in->layer[0]) continue;
            int uid = in->uid;
            handled |= send_ptr(ix, in, "on_pointer", &e);
            in = inst_by_uid(ix, uid);
            if (phase == 2 && in && pt->maxd < 40 && uw_time_now() - pt->t0 < 0.8) { PtrEv t = e; t.phase = "tap"; handled |= send_ptr(ix, in, "on_tap", &t); }
        }
    }
    if (phase >= 2) pt->used = false;
    return handled;
}

static const char *key_name(int vk, char *buf, size_t n) {
    if (vk >= 'A' && vk <= 'Z') { snprintf(buf, n, "%c", vk - 'A' + 'a'); return buf; }
    if (vk >= '0' && vk <= '9') { snprintf(buf, n, "%c", vk); return buf; }
    if (vk >= VK_F1 && vk <= VK_F12) { snprintf(buf, n, "f%d", vk - VK_F1 + 1); return buf; }
    switch (vk) {
    case VK_SPACE: return "space"; case VK_RETURN: return "enter"; case VK_ESCAPE: return "escape"; case VK_TAB: return "tab";
    case VK_LEFT: return "left"; case VK_RIGHT: return "right"; case VK_UP: return "up"; case VK_DOWN: return "down";
    case VK_BACK: return "backspace"; case VK_PRIOR: return "pageup"; case VK_NEXT: return "pagedown"; case VK_HOME: return "home"; case VK_END: return "end";
    default: snprintf(buf, n, "vk%d", vk); return buf;
    }
}

typedef struct KeyEv { const char *key; bool down; } KeyEv;
static void push_key(Interact *ix, void *u) {
    KeyEv *e = (KeyEv *)u;
    lua_createtable(ix->L, 0, 2);
    lua_pushstring(ix->L, e->key); lua_setfield(ix->L, -2, "key");
    lua_pushboolean(ix->L, e->down); lua_setfield(ix->L, -2, "down");
}

void interact_key(Interact *ix, int vk, bool down) {
    if (!ix || !live(ix)) return;
    char buf[16];
    KeyEv e = { key_name(vk, buf, sizeof buf), down };
    call_all(ix, "on_key", push_key, &e, 1);
}

void interact_event(Interact *ix, const char *name, const char *data_json) {
    if (!ix || !name || !name[0]) return;
    IxEvent e;
    memset(&e, 0, sizeof e);
    snprintf(e.name, sizeof e.name, "%s", name);
    e.data = data_json ? uw_strdup(data_json) : NULL;
    uw_vec_push(ix->events, e);
}

void interact_counts(const Interact *ix, int *running, int *failed) {
    int r = 0, f = 0;
    for (size_t i = 0; ix && i < uw_vec_len(ix->insts); i++) { if (ix->insts[i].failed) f++; else if (ix->insts[i].env != LUA_NOREF) r++; }
    if (running) *running = r;
    if (failed) *failed = f;
}

int interact_status(const Interact *ix, const char *layer_id, const char *asset_id, char *err, size_t errn) {
    int st = 0;
    if (err && errn) err[0] = 0;
    for (size_t i = 0; ix && i < uw_vec_len(ix->insts); i++) {
        const IxInst *in = &ix->insts[i];
        if (layer_id ? strcmp(in->layer, layer_id) : (!asset_id || strcmp(in->asset, asset_id))) continue;
        int s = in->failed ? 2 : in->env != LUA_NOREF ? 1 : 0;
        if (s == 2 && st != 2 && err && errn) snprintf(err, errn, "%s", in->err);
        st = UW_MAX(st, s);
    }
    return st;
}

int interact_buttons(const Interact *ix, InteractButton *out, int max) {
    int n = 0;
    for (int i = 0; ix && i < ix->nbuttons && n < max; i++) out[n++] = ix->buttons[i];
    return n;
}

/* ---- drawing hooks ------------------------------------------------------------------------------------------------ */
static void begin_draw(Interact *ix, LayerRes *res, const f32 *m, f32 opacity) {
    memset(&g_dc, 0, sizeof g_dc);
    g_dc.active = true;
    g_dc.ix = ix;
    g_dc.res = res;
    g_dc.base_alpha = opacity;
    g_dc.alpha = 1.0f;
    memcpy(g_dc.m, m, sizeof g_dc.m);
}

static void end_draw(void) {
    while (g_dc.nclip > 0) { uidraw_pop_scissor(); g_dc.nclip--; }
    g_dc.active = false;
    uidraw_set_transform(NULL);
    uidraw_set_alpha(1.0f);
    uidraw_set_blend(0);
}

static void set_g_size(Interact *ix, f32 w, f32 h) {
    lua_rawgeti(ix->L, LUA_REGISTRYINDEX, ix->g_ref);
    lua_pushnumber(ix->L, w);
    lua_setfield(ix->L, -2, "w");
    lua_pushnumber(ix->L, h);
    lua_setfield(ix->L, -2, "h");
}

static bool hook_draw(const LayerScriptDraw *d) {
    Interact *ix = rt_for(d->proj);
    if (!ix) return false;
    IxInst *in = NULL;
    for (size_t i = 0; i < uw_vec_len(ix->insts); i++) if (!strcmp(ix->insts[i].layer, d->layer->id)) in = &ix->insts[i];
    if (!in) return false;
    if (in->failed || in->env == LUA_NOREF) return ix->mode == IX_LIVE;      /* on the wall nothing, in the editor the placeholder */
    if (in->xf_frame != ix->frame) { in->nxf = 0; in->xf_frame = ix->frame; }
    if (in->nxf < 2) memcpy(in->xf[in->nxf++], d->m, sizeof d->m);
    in->w = d->w;
    in->h = d->h;
    in->order = ++ix->draw_seq;
    int uid = in->uid;
    /* self.w / self.h follow the layer box */
    lua_rawgeti(ix->L, LUA_REGISTRYINDEX, in->env);
    lua_getfield(ix->L, -1, "self");
    if (lua_istable(ix->L, -1)) {
        lua_pushnumber(ix->L, d->w); lua_setfield(ix->L, -2, "w");
        lua_pushnumber(ix->L, d->h); lua_setfield(ix->L, -2, "h");
    }
    lua_pop(ix->L, 2);
    if (!get_cb(ix, in, "draw")) return true;
    set_g_size(ix, d->w, d->h);          /* leaves g on the stack: the argument */
    begin_draw(ix, d->res, d->m, d->opacity);
    if (ix_pcall(ix, in, 1, 0, IX_CALL_MS) == LUA_OK) { IxInst *x = inst_by_uid(ix, uid); if (x) x->errors = 0; }
    end_draw();
    return true;
}

static void hook_overlay(LayerRes *res, const UwProject *p, GfxTarget *canvas) {
    Interact *ix = rt_for(p);
    if (!ix) return;
    static const f32 ident[6] = { 1, 0, 0, 1, 0, 0 };
    for (size_t i = 0; i < uw_vec_len(ix->insts); i++) {
        IxInst *in = &ix->insts[i];
        if (in->layer[0] || !get_cb(ix, in, "draw")) continue;
        int uid = in->uid;
        set_g_size(ix, (f32)canvas->w, (f32)canvas->h);
        begin_draw(ix, res, ident, 1.0f);
        if (ix_pcall(ix, in, 1, 0, IX_CALL_MS) == LUA_OK) { IxInst *x = inst_by_uid(ix, uid); if (x) x->errors = 0; }
        end_draw();
    }
}

/* ---- probe ------------------------------------------------------------------------------------------------------- */
static void str_field(lua_State *L, int idx, const char *k, char *out, size_t n) {
    lua_getfield(L, idx, k);
    if (lua_type(L, -1) == LUA_TSTRING || lua_type(L, -1) == LUA_TNUMBER) snprintf(out, n, "%s", lua_tostring(L, -1));
    lua_pop(L, 1);
}

bool interact_probe(const char *code, const char *name, ScriptInfo *out) {
    memset(out, 0, sizeof *out);
    Interact *ix = create_rt(NULL, NULL, IX_PASSIVE, true);
    if (!ix) { snprintf(out->error, sizeof out->error, "脚本引擎启动失败"); return false; }
    g_log_mute++;
    UwAsset a;
    memset(&a, 0, sizeof a);
    snprintf(a.id, UW_ID_LEN, "probe");
    a.type = UW_ASSET_SCRIPT;
    a.name = (char *)(name && name[0] ? name : "脚本");
    a.code = (char *)(code ? code : "");
    IxInst *in = inst_new(ix, "probe", &a);
    inst_load(ix, in, &a, NULL, UW_WALL_LEFT, NULL);
    in = &ix->insts[0];
    lua_State *L = ix->L;
    out->ok = !in->failed;
    if (!out->ok) {
        snprintf(out->error, sizeof out->error, "%s", in->err);
        int line = 0;
        if (sscanf(in->err, "第 %d 行", &line) == 1) out->error_line = line;
    }
    snprintf(out->kind, sizeof out->kind, "component");
    if (in->env != LUA_NOREF) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, in->env);
        int env = lua_gettop(L);
        lua_getfield(L, env, "__meta");
        if (lua_istable(L, -1)) {
            int m = lua_gettop(L);
            str_field(L, m, "name", out->title, sizeof out->title);
            str_field(L, m, "description", out->description, sizeof out->description);
            str_field(L, m, "kind", out->kind, sizeof out->kind);
            lua_getfield(L, m, "size");
            if (lua_istable(L, -1)) {
                lua_rawgeti(L, -1, 1); out->size[0] = (f32)lua_tonumber(L, -1); lua_pop(L, 1);
                lua_rawgeti(L, -1, 2); out->size[1] = (f32)lua_tonumber(L, -1); lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lua_getfield(L, env, "__params");
        if (lua_istable(L, -1)) {
            int pl = lua_gettop(L);
            for (lua_Integer i = 1; i <= (lua_Integer)lua_rawlen(L, pl); i++) {
                lua_rawgeti(L, pl, i);
                int s = lua_gettop(L);
                if (lua_istable(L, s)) {
                    ScriptParam sp;
                    memset(&sp, 0, sizeof sp);
                    str_field(L, s, "name", sp.name, sizeof sp.name);
                    str_field(L, s, "type", sp.type, sizeof sp.type);
                    str_field(L, s, "label", sp.label, sizeof sp.label);
                    str_field(L, s, "hint", sp.hint, sizeof sp.hint);
                    if (!sp.type[0]) {
                        lua_getfield(L, s, "default");
                        int t = lua_type(L, -1);
                        snprintf(sp.type, sizeof sp.type, "%s", t == LUA_TNUMBER ? "number" : t == LUA_TBOOLEAN ? "bool" : "text");
                        lua_pop(L, 1);
                    }
                    lua_getfield(L, s, "min"); sp.min = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0; lua_pop(L, 1);
                    lua_getfield(L, s, "max"); sp.max = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0; lua_pop(L, 1);
                    lua_getfield(L, s, "step"); sp.step = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0; lua_pop(L, 1);
                    lua_getfield(L, s, "options");
                    if (lua_istable(L, -1)) {
                        size_t o = 0;
                        for (lua_Integer k = 1; k <= (lua_Integer)lua_rawlen(L, -1); k++) {
                            lua_rawgeti(L, -1, k);
                            const char *v = lua_tostring(L, -1);
                            if (v) o += (size_t)snprintf(sp.options + o, sizeof sp.options - UW_MIN(o, sizeof sp.options - 1), "%s%s", k > 1 ? "|" : "", v);
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                    lua_getfield(L, s, "default");
                    char *js = lua_to_json_text(L, -1);
                    snprintf(sp.def_json, sizeof sp.def_json, "%s", js ? js : "null");
                    free(js);
                    lua_pop(L, 1);
                    if (sp.name[0]) uw_vec_push(out->params, sp);
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 2);
    }
    interact_destroy(ix);
    g_log_mute--;
    return out->ok;
}

void script_info_free(ScriptInfo *si) { uw_vec_free(si->params); }

char *interact_params_with_defaults(const ScriptInfo *si, const char *params_json) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    for (size_t i = 0; si && i < uw_vec_len(si->params); i++) {
        yyjson_doc *v = yyjson_read(si->params[i].def_json, strlen(si->params[i].def_json), 0);
        yyjson_mut_obj_add(o, yyjson_mut_strcpy(d, si->params[i].name), v ? yyjson_val_mut_copy(d, yyjson_doc_get_root(v)) : yyjson_mut_null(d));
        if (v) yyjson_doc_free(v);
    }
    yyjson_doc *pj = params_json && params_json[0] ? yyjson_read(params_json, strlen(params_json), 0) : NULL;
    if (pj && yyjson_is_obj(yyjson_doc_get_root(pj))) {
        size_t i, n;
        yyjson_val *k, *v;
        yyjson_obj_foreach(yyjson_doc_get_root(pj), i, n, k, v) {
            yyjson_mut_obj_remove_key(o, yyjson_get_str(k));
            yyjson_mut_obj_add(o, yyjson_mut_strcpy(d, yyjson_get_str(k)), yyjson_val_mut_copy(d, v));
        }
    }
    if (pj) yyjson_doc_free(pj);
    char *js = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    char *r = uw_strdup(js ? js : "{}");
    free(js);
    return r;
}
