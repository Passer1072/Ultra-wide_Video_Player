#include "ui_host.h"
#include "../ui/ui_chrome.h"
#include "../font/font.h"
#include "stb_image_write.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static UwWindow *g_win;
static GfxSwapchain g_sc;
static const UiHostCallbacks *g_cb;
static bool g_in_frame;

/* UW_PERF=1: log average phase times (ms) every 60 frames */
static int g_perf = -1;
static f64 g_pf_before, g_pf_build, g_pf_render, g_pf_present;
static int g_pf_frames;
static bool perf_on(void) {
    if (g_perf < 0) { char v[8]; g_perf = GetEnvironmentVariableA("UW_PERF", v, sizeof v) > 0 ? 1 : 0; }
    return g_perf == 1;
}
static void perf_add(f64 a, f64 b, f64 c, f64 d) {
    g_pf_before += a; g_pf_build += b; g_pf_render += c; g_pf_present += d;
    if (++g_pf_frames >= 30) {
        UW_LOGI("perf: before_ui %.2f ms · build %.2f ms · render %.2f ms · present %.2f ms (avg of %d frames)",
                g_pf_before * 1000 / g_pf_frames, g_pf_build * 1000 / g_pf_frames, g_pf_render * 1000 / g_pf_frames, g_pf_present * 1000 / g_pf_frames, g_pf_frames);
        g_pf_before = g_pf_build = g_pf_render = g_pf_present = 0;
        g_pf_frames = 0;
    }
}

/* ---- frame statistics ---------------------------------------------------------------------------------------- */
static UiHostStats g_st;
static f64 g_last_frame;
static int g_max_fps = 60;                 /* UW_MAX_FPS overrides; 0 = unlimited (vsync) */
static bool g_continuous;
static struct { f64 t0, before, build, render, present, work_max, iv_sum, iv_max; int n; f64 last_present; } g_acc;

const UiHostStats *ui_host_stats(void) { return &g_st; }
void ui_host_set_continuous(bool on) { g_continuous = on; }
bool ui_host_continuous(void) { return g_continuous; }

static void stats_frame(f64 before, f64 build, f64 render, f64 present, f64 end, int w, int h) {
    f64 work = before + build + render + present;
    f64 iv = g_acc.last_present > 0 ? end - g_acc.last_present : 0;
    g_acc.last_present = end;
    if (g_acc.t0 == 0) g_acc.t0 = end;
    g_acc.before += before; g_acc.build += build; g_acc.render += render; g_acc.present += present;
    g_acc.work_max = UW_MAX(g_acc.work_max, work);
    g_acc.iv_sum += iv;
    g_acc.iv_max = UW_MAX(g_acc.iv_max, iv);
    g_acc.n++;
    g_st.frames++;
    g_st.hist_work[g_st.hist_head] = (f32)(work * 1000);
    g_st.hist_interval[g_st.hist_head] = (f32)(iv * 1000);
    g_st.hist_head = (g_st.hist_head + 1) % UI_HOST_HIST;
    g_st.width = w;
    g_st.height = h;
    g_st.gdi_present = g_sc.gdi;
    if (end - g_acc.t0 >= 1.0) {
        f64 n = g_acc.n;
        g_st.fps = n / (end - g_acc.t0);
        g_st.before_ms = g_acc.before * 1000 / n;
        g_st.build_ms = g_acc.build * 1000 / n;
        g_st.render_ms = g_acc.render * 1000 / n;
        g_st.present_ms = g_acc.present * 1000 / n;
        g_st.work_ms_avg = (g_acc.before + g_acc.build + g_acc.render + g_acc.present) * 1000 / n;
        g_st.work_ms_max = g_acc.work_max * 1000;
        g_st.interval_ms_avg = g_acc.iv_sum * 1000 / n;
        g_st.interval_ms_max = g_acc.iv_max * 1000;
        f64 keep = g_acc.last_present;
        memset(&g_acc, 0, sizeof g_acc);
        g_acc.t0 = end;
        g_acc.last_present = keep;
    }
}

bool ui_host_init(const char *assets_dir) {
    if (!font_init(assets_dir)) { UW_LOGE("font init failed"); return false; }
    if (!uidraw_init()) { UW_LOGE("ui renderer init failed"); return false; }
    ui_init();
    ui_chrome_init(assets_dir);
    return true;
}

void ui_host_shutdown(void) {
    ui_chrome_shutdown();
    ui_shutdown();
    uidraw_shutdown();
    font_shutdown();
}

UwWindow *ui_host_window(void) { return g_win; }

static UwHit hit_test(void *user, f32 x, f32 y) {
    UW_UNUSED(user);
    return ui_titlebar_hit(x, y);
}

static bool g_cap_req;
static u8  *g_cap_px;
static int  g_cap_w, g_cap_h;

bool ui_host_capture_request(void) {
    if (!g_win) return false;
    g_cap_req = true;
    ui_request_redraw();
    return true;
}

bool ui_host_capture_take(u8 **rgba, int *w, int *h) {
    if (!g_cap_px) { if (g_cap_req) ui_request_redraw(); return false; }
    *rgba = g_cap_px;
    *w = g_cap_w;
    *h = g_cap_h;
    g_cap_px = NULL;
    return true;
}

static void render_frame(void) {
    if (g_in_frame || !g_win) return;
    g_in_frame = true;
    int w, h;
    uw_window_size(g_win, &w, &h);
    if (w > 0 && h > 0 && !uw_window_is_minimized(g_win)) {
        if (w != g_sc.w || h != g_sc.h) gfx_swapchain_resize(&g_sc, w, h);
        f64 now = uw_time_now();
        f64 t0 = uw_time_now();
        if (g_cb->before_ui) g_cb->before_ui(g_cb->user, now);
        f64 t1 = uw_time_now();
        ui_begin(g_win, w, h, uw_window_dpi_scale(g_win), now);
        g_cb->build(g_cb->user, g_win, w, h);
        f64 t2 = uw_time_now();
        GfxTarget cap = { 0 };
        if (g_cap_req && gfx_target_create(&cap, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, false)) {
            /* a capture was asked for: this frame is drawn into a texture, read back, then copied to the window */
            g_cap_req = false;
            gfx_bind_target(cap.rtv, w, h);
            gfx_clear(cap.rtv, g_theme.bg);
            ui_end_and_render(cap.rtv);
            uw_free(g_cap_px);
            g_cap_px = (u8 *)uw_alloc((size_t)w * h * 4);
            if (gfx_readback_rgba8(&cap, g_cap_px)) { g_cap_w = w; g_cap_h = h; }
            else { uw_free(g_cap_px); g_cap_px = NULL; }
            ID3D11Texture2D *bb = NULL;
            if (SUCCEEDED(IDXGISwapChain1_GetBuffer(g_sc.sc, 0, &IID_ID3D11Texture2D, (void **)&bb)) && bb) {
                ID3D11DeviceContext_CopyResource(g_gfx->ctx, (ID3D11Resource *)bb, (ID3D11Resource *)cap.tex);
                ID3D11Texture2D_Release(bb);
            }
            gfx_target_release(&cap);
        } else {
            g_cap_req = false;
            gfx_bind_target(g_sc.rtv, w, h);
            gfx_clear(g_sc.rtv, g_theme.bg);
            ui_end_and_render(g_sc.rtv);
        }
        f64 t3 = uw_time_now();
        gfx_swapchain_present(&g_sc, true);
        f64 t4 = uw_time_now();
        stats_frame(t1 - t0, t2 - t1, t3 - t2, t4 - t3, t4, w, h);
        if (perf_on()) perf_add(t1 - t0, t2 - t1, t3 - t2, t4 - t3);
    }
    g_in_frame = false;
}

static void redraw_cb(void *u) { UW_UNUSED(u); render_frame(); }

int ui_host_run(const char *title, const UiHostCallbacks *cb, int min_w, int min_h) {
    return ui_host_run_sized(title, cb, min_w, min_h, 0, 0);
}

int ui_host_run_sized(const char *title, const UiHostCallbacks *cb, int min_w, int min_h, int w_dp, int h_dp) {
    g_cb = cb;
    UwWindowDesc d;
    memset(&d, 0, sizeof d);
    d.title = title;
    d.custom_titlebar = true;
    d.accept_files = true;
    d.hit_test = hit_test;
    d.min_w = min_w;
    d.min_h = min_h;
    d.start_maximized = false;
    if (w_dp > 0 && h_dp > 0) {
        UwMonitor mons[16];
        int nm = uw_monitors(mons, 16), pm = 0;
        for (int i = 0; i < nm; i++) if (mons[i].primary) pm = i;
        if (nm > 0) {
            f32 sc = mons[pm].dpi_scale > 0 ? mons[pm].dpi_scale : 1.0f;
            d.w = UW_MIN((int)(w_dp * sc), mons[pm].ww);
            d.h = UW_MIN((int)(h_dp * sc), mons[pm].wh);
            d.x = mons[pm].wx + (mons[pm].ww - d.w) / 2;
            d.y = mons[pm].wy + (mons[pm].wh - d.h) / 2;
        }
    }
    g_win = uw_window_create(&d);
    if (!g_win) return 2;
    int w, h;
    uw_window_size(g_win, &w, &h);
    if (!gfx_swapchain_create(&g_sc, (HWND)uw_window_hwnd(g_win), w, h)) return 3;
    uw_window_set_redraw_cb(g_win, redraw_cb, NULL);
    { char v[16]; if (GetEnvironmentVariableA("UW_MAX_FPS", v, sizeof v) > 0) g_max_fps = atoi(v); }
    int frames_forced = 3;
    bool running = true;
    while (running) {
        if (!uw_window_pump(g_win)) break;
        bool had = false;
        UwEvent e;
        while (uw_window_poll(g_win, &e)) {
            had = true;
            if (e.type == UW_EV_CLOSE) {
                if (!cb->on_close || cb->on_close(cb->user)) running = false;
                continue;
            }
            if (cb->on_event) cb->on_event(cb->user, &e);
            ui_feed_event(&e);
        }
        if (!running) break;
        bool want = had || frames_forced > 0 || ui_needs_redraw() || (cb->wants_frame && cb->wants_frame(cb->user)) || perf_on() || g_continuous;
        if (!want) {
            uw_window_wait(g_win, 200);
            continue;
        }
        /* frames driven by playback / animation are capped (a 240 Hz monitor would otherwise compose the
           7680-px canvas 240 times a second); input is answered immediately */
        if (!had && g_max_fps > 0 && !g_continuous) {
            f64 wait = g_last_frame + 1.0 / g_max_fps - uw_time_now();
            if (wait > 0.001) { uw_window_wait(g_win, (int)(wait * 1000)); continue; }
        }
        if (frames_forced > 0) frames_forced--;
        g_last_frame = uw_time_now();
        render_frame();
        {   /* UW_TEST_CAPTURE=<file.png>: saves what ui_host_capture_* returns for the 40th frame and closes (test of the capture path) */
            static int tc_frames;
            const char *tc = getenv("UW_TEST_CAPTURE");
            if (tc && *tc) {
                ui_request_redraw();
                if (++tc_frames == 40) ui_host_capture_request();
                u8 *cpx;
                int cw, chh;
                if (tc_frames > 40 && ui_host_capture_take(&cpx, &cw, &chh)) {
                    stbi_write_png(tc, cw, chh, 4, cpx, cw * 4);
                    UW_LOGI("test capture %dx%d -> %s", cw, chh, tc);
                    uw_free(cpx);
                    running = false;
                }
            }
        }
    }
    uw_window_set_redraw_cb(g_win, NULL, NULL);
    gfx_swapchain_release(&g_sc);
    uw_window_destroy(g_win);
    g_win = NULL;
    return 0;
}

/* one frame of the offscreen UI */
static int shot_write(GfxTarget *t, int w, int h, const char *path);
/* UW_SHOT_DUMP=<folder>: every rendered frame is saved as f0001.png ... (finding one-frame flicker);
   UW_SHOT_DT=<seconds>: time step per frame (default 0.25 s, animations settle at once) */
static void shot_frame(const UiHostCallbacks *cb, GfxTarget *t, int w, int h, f32 scale, f64 *now) {
    const char *dts = getenv("UW_SHOT_DT");
    *now += dts && atof(dts) > 0 ? atof(dts) : 0.25;
    f64 t0 = uw_time_now();
    if (cb->before_ui) cb->before_ui(cb->user, *now);
    f64 t1 = uw_time_now();
    ui_begin(NULL, w, h, scale, *now);
    cb->build(cb->user, NULL, w, h);
    f64 t2 = uw_time_now();
    gfx_bind_target(t->rtv, w, h);
    gfx_clear(t->rtv, g_theme.bg);
    ui_end_and_render(t->rtv);
    gfx_finish();
    {
        const char *dump = getenv("UW_SHOT_DUMP");
        static int nframe;
        if (dump && *dump) { char pth[600]; snprintf(pth, sizeof pth, "%s/f%04d.png", dump, ++nframe); shot_write(t, w, h, pth); }
    }
    if (perf_on()) UW_LOGI("perf shot frame: before_ui %.2f ms · build %.2f ms · render+gpu %.2f ms", (t1 - t0) * 1000, (t2 - t1) * 1000, (uw_time_now() - t2) * 1000);
}

static int shot_write(GfxTarget *t, int w, int h, const char *path) {
    u8 *px = (u8 *)uw_alloc((size_t)w * h * 4);
    int rc = 1;
    if (gfx_readback_rgba8(t, px)) rc = stbi_write_png(path, w, h, 4, px, w * 4) ? 0 : 1;
    uw_free(px);
    UW_LOGI("ui shot %dx%d -> %s (rc=%d)", w, h, path, rc);
    return rc;
}

/* UW_SHOT_EVENTS: input scripted into the offscreen UI, tokens separated by ';' (tests drive the real widgets this way,
   no desktop mouse / keyboard involved):
     m x,y  pointer move     d / u  left down / up     D  left down as a double click     r  right click
     w n    wheel notches    W n    horizontal wheel   k vk  key press (decimal / 0x.. / a letter)
     M bits modifier keys held from now on (1 shift, 2 ctrl, 4 alt)     f n  extra frames     s path  save a screenshot now
     t ms   let real time pass while rendering (playback tests) */
static void shot_script(const UiHostCallbacks *cb, GfxTarget *t, int w, int h, f32 scale, f64 *now, const char *script) {
    size_t n = strlen(script);
    char *buf = (char *)uw_alloc(n + 1);
    memcpy(buf, script, n + 1);
    f32 mx = 0, my = 0;
    for (char *tok = strtok(buf, ";\n"); tok; tok = strtok(NULL, ";\n")) {
        while (*tok == ' ' || *tok == '\t' || *tok == '\r') tok++;
        if (!*tok) continue;
        UwEvent e;
        memset(&e, 0, sizeof e);
        char c = tok[0];
        const char *arg = tok + 1;
        while (*arg == ' ') arg++;
        bool event = true;
        switch (c) {
        case 'm': { float x, y; if (sscanf(arg, "%f,%f", &x, &y) == 2) { mx = x; my = y; } e.type = UW_EV_MOUSE_MOVE; e.x = mx; e.y = my; break; }
        case 'd': e.type = UW_EV_MOUSE_DOWN; e.x = mx; e.y = my; e.button = 0; e.clicks = 1; break;
        case 'D': e.type = UW_EV_MOUSE_DOWN; e.x = mx; e.y = my; e.button = 0; e.clicks = 2; break;
        case 'u': e.type = UW_EV_MOUSE_UP; e.x = mx; e.y = my; e.button = 0; break;
        case 'r': {
            e.type = UW_EV_MOUSE_DOWN; e.x = mx; e.y = my; e.button = 1; e.clicks = 1;
            ui_feed_event(&e);
            shot_frame(cb, t, w, h, scale, now);
            e.type = UW_EV_MOUSE_UP;
            break; }
        case 'w': e.type = UW_EV_MOUSE_WHEEL; e.x = mx; e.y = my; e.wheel_y = (f32)atof(arg); break;
        case 'W': e.type = UW_EV_MOUSE_WHEEL; e.x = mx; e.y = my; e.wheel_x = (f32)atof(arg); break;
        case 'k': {
            int vk = (int)strtol(arg, NULL, 0);
            if (vk == 0 && arg[0]) vk = toupper((unsigned char)arg[0]);
            e.type = UW_EV_KEY_DOWN; e.key = vk;
            break; }
        case 'M': ui_test_set_mods(atoi(arg)); event = false; break;
        case 'f': { int k = atoi(arg); for (int i = 0; i < (k > 0 ? k : 1); i++) shot_frame(cb, t, w, h, scale, now); event = false; break; }
        case 't': {   /* t ms: let real time pass (decoders, playback), rendering a frame every 30 ms */
            f64 end = uw_time_now() + atoi(arg) / 1000.0;
            while (uw_time_now() < end) { shot_frame(cb, t, w, h, scale, now); uw_sleep_ms(30); }
            event = false;
            break; }
        case 's': shot_frame(cb, t, w, h, scale, now); shot_write(t, w, h, arg); event = false; break;
        default: UW_LOGW("UW_SHOT_EVENTS: unknown token '%s'", tok); event = false; break;
        }
        if (event) {
            ui_feed_event(&e);
            shot_frame(cb, t, w, h, scale, now);
            shot_frame(cb, t, w, h, scale, now);
        }
    }
    uw_free(buf);
}

int ui_host_shot(const UiHostCallbacks *cb, int w, int h, f32 scale, const char *out_png) {
    g_cb = cb;
    _putenv("UW_SHOT_MODE=1");      /* scripted clicks must never open a browser, Explorer or another program */
    GfxTarget t = { 0 };
    if (!gfx_target_create(&t, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, false)) return 2;
    f64 now = uw_time_now();
    /* enough frames for layout to settle and lazily rendered previews (library) to finish */
    for (int i = 0; i < 10 || (i < 40 && ui_needs_redraw()); i++) shot_frame(cb, &t, w, h, scale, &now);
    const char *script = getenv("UW_SHOT_EVENTS");
    if (script && *script) {
        shot_script(cb, &t, w, h, scale, &now, script);
        for (int i = 0; i < 3; i++) shot_frame(cb, &t, w, h, scale, &now);
    }
    int rc = shot_write(&t, w, h, out_png);
    gfx_target_release(&t);
    return rc;
}
