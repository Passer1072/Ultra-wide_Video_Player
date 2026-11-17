/*
 * Venue adjustment mode (场地调整模式): the editor window goes truly fullscreen on the exhibition display (or the custom
 * output area) and shows the canvas exactly where playback puts it - as a test pattern or the project picture - with
 * every zone boundary drawn on top and draggable: left | centre | right walls, the centre side areas, the safe margin.
 * A floating panel shows live debug information and edits the canvas resolution, the zones and the output target.
 * Changes preview live and touch only the geometry; Apply turns them into one undo step (layers follow the new walls).
 */
#include "venue_adjust.h"
#include "live_link.h"
#include "editor.h"
#include "editor_ui.h"
#include "settings.h"
#include "library.h"
#include "../ui/ui.h"
#include "../ui/ui_draw.h"
#include "../platform/window.h"
#include "../project/venue.h"
#include "../compose/compose.h"
#include "../engine/playback.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { H_SPLIT0, H_SPLIT1, H_BAR_L, H_BAR_R, H_CORNER_L, H_CORNER_R, H_SAFE, H_COUNT };
static const char *k_handle_names[H_COUNT] = { "左墙 | 中墙 分界", "中墙 | 右墙 分界", "中墙左侧区域内缘", "中墙右侧区域内缘", "左侧真实转角", "右侧真实转角", "安全边距" };

static struct {
    bool active;
    /* entry values (reset / cancel) */
    int  o_w, o_h, o_split[2], o_safe, o_bar;
    int  o_corner[2];
    bool o_lock, o_split_lock;
    UwWarp o_warp;
    int  tab;                   /* panel: 0 zones, 1 corners and correction, 2 output */
    bool pat_ready;             /* the test picture is in g_pat (drawn through the correction) */
    int  o_monitor;
    bool o_custom;
    int  o_rect[4];
    /* output being tried */
    int  monitor;
    bool custom;
    int  rect[4];
    UwMonitor mons[16];
    int  nmons;
    /* interaction */
    int  sel, drag;
    bool pattern, panel, confirm_exit;
    bool host, lines;           /* preview end of a live link: always on; lines = the editing end is adjusting */
    f32  panel_x, panel_y;
    bool panel_drag;
    f64  last_t, fps;
    f32  mouse_cx, mouse_cy;
    bool mouse_in;
    char venue_name[64];
    bool saved_venue;
} V;

bool venue_adjust_active(void) { return V.active; }

static UwProject *P(void) { return E->proj; }

static bool changed(void) {
    UwProject *p = P();
    return p->canvas_w != V.o_w || p->canvas_h != V.o_h || p->split[0] != V.o_split[0] || p->split[1] != V.o_split[1] ||
           p->safe_margin != V.o_safe || p->bar_width != V.o_bar || p->corner[0] != V.o_corner[0] || p->corner[1] != V.o_corner[1] ||
           p->corner_lock != V.o_lock || p->split_lock != V.o_split_lock || memcmp(&p->warp, &V.o_warp, sizeof p->warp) != 0 || V.monitor != V.o_monitor || V.custom != V.o_custom ||
           memcmp(V.rect, V.o_rect, sizeof V.rect) != 0;
}

/* the display or area the canvas is shown on */
static const char *mon_name(const UwMonitor *m) {
    const char *n = m->name;
    if (!strncmp(n, "\\\\.\\", 4)) n += 4;            /* \\.\DISPLAY1 -> DISPLAY1 */
    return n[0] ? n : "显示器";
}

static UwMonitor target(void) {
    UwMonitor m;
    memset(&m, 0, sizeof m);
    if (V.custom && V.rect[2] > 0 && V.rect[3] > 0) {
        snprintf(m.name, sizeof m.name, "自定义区域");
        m.x = V.rect[0]; m.y = V.rect[1]; m.w = V.rect[2]; m.h = V.rect[3];
        m.refresh = 60;
        return m;
    }
    int i = V.monitor >= 0 && V.monitor < V.nmons ? V.monitor : uw_monitor_pick_ultrawide(V.mons, V.nmons);
    if (i < 0) for (int k = 0; k < V.nmons; k++) if (V.mons[k].primary) i = k;
    return V.nmons ? V.mons[UW_MAX(i, 0)] : m;
}

static void go_fullscreen(void) {
    if (!E->win) return;
    UwMonitor m = target();
    if (m.w > 0) uw_window_enter_fullscreen(E->win, &m, true);
}

void venue_adjust_open(void) {
    if (V.active) return;
    UwProject *p = P();
    memset(&V, 0, sizeof V);
    V.active = true;
    V.o_w = p->canvas_w; V.o_h = p->canvas_h; V.o_split[0] = p->split[0]; V.o_split[1] = p->split[1];
    V.o_safe = p->safe_margin; V.o_bar = p->bar_width;
    V.o_corner[0] = p->corner[0]; V.o_corner[1] = p->corner[1]; V.o_lock = p->corner_lock; V.o_warp = p->warp;
    V.o_split_lock = p->split_lock;
    V.o_monitor = V.monitor = g_settings.monitor;
    V.o_custom = V.custom = g_settings.custom_rect;
    memcpy(V.o_rect, g_settings.rect, sizeof V.o_rect);
    memcpy(V.rect, g_settings.rect, sizeof V.rect);
    V.nmons = uw_monitors(V.mons, 16);
    V.pattern = true;
    V.panel = true;
    V.sel = H_SPLIT0;
    V.drag = -1;
    V.panel_x = -1;
    snprintf(V.venue_name, sizeof V.venue_name, "%d×%d 展厅", p->canvas_w, p->canvas_h);
    ui_popup_close();
    if (ui_modal_is_open("settings")) ui_modal_close();
    go_fullscreen();
    UW_LOGI("venue adjust: on (%dx%d, split %d / %d)", p->canvas_w, p->canvas_h, p->split[0], p->split[1]);
}

void venue_adjust_open_corners(void) {
    venue_adjust_open();
    V.tab = 1;
    V.sel = H_CORNER_L;
}

static void track_changes(void);
static void restore_geometry(void) {
    UwProject *p = P();
    p->canvas_w = V.o_w; p->canvas_h = V.o_h; p->split[0] = V.o_split[0]; p->split[1] = V.o_split[1];
    p->safe_margin = V.o_safe; p->bar_width = V.o_bar;
    p->corner[0] = V.o_corner[0]; p->corner[1] = V.o_corner[1]; p->corner_lock = V.o_lock; p->warp = V.o_warp;
    p->split_lock = V.o_split_lock;
    track_changes();
}

static void leave(void) {
    V.active = false;
    if (E->win && uw_window_is_fullscreen(E->win)) uw_window_exit_fullscreen(E->win, NULL);
    ui_request_redraw();
}

void venue_adjust_present(bool lines) {
    if (!V.active) { venue_adjust_open(); V.pattern = false; }
    if (lines && !V.lines) V.panel = true;
    V.host = true;
    V.lines = lines;
    if (!lines) { V.pattern = false; V.drag = -1; V.confirm_exit = false; }
}
bool venue_adjust_pattern(void) { return V.active && V.pattern; }
void venue_adjust_set_pattern(bool pattern) { if (V.active) V.pattern = pattern; }

void venue_adjust_cancel(void) {
    if (!V.active) return;
    if (V.host) return;          /* the preview end stays on this page */
    restore_geometry();
    leave();
    UW_LOGI("venue adjust: cancelled");
}

static void apply(void) {
    UwProject *p = P();
    UwVenue v;
    if (V.host) return;          /* applied on the editing end */
    venue_from_project(p, &v);              /* what the user set */
    bool lock = p->corner_lock, slock = p->split_lock;
    restore_geometry();                     /* back to the old geometry, then move to the new one as one undo step */
    editor_commit();
    if (!venue_matches(p, &v) || lock != p->corner_lock || slock != p->split_lock) {
        venue_apply(p, &v);                 /* layers follow their walls */
        p->corner_lock = lock;
        p->split_lock = slock;
        editor_changed(true);
        editor_commit();
        library_invalidate_previews();
    }
    if (V.monitor != V.o_monitor || V.custom != V.o_custom || memcmp(V.rect, V.o_rect, sizeof V.rect)) {
        g_settings.monitor = V.monitor;     /* the output target is a machine setting, not part of the project */
        g_settings.custom_rect = V.custom;
        memcpy(g_settings.rect, V.rect, sizeof g_settings.rect);
        settings_save();
    }
    editor_status("已应用场地调整：%d×%d · 左 %d | 中 %d | 右 %d", p->canvas_w, p->canvas_h, p->split[0], p->split[1] - p->split[0], p->canvas_w - p->split[1]);
    ui_toast(UI_TOAST_SUCCESS, "已应用场地设置：%d×%d · 左 %d | 中 %d | 右 %d", p->canvas_w, p->canvas_h, p->split[0], p->split[1] - p->split[0],
             p->canvas_w - p->split[1]);
    UW_LOGI("venue adjust: applied %dx%d split %d / %d bar %d safe %d", p->canvas_w, p->canvas_h, p->split[0], p->split[1], p->bar_width, p->safe_margin);
    leave();
}

/* the canvas preview follows the live geometry (no undo entry until Apply) */
static int g_seen[6];
static void track_changes(void) {
    UwProject *p = P();
    int now[6] = { p->canvas_w, p->canvas_h, p->split[0], p->split[1], p->safe_margin, p->bar_width };
    if (!memcmp(now, g_seen, sizeof now)) return;
    memcpy(g_seen, now, sizeof now);
    E->canvas_dirty = true;
    if (E->pb) playback_set_project(E->pb, E->proj, false);
    ui_request_redraw();
}

/* ---- geometry edits ------------------------------------------------------------------------------------------ */
static void set_canvas(int w, int h) {
    UwProject *p = P();
    w = UW_CLAMP(w, 640, 32768);
    h = UW_CLAMP(h, 240, 8192);
    if (w == p->canvas_w && h == p->canvas_h) return;
    f64 k = (f64)w / p->canvas_w;            /* walls keep their proportions */
    p->split[0] = (int)lround(p->split[0] * k);
    p->split[1] = (int)lround(p->split[1] * k);
    for (int i = 0; i < 2; i++) {
        if (p->corner[i] > 0) p->corner[i] = (int)lround(p->corner[i] * k);
        p->warp.range_in[i] = (f32)(p->warp.range_in[i] * k);
        p->warp.range_out[i] = (f32)(p->warp.range_out[i] * k);
    }
    if (p->bar_width > 0) p->bar_width = (int)lround(p->bar_width * k);
    p->canvas_w = w;
    p->canvas_h = h;
}

static void clamp_geometry(void) {
    UwProject *p = P();
    p->split[0] = UW_CLAMP(p->split[0], 0, p->canvas_w);
    p->split[1] = UW_CLAMP(p->split[1], p->split[0], p->canvas_w);
    int centre = p->split[1] - p->split[0];
    p->bar_width = UW_CLAMP(p->bar_width, 0, UW_MAX(0, centre / 2 - 16));
    p->safe_margin = UW_CLAMP(p->safe_margin, 0, p->canvas_h / 3);
}

static int handle_value(int h) {
    UwProject *p = P();
    int bar = (int)lroundf(project_bar_width(p));
    switch (h) {
    case H_SPLIT0: return p->split[0];
    case H_SPLIT1: return p->split[1];
    case H_BAR_L: return p->split[0] + bar;
    case H_BAR_R: return p->split[1] - bar;
    case H_CORNER_L: return project_corner_x(p, 0);
    case H_CORNER_R: return project_corner_x(p, 1);
    default: return p->safe_margin;
    }
}

static void set_handle(int h, int v) {
    UwProject *p = P();
    switch (h) {
    case H_SPLIT0: if (!p->split_lock) { project_detach_corners(p); p->split[0] = v; } break;
    case H_SPLIT1: if (!p->split_lock) { project_detach_corners(p); p->split[1] = v; } break;
    case H_BAR_L: if (!p->frame_lock) p->bar_width = UW_MAX(1, v - p->split[0]); break;
    case H_BAR_R: if (!p->frame_lock) p->bar_width = UW_MAX(1, p->split[1] - v); break;
    case H_CORNER_L: if (!p->corner_lock) p->corner[0] = UW_CLAMP(v, 1, UW_MAX(project_corner_x(p, 1) - 16, 1)); break;
    case H_CORNER_R: if (!p->corner_lock) p->corner[1] = UW_CLAMP(v, UW_MIN(project_corner_x(p, 0) + 16, p->canvas_w - 1), p->canvas_w - 1); break;
    default: p->safe_margin = v; break;
    }
    clamp_geometry();
}

/* ---- drawing ---------------------------------------------------------------------------------------------------- */
typedef struct Map { UwRect dst; f32 k; } Map;          /* canvas px -> screen px */
static Map g_map;

static Map map_for(UwRect area) {
    UwProject *p = P();
    f32 k = UW_MIN(area.w / p->canvas_w, area.h / p->canvas_h);
    Map m = { { area.x + (area.w - p->canvas_w * k) * 0.5f, area.y + (area.h - p->canvas_h * k) * 0.5f, p->canvas_w * k, p->canvas_h * k }, k };
    return m;
}

static f32 sx(const Map *m, f32 cx) { return m->dst.x + cx * m->k; }
static f32 sy(const Map *m, f32 cy) { return m->dst.y + cy * m->k; }

static void vline(const Map *m, f32 cx, UwColor c, f32 w, bool dashed) {
    f32 x = sx(m, cx);
    if (!dashed) { uidraw_rect((UwRect){ x - w * 0.5f, m->dst.y, w, m->dst.h }, c, ui_radius(0)); return; }
    for (f32 y = m->dst.y; y < m->dst.y + m->dst.h; y += 18) uidraw_rect((UwRect){ x - w * 0.5f, y, w, UW_MIN(10.0f, m->dst.y + m->dst.h - y) }, c, ui_radius(0));
}

static void label(f32 x, f32 y, const char *s, UwColor fg, int align) {
    int len = (int)strlen(s), px = (int)ui_dp(14);
    f32 w = font_measure(FONT_SEMIBOLD, px, s, len, 0) + ui_dp(20), hh = ui_dp(26);
    UwRect box = { align == 1 ? x - w * 0.5f : align == 2 ? x - w : x, y, w, hh };
    uidraw_rect(box, uw_rgba(0, 0, 0, 0.72f), ui_radius(ui_dp(6)));
    uidraw_text_box(box, FONT_SEMIBOLD, px, s, len, fg, 1);
}

static void pattern(const Map *m) {
    UwProject *p = P();
    uidraw_rect(m->dst, uw_rgba(0.05f, 0.05f, 0.06f, 1), ui_radius(0));
    UwColor grid = uw_rgba(1, 1, 1, 0.10f), major = uw_rgba(1, 1, 1, 0.26f);
    int step = m->k * 60 >= 6 ? 60 : 240;
    for (int x = 0; x <= p->canvas_w; x += step) uidraw_rect((UwRect){ sx(m, (f32)x), m->dst.y, 1, m->dst.h }, x % 240 ? grid : major, ui_radius(0));
    for (int y = 0; y <= p->canvas_h; y += step) uidraw_rect((UwRect){ m->dst.x, sy(m, (f32)y), m->dst.w, 1 }, y % 240 ? grid : major, ui_radius(0));
    UwColor cols[] = { uw_hex(0x7C5CFF, 1), uw_hex(0x2FB8E6, 1), uw_hex(0xFF8A3D, 1) };
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < 1) continue;
        UwRect s = { sx(m, r.x), sy(m, r.y), r.w * m->k, r.h * m->k };
        uidraw_rect(s, ui_alpha(cols[w], 0.10f), ui_radius(0));
        f32 cx = s.x + s.w * 0.5f, cy = s.y + s.h * 0.5f, rad = UW_MIN(s.w, s.h) * 0.32f;
        uidraw_border((UwRect){ cx - rad, cy - rad, rad * 2, rad * 2 }, ui_alpha(cols[w], 0.8f), ui_radius(rad), 2);
        uidraw_rect((UwRect){ cx - 0.5f, s.y, 1, s.h }, uw_rgba(1, 1, 1, 0.35f), ui_radius(0));
        uidraw_rect((UwRect){ s.x, cy - 0.5f, s.w, 1 }, uw_rgba(1, 1, 1, 0.35f), ui_radius(0));
    }
    for (int z = UW_ZONE_BAR_LEFT; z <= UW_ZONE_BAR_RIGHT; z++) {
        UwRect r = project_wall_rect(p, (UwWallId)z);
        if (r.w < 1) continue;
        UwRect s = { sx(m, r.x), sy(m, r.y), r.w * m->k, r.h * m->k };
        uidraw_rect(s, uw_rgba(1, 0.85f, 0.3f, 0.10f), ui_radius(0));
    }
    UwRect vf = project_video_frame(p);
    uidraw_border((UwRect){ sx(m, vf.x), sy(m, vf.y), vf.w * m->k, vf.h * m->k }, uw_rgba(1, 1, 1, 0.55f), ui_radius(0), 1.5f);
}

/* The test picture goes through the same correction as the real output. It is drawn off-screen first (before the UI
   of the frame), at the size it has on screen. */
static GfxTarget g_pat;
void venue_adjust_prepare(void) {
    V.pat_ready = false;
    if (!V.active || !V.pattern || g_map.dst.w < 16 || g_map.dst.h < 4) return;
    UwWarpParams wp;
    project_warp_params(P(), &wp);
    if (!wp.on) return;
    int tw = (int)g_map.dst.w, th = (int)g_map.dst.h;
    if (!gfx_target_ensure(&g_pat, tw, th, DXGI_FORMAT_R8G8B8A8_UNORM, false)) return;
    gfx_bind_gfx_target(&g_pat);
    gfx_clear(g_pat.rtv, uw_rgba(0.05f, 0.05f, 0.06f, 1));
    uidraw_begin(tw, th);
    Map m = { { 0, 0, (f32)tw, (f32)th }, g_map.k };
    pattern(&m);
    uidraw_flush(g_pat.rtv);
    V.pat_ready = true;
}

static void overlay(const Map *m) {
    UwProject *p = P();
    UwColor acc = g_theme.accent, wall = uw_hex(0x4DD0E1, 1), bar = uw_hex(0xFFD54A, 1), safe = uw_hex(0x9CCC65, 1);
    /* safe margin inside every wall */
    f32 sm = (f32)p->safe_margin;
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < sm * 2 + 4 || sm <= 0) continue;
        uidraw_border((UwRect){ sx(m, r.x + sm), sy(m, r.y + sm), (r.w - sm * 2) * m->k, (r.h - sm * 2) * m->k },
                      ui_alpha(safe, V.sel == H_SAFE ? 0.95f : 0.55f), ui_radius(0), V.sel == H_SAFE ? 2.5f : 1.2f);
    }
    /* the centre side areas' inner edges */
    f32 bw = project_bar_width(p);
    if (bw > 0.5f) {
        vline(m, (f32)p->split[0] + bw, ui_alpha(bar, V.sel == H_BAR_L ? 1 : 0.7f), V.sel == H_BAR_L ? 3 : 2, true);
        vline(m, (f32)p->split[1] - bw, ui_alpha(bar, V.sel == H_BAR_R ? 1 : 0.7f), V.sel == H_BAR_R ? 3 : 2, true);
    }
    /* wall splits */
    vline(m, (f32)p->split[0], V.sel == H_SPLIT0 ? acc : wall, V.sel == H_SPLIT0 ? 5 : 3, false);
    vline(m, (f32)p->split[1], V.sel == H_SPLIT1 ? acc : wall, V.sel == H_SPLIT1 ? 5 : 3, false);
    /* the true wall corners (not always where the split is), the range of the correction and the eye level */
    {
        UwColor cor = uw_hex(0xFF8A3D, 1);
        UwWarpParams wp;
        project_warp_params(p, &wp);
        for (int i = 0; i < 2; i++) {
            bool sel = V.sel == H_CORNER_L + i;
            f32 cx = (f32)project_corner_x(p, i), x = sx(m, cx);
            vline(m, cx, ui_alpha(cor, sel ? 1.0f : 0.85f), sel ? 4.0f : 2.5f, true);
            /* a grip at the bottom edge: the line often sits exactly on a split */
            uidraw_rect((UwRect){ x - 9, m->dst.y + m->dst.h - 16, 18, 16 }, ui_alpha(cor, p->corner_lock ? 0.45f : 1.0f), ui_radius(4));
            char cs[64];
            snprintf(cs, sizeof cs, "真实转角 x = %d%s", (int)cx, p->corner_lock ? "（已锁定）" : "");
            label(i ? x - 8 : x + 8, m->dst.y + 46, cs, cor, i ? 2 : 0);
            if (wp.on && (sel || V.tab == 1)) {
                f32 xin = sx(m, cx + (i ? -wp.rin[i] : wp.rin[i])), xout = sx(m, cx + (i ? wp.rout[i] : -wp.rout[i]));
                uidraw_rect((UwRect){ UW_MIN(xin, xout), m->dst.y, fabsf(xin - xout), 3 }, ui_alpha(cor, 0.8f), ui_radius(0));
                uidraw_rect((UwRect){ xin - 1, m->dst.y, 2, 22 }, ui_alpha(cor, 0.8f), ui_radius(0));
                uidraw_rect((UwRect){ xout - 1, m->dst.y, 2, 22 }, ui_alpha(cor, 0.8f), ui_radius(0));
            }
        }
        if (wp.on) {
            f32 ey = sy(m, wp.eye_y);
            for (f32 x = m->dst.x; x < m->dst.x + m->dst.w; x += 26) uidraw_rect((UwRect){ x, ey - 1, 14, 2 }, ui_alpha(cor, 0.7f), ui_radius(0));
            label(m->dst.x + m->dst.w * 0.5f, ey + 6, "视线高度（这条线不动）", cor, 1);
        }
    }
    /* canvas outline + values */
    uidraw_border(m->dst, uw_rgba(1, 1, 1, 0.6f), ui_radius(0), 1);
    char s[96];
    f32 ty = m->dst.y + 12;
    static const char *names[] = { "左墙", "中墙", "右墙" };
    UwColor wc[] = { uw_hex(0xA99BFF, 1), uw_hex(0x6FD6F5, 1), uw_hex(0xFFB27A, 1) };
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < 1) continue;
        snprintf(s, sizeof s, "%s  %d × %d", names[w], (int)r.w, (int)r.h);
        label(sx(m, r.x + r.w * 0.5f), ty, s, wc[w], 1);
    }
    snprintf(s, sizeof s, "x = %d", p->split[0]);
    label(sx(m, (f32)p->split[0]) + 8, m->dst.y + m->dst.h - 40, s, V.sel == H_SPLIT0 ? acc : wall, 0);
    snprintf(s, sizeof s, "x = %d", p->split[1]);
    label(sx(m, (f32)p->split[1]) - 8, m->dst.y + m->dst.h - 40, s, V.sel == H_SPLIT1 ? acc : wall, 2);
    if (bw > 0.5f) {
        snprintf(s, sizeof s, "两侧区域 %d%s", (int)lroundf(bw), p->bar_width ? "" : "（自动）");
        label(sx(m, (f32)p->split[0] + bw) + 8, m->dst.y + m->dst.h * 0.5f, s, bar, 0);
    }
    /* cursor read-out */
    if (V.mouse_in) {
        snprintf(s, sizeof s, "%d, %d", (int)V.mouse_cx, (int)V.mouse_cy);
        const UiMouse *mo = ui_mouse();
        label(mo->x + 18, mo->y + 18, s, uw_rgba(1, 1, 1, 0.9f), 0);
    }
}

static void stage_gpu(UwRect r, ID3D11RenderTargetView *rtv, int rw, int rh, void *user) {
    UW_UNUSED(user);
    UwProject *p = P();
    g_map = map_for(r);            /* the root is black; queued quads would draw over the canvas pass */
    UwWarpParams wp;                /* this page always shows what goes to the walls: with the correction */
    project_warp_params(p, &wp);
    if (V.pattern || !E->canvas.srv) {
        if (wp.on && V.pat_ready && g_pat.srv) composer_present_warp(&g_pat, rtv, rw, rh, g_map.dst, (UwRect){ 0, 0, (f32)g_pat.w, (f32)g_pat.h }, &wp);
        else pattern(&g_map);
    } else composer_present_warp(&E->canvas, rtv, rw, rh, g_map.dst, (UwRect){ 0, 0, (f32)p->canvas_w, (f32)p->canvas_h }, &wp);
    if (!V.host || V.lines) overlay(&g_map);
}

/* ---- input -------------------------------------------------------------------------------------------------------- */
static f32 handle_screen_pos(int h) {
    if (h == H_SAFE) return 0;
    return sx(&g_map, (f32)handle_value(h));
}

static void stage_input(UiState st) {
    UwProject *p = P();
    const UiMouse *mo = ui_mouse();
    V.mouse_in = st.hovered && g_map.k > 0;
    if (V.mouse_in) {
        V.mouse_cx = (mo->x - g_map.dst.x) / g_map.k;
        V.mouse_cy = (mo->y - g_map.dst.y) / g_map.k;
    }
    /* nearest vertical handle within 10 px. A true corner often sits exactly on a split: it wins at its grip (the
       bottom of the picture) and while it is the selected line, the split wins everywhere else. */
    int hot = -1;
    f32 best = 10;
    bool corner_first = V.sel == H_CORNER_L || V.sel == H_CORNER_R || mo->y > g_map.dst.y + g_map.dst.h * 0.8f;
    static const int ord_a[] = { H_CORNER_L, H_CORNER_R, H_SPLIT0, H_SPLIT1, H_BAR_L, H_BAR_R };
    static const int ord_b[] = { H_SPLIT0, H_SPLIT1, H_BAR_L, H_BAR_R, H_CORNER_L, H_CORNER_R };
    for (int oi = 0; oi < 6; oi++) {
        int h = corner_first ? ord_a[oi] : ord_b[oi];
        if ((h == H_BAR_L || h == H_BAR_R) && project_bar_width(p) < 0.5f) continue;
        f32 d = fabsf(mo->x - handle_screen_pos(h));
        if (d < best - 0.01f) { best = d; hot = h; }          /* ties: the first in the order wins */
    }
    if (hot < 0 && p->safe_margin > 0 && fabsf(mo->y - sy(&g_map, (f32)p->safe_margin)) < 8) hot = H_SAFE;
    /* a locked line keeps the press (and refuses it) instead of passing it to a line below */
    bool locked = (hot == H_CORNER_L || hot == H_CORNER_R) ? p->corner_lock : (hot == H_SPLIT0 || hot == H_SPLIT1) ? p->split_lock :
                  (hot == H_BAR_L || hot == H_BAR_R) ? p->frame_lock : false;
    if (st.hovered && hot >= 0) ui_set_cursor(locked ? 9 : hot == H_SAFE ? 4 : 3);
    if (st.pressed && hot >= 0) { V.sel = hot; if (!locked) V.drag = hot; }
    if (V.drag >= 0) {
        ui_set_cursor(V.drag == H_SAFE ? 4 : 3);
        if (mo->down[0]) set_handle(V.drag, (int)lroundf(V.drag == H_SAFE ? V.mouse_cy : V.mouse_cx));
        else V.drag = -1;
    }
}

static void keys(void) {
    if (ui_want_keyboard()) return;
    if (V.host && !V.lines) return;      /* plain picture: the keys belong to the live link */
    int mods = ui_mods();
    int step = (mods & UW_MOD_CTRL) ? 100 : (mods & UW_MOD_SHIFT) ? 10 : 1;
    if (ui_key_pressed(VK_TAB)) { ui_consume_key(VK_TAB); V.sel = (V.sel + 1) % H_COUNT; if ((V.sel == H_BAR_L || V.sel == H_BAR_R) && project_bar_width(P()) < 0.5f) V.sel = H_SAFE; }
    bool vertical = V.sel == H_SAFE;
    if (ui_key_pressed(vertical ? VK_UP : VK_LEFT)) set_handle(V.sel, handle_value(V.sel) - step);
    if (ui_key_pressed(vertical ? VK_DOWN : VK_RIGHT)) set_handle(V.sel, handle_value(V.sel) + step);
    if (ui_key_pressed('H')) { ui_consume_key('H'); V.panel = !V.panel; }
    if (ui_key_pressed('T')) { ui_consume_key('T'); V.pattern = !V.pattern; }
    if (ui_key_pressed(VK_SPACE) && !V.pattern) { ui_consume_key(VK_SPACE); editor_toggle_play(); }
    if (V.host) return;                  /* apply / exit happen on the editing end */
    if (ui_key_pressed(VK_RETURN)) { ui_consume_key(VK_RETURN); apply(); return; }
    if (ui_key_pressed(VK_ESCAPE)) {
        ui_consume_key(VK_ESCAPE);
        if (V.confirm_exit || !changed()) venue_adjust_cancel();
        else { V.confirm_exit = true; V.panel = true; }
    }
}

/* ---- panel ------------------------------------------------------------------------------------------------------ */
static void row(const char *k, const char *v) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8) } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(70)), UI_FIT } } }) { ui_text(k, FONT_REGULAR, UI_FS_SMALL, g_theme.text3); }
        ui_text(v, FONT_MEDIUM, UI_FS_SMALL, g_theme.text);
    }
}

static bool int_field(const char *id, const char *lab, int *v, int lo, int hi) {
    f32 f = (f32)*v;
    ui_prop_begin(lab);
    bool ch = ui_drag_float(id, &f, 1, (f32)lo, (f32)hi, "%.0f px");
    ui_prop_end();
    if (ch) *v = (int)lroundf(f);
    return ch;
}

static bool pct_field(const char *id, const char *lab, f32 *v, f32 lo, f32 hi, f32 speed, const char *fmt) {
    ui_prop_begin(lab);
    bool ch = ui_drag_float(id, v, speed, lo, hi, fmt);
    ui_prop_end();
    return ch;
}

/* true corners and the correction around them */
static void corner_section(void) {
    UwProject *p = P();
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text("真实转角", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        ui_help("va-corner-help", "橙色虚线标出墙面真正拐弯的位置。它不一定在「左墙 | 中墙」分界线上：中墙两侧区域常常特意盖住转角。\n"
                                  "拖动橙色虚线底部的小方块，或在这里输入位置；选中后用方向键微调。锁定后不能再拖动，避免误碰。\n"
                                  "编辑器的画布上也会显示这两条辅助线。畸变矫正以它们为中心。");
    }
    int c0 = project_corner_x(p, 0), c1 = project_corner_x(p, 1);
    if (p->corner_lock) {
        row("左转角", ui_fmt("%d px（已锁定）", c0));
        row("右转角", ui_fmt("%d px（已锁定）", c1));
    } else {
        if (int_field("va-c0", "左转角", &c0, 1, UW_MAX(c1 - 16, 1))) { project_detach_corners(p); p->corner[0] = c0; V.sel = H_CORNER_L; }
        if (int_field("va-c1", "右转角", &c1, UW_MIN(c0 + 16, p->canvas_w - 1), p->canvas_w - 1)) { project_detach_corners(p); p->corner[1] = c1; V.sel = H_CORNER_R; }
    }
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (!p->corner_lock && ui_button_sized("va-c-snap", NULL, "移到分界线上", UI_BTN_SECONDARY, 0, 26)) { p->corner[0] = p->split[0]; p->corner[1] = p->split[1]; }
        ui_checkbox("va-c-lock", &p->corner_lock, "锁定转角辅助线");
    }
    ui_checkbox("va-s-lock", &p->split_lock, "锁定分界线");
    ui_separator(false);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_checkbox("va-warp", &p->warp.on, "畸变矫正");
        ui_help("va-warp-help", "墙面在转角处拐弯，站在展厅里看，一条水平线到了转角会变成折线。\n"
                                "矫正会在转角两侧的一段范围内，把画面以「视线高度」为基准上下略微拉开（转角处最多，向两边逐渐减到 0），折线就变成平滑的弧线；范围以外的画面完全不变。\n"
                                "调法：切到「专业测试图」，站在观众最常站的位置看转角处的横线，先调「观看距离」和「视线高度」，再用每个转角的「强度」和「范围」微调，直到横线看起来顺滑。\n"
                                "只能对一个观看位置完全准确，离得越远偏差越大；强度可以设为负值（方向相反时）。\n"
                                "生效范围：全屏播放、展厅模式、联调预览端和这个页面；编辑器里的画布不变形；导出视频时可以选择是否带上。");
    }
    if (!p->warp.on) return;
    UwWarpParams wp;
    project_warp_params(p, &wp);
    f32 pc;
    pct_field("va-eyed", "观看距离", &p->warp.eye_dist, 0.1f, 3.0f, 0.005f, "%.2f × 中墙宽");
    pc = p->warp.eye_y * 100.0f;
    if (pct_field("va-eyey", "视线高度", &pc, 0, 100, 0.2f, "距顶部 %.0f%%")) p->warp.eye_y = pc / 100.0f;
    static const char *side[] = { "左转角", "右转角" };
    for (int i = 0; i < 2; i++) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(0, 0, 4, 0) } }) {
            ui_text(side[i], FONT_SEMIBOLD, UI_FS_SMALL, uw_hex(0xFF8A3D, 1));
            ui_text(ui_fmt("转角处上下拉开 %+.1f%%（顶部 / 底部各约 %.0f px）", wp.amp[i] * 100.0f, fabsf(wp.amp[i]) * UW_MAX(wp.eye_y, wp.ch - wp.eye_y)), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        pc = p->warp.strength[i] * 100.0f;
        if (pct_field(ui_fmt("va-ws-%d", i), "强度", &pc, -200, 200, 0.5f, "%.0f%%")) { p->warp.strength[i] = pc / 100.0f; V.sel = H_CORNER_L + i; }
        if (pct_field(ui_fmt("va-wi-%d", i), "中墙侧范围", &p->warp.range_in[i], 20, 3000, 2, "%.0f px")) V.sel = H_CORNER_L + i;
        if (pct_field(ui_fmt("va-wo-%d", i), i ? "右墙侧范围" : "左墙侧范围", &p->warp.range_out[i], 20, 3000, 2, "%.0f px")) V.sel = H_CORNER_L + i;
    }
    if (ui_button_sized("va-w-def", ICON_ROTATE_CCW, "矫正参数恢复默认", UI_BTN_GHOST, 0, 26)) { bool on = p->warp.on; project_defaults_warp(&p->warp); p->warp.on = on; }
}

static void panel(UwRect stage) {
    UwProject *p = P();
    UwMonitor m = target();
    f32 pw = ui_dp(380);
    if (V.panel_x < 0) { V.panel_x = stage.x + stage.w - pw - ui_dp(24); V.panel_y = stage.y + ui_dp(24); }
    V.panel_x = UW_CLAMP(V.panel_x, stage.x, stage.x + stage.w - pw);
    V.panel_y = UW_CLAMP(V.panel_y, stage.y, stage.y + stage.h - ui_dp(80));
    ui_interact(CLAY_ID("va-panel"), true);
    CLAY({ .id = CLAY_ID("va-panel"), .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 50, .offset = { V.panel_x, V.panel_y } },
           .layout = { .sizing = { CLAY_SIZING_FIXED(pw), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(14, 14, 10, 12) },
           .backgroundColor = ui_cola(g_theme.panel, 0.94f), .cornerRadius = UI_RADIUS_ALL(12), .border = { ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } } }) {
        /* header = drag handle */
        Clay_ElementId hid = CLAY_ID("va-head");
        UiState hs = ui_interact(hid, true);
        if (hs.pressed) V.panel_drag = true;
        if (V.panel_drag) { if (ui_mouse()->down[0]) { V.panel_x += ui_mouse()->dx; V.panel_y += ui_mouse()->dy; } else V.panel_drag = false; }
        if (hs.hovered) ui_set_cursor(5);
        CLAY({ .id = hid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(ICON_RULER_DIMENSION_LINE, 15, g_theme.accent);
            ui_text("场地调整", FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
            if (changed()) ui_badge("未应用", ui_alpha(g_theme.warning, 0.18f), g_theme.warning);
            ui_help("va-help", "拖动画面上的边界线调整分区\nTab：切换选中的线（含橙色的真实转角线）；方向键：微调（Shift ×10，Ctrl ×100）\nT：专业测试图 / 视频场景；空格：播放或暂停视频场景；H：隐藏或显示面板\n"
                               "Enter：应用；Esc：退出\n拖动这个标题可以移动面板");
            ui_spacer();
            if (ui_icon_button("va-hide", ICON_MINIMIZE, "隐藏面板 (H)", false)) V.panel = false;
        }
        /* what is shown behind the lines: the professional test picture, or the project being edited (it can play) */
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            static const char *views[] = { "专业测试图", "视频场景" };
            int vw = V.pattern ? 0 : 1;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(190)), UI_FIT } } }) {
                if (ui_segmented("va-view", &vw, views, NULL, 2)) V.pattern = vw == 0;
            }
            if (!V.pattern) {
                char tm[32];
                editor_format_time(editor_time(), tm, sizeof tm);
                if (ui_icon_button("va-play", editor_playing() ? ICON_PAUSE : ICON_PLAY, editor_playing() ? "暂停 (空格)" : "播放 (空格)", false)) editor_toggle_play();
                ui_text(tm, FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
            }
            ui_spacer();
            ui_help("va-view-help", "专业测试图：网格、色条、圆和各区编号，用来对齐屏幕边界和检查拼接。\n视频场景：显示正在编辑的项目（视频、两侧区域、左右墙设计），"
                                    "可以播放，直接在真实内容上看分区和边界是否合适。\n按 T 随时切换，空格播放 / 暂停。");
        }
        if (V.confirm_exit) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(10, 10, 8, 8) },
                   .backgroundColor = ui_col(g_theme.danger_soft), .cornerRadius = UI_RADIUS_ALL(8) }) {
                ui_text("有未应用的修改，退出会放弃它们。", FONT_MEDIUM, UI_FS_SMALL, g_theme.text);
                CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6) } }) {
                    if (ui_button("va-x-discard", NULL, "放弃并退出", UI_BTN_DANGER)) venue_adjust_cancel();
                    if (ui_button("va-x-apply", ICON_CHECK, "应用并退出", UI_BTN_PRIMARY)) apply();
                    if (ui_button("va-x-back", NULL, "继续调整", UI_BTN_SECONDARY)) V.confirm_exit = false;
                }
            }
        }
        /* body scrolls when the screen is too short for it */
        f32 body_max = UW_MAX(ui_dp(160), stage.y + stage.h - V.panel_y - ui_dp(V.confirm_exit ? 150 : 70));
        CLAY({ .id = CLAY_ID("va-body"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0, body_max) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6) },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        /* debug information */
        ui_text("调试信息", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        row("显示", ui_fmt("%s  %d×%d%s%s", mon_name(&m), m.w, m.h, m.refresh ? ui_fmt(" @%dHz", m.refresh) : "", m.dpi_scale > 0 ? ui_fmt(" · 缩放 %.0f%%", m.dpi_scale * 100) : ""));
        row("输出", ui_fmt("%s  %d, %d  %d×%d", V.custom ? "自定义区域" : "铺满显示器", m.x, m.y, m.w, m.h));
        row("画布", ui_fmt("%d × %d   1 画布像素 = %.3f 屏幕像素", p->canvas_w, p->canvas_h, g_map.k));
        row("分区", ui_fmt("左 %d | 中 %d | 右 %d", p->split[0], p->split[1] - p->split[0], p->canvas_w - p->split[1]));
        row("两侧区域", ui_fmt("每侧 %.0f px%s · 安全边距 %d", project_bar_width(p), p->bar_width ? "" : "（自动）", p->safe_margin));
        if (V.mouse_in) {
            const char *zone = "画布外";
            if (V.mouse_cx >= 0 && V.mouse_cx <= p->canvas_w && V.mouse_cy >= 0 && V.mouse_cy <= p->canvas_h)
                for (int z = 0; z < UW_REGION_COUNT; z++) {
                    UwRect r = project_wall_rect(p, (UwWallId)z);
                    if (r.w > 0 && V.mouse_cx >= r.x && V.mouse_cx < r.x + r.w) zone = project_wall_name((UwWallId)z);
                }
            row("鼠标", ui_fmt("%d, %d · %s", (int)V.mouse_cx, (int)V.mouse_cy, zone));
        }
        row("选中", ui_fmt("%s = %d px", k_handle_names[V.sel], handle_value(V.sel)));
        row("帧率", ui_fmt("%.0f fps", V.fps));
        ui_separator(false);
        {
            static const char *tabs[] = { "画布与分区", "转角与矫正", "输出" };
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_segmented("va-tab", &V.tab, tabs, NULL, 3); }
        }
        if (V.tab == 0) {
        /* canvas resolution */
        ui_text("画布分辨率", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        {
            static const char *presets[] = { "选择常用尺寸…", "7680×1080（三面 1920）", "5760×1080（三面 1920，中墙窄）", "11520×1080（三面 3840）",
                                             "3840×1080", "7680×2160", "与当前显示一致" };
            int pv = 0;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                if (ui_dropdown("va-preset", &pv, presets, (int)UW_ARRAY_COUNT(presets)) && pv > 0) {
                    static const int sz[][2] = { { 0, 0 }, { 7680, 1080 }, { 5760, 1080 }, { 11520, 1080 }, { 3840, 1080 }, { 7680, 2160 }, { 0, 0 } };
                    if (pv == 6) set_canvas(m.w, m.h);
                    else set_canvas(sz[pv][0], sz[pv][1]);
                    if (pv == 1 || pv == 2 || pv == 3) { int third = p->canvas_w == 5760 ? 1920 : p->canvas_w / 4; p->split[0] = pv == 3 ? 3840 : third; p->split[1] = p->canvas_w - (pv == 3 ? 3840 : third); }
                    clamp_geometry();
                }
            }
            int cw = p->canvas_w, ch = p->canvas_h;
            if (int_field("va-cw", "宽度", &cw, 640, 32768) || int_field("va-ch", "高度", &ch, 240, 8192)) set_canvas(cw, ch);
        }
        ui_separator(false);
        /* zones */
        ui_text("分区与边界", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        {
            int lw = p->split[0], cwid = p->split[1] - p->split[0], bar = p->bar_width, sm = p->safe_margin;
            if (int_field("va-left", "左墙宽", &lw, 0, p->canvas_w)) { int d = lw - p->split[0]; p->split[0] = lw; p->split[1] += d; clamp_geometry(); }
            if (int_field("va-centre", "中墙宽", &cwid, 0, p->canvas_w)) { p->split[1] = p->split[0] + cwid; clamp_geometry(); }
            ui_prop_begin("右墙宽");
            ui_text(ui_fmt("%d px（= 画布宽 − 左 − 中）", p->canvas_w - p->split[1]), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
            ui_prop_end();
            {   /* 0 = automatic width (shown as such) */
                f32 f = (f32)bar;
                ui_prop_begin("两侧区域");
                bool ch = ui_drag_float("va-bar", &f, 1, 0, (f32)(cwid / 2), bar ? "%.0f px" : ui_fmt("自动（%.0f px）", project_bar_width(p)));
                ui_prop_end();
                if (ch) { p->bar_width = (int)lroundf(f); clamp_geometry(); }
            }
            if (int_field("va-safe", "安全边距", &sm, 0, p->canvas_h / 3)) { p->safe_margin = sm; clamp_geometry(); }
            CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6) } }) {
                if (ui_button_sized("va-121", NULL, "1:2:1", UI_BTN_SECONDARY, 0, 26)) { p->split[0] = p->canvas_w / 4; p->split[1] = p->canvas_w * 3 / 4; }
                if (ui_button_sized("va-333", NULL, "三等分", UI_BTN_SECONDARY, 0, 26)) { p->split[0] = p->canvas_w / 3; p->split[1] = p->canvas_w * 2 / 3; }
                if (ui_button_sized("va-131", NULL, "1:3:1", UI_BTN_SECONDARY, 0, 26)) { p->split[0] = p->canvas_w / 5; p->split[1] = p->canvas_w * 4 / 5; }
                if (ui_button_sized("va-barauto", NULL, "两侧自动", UI_BTN_GHOST, 0, 26)) p->bar_width = 0;
            }
        }
        }
        if (V.tab == 1) corner_section();
        if (V.tab == 2) {
        /* output */
        ui_text("输出到", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
        {
            const char *items[17];
            items[0] = "自动（超宽屏优先）";
            for (int i = 0; i < V.nmons; i++) items[i + 1] = ui_fmt("%d：%s %d×%d%s", i + 1, mon_name(&V.mons[i]), V.mons[i].w, V.mons[i].h, V.mons[i].primary ? "（主）" : "");
            int cur = V.monitor + 1;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                if (ui_dropdown("va-mon", &cur, items, V.nmons + 1)) { V.monitor = cur - 1; go_fullscreen(); }
            }
            if (ui_checkbox("va-custom", &V.custom, "自定义输出区域（跨多台显示器时用）")) {
                if (V.custom && V.rect[2] <= 0) { UwMonitor t = target(); V.rect[0] = t.x; V.rect[1] = t.y; V.rect[2] = t.w; V.rect[3] = t.h; }
                go_fullscreen();
            }
            if (V.custom) {
                bool ch = false;
                ch |= int_field("va-rx", "X", &V.rect[0], -32768, 32768);
                ch |= int_field("va-ry", "Y", &V.rect[1], -32768, 32768);
                ch |= int_field("va-rw", "宽", &V.rect[2], 64, 32768);
                ch |= int_field("va-rh", "高", &V.rect[3], 64, 16384);
                if (ch && !ui_mouse()->down[0]) go_fullscreen();
                if (ch && ui_mouse()->released[0]) go_fullscreen();
            }
        }
        }
        ui_separator(false);
        if (V.host) {
            /* preview end: every change goes to the editing end at once; the output display is this machine's own setting */
            if (V.monitor != g_settings.monitor || V.custom != g_settings.custom_rect || memcmp(V.rect, g_settings.rect, sizeof V.rect)) {
                g_settings.monitor = V.monitor;
                g_settings.custom_rect = V.custom;
                memcpy(g_settings.rect, V.rect, sizeof g_settings.rect);
                settings_save();
            }
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_icon(ICON_CAST, 14, g_theme.accent);
                ui_text("联调预览端：修改会实时同步到编辑端", FONT_MEDIUM, UI_FS_SMALL, g_theme.text2);
                ui_help("va-host-help", "这里拖动边界线、修改数值，编辑端会立刻跟着变化。\n「应用」和「退出」在编辑端操作；「输出到」选的是这台电脑自己的显示器，改了立即保存。");
            }
        } else {
        /* save as a venue profile */
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_text_input("va-vname", V.venue_name, sizeof V.venue_name, "场地名称"); }
            if (ui_button_sized("va-vsave", ICON_SAVE, "存为场地配置", UI_BTN_SECONDARY, 0, 30)) {
                UwVenue v;
                venue_from_project(p, &v);
                snprintf(v.name, sizeof v.name, "%s", V.venue_name);
                char path[520];
                if (venue_save(&v, path, sizeof path)) ui_toast(UI_TOAST_SUCCESS, "已保存场地配置「%s」", v.name);
                else ui_toast(UI_TOAST_ERROR, "保存场地配置失败");
            }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(0, 0, 4, 0) } }) {
            if (ui_button_sized("va-reset", ICON_ROTATE_CCW, "重置", UI_BTN_SECONDARY, 0, 32)) {
                restore_geometry();
                V.monitor = V.o_monitor; V.custom = V.o_custom; memcpy(V.rect, V.o_rect, sizeof V.rect);
                go_fullscreen();
            }
            if (ui_button_sized("va-default", NULL, "默认场地", UI_BTN_GHOST, 0, 32)) {
                UwVenue d;
                venue_get_default(&d);
                set_canvas(d.canvas_w, d.canvas_h);
                p->split[0] = d.split[0]; p->split[1] = d.split[1]; p->safe_margin = d.safe_margin; p->bar_width = d.bar_width;
                clamp_geometry();
            }
            ui_spacer();
            if (ui_button_sized("va-exit", NULL, "退出", UI_BTN_SECONDARY, 0, 32)) { if (changed()) V.confirm_exit = true; else venue_adjust_cancel(); }
            if (ui_button_sized("va-apply", ICON_CHECK, "应用", UI_BTN_PRIMARY, 0, 32)) apply();
        }
        }
        }
    }
}

/* ---- the page ------------------------------------------------------------------------------------------------------ */
bool venue_adjust_build(int w, int h) {
    f64 now = uw_time_now();
    if (V.last_t > 0) { f64 dt = now - V.last_t; if (dt > 0) V.fps = V.fps * 0.9 + (1.0 / dt) * 0.1; }
    V.last_t = now;
    keys();
    if (!V.active) return false;
    track_changes();
    ui_titlebar_set((UwRect){ 0 });           /* no caption area: the whole screen is the stage */
    CLAY({ .id = CLAY_ID("root"), .layout = { .sizing = { CLAY_SIZING_FIXED((f32)w), CLAY_SIZING_FIXED((f32)h) } }, .backgroundColor = ui_col(uw_rgba(0, 0, 0, 1)) }) {
        Clay_ElementId sid = CLAY_ID("va-stage");
        UiState st = ui_interact(sid, true);
        stage_input(st);
        ui_custom_gpu(sid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, stage_gpu, NULL);
        if (V.host) live_link_host_overlay(w, h);
        if (V.host && !V.lines) { /* plain picture */ }
        else if (V.panel) panel((UwRect){ 0, 0, (f32)w, (f32)h });
        else {
            CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 50, .offset = { (f32)w - ui_dp(160), ui_dp(16) } } }) {
                if (ui_button("va-show", ICON_RULER_DIMENSION_LINE, "显示面板 (H)", UI_BTN_SECONDARY)) V.panel = true;
            }
        }
    }
    ui_request_redraw();
    return true;
}
