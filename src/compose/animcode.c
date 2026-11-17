#include "animcode.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <math.h>

typedef struct AcEntry {
    const char *code;       /* interned */
    int   ref;              /* registry reference of the compiled function, LUA_NOREF when it failed */
    char  err[300];
} AcEntry;

static lua_State *g_L;
static AcEntry *g_ac;        /* vec */

static const char k_head[] = "return function(x, y, scale, rotation, opacity, t, ft, time, loop, w, h)\n";
static const char k_tail[] = "\nreturn x, y, scale, rotation, opacity\nend";
static const char k_prelude[] =
    "sin, cos, tan, abs, floor, ceil, sqrt, exp, log, min, max, pi = math.sin, math.cos, math.tan, math.abs, math.floor, math.ceil, math.sqrt, math.exp, math.log, math.min, math.max, math.pi\n"
    "function clamp(v, a, b) if v < a then return a elseif v > b then return b else return v end end\n"
    "function lerp(a, b, k) return a + (b - a) * k end\n"
    "function ease(k) k = clamp(k, 0, 1) return k * k * (3 - 2 * k) end\n"
    "function ease_out(k) k = clamp(k, 0, 1) return 1 - (1 - k) ^ 3 end\n"
    "function bounce(k) k = clamp(k, 0, 1) local n, d = 7.5625, 2.75\n"
    "  if k < 1 / d then return n * k * k elseif k < 2 / d then k = k - 1.5 / d return n * k * k + 0.75\n"
    "  elseif k < 2.5 / d then k = k - 2.25 / d return n * k * k + 0.9375 else k = k - 2.625 / d return n * k * k + 0.984375 end end\n"
    "function elastic(k) k = clamp(k, 0, 1) if k == 0 or k == 1 then return k end return 2 ^ (-10 * k) * math.sin((k * 10 - 0.75) * 2.0943951) + 1 end\n"
    "function noise(v) local i = math.floor(v) local f = v - i local function r(n) local s = math.sin(n * 127.1 + 311.7) * 43758.5453 return s - math.floor(s) end\n"
    "  local u = f * f * (3 - 2 * f) return r(i) + (r(i + 1) - r(i)) * u end\n";

static void hook(lua_State *L, lua_Debug *ar) {
    UW_UNUSED(ar);
    luaL_error(L, "动画代码运行太久（可能有死循环）");
}

static lua_State *state(void) {
    if (g_L) return g_L;
    g_L = luaL_newstate();
    if (!g_L) return NULL;
    luaL_requiref(g_L, "_G", luaopen_base, 1);
    luaL_requiref(g_L, "math", luaopen_math, 1);
    luaL_requiref(g_L, "string", luaopen_string, 1);
    luaL_requiref(g_L, "table", luaopen_table, 1);
    lua_pop(g_L, 4);
    static const char *gone[] = { "dofile", "loadfile", "load", "loadstring", "require", "collectgarbage", "print" };
    for (size_t i = 0; i < UW_ARRAY_COUNT(gone); i++) { lua_pushnil(g_L); lua_setglobal(g_L, gone[i]); }
    if (luaL_dostring(g_L, k_prelude) != LUA_OK) lua_pop(g_L, 1);
    return g_L;
}

static int g_user_lines;
static bool g_full;           /* the code being compiled is a complete chunk (no wrapper lines in front) */

bool animcode_is_full(const char *code) { return code && strstr(code, "return function(") != NULL; }

char *animcode_full_source(const char *code) {
    if (!code) code = "";
    if (animcode_is_full(code)) return uw_strdup(code);
    return uw_fmt("-- UltraWall Studio 图层自定义动画 - 完整源码（Lua 5.4）\n"
                  "-- 程序每帧调用下面 return 的函数一次：参数是内置动画算好的位置等，返回修改后的 x, y, scale, rotation, opacity。\n"
                  "-- 可用的库：math / string / table（没有 io、os、require、load）；运行时间超过限制会被中止。\n"
                  "-- 预置函数（运行环境里已经定义好，这里列出完整定义；可以修改或添加自己的函数）：\n"
                  "%s\n%s%s%s\n", k_prelude, k_head, code, k_tail);
}

/* "[string "anim"]:5: message" -> "行 4: message" (the wrapper adds one line in front) */
static void tidy(const char *msg, char *err, size_t errn) {
    const char *p = msg ? strstr(msg, "]:") : NULL;
    int line = p ? atoi(p + 2) - (g_full ? 0 : 1) : 0;
    const char *txt = p ? strchr(p + 2, ':') : NULL;
    txt = txt ? txt + 1 : (msg ? msg : "未知错误");
    while (*txt == ' ') txt++;
    if (g_user_lines > 0 && line > g_user_lines) line = g_user_lines;     /* an unfinished last line is noticed in the wrapper after it */
    if (line > 0) snprintf(err, errn, "行 %d: %s", line, txt);
    else snprintf(err, errn, "%s", txt);
}

/* leaves nothing on the stack; returns a registry reference or LUA_NOREF */
static int compile(const char *code, char *err, size_t errn) {
    lua_State *L = state();
    if (!L) { snprintf(err, errn, "无法创建脚本环境"); return LUA_NOREF; }
    if (!code || !code[0]) { snprintf(err, errn, "代码是空的"); return LUA_NOREF; }
    if (strlen(code) > ANIMCODE_MAX) { snprintf(err, errn, "代码太长（最多 %d 字节）", ANIMCODE_MAX); return LUA_NOREF; }
    size_t n = strlen(code);
    g_full = animcode_is_full(code);
    if (g_full) {        /* a complete chunk: loaded as it is (its own helper definitions replace the prelude's) */
        g_user_lines = 0;
        int rc = luaL_loadbuffer(L, code, n, "anim");
        if (rc == LUA_OK) rc = lua_pcall(L, 0, 1, 0);
        if (rc != LUA_OK || !lua_isfunction(L, -1)) {
            if (rc == LUA_OK) { lua_pop(L, 1); snprintf(err, errn, "完整源码最后需要 return function(...) ... end"); return LUA_NOREF; }
            tidy(lua_tostring(L, -1), err, errn);
            lua_pop(L, 1);
            return LUA_NOREF;
        }
        return luaL_ref(L, LUA_REGISTRYINDEX);
    }
    g_user_lines = 1;
    for (const char *q = code; *q; q++) if (*q == '\n' && q[1]) g_user_lines++;
    char *full = (char *)uw_alloc(sizeof k_head + n + sizeof k_tail);
    memcpy(full, k_head, sizeof k_head - 1);
    memcpy(full + sizeof k_head - 1, code, n);
    memcpy(full + sizeof k_head - 1 + n, k_tail, sizeof k_tail);
    int rc = luaL_loadbuffer(L, full, strlen(full), "anim");
    uw_free(full);
    if (rc == LUA_OK) rc = lua_pcall(L, 0, 1, 0);
    if (rc != LUA_OK || !lua_isfunction(L, -1)) {
        tidy(lua_tostring(L, -1), err, errn);
        lua_pop(L, 1);
        return LUA_NOREF;
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

static bool run(int ref, const UwLayer *l, f64 local_t, f64 free_t, f64 timeline_t, i64 iteration, LayerEval *o, char *err, size_t errn) {
    lua_State *L = g_L;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushnumber(L, o->x);
    lua_pushnumber(L, o->y);
    lua_pushnumber(L, o->scale);
    lua_pushnumber(L, o->rotation);
    lua_pushnumber(L, o->opacity);
    lua_pushnumber(L, local_t);
    lua_pushnumber(L, free_t);
    lua_pushnumber(L, timeline_t);
    lua_pushinteger(L, (lua_Integer)iteration);
    lua_pushnumber(L, l ? l->w : 0);
    lua_pushnumber(L, l ? l->h : 0);
    lua_sethook(L, hook, LUA_MASKCOUNT, 200000);
    int rc = lua_pcall(L, 11, 5, 0);
    lua_sethook(L, NULL, 0, 0);
    if (rc != LUA_OK) {
        tidy(lua_tostring(L, -1), err, errn);
        lua_pop(L, 1);
        return false;
    }
    f32 *dst[5] = { &o->x, &o->y, &o->scale, &o->rotation, &o->opacity };
    static const char *names[5] = { "x", "y", "scale", "rotation", "opacity" };
    bool ok = true;
    for (int i = 0; i < 5 && ok; i++) {
        if (!lua_isnumber(L, i - 5)) { snprintf(err, errn, "%s 不是数字（代码把它改成了别的东西）", names[i]); ok = false; break; }
        f64 v = lua_tonumber(L, i - 5);
        if (!(v == v) || fabs(v) > 1e7) { snprintf(err, errn, "%s 算出来不是有效的数（%g）", names[i], v); ok = false; break; }
        *dst[i] = (f32)v;
    }
    lua_pop(L, 5);
    return ok;
}

bool animcode_check(const char *code, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    int ref = compile(code, err, errn);
    if (ref == LUA_NOREF) return false;
    bool ok = true;
    static const f64 times[] = { 0, 0.016, 0.5, 3.7, 600 };
    for (size_t i = 0; i < UW_ARRAY_COUNT(times) && ok; i++) {
        LayerEval ev;
        memset(&ev, 0, sizeof ev);
        ev.x = 960; ev.y = 540; ev.scale = 1; ev.opacity = 1;
        ok = run(ref, NULL, times[i], times[i], times[i], 0, &ev, err, errn);
    }
    luaL_unref(g_L, LUA_REGISTRYINDEX, ref);
    return ok;
}

static AcEntry *entry(const char *code) {
    for (size_t i = 0; i < uw_vec_len(g_ac); i++) if (g_ac[i].code == code) return &g_ac[i];
    AcEntry e;
    memset(&e, 0, sizeof e);
    e.code = code;
    e.ref = compile(code, e.err, sizeof e.err);
    if (e.ref == LUA_NOREF) UW_LOGW("layer animation code does not compile: %s", e.err);
    uw_vec_push(g_ac, e);
    return &g_ac[uw_vec_len(g_ac) - 1];
}

void animcode_apply(const char *code, const UwLayer *l, f64 timeline_t, f64 free_t, i64 iteration, LayerEval *o) {
    if (!code || !code[0]) return;
    AcEntry *e = entry(code);
    if (e->ref == LUA_NOREF) return;
    LayerEval before = *o;
    if (!run(e->ref, l, o->local_t, free_t, timeline_t, iteration, o, e->err, sizeof e->err)) {
        UW_LOGW("layer animation code failed: %s", e->err);
        luaL_unref(g_L, LUA_REGISTRYINDEX, e->ref);
        e->ref = LUA_NOREF;
        *o = before;
    }
}

const char *animcode_error(const char *code) {
    for (size_t i = 0; i < uw_vec_len(g_ac); i++) if (g_ac[i].code == code) return g_ac[i].err;
    return "";
}

const char *animcode_guide(void) {
    return
        "自定义动画是几行 Lua 代码，每一帧为这个图层运行一次，在内置动画（关键帧、入场、循环）之后。代码直接读取并修改下面这些变量，不需要写 function 和 return：\n"
        "  x, y        图层中心在所在区域里的位置（像素）\n"
        "  scale       缩放（1 = 原大小）；rotation 旋转（度）；opacity 不透明度（0~1）\n"
        "只读的变量：\n"
        "  t           图层出现以来的秒数（用于入场、一次性的动作）\n"
        "  ft          不停走的时钟（秒），视频循环时不会跳回 0（用于持续的循环动画）\n"
        "  time        时间轴上的时间；loop 播放列表循环到第几遍（从 0 开始）；w, h 图层的宽高\n"
        "可以直接用的函数：sin cos tan abs floor ceil sqrt exp log min max pi；clamp(v,a,b)；lerp(a,b,k)；"
        "ease(k) 缓入缓出；ease_out(k) 减速；bounce(k) 落地弹跳；elastic(k) 弹性回弹（k 都是 0~1 的进度）；noise(v) 平滑的随机起伏 0~1；以及 math.*、string.*、table.*。\n"
        "规则：结果只能由时间决定（不要用 math.random、不要保存全局状态），这样拖动时间轴和导出才一致；动作要克制，展厅里的文字不要晃得看不清；"
        "位移用加法（y = y + …），这样不影响用户摆好的位置。\n"
        "示例（绕着原位置缓慢画圈，并轻微呼吸）：\n"
        "x = x + cos(ft * 0.8) * 30\n"
        "y = y + sin(ft * 0.8) * 18\n"
        "scale = scale * (1 + sin(ft * 1.6) * 0.03)\n"
        "示例（出现时从上方落下并弹两下）：\n"
        "y = y - (1 - bounce(t / 1.2)) * 300\n"
        "opacity = opacity * ease(t / 0.3)\n";
}
