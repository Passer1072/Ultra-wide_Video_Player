/* Editor canvas views (panorama + focus). The timeline lives in editor_timeline.c. */
#include "editor.h"
#include "editor_ui.h"
#include "../compose/anim.h"

/* ---- view mapping ------------------------------------------------------------------------------ */
typedef struct ViewMap { UwRect view; UwRect src; f32 scale; } ViewMap;

static ViewMap fit_view(UwRect area, UwRect src, f32 pad) {
    ViewMap m;
    m.src = src;
    f32 aw = area.w - pad * 2, ah = area.h - pad * 2;
    f32 sc = UW_MIN(aw / UW_MAX(src.w, 1.0f), ah / UW_MAX(src.h, 1.0f));
    m.scale = sc;
    m.view.w = src.w * sc;
    m.view.h = src.h * sc;
    m.view.x = roundf(area.x + (area.w - m.view.w) * 0.5f);
    m.view.y = roundf(area.y + (area.h - m.view.h) * 0.5f);
    return m;
}
static f32 to_sx(const ViewMap *m, f32 cx) { return m->view.x + (cx - m->src.x) * m->scale; }
static f32 to_sy(const ViewMap *m, f32 cy) { return m->view.y + (cy - m->src.y) * m->scale; }
static f32 to_cx(const ViewMap *m, f32 sx) { return m->src.x + (sx - m->view.x) / m->scale; }
static f32 to_cy(const ViewMap *m, f32 sy) { return m->src.y + (sy - m->view.y) / m->scale; }

static UwColor wall_color(int w) {
    switch (w) {
    case UW_WALL_LEFT: return g_theme.wall_left;
    case UW_WALL_CENTER: return g_theme.wall_center;
    case UW_ZONE_BAR_LEFT: return ui_mix(g_theme.wall_center, g_theme.wall_left, 0.5f);
    case UW_ZONE_BAR_RIGHT: return ui_mix(g_theme.wall_center, g_theme.wall_right, 0.5f);
    default: return g_theme.wall_right;
    }
}

/* hit-test order: topmost region first (the centre overlay is drawn last) */
static const UwWallId k_hit_order[] = { UW_WALL_CENTER, UW_ZONE_BAR_RIGHT, UW_ZONE_BAR_LEFT, UW_WALL_RIGHT, UW_WALL_LEFT };

/* ---- shared drag state ----------------------------------------------------------------------------- */
typedef enum DragKind { DRAG_NONE, DRAG_SPLIT0, DRAG_SPLIT1, DRAG_MOVE, DRAG_SCALE, DRAG_ROTATE, DRAG_VRECT } DragKind;
typedef enum VTarget { VT_NONE, VT_FRAME, VT_CLIP, VT_TCLIP } VTarget;
static struct {
    DragKind kind;
    int view;                 /* 0 panorama, 1 focus */
    f32 mx0, my0;
    f32 lx0, ly0, scale0, rot0, w0, h0;
    f64 t0, t1;
    UwId id;
    bool snapped_x, snapped_y;
    int  vh;                  /* video rect handle: 0..3 corners (TL TR BR BL), 4..7 edges (L T R B), 8 move */
    VTarget vt;
    UwRect vr0;
} D;

/* ---- video rectangle: the shared video frame, a clip's own frame or an overlay track clip ------------------- */
static VTarget vtarget(UwRect *r, const char **label) {
    UwProject *p = E->proj;
    if (E->sel == SEL_CLIP) {
        UwClip *c = project_find_clip(p, E->sel_id, NULL);
        if (c && c->own_frame && c->frame[2] > 0.001f) { *r = project_frac_rect(p, c->frame); *label = "片段画面（独立位置）"; return VT_CLIP; }
        if (c) { *r = project_video_frame(p); *label = "视频画面框 · 所有片段共用"; return VT_FRAME; }
    }
    if (E->sel == SEL_TCLIP) {
        UwTrackClip *tc = project_find_tclip(p, E->sel_id, NULL);
        const UwTrack *tr = tc ? project_find_track(p, tc->track, NULL) : NULL;
        if (tc && tr && tr->kind == UW_TRACK_VIDEO && !tr->locked) {
            *r = project_tclip_box(p, tc);
            *label = (tc->frame[2] > 0.001f) ? "叠加画面" : "叠加画面（拖动即可单独设置位置与大小）";
            return VT_TCLIP;
        }
    }
    if (E->sel == SEL_WALL && E->sel_wall == UW_WALL_CENTER) {
        *r = project_video_frame(p);
        *label = project_video_frame_manual(p) ? "视频画面框" : "视频画面框（自动）";
        return VT_FRAME;
    }
    return VT_NONE;
}

static void vtarget_set(VTarget k, UwRect r) {
    switch (k) {
    case VT_FRAME: editor_set_video_frame_rect(r); break;
    case VT_CLIP: {
        UwClip *c = project_find_clip(E->proj, E->sel_id, NULL);
        if (c) { project_rect_frac(E->proj, r, c->frame); editor_changed(false); }
        break;
    }
    case VT_TCLIP: {
        UwTrackClip *c = project_find_tclip(E->proj, E->sel_id, NULL);
        if (c) { project_rect_frac(E->proj, r, c->frame); editor_changed(false); }
        break;
    }
    default: break;
    }
}

static void vhandle_pts(const ViewMap *m, UwRect r, f32 pts[8][2]) {
    f32 x0 = to_sx(m, r.x), y0 = to_sy(m, r.y), x1 = to_sx(m, r.x + r.w), y1 = to_sy(m, r.y + r.h);
    f32 xm = (x0 + x1) * 0.5f, ym = (y0 + y1) * 0.5f;
    f32 p[8][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 }, { x0, ym }, { xm, y0 }, { x1, ym }, { xm, y1 } };
    memcpy(pts, p, sizeof p);
}

static int vhandle_at(const ViewMap *m, UwRect r, f32 mx, f32 my) {
    f32 pts[8][2];
    vhandle_pts(m, r, pts);
    f32 k = ui_dp(7);
    for (int i = 0; i < 8; i++) if (fabsf(mx - pts[i][0]) <= k && fabsf(my - pts[i][1]) <= k) return i;
    if (mx >= pts[0][0] && mx <= pts[2][0] && my >= pts[0][1] && my <= pts[2][1]) return 8;
    return -1;
}

static int vhandle_cursor(int h) { return h == 0 || h == 2 ? 7 : h == 1 || h == 3 ? 8 : h == 4 || h == 6 ? 3 : h == 5 || h == 7 ? 4 : 5; }

static void draw_vrect(const ViewMap *m, UwRect r, const char *label, bool handles) {
    f32 x0 = to_sx(m, r.x), y0 = to_sy(m, r.y), w = r.w * m->scale, h = r.h * m->scale;
    UwColor c = g_theme.accent;
    /* dashed outline */
    for (f32 x = x0; x < x0 + w; x += ui_dp(8)) {
        f32 l = UW_MIN(ui_dp(4.5f), x0 + w - x);
        uidraw_rect((UwRect){ x, y0 - 0.5f, l, ui_dp(1.5f) }, c, ui_radius(0));
        uidraw_rect((UwRect){ x, y0 + h - 1, l, ui_dp(1.5f) }, c, ui_radius(0));
    }
    for (f32 y = y0; y < y0 + h; y += ui_dp(8)) {
        f32 l = UW_MIN(ui_dp(4.5f), y0 + h - y);
        uidraw_rect((UwRect){ x0 - 0.5f, y, ui_dp(1.5f), l }, c, ui_radius(0));
        uidraw_rect((UwRect){ x0 + w - 1, y, ui_dp(1.5f), l }, c, ui_radius(0));
    }
    int px = (int)ui_dp(10.5f);
    const char *lab = ui_fmt("%s  %d × %d", label, (int)lroundf(r.w), (int)lroundf(r.h));
    f32 tw = font_measure(FONT_MEDIUM, px, lab, (int)strlen(lab), 0) + ui_dp(12);
    if (w > tw + ui_dp(8)) {
        UwRect chip = { x0 + ui_dp(6), y0 + ui_dp(6), tw, ui_dp(18) };
        uidraw_rect(chip, ui_alpha(c, 0.85f), ui_radius(ui_dp(9)));
        uidraw_text_box(chip, FONT_MEDIUM, px, lab, -1, uw_hex(0xFFFFFF, 1), 1);
    }
    if (!handles) return;
    f32 pts[8][2];
    vhandle_pts(m, r, pts);
    for (int i = 0; i < 8; i++) {
        f32 k = i < 4 ? ui_dp(4.5f) : ui_dp(3.5f);
        UwRect hr = { pts[i][0] - k, pts[i][1] - k, k * 2, k * 2 };
        uidraw_rect(hr, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(1.5f)));
        uidraw_border(hr, c, ui_radius(ui_dp(1.5f)), ui_dp(1.3f));
    }
}

/* drag of a video rect handle: corners keep the ratio (Shift = free), edges move one side, Alt = from the centre */
static void vrect_drag(const ViewMap *m, f32 dxs, f32 dys) {
    UwRect r = D.vr0, C = project_wall_rect(E->proj, UW_WALL_CENTER);
    f32 dx = dxs / m->scale, dy = dys / m->scale;
    bool alt = (ui_mods() & UW_MOD_ALT) != 0, free_ratio = (ui_mods() & UW_MOD_SHIFT) != 0;
    f32 snap = ui_dp(6) / m->scale, minsz = 32.0f;
    D.snapped_x = D.snapped_y = false;
    if (D.vh == 8) {
        r.x += dx;
        r.y += dy;
        if (fabsf(r.x + r.w * 0.5f - (C.x + C.w * 0.5f)) < snap) { r.x = C.x + (C.w - r.w) * 0.5f; D.snapped_x = true; }
        if (fabsf(r.y + r.h * 0.5f - (C.y + C.h * 0.5f)) < snap) { r.y = C.y + (C.h - r.h) * 0.5f; D.snapped_y = true; }
        if (fabsf(r.x - C.x) < snap) r.x = C.x;
        if (fabsf(r.x + r.w - (C.x + C.w)) < snap) r.x = C.x + C.w - r.w;
        if (fabsf(r.y - C.y) < snap) r.y = C.y;
        if (fabsf(r.y + r.h - (C.y + C.h)) < snap) r.y = C.y + C.h - r.h;
    } else if (D.vh >= 4) {
        f32 k = alt ? 2.0f : 1.0f;
        if (D.vh == 4) { f32 w = UW_MAX(D.vr0.w - dx * k, minsz); r.x = alt ? D.vr0.x + (D.vr0.w - w) * 0.5f : D.vr0.x + D.vr0.w - w; r.w = w; if (!alt && fabsf(r.x - C.x) < snap) { r.w += r.x - C.x; r.x = C.x; } }
        if (D.vh == 6) { f32 w = UW_MAX(D.vr0.w + dx * k, minsz); r.w = w; if (alt) r.x = D.vr0.x + (D.vr0.w - w) * 0.5f; else if (fabsf(r.x + r.w - (C.x + C.w)) < snap) r.w = C.x + C.w - r.x; }
        if (D.vh == 5) { f32 h = UW_MAX(D.vr0.h - dy * k, minsz); r.y = alt ? D.vr0.y + (D.vr0.h - h) * 0.5f : D.vr0.y + D.vr0.h - h; r.h = h; if (!alt && fabsf(r.y - C.y) < snap) { r.h += r.y - C.y; r.y = C.y; } }
        if (D.vh == 7) { f32 h = UW_MAX(D.vr0.h + dy * k, minsz); r.h = h; if (alt) r.y = D.vr0.y + (D.vr0.h - h) * 0.5f; else if (fabsf(r.y + r.h - (C.y + C.h)) < snap) r.h = C.y + C.h - r.y; }
    } else {
        f32 sx = (D.vh == 1 || D.vh == 2) ? 1.0f : -1.0f, sy = (D.vh == 2 || D.vh == 3) ? 1.0f : -1.0f, k = alt ? 2.0f : 1.0f;
        f32 nw = UW_MAX(D.vr0.w + sx * dx * k, minsz), nh = UW_MAX(D.vr0.h + sy * dy * k, minsz);
        if (!free_ratio) {
            f32 f = UW_MAX(nw / D.vr0.w, nh / D.vr0.h);
            if (fabsf(D.vr0.h * f - C.h) < snap) f = C.h / D.vr0.h;   /* snap to full height (e.g. 720p -> 1080) */
            nw = D.vr0.w * f;
            nh = D.vr0.h * f;
        }
        if (alt) { r.x = D.vr0.x + (D.vr0.w - nw) * 0.5f; r.y = D.vr0.y + (D.vr0.h - nh) * 0.5f; }
        else { r.x = sx > 0 ? D.vr0.x : D.vr0.x + D.vr0.w - nw; r.y = sy > 0 ? D.vr0.y : D.vr0.y + D.vr0.h - nh; }
        r.w = nw;
        r.h = nh;
    }
    r.x = roundf(r.x); r.y = roundf(r.y); r.w = roundf(r.w); r.h = roundf(r.h);
    vtarget_set(D.vt, r);
}

static bool layer_editable(UwWallId w) {
    return project_region_source(E->proj, w) == w;
}

/* hit test layers under the canvas point, topmost first */
static UwLayer *hit_layer(f32 cx, f32 cy, UwWallId *out_wall) {
    LayerRes *res = composer_res(E->comp);
    f64 t = editor_time();
    for (int hi = 0; hi < (int)UW_ARRAY_COUNT(k_hit_order); hi++) {
        int w = (int)k_hit_order[hi];
        UwRect wr = project_wall_rect(E->proj, (UwWallId)w);
        if (wr.w < 1 || !uw_rect_contains(wr, cx, cy) || !layer_editable((UwWallId)w)) continue;
        UwLayer *ls = E->proj->walls[w].layers;
        for (int i = (int)uw_vec_len(ls) - 1; i >= 0; i--) {
            if (!ls[i].visible || ls[i].locked) continue;
            LayerQuad q;
            layers_quad(res, E->proj, (UwWallId)w, &ls[i], t, 1, &q);
            if (!q.visible) continue;
            /* test in the layer's rotated frame */
            f32 a = -q.rot * UW_PI / 180.0f;
            f32 dx = cx - q.cx, dy = cy - q.cy;
            f32 rx = dx * cosf(a) - dy * sinf(a), ry = dx * sinf(a) + dy * cosf(a);
            f32 hw = q.w * q.scale * 0.5f, hh = q.h * q.scale * 0.5f;
            if (fabsf(rx) <= hw + 6 && fabsf(ry) <= hh + 6) {
                *out_wall = (UwWallId)w;
                return &ls[i];
            }
        }
    }
    return NULL;
}

/* region under a canvas x: the centre side areas win over the centre wall */
static int wall_at(f32 cx) {
    for (int w = UW_ZONE_BAR_LEFT; w <= UW_ZONE_BAR_RIGHT; w++) {
        UwRect r = project_wall_rect(E->proj, (UwWallId)w);
        if (r.w >= 1 && cx >= r.x && cx < r.x + r.w) return w;
    }
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(E->proj, (UwWallId)w);
        if (cx >= r.x && cx < r.x + r.w) return w;
    }
    return -1;
}

/* ---- overlays ------------------------------------------------------------------------------------------ */
static void draw_layer_box(const ViewMap *m, const LayerQuad *q, bool selected, bool handles) {
    f32 hw = q->w * q->scale * 0.5f * m->scale, hh = q->h * q->scale * 0.5f * m->scale;
    f32 cx = to_sx(m, q->cx), cy = to_sy(m, q->cy);
    f32 a = q->rot * UW_PI / 180.0f;
    f32 cs = cosf(a), sn = sinf(a);
    f32 mtx[6] = { cs, sn, -sn, cs, cx, cy };
    uidraw_set_transform(mtx);
    UwColor c = selected ? g_theme.accent : uw_rgba(1, 1, 1, 0.55f);
    uidraw_border((UwRect){ -hw, -hh, hw * 2, hh * 2 }, c, ui_radius(0), selected ? ui_dp(1.5f) : 1.0f);
    if (handles) {
        f32 k = ui_dp(4);
        f32 pts[4][2] = { { -hw, -hh }, { hw, -hh }, { hw, hh }, { -hw, hh } };
        for (int i = 0; i < 4; i++) {
            UwRect h = { pts[i][0] - k, pts[i][1] - k, k * 2, k * 2 };
            uidraw_rect(h, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(1.5f)));
            uidraw_border(h, g_theme.accent, ui_radius(ui_dp(1.5f)), ui_dp(1.2f));
        }
        /* rotation knob */
        f32 ry = -hh - ui_dp(22);
        uidraw_rect((UwRect){ -0.5f, ry, 1, ui_dp(18) }, g_theme.accent, ui_radius(0));
        uidraw_circle(0, ry, ui_dp(5), uw_hex(0xFFFFFF, 1));
        uidraw_border((UwRect){ -ui_dp(5), ry - ui_dp(5), ui_dp(10), ui_dp(10) }, g_theme.accent, ui_radius(ui_dp(5)), ui_dp(1.2f));
    }
    uidraw_set_transform(NULL);
}

static void draw_safe_guides(const ViewMap *m, int w) {
    UwRect wr = project_wall_rect(E->proj, (UwWallId)w);
    f32 sm = (f32)E->proj->safe_margin;
    if (sm <= 0 || wr.w < sm * 3) return;
    UwColor gc = uw_rgba(1, 1, 1, 0.16f);
    f32 x0 = to_sx(m, wr.x + sm), x1 = to_sx(m, wr.x + wr.w - sm);
    f32 y0 = to_sy(m, wr.y), y1 = to_sy(m, wr.y + wr.h);
    for (f32 y = y0; y < y1; y += ui_dp(8)) {
        uidraw_rect((UwRect){ x0, y, 1, ui_dp(4) }, gc, ui_radius(0));
        uidraw_rect((UwRect){ x1, y, 1, ui_dp(4) }, gc, ui_radius(0));
    }
}

/* ---- panorama / focus view ------------------------------------------------------------------------------- */
typedef struct CanvasViewData { int which; UwRect rect; } CanvasViewData;
static CanvasViewData g_cv[2];
static ViewMap g_map[2];

static UwRect focus_src(void) {
    int w = UW_CLAMP(E->focus_wall, 0, 2);
    UwRect r = project_wall_rect(E->proj, (UwWallId)w);
    if (r.w < 1) r = (UwRect){ 0, 0, (f32)E->proj->canvas_w, (f32)E->proj->canvas_h };
    f32 pad = r.w * 0.04f;
    r.x -= pad;
    r.w += pad * 2;
    return r;
}

static void canvas_gpu(UwRect r, ID3D11RenderTargetView *rtv, int rw, int rh, void *user) {
    CanvasViewData *d = (CanvasViewData *)user;
    UwProject *p = E->proj;
    UwRect full = { 0, 0, (f32)p->canvas_w, (f32)p->canvas_h };
    ViewMap m = fit_view(r, d->which == 0 ? full : focus_src(), ui_dp(d->which == 0 ? 14 : 18));
    g_map[d->which] = m;
    if (!E->canvas.srv) return;
    /* canvas */
    UwRect src = m.src;
    UwRect dst = m.view;
    /* focus view: clamp the source to the canvas and adjust the destination */
    if (src.x < 0) { f32 k = -src.x * m.scale; dst.x += k; dst.w -= k; src.w += src.x; src.x = 0; }
    if (src.x + src.w > full.w) { f32 over = src.x + src.w - full.w; dst.w -= over * m.scale; src.w -= over; }
    composer_present_region(&E->canvas, rtv, rw, rh, dst, src);
    UW_UNUSED(rtv);

    /* overlays (queued UI quads draw after this GPU pass), clipped to the visible canvas area */
    uidraw_push_scissor(r);
    uidraw_push_scissor((UwRect){ m.view.x - ui_dp(40), r.y, m.view.w + ui_dp(80), r.h });
    f64 t = editor_time();
    LayerRes *res = composer_res(E->comp);
    /* wall borders and labels */
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect wr = project_wall_rect(p, (UwWallId)w);
        if (wr.w < 1) continue;
        f32 x0 = to_sx(&m, wr.x), x1 = to_sx(&m, wr.x + wr.w);
        bool sel_wall = (E->sel == SEL_WALL && (int)E->sel_wall == w) || (d->which == 1 && E->focus_wall == w && !(E->sel == SEL_WALL && uw_region_is_bar(E->sel_wall)));
        if (E->show_guides) {
            int px = (int)ui_dp(11);
            const char *nm = project_wall_name((UwWallId)w);
            const char *lab = ui_fmt("%s  %d px", nm, (int)wr.w);
            f32 tw = font_measure(FONT_SEMIBOLD, px, lab, (int)strlen(lab), 0) + ui_dp(14);
            if (x1 - x0 > tw + 8) {
                UwRect chip = { roundf((x0 + x1 - tw) * 0.5f), m.view.y + ui_dp(6), tw, ui_dp(20) };
                uidraw_rect(chip, uw_rgba(0, 0, 0, 0.45f), ui_radius(ui_dp(10)));
                uidraw_text_box(chip, FONT_SEMIBOLD, px, lab, -1, ui_mix(wall_color(w), uw_hex(0xFFFFFF, 1), 0.35f), 1);
            }
            if (d->which == 1) draw_safe_guides(&m, w);
        }
        if (sel_wall && d->which == 0)
            uidraw_border((UwRect){ x0, m.view.y, x1 - x0, m.view.h }, ui_alpha(wall_color(w), 0.9f), ui_radius(0), ui_dp(2));
    }
    /* centre side areas: dashed inner edges, label, solid outline when selected */
    for (int w = UW_ZONE_BAR_LEFT; w <= UW_ZONE_BAR_RIGHT; w++) {
        UwRect br = project_wall_rect(p, (UwWallId)w);
        if (br.w < 1) continue;
        bool custom = project_region_custom(p, (UwWallId)w);
        bool selb = E->sel == SEL_WALL && (int)E->sel_wall == w;
        f32 x0 = to_sx(&m, br.x), x1 = to_sx(&m, br.x + br.w);
        f32 y0 = m.view.y, y1 = m.view.y + m.view.h;
        UwColor col = wall_color(w);
        if (selb) uidraw_border((UwRect){ x0, y0, x1 - x0, y1 - y0 }, ui_alpha(col, 0.95f), ui_radius(0), ui_dp(2));
        else if (E->show_guides || custom) {
            f32 xe = w == UW_ZONE_BAR_LEFT ? x1 : x0;
            for (f32 y = y0; y < y1; y += ui_dp(7)) uidraw_rect((UwRect){ xe - 0.5f, y, 1, UW_MIN(ui_dp(3.5f), y1 - y) }, ui_alpha(col, custom ? 0.85f : 0.5f), ui_radius(0));
        }
        if (E->show_guides || selb) {
            int px = (int)ui_dp(10.5f);
            const char *lab = custom ? (w == UW_ZONE_BAR_LEFT ? "左侧区域 · 自定义" : "右侧区域 · 自定义") : (w == UW_ZONE_BAR_LEFT ? "左侧区域 · 模糊延伸" : "右侧区域 · 模糊延伸");
            f32 tw = font_measure(FONT_MEDIUM, px, lab, (int)strlen(lab), 0) + ui_dp(12);
            if (x1 - x0 > tw + 6) {
                UwRect chip = { roundf((x0 + x1 - tw) * 0.5f), y1 - ui_dp(26), tw, ui_dp(18) };
                uidraw_rect(chip, uw_rgba(0, 0, 0, 0.45f), ui_radius(ui_dp(9)));
                uidraw_text_box(chip, FONT_MEDIUM, px, lab, -1, ui_mix(col, uw_hex(0xFFFFFF, 1), 0.45f), 1);
            }
        }
    }
    /* dividers */
    if (d->which == 0) {
        for (int i = 0; i < 2; i++) {
            f32 x = to_sx(&m, (f32)p->split[i]);
            bool hot = D.kind == (i == 0 ? DRAG_SPLIT0 : DRAG_SPLIT1);
            uidraw_rect((UwRect){ x - ui_dp(1), m.view.y - ui_dp(6), ui_dp(2), m.view.h + ui_dp(12) }, g_theme.accent, ui_radius(1));
            UwRect h = { x - ui_dp(5), m.view.y + m.view.h * 0.5f - ui_dp(13), ui_dp(10), ui_dp(26) };
            uidraw_shadow(h, uw_rgba(0, 0, 0, 0.45f), ui_dp(5), ui_dp(3), 0, 0, ui_dp(1));
            uidraw_rect(h, hot ? g_theme.accent : uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(5)));
            if (hot) {
                const char *lab = ui_fmt("%d px", p->split[i]);
                UwRect chip = { x - ui_dp(34), m.view.y + m.view.h + ui_dp(8), ui_dp(68), ui_dp(20) };
                uidraw_rect(chip, g_theme.accent, ui_radius(ui_dp(10)));
                uidraw_text_box(chip, FONT_SEMIBOLD, (int)ui_dp(11), lab, -1, uw_hex(0xFFFFFF, 1), 1);
            }
        }
    }
    /* layer boxes */
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (!layer_editable((UwWallId)w)) continue;
        UwLayer *ls = p->walls[w].layers;
        for (size_t i = 0; i < uw_vec_len(ls); i++) {
            bool sel = E->sel == SEL_LAYER && !strcmp(E->sel_id, ls[i].id);
            if (!sel && !(d->which == 1 && E->show_guides && ls[i].visible)) continue;
            LayerQuad q;
            layers_quad(res, p, (UwWallId)w, &ls[i], t, 1, &q);
            if (!q.visible && !sel) continue;
            if (!sel) {
                UwColor c = uw_rgba(1, 1, 1, 0.18f);
                f32 x = to_sx(&m, q.bounds.x), y = to_sy(&m, q.bounds.y);
                uidraw_border((UwRect){ x, y, q.bounds.w * m.scale, q.bounds.h * m.scale }, c, ui_radius(0), 1);
                continue;
            }
            draw_layer_box(&m, &q, true, d->which == 1);
        }
    }
    /* video rectangle being edited */
    {
        UwRect vr;
        const char *vl;
        if (vtarget(&vr, &vl) != VT_NONE) draw_vrect(&m, vr, vl, d->which == 1);
        if (D.kind == DRAG_VRECT && D.view == d->which) {
            UwRect C = project_wall_rect(p, UW_WALL_CENTER);
            if (D.snapped_x) { f32 x = to_sx(&m, C.x + C.w * 0.5f); uidraw_rect((UwRect){ x - 0.5f, to_sy(&m, C.y), 1, C.h * m.scale }, g_theme.danger, ui_radius(0)); }
            if (D.snapped_y) { f32 y = to_sy(&m, C.y + C.h * 0.5f); uidraw_rect((UwRect){ to_sx(&m, C.x), y - 0.5f, C.w * m.scale, 1 }, g_theme.danger, ui_radius(0)); }
        }
    }
    /* snap guides */
    if (D.kind == DRAG_MOVE && D.view == d->which) {
        UwWallId w;
        UwLayer *l = project_find_layer(p, D.id, &w, NULL);
        if (l) {
            UwRect wr = project_wall_rect(p, w);
            if (D.snapped_x) { f32 x = to_sx(&m, wr.x + wr.w * 0.5f); uidraw_rect((UwRect){ x - 0.5f, to_sy(&m, wr.y), 1, wr.h * m.scale }, g_theme.danger, ui_radius(0)); }
            if (D.snapped_y) { f32 y = to_sy(&m, wr.y + wr.h * 0.5f); uidraw_rect((UwRect){ to_sx(&m, wr.x), y - 0.5f, wr.w * m.scale, 1 }, g_theme.danger, ui_radius(0)); }
        }
    }
    uidraw_border(m.view, uw_rgba(1, 1, 1, 0.12f), ui_radius(0), 1);
    uidraw_pop_scissor();
    uidraw_pop_scissor();
}

static void canvas_interact(int which, Clay_ElementId id) {
    UiState s = ui_interact(id, true);
    const ViewMap *m = &g_map[which];
    if (m->scale <= 0) return;
    const UiMouse *mo = ui_mouse();
    f32 cx = to_cx(m, mo->x), cy = to_cy(m, mo->y);
    UwProject *p = E->proj;
    /* hover feedback */
    if (s.hovered && D.kind == DRAG_NONE) {
        if (which == 0) {
            for (int i = 0; i < 2; i++)
                if (fabsf(mo->x - to_sx(m, (f32)p->split[i])) < ui_dp(6) && mo->y >= m->view.y - ui_dp(6) && mo->y <= m->view.y + m->view.h + ui_dp(6))
                    ui_set_cursor(3);
        } else {
            UwWallId w;
            if (hit_layer(cx, cy, &w)) ui_set_cursor(5);
        }
        UwRect vr;
        const char *vl;
        if (vtarget(&vr, &vl) != VT_NONE) {
            int h = vhandle_at(m, vr, mo->x, mo->y);
            if (h >= 0 && h < 8) ui_set_cursor(vhandle_cursor(h));
        }
    }
    if (s.pressed) {
        D.kind = DRAG_NONE;
        D.view = which;
        D.mx0 = mo->x;
        D.my0 = mo->y;
        /* dividers first (panorama) */
        if (which == 0) {
            for (int i = 0; i < 2; i++)
                if (fabsf(mo->x - to_sx(m, (f32)p->split[i])) < ui_dp(6)) { D.kind = i ? DRAG_SPLIT1 : DRAG_SPLIT0; break; }
        }
        /* handles of the video rectangle (frame / clip / track clip); inside it, layers still win */
        {
            UwRect vr;
            const char *vl;
            VTarget vt = D.kind == DRAG_NONE ? vtarget(&vr, &vl) : VT_NONE;
            if (vt != VT_NONE) {
                int h = vhandle_at(m, vr, mo->x, mo->y);
                UwWallId hw;
                if ((h >= 0 && h < 8) || (h == 8 && !hit_layer(cx, cy, &hw))) { D.kind = DRAG_VRECT; D.vh = h; D.vt = vt; D.vr0 = vr; }
            }
        }
        /* handles of the selected layer (focus view) */
        UwWallId sw;
        UwLayer *sel = editor_sel_layer(&sw);
        if (D.kind == DRAG_NONE && sel && which == 1 && layer_editable(sw)) {
            LayerQuad q;
            layers_quad(composer_res(E->comp), p, sw, sel, editor_time(), 1, &q);
            f32 a = -q.rot * UW_PI / 180.0f;
            f32 dx = (mo->x - to_sx(m, q.cx)), dy = (mo->y - to_sy(m, q.cy));
            f32 rx = dx * cosf(a) - dy * sinf(a), ry = dx * sinf(a) + dy * cosf(a);
            f32 hw = q.w * q.scale * 0.5f * m->scale, hh = q.h * q.scale * 0.5f * m->scale;
            f32 k = ui_dp(8);
            if (fabsf(rx) < k && fabsf(ry - (-hh - ui_dp(22))) < k) D.kind = DRAG_ROTATE;
            else if (fabsf(fabsf(rx) - hw) < k && fabsf(fabsf(ry) - hh) < k) D.kind = DRAG_SCALE;
            if (D.kind != DRAG_NONE) {
                snprintf(D.id, UW_ID_LEN, "%s", sel->id);
                D.lx0 = sel->x; D.ly0 = sel->y; D.scale0 = sel->scale; D.rot0 = sel->rotation; D.w0 = sel->w; D.h0 = sel->h;
            }
        }
        if (D.kind == DRAG_NONE) {
            UwWallId w;
            UwLayer *l = hit_layer(cx, cy, &w);
            if (l) {
                editor_select(SEL_LAYER, w, l->id);
                D.kind = DRAG_MOVE;
                snprintf(D.id, UW_ID_LEN, "%s", l->id);
                D.lx0 = l->x;
                D.ly0 = l->y;
            } else {
                int w2 = wall_at(cx);
                if (w2 >= 0 && cy >= 0 && cy <= p->canvas_h) {
                    if (uw_region_is_bar(w2)) {
                        editor_select(SEL_WALL, (UwWallId)w2, NULL);
                        E->focus_wall = UW_WALL_CENTER;
                    } else if (w2 == UW_WALL_CENTER && uw_vec_len(p->clips)) {
                        PlaybackStatus st;
                        playback_status(E->pb, &st);
                        if (st.clip_index >= 0) editor_select(SEL_CLIP, UW_WALL_CENTER, p->clips[st.clip_index].id);
                        else editor_select(SEL_WALL, (UwWallId)w2, NULL);
                        E->focus_wall = w2;
                    } else {
                        editor_select(SEL_WALL, (UwWallId)w2, NULL);
                    }
                }
            }
        }
    }
    if (s.active && mo->down[0] && D.view == which) {
        f32 dxs = mo->x - D.mx0, dys = mo->y - D.my0;
        switch (D.kind) {
        case DRAG_SPLIT0: case DRAG_SPLIT1: {
            int x = (int)lroundf(cx);
            /* snap to quarters / thirds of the canvas */
            int cands[] = { p->canvas_w / 4, p->canvas_w / 3, p->canvas_w / 2, p->canvas_w * 2 / 3, p->canvas_w * 3 / 4 };
            for (int i = 0; i < 5; i++) if (abs(x - cands[i]) < (int)(ui_dp(5) / m->scale)) x = cands[i];
            if (!(ui_mods() & UW_MOD_SHIFT)) x = (x + 4) / 8 * 8;
            if (D.kind == DRAG_SPLIT0) editor_set_split(x, p->split[1]);
            else editor_set_split(p->split[0], x);
            ui_set_cursor(3);
            break;
        }
        case DRAG_MOVE: {
            UwWallId w;
            UwLayer *l = project_find_layer(p, D.id, &w, NULL);
            if (!l || l->locked || editor_region_locked(w)) break;
            if (fabsf(dxs) < 2 && fabsf(dys) < 2) break;
            UwRect wr = project_wall_rect(p, w);
            f32 nx = D.lx0 + dxs / m->scale, ny = D.ly0 + dys / m->scale;
            D.snapped_x = D.snapped_y = false;
            f32 snap = ui_dp(6) / m->scale;
            if (!(ui_mods() & UW_MOD_ALT)) {
                if (fabsf(nx - wr.w * 0.5f) < snap) { nx = wr.w * 0.5f; D.snapped_x = true; }
                if (fabsf(ny - wr.h * 0.5f) < snap) { ny = wr.h * 0.5f; D.snapped_y = true; }
            }
            l->x = roundf(nx);
            l->y = roundf(ny);
            editor_changed(false);
            ui_set_cursor(5);
            break;
        }
        case DRAG_SCALE: {
            UwWallId w;
            UwLayer *l = project_find_layer(p, D.id, &w, NULL);
            if (!l) break;
            LayerQuad q;
            layers_quad(composer_res(E->comp), p, w, l, editor_time(), 1, &q);
            f32 d0 = sqrtf((D.mx0 - to_sx(m, q.cx)) * (D.mx0 - to_sx(m, q.cx)) + (D.my0 - to_sy(m, q.cy)) * (D.my0 - to_sy(m, q.cy)));
            f32 d1 = sqrtf((mo->x - to_sx(m, q.cx)) * (mo->x - to_sx(m, q.cx)) + (mo->y - to_sy(m, q.cy)) * (mo->y - to_sy(m, q.cy)));
            f32 k = d0 > 1 ? d1 / d0 : 1;
            if (l->type == UW_LAYER_TEXT && l->text.box_mode == 0) l->scale = UW_CLAMP(D.scale0 * k, 0.05f, 40.0f);
            else if (l->type == UW_LAYER_TEXT) {
                /* text box: the box grows / shrinks, the text re-wraps */
                l->w = UW_MAX(D.w0 * k, 20.0f);
                if (l->text.box_mode == 2) l->h = UW_MAX(D.h0 * k, 10.0f);
            } else { l->w = UW_MAX(D.w0 * k, 4.0f); l->h = UW_MAX(D.h0 * k, 4.0f); }
            editor_changed(false);
            break;
        }
        case DRAG_VRECT:
            if (D.vh == 8 && fabsf(dxs) < 2 && fabsf(dys) < 2) break;
            vrect_drag(m, dxs, dys);
            ui_set_cursor(vhandle_cursor(D.vh));
            break;
        case DRAG_ROTATE: {
            UwWallId w;
            UwLayer *l = project_find_layer(p, D.id, &w, NULL);
            if (!l) break;
            UwRect wr = project_wall_rect(p, w);
            f32 ccx = to_sx(m, wr.x + l->x), ccy = to_sy(m, wr.y + l->y);
            f32 ang = atan2f(mo->y - ccy, mo->x - ccx) * 180.0f / UW_PI + 90.0f;
            if (ui_mods() & UW_MOD_SHIFT) ang = roundf(ang / 15.0f) * 15.0f;
            else if (fabsf(fmodf(ang + 360.0f, 90.0f)) < 3 || fabsf(fmodf(ang + 360.0f, 90.0f)) > 87) ang = roundf(ang / 90.0f) * 90.0f;
            l->rotation = ang;
            editor_changed(false);
            break;
        }
        default: break;
        }
    }
    if (!mo->down[0] && D.view == which && D.kind != DRAG_NONE) {
        D.kind = DRAG_NONE;
        editor_commit();
    }
    if (s.double_clicked) {
        UwLayer *l = editor_sel_layer(NULL);
        if (l && l->type == UW_LAYER_TEXT) editor_ui_focus_text();
        else if (which == 0) {
            int w2 = wall_at(cx);
            if (w2 >= 0) E->focus_wall = uw_region_is_bar(w2) ? UW_WALL_CENTER : w2;
        }
    }
    if (s.right_clicked) editor_ui_context_menu(mo->x, mo->y);
}

void editor_canvas_views(f32 avail_h) {
    UwProject *p = E->proj;
    f32 aspect = (f32)p->canvas_w / (f32)UW_MAX(p->canvas_h, 1);
    UwRect area = ui_rect_of(CLAY_ID("cv-area"));
    f32 aw = area.w > 0 ? area.w : ui_dp(900);
    f32 pano_h = UW_MIN(aw / aspect + ui_dp(28), avail_h * 0.5f);
    pano_h = UW_MAX(pano_h, ui_dp(90));
    f32 focus_h = avail_h - pano_h - ui_dp(8);
    bool show_focus = focus_h > ui_dp(150);
    CLAY({ .id = CLAY_ID("cv-area"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                .childGap = (uint16_t)ui_dp(6) } }) {
        g_cv[0].which = 0;
        Clay_ElementId pid = CLAY_ID("cv-pano");
        canvas_interact(0, pid);
        ui_custom_gpu(pid, (Clay_Sizing){ CLAY_SIZING_GROW(0), show_focus ? CLAY_SIZING_FIXED(pano_h) : CLAY_SIZING_GROW(0) }, canvas_gpu, &g_cv[0]);
        if (show_focus) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(1)) }, .padding = UI_PAD(14, 14, 0, 0) } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } }, .backgroundColor = ui_col(g_theme.border) }) {}
            }
            g_cv[1].which = 1;
            Clay_ElementId fid = CLAY_ID("cv-focus");
            canvas_interact(1, fid);
            ui_custom_gpu(fid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, canvas_gpu, &g_cv[1]);
        }
    }
}

/* keyboard nudging etc. for the canvas */
void editor_canvas_keys(void) {
    if (ui_want_keyboard()) return;
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    if (l && !l->locked && !editor_region_locked(w)) {
        f32 step = (ui_mods() & UW_MOD_SHIFT) ? 10.0f : 1.0f;
        bool moved = false;
        if (ui_key_pressed(VK_LEFT)) { l->x -= step; moved = true; ui_consume_key(VK_LEFT); }
        if (ui_key_pressed(VK_RIGHT)) { l->x += step; moved = true; ui_consume_key(VK_RIGHT); }
        if (ui_key_pressed(VK_UP)) { l->y -= step; moved = true; ui_consume_key(VK_UP); }
        if (ui_key_pressed(VK_DOWN)) { l->y += step; moved = true; ui_consume_key(VK_DOWN); }
        if (moved) editor_changed(false);
    }
}
