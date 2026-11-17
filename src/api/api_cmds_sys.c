/* System-level commands: app settings (output / exhibition / schedule / remote), devices, recent projects,
 * export, help search and the AI plan. Descriptions are written for the AI model. */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../app/settings.h"
#include "../media/audio_out.h"
#include "../media/media.h"
#include "../kiosk/kiosk.h"
#include "../platform/window.h"
#include "../platform/dialogs.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)
#define OUT_NUM(k, v) yyjson_mut_obj_add_real(c->doc, c->out, k, (f64)(v))
#define OUT_INT(k, v) yyjson_mut_obj_add_int(c->doc, c->out, k, (i64)(v))
#define OUT_BOOL(k, v) yyjson_mut_obj_add_bool(c->doc, c->out, k, v)
#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)

static void hm(int m, char out[8]) { snprintf(out, 8, "%02d:%02d", (m / 60) % 24, m % 60); }
static int parse_hm(const char *s) {
    int h = 0, m = 0;
    if (!s || sscanf(s, "%d:%d", &h, &m) < 1 || h < 0 || h > 24 || m < 0 || m > 59) return -1;
    return UW_MIN(h * 60 + m, 24 * 60);
}

/* "current" -> the open project's file; otherwise an existing .uwv path. */
static bool resolve_project(ApiCall *c, const char *v, char *out, size_t n) {
    if (!v || !v[0]) { out[0] = 0; return true; }
    if (!strcmp(v, "current")) {
        if (!E->path) return api_fail(c, "当前项目还没有保存，请先调用 save_project 保存为 .uwv");
        snprintf(out, n, "%s", E->path);
        return true;
    }
    if (!uw_str_ends_with_ci(v, ".uwv")) return api_fail(c, "项目需要是 .uwv 文件：%s", v);
    if (!uw_file_exists(v)) return api_fail(c, "文件不存在：%s", v);
    snprintf(out, n, "%s", v);
    return true;
}

static yyjson_mut_val *settings_json(yyjson_mut_doc *d) {
    AppSettings *s = &g_settings;
    yyjson_mut_val *r = yyjson_mut_obj(d);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, o, "monitor", s->monitor);
    yyjson_mut_obj_add_bool(d, o, "custom_rect", s->custom_rect);
    yyjson_mut_val *rc = yyjson_mut_arr(d);
    for (int i = 0; i < 4; i++) yyjson_mut_arr_add_int(d, rc, s->rect[i]);
    yyjson_mut_obj_add_val(d, o, "rect", rc);
    yyjson_mut_obj_add_strcpy(d, o, "audio_device", s->audio_device[0] ? s->audio_device : "(系统默认)");
    yyjson_mut_obj_add_bool(d, o, "hw_decode", s->hw_decode);
    yyjson_mut_obj_add_val(d, r, "output", o);
    yyjson_mut_val *k = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, k, "project", s->kiosk_project);
    yyjson_mut_obj_add_strcpy(d, k, "library_dir", s->library_dir);
    yyjson_mut_obj_add_bool(d, k, "autostart", sys_get_autostart());
    yyjson_mut_obj_add_bool(d, k, "file_association", sys_file_assoc_registered());
    yyjson_mut_obj_add_val(d, r, "kiosk", k);
    yyjson_mut_val *sc = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, sc, "enabled", s->sched_enabled);
    yyjson_mut_obj_add_str(d, sc, "default_action", s->sched_default == SCHED_PLAY ? "play" : "standby");
    yyjson_mut_obj_add_strcpy(d, sc, "default_project", s->sched_default_project);
    yyjson_mut_val *rules = yyjson_mut_arr(d);
    for (int i = 0; i < s->nrules; i++) {
        SchedRule *ru = &s->rules[i];
        yyjson_mut_val *ro = yyjson_mut_obj(d);
        yyjson_mut_obj_add_bool(d, ro, "enabled", ru->enabled);
        yyjson_mut_val *days = yyjson_mut_arr(d);
        for (int b = 0; b < 7; b++) if ((ru->days >> b) & 1) yyjson_mut_arr_add_int(d, days, b + 1);
        yyjson_mut_obj_add_val(d, ro, "days", days);
        char a[8], b2[8];
        hm(ru->start_min, a);
        hm(ru->end_min, b2);
        yyjson_mut_obj_add_strcpy(d, ro, "start", a);
        yyjson_mut_obj_add_strcpy(d, ro, "end", b2);
        yyjson_mut_obj_add_str(d, ro, "action", ru->action == SCHED_PLAY ? "play" : "standby");
        yyjson_mut_obj_add_strcpy(d, ro, "project", ru->project);
        yyjson_mut_arr_append(rules, ro);
    }
    yyjson_mut_obj_add_val(d, sc, "rules", rules);
    yyjson_mut_obj_add_val(d, r, "schedule", sc);
    yyjson_mut_val *rm = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, rm, "enabled", s->remote_enabled);
    yyjson_mut_obj_add_int(d, rm, "port", s->remote_port);
    yyjson_mut_obj_add_bool(d, rm, "pin_set", strlen(s->remote_pin) >= 4);
    char ip[64];
    remote_lan_ip(ip, sizeof ip);
    yyjson_mut_obj_add_strcpy(d, rm, "url", ui_fmt("http://%s:%d/", ip[0] ? ip : "本机IP", s->remote_port));
    yyjson_mut_obj_add_val(d, r, "remote", rm);
    static const char *modes[] = { "none", "auto", "manual" };
    yyjson_mut_obj_add_str(d, r, "ai_approval_mode", modes[UW_CLAMP(s->ai_confirm_mode, 0, 2)]);
    return r;
}

static bool cmd_get_settings(ApiCall *c) {
    OUT_VAL("settings", settings_json(c->doc));
    OUT_STR("note", "monitor=-1 表示自动选择 7680×1080 超宽屏；schedule 的 days 中 1=周一 … 7=周日；PIN 码不会返回明文。");
    return true;
}

static bool cmd_list_devices(ApiCall *c) {
    UwMonitor m[16];
    int n = uw_monitors(m, 16);
    int uw = uw_monitor_pick_ultrawide(m, n);
    yyjson_mut_val *ma = yyjson_mut_arr(c->doc);
    for (int i = 0; i < n; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_int(c->doc, o, "index", i);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", m[i].name);
        yyjson_mut_obj_add_int(c->doc, o, "width", m[i].w);
        yyjson_mut_obj_add_int(c->doc, o, "height", m[i].h);
        yyjson_mut_obj_add_int(c->doc, o, "refresh", m[i].refresh);
        yyjson_mut_obj_add_bool(c->doc, o, "primary", m[i].primary);
        yyjson_mut_obj_add_bool(c->doc, o, "auto_selected", i == uw);
        yyjson_mut_arr_append(ma, o);
    }
    OUT_VAL("monitors", ma);
    UwAudioDevice dev[32];
    int nd = audio_out_list(dev, 32);
    yyjson_mut_val *aa = yyjson_mut_arr(c->doc);
    for (int i = 0; i < nd; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "name", dev[i].name);
        yyjson_mut_obj_add_bool(c->doc, o, "is_default", dev[i].is_default);
        yyjson_mut_arr_append(aa, o);
    }
    OUT_VAL("audio_devices", aa);
    return true;
}

static bool cmd_set_output(ApiCall *c) {
    AppSettings *s = &g_settings;
    if (api_has(c, "monitor")) {
        int m = (int)api_num(c, "monitor", -1);
        UwMonitor mons[16];
        int n = uw_monitors(mons, 16);
        if (m < -1 || m >= n) return api_fail(c, "monitor 需要 -1 (自动) 或 0~%d，先用 list_devices 查看", n - 1);
        s->monitor = m;
    }
    if (api_has(c, "custom_rect")) s->custom_rect = api_bool(c, "custom_rect", false);
    yyjson_val *rc = api_val(c, "rect");
    if (rc) {
        if (!yyjson_is_arr(rc) || yyjson_arr_size(rc) != 4) return api_fail(c, "rect 需要 [x, y, 宽, 高]");
        for (int i = 0; i < 4; i++) s->rect[i] = (int)yyjson_get_num(yyjson_arr_get(rc, (size_t)i));
        if (s->rect[2] < 64 || s->rect[3] < 64) return api_fail(c, "输出区域太小");
        s->custom_rect = true;
    }
    const char *ad = api_str(c, "audio_device");
    if (ad) {
        if (ad[0] && strcmp(ad, "default")) {
            UwAudioDevice dev[32];
            int nd = audio_out_list(dev, 32), found = -1;
            for (int i = 0; i < nd; i++) if (!strcmp(dev[i].name, ad) || strstr(dev[i].name, ad)) { found = i; break; }
            if (found < 0) return api_fail(c, "找不到声音设备「%s」，先用 list_devices 查看名称", ad);
            snprintf(s->audio_device, sizeof s->audio_device, "%s", dev[found].name);
        } else s->audio_device[0] = 0;
    }
    if (api_has(c, "hw_decode")) { s->hw_decode = api_bool(c, "hw_decode", true); media_set_hw_allowed(s->hw_decode); }
    settings_save();
    OUT_VAL("settings", settings_json(c->doc));
    OUT_STR("note", "设置已保存，下次全屏播放或进入展厅模式时生效。");
    return true;
}

static bool cmd_set_kiosk(ApiCall *c) {
    AppSettings *s = &g_settings;
    if (api_has(c, "project")) {
        char path[260];
        if (!resolve_project(c, api_str(c, "project"), path, sizeof path)) return false;
        snprintf(s->kiosk_project, sizeof s->kiosk_project, "%s", path);
    }
    const char *lib = api_str(c, "library_dir");
    if (lib) {
        if (!strcmp(lib, "current_folder")) {
            if (!E->path) return api_fail(c, "当前项目尚未保存，无法使用其所在文件夹");
            char *d = uw_path_dirname(E->path);
            snprintf(s->library_dir, sizeof s->library_dir, "%s", d);
            uw_free(d);
        } else if (!lib[0]) s->library_dir[0] = 0;
        else {
            DWORD attr;
            wchar_t *w = uw_utf8_to_wide(lib);
            attr = GetFileAttributesW(w);
            uw_free(w);
            if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return api_fail(c, "文件夹不存在：%s", lib);
            snprintf(s->library_dir, sizeof s->library_dir, "%s", lib);
        }
    }
    if (api_has(c, "autostart")) {
        bool on = api_bool(c, "autostart", false);
        if (on && !s->kiosk_project[0]) return api_fail(c, "开启开机自启前需要先设置展厅播放项目 (project)");
        if (!sys_set_autostart(on)) return api_fail(c, "写入开机启动项失败");
        s->autostart = on;
    }
    if (api_bool(c, "file_association", false) && !sys_register_file_assoc()) return api_fail(c, "关联 .uwv 文件失败");
    settings_save();
    OUT_VAL("settings", settings_json(c->doc));
    return true;
}

static int parse_days(ApiCall *c, yyjson_val *v) {
    if (yyjson_is_str(v)) {
        const char *s = yyjson_get_str(v);
        if (!strcmp(s, "weekdays")) return 0x1F;
        if (!strcmp(s, "weekend")) return 0x60;
        if (!strcmp(s, "everyday") || !strcmp(s, "all")) return 0x7F;
        api_fail(c, "days 需要数组 [1..7] 或 weekdays / weekend / everyday");
        return -1;
    }
    if (!yyjson_is_arr(v)) return 0x7F;
    int bits = 0;
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(v, i, n, it) {
        int d = (int)yyjson_get_num(it);
        if (d < 1 || d > 7) { api_fail(c, "days 中的数字需要 1 (周一) ~ 7 (周日)"); return -1; }
        bits |= 1 << (d - 1);
    }
    return bits;
}

static bool cmd_set_schedule(ApiCall *c) {
    AppSettings *s = &g_settings;
    AppSettings backup = *s;
    if (api_has(c, "enabled")) s->sched_enabled = api_bool(c, "enabled", false);
    const char *da = api_str(c, "default_action");
    if (da) s->sched_default = !strcmp(da, "play") ? SCHED_PLAY : SCHED_STANDBY;
    if (api_has(c, "default_project")) {
        char path[260];
        if (!resolve_project(c, api_str(c, "default_project"), path, sizeof path)) { *s = backup; return false; }
        snprintf(s->sched_default_project, sizeof s->sched_default_project, "%s", path);
    }
    yyjson_val *rules = api_val(c, "rules");
    if (rules) {
        if (!yyjson_is_arr(rules)) { *s = backup; return api_fail(c, "rules 需要数组（会整体替换现有规则）"); }
        if (yyjson_arr_size(rules) > MAX_RULES) { *s = backup; return api_fail(c, "最多 %d 条规则", MAX_RULES); }
        s->nrules = 0;
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(rules, i, n, it) {
            SchedRule *r = &s->rules[s->nrules];
            memset(r, 0, sizeof *r);
            yyjson_val *en = yyjson_obj_get(it, "enabled");
            r->enabled = en ? yyjson_get_bool(en) : true;
            int days = parse_days(c, yyjson_obj_get(it, "days"));
            if (days < 0) { *s = backup; return false; }
            r->days = (u8)days;
            r->start_min = parse_hm(yyjson_get_str(yyjson_obj_get(it, "start")));
            r->end_min = parse_hm(yyjson_get_str(yyjson_obj_get(it, "end")));
            if (r->start_min < 0 || r->end_min < 0) { *s = backup; return api_fail(c, "第 %d 条规则的 start / end 需要 \"HH:MM\" 格式", (int)i + 1); }
            const char *act = yyjson_get_str(yyjson_obj_get(it, "action"));
            r->action = act && !strcmp(act, "standby") ? SCHED_STANDBY : SCHED_PLAY;
            if (r->action == SCHED_PLAY) {
                const char *pj = yyjson_get_str(yyjson_obj_get(it, "project"));
                if (!resolve_project(c, pj ? pj : "", r->project, sizeof r->project)) { *s = backup; return false; }
            }
            s->nrules++;
        }
    }
    settings_save();
    OUT_VAL("settings", settings_json(c->doc));
    return true;
}

static bool cmd_set_remote(ApiCall *c) {
    AppSettings *s = &g_settings;
    const char *pin = api_str(c, "pin");
    if (pin) {
        size_t L = strlen(pin);
        if (L < 4 || L > 12) return api_fail(c, "PIN 码需要 4~12 位数字");
        for (size_t i = 0; i < L; i++) if (pin[i] < '0' || pin[i] > '9') return api_fail(c, "PIN 码只能包含数字");
        snprintf(s->remote_pin, sizeof s->remote_pin, "%s", pin);
    }
    if (api_has(c, "port")) {
        int port = (int)api_num(c, "port", 8686);
        if (port < 1024 || port > 65535) return api_fail(c, "端口需要 1024~65535");
        s->remote_port = port;
    }
    if (api_has(c, "enabled")) {
        bool on = api_bool(c, "enabled", false);
        if (on && strlen(s->remote_pin) < 4) return api_fail(c, "启用遥控前需要设置 4~12 位数字 PIN 码 (pin)");
        s->remote_enabled = on;
    }
    settings_save();
    OUT_VAL("settings", settings_json(c->doc));
    OUT_STR("note", "遥控只在展厅模式 (开机自启或「立即进入展厅模式」) 下运行。");
    return true;
}

static bool cmd_open_settings(ApiCall *c) {
    static const char *tabs[] = { "venue", "output", "kiosk", "schedule", "remote", "ai", "local_ai", "about" };
    const char *t = api_str(c, "tab");
    int k = SET_TAB_VENUE;
    if (t) {
        k = -1;
        for (int i = 0; i < SET_TAB_COUNT; i++) if (!strcmp(t, tabs[i])) k = i;
        if (k < 0) return api_fail(c, "tab 需要 venue / output / kiosk / schedule / remote / ai / local_ai / about");
    }
    editor_open_settings(k);
    return true;
}

static bool cmd_recent(ApiCall *c) {
    yyjson_mut_val *a = yyjson_mut_arr(c->doc);
    for (int i = 0; i < g_settings.nrecent; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_int(c->doc, o, "index", i);
        yyjson_mut_obj_add_strcpy(c->doc, o, "path", g_settings.recent[i]);
        yyjson_mut_obj_add_bool(c->doc, o, "exists", uw_file_exists(g_settings.recent[i]));
        yyjson_mut_arr_append(a, o);
    }
    OUT_VAL("recent", a);
    OUT_STR("current", E->path ? E->path : "");
    return true;
}

/* ---- export ------------------------------------------------------------------------------------------- */
static bool cmd_export(ApiCall *c) {
    if (editor_export_running()) return api_fail(c, "已有导出任务正在进行，可用 get_export_status 查看进度");
    ExportOptions o;
    memset(&o, 0, sizeof o);
    o.fps = (int)api_num(c, "fps", 30);
    if (o.fps != 25 && o.fps != 30 && o.fps != 50 && o.fps != 60) return api_fail(c, "fps 需要 25 / 30 / 50 / 60");
    const char *fmt = api_str(c, "format");
    int fi = !fmt || !strcmp(fmt, "mp4") ? 0 : !strcmp(fmt, "mov") ? 1 : !strcmp(fmt, "mkv") ? 2 : !strcmp(fmt, "webm") ? 3 : -1;
    if (fi < 0) return api_fail(c, "format 需要 mp4 / mov / mkv / webm");
    const char *codec = api_str(c, "codec");
    if (!codec) codec = fi == 1 ? "prores" : fi == 3 ? "vp9" : "hevc";
    o.codec = !strcmp(codec, "hevc") ? UW_EXP_HEVC : !strcmp(codec, "av1") ? UW_EXP_AV1 : !strcmp(codec, "h264") ? UW_EXP_H264
            : !strcmp(codec, "prores") ? UW_EXP_PRORES : !strcmp(codec, "vp9") ? UW_EXP_VP9 : -1;
    if (o.codec < 0) return api_fail(c, "codec 需要 hevc / h264 / av1 / prores / vp9");
    if (fi == 3 && o.codec != UW_EXP_VP9 && o.codec != UW_EXP_AV1) return api_fail(c, "WebM 只支持 vp9 / av1");
    if (o.codec == UW_EXP_PRORES && fi != 1) return api_fail(c, "ProRes 需要 format=mov");
    f64 scale = api_num(c, "scale", 1.0);
    if (scale < 0.05 || scale > 1.0) return api_fail(c, "scale 需要 0.05 ~ 1 (1 = 原尺寸)");
    o.width = ((int)lround(E->proj->canvas_w * scale)) & ~1;
    o.height = ((int)lround(E->proj->canvas_h * scale)) & ~1;
    o.start = api_num(c, "start", 0);
    o.end = api_num(c, "end", 0);
    o.audio = api_bool(c, "audio", true);
    o.bitrate_mbps = (int)api_num(c, "bitrate_mbps", 0);
    const char *base = E->path ? uw_path_filename(E->path) : "超宽画面";
    char def[200];
    snprintf(def, sizeof def, "%s", base);
    char *dot = strrchr(def, '.');
    if (dot && E->path) *dot = 0;
    static const char *exts[] = { "mp4", "mov", "mkv", "webm" };
    static const UwFileKind kinds[] = { UW_FILES_EXPORT, UW_FILES_EXPORT_MOV, UW_FILES_EXPORT_MKV, UW_FILES_EXPORT_WEBM };
    char *name = uw_fmt("%s_%dx%d.%s", def, o.width, o.height, exts[fi]);
    char *path = uw_dialog_save(E->win ? uw_window_hwnd(E->win) : NULL, "导出视频（AI 请求）", kinds[fi], name);
    uw_free(name);
    if (!path) return api_fail(c, "用户取消了导出");
    snprintf(o.path, sizeof o.path, "%s", path);
    uw_free(path);
    char err[256];
    if (!editor_export_start(&o, err, sizeof err)) return api_fail(c, "%s", err);
    OUT_STR("path", o.path);
    OUT_STR("note", "导出已在后台开始，界面显示进度。可稍后用 get_export_status 查询，不要频繁轮询。");
    return true;
}

static bool cmd_export_status(ApiCall *c) {
    EditorExportInfo in;
    editor_export_info(&in);
    OUT_BOOL("running", in.running);
    OUT_BOOL("finished", in.finished);
    OUT_BOOL("failed", in.failed);
    OUT_NUM("progress", round(in.progress * 1000) / 1000);
    if (in.running) OUT_NUM("eta_seconds", round(in.eta));
    OUT_STR("path", in.path);
    if (in.error[0]) OUT_STR("error", in.error);
    return true;
}

static bool cmd_export_cancel(ApiCall *c) {
    if (!editor_export_running()) return api_fail(c, "当前没有正在进行的导出");
    editor_export_cancel();
    return true;
}

/* ---- help docs search ------------------------------------------------------------------------------------- */
typedef struct HelpHit { char file[64]; char title[160]; const char *body; size_t len; f32 score; } HelpHit;

static f32 score_text(const char *hay, size_t n, const char *q) {
    /* terms = space-separated words; CJK runs are additionally split into bigrams */
    f32 sc = 0;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", q);
    for (char *tok = strtok(buf, " ,，、"); tok; tok = strtok(NULL, " ,，、")) {
        size_t tl = strlen(tok);
        if (!tl) continue;
        char *h = uw_strndup(hay, n);
        for (char *p = h; (p = strstr(p, tok)); p += tl) sc += 3.0f;
        /* bigrams for CJK (3-byte UTF-8 chars) */
        for (size_t i = 0; i + 6 <= tl; i += 3) {
            char bg[7];
            memcpy(bg, tok + i, 6);
            bg[6] = 0;
            if ((u8)bg[0] < 0xE0) continue;
            for (char *p = h; (p = strstr(p, bg)); p += 6) sc += 1.0f;
        }
        uw_free(h);
    }
    return sc;
}

static bool cmd_search_help(ApiCall *c) {
    const char *q = api_str(c, "query");
    if (!q || !q[0]) return api_fail(c, "缺少 query");
    char *dir = uw_exe_dir();
    char *docs = uw_path_join(dir, "docs");
    char *pattern = uw_path_join(docs, "*.md");
    wchar_t *wp = uw_utf8_to_wide(pattern);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    uw_free(wp);
    HelpHit hits[6];
    int nh = 0;
    char **bufs = NULL;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char *fname = uw_wide_to_utf8(fd.cFileName);
            char *full = uw_path_join(docs, fname);
            void *data;
            size_t size;
            if (uw_read_file(full, &data, &size)) {
                char *text = (char *)data;
                uw_vec_push(bufs, text);
                /* split into sections at markdown headings */
                const char *sec = text, *title = NULL;
                size_t tlen = 0;
                for (const char *p = text;; ) {
                    const char *nl = strchr(p, '\n');
                    bool end = !nl;
                    bool heading = p[0] == '#';
                    if ((heading && p != sec) || end) {
                        const char *sec_end = end ? text + size : p;
                        f32 sc = score_text(sec, (size_t)(sec_end - sec), q);
                        if (title) sc += 2.0f * score_text(title, tlen, q);
                        if (sc > 0) {
                            int slot = nh < 6 ? nh++ : -1;
                            if (slot < 0) { int mi = 0; for (int i = 1; i < 6; i++) if (hits[i].score < hits[mi].score) mi = i; if (hits[mi].score < sc) slot = mi; }
                            if (slot >= 0) {
                                HelpHit *hh = &hits[slot];
                                snprintf(hh->file, sizeof hh->file, "%s", fname);
                                snprintf(hh->title, sizeof hh->title, "%.*s", (int)UW_MIN(tlen, sizeof hh->title - 1), title ? title : "");
                                hh->body = sec;
                                hh->len = (size_t)(sec_end - sec);
                                hh->score = sc;
                            }
                        }
                        sec = p;
                    }
                    if (heading) { title = p; while (*title == '#' || *title == ' ') title++; tlen = (size_t)((nl ? nl : text + size) - title); if (tlen && title[tlen - 1] == '\r') tlen--; }
                    if (end) break;
                    p = nl + 1;
                }
            }
            uw_free(full);
            uw_free(fname);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    /* best first */
    for (int i = 0; i < nh; i++) for (int k = i + 1; k < nh; k++) if (hits[k].score > hits[i].score) { HelpHit t = hits[i]; hits[i] = hits[k]; hits[k] = t; }
    yyjson_mut_val *arr = yyjson_mut_arr(c->doc);
    for (int i = 0; i < UW_MIN(nh, 4); i++) {
        yyjson_mut_val *o = yyjson_mut_obj(c->doc);
        yyjson_mut_obj_add_strcpy(c->doc, o, "doc", hits[i].file);
        yyjson_mut_obj_add_strcpy(c->doc, o, "section", hits[i].title);
        /* cut at ~900 bytes on a UTF-8 boundary */
        size_t L = UW_MIN(hits[i].len, (size_t)900);
        while (L < hits[i].len && L > 0 && ((u8)hits[i].body[L] & 0xC0) == 0x80) L--;
        yyjson_mut_obj_add_strncpy(c->doc, o, "text", hits[i].body, L);
        yyjson_mut_arr_append(arr, o);
    }
    OUT_VAL("results", arr);
    if (!nh) OUT_STR("note", uw_file_exists(docs) ? "手册中没有找到相关内容，请换个关键词" : "未找到使用手册 (docs 文件夹)");
    for (size_t i = 0; i < uw_vec_len(bufs); i++) uw_free(bufs[i]);
    uw_vec_free(bufs);
    uw_free(pattern);
    uw_free(docs);
    uw_free(dir);
    return true;
}

/* ---- plan (shown as a checklist in the AI panel) ------------------------------------------------------------- */
static bool cmd_update_plan(ApiCall *c) {
    yyjson_val *steps = api_val(c, "steps");
    if (!yyjson_is_arr(steps) || !yyjson_arr_size(steps)) return api_fail(c, "steps 需要非空数组 [{\"title\":..., \"status\":...}]");
    if (yyjson_arr_size(steps) > 12) return api_fail(c, "计划最多 12 步，请合并步骤");
    int done = 0, doing = 0;
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(steps, i, n, it) {
        const char *t = yyjson_get_str(yyjson_obj_get(it, "title"));
        const char *s = yyjson_get_str(yyjson_obj_get(it, "status"));
        if (!t || !t[0]) return api_fail(c, "第 %d 步缺少 title", (int)i + 1);
        if (s && strcmp(s, "pending") && strcmp(s, "in_progress") && strcmp(s, "done") && strcmp(s, "skipped"))
            return api_fail(c, "status 需要 pending / in_progress / done / skipped");
        if (s && (!strcmp(s, "done") || !strcmp(s, "skipped"))) done++;
        if (s && !strcmp(s, "in_progress")) doing++;
    }
    OUT_INT("steps", (int)n);
    OUT_INT("completed", done);
    if (done == (int)n) OUT_STR("note", "计划全部完成，请向用户简要总结结果。");
    else if (!doing) OUT_STR("note", "提示：把正在执行的一步标为 in_progress，用户能看到进度。");
    return true;
}

#define S(x) x
static const ApiCmd k_sys[] = {
    { "update_plan", "规划", API_READ, "发布或更新本轮任务的执行计划，用户会在对话中看到一个带进度的清单。复杂任务开始前先调用一次 (第一步 in_progress，其余 pending)，之后每完成一步再调用，传入完整的步骤列表和最新状态。", S("{\"type\":\"object\",\"properties\":{\"steps\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\",\"description\":\"一句话描述这一步\"},\"status\":{\"type\":\"string\",\"enum\":[\"pending\",\"in_progress\",\"done\",\"skipped\"]}},\"required\":[\"title\",\"status\"]}}},\"required\":[\"steps\"]}"), cmd_update_plan },
    { "search_help_docs", "帮助", API_READ, "在软件使用手册中搜索 (关键词可用空格分隔)，返回最相关的章节原文。回答“怎么用 / 在哪里设置”类问题前先查阅。", S("{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}"), cmd_search_help },
    { "get_app_settings", "展厅与系统", API_READ, "获取软件设置：播放输出 (显示器/输出区域/声卡/硬件解码)、展厅模式 (播放项目/项目库/开机自启/文件关联)、定时计划、局域网遥控、AI 审批模式。", NULL, cmd_get_settings },
    { "list_devices", "展厅与系统", API_READ, "列出本机显示器 (分辨率、刷新率、是否被自动选为超宽输出) 和声音输出设备。", NULL, cmd_list_devices },
    { "set_output_settings", "展厅与系统", API_DANGER, "设置全屏播放的输出：monitor (-1 自动选择超宽屏，或 list_devices 中的 index)、custom_rect + rect [x,y,宽,高] 自定义输出区域、audio_device (设备名称，\"default\" 为系统默认)、hw_decode 显卡硬件解码。", S("{\"type\":\"object\",\"properties\":{\"monitor\":{\"type\":\"integer\"},\"custom_rect\":{\"type\":\"boolean\"},\"rect\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"audio_device\":{\"type\":\"string\"},\"hw_decode\":{\"type\":\"boolean\"}}}"), cmd_set_output },
    { "set_kiosk_settings", "展厅与系统", API_DANGER, "设置展厅模式：project 开机后播放的项目 (\"current\" 表示当前已保存的项目，或 list_recent_projects 中的路径)、library_dir 遥控可切换的项目库文件夹 (\"current_folder\" 为当前项目所在文件夹)、autostart 开机自动进入展厅模式、file_association=true 关联 .uwv 文件双击播放。", S("{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\"},\"library_dir\":{\"type\":\"string\"},\"autostart\":{\"type\":\"boolean\"},\"file_association\":{\"type\":\"boolean\"}}}"), cmd_set_kiosk },
    { "set_schedule", "展厅与系统", API_DANGER, "设置定时播放计划 (展厅模式下生效)：enabled、default_action 规则之外的时间 play / standby、default_project、rules (整体替换) 每条 {days: [1..7] 或 \"weekdays\"/\"weekend\"/\"everyday\", start \"HH:MM\", end \"HH:MM\" (可跨午夜), action play/standby, project \"current\" 或路径}。", S("{\"type\":\"object\",\"properties\":{\"enabled\":{\"type\":\"boolean\"},\"default_action\":{\"type\":\"string\",\"enum\":[\"play\",\"standby\"]},\"default_project\":{\"type\":\"string\"},\"rules\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"enabled\":{\"type\":\"boolean\"},\"days\":{},\"start\":{\"type\":\"string\"},\"end\":{\"type\":\"string\"},\"action\":{\"type\":\"string\",\"enum\":[\"play\",\"standby\"]},\"project\":{\"type\":\"string\"}},\"required\":[\"start\",\"end\"]}}}}"), cmd_set_schedule },
    { "set_remote", "展厅与系统", API_DANGER, "设置局域网遥控 (手机浏览器控制展厅播放)：enabled、port (默认 8686)、pin 4~12 位数字 PIN 码。", S("{\"type\":\"object\",\"properties\":{\"enabled\":{\"type\":\"boolean\"},\"port\":{\"type\":\"integer\"},\"pin\":{\"type\":\"string\"}}}"), cmd_set_remote },
    { "open_settings", "界面", API_UI, "打开设置对话框的某个分页给用户看：venue 场地配置 / output / kiosk / schedule / remote / ai / local_ai 本地 AI 组件（语音识别、文字识别模型的下载与管理）/ about。", S("{\"type\":\"object\",\"properties\":{\"tab\":{\"type\":\"string\",\"enum\":[\"venue\",\"output\",\"kiosk\",\"schedule\",\"remote\",\"ai\",\"local_ai\",\"about\"]}}}"), cmd_open_settings },
    { "list_recent_projects", "素材与文件", API_READ, "列出最近打开过的项目文件路径，以及当前项目路径。", NULL, cmd_recent },
    { "export_video", "导出", API_DANGER | API_UI, "把当前项目导出为视频文件。会弹出对话框让用户选择保存位置，导出在后台进行。format mp4 (默认) / mov / mkv / webm；codec hevc (默认，显卡硬件编码，画质最好) / h264 (兼容性最好，任何播放器都能打开) / av1 / prores (剪辑母版，需 mov) / vp9 (网页，需 webm)；scale 输出尺寸比例 (1 原尺寸，0.5 一半)；fps 25/30/50/60；start/end 导出范围 (秒)；audio 是否包含声音；bitrate_mbps (0 自动)。常用：展厅母版 = mp4+hevc+1；通用播放 = mp4+h264+0.5；剪辑 = mov+prores。", S("{\"type\":\"object\",\"properties\":{\"format\":{\"type\":\"string\",\"enum\":[\"mp4\",\"mov\",\"mkv\",\"webm\"]},\"scale\":{\"type\":\"number\"},\"fps\":{\"type\":\"integer\",\"enum\":[25,30,50,60]},\"codec\":{\"type\":\"string\",\"enum\":[\"hevc\",\"h264\",\"av1\",\"prores\",\"vp9\"]},\"start\":{\"type\":\"number\"},\"end\":{\"type\":\"number\"},\"audio\":{\"type\":\"boolean\"},\"bitrate_mbps\":{\"type\":\"integer\"}}}"), cmd_export },
    { "get_export_status", "导出", API_READ, "查看导出进度：running、progress (0~1)、eta_seconds、finished、failed、path。", NULL, cmd_export_status },
    { "cancel_export", "导出", 0, "取消正在进行的导出 (已写入的文件会被删除)。", NULL, cmd_export_cancel },
};

void api_register_sys(void) { api_register(k_sys, (int)UW_ARRAY_COUNT(k_sys)); }
