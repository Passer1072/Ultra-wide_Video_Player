#include "player_app.h"
#include "player_core.h"
#include "../platform/window.h"
#include "../gfx/gfx.h"
#include "../compose/compose.h"
#include "../compose/layers.h"
#include "../engine/playback.h"
#include "../media/audio_out.h"
#include "../project/package.h"
#include "../project/project_json.h"
#include "../ui/ui_draw.h"
#include "../base/thread.h"
#include "../interact/interact.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_WINDOWS_UTF8
#include "stb_image_write.h"

void (*g_player_tick_hook)(void);    /* set by the kiosk module (schedule) */

UwProject *project_from_files(char **paths, int n) {
    UwProject *p = project_new();
    for (int i = 0; i < n; i++) {
        MediaInfo mi;
        if (!media_probe(paths[i], NULL, &mi)) continue;
        UwAsset a;
        memset(&a, 0, sizeof a);
        project_new_id(p, "a", a.id);
        a.type = mi.is_image ? UW_ASSET_IMAGE : (mi.has_video ? UW_ASSET_VIDEO : UW_ASSET_AUDIO);
        a.name = uw_strdup(uw_path_filename(paths[i]));
        a.src_path = uw_strdup(paths[i]);
        a.size = uw_file_size(paths[i]);
        a.info = mi;
        uw_vec_push(p->assets, a);
        if (a.type == UW_ASSET_VIDEO) {
            UwClip c;
            memset(&c, 0, sizeof c);
            project_new_id(p, "c", c.id);
            snprintf(c.asset, UW_ID_LEN, "%s", a.id);
            c.fit = UW_FIT_CONTAIN;
            c.scale = 1.0f;
            c.volume = 1.0f;
            c.transition = UW_TR_CROSSFADE;
            c.transition_dur = 1.0;
            project_defaults_fill(&c.fill);
            uw_vec_push(p->clips, c);
        }
    }
    return p;
}

UwProject *player_load_project(const char *path, void **package_out, char *err, size_t errn) {
    if (package_out) *package_out = NULL;
    err[0] = 0;
    if (uw_str_ends_with_ci(path, ".uwv")) {
        UwPackage *pk = package_open(path, err, errn);
        if (!pk) return NULL;
        UwProject *p = package_load_project(pk, err, errn);
        if (!p) { package_close(pk); return NULL; }
        if (package_out) *package_out = pk;
        return p;
    }
    if (uw_str_ends_with_ci(path, ".json")) {
        void *data;
        size_t size;
        if (!uw_read_file(path, &data, &size)) { snprintf(err, errn, "无法读取文件"); return NULL; }
        UwProject *p = project_from_json((const char *)data, size, err, errn);
        uw_free(data);
        return p;
    }
    char *one[1] = { (char *)path };
    return project_from_files(one, 1);
}

/* ---- command queue / status (thread safe) ------------------------------------------------- */
typedef struct QueuedCmd { PlayerCmd cmd; f64 value; char str[260]; } QueuedCmd;
static UwMutex g_qm = UW_MUTEX_INIT;
static QueuedCmd g_queue[64];
static int g_qn;
static PlayerStatus g_status;
static UwMutex g_sm = UW_MUTEX_INIT;

void player_post(PlayerCmd cmd, f64 value, const char *str) {
    uw_mutex_lock(&g_qm);
    if (g_qn < 64) {
        g_queue[g_qn].cmd = cmd;
        g_queue[g_qn].value = value;
        snprintf(g_queue[g_qn].str, sizeof g_queue[g_qn].str, "%s", str ? str : "");
        g_qn++;
    }
    uw_mutex_unlock(&g_qm);
}

void player_get_status(PlayerStatus *st) {
    uw_mutex_lock(&g_sm);
    *st = g_status;
    uw_mutex_unlock(&g_sm);
}

/* ---- player state (the bare output window; what is played lives in PlayerCore) ------------- */
typedef struct PlayerState {
    PlayerOptions opt;
    UwWindow *win;
    GfxSwapchain sc;
    PlayerCore core;
    bool stats;
    /* calibration */
    bool calib;
    int calib_sel;
    int calib_split0[2];
    bool calib_drag;
    /* cursor */
    f64 last_mouse;
    bool cursor_visible;
    f64 esc_down;
    /* window mode: F11 switches between the window and true fullscreen */
    UwMonitor fs_target;       /* exhibition output (ultra-wide display / custom rect) */
    bool has_fs_target;
    int  win_rect[4];          /* window placement when leaving a fullscreen the player started in */
    f64  esc_first;            /* first Esc of a double press */
    char hint[160];
    f64  hint_until;
    /* stats */
    int frames;
    f64 stat_t0, fps;
    f64 frame_ms_acc, frame_ms_max;
} PlayerState;

static void osd_draw(PlayerState *s, int cw, int ch) {
    PlayerCore *c = &s->core;
    uidraw_begin(cw, ch);
    if (s->stats) {
        PlaybackStatus st;
        playback_status(c->pb, &st);
        char lines[6][200];
        snprintf(lines[0], 200, "%s", c->proj->title ? c->proj->title : "");
        snprintf(lines[1], 200, "时间 %.1f / %.1f s   片段 %d / %d   %s", st.time, st.duration, st.clip_index + 1, (int)uw_vec_len(c->proj->clips), st.playing ? "播放中" : "已暂停");
        snprintf(lines[2], 200, "%.1f fps   渲染 %.2f ms   GPU %s", s->fps, s->frame_ms_acc, g_gfx->adapter_name);
        snprintf(lines[3], 200, "输出 %d×%d   画布 %d×%d   音频 %s", cw, ch, c->proj->canvas_w, c->proj->canvas_h, audio_out_active() ? audio_out_device_name() : "无");
        snprintf(lines[4], 200, "空格 暂停 · ←→ 跳转 · PgUp/PgDn 切换片段 · C 墙角校准 · T 测试图 · B 黑屏 · M 静音 · I 隐藏信息 · F11 全屏 · 连按两次 Esc 退出");
        UwRect box = { 24, 24, 1120, 190 };
        uidraw_rect(box, uw_rgba(0, 0, 0, 0.72f), ui_radius(14));
        for (int i = 0; i < 5; i++)
            uidraw_text(44, 66 + i * 34.0f, i == 0 ? FONT_BOLD : FONT_REGULAR, i == 0 ? 24 : 18, lines[i], (int)strlen(lines[i]), i == 4 ? uw_rgba(1, 1, 1, 0.6f) : uw_hex(0xFFFFFF, 1), 0);
    }
    if (s->calib) {
        UwProject *p = c->proj;
        f32 sc = c->dst.w / p->canvas_w;
        for (int i = 0; i < 2; i++) {
            f32 x = c->dst.x + p->split[i] * sc;
            bool sel = s->calib_sel == i;
            UwColor col = sel ? uw_hex(0xFF3B5C, 1) : uw_hex(0x00E5FF, 1);
            uidraw_rect((UwRect){ x - (sel ? 3.0f : 2.0f), c->dst.y, sel ? 6.0f : 4.0f, c->dst.h }, col, ui_radius(0));
            char lab[32];
            snprintf(lab, sizeof lab, "%d px", p->split[i]);
            UwRect chip = { x - 70, c->dst.y + c->dst.h * 0.5f - 24, 140, 48 };
            uidraw_rect(chip, col, ui_radius(24));
            uidraw_text_box(chip, FONT_BOLD, 26, lab, -1, uw_hex(0xFFFFFF, 1), 1);
        }
        const char *help = "墙角校准：拖动分割线对齐真实墙角  ·  Tab 切换  ·  ←→ 微调 (Shift ×10)  ·  Enter 保存  ·  Esc 取消";
        UwRect hb = { c->dst.x + c->dst.w * 0.5f - 700, c->dst.y + c->dst.h - 110, 1400, 60 };
        uidraw_rect(hb, uw_rgba(0, 0, 0, 0.75f), ui_radius(30));
        uidraw_text_box(hb, FONT_MEDIUM, 24, help, -1, uw_hex(0xFFFFFF, 1), 1);
    }
    f64 left = s->hint_until - uw_time_now();
    if (left > 0 && s->hint[0] && !s->calib) {
        /* short hint pill (key help, "press Esc again"), sized for the window it is shown in */
        int px = (int)UW_CLAMP(cw / 64.0f, 15.0f, 30.0f);
        f32 tw = font_measure(FONT_MEDIUM, px, s->hint, (int)strlen(s->hint), 0);
        f32 bw = tw + px * 2.4f, bh = px * 2.2f;
        UwRect hb = { (cw - bw) * 0.5f, ch - bh - UW_MAX(ch * 0.07f, 12.0f), bw, bh };
        f32 a = (f32)UW_CLAMP(left / 0.3, 0.0, 1.0);
        uidraw_rect(hb, uw_rgba(0, 0, 0, 0.78f * a), ui_radius(bh * 0.5f));
        uidraw_text_box(hb, FONT_MEDIUM, px, s->hint, -1, uw_rgba(1, 1, 1, a), 1);
    }
    uidraw_flush(s->sc.rtv);
}

static void show_hint(PlayerState *s, f64 seconds, const char *text) {
    snprintf(s->hint, sizeof s->hint, "%s", text);
    s->hint_until = uw_time_now() + seconds;
}

/* F11: true fullscreen (borderless over the exhibition display, or the monitor the window is on) <-> window */
static void set_fullscreen(PlayerState *s, bool on) {
    if (on == uw_window_is_fullscreen(s->win)) return;
    if (on) uw_window_enter_fullscreen(s->win, s->has_fs_target ? &s->fs_target : NULL, s->has_fs_target);
    else uw_window_exit_fullscreen(s->win, s->win_rect);
    int x, y, w, h;
    uw_window_get_rect(s->win, &x, &y, &w, &h);
    UW_LOGI("player: %s %dx%d @ %d,%d", on ? "fullscreen" : "windowed", w, h, x, y);
    show_hint(s, 2.5, on ? "全屏 · F11 返回窗口 · 连按两次 Esc 退出" : "窗口 · F11 全屏 · 连按两次 Esc 退出");
    s->last_mouse = uw_time_now();
}

static void update_status(PlayerState *s) {
    PlayerCore *c = &s->core;
    PlaybackStatus st;
    playback_status(c->pb, &st);
    uw_mutex_lock(&g_sm);
    g_status.playing = st.playing;
    g_status.standby = c->standby;
    g_status.muted = st.muted;
    g_status.test_pattern = c->test_pattern;
    g_status.time = st.time;
    g_status.duration = st.duration;
    g_status.clip_index = st.clip_index;
    g_status.clip_count = (int)uw_vec_len(c->proj->clips);
    g_status.volume = st.volume;
    g_status.fps = (f32)s->fps;
    snprintf(g_status.project, sizeof g_status.project, "%s", c->path);
    snprintf(g_status.title, sizeof g_status.title, "%s", c->proj->title ? c->proj->title : "");
    g_status.interactive = c->ix != NULL;
    InteractButton b[16];
    int nb = c->ix ? interact_buttons(c->ix, b, 16) : 0;
    g_status.nbuttons = nb;
    for (int i = 0; i < nb; i++) {
        snprintf(g_status.buttons[i].id, sizeof g_status.buttons[i].id, "%s", b[i].id);
        snprintf(g_status.buttons[i].label, sizeof g_status.buttons[i].label, "%s", b[i].label);
        snprintf(g_status.buttons[i].group, sizeof g_status.buttons[i].group, "%s", b[i].group);
    }
    uw_mutex_unlock(&g_sm);
}

static void player_frame(PlayerState *s) {
    PlayerCore *c = &s->core;
    int cw, ch;
    uw_window_size(s->win, &cw, &ch);
    if (cw <= 0 || ch <= 0 || uw_window_is_minimized(s->win)) { uw_sleep_ms(10); return; }
    if (cw != s->sc.w || ch != s->sc.h) gfx_swapchain_resize(&s->sc, cw, ch);
    f64 t0 = uw_time_now();
    player_core_compose(c, cw < c->proj->canvas_w);
    gfx_bind_target(s->sc.rtv, cw, ch);
    gfx_clear(s->sc.rtv, uw_rgba(0, 0, 0, 1));
    player_core_present(c, s->sc.rtv, cw, ch, (UwRect){ 0, 0, (f32)cw, (f32)ch }, NULL);
    if (s->stats || s->calib || s->hint_until > uw_time_now()) osd_draw(s, cw, ch);
    f64 t1 = uw_time_now();
    gfx_swapchain_present(&s->sc, true);
    f64 ms = (t1 - t0) * 1000.0;
    if (ms > s->frame_ms_max) s->frame_ms_max = ms;
    s->frames++;
    f64 now = uw_time_now();
    if (now - s->stat_t0 >= 1.0) {
        s->fps = s->frames / (now - s->stat_t0);
        s->frame_ms_acc = s->frame_ms_max;
        if (s->opt.show_stats) UW_LOGI("player: %.1f fps, worst frame %.2f ms", s->fps, s->frame_ms_max);
        s->frames = 0;
        s->frame_ms_max = 0;
        s->stat_t0 = now;
        update_status(s);
    }
    /* hide the cursor after 2 s without movement */
    if (s->cursor_visible && now - s->last_mouse > 2.0 && !s->calib) { uw_window_show_cursor(s->win, false); s->cursor_visible = false; }
}

static void redraw_cb(void *u) { player_frame((PlayerState *)u); }

static void calib_save(PlayerState *s) {
    PlayerCore *c = &s->core;
    s->calib = false;
    if (c->path[0] && uw_str_ends_with_ci(c->path, ".uwv") && c->package) {
        char err[256];
        if (package_save(c->path, c->proj, (UwPackage *)c->package, false, NULL, NULL, err, sizeof err))
            UW_LOGI("calibration saved to %s: split %d / %d", c->path, c->proj->split[0], c->proj->split[1]);
        else UW_LOGE("calibration save failed: %s", err);
    }
}

static void handle_cmd(PlayerState *s, const QueuedCmd *q) {
    if (q->cmd == PCMD_QUIT) uw_window_close(s->win);
    else player_core_command(&s->core, q->cmd, q->value, q->str);
    update_status(s);
}

static void handle_key(PlayerState *s, const UwEvent *e, bool *running) {
    UwProject *p = s->core.proj;
    if (s->calib) {
        int step = (e->mods & UW_MOD_SHIFT) ? 10 : 1;
        switch (e->key) {
        case VK_TAB: s->calib_sel ^= 1; break;
        case VK_LEFT: p->split[s->calib_sel] = UW_CLAMP(p->split[s->calib_sel] - step, s->calib_sel ? p->split[0] : 0, s->calib_sel ? p->canvas_w : p->split[1]); break;
        case VK_RIGHT: p->split[s->calib_sel] = UW_CLAMP(p->split[s->calib_sel] + step, s->calib_sel ? p->split[0] : 0, s->calib_sel ? p->canvas_w : p->split[1]); break;
        case VK_RETURN: calib_save(s); break;
        case VK_ESCAPE: p->split[0] = s->calib_split0[0]; p->split[1] = s->calib_split0[1]; s->calib = false; break;
        default: break;
        }
        return;
    }
    switch (e->key) {
    case VK_ESCAPE: case 'Q':
        if (e->repeat) break;
        if (s->opt.kiosk) {
            if (e->key == VK_ESCAPE) s->esc_down = uw_time_now();    /* kiosk: hold Esc for 2 s */
        } else {
            /* a single press must not end the show by accident: press twice within 1.5 s */
            f64 now = uw_time_now();
            if (s->esc_first > 0 && now - s->esc_first < 1.5) { UW_LOGI("player: closed by a double Esc"); *running = false; }
            else { s->esc_first = now; show_hint(s, 1.5, "再按一次 Esc 退出播放"); }
        }
        break;
    case VK_F11:
        if (!e->repeat && !s->opt.kiosk) set_fullscreen(s, !uw_window_is_fullscreen(s->win));
        break;
    case 'I': s->stats = !s->stats; break;
    case 'C':
        s->calib = true;
        s->calib_split0[0] = p->split[0];
        s->calib_split0[1] = p->split[1];
        uw_window_show_cursor(s->win, true);
        s->cursor_visible = true;
        break;
    default: player_core_key(&s->core, e); break;
    }
}

/* UW_PLAYER_EVENTS: keys scripted into the player for tests - "seconds key" pairs separated by ';'
   (key: F11, ESC, SPACE or a letter / virtual-key number). No desktop keyboard is involved. */
typedef struct ScriptedKey { f64 t; int vk; bool done; } ScriptedKey;
static int scripted_keys(ScriptedKey *out, int max) {
    const char *sc = getenv("UW_PLAYER_EVENTS");
    if (!sc || !*sc) return 0;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", sc);
    int n = 0;
    for (char *tok = strtok(buf, ";"); tok && n < max; tok = strtok(NULL, ";")) {
        float t;
        char name[32];
        if (sscanf(tok, " %f %31s", &t, name) != 2) continue;
        int vk = !strcmp(name, "F11") ? VK_F11 : !strcmp(name, "ESC") ? VK_ESCAPE : !strcmp(name, "SPACE") ? VK_SPACE : (int)strtol(name, NULL, 0);
        if (!vk) vk = toupper((unsigned char)name[0]);
        out[n].t = t;
        out[n].vk = vk;
        out[n].done = false;
        n++;
    }
    return n;
}

int player_run(UwProject *proj, const PlayerOptions *opt) {
    PlayerState *s = UW_NEW(PlayerState);
    s->opt = *opt;
    s->stats = opt->show_stats && !opt->kiosk;

    UwMonitor mons[16];
    int nm = uw_monitors(mons, 16);
    int mi = opt->monitor >= 0 && opt->monitor < nm ? opt->monitor : uw_monitor_pick_ultrawide(mons, nm);
    UwWindowDesc wd;
    memset(&wd, 0, sizeof wd);
    wd.title = UW_APP_NAME;
    /* the window used when not fullscreen: a canvas-shaped strip on the primary display */
    {
        int pm = 0;
        for (int i = 0; i < nm; i++) if (mons[i].primary) pm = i;
        int ww = (int)(mons[pm].ww * 0.92f);
        int hh = (int)((f32)ww * proj->canvas_h / proj->canvas_w) + 40;
        s->win_rect[0] = mons[pm].wx + (mons[pm].ww - ww) / 2;
        s->win_rect[1] = mons[pm].wy + (mons[pm].wh - hh) / 3;
        s->win_rect[2] = ww;
        s->win_rect[3] = hh;
    }
    /* where fullscreen goes: the custom output rectangle, else the exhibition display, else (no target) the monitor
       the window happens to be on */
    if (opt->use_custom_rect) {
        memset(&s->fs_target, 0, sizeof s->fs_target);
        s->fs_target.x = opt->rect[0]; s->fs_target.y = opt->rect[1]; s->fs_target.w = opt->rect[2]; s->fs_target.h = opt->rect[3];
        s->has_fs_target = true;
    } else if (mi >= 0) {
        s->fs_target = mons[mi];
        s->has_fs_target = true;
    }
    bool start_full = opt->use_custom_rect || (!opt->windowed && mi >= 0);
    if (start_full) {
        wd.x = s->fs_target.x; wd.y = s->fs_target.y; wd.w = s->fs_target.w; wd.h = s->fs_target.h;
        wd.borderless = true;
        wd.topmost = true;
        UW_LOGI("output: %s %dx%d @ %d,%d", s->fs_target.name, wd.w, wd.h, wd.x, wd.y);
    } else {
        wd.x = s->win_rect[0]; wd.y = s->win_rect[1]; wd.w = s->win_rect[2]; wd.h = s->win_rect[3];
        if (!opt->windowed) UW_LOGW("no ultra-wide display found - using a window on the primary display");
    }
    wd.touch = true;          /* touch walls / radar: every finger is its own pointer for the interactive scripts */
    s->win = uw_window_create(&wd);
    if (!s->win) { uw_free(s); return 2; }
    int cw, ch;
    uw_window_size(s->win, &cw, &ch);
    if (!gfx_swapchain_create(&s->sc, (HWND)uw_window_hwnd(s->win), cw, ch)) { uw_window_destroy(s->win); uw_free(s); return 3; }
    if (wd.borderless) uw_window_show_cursor(s->win, false);
    s->cursor_visible = !wd.borderless;
    uw_prevent_sleep(true);

    player_core_init(&s->core, opt->audio, opt->audio_device);
    player_core_set_project(&s->core, proj, opt->project_path, opt->package, false);   /* the caller owns both */
    update_status(s);
    s->stat_t0 = uw_time_now();
    uw_window_set_redraw_cb(s->win, redraw_cb, s);

    f64 start = uw_time_now();
    bool running = true;
    if (!start_full && !opt->kiosk) show_hint(s, 4.0, "F11 全屏 · 连按两次 Esc 退出 · 空格 暂停");
    ScriptedKey sk[16];
    int nsk = scripted_keys(sk, 16);
    while (running) {
        if (!uw_window_pump(s->win)) break;
        PlayerCore *c = &s->core;
        UwEvent e;
        while (uw_window_poll(s->win, &e)) {
            if (e.type == UW_EV_CLOSE) running = false;
            /* interactive content: touches and the mouse go to the scripts */
            if (e.type == UW_EV_TOUCH && !s->calib) player_core_pointer(c, e.key + 1, e.button, e.x, e.y);
            bool ix_mouse = player_core_interactive(c) && !s->calib;
            if (ix_mouse && e.type == UW_EV_MOUSE_DOWN && e.button == UW_MOUSE_LEFT) player_core_pointer(c, 0, 0, e.x, e.y);
            if (ix_mouse && e.type == UW_EV_MOUSE_MOVE && uw_key_down(VK_LBUTTON)) player_core_pointer(c, 0, 1, e.x, e.y);
            if (ix_mouse && e.type == UW_EV_MOUSE_UP && e.button == UW_MOUSE_LEFT) player_core_pointer(c, 0, 2, e.x, e.y);
            /* double click: fullscreen <-> window (not on the exhibition machine, where touches are clicks, and not when
               the content itself is interactive) */
            if (e.type == UW_EV_MOUSE_DOWN && e.button == UW_MOUSE_LEFT && e.clicks == 2 && !s->calib && !s->opt.kiosk && !ix_mouse)
                set_fullscreen(s, !uw_window_is_fullscreen(s->win));
            if (e.type == UW_EV_MOUSE_MOVE) {
                s->last_mouse = uw_time_now();
                if (!s->cursor_visible) { uw_window_show_cursor(s->win, true); s->cursor_visible = true; }
                if (s->calib && s->calib_drag) {
                    UwProject *p = c->proj;
                    int x = (int)lroundf((e.x - c->dst.x) / c->dst.w * p->canvas_w);
                    if (s->calib_sel == 0) p->split[0] = UW_CLAMP(x, 0, p->split[1]);
                    else p->split[1] = UW_CLAMP(x, p->split[0], p->canvas_w);
                }
            }
            if (e.type == UW_EV_MOUSE_DOWN && s->calib && e.button == UW_MOUSE_LEFT) {
                UwProject *p = c->proj;
                f32 x0 = c->dst.x + p->split[0] * c->dst.w / p->canvas_w, x1 = c->dst.x + p->split[1] * c->dst.w / p->canvas_w;
                s->calib_sel = fabsf(e.x - x0) <= fabsf(e.x - x1) ? 0 : 1;
                s->calib_drag = true;
            }
            if (e.type == UW_EV_MOUSE_UP) s->calib_drag = false;
            if (e.type == UW_EV_KEY_DOWN) handle_key(s, &e, &running);
            if (e.type == UW_EV_KEY_UP && e.key == VK_ESCAPE) s->esc_down = 0;
        }
        if (s->opt.kiosk && s->esc_down > 0 && uw_time_now() - s->esc_down > 2.0) running = false;
        for (int i = 0; i < nsk; i++) {
            if (sk[i].done || uw_time_now() - start < sk[i].t) continue;
            sk[i].done = true;
            UwEvent ke;
            memset(&ke, 0, sizeof ke);
            ke.type = UW_EV_KEY_DOWN;
            ke.key = sk[i].vk;
            handle_key(s, &ke, &running);
        }
        /* external commands (LAN remote, scheduler) */
        QueuedCmd local[64];
        int n = 0;
        uw_mutex_lock(&g_qm);
        n = g_qn;
        memcpy(local, g_queue, sizeof(QueuedCmd) * (size_t)n);
        g_qn = 0;
        uw_mutex_unlock(&g_qm);
        for (int i = 0; i < n; i++) handle_cmd(s, &local[i]);
        if (g_player_tick_hook) g_player_tick_hook();
        if (!running) break;
        player_frame(s);
        if (opt->exit_after > 0 && uw_time_now() - start > opt->exit_after) running = false;
    }
    uw_window_set_redraw_cb(s->win, NULL, NULL);
    player_core_shutdown(&s->core);
    gfx_swapchain_release(&s->sc);
    uw_window_destroy(s->win);
    uw_prevent_sleep(false);
    uw_free(s);
    return 0;
}

/* ---- offline frame render ------------------------------------------------------------- */
struct OfflineRender {
    Composer *comp;
    Playback *pb;
    GfxTarget canvas;
    f64 deadline;
    int warm;
};

OfflineRender *offline_render_new(UwProject *proj) {
    OfflineRender *o = UW_NEW(OfflineRender);
    o->comp = composer_create();
    o->pb = playback_create(proj, false, NULL);
    gfx_target_ensure(&o->canvas, proj->canvas_w, proj->canvas_h, UW_CANVAS_FORMAT, false);
    return o;
}

void offline_render_seek(OfflineRender *o, f64 t) {
    playback_seek(o->pb, t);
    o->deadline = uw_time_now() + 15.0;
    o->warm = 0;
}

int offline_render_poll(OfflineRender *o, u8 **rgba, int *w, int *h) {
    *rgba = NULL;
    if (uw_time_now() > o->deadline) return -1;
    playback_update(o->pb);
    if (!playback_all_ready(o->pb)) return 0;
    ComposeFrame cf;
    playback_compose_input(o->pb, &cf);
    for (int i = 0; i < cf.nclips; i++) if (!cf.clips[i].frame) return 0;
    for (int i = 0; i < cf.naux; i++) if (!cf.aux[i].frame) return 0;
    composer_render(o->comp, &cf, &o->canvas);
    if (++o->warm < 3) return 0;
    size_t n = (size_t)o->canvas.w * o->canvas.h * 4;
    u8 *px = (u8 *)uw_alloc(n);
    if (!composer_readback(&o->canvas, px)) { uw_free(px); return -1; }
    *rgba = px;
    *w = o->canvas.w;
    *h = o->canvas.h;
    return 1;
}

void offline_render_free(OfflineRender *o) {
    if (!o) return;
    gfx_target_release(&o->canvas);
    playback_destroy(o->pb);
    composer_destroy(o->comp);
    uw_free(o);
}

static bool g_render_warp;
void render_frame_set_warp(bool on) { g_render_warp = on; }

int render_frame_to_png(UwProject *proj, f64 t, const char *out_png, int scale_div) {
    Composer *comp = composer_create();
    Playback *pb = playback_create(proj, false, NULL);
    playback_seek(pb, t);
    f64 deadline = uw_time_now() + 15.0;
    int warm = 0;
    GfxTarget canvas = { 0 };
    gfx_target_ensure(&canvas, proj->canvas_w, proj->canvas_h, UW_CANVAS_FORMAT, false);
    while (uw_time_now() < deadline) {
        playback_update(pb);
        if (playback_all_ready(pb)) {
            ComposeFrame cf;
            playback_compose_input(pb, &cf);
            {   /* test hook: UW_RENDER_TFREE=<s> sets the free-running clock (wall effects / loop animations) independently of --time,
                   e.g. the first frame of the next lap: --time 0.03 with UW_RENDER_TFREE=20.03 */
                const char *tf = getenv("UW_RENDER_TFREE");
                if (tf && *tf) cf.t_free = atof(tf);
                const char *it = getenv("UW_RENDER_ITER");   /* lap counter (entrance animations of whole-timeline layers play in lap 0 only) */
                if (it && *it) cf.iteration = (i64)atoll(it);
            }
            bool have = true;
            for (int i = 0; i < cf.nclips; i++) if (!cf.clips[i].frame) have = false;
            for (int i = 0; i < cf.naux; i++) if (!cf.aux[i].frame) have = false;
            if (have) {
                composer_render(comp, &cf, &canvas);
                if (++warm >= 3) break;
            }
        }
        uw_sleep_ms(5);
    }
    int rc = 1;
    if (warm > 0) {
        size_t n = (size_t)canvas.w * canvas.h * 4;
        u8 *px = (u8 *)uw_alloc(n);
        UwWarpParams wp;
        project_warp_params(proj, &wp);
        if (g_render_warp && wp.on ? composer_readback_warp(&canvas, &wp, px) : composer_readback(&canvas, px)) {
            int w = canvas.w, h = canvas.h;
            if (scale_div > 1) {
                int nw = w / scale_div, nh = h / scale_div;
                u8 *small_px = (u8 *)uw_alloc((size_t)nw * nh * 4);
                for (int y = 0; y < nh; y++)
                    for (int x = 0; x < nw; x++)
                        for (int c = 0; c < 4; c++) {
                            int acc = 0;
                            for (int yy = 0; yy < scale_div; yy++)
                                for (int xx = 0; xx < scale_div; xx++)
                                    acc += px[(((size_t)(y * scale_div + yy) * w) + (size_t)(x * scale_div + xx)) * 4 + c];
                            small_px[((size_t)y * nw + x) * 4 + c] = (u8)(acc / (scale_div * scale_div));
                        }
                uw_free(px);
                px = small_px;
                w = nw;
                h = nh;
            }
            rc = stbi_write_png(out_png, w, h, 4, px, w * 4) ? 0 : 1;
            UW_LOGI("wrote %s (%dx%d) at t=%.3f", out_png, w, h, t);
        }
        uw_free(px);
    } else {
        UW_LOGE("render-frame: timed out waiting for decoded frames");
    }
    gfx_target_release(&canvas);
    playback_destroy(pb);
    composer_destroy(comp);
    return rc;
}
