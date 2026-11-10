#include "player_app.h"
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

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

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

/* ---- player state ------------------------------------------------------------------------- */
typedef struct PlayerState {
    PlayerOptions opt;
    UwWindow *win;
    GfxSwapchain sc;
    GfxTarget canvas;
    Composer *comp;
    Playback *pb;
    UwProject *proj;
    char path[260];
    void *package;
    bool owns_project;
    bool stats, standby, test_pattern;
    f32 standby_fade;
    /* calibration */
    bool calib;
    int calib_sel;
    int calib_split0[2];
    bool calib_drag;
    /* cursor */
    f64 last_mouse;
    bool cursor_visible;
    f64 esc_down;
    /* stats */
    int frames;
    f64 stat_t0, fps;
    f64 frame_ms_acc, frame_ms_max;
    UwRect dst;
} PlayerState;

static void pattern_draw(PlayerState *s) {
    UwProject *p = s->proj;
    int W = p->canvas_w, H = p->canvas_h;
    gfx_bind_gfx_target(&s->canvas);
    gfx_clear(s->canvas.rtv, uw_rgba(0.05f, 0.05f, 0.06f, 1));
    uidraw_begin(W, H);
    UwColor grid = uw_rgba(1, 1, 1, 0.18f), major = uw_rgba(1, 1, 1, 0.45f);
    for (int x = 0; x <= W; x += 60) uidraw_rect((UwRect){ (f32)x - (x % 240 ? 0.5f : 1.0f), 0, x % 240 ? 1.0f : 2.0f, (f32)H }, x % 240 ? grid : major, ui_radius(0));
    for (int y = 0; y <= H; y += 60) uidraw_rect((UwRect){ 0, (f32)y - (y % 240 ? 0.5f : 1.0f), (f32)W, y % 240 ? 1.0f : 2.0f }, y % 240 ? grid : major, ui_radius(0));
    static const char *names[] = { "左墙", "中墙", "右墙" };
    UwColor cols[] = { uw_hex(0x7C5CFF, 1), uw_hex(0x2FB8E6, 1), uw_hex(0xFF8A3D, 1) };
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < 1) continue;
        uidraw_border(r, cols[w], ui_radius(0), 6);
        f32 cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        f32 rad = UW_MIN(r.w, r.h) * 0.35f;
        uidraw_border((UwRect){ cx - rad, cy - rad, rad * 2, rad * 2 }, uw_rgba(uw_lerpf(cols[w].r, 1, 0.3f), uw_lerpf(cols[w].g, 1, 0.3f), uw_lerpf(cols[w].b, 1, 0.3f), 1), ui_radius(rad), 3);
        uidraw_rect((UwRect){ cx - 1.5f, r.y, 3, r.h }, uw_rgba(1, 1, 1, 0.6f), ui_radius(0));
        uidraw_rect((UwRect){ r.x, cy - 1.5f, r.w, 3 }, uw_rgba(1, 1, 1, 0.6f), ui_radius(0));
        char lab[64];
        snprintf(lab, sizeof lab, "%s  %d × %d", names[w], (int)r.w, (int)r.h);
        uidraw_text_box((UwRect){ r.x, cy - rad - 120, r.w, 80 }, FONT_BOLD, 64, lab, -1, cols[w], 1);
        f32 sm = (f32)p->safe_margin;
        if (sm > 0) uidraw_border((UwRect){ r.x + sm, r.y + sm, r.w - sm * 2, r.h - sm * 2 }, uw_rgba(1, 1, 0.2f, 0.5f), ui_radius(0), 2);
    }
    uidraw_flush(s->canvas.rtv);
}

static void osd_draw(PlayerState *s, int cw, int ch) {
    uidraw_begin(cw, ch);
    if (s->stats) {
        PlaybackStatus st;
        playback_status(s->pb, &st);
        char lines[6][160];
        snprintf(lines[0], 160, "%s", s->proj->title ? s->proj->title : "");
        snprintf(lines[1], 160, "时间 %.1f / %.1f s   片段 %d / %d   %s", st.time, st.duration, st.clip_index + 1, (int)uw_vec_len(s->proj->clips), st.playing ? "播放中" : "已暂停");
        snprintf(lines[2], 160, "%.1f fps   渲染 %.2f ms   GPU %s", s->fps, s->frame_ms_acc, g_gfx->adapter_name);
        snprintf(lines[3], 160, "输出 %d×%d   画布 %d×%d   音频 %s", cw, ch, s->proj->canvas_w, s->proj->canvas_h, audio_out_active() ? audio_out_device_name() : "无");
        snprintf(lines[4], 160, "空格 暂停 · ←→ 跳转 · PgUp/PgDn 切换片段 · C 墙角校准 · T 测试图 · B 黑屏 · M 静音 · I 隐藏信息 · Esc 退出");
        UwRect box = { 24, 24, 980, 190 };
        uidraw_rect(box, uw_rgba(0, 0, 0, 0.72f), ui_radius(14));
        for (int i = 0; i < 5; i++)
            uidraw_text(44, 66 + i * 34.0f, i == 0 ? FONT_BOLD : FONT_REGULAR, i == 0 ? 24 : 18, lines[i], (int)strlen(lines[i]), i == 4 ? uw_rgba(1, 1, 1, 0.6f) : uw_hex(0xFFFFFF, 1), 0);
    }
    if (s->calib) {
        UwProject *p = s->proj;
        f32 sc = s->dst.w / p->canvas_w;
        for (int i = 0; i < 2; i++) {
            f32 x = s->dst.x + p->split[i] * sc;
            bool sel = s->calib_sel == i;
            UwColor c = sel ? uw_hex(0xFF3B5C, 1) : uw_hex(0x00E5FF, 1);
            uidraw_rect((UwRect){ x - (sel ? 3.0f : 2.0f), s->dst.y, sel ? 6.0f : 4.0f, s->dst.h }, c, ui_radius(0));
            char lab[32];
            snprintf(lab, sizeof lab, "%d px", p->split[i]);
            UwRect chip = { x - 70, s->dst.y + s->dst.h * 0.5f - 24, 140, 48 };
            uidraw_rect(chip, c, ui_radius(24));
            uidraw_text_box(chip, FONT_BOLD, 26, lab, -1, uw_hex(0xFFFFFF, 1), 1);
        }
        const char *help = "墙角校准：拖动分割线对齐真实墙角  ·  Tab 切换  ·  ←→ 微调 (Shift ×10)  ·  Enter 保存  ·  Esc 取消";
        UwRect hb = { s->dst.x + s->dst.w * 0.5f - 700, s->dst.y + s->dst.h - 110, 1400, 60 };
        uidraw_rect(hb, uw_rgba(0, 0, 0, 0.75f), ui_radius(30));
        uidraw_text_box(hb, FONT_MEDIUM, 24, help, -1, uw_hex(0xFFFFFF, 1), 1);
    }
    uidraw_flush(s->sc.rtv);
}

static void update_status(PlayerState *s) {
    PlaybackStatus st;
    playback_status(s->pb, &st);
    uw_mutex_lock(&g_sm);
    g_status.playing = st.playing;
    g_status.standby = s->standby;
    g_status.muted = st.muted;
    g_status.test_pattern = s->test_pattern;
    g_status.time = st.time;
    g_status.duration = st.duration;
    g_status.clip_index = st.clip_index;
    g_status.clip_count = (int)uw_vec_len(s->proj->clips);
    g_status.volume = st.volume;
    g_status.fps = (f32)s->fps;
    snprintf(g_status.project, sizeof g_status.project, "%s", s->path);
    snprintf(g_status.title, sizeof g_status.title, "%s", s->proj->title ? s->proj->title : "");
    uw_mutex_unlock(&g_sm);
}

static void player_frame(PlayerState *s) {
    int cw, ch;
    uw_window_size(s->win, &cw, &ch);
    if (cw <= 0 || ch <= 0 || uw_window_is_minimized(s->win)) { uw_sleep_ms(10); return; }
    if (cw != s->sc.w || ch != s->sc.h) gfx_swapchain_resize(&s->sc, cw, ch);
    f64 t0 = uw_time_now();
    playback_update(s->pb);
    bool scaled = cw < s->proj->canvas_w;
    gfx_target_ensure(&s->canvas, s->proj->canvas_w, s->proj->canvas_h, UW_CANVAS_FORMAT, scaled);
    if (s->test_pattern) pattern_draw(s);
    else {
        ComposeFrame cf;
        playback_compose_input(s->pb, &cf);
        composer_render(s->comp, &cf, &s->canvas);
    }
    f32 sx = (f32)cw / s->canvas.w, sy = (f32)ch / s->canvas.h;
    f32 sc = UW_MIN(sx, sy);
    s->dst = (UwRect){ (cw - s->canvas.w * sc) * 0.5f, (ch - s->canvas.h * sc) * 0.5f, s->canvas.w * sc, s->canvas.h * sc };
    gfx_bind_target(s->sc.rtv, cw, ch);
    gfx_clear(s->sc.rtv, uw_rgba(0, 0, 0, 1));
    composer_present(&s->canvas, s->sc.rtv, cw, ch, s->dst, true);
    /* standby fades to black */
    f32 target = s->standby ? 1.0f : 0.0f;
    s->standby_fade += (target - s->standby_fade) * 0.12f;
    if (fabsf(target - s->standby_fade) < 0.002f) s->standby_fade = target;
    if (s->standby_fade > 0.001f) {
        uidraw_begin(cw, ch);
        uidraw_rect((UwRect){ 0, 0, (f32)cw, (f32)ch }, uw_rgba(0, 0, 0, s->standby_fade), ui_radius(0));
        uidraw_flush(s->sc.rtv);
    }
    if (s->stats || s->calib) osd_draw(s, cw, ch);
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

static void set_project(PlayerState *s, UwProject *p, const char *path, void *pkg) {
    if (s->pb) { playback_destroy(s->pb); s->pb = NULL; }
    if (s->owns_project && s->proj) project_free(s->proj);
    if (s->package && s->package != pkg) package_close((UwPackage *)s->package);
    s->proj = p;
    s->owns_project = true;
    s->package = pkg;
    package_set_asset_source((UwPackage *)pkg);
    snprintf(s->path, sizeof s->path, "%s", path ? path : "");
    layers_res_purge(composer_res(s->comp));
    s->pb = playback_create(p, s->opt.audio, s->opt.audio_device);
    playback_play(s->pb);
    update_status(s);
}

static void calib_save(PlayerState *s) {
    s->calib = false;
    if (s->path[0] && uw_str_ends_with_ci(s->path, ".uwv") && s->package) {
        char err[256];
        if (package_save(s->path, s->proj, (UwPackage *)s->package, false, NULL, NULL, err, sizeof err))
            UW_LOGI("calibration saved to %s: split %d / %d", s->path, s->proj->split[0], s->proj->split[1]);
        else UW_LOGE("calibration save failed: %s", err);
    }
}

static void handle_cmd(PlayerState *s, const QueuedCmd *q) {
    PlaybackStatus st;
    playback_status(s->pb, &st);
    switch (q->cmd) {
    case PCMD_PLAY: if (!st.playing) playback_play(s->pb); s->standby = false; break;
    case PCMD_PAUSE: if (st.playing) playback_pause(s->pb); break;
    case PCMD_TOGGLE: playback_toggle(s->pb); break;
    case PCMD_NEXT: playback_step_clip(s->pb, 1); break;
    case PCMD_PREV: playback_step_clip(s->pb, -1); break;
    case PCMD_SEEK: playback_seek(s->pb, q->value); break;
    case PCMD_VOLUME: playback_set_volume(s->pb, (f32)q->value); break;
    case PCMD_MUTE: playback_set_muted(s->pb, q->value > 0.5); break;
    case PCMD_STANDBY: s->standby = true; if (st.playing) playback_pause(s->pb); break;
    case PCMD_WAKE: s->standby = false; if (!st.playing) playback_play(s->pb); break;
    case PCMD_TEST_PATTERN: s->test_pattern = q->value > 0.5; break;
    case PCMD_LOAD_PROJECT: {
        if (!strcmp(q->str, s->path)) { s->standby = false; if (!st.playing) playback_play(s->pb); break; }
        char err[256];
        void *pk = NULL;
        UwProject *p = player_load_project(q->str, &pk, err, sizeof err);
        if (p) { set_project(s, p, q->str, pk); s->standby = false; UW_LOGI("player: switched to %s", q->str); }
        else UW_LOGE("player: cannot load %s: %s", q->str, err);
        break;
    }
    case PCMD_QUIT: uw_window_close(s->win); break;
    }
    update_status(s);
}

static void handle_key(PlayerState *s, const UwEvent *e, bool *running) {
    PlaybackStatus st;
    playback_status(s->pb, &st);
    UwProject *p = s->proj;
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
    f64 step = (e->mods & UW_MOD_SHIFT) ? 30.0 : 5.0;
    switch (e->key) {
    case VK_ESCAPE: case 'Q':
        if (!s->opt.kiosk) *running = false;
        else if (!e->repeat) s->esc_down = uw_time_now();    /* kiosk: hold Esc for 2 s */
        break;
    case VK_SPACE: playback_toggle(s->pb); break;
    case VK_LEFT: playback_seek(s->pb, UW_MAX(st.time - step, 0.0)); break;
    case VK_RIGHT: playback_seek(s->pb, UW_MIN(st.time + step, st.duration - 0.05)); break;
    case VK_PRIOR: playback_step_clip(s->pb, -1); break;
    case VK_NEXT: playback_step_clip(s->pb, 1); break;
    case VK_HOME: playback_seek(s->pb, 0); break;
    case 'M': playback_set_muted(s->pb, !st.muted); break;
    case VK_UP: playback_set_volume(s->pb, st.volume + 0.1f); break;
    case VK_DOWN: playback_set_volume(s->pb, st.volume - 0.1f); break;
    case 'I': s->stats = !s->stats; break;
    case 'B': s->standby = !s->standby; break;
    case 'T': s->test_pattern = !s->test_pattern; break;
    case 'C':
        s->calib = true;
        s->calib_split0[0] = p->split[0];
        s->calib_split0[1] = p->split[1];
        uw_window_show_cursor(s->win, true);
        s->cursor_visible = true;
        break;
    default: break;
    }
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
    if (opt->use_custom_rect) {
        wd.x = opt->rect[0]; wd.y = opt->rect[1]; wd.w = opt->rect[2]; wd.h = opt->rect[3];
        wd.borderless = true;
        wd.topmost = true;
    } else if (opt->windowed || mi < 0) {
        int pm = 0;
        for (int i = 0; i < nm; i++) if (mons[i].primary) pm = i;
        int ww = (int)(mons[pm].ww * 0.92f);
        int hh = (int)((f32)ww * proj->canvas_h / proj->canvas_w) + 40;
        wd.x = mons[pm].wx + (mons[pm].ww - ww) / 2;
        wd.y = mons[pm].wy + (mons[pm].wh - hh) / 3;
        wd.w = ww;
        wd.h = hh;
        if (!opt->windowed) UW_LOGW("no ultra-wide display found - using a window on the primary display");
    } else {
        wd.x = mons[mi].x; wd.y = mons[mi].y; wd.w = mons[mi].w; wd.h = mons[mi].h;
        wd.borderless = true;
        wd.topmost = true;
        UW_LOGI("output: %s %dx%d @ %d,%d", mons[mi].name, mons[mi].w, mons[mi].h, mons[mi].x, mons[mi].y);
    }
    s->win = uw_window_create(&wd);
    if (!s->win) { uw_free(s); return 2; }
    int cw, ch;
    uw_window_size(s->win, &cw, &ch);
    if (!gfx_swapchain_create(&s->sc, (HWND)uw_window_hwnd(s->win), cw, ch)) { uw_window_destroy(s->win); uw_free(s); return 3; }
    if (wd.borderless) uw_window_show_cursor(s->win, false);
    s->cursor_visible = !wd.borderless;
    uw_prevent_sleep(true);

    s->comp = composer_create();
    set_project(s, proj, opt->project_path, opt->package);
    s->owns_project = false;          /* caller owns the initial project */
    s->stat_t0 = uw_time_now();
    uw_window_set_redraw_cb(s->win, redraw_cb, s);

    f64 start = uw_time_now();
    bool running = true;
    while (running) {
        if (!uw_window_pump(s->win)) break;
        UwEvent e;
        while (uw_window_poll(s->win, &e)) {
            if (e.type == UW_EV_CLOSE) running = false;
            if (e.type == UW_EV_MOUSE_MOVE) {
                s->last_mouse = uw_time_now();
                if (!s->cursor_visible) { uw_window_show_cursor(s->win, true); s->cursor_visible = true; }
                if (s->calib && s->calib_drag) {
                    UwProject *p = s->proj;
                    int x = (int)lroundf((e.x - s->dst.x) / s->dst.w * p->canvas_w);
                    if (s->calib_sel == 0) p->split[0] = UW_CLAMP(x, 0, p->split[1]);
                    else p->split[1] = UW_CLAMP(x, p->split[0], p->canvas_w);
                }
            }
            if (e.type == UW_EV_MOUSE_DOWN && s->calib && e.button == UW_MOUSE_LEFT) {
                UwProject *p = s->proj;
                f32 x0 = s->dst.x + p->split[0] * s->dst.w / p->canvas_w, x1 = s->dst.x + p->split[1] * s->dst.w / p->canvas_w;
                s->calib_sel = fabsf(e.x - x0) <= fabsf(e.x - x1) ? 0 : 1;
                s->calib_drag = true;
            }
            if (e.type == UW_EV_MOUSE_UP) s->calib_drag = false;
            if (e.type == UW_EV_KEY_DOWN) handle_key(s, &e, &running);
            if (e.type == UW_EV_KEY_UP && e.key == VK_ESCAPE) s->esc_down = 0;
        }
        if (s->opt.kiosk && s->esc_down > 0 && uw_time_now() - s->esc_down > 2.0) running = false;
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
    playback_destroy(s->pb);
    composer_destroy(s->comp);
    gfx_target_release(&s->canvas);
    gfx_swapchain_release(&s->sc);
    uw_window_destroy(s->win);
    uw_prevent_sleep(false);
    if (s->owns_project) project_free(s->proj);
    if (s->package && s->package != opt->package) package_close((UwPackage *)s->package);
    package_set_asset_source((UwPackage *)opt->package);
    uw_free(s);
    return 0;
}

/* ---- offline frame render ------------------------------------------------------------- */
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
        if (composer_readback(&canvas, px)) {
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
