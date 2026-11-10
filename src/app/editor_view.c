/* Editor canvas views (panorama + focus) and the timeline. */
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
typedef enum DragKind { DRAG_NONE, DRAG_SPLIT0, DRAG_SPLIT1, DRAG_MOVE, DRAG_SCALE, DRAG_ROTATE, DRAG_SEEK, DRAG_TL_START, DRAG_TL_END, DRAG_TL_BODY } DragKind;
static struct {
    DragKind kind;
    int view;                 /* 0 panorama, 1 focus, 2 timeline */
    f32 mx0, my0;
    f32 lx0, ly0, scale0, rot0, w0, h0;
    f64 t0, t1;
    UwId id;
    bool snapped_x, snapped_y;
} D;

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
            if (!l || l->locked) break;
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
    if (!mo->down[0] && D.view == which && D.kind != DRAG_NONE && D.kind < DRAG_SEEK) {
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
    if (l && !l->locked) {
        f32 step = (ui_mods() & UW_MOD_SHIFT) ? 10.0f : 1.0f;
        bool moved = false;
        if (ui_key_pressed(VK_LEFT)) { l->x -= step; moved = true; ui_consume_key(VK_LEFT); }
        if (ui_key_pressed(VK_RIGHT)) { l->x += step; moved = true; ui_consume_key(VK_RIGHT); }
        if (ui_key_pressed(VK_UP)) { l->y -= step; moved = true; ui_consume_key(VK_UP); }
        if (ui_key_pressed(VK_DOWN)) { l->y += step; moved = true; ui_consume_key(VK_DOWN); }
        if (moved) editor_changed(false);
    }
}

/* ---- timeline ------------------------------------------------------------------------------------------------ */
typedef struct TlData { UwRect r; f32 x0, x1; f64 dur; } TlData;
static TlData g_tl;

static f32 tl_x(f64 t) { return g_tl.x0 + (f32)(t / UW_MAX(g_tl.dur, 0.001)) * (g_tl.x1 - g_tl.x0); }
static f64 tl_t(f32 x) { return (f64)(x - g_tl.x0) / UW_MAX(g_tl.x1 - g_tl.x0, 1.0f) * g_tl.dur; }

static void fmt_time(f64 t, char *out, size_t n) {
    if (t < 0) t = 0;
    int ms = (int)(fmod(t, 1.0) * 100);
    int s = (int)t % 60, m = (int)(t / 60) % 60, h = (int)(t / 3600);
    if (h) snprintf(out, n, "%d:%02d:%02d.%02d", h, m, s, ms);
    else snprintf(out, n, "%02d:%02d.%02d", m, s, ms);
}

static void draw_ruler(UwRect r) {
    uidraw_rect(r, ui_alpha(g_theme.panel2, 0.6f), ui_radius(0));
    f64 dur = g_tl.dur;
    f32 width = g_tl.x1 - g_tl.x0;
    const f64 steps[] = { 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800 };
    f64 step = steps[UW_ARRAY_COUNT(steps) - 1];
    for (size_t i = 0; i < UW_ARRAY_COUNT(steps); i++) if (width / (dur / steps[i]) >= ui_dp(70)) { step = steps[i]; break; }
    int px = (int)ui_dp(10.5f);
    for (f64 t = 0; t <= dur + 1e-6; t += step / 2) {
        f32 x = roundf(tl_x(t));
        bool major = fmod(t + 1e-6, step) < 1e-3;
        uidraw_rect((UwRect){ x, r.y + r.h - ui_dp(major ? 8 : 4), 1, ui_dp(major ? 8 : 4) }, g_theme.text3, ui_radius(0));
        if (major) {
            char b[32];
            int m = (int)(t / 60), s = (int)fmod(t, 60);
            snprintf(b, sizeof b, step < 1 ? "%d:%02d.5" : "%d:%02d", m, s);
            if (step < 1 && fmod(t, 1.0) < 0.25) snprintf(b, sizeof b, "%d:%02d", m, s);
            uidraw_text(x + ui_dp(3), r.y + ui_dp(12), FONT_REGULAR, px, b, (int)strlen(b), g_theme.text3, 0);
        }
    }
}

static void draw_playhead(UwRect r) {
    f32 x = roundf(tl_x(editor_time()));
    if (x < g_tl.x0 - 1 || x > g_tl.x1 + 1) return;
    uidraw_rect((UwRect){ x - ui_dp(1), r.y, ui_dp(2), r.h }, g_theme.danger, ui_radius(1));
    uidraw_rect((UwRect){ x - ui_dp(6), r.y, ui_dp(12), ui_dp(10) }, g_theme.danger, ui_radius(ui_dp(3)));
}

typedef struct TrackRow { int kind; int wall; int index; f32 y, h; } TrackRow;   /* kind 0 clips, 1 layer */
static TrackRow g_rows[160];
static int g_nrows;

static void tl_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    UwProject *p = E->proj;
    g_tl.r = r;
    g_tl.dur = project_timeline_duration(p);
    f32 head = E->pro ? ui_dp(96) : ui_dp(10);
    g_tl.x0 = r.x + head;
    g_tl.x1 = r.x + r.w - ui_dp(12);
    uidraw_push_scissor(r);
    UwRect ruler = { r.x, r.y, r.w, ui_dp(22) };
    draw_ruler(ruler);
    int px = (int)ui_dp(11);
    f32 y = r.y + ui_dp(26);
    g_nrows = 0;
    /* clip track */
    f32 ch = E->pro ? ui_dp(30) : r.h - ui_dp(30);
    if (E->pro) uidraw_text_box((UwRect){ r.x + ui_dp(10), y, head - ui_dp(14), ch }, FONT_MEDIUM, px, "中墙视频", -1, g_theme.text2, 0);
    g_rows[g_nrows++] = (TrackRow){ 0, UW_WALL_CENTER, 0, y, ch };
    if (!uw_vec_len(p->clips)) {
        UwRect hint = { g_tl.x0, y + ui_dp(2), g_tl.x1 - g_tl.x0, ch - ui_dp(4) };
        uidraw_border(hint, g_theme.border_strong, ui_radius(ui_dp(6)), 1);
        uidraw_text_box(hint, FONT_REGULAR, px, "导入或拖入视频文件，自动加入播放列表", -1, g_theme.text3, 1);
    }
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        UwClip *c = &p->clips[i];
        f64 s = project_clip_start(p, (int)i), d = project_clip_duration(p, c);
        UwRect b = { tl_x(s) + 1, y + ui_dp(2), tl_x(s + d) - tl_x(s) - 2, ch - ui_dp(4) };
        bool sel = E->sel == SEL_CLIP && !strcmp(E->sel_id, c->id);
        UwColor col = g_theme.wall_center;
        uidraw_rect(b, ui_alpha(col, sel ? 0.42f : 0.24f), ui_radius(ui_dp(6)));
        uidraw_border(b, ui_alpha(col, sel ? 1.0f : 0.6f), ui_radius(ui_dp(6)), sel ? ui_dp(1.5f) : 1);
        int tw, th;
        ID3D11ShaderResourceView *thumb = (!E->pro && b.h > ui_dp(40)) ? editor_thumb(c->asset, &tw, &th) : NULL;
        f32 tx = b.x + ui_dp(8);
        if (thumb && b.w > ui_dp(140)) {
            f32 hh = b.h - ui_dp(12), ww = hh * 16.0f / 9.0f;
            uidraw_image((UwRect){ b.x + ui_dp(6), b.y + ui_dp(6), ww, hh }, thumb, 0, 0, 1, 1, 1, ui_radius(ui_dp(4)));
            tx += ww + ui_dp(4);
        }
        const UwAsset *a = project_find_asset(p, c->asset);
        char tb[32];
        fmt_time(d, tb, sizeof tb);
        uidraw_push_scissor(b);
        const char *nm = a && a->name ? a->name : "?";
        f32 ty = E->pro ? b.y : b.y + b.h * 0.5f - ui_dp(10);
        uidraw_text_box((UwRect){ tx, ty, b.w, E->pro ? b.h : ui_dp(20) }, FONT_MEDIUM, px, nm, -1, g_theme.text, 0);
        if (!E->pro) uidraw_text_box((UwRect){ tx, ty + ui_dp(18), b.w, ui_dp(18) }, FONT_REGULAR, (int)ui_dp(10.5f), tb, -1, g_theme.text3, 0);
        uidraw_pop_scissor();
        if (c->transition == UW_TR_CROSSFADE && (i + 1 < uw_vec_len(p->clips) || p->loop) && uw_vec_len(p->clips) > 1) {
            f32 ox = tl_x(s + d) - (tl_x(s + d) - tl_x(s + d - c->transition_dur));
            uidraw_rect_grad4((UwRect){ ox, b.y, tl_x(s + d) - ox, b.h }, uw_rgba(1, 1, 1, 0), uw_rgba(1, 1, 1, 0.18f), uw_rgba(1, 1, 1, 0), uw_rgba(1, 1, 1, 0.18f), ui_radius(0));
        }
    }
    y += ch + ui_dp(4);
    /* layer tracks (pro) */
    if (E->pro) {
        LayerRes *res = composer_res(E->comp);
        UW_UNUSED(res);
        for (int w = 0; w < UW_REGION_COUNT; w++) {
            UwLayer *ls = p->walls[w].layers;
            for (int i = (int)uw_vec_len(ls) - 1; i >= 0; i--) {
                if (g_nrows >= 160) break;
                UwLayer *l = &ls[i];
                f32 rh = ui_dp(24);
                UwRect lab = { r.x + ui_dp(10), y, head - ui_dp(14), rh };
                uidraw_rect((UwRect){ r.x + ui_dp(4), y + ui_dp(8), ui_dp(3), ui_dp(8) }, wall_color(w), ui_radius(1));
                uidraw_push_scissor(lab);
                uidraw_text_box(lab, FONT_REGULAR, (int)ui_dp(10.5f), l->name ? l->name : "图层", -1, g_theme.text2, 0);
                uidraw_pop_scissor();
                f64 s, e;
                project_layer_range(p, l, &s, &e);
                bool whole = !l->anchor_clip[0] && l->end <= l->start;
                UwRect b = { tl_x(s), y + ui_dp(2), tl_x(e) - tl_x(s), rh - ui_dp(4) };
                bool sel = E->sel == SEL_LAYER && !strcmp(E->sel_id, l->id);
                UwColor col = wall_color(w);
                uidraw_rect(b, ui_alpha(col, whole ? 0.12f : (sel ? 0.4f : 0.25f)), ui_radius(ui_dp(5)));
                uidraw_border(b, ui_alpha(col, sel ? 1.0f : (whole ? 0.35f : 0.6f)), ui_radius(ui_dp(5)), sel ? ui_dp(1.5f) : 1);
                if (l->anim_in != UW_IN_NONE && l->in_dur > 0) {
                    f32 ix = tl_x(s + l->in_dur);
                    uidraw_rect_grad4((UwRect){ b.x, b.y, ix - b.x, b.h }, ui_alpha(col, 0.5f), ui_alpha(col, 0), ui_alpha(col, 0.5f), ui_alpha(col, 0), ui_radius(0));
                }
                if (whole) uidraw_text_box((UwRect){ b.x + ui_dp(8), b.y, b.w, b.h }, FONT_REGULAR, (int)ui_dp(10), "全程显示 · 拖动两端可设置时间范围", -1, g_theme.text3, 0);
                g_rows[g_nrows++] = (TrackRow){ 1, w, i, y, rh };
                y += rh + ui_dp(2);
            }
        }
    }
    draw_playhead((UwRect){ r.x, r.y, r.w, y - r.y });
    uidraw_pop_scissor();
}

void editor_timeline_body(void) {
    Clay_ElementId id = CLAY_ID("timeline");
    UiState s = ui_interact(id, true);
    const UiMouse *m = ui_mouse();
    UwProject *p = E->proj;
    if (s.pressed && g_tl.dur > 0) {
        D.view = 2;
        D.kind = DRAG_SEEK;
        if (m->y > g_tl.r.y + ui_dp(24)) {
            /* hit a bar? */
            for (int i = 0; i < g_nrows; i++) {
                TrackRow *row = &g_rows[i];
                if (m->y < row->y || m->y > row->y + row->h) continue;
                if (row->kind == 0) {
                    f64 t = tl_t(m->x);
                    for (size_t k = 0; k < uw_vec_len(p->clips); k++) {
                        f64 cs = project_clip_start(p, (int)k), cd = project_clip_duration(p, &p->clips[k]);
                        if (t >= cs && t < cs + cd) { editor_select(SEL_CLIP, UW_WALL_CENTER, p->clips[k].id); break; }
                    }
                } else {
                    UwLayer *l = &p->walls[row->wall].layers[row->index];
                    editor_select(SEL_LAYER, (UwWallId)row->wall, l->id);
                    f64 ls, le;
                    project_layer_range(p, l, &ls, &le);
                    f32 xs = tl_x(ls), xe = tl_x(le);
                    snprintf(D.id, UW_ID_LEN, "%s", l->id);
                    D.t0 = ls;
                    D.t1 = le;
                    D.mx0 = m->x;
                    if (fabsf(m->x - xs) < ui_dp(6)) D.kind = DRAG_TL_START;
                    else if (fabsf(m->x - xe) < ui_dp(6)) D.kind = DRAG_TL_END;
                    else if (m->x > xs && m->x < xe && !(l->end <= l->start && !l->anchor_clip[0])) D.kind = DRAG_TL_BODY;
                    else D.kind = DRAG_SEEK;
                }
                break;
            }
        }
    }
    if (s.active && m->down[0] && D.view == 2) {
        f64 t = UW_CLAMP(tl_t(m->x), 0.0, g_tl.dur);
        if (!(ui_mods() & UW_MOD_SHIFT)) t = round(t * 10.0) / 10.0;   /* 0.1 s grid */
        if (D.kind == DRAG_SEEK) {
            editor_seek(t);
            ui_set_cursor(3);
        } else {
            UwWallId w;
            UwLayer *l = project_find_layer(p, D.id, &w, NULL);
            if (l) {
                f64 base = 0;
                if (l->anchor_clip[0]) { int ci; if (project_find_clip(p, l->anchor_clip, &ci)) base = project_clip_start(p, ci); }
                f64 ns = D.t0, ne = D.t1;
                if (D.kind == DRAG_TL_START) ns = UW_MIN(t, D.t1 - 0.1);
                else if (D.kind == DRAG_TL_END) ne = UW_MAX(t, D.t0 + 0.1);
                else { f64 dt = tl_t(m->x) - tl_t(D.mx0); ns = UW_MAX(0.0, D.t0 + dt); ne = ns + (D.t1 - D.t0); }
                l->start = ns - base;
                l->end = ne - base;
                editor_changed(false);
                ui_set_cursor(3);
            }
        }
    }
    if (!m->down[0] && D.view == 2 && D.kind != DRAG_NONE) {
        if (D.kind != DRAG_SEEK) editor_commit();
        D.kind = DRAG_NONE;
    }
    if (s.hovered && (ui_mods() & UW_MOD_CTRL) && m->wheel_y != 0) ui_consume_wheel();
    ui_custom(id, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, tl_draw, NULL);
}

void editor_format_time(f64 t, char *out, size_t n) { fmt_time(t, out, n); }
