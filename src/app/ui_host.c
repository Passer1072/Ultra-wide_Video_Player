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

static void render_frame(void) {
    if (g_in_frame || !g_win) return;
    g_in_frame = true;
    int w, h;
    uw_window_size(g_win, &w, &h);
    if (w > 0 && h > 0 && !uw_window_is_minimized(g_win)) {
        if (w != g_sc.w || h != g_sc.h) gfx_swapchain_resize(&g_sc, w, h);
        f64 now = uw_time_now();
        if (g_cb->before_ui) g_cb->before_ui(g_cb->user, now);
        ui_begin(g_win, w, h, uw_window_dpi_scale(g_win), now);
        g_cb->build(g_cb->user, g_win, w, h);
        gfx_bind_target(g_sc.rtv, w, h);
        gfx_clear(g_sc.rtv, g_theme.bg);
        ui_end_and_render(g_sc.rtv);
        gfx_swapchain_present(&g_sc, true);
    }
    g_in_frame = false;
}

static void redraw_cb(void *u) { UW_UNUSED(u); render_frame(); }

int ui_host_run(const char *title, const UiHostCallbacks *cb, int min_w, int min_h) {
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
    g_win = uw_window_create(&d);
    if (!g_win) return 2;
    int w, h;
    uw_window_size(g_win, &w, &h);
    if (!gfx_swapchain_create(&g_sc, (HWND)uw_window_hwnd(g_win), w, h)) return 3;
    uw_window_set_redraw_cb(g_win, redraw_cb, NULL);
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
        bool want = had || frames_forced > 0 || ui_needs_redraw() || (cb->wants_frame && cb->wants_frame(cb->user));
        if (!want) {
            uw_window_wait(g_win, 200);
            continue;
        }
        if (frames_forced > 0) frames_forced--;
        render_frame();
    }
    uw_window_set_redraw_cb(g_win, NULL, NULL);
    gfx_swapchain_release(&g_sc);
    uw_window_destroy(g_win);
    g_win = NULL;
    return 0;
}

int ui_host_shot(const UiHostCallbacks *cb, int w, int h, f32 scale, const char *out_png) {
    g_cb = cb;
    GfxTarget t = { 0 };
    if (!gfx_target_create(&t, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, false)) return 2;
    f64 now = uw_time_now();
    /* enough frames for layout to settle and lazily rendered previews (library) to finish */
    for (int i = 0; i < 10 || (i < 40 && ui_needs_redraw()); i++) {
        now += 0.25;
        if (cb->before_ui) cb->before_ui(cb->user, now);
        ui_begin(NULL, w, h, scale, now);
        cb->build(cb->user, NULL, w, h);
        gfx_bind_target(t.rtv, w, h);
        gfx_clear(t.rtv, g_theme.bg);
        ui_end_and_render(t.rtv);
    }
    u8 *px = (u8 *)uw_alloc((size_t)w * h * 4);
    int rc = 1;
    if (gfx_readback_rgba8(&t, px)) rc = stbi_write_png(out_png, w, h, 4, px, w * 4) ? 0 : 1;
    uw_free(px);
    gfx_target_release(&t);
    UW_LOGI("ui shot %dx%d @%.2fx -> %s (rc=%d)", w, h, scale, out_png, rc);
    return rc;
}
