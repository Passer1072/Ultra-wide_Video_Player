#include "settings.h"
#include "yyjson.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <wincrypt.h>

AppSettings g_settings;

/* UW_SETTINGS_DIR overrides the location (isolated tests, documentation screenshots). */
char *settings_dir(void) {
    const char *env = getenv("UW_SETTINGS_DIR");
    if (env && *env) { uw_mkdirs(env); return uw_strdup(env); }
    return uw_appdata_dir();
}

static void defaults(AppSettings *s) {
    memset(s, 0, sizeof *s);
    s->dark_theme = true;
    s->monitor = -1;
    s->hw_decode = true;
    s->watchdog = true;
    s->remote_port = 8686;
    s->sched_default = SCHED_STANDBY;
    s->ai_confirm_mode = 1;
    s->ai_max_steps = 30;
    snprintf(s->ai_vision_model, sizeof s->ai_vision_model, "deepseek-flash");
    s->active_provider = 0;
    s->player_volume = 1.0f;
    s->player_drawer = true;
    /* DeepSeek official is preconfigured (the user only fills in the API key) */
    AiProvider *p = &s->providers[s->nproviders++];
    snprintf(p->id, sizeof p->id, "deepseek");
    snprintf(p->name, sizeof p->name, "DeepSeek 官方");
    snprintf(p->base_url, sizeof p->base_url, "https://api.deepseek.com");
    /* models per api-docs.deepseek.com (checked 2026-11): deepseek-flash, deepseek-v4-pro; thinking is on by default */
    snprintf(p->model, sizeof p->model, "deepseek-flash");
    snprintf(p->models[0], 96, "deepseek-flash");
    snprintf(p->models[1], 96, "deepseek-v4-pro");
    p->nmodels = 2;
    p->reasoning = true;
    p->temperature = 0.3f;
    p->max_tokens = 8192;      /* thinking counts against it; writing effect code needs room */
    p->supports_tools = true;
    p->timeout_s = 120;
}

/* ---- DPAPI helpers --------------------------------------------------------------------------- */
static const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static char *b64enc(const u8 *d, size_t n) {
    char *o = (char *)uw_alloc(((n + 2) / 3) * 4 + 1);
    size_t j = 0;
    for (size_t i = 0; i < n; i += 3) {
        u32 v = (u32)d[i] << 16 | (i + 1 < n ? (u32)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o[j++] = B64[(v >> 18) & 63];
        o[j++] = B64[(v >> 12) & 63];
        o[j++] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        o[j++] = i + 2 < n ? B64[v & 63] : '=';
    }
    return o;
}
static u8 *b64dec(const char *s, size_t *n) {
    size_t L = strlen(s);
    u8 *o = (u8 *)uw_alloc(L / 4 * 3 + 3);
    size_t j = 0;
    u32 v = 0;
    int bits = 0;
    for (size_t i = 0; i < L; i++) {
        const char *p = strchr(B64, s[i]);
        if (!p || s[i] == '=') continue;
        v = (v << 6) | (u32)(p - B64);
        bits += 6;
        if (bits >= 8) { bits -= 8; o[j++] = (u8)((v >> bits) & 255); }
    }
    *n = j;
    return o;
}
static char *protect(const char *plain) {
    if (!plain || !plain[0]) return uw_strdup("");
    DATA_BLOB in = { (DWORD)strlen(plain), (BYTE *)plain }, out = { 0 };
    if (!CryptProtectData(&in, L"UltraWall", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) return uw_strdup("");
    char *s = b64enc(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}
static void unprotect(const char *enc, char *out, size_t outn) {
    out[0] = 0;
    if (!enc || !enc[0]) return;
    size_t n;
    u8 *raw = b64dec(enc, &n);
    DATA_BLOB in = { (DWORD)n, raw }, res = { 0 };
    if (CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &res)) {
        size_t k = UW_MIN((size_t)res.cbData, outn - 1);
        memcpy(out, res.pbData, k);
        out[k] = 0;
        SecureZeroMemory(res.pbData, res.cbData);
        LocalFree(res.pbData);
    }
    uw_free(raw);
}

/* ---- load / save --------------------------------------------------------------------------------- */
static const char *js(yyjson_val *o, const char *k, const char *def) { yyjson_val *v = yyjson_obj_get(o, k); return yyjson_is_str(v) ? yyjson_get_str(v) : def; }
static f64 jnum(yyjson_val *o, const char *k, f64 def) { yyjson_val *v = yyjson_obj_get(o, k); return yyjson_is_num(v) ? yyjson_get_num(v) : def; }
static bool jb(yyjson_val *o, const char *k, bool def) { yyjson_val *v = yyjson_obj_get(o, k); return yyjson_is_bool(v) ? yyjson_get_bool(v) : def; }
#define CPY(dst, src) snprintf(dst, sizeof dst, "%s", src)

void settings_load(void) {
    defaults(&g_settings);
    char *dir = settings_dir();
    char *path = uw_path_join(dir, "settings.json");
    void *data;
    size_t size;
    if (uw_read_file(path, &data, &size)) {
        yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
        yyjson_val *r = yyjson_doc_get_root(d);
        AppSettings *s = &g_settings;
        if (r) {
            s->dark_theme = jb(r, "dark_theme", true);
            s->pro_mode = jb(r, "pro_mode", false);
            CPY(s->default_venue, js(r, "default_venue", ""));
            CPY(s->live_peer, js(r, "live_peer", ""));
            yyjson_val *rec = yyjson_obj_get(r, "recent");
            size_t i, n;
            yyjson_val *it;
            s->nrecent = 0;
            yyjson_arr_foreach(rec, i, n, it) if (s->nrecent < 8 && yyjson_is_str(it)) CPY(s->recent[s->nrecent++], yyjson_get_str(it));
            yyjson_val *o = yyjson_obj_get(r, "output");
            if (o) {
                s->monitor = (int)jnum(o, "monitor", -1);
                s->custom_rect = jb(o, "custom_rect", false);
                yyjson_val *rc = yyjson_obj_get(o, "rect");
                for (int k = 0; k < 4; k++) s->rect[k] = (int)yyjson_get_num(yyjson_arr_get(rc, (size_t)k));
                CPY(s->audio_device, js(o, "audio_device", ""));
                s->hw_decode = jb(o, "hw_decode", true);
            }
            s->start_mode = UW_CLAMP((int)jnum(r, "start_mode", 0), 0, 2);
            s->file_open_mode = UW_CLAMP((int)jnum(r, "file_open_mode", 0), 0, 2);
            s->assoc_nag_off = jb(r, "assoc_nag_off", false);
            yyjson_val *pl = yyjson_obj_get(r, "player");
            if (pl) {
                s->player_repeat = UW_CLAMP((int)jnum(pl, "repeat", 0), 0, 2);
                s->player_volume = (f32)UW_CLAMP(jnum(pl, "volume", 1.0), 0.0, 2.0);
                s->player_view = UW_CLAMP((int)jnum(pl, "view", 0), 0, 1);
                s->player_drawer = jb(pl, "drawer", true);
                s->nplayer_files = 0;
                yyjson_arr_foreach(yyjson_obj_get(pl, "files"), i, n, it)
                    if (s->nplayer_files < MAX_PLAYER_FILES && yyjson_is_str(it)) CPY(s->player_files[s->nplayer_files++], yyjson_get_str(it));
            }
            yyjson_val *k = yyjson_obj_get(r, "kiosk");
            if (k) {
                s->watchdog = jb(k, "watchdog", true);
                CPY(s->kiosk_project, js(k, "project", ""));
            }
            yyjson_val *ap = yyjson_obj_get(r, "autoplay");
            if (ap) {
                CPY(s->autoplay_path, js(ap, "path", ""));
                s->autoplay_repeat = UW_CLAMP((int)jnum(ap, "repeat", 0), 0, 1);
                s->autoplay_mute = jb(ap, "mute", false);
                CPY(s->library_dir, js(k, "library_dir", ""));
            }
            yyjson_val *sc = yyjson_obj_get(r, "schedule");
            if (sc) {
                s->sched_enabled = jb(sc, "enabled", false);
                s->sched_default = !strcmp(js(sc, "default_action", "standby"), "play") ? SCHED_PLAY : SCHED_STANDBY;
                CPY(s->sched_default_project, js(sc, "default_project", ""));
                s->nrules = 0;
                yyjson_arr_foreach(yyjson_obj_get(sc, "rules"), i, n, it) {
                    if (s->nrules >= MAX_RULES) break;
                    SchedRule *ru = &s->rules[s->nrules++];
                    ru->enabled = jb(it, "enabled", true);
                    ru->days = (u8)jnum(it, "days", 0x1F);
                    ru->start_min = (int)jnum(it, "start", 540);
                    ru->end_min = (int)jnum(it, "end", 1080);
                    ru->action = !strcmp(js(it, "action", "play"), "standby") ? SCHED_STANDBY : SCHED_PLAY;
                    CPY(ru->project, js(it, "project", ""));
                }
            }
            yyjson_val *rm = yyjson_obj_get(r, "remote");
            if (rm) {
                s->remote_enabled = jb(rm, "enabled", false);
                s->remote_port = (int)jnum(rm, "port", 8686);
                char pin[64];
                unprotect(js(rm, "pin_enc", ""), pin, sizeof pin);
                CPY(s->remote_pin, pin);
            }
            yyjson_val *ai = yyjson_obj_get(r, "ai");
            if (ai) {
                s->active_provider = (int)jnum(ai, "active", 0);
                s->ai_confirm_mode = (int)jnum(ai, "confirm_mode", 1);
                s->ai_max_steps = (int)jnum(ai, "max_steps", 30);
                CPY(s->ai_vision_model, js(ai, "vision_model", "deepseek-flash"));
                s->ai_vision_notice = yyjson_get_bool(yyjson_obj_get(ai, "vision_notice"));
                yyjson_val *pa = yyjson_obj_get(ai, "providers");
                if (yyjson_arr_size(pa)) {
                    s->nproviders = 0;
                    yyjson_arr_foreach(pa, i, n, it) {
                        if (s->nproviders >= MAX_PROVIDERS) break;
                        AiProvider *p = &s->providers[s->nproviders++];
                        memset(p, 0, sizeof *p);
                        CPY(p->id, js(it, "id", ""));
                        CPY(p->name, js(it, "name", ""));
                        CPY(p->base_url, js(it, "base_url", ""));
                        CPY(p->model, js(it, "model", ""));
                        CPY(p->proxy, js(it, "proxy", ""));
                        p->temperature = (f32)jnum(it, "temperature", 0.3);
                        p->max_tokens = (int)jnum(it, "max_tokens", 8192);
                        if (p->max_tokens == 4096) p->max_tokens = 8192;   /* the old default: too small once the model thinks before writing code */
                        p->supports_tools = jb(it, "supports_tools", true);
                        p->supports_vision = jb(it, "supports_vision", false);
                        p->reasoning = jb(it, "reasoning", false);
                        p->thinking = (int)jnum(it, "thinking", 0);
                        p->timeout_s = (int)jnum(it, "timeout", 120);
                        unprotect(js(it, "key_enc", ""), p->api_key, sizeof p->api_key);
                        size_t mi, mn;
                        yyjson_val *m;
                        yyjson_arr_foreach(yyjson_obj_get(it, "models"), mi, mn, m) if (p->nmodels < 16 && yyjson_is_str(m)) CPY(p->models[p->nmodels++], yyjson_get_str(m));
                    }
                }
                if (s->active_provider >= s->nproviders) s->active_provider = 0;
            }
        }
        if (!r) UW_LOGW("settings: %s is not valid JSON, using defaults", path);
        else UW_LOGI("settings: loaded %s", path);
        yyjson_doc_free(d);
        uw_free(data);
    }
    {
        int am = sys_get_autostart_mode();
        g_settings.autostart = am == 1;
        g_settings.autoplay_on = am == 2;
    }
    uw_free(path);
    uw_free(dir);
}

bool settings_save(void) {
    AppSettings *s = &g_settings;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, r, "dark_theme", s->dark_theme);
    yyjson_mut_obj_add_bool(d, r, "pro_mode", s->pro_mode);
    yyjson_mut_obj_add_strcpy(d, r, "default_venue", s->default_venue);
    yyjson_mut_obj_add_strcpy(d, r, "live_peer", s->live_peer);
    yyjson_mut_val *rec = yyjson_mut_arr(d);
    for (int i = 0; i < s->nrecent; i++) yyjson_mut_arr_add_strcpy(d, rec, s->recent[i]);
    yyjson_mut_obj_add_val(d, r, "recent", rec);
    yyjson_mut_obj_add_int(d, r, "start_mode", s->start_mode);
    yyjson_mut_obj_add_int(d, r, "file_open_mode", s->file_open_mode);
    yyjson_mut_obj_add_bool(d, r, "assoc_nag_off", s->assoc_nag_off);
    yyjson_mut_val *pl = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, pl, "repeat", s->player_repeat);
    yyjson_mut_obj_add_real(d, pl, "volume", s->player_volume);
    yyjson_mut_obj_add_int(d, pl, "view", s->player_view);
    yyjson_mut_obj_add_bool(d, pl, "drawer", s->player_drawer);
    yyjson_mut_val *pf = yyjson_mut_arr(d);
    for (int i = 0; i < s->nplayer_files; i++) yyjson_mut_arr_add_strcpy(d, pf, s->player_files[i]);
    yyjson_mut_obj_add_val(d, pl, "files", pf);
    yyjson_mut_obj_add_val(d, r, "player", pl);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, o, "monitor", s->monitor);
    yyjson_mut_obj_add_bool(d, o, "custom_rect", s->custom_rect);
    yyjson_mut_val *rc = yyjson_mut_arr(d);
    for (int k = 0; k < 4; k++) yyjson_mut_arr_add_int(d, rc, s->rect[k]);
    yyjson_mut_obj_add_val(d, o, "rect", rc);
    yyjson_mut_obj_add_strcpy(d, o, "audio_device", s->audio_device);
    yyjson_mut_obj_add_bool(d, o, "hw_decode", s->hw_decode);
    yyjson_mut_obj_add_val(d, r, "output", o);
    yyjson_mut_val *k = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, k, "watchdog", s->watchdog);
    yyjson_mut_obj_add_strcpy(d, k, "project", s->kiosk_project);
    yyjson_mut_obj_add_strcpy(d, k, "library_dir", s->library_dir);
    yyjson_mut_obj_add_val(d, r, "kiosk", k);
    yyjson_mut_val *ap = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, ap, "path", s->autoplay_path);
    yyjson_mut_obj_add_int(d, ap, "repeat", s->autoplay_repeat);
    yyjson_mut_obj_add_bool(d, ap, "mute", s->autoplay_mute);
    yyjson_mut_obj_add_val(d, r, "autoplay", ap);
    yyjson_mut_val *sc = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, sc, "enabled", s->sched_enabled);
    yyjson_mut_obj_add_str(d, sc, "default_action", s->sched_default == SCHED_PLAY ? "play" : "standby");
    yyjson_mut_obj_add_strcpy(d, sc, "default_project", s->sched_default_project);
    yyjson_mut_val *rules = yyjson_mut_arr(d);
    for (int i = 0; i < s->nrules; i++) {
        SchedRule *ru = &s->rules[i];
        yyjson_mut_val *ro = yyjson_mut_obj(d);
        yyjson_mut_obj_add_bool(d, ro, "enabled", ru->enabled);
        yyjson_mut_obj_add_int(d, ro, "days", ru->days);
        yyjson_mut_obj_add_int(d, ro, "start", ru->start_min);
        yyjson_mut_obj_add_int(d, ro, "end", ru->end_min);
        yyjson_mut_obj_add_str(d, ro, "action", ru->action == SCHED_PLAY ? "play" : "standby");
        yyjson_mut_obj_add_strcpy(d, ro, "project", ru->project);
        yyjson_mut_arr_append(rules, ro);
    }
    yyjson_mut_obj_add_val(d, sc, "rules", rules);
    yyjson_mut_obj_add_val(d, r, "schedule", sc);
    yyjson_mut_val *rm = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, rm, "enabled", s->remote_enabled);
    yyjson_mut_obj_add_int(d, rm, "port", s->remote_port);
    char *pin = protect(s->remote_pin);
    yyjson_mut_obj_add_strcpy(d, rm, "pin_enc", pin);
    uw_free(pin);
    yyjson_mut_obj_add_val(d, r, "remote", rm);
    yyjson_mut_val *ai = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, ai, "active", s->active_provider);
    yyjson_mut_obj_add_int(d, ai, "confirm_mode", s->ai_confirm_mode);
    yyjson_mut_obj_add_int(d, ai, "max_steps", s->ai_max_steps);
    yyjson_mut_obj_add_strcpy(d, ai, "vision_model", s->ai_vision_model);
    yyjson_mut_obj_add_bool(d, ai, "vision_notice", s->ai_vision_notice);
    yyjson_mut_val *pa = yyjson_mut_arr(d);
    for (int i = 0; i < s->nproviders; i++) {
        AiProvider *p = &s->providers[i];
        yyjson_mut_val *po = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, po, "id", p->id);
        yyjson_mut_obj_add_strcpy(d, po, "name", p->name);
        yyjson_mut_obj_add_strcpy(d, po, "base_url", p->base_url);
        yyjson_mut_obj_add_strcpy(d, po, "model", p->model);
        yyjson_mut_obj_add_strcpy(d, po, "proxy", p->proxy);
        yyjson_mut_obj_add_real(d, po, "temperature", p->temperature);
        yyjson_mut_obj_add_int(d, po, "max_tokens", p->max_tokens);
        yyjson_mut_obj_add_bool(d, po, "supports_tools", p->supports_tools);
        yyjson_mut_obj_add_bool(d, po, "supports_vision", p->supports_vision);
        yyjson_mut_obj_add_bool(d, po, "reasoning", p->reasoning);
        yyjson_mut_obj_add_int(d, po, "thinking", p->thinking);
        yyjson_mut_obj_add_int(d, po, "timeout", p->timeout_s);
        char *ke = protect(p->api_key);
        yyjson_mut_obj_add_strcpy(d, po, "key_enc", ke);
        uw_free(ke);
        yyjson_mut_val *ms = yyjson_mut_arr(d);
        for (int m = 0; m < p->nmodels; m++) yyjson_mut_arr_add_strcpy(d, ms, p->models[m]);
        yyjson_mut_obj_add_val(d, po, "models", ms);
        yyjson_mut_arr_append(pa, po);
    }
    yyjson_mut_obj_add_val(d, ai, "providers", pa);
    yyjson_mut_obj_add_val(d, r, "ai", ai);
    yyjson_mut_doc_set_root(d, r);
    size_t len;
    char *json = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, &len);
    yyjson_mut_doc_free(d);
    char *dir = settings_dir();
    char *path = uw_path_join(dir, "settings.json");
    char *tmp = uw_fmt("%s.tmp", path);
    bool ok = uw_write_file(tmp, json, len);
    if (ok) {
        wchar_t *wt = uw_utf8_to_wide(tmp), *wp = uw_utf8_to_wide(path);
        ok = MoveFileExW(wt, wp, MOVEFILE_REPLACE_EXISTING) != 0;
        uw_free(wt);
        uw_free(wp);
    }
    free(json);
    uw_free(tmp);
    uw_free(path);
    uw_free(dir);
    return ok;
}

void settings_add_recent(const char *path) {
    AppSettings *s = &g_settings;
    int k = -1;
    for (int i = 0; i < s->nrecent; i++) if (!uw_stricmp(s->recent[i], path)) k = i;
    if (k < 0) k = s->nrecent < 8 ? s->nrecent++ : 7;
    for (int i = k; i > 0; i--) memcpy(s->recent[i], s->recent[i - 1], sizeof s->recent[i]);
    CPY(s->recent[0], path);
}

/* ---- system integration -------------------------------------------------------------------------- */
static const wchar_t *RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *RUN_NAME = L"UltraWallKiosk";

static void exe_path(wchar_t *out, DWORD n) { GetModuleFileNameW(NULL, out, n); }

bool sys_set_autostart(bool on) { return sys_set_autostart_mode(on ? 1 : 0); }

bool sys_set_autostart_mode(int mode) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
    LONG r;
    if (mode) {
        wchar_t exe[MAX_PATH], cmd[MAX_PATH + 32];
        exe_path(exe, MAX_PATH);
        swprintf(cmd, MAX_PATH + 32, L"\"%s\" %s", exe, mode == 2 ? L"--autoplay" : L"--kiosk");
        r = RegSetValueExW(k, RUN_NAME, 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, RUN_NAME);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

bool sys_get_autostart(void) { return sys_get_autostart_mode() == 1; }

int sys_get_autostart_mode(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    wchar_t buf[MAX_PATH + 64] = { 0 };
    DWORD n = sizeof buf - sizeof(wchar_t), type = 0;
    LSTATUS r = RegQueryValueExW(k, RUN_NAME, NULL, &type, (BYTE *)buf, &n);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) return 0;
    return wcsstr(buf, L"--autoplay") ? 2 : 1;
}

static bool set_reg_str(HKEY root, const wchar_t *path, const wchar_t *name, const wchar_t *val) {
    HKEY k;
    if (RegCreateKeyExW(root, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

bool sys_register_file_assoc(void) {
    wchar_t exe[MAX_PATH], buf[MAX_PATH + 64];
    exe_path(exe, MAX_PATH);
    bool ok = set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\.uwv", NULL, L"UltraWall.Project");
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project", NULL, L"超宽幕项目");
    swprintf(buf, MAX_PATH + 64, L"\"%s\",0", exe);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\DefaultIcon", NULL, buf);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell", NULL, L"open");
    /* open = the program decides (asks 编辑 / 播放, or the remembered choice); play / edit are explicit right-click entries */
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\open", NULL, L"打开");
    swprintf(buf, MAX_PATH + 64, L"\"%s\" \"%%1\"", exe);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\open\\command", NULL, buf);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\play", NULL, L"全屏播放");
    swprintf(buf, MAX_PATH + 64, L"\"%s\" --player \"%%1\"", exe);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\play\\command", NULL, buf);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\edit", NULL, L"在编辑器中打开");
    swprintf(buf, MAX_PATH + 64, L"\"%s\" --edit \"%%1\"", exe);
    ok &= set_reg_str(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\edit\\command", NULL, buf);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return ok;
}

char *sys_file_assoc_target(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\open\\command", 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return NULL;
    wchar_t buf[MAX_PATH * 2] = { 0 };
    DWORD n = sizeof buf - sizeof(wchar_t), type = 0;
    LSTATUS r = RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)buf, &n);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return NULL;
    wchar_t *s = buf, *e;
    if (*s == L'"') { s++; e = wcschr(s, L'"'); }
    else e = wcschr(s, L' ');
    if (e) *e = 0;
    return uw_wide_to_utf8(s);
}

bool sys_file_assoc_elsewhere(void) {
    char *t = sys_file_assoc_target();
    if (!t) return false;
    wchar_t exe[MAX_PATH];
    exe_path(exe, MAX_PATH);
    char *me = uw_wide_to_utf8(exe);
    bool other = uw_stricmp(t, me) != 0;
    uw_free(t);
    uw_free(me);
    return other;
}

bool sys_file_assoc_registered(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\UltraWall.Project\\shell\\open\\command", 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

/* ---- schedule ------------------------------------------------------------------------------------- */
int sched_evaluate(const AppSettings *s, int wd, int mins, SchedAction *action, const char **project) {
    for (int i = 0; i < s->nrules; i++) {
        const SchedRule *r = &s->rules[i];
        if (!r->enabled) continue;
        bool hit;
        if (r->end_min > r->start_min) {
            hit = (r->days & (1 << wd)) && mins >= r->start_min && mins < r->end_min;
        } else {
            /* overnight: today from start, or yesterday's rule until end */
            int yd = (wd + 6) % 7;
            hit = ((r->days & (1 << wd)) && mins >= r->start_min) || ((r->days & (1 << yd)) && mins < r->end_min);
        }
        if (hit) {
            *action = r->action;
            *project = r->project[0] ? r->project : s->kiosk_project;
            return i;
        }
    }
    *action = s->sched_default;
    *project = s->sched_default_project[0] ? s->sched_default_project : s->kiosk_project;
    return -1;
}
