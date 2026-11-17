#include "api.h"
#include "../app/editor.h"
#include "../project/project_json.h"

static ApiCmd *g_cmds;   /* vec */

void api_register(const ApiCmd *cmds, int n) {
    for (int i = 0; i < n; i++) uw_vec_push(g_cmds, cmds[i]);
}

void api_init(void) {
    if (g_cmds) return;
    api_register_all();
}

int api_count(void) { return (int)uw_vec_len(g_cmds); }
const ApiCmd *api_get(int i) { return (i >= 0 && i < api_count()) ? &g_cmds[i] : NULL; }
const ApiCmd *api_find(const char *name) {
    for (int i = 0; i < api_count(); i++) if (!strcmp(g_cmds[i].name, name)) return &g_cmds[i];
    return NULL;
}

/* ---- helpers ------------------------------------------------------------------------- */
yyjson_val *api_val(ApiCall *c, const char *key) { return c->args ? yyjson_obj_get(c->args, key) : NULL; }
bool api_has(ApiCall *c, const char *key) { return api_val(c, key) != NULL; }
const char *api_str(ApiCall *c, const char *key) {
    yyjson_val *v = api_val(c, key);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}
f64 api_num(ApiCall *c, const char *key, f64 def) {
    yyjson_val *v = api_val(c, key);
    if (yyjson_is_num(v)) return yyjson_get_num(v);
    if (yyjson_is_str(v)) { char *e; f64 d = strtod(yyjson_get_str(v), &e); if (e != yyjson_get_str(v)) return d; }
    return def;
}
bool api_bool(ApiCall *c, const char *key, bool def) {
    yyjson_val *v = api_val(c, key);
    return yyjson_is_bool(v) ? yyjson_get_bool(v) : def;
}
bool api_fail(ApiCall *c, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
    return false;
}

/* ---- execution ------------------------------------------------------------------------------ */
/* A changing command aimed at a locked region (by wall / target / zone, or a layer id inside it) is refused
   before it runs. set_region_mode is how the region gets unlocked. */
static int locked_target(const char *name, yyjson_val *args) {
    if (!E || !args || !strcmp(name, "set_region_mode")) return -1;
    static const char *keys[] = { "wall", "target", "zone", "region" };
    for (size_t i = 0; i < UW_ARRAY_COUNT(keys); i++) {
        int w = wall_from_name(yyjson_get_str(yyjson_obj_get(args, keys[i])));
        if (w >= 0 && E->proj->walls[w].mode == UW_REGION_LOCKED) return w;
    }
    static const char *idk[] = { "id", "layer_id" };
    for (size_t i = 0; i < UW_ARRAY_COUNT(idk); i++) {
        UwWallId w;
        const char *id = yyjson_get_str(yyjson_obj_get(args, idk[i]));
        if (id && project_find_layer(E->proj, id, &w, NULL) && E->proj->walls[w].mode == UW_REGION_LOCKED) return (int)w;
    }
    yyjson_val *ids = yyjson_obj_get(args, "ids");
    size_t k, n;
    yyjson_val *v;
    yyjson_arr_foreach(ids, k, n, v) {
        UwWallId w;
        if (project_find_layer(E->proj, yyjson_get_str(v), &w, NULL) && E->proj->walls[w].mode == UW_REGION_LOCKED) return (int)w;
    }
    return -1;
}

bool api_exec(const char *name, yyjson_val *args, yyjson_mut_doc *doc, yyjson_mut_val **result, char *err, size_t errn) {
    api_init();
    const ApiCmd *cmd = api_find(name);
    ApiCall c;
    memset(&c, 0, sizeof c);
    c.args = yyjson_is_obj(args) ? args : NULL;
    c.doc = doc;
    c.out = yyjson_mut_obj(doc);
    *result = c.out;
    if (!cmd) { snprintf(err, errn, "未知命令: %s", name); return false; }
    if (!E) { snprintf(err, errn, "编辑器未运行"); return false; }
    bool mutating = !(cmd->flags & API_READ);
    int lw = mutating ? locked_target(name, c.args) : -1;
    if (lw >= 0) {
        snprintf(err, errn, "「%s」已锁定（锁定后换模板和编辑都不会改变它）。需要修改时请先征得用户同意，再用 set_region_mode 改为 custom 或 follow。",
                 project_wall_name((UwWallId)lw));
        return false;
    }
    if (mutating && E->ai_txn == 0) editor_commit();      /* own undo step */
    bool ok;
    if (cmd->async) {
        /* blocking use (scripts, remote): run the job to the end here */
        void *job = cmd->async->start(&c);
        ok = job != NULL;
        if (job) {
            char prog[128];
            while (!cmd->async->step(job, prog, sizeof prog)) uw_sleep_ms(5);
            ok = cmd->async->finish(job, &c);
        }
    } else ok = cmd->fn(&c);
    if (mutating && E->ai_txn == 0) editor_commit();
    if (!ok) snprintf(err, errn, "%s", c.err[0] ? c.err : "执行失败");
    return ok;
}

/* ---- step-by-step execution (AI agent) ------------------------------------------------------------------- */
struct ApiJob {
    const ApiCmd   *cmd;
    yyjson_doc     *in;
    yyjson_mut_doc *doc;
    ApiCall         c;
    void           *state;
    bool            done, ok;
    char           *result;      /* synchronous commands / failed start */
};

static char *result_json(yyjson_mut_doc *doc, yyjson_mut_val *res, bool ok, const char *err) {
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_bool(doc, root, "ok", ok);
    if (!ok) yyjson_mut_obj_add_strcpy(doc, root, "error", err);
    if (res && yyjson_mut_obj_size(res) > 0) yyjson_mut_obj_add_val(doc, root, "result", res);
    yyjson_mut_doc_set_root(doc, root);
    return yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
}

ApiJob *api_job_start(const char *name, const char *args_json) {
    api_init();
    ApiJob *j = UW_NEW(ApiJob);
    j->cmd = api_find(name);
    if (!j->cmd || !j->cmd->async || !E) {        /* synchronous: run now */
        j->result = api_exec_json(name, args_json);
        j->done = true;
        return j;
    }
    j->in = args_json && args_json[0] ? yyjson_read(args_json, strlen(args_json), YYJSON_READ_ALLOW_TRAILING_COMMAS) : NULL;
    j->doc = yyjson_mut_doc_new(NULL);
    j->c.args = j->in && yyjson_is_obj(yyjson_doc_get_root(j->in)) ? yyjson_doc_get_root(j->in) : NULL;
    j->c.doc = j->doc;
    j->c.out = yyjson_mut_obj(j->doc);
    if (args_json && args_json[0] && !j->in) snprintf(j->c.err, sizeof j->c.err, "参数不是合法的 JSON");
    else j->state = j->cmd->async->start(&j->c);
    if (!j->state) {
        j->result = result_json(j->doc, j->c.out, false, j->c.err[0] ? j->c.err : "执行失败");
        j->done = true;
    }
    return j;
}

bool api_job_step(ApiJob *j, char *progress, size_t n) {
    char tmp[128];
    if (!progress || !n) { progress = tmp; n = sizeof tmp; }
    progress[0] = 0;
    if (j->done) return true;
    if (j->cmd->async->step(j->state, progress, n)) {
        j->ok = j->cmd->async->finish(j->state, &j->c);
        j->state = NULL;
        j->result = result_json(j->doc, j->c.out, j->ok, j->c.err[0] ? j->c.err : "执行失败");
        j->done = true;
    }
    return j->done;
}

void api_job_cancel(ApiJob *j) {
    if (j && !j->done && j->state && j->cmd->async->cancel) j->cmd->async->cancel(j->state);
}

char *api_job_result(ApiJob *j) {
    if (!j) return NULL;
    if (!j->done) {          /* still running: cancel and wait for it */
        api_job_cancel(j);
        f64 until = uw_time_now() + 10.0;
        while (!api_job_step(j, NULL, 0) && uw_time_now() < until) uw_sleep_ms(5);
    }
    char *r = j->result;
    if (j->doc) yyjson_mut_doc_free(j->doc);
    if (j->in) yyjson_doc_free(j->in);
    uw_free(j);
    return r;
}

char *api_exec_json(const char *name, const char *args_json) {
    yyjson_doc *in = args_json && args_json[0] ? yyjson_read(args_json, strlen(args_json), YYJSON_READ_ALLOW_TRAILING_COMMAS) : NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *res = NULL;
    char err[512] = { 0 };
    bool ok;
    if (args_json && args_json[0] && !in) { ok = false; snprintf(err, sizeof err, "参数不是合法的 JSON"); res = yyjson_mut_obj(doc); }
    else ok = api_exec(name, in ? yyjson_doc_get_root(in) : NULL, doc, &res, err, sizeof err);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_bool(doc, root, "ok", ok);
    if (!ok) yyjson_mut_obj_add_strcpy(doc, root, "error", err);
    if (res && yyjson_mut_obj_size(res) > 0) yyjson_mut_obj_add_val(doc, root, "result", res);
    yyjson_mut_doc_set_root(doc, root);
    char *s = yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(doc);
    if (in) yyjson_doc_free(in);
    return s;
}

/* ---- tool definitions ---------------------------------------------------------------------------- */
char *api_tools_json(int flags_exclude) {
    api_init();
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    for (int i = 0; i < api_count(); i++) {
        const ApiCmd *c = &g_cmds[i];
        if (c->flags & flags_exclude) continue;
        yyjson_mut_val *tool = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_str(doc, tool, "type", "function");
        yyjson_mut_val *fn = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_str(doc, fn, "name", c->name);
        char *desc = (c->flags & API_DANGER) ? uw_fmt("%s（危险操作：执行前会请求用户确认）", c->desc) : uw_strdup(c->desc);
        yyjson_mut_obj_add_strcpy(doc, fn, "description", desc);
        uw_free(desc);
        yyjson_mut_val *params = NULL;
        if (c->schema) {
            yyjson_doc *sd = yyjson_read(c->schema, strlen(c->schema), 0);
            if (sd) { params = yyjson_val_mut_copy(doc, yyjson_doc_get_root(sd)); yyjson_doc_free(sd); }
            else UW_LOGE("api: invalid schema for %s", c->name);
        }
        if (!params) {
            params = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, params, "type", "object");
            yyjson_mut_obj_add_val(doc, params, "properties", yyjson_mut_obj(doc));
        }
        yyjson_mut_obj_add_val(doc, fn, "parameters", params);
        yyjson_mut_obj_add_val(doc, tool, "function", fn);
        yyjson_mut_arr_append(arr, tool);
    }
    yyjson_mut_doc_set_root(doc, arr);
    char *s = yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

char *api_reference_markdown(void) {
    api_init();
    UwStr s = { 0 };
    uw_str_append(&s, "# Command API 参考\n\n> 由程序注册表自动生成。AI 助手、局域网遥控与脚本 (`--exec`) 共用这些命令。\n\n");
    const char *last_group = "";
    for (int i = 0; i < api_count(); i++) {
        const ApiCmd *c = &g_cmds[i];
        if (strcmp(c->group, last_group)) { uw_str_appendf(&s, "\n## %s\n\n", c->group); last_group = c->group; }
        uw_str_appendf(&s, "### `%s`%s%s\n\n%s\n\n", c->name, (c->flags & API_READ) ? " · 只读" : "", (c->flags & API_DANGER) ? " · ⚠ 需确认" : "", c->desc);
        if (c->schema) uw_str_appendf(&s, "```json\n%s\n```\n\n", c->schema);
    }
    return s.ptr;
}

int api_run_script(const char *path) {
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) { printf("cannot read %s\n", path); return 1; }
    yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    if (!d) { printf("invalid JSON script\n"); return 1; }
    int failures = 0;
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, it) {
        const char *cmd = yyjson_get_str(yyjson_obj_get(it, "cmd"));
        yyjson_val *args = yyjson_obj_get(it, "args");
        bool expect_fail = yyjson_get_bool(yyjson_obj_get(it, "expect_fail"));
        char *a = args ? yyjson_val_write(args, 0, NULL) : NULL;
        char *r = api_exec_json(cmd ? cmd : "", a);
        bool ok = r && strstr(r, "\"ok\":true") != NULL;
        if (ok == expect_fail) failures++;
        printf("[%s] %s %s -> %s\n", ok == !expect_fail ? "PASS" : "FAIL", cmd ? cmd : "?", a ? a : "{}", r ? r : "");
        free(a);
        free(r);
    }
    yyjson_doc_free(d);
    return failures;
}
