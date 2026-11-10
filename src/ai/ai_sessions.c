#include "ai_sessions.h"
#include "agent.h"
#include "../app/settings.h"
#include "../api/api.h"
#include "../ui/ui.h"
#include "yyjson.h"
#include <time.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static struct {
    AiSessionInfo *list;       /* vec, display order */
    char current[24];
    bool persist, inited;
    u32  saved_sig;
    f64  next_check;
} S;

/* ---- storage ---------------------------------------------------------------------------------------------- */
static char *sess_dir(void) {
    char *s = settings_dir();
    char *d = uw_path_join(s, "ai_sessions");
    uw_mkdirs(d);
    uw_free(s);
    return d;
}

static char *sess_file(const char *name) {
    char *d = sess_dir();
    char *p = uw_path_join(d, name);
    uw_free(d);
    return p;
}

static AiSessionInfo *find(const char *id) {
    if (!id) return NULL;
    for (size_t i = 0; i < uw_vec_len(S.list); i++) if (!strcmp(S.list[i].id, id)) return &S.list[i];
    return NULL;
}
const AiSessionInfo *ai_sessions_find(const char *id) { return find(id); }

static int index_of(const char *id) {
    for (size_t i = 0; i < uw_vec_len(S.list); i++) if (!strcmp(S.list[i].id, id)) return (int)i;
    return -1;
}

static void store_write(AiSessionInfo *s, const char *json) {
    if (!S.persist) { uw_free(s->mem); s->mem = uw_strdup(json); return; }
    char fname[64];
    snprintf(fname, sizeof fname, "%s.json", s->id);
    char *p = sess_file(fname);
    uw_write_file(p, json, strlen(json));
    uw_free(p);
}

static char *store_read(const AiSessionInfo *s) {
    if (!S.persist) return s->mem ? uw_strdup(s->mem) : NULL;
    char fname[64];
    snprintf(fname, sizeof fname, "%s.json", s->id);
    char *p = sess_file(fname);
    void *data;
    size_t n;
    char *out = NULL;
    if (uw_read_file(p, &data, &n)) {
        out = uw_alloc(n + 1);
        memcpy(out, data, n);
        out[n] = 0;
        uw_free(data);
    }
    uw_free(p);
    return out;
}

static void store_delete(AiSessionInfo *s) {
    uw_free(s->mem);
    s->mem = NULL;
    if (!S.persist) return;
    char fname[64];
    snprintf(fname, sizeof fname, "%s.json", s->id);
    char *p = sess_file(fname);
    wchar_t *w = uw_utf8_to_wide(p);
    DeleteFileW(w);
    uw_free(w);
    uw_free(p);
}

static void write_index(void) {
    if (!S.persist) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_strcpy(d, root, "current", S.current);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(S.list); i++) {
        const AiSessionInfo *s = &S.list[i];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", s->id);
        yyjson_mut_obj_add_strcpy(d, o, "title", s->title);
        yyjson_mut_obj_add_int(d, o, "created", s->created);
        yyjson_mut_obj_add_int(d, o, "updated", s->updated);
        yyjson_mut_obj_add_int(d, o, "messages", s->messages);
        if (s->manual_title) yyjson_mut_obj_add_bool(d, o, "manual_title", true);
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_obj_add_val(d, root, "sessions", arr);
    size_t len;
    char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(d);
    if (js) {
        char *p = sess_file("index.json");
        uw_write_file(p, js, len);
        uw_free(p);
        free(js);
    }
}

static void load_index(void) {
    char *p = sess_file("index.json");
    void *data;
    size_t n;
    if (uw_read_file(p, &data, &n)) {
        yyjson_doc *doc = yyjson_read((const char *)data, n, YYJSON_READ_ALLOW_INVALID_UNICODE);
        uw_free(data);
        yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
        const char *cur = yyjson_get_str(yyjson_obj_get(root, "current"));
        snprintf(S.current, sizeof S.current, "%s", cur ? cur : "");
        size_t i, cnt;
        yyjson_val *o;
        yyjson_arr_foreach(yyjson_obj_get(root, "sessions"), i, cnt, o) {
            AiSessionInfo s;
            memset(&s, 0, sizeof s);
            const char *id = yyjson_get_str(yyjson_obj_get(o, "id")), *t = yyjson_get_str(yyjson_obj_get(o, "title"));
            if (!id) continue;
            snprintf(s.id, sizeof s.id, "%s", id);
            snprintf(s.title, sizeof s.title, "%s", t ? t : "新对话");
            s.created = yyjson_get_sint(yyjson_obj_get(o, "created"));
            s.updated = yyjson_get_sint(yyjson_obj_get(o, "updated"));
            s.messages = (int)yyjson_get_int(yyjson_obj_get(o, "messages"));
            s.manual_title = yyjson_get_bool(yyjson_obj_get(o, "manual_title"));
            uw_vec_push(S.list, s);
        }
        if (doc) yyjson_doc_free(doc);
    }
    uw_free(p);
}

static void new_id(char out[24]) {
    static u32 seq;
    snprintf(out, 24, "s%08x%04x", (u32)time(NULL), (u32)(GetTickCount() + 0x9E37u * ++seq) & 0xFFFF);
}

/* ---- current conversation ----------------------------------------------------------------------------------- */
static void auto_title(AiSessionInfo *s) {
    if (s->manual_title) return;
    int n;
    AiMsg *m = ai_messages(&n);
    for (int i = 0; i < n; i++) {
        if (m[i].role != AI_USER || !m[i].content) continue;
        char t[64];
        int o = 0, chars = 0;
        for (const char *p = m[i].content; *p && o < (int)sizeof t - 4 && chars < 18; p++) {
            if (((u8)*p & 0xC0) != 0x80) chars++;
            if (chars > 18) break;
            t[o++] = *p == '\n' ? ' ' : *p;
        }
        while (o > 0 && ((u8)t[o] & 0xC0) == 0x80) o--;   /* never cut a character in half */
        t[o] = 0;
        if (t[0]) snprintf(s->title, sizeof s->title, "%s%s", t, strlen(m[i].content) > (size_t)o ? "…" : "");
        return;
    }
}

static void save_current(void) {
    AiSessionInfo *s = find(S.current);
    if (!s) return;
    char *js = ai_conversation_json();
    store_write(s, js);
    uw_free(js);
    int n;
    ai_messages(&n);
    if (n != s->messages || !s->updated) s->updated = (i64)time(NULL);
    s->messages = n;
    auto_title(s);
    write_index();
    S.saved_sig = ai_conversation_sig();
}

static AiSessionInfo *create(int at) {
    AiSessionInfo s;
    memset(&s, 0, sizeof s);
    new_id(s.id);
    snprintf(s.title, sizeof s.title, "新对话");
    s.created = s.updated = (i64)time(NULL);
    uw_vec_push(S.list, s);
    int last = (int)uw_vec_len(S.list) - 1;
    at = UW_CLAMP(at, 0, last);
    for (int i = last; i > at; i--) S.list[i] = S.list[i - 1];
    S.list[at] = s;
    return &S.list[at];
}

void ai_sessions_init(bool persist) {
    if (S.inited) return;
    S.inited = true;
    S.persist = persist;
    if (persist) load_index();
    AiSessionInfo *cur = find(S.current);
    if (!cur && uw_vec_len(S.list)) cur = &S.list[0];
    if (cur) {
        char *js = store_read(cur);
        if (!js || !ai_conversation_load(js, strlen(js))) ai_new_chat();
        uw_free(js);
        snprintf(S.current, sizeof S.current, "%s", cur->id);
    } else {
        ai_new_chat();
        cur = create(0);
        snprintf(S.current, sizeof S.current, "%s", cur->id);
        write_index();
    }
    S.saved_sig = ai_conversation_sig();
}

void ai_sessions_shutdown(void) {
    if (!S.inited) return;
    if (ai_conversation_sig() != S.saved_sig) save_current();
    for (size_t i = 0; i < uw_vec_len(S.list); i++) uw_free(S.list[i].mem);
    uw_vec_free(S.list);
    memset(&S, 0, sizeof S);
}

void ai_sessions_tick(void) {
    if (!S.inited || ai_busy()) return;
    f64 now = uw_time_now();
    if (now < S.next_check) return;
    S.next_check = now + 1.0;
    if (ai_conversation_sig() != S.saved_sig) save_current();
}

int ai_sessions_list(const AiSessionInfo **out) { *out = S.list; return (int)uw_vec_len(S.list); }
const char *ai_sessions_current(void) { return S.current; }

const char *ai_sessions_new(void) {
    if (!S.inited) { ai_new_chat(); return ""; }
    if (ai_busy()) ai_stop();
    save_current();
    /* an untouched empty conversation is reused instead of piling up */
    AiSessionInfo *cur = find(S.current);
    int n;
    ai_messages(&n);
    if (cur && n == 0) return S.current;
    ai_new_chat();
    AiSessionInfo *s = create(0);
    snprintf(S.current, sizeof S.current, "%s", s->id);
    S.saved_sig = ai_conversation_sig();
    save_current();
    return S.current;
}

bool ai_sessions_open(const char *id) {
    AiSessionInfo *s = find(id);
    if (!s) return false;
    if (!strcmp(S.current, id)) return true;
    if (ai_busy()) ai_stop();
    save_current();
    char *js = store_read(find(id));
    bool ok = js && ai_conversation_load(js, strlen(js));
    uw_free(js);
    if (!ok) ai_new_chat();
    snprintf(S.current, sizeof S.current, "%s", id);
    S.saved_sig = ai_conversation_sig();
    write_index();
    return true;
}

bool ai_sessions_delete(const char *id) {
    int i = index_of(id);
    if (i < 0) return false;
    bool was_current = !strcmp(S.current, id);
    if (was_current && ai_busy()) ai_stop();
    store_delete(&S.list[i]);
    uw_vec_remove(S.list, (size_t)i);
    if (was_current) {
        S.current[0] = 0;
        if (uw_vec_len(S.list)) {
            AiSessionInfo *next = &S.list[UW_MIN((size_t)i, uw_vec_len(S.list) - 1)];
            char *js = store_read(next);
            if (!js || !ai_conversation_load(js, strlen(js))) ai_new_chat();
            uw_free(js);
            snprintf(S.current, sizeof S.current, "%s", next->id);
        } else {
            ai_new_chat();
            AiSessionInfo *s = create(0);
            snprintf(S.current, sizeof S.current, "%s", s->id);
        }
        S.saved_sig = ai_conversation_sig();
    }
    write_index();
    return true;
}

bool ai_sessions_rename(const char *id, const char *title) {
    AiSessionInfo *s = find(id);
    if (!s || !title) return false;
    while (*title == ' ') title++;
    if (!title[0]) { s->manual_title = false; snprintf(s->title, sizeof s->title, "新对话"); if (!strcmp(id, S.current)) auto_title(s); }
    else { snprintf(s->title, sizeof s->title, "%s", title); s->manual_title = true; }
    write_index();
    return true;
}

const char *ai_sessions_duplicate(const char *id) {
    int i = index_of(id);
    if (i < 0) return NULL;
    if (!strcmp(S.current, id)) save_current();
    char *js = store_read(&S.list[i]);
    AiSessionInfo src = S.list[i];
    AiSessionInfo *c = create(i + 1);
    snprintf(c->title, sizeof c->title, "%.48s（副本）", src.title);
    c->manual_title = true;
    c->messages = src.messages;
    c->updated = (i64)time(NULL);
    store_write(c, js ? js : "{\"messages\":[]}");
    uw_free(js);
    static char out[24];
    snprintf(out, sizeof out, "%s", c->id);
    write_index();
    return out;
}

bool ai_sessions_move(const char *id, int new_index) {
    int i = index_of(id);
    int n = (int)uw_vec_len(S.list);
    if (i < 0) return false;
    new_index = UW_CLAMP(new_index, 0, n - 1);
    if (new_index == i) return true;
    AiSessionInfo s = S.list[i];
    if (new_index > i) for (int k = i; k < new_index; k++) S.list[k] = S.list[k + 1];
    else for (int k = i; k > new_index; k--) S.list[k] = S.list[k - 1];
    S.list[new_index] = s;
    write_index();
    return true;
}

char *ai_sessions_link(const char *id) { return uw_fmt("uw://ai/session/%s", id); }

char *ai_sessions_transcript(const char *id, int max_chars) {
    AiSessionInfo *s = find(id);
    if (!s) return NULL;
    char *js = !strcmp(id, S.current) ? ai_conversation_json() : store_read(s);
    if (!js) return NULL;
    yyjson_doc *doc = yyjson_read(js, strlen(js), YYJSON_READ_ALLOW_INVALID_UNICODE);
    uw_free(js);
    if (!doc) return NULL;
    UwStr out = { 0 };
    size_t i, cnt;
    yyjson_val *m;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(doc), "messages"), i, cnt, m) {
        const char *role = yyjson_get_str(yyjson_obj_get(m, "role"));
        const char *c = yyjson_get_str(yyjson_obj_get(m, "content"));
        if (!role || !c || !c[0] || !strcmp(role, "notice")) continue;
        uw_str_appendf(&out, "%s：%s\n", !strcmp(role, "user") ? "用户" : "AI", c);
        size_t k, kn;
        yyjson_val *cv;
        yyjson_arr_foreach(yyjson_obj_get(m, "calls"), k, kn, cv) {
            const char *nm = yyjson_get_str(yyjson_obj_get(cv, "name"));
            if (nm && strcmp(nm, "update_plan")) uw_str_appendf(&out, "  (操作：%s)\n", ai_friendly_name(nm));
        }
        if (max_chars > 0 && (int)out.len > max_chars) break;
    }
    yyjson_doc_free(doc);
    char *r = uw_strdup(out.ptr ? out.ptr : "（空对话）");
    uw_str_free(&out);
    if (max_chars > 0 && (int)strlen(r) > max_chars) {
        int cut = max_chars;
        while (cut > 0 && ((u8)r[cut] & 0xC0) == 0x80) cut--;
        snprintf(r + cut, strlen(r) + 1 - (size_t)cut, "…（已截断）");
    }
    return r;
}

char *ai_sessions_citations(const char *text) {
    if (!text || !strstr(text, "uw://ai/session/")) return NULL;
    UwStr out = { 0 };
    int cited = 0;
    for (const char *p = strstr(text, "uw://ai/session/"); p && cited < 3; p = strstr(p + 1, "uw://ai/session/")) {
        char id[24];
        int k = 0;
        const char *q = p + 16;
        while (k < 23 && ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'z'))) id[k++] = *q++;
        id[k] = 0;
        const AiSessionInfo *s = find(id);
        if (!s || !strcmp(id, S.current)) continue;
        char *t = ai_sessions_transcript(id, 3000);
        uw_str_appendf(&out, "\n\n[用户引用的会话「%s」(uw://ai/session/%s) 的内容]\n%s", s->title, id, t ? t : "");
        uw_free(t);
        cited++;
    }
    if (!out.ptr) return NULL;
    char *r = uw_strdup(out.ptr);
    uw_str_free(&out);
    return r;
}

/* ---- commands --------------------------------------------------------------------------------------------- */
static bool cmd_list_sessions(ApiCall *c) {
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (size_t i = 0; i < uw_vec_len(S.list); i++) {
        const AiSessionInfo *s = &S.list[i];
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "id", s->id);
        yyjson_mut_obj_add_strcpy(c->doc, o, "title", s->title);
        yyjson_mut_obj_add_int(c->doc, o, "messages", s->messages);
        yyjson_mut_obj_add_bool(c->doc, o, "current", !strcmp(s->id, S.current));
        yyjson_mut_obj_add_strcpy(c->doc, o, "link", ui_fmt("uw://ai/session/%s", s->id));
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_obj_add_val(c->doc, c->out, "sessions", arr);
    return true;
}

static bool cmd_read_session(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (id && !strncmp(id, "uw://ai/session/", 16)) id += 16;
    char *t = id ? ai_sessions_transcript(id, (int)api_num(c, "max_chars", 6000)) : NULL;
    if (!t) return api_fail(c, "找不到会话 %s（list_ai_sessions 查看）", id ? id : "");
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "title", find(id)->title);
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "transcript", t);
    uw_free(t);
    return true;
}

static bool cmd_rename_session(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (!id) id = S.current;
    if (!ai_sessions_rename(id, api_str(c, "title"))) return api_fail(c, "找不到会话");
    return true;
}

void ai_sessions_register_api(void) {
    static bool done;
    if (done) return;
    done = true;
    static const ApiCmd k[] = {
        { "list_ai_sessions", "AI 会话", API_READ, "列出 AI 助手的全部会话 (id、标题、消息数、是否当前、深度链接 uw://ai/session/<id>)。", NULL, cmd_list_sessions },
        { "read_ai_session", "AI 会话", API_READ, "读取另一个会话的对话内容 (用户引用了某个会话链接，或需要参考以前的讨论时)。id 可以是会话 ID 或 uw://ai/session/<id> 链接。",
          "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"max_chars\":{\"type\":\"integer\"}},\"required\":[\"id\"]}", cmd_read_session },
        { "rename_ai_session", "AI 会话", API_READ, "给会话起一个简短的标题 (不传 id 则为当前会话)。",
          "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"title\":{\"type\":\"string\"}},\"required\":[\"title\"]}", cmd_rename_session },
    };
    api_register(k, (int)UW_ARRAY_COUNT(k));
}
