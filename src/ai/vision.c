#include "vision.h"
#include "agent.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>

bool vision_target_get(VisionTarget *t, char *why, size_t wn) {
    memset(t, 0, sizeof *t);
    return ai_vision_target(t->url, sizeof t->url, t->headers, sizeof t->headers, t->model, sizeof t->model, t->proxy, sizeof t->proxy, why, wn);
}

char *vision_base64(const u8 *p, size_t n) {
    DWORD len = 0;
    if (!CryptBinaryToStringA(p, (DWORD)n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, NULL, &len)) return uw_strdup("");
    char *s = (char *)uw_alloc(len + 1);
    if (!CryptBinaryToStringA(p, (DWORD)n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, s, &len)) s[0] = 0;
    return s;
}

size_t vision_utf8_prefix(const char *s, size_t max_bytes) {
    size_t n = strlen(s);
    if (n <= max_bytes) return n;
    size_t k = max_bytes;
    while (k > 0 && ((u8)s[k] & 0xC0) == 0x80) k--;      /* do not split a multi-byte character */
    return k;
}

char *vision_utf8_clean(const char *s) {
    size_t n = s ? strlen(s) : 0;
    char *o = (char *)uw_alloc(n + 1);
    size_t j = 0;
    for (size_t i = 0; i < n;) {
        u8 c = (u8)s[i];
        int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = len > 0 && i + (size_t)len <= n;
        for (int k = 1; ok && k < len; k++) ok = ((u8)s[i + (size_t)k] & 0xC0) == 0x80;
        if (ok) { memcpy(o + j, s + i, (size_t)len); j += (size_t)len; i += (size_t)len; }
        else { o[j++] = '?'; i++; }
    }
    o[j] = 0;
    return o;
}

char *vision_request_body(const char *model, const char *system, const char *user_text, const VisionImg *imgs, int n,
                          bool json, int max_tokens) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, o, "model", model);
    yyjson_mut_val *msgs = yyjson_mut_arr(d);
    yyjson_mut_val *sm = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, sm, "role", "system");
    char *sys_clean = vision_utf8_clean(system), *user_clean = vision_utf8_clean(user_text);    /* JSON needs valid UTF-8 */
    yyjson_mut_obj_add_strcpy(d, sm, "content", sys_clean);
    yyjson_mut_arr_append(msgs, sm);
    yyjson_mut_val *um = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, um, "role", "user");      /* images are only accepted in user messages */
    yyjson_mut_val *content = yyjson_mut_arr(d);
    yyjson_mut_val *tb = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, tb, "type", "text");
    yyjson_mut_obj_add_strcpy(d, tb, "text", user_clean);
    uw_free(sys_clean);
    uw_free(user_clean);
    yyjson_mut_arr_append(content, tb);
    for (int i = 0; i < n; i++) {
        char *b64 = vision_base64(imgs[i].jpg, imgs[i].len);
        char *url = uw_fmt("data:image/jpeg;base64,%s", b64);
        uw_free(b64);
        yyjson_mut_val *ib = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, ib, "type", "image_url");
        yyjson_mut_val *iu = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, iu, "url", url);
        yyjson_mut_obj_add_val(d, ib, "image_url", iu);
        yyjson_mut_arr_append(content, ib);
        uw_free(url);
    }
    yyjson_mut_obj_add_val(d, um, "content", content);
    yyjson_mut_arr_append(msgs, um);
    yyjson_mut_obj_add_val(d, o, "messages", msgs);
    yyjson_mut_obj_add_bool(d, o, "stream", false);
    yyjson_mut_obj_add_real(d, o, "temperature", 0.3);
    if (max_tokens > 0) yyjson_mut_obj_add_int(d, o, "max_tokens", max_tokens);
    /* DeepSeek: no hidden reasoning for looking at pictures - measured on real videos it reads the same facts 2-5x
       faster and its reasoning would count against max_tokens (UW_VISION_THINKING=1 turns it back on) */
    const char *th = getenv("UW_VISION_THINKING");
    if (!strncmp(model, "deepseek", 8) && !(th && th[0] == '1')) {
        yyjson_mut_val *tk = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, tk, "type", "disabled");
        yyjson_mut_obj_add_val(d, o, "thinking", tk);
    }
    if (json) {
        yyjson_mut_val *rf = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, rf, "type", "json_object");
        yyjson_mut_obj_add_val(d, o, "response_format", rf);
    }
    yyjson_mut_doc_set_root(d, o);
    char *s = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(d);
    if (!s) return NULL;
    char *out = uw_strdup(s);
    free(s);
    return out;
}

static void on_body(void *user, const char *data, size_t n) { uw_str_appendn((UwStr *)user, data, n); }

static bool mock_answer(const char *kind, VisionReply *out, char *err, size_t errn) {
    const char *mf = getenv("UW_VISION_MOCK");
    if (!mf || !*mf) return false;
    void *data;
    size_t size;
    if (!uw_read_file(mf, &data, &size)) { snprintf(err, errn, "UW_VISION_MOCK: 读不到 %s", mf); out->mocked = true; return true; }
    yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    yyjson_val *v = d ? yyjson_obj_get(yyjson_doc_get_root(d), kind) : NULL;
    if (!v && d) v = yyjson_obj_get(yyjson_doc_get_root(d), "default");
    if (v) {
        if (yyjson_is_str(v)) out->text = uw_strdup(yyjson_get_str(v));
        else { char *s = yyjson_val_write(v, 0, NULL); out->text = uw_strdup(s); free(s); }
    } else snprintf(err, errn, "UW_VISION_MOCK: 没有 %s 的预设回答", kind);
    if (d) yyjson_doc_free(d);
    out->mocked = true;
    return true;
}

bool vision_ask(const VisionTarget *t, const char *kind, const char *system, const char *user_text, const VisionImg *imgs, int n,
                bool json, int max_tokens, HttpCancel *cancel, VisionReply *out, char *err, size_t errn) {
    memset(out, 0, sizeof *out);
    err[0] = 0;
    f64 t0 = uw_time_now();
    size_t img_bytes = 0;
    for (int i = 0; i < n; i++) img_bytes += imgs[i].len;
    if (mock_answer(kind, out, err, errn)) {
        UW_LOGI("vision: mock answer for %s (%d images, %zu KB)", kind, n, img_bytes / 1024);
        return out->text != NULL;
    }
    char *body = vision_request_body(t->model, system, user_text, imgs, n, json, max_tokens);
    if (!body) { snprintf(err, errn, "无法生成请求（文字编码有误）"); return false; }
    UwStr resp = { 0 };
    HttpReq r;
    memset(&r, 0, sizeof r);
    r.url = t->url;
    r.method = "POST";
    r.headers = t->headers;
    r.body = body;
    r.body_len = strlen(body);
    r.proxy = t->proxy;
    r.timeout_ms = 240000;
    r.on_data = on_body;
    r.user = &resp;
    r.cancel = cancel;
    HttpResult res;
    memset(&res, 0, sizeof res);
    UW_LOGI("vision: asking %s about %d images (%zu KB request)", t->model, n, strlen(body) / 1024);
    bool ok = http_request(&r, &res);
    uw_free(body);
    out->seconds = uw_time_now() - t0;
    if (cancel && cancel->flag) { snprintf(err, errn, "已取消"); uw_free(resp.ptr); return false; }
    if (!ok || res.status == 0) {
        snprintf(err, errn, "连接 AI 失败：%s", res.err[0] ? res.err : "无响应");
        uw_free(resp.ptr);
        return false;
    }
    yyjson_doc *d = resp.ptr ? yyjson_read(resp.ptr, resp.len, 0) : NULL;
    yyjson_val *root = d ? yyjson_doc_get_root(d) : NULL;
    if (res.status != 200) {
        const char *msg = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(root, "error"), "message"));
        if (res.status == 400 && msg && (strstr(msg, "image") || strstr(msg, "multimodal") || strstr(msg, "content")))
            snprintf(err, errn, "模型 %s 不能看图片（%s）。请在「设置 › AI 助手」把看图模型设为 deepseek-flash。", t->model, msg);
        else snprintf(err, errn, "AI 返回错误 %d：%s", res.status, msg ? msg : (resp.ptr ? resp.ptr : ""));
        if (strlen(err) > 400) err[400] = 0;
        if (d) yyjson_doc_free(d);
        uw_free(resp.ptr);
        return false;
    }
    yyjson_val *ch = yyjson_arr_get(yyjson_obj_get(root, "choices"), 0);
    const char *content = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(ch, "message"), "content"));
    const char *finish = yyjson_get_str(yyjson_obj_get(ch, "finish_reason"));
    yyjson_val *u = yyjson_obj_get(root, "usage");
    out->prompt_tokens = (int)yyjson_get_int(yyjson_obj_get(u, "prompt_tokens"));
    out->completion_tokens = (int)yyjson_get_int(yyjson_obj_get(u, "completion_tokens"));
    if (content && content[0]) out->text = uw_strdup(content);
    else snprintf(err, errn, finish && !strcmp(finish, "length") ? "AI 的回答超出长度上限被截断" : "AI 没有给出回答");
    UW_LOGI("vision: %s answered in %.1f s (%d + %d tokens, finish=%s)", t->model, out->seconds, out->prompt_tokens, out->completion_tokens,
            finish ? finish : "?");
    yyjson_doc_free(d);
    uw_free(resp.ptr);
    return out->text != NULL;
}

void vision_reply_free(VisionReply *r) { if (r) { uw_free(r->text); r->text = NULL; } }

yyjson_doc *vision_parse_json(const char *text) {
    if (!text) return NULL;
    const char *a = strchr(text, '{');
    const char *z = strrchr(text, '}');
    if (!a || !z || z < a) return NULL;
    yyjson_doc *d = yyjson_read(a, (size_t)(z - a + 1), YYJSON_READ_ALLOW_TRAILING_COMMAS);
    if (d && !yyjson_is_obj(yyjson_doc_get_root(d))) { yyjson_doc_free(d); d = NULL; }
    return d;
}
