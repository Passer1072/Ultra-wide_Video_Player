/* Timeline. Pro mode: Premiere-style tracks - V3..V2 (overlay videos), V1 (the playlist), A1 (its sound), A2.. (audio tracks),
   background music and the layer bars. Basic mode: just the clip strip.
   The whole thing is one custom-drawn Clay element: editor_timeline_body() does hit testing and dragging (using the
   row layout of tl_build_rows), tl_draw() paints. Clip moves / trims are previewed from the drag state and written to
   the project once, on release - so playback is not asked to reopen decoders on every mouse move. */
#include "editor.h"
#include "editor_ui.h"

#define RULER_DP 22
#define HEAD_DP  116
#define GAP_DP   2

#define DP(v) ui_dp(v)

enum { ROW_V1, ROW_A1, ROW_VT, ROW_AT, ROW_BGM, ROW_LAYER, ROW_NEW };
typedef struct TlRow { int kind, wall, index; UwId track; f32 y, h; } TlRow;   /* y: relative to the top of the rows area */

typedef struct TlView {
    UwRect r;
    f32 head, x0, x1, y0, y1;     /* time area x range, rows area y range (px) */
    f64 dur, span, t0;            /* project length, visible span at "fit", time at x0 */
    f32 fit_pps, pps;             /* px per second */
    f32 vs;                       /* vertical scroll of the rows (px) */
} TlView;

static TlView g_tl;
static f64 g_span_freeze;         /* > 0: keep the visible span while a clip is dragged (the project may grow under the pointer) */
static TlRow g_rows[256];
static int g_nrows;
static f32 g_content_h, g_cursor_y;

/* ---- drag state --------------------------------------------------------------------------------------------- */
typedef enum TlDrag {
    TD_NONE, TD_SEEK, TD_HSCROLL,
    TD_LAYER_START, TD_LAYER_END, TD_LAYER_BODY,
    TD_V1_PEND, TD_V1_MOVE, TD_V1_TRIM_L, TD_V1_TRIM_R,
    TD_TC_MOVE, TD_TC_TRIM_L, TD_TC_TRIM_R
} TlDrag;

static struct {
    TlDrag kind;
    f32 mx0, my0;
    f64 t_press;
    UwId id;
    f64 t0, t1;                   /* layer: original range */
    f64 delta;                    /* V1 trim: change of the in / out point (s) */
    f64 dt;                       /* V1 move: pointer offset (s) */
    int target;                   /* V1 move: new index */
    f64 ins_t;                    /* V1 move: where the clip would be inserted */
    UwTrackClip tc0, tc;          /* track clip: original and preview */
    f64 scroll0;
} T;

static bool g_snap_on;
static f64 g_snap_t;
static char g_tip[64];
static f32 g_tip_x, g_tip_y;

/* asset dragged out of the left panel */
static struct { UwId asset; f32 px, py; bool pressed, active; } AD;

static UwColor wall_color(int w) {
    switch (w) {
    case UW_WALL_LEFT: return g_theme.wall_left;
    case UW_WALL_CENTER: return g_theme.wall_center;
    case UW_ZONE_BAR_LEFT: return ui_mix(g_theme.wall_center, g_theme.wall_left, 0.5f);
    case UW_ZONE_BAR_RIGHT: return ui_mix(g_theme.wall_center, g_theme.wall_right, 0.5f);
    default: return g_theme.wall_right;
    }
}

static bool pt_in(UwRect r, f32 x, f32 y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void fmt_time(f64 t, char *out, size_t n) {
    if (t < 0) t = 0;
    int ms = (int)(fmod(t, 1.0) * 100);
    int s = (int)t % 60, m = (int)(t / 60) % 60, h = (int)(t / 3600);
    if (h) snprintf(out, n, "%d:%02d:%02d.%02d", h, m, s, ms);
    else snprintf(out, n, "%02d:%02d.%02d", m, s, ms);
}
void editor_format_time(f64 t, char *out, size_t n) { fmt_time(t, out, n); }

/* ---- view ----------------------------------------------------------------------------------------------------- */
static f32 tl_x(f64 t) { return g_tl.x0 + (f32)((t - g_tl.t0) * g_tl.pps); }
static f64 tl_t(f32 x) { return g_tl.t0 + (f64)(x - g_tl.x0) / g_tl.pps; }

static void tl_view_update(UwRect r) {
    UwProject *p = E->proj;
    bool pro = E->pro;
    /* in a narrow window the centre column cuts its content instead of growing: only the visible part is the timeline */
    UwRect cen = ui_rect_of(CLAY_ID("centre"));
    if (cen.w > 1 && r.x + r.w > cen.x + cen.w) r.w = UW_MAX(cen.x + cen.w - r.x, DP(160));
    g_tl.r = r;
    g_tl.head = pro ? DP(HEAD_DP) : DP(10);
    g_tl.x0 = r.x + g_tl.head;
    g_tl.x1 = r.x + r.w - DP(pro ? 14 : 12);
    g_tl.y0 = r.y + DP(RULER_DP + 4);
    g_tl.y1 = r.y + r.h - DP(pro ? 6 : 0);
    g_tl.dur = project_timeline_duration(p);
    f64 span = pro ? g_tl.dur + UW_MAX(1.0, g_tl.dur * 0.1) : g_tl.dur;   /* a little room behind the last clip */
    if (g_span_freeze > 0) span = g_span_freeze;
    g_tl.span = UW_MAX(span, 0.5);
    f32 w = UW_MAX(g_tl.x1 - g_tl.x0, 1.0f);
    g_tl.fit_pps = (f32)(w / g_tl.span);
    f32 pps = (pro && E->tl_zoom > 0) ? E->tl_zoom * ui_scale() : g_tl.fit_pps;
    f32 hi = UW_MAX(DP(900), g_tl.fit_pps);
    g_tl.pps = UW_CLAMP(pps, g_tl.fit_pps * 0.4f, hi);
    f64 max_t0 = UW_MAX(0.0, g_tl.span - (f64)w / g_tl.pps);
    E->tl_scroll = pro ? (f32)UW_CLAMP((f64)E->tl_scroll, 0.0, max_t0) : 0.0f;
    g_tl.t0 = E->tl_scroll;
}

static void tl_clamp_vs(void) {
    f32 max_vs = UW_MAX(0.0f, g_content_h - (g_tl.y1 - g_tl.y0));
    g_tl.vs = UW_CLAMP(g_tl.vs, 0.0f, max_vs);
}

static f64 tl_grid(void) {
    static const f64 g[] = { 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5 };
    for (size_t i = 0; i < UW_ARRAY_COUNT(g); i++) if (g[i] * g_tl.pps >= DP(5)) return g[i];
    return 5;
}

static void tl_zoom_at(f32 mx, f32 factor) {
    if (!E->pro || g_tl.pps <= 0) return;
    f64 tm = tl_t(mx);
    f32 lo = g_tl.fit_pps * 0.4f, hi = UW_MAX(DP(900), g_tl.fit_pps);
    f32 npps = UW_CLAMP(g_tl.pps * factor, lo, hi);
    if (fabsf(npps / g_tl.fit_pps - 1.0f) < 0.03f) { E->tl_zoom = 0; E->tl_scroll = 0; }
    else {
        E->tl_zoom = npps / ui_scale();
        E->tl_scroll = (f32)UW_MAX(0.0, tm - (f64)(mx - g_tl.x0) / npps);
    }
    ui_request_redraw();
}

void editor_timeline_zoom(int dir) {
    if (!E->pro) return;
    f32 mx = tl_x(editor_time());
    if (mx < g_tl.x0 || mx > g_tl.x1) mx = (g_tl.x0 + g_tl.x1) * 0.5f;
    tl_zoom_at(mx, dir > 0 ? 1.4f : 1.0f / 1.4f);
}
void editor_timeline_fit(void) { E->tl_zoom = 0; E->tl_scroll = 0; ui_request_redraw(); }
bool editor_timeline_zoomed(void) { return E->pro && E->tl_zoom > 0; }

/* ---- rows ----------------------------------------------------------------------------------------------------- */
static void add_row(int kind, int wall, int index, const char *track, f32 h_px) {
    if (g_nrows >= (int)UW_ARRAY_COUNT(g_rows)) return;
    TlRow *r = &g_rows[g_nrows++];
    r->kind = kind;
    r->wall = wall;
    r->index = index;
    r->track[0] = 0;
    if (track) snprintf(r->track, UW_ID_LEN, "%s", track);
    r->y = g_cursor_y;
    r->h = h_px;
    g_cursor_y += h_px + DP(GAP_DP);
}

static void tl_build_rows(void) {
    UwProject *p = E->proj;
    g_nrows = 0;
    g_cursor_y = 0;
    if (!E->pro) {
        add_row(ROW_V1, 0, 0, NULL, UW_MAX(DP(40), g_tl.r.h - DP(RULER_DP + 8)));
        g_content_h = g_cursor_y;
        return;
    }
    for (int i = (int)uw_vec_len(p->tracks) - 1; i >= 0; i--)
        if (p->tracks[i].kind == UW_TRACK_VIDEO) add_row(ROW_VT, 0, i, p->tracks[i].id, DP(32));
    add_row(ROW_V1, 0, 0, NULL, DP(36));
    add_row(ROW_A1, 0, 0, NULL, DP(22));
    for (int i = 0; i < (int)uw_vec_len(p->tracks); i++)
        if (p->tracks[i].kind == UW_TRACK_AUDIO) add_row(ROW_AT, 0, i, p->tracks[i].id, DP(26));
    add_row(ROW_NEW, 0, 0, NULL, DP(26));   /* blank strip under the tracks: dropping an asset here makes a new track */
    if (p->bgm_asset[0]) add_row(ROW_BGM, 0, 0, NULL, DP(20));
    bool any_layer = false;
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        UwLayer *ls = p->walls[w].layers;
        for (int i = (int)uw_vec_len(ls) - 1; i >= 0; i--) {
            if (!any_layer) { g_cursor_y += DP(4); any_layer = true; }
            add_row(ROW_LAYER, w, i, NULL, DP(24));
        }
    }
    g_content_h = UW_MAX(0.0f, g_cursor_y - DP(GAP_DP));
}

/* height the timeline panel wants in pro mode (transport + ruler + all rows), px */
f32 editor_timeline_want_h(void) {
    UwProject *p = E->proj;
    int nv = 0, na = 0, nl = 0;
    for (size_t i = 0; i < uw_vec_len(p->tracks); i++) { if (p->tracks[i].kind == UW_TRACK_VIDEO) nv++; else na++; }
    for (int w = 0; w < UW_REGION_COUNT; w++) nl += (int)uw_vec_len(p->walls[w].layers);
    int rows = nv + na + nl + 3 + (p->bgm_asset[0] ? 1 : 0);
    f32 h = 36 + 22 + 26 + 32.0f * (f32)nv + 26.0f * (f32)na + (p->bgm_asset[0] ? 20 : 0) + 24.0f * (f32)nl + GAP_DP * (f32)rows + (nl ? 4 : 0);
    return DP(42 + RULER_DP + 4 + 10 + h);
}

static f32 row_y(const TlRow *row) { return g_tl.y0 - g_tl.vs + row->y; }

/* ---- geometry of the clip bars ---------------------------------------------------------------------------------- */
/* a playlist clip as drawn: while its edge is dragged the bar follows the pointer (the playlist closes up on release) */
static void v1_range(int i, f64 *bs, f64 *be) {
    UwProject *p = E->proj;
    UwClip *c = &p->clips[i];
    f64 s = project_clip_start(p, i), d = project_clip_duration(p, c);
    *bs = s;
    *be = s + d;
    if (T.id[0] && !strcmp(c->id, T.id)) {
        if (T.kind == TD_V1_TRIM_L) *bs = s + T.delta;
        else if (T.kind == TD_V1_TRIM_R) *be = s + d + T.delta;
    }
}

static UwRect bar_rect(f64 s, f64 e, f32 y, f32 h) {
    f32 x0 = tl_x(s), x1 = tl_x(e);
    x0 = UW_MAX(x0, g_tl.x0 - DP(24));
    x1 = UW_MIN(x1, g_tl.x1 + DP(24));
    return (UwRect){ x0 + 1, y + DP(2), UW_MAX(x1 - x0 - 2, 1.0f), h - DP(4) };
}

static int edge_zone(f32 mx, f32 bx0, f32 bx1) {   /* 0 body, 1 left edge, 2 right edge */
    f32 th = UW_MIN(DP(6), (bx1 - bx0) * 0.33f);
    if (mx <= bx0 + th) return 1;
    if (mx >= bx1 - th) return 2;
    return 0;
}

static UwRect a1_icon_rect(UwRect b) { return (UwRect){ b.x + DP(3), b.y + (b.h - DP(16)) * 0.5f, DP(16), DP(16) }; }

static f64 asset_len(const UwAsset *a) {   /* 0 = unlimited (stills) */
    if (!a || a->type == UW_ASSET_IMAGE || a->info.is_image) return 0;
    return a->info.duration;
}

/* ---- ruler & playhead --------------------------------------------------------------------------------------------- */
static UwRect add_btn_rect(void) { return (UwRect){ g_tl.r.x + DP(6), g_tl.r.y + DP(3), g_tl.head - DP(12), DP(RULER_DP - 6) }; }

static void draw_ruler(UwRect r) {
    uidraw_rect(r, ui_alpha(g_theme.panel2, 0.6f), ui_radius(0));
    static const f64 steps[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600 };
    f64 step = steps[UW_ARRAY_COUNT(steps) - 1];
    for (size_t i = 0; i < UW_ARRAY_COUNT(steps); i++) if (steps[i] * g_tl.pps >= DP(70)) { step = steps[i]; break; }
    int px = (int)DP(10.5f);
    f64 sub = step / 2;
    f64 tmax = tl_t(g_tl.x1);
    uidraw_push_scissor((UwRect){ g_tl.x0 - 1, r.y, g_tl.x1 - g_tl.x0 + 2, r.h });
    for (long long k = (long long)floor(g_tl.t0 / sub); (f64)k * sub <= tmax + sub; k++) {
        if (k < 0) continue;
        f64 t = (f64)k * sub;
        f32 x = roundf(tl_x(t));
        bool major = (k % 2) == 0;
        uidraw_rect((UwRect){ x, r.y + r.h - DP(major ? 8 : 4), 1, DP(major ? 8 : 4) }, g_theme.text3, ui_radius(0));
        if (major) {
            char b[32];
            f64 tt = floor(t * 10 + 0.5) / 10;
            int mi = (int)(tt / 60), si = (int)floor(fmod(tt, 60.0) + 1e-9);
            if (step >= 1) snprintf(b, sizeof b, "%d:%02d", mi, si);
            else snprintf(b, sizeof b, "%d:%02d.%d", mi, si, (int)floor(fmod(tt, 1.0) * 10 + 0.5) % 10);
            uidraw_text(x + DP(3), r.y + DP(12), FONT_REGULAR, px, b, (int)strlen(b), g_theme.text3, 0);
        }
    }
    uidraw_pop_scissor();
}

static void draw_playhead(f32 y_bottom) {
    f32 x = roundf(tl_x(editor_time()));
    if (x < g_tl.x0 - 1 || x > g_tl.x1 + 1) return;
    uidraw_rect((UwRect){ x - DP(1), g_tl.r.y, DP(2), y_bottom - g_tl.r.y }, g_theme.danger, ui_radius(1));
    uidraw_rect((UwRect){ x - DP(6), g_tl.r.y, DP(12), DP(10) }, g_theme.danger, ui_radius(DP(3)));
}

/* ---- bars ---------------------------------------------------------------------------------------------------------- */
static void draw_bar(UwRect b, UwColor col, bool sel, f32 alpha) {
    f32 rad = DP(5);
    uidraw_rect(b, ui_alpha(col, (sel ? 0.46f : 0.26f) * alpha), ui_radius(rad));
    uidraw_border(b, ui_alpha(col, (sel ? 1.0f : 0.62f) * alpha), ui_radius(rad), sel ? DP(1.5f) : 1.0f);
    if (sel && b.w > DP(24)) {   /* trim grips */
        UwColor g = ui_alpha(uw_hex(0xFFFFFF, 1), 0.75f * alpha);
        f32 gh = UW_MIN(b.h * 0.5f, DP(14));
        uidraw_rect((UwRect){ b.x + DP(2.5f), b.y + (b.h - gh) * 0.5f, DP(2), gh }, g, ui_radius(1));
        uidraw_rect((UwRect){ b.x + b.w - DP(4.5f), b.y + (b.h - gh) * 0.5f, DP(2), gh }, g, ui_radius(1));
    }
}

static void bar_text(UwRect b, f32 left, const char *name, const char *right, UwColor c) {
    uidraw_push_scissor((UwRect){ b.x + DP(2), b.y, b.w - DP(4), b.h });
    UwRect tb = { b.x + left, b.y, UW_MAX(b.w - left - DP(6), 1.0f), b.h };
    uidraw_text_box(tb, FONT_MEDIUM, (int)DP(11), name, -1, c, 0);
    if (right && b.w > DP(190)) uidraw_text_box(tb, FONT_REGULAR, (int)DP(10), right, -1, g_theme.text3, 2);
    uidraw_pop_scissor();
}

/* draws the first-frame thumbnail at the left of a bar; returns where the label can start (relative to b.x) */
static f32 draw_thumb(UwRect b, const char *asset) {
    int tw, th;
    ID3D11ShaderResourceView *thumb = editor_thumb(asset, &tw, &th);
    if (!thumb) return DP(8);
    f32 hh = b.h - DP(8), ww = hh * 16.0f / 9.0f;
    uidraw_image((UwRect){ b.x + DP(5), b.y + DP(4), ww, hh }, thumb, 0, 0, 1, 1, 1, ui_radius(DP(3)));
    return DP(5) + ww + DP(6);
}

static void draw_v1_row(const TlRow *row, f32 y) {
    UwProject *p = E->proj;
    size_t n = uw_vec_len(p->clips);
    int px = (int)DP(11);
    if (!n) {
        UwRect hint = { g_tl.x0, y + DP(2), g_tl.x1 - g_tl.x0, row->h - DP(4) };
        uidraw_border(hint, g_theme.border_strong, ui_radius(DP(6)), 1);
        uidraw_text_box(hint, FONT_REGULAR, px, E->pro ? "导入视频，或把素材拖到这里" : "导入或拖入视频文件，自动加入播放列表", -1, g_theme.text3, 1);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        UwClip *c = &p->clips[i];
        f64 bs, be;
        v1_range((int)i, &bs, &be);
        UwRect b = bar_rect(bs, be, y, row->h);
        if (b.x > g_tl.x1 || b.x + b.w < g_tl.x0) continue;
        bool sel = E->sel == SEL_CLIP && !strcmp(E->sel_id, c->id);
        bool moving = T.kind == TD_V1_MOVE && !strcmp(c->id, T.id);
        f32 a = moving ? 0.35f : 1.0f;
        if (T.kind == TD_V1_TRIM_L && !strcmp(c->id, T.id) && T.delta > 0) {   /* the part that will be cut away */
            f64 s0 = project_clip_start(p, (int)i);
            uidraw_rect(bar_rect(s0, s0 + T.delta, y, row->h), ui_alpha(g_theme.danger, 0.18f), ui_radius(DP(5)));
        }
        draw_bar(b, g_theme.wall_center, sel, a);
        const UwAsset *as = project_find_asset(p, c->asset);
        char tb[32];
        fmt_time(be - bs, tb, sizeof tb);
        f32 tx = DP(8);
        if (!E->pro && b.h > DP(40) && b.w > DP(140)) {
            int tw, th;
            ID3D11ShaderResourceView *thumb = editor_thumb(c->asset, &tw, &th);
            if (thumb) {
                f32 hh = b.h - DP(12), ww = hh * 16.0f / 9.0f;
                uidraw_image((UwRect){ b.x + DP(6), b.y + DP(6), ww, hh }, thumb, 0, 0, 1, 1, 1, ui_radius(DP(4)));
                tx += ww + DP(4);
            }
        } else if (E->pro && b.h > DP(28) && b.w > DP(110)) {
            tx = draw_thumb(b, c->asset);
        }
        const char *nm = as && as->name ? as->name : "?";
        if (E->pro) bar_text(b, tx, nm, tb, g_theme.text);
        else {
            uidraw_push_scissor(b);
            f32 ty = b.y + b.h * 0.5f - DP(10);
            uidraw_text_box((UwRect){ b.x + tx, ty, b.w, DP(20) }, FONT_MEDIUM, px, nm, -1, g_theme.text, 0);
            uidraw_text_box((UwRect){ b.x + tx, ty + DP(18), b.w, DP(18) }, FONT_REGULAR, (int)DP(10.5f), tb, -1, g_theme.text3, 0);
            uidraw_pop_scissor();
        }
        if (c->transition == UW_TR_CROSSFADE && (i + 1 < n || p->loop) && n > 1) {
            f32 ox = tl_x(be - c->transition_dur);
            f32 ex = tl_x(be);
            if (ex > g_tl.x0 && ox < g_tl.x1)
                uidraw_rect_grad4((UwRect){ ox, b.y, ex - ox, b.h }, uw_rgba(1, 1, 1, 0), uw_rgba(1, 1, 1, 0.18f), uw_rgba(1, 1, 1, 0), uw_rgba(1, 1, 1, 0.18f), ui_radius(0));
        }
    }
    if (T.kind == TD_V1_MOVE) {   /* ghost following the pointer + where it would land */
        int ci;
        UwClip *c = project_find_clip(p, T.id, &ci);
        if (c) {
            f64 s = project_clip_start(p, ci), d = project_clip_duration(p, c);
            UwRect g = bar_rect(s + T.dt, s + T.dt + d, y, row->h);
            uidraw_rect(g, ui_alpha(g_theme.accent, 0.35f), ui_radius(DP(5)));
            uidraw_border(g, g_theme.accent, ui_radius(DP(5)), DP(1.5f));
            const UwAsset *as = project_find_asset(p, c->asset);
            bar_text(g, DP(8), as && as->name ? as->name : "?", NULL, g_theme.text);
            f32 mx = roundf(tl_x(T.ins_t));
            uidraw_rect((UwRect){ mx - DP(1.5f), y - DP(2), DP(3), row->h + DP(4) }, g_theme.accent, ui_radius(DP(1)));
        }
    }
}

static void draw_a1_row(const TlRow *row, f32 y) {
    UwProject *p = E->proj;
    size_t n = uw_vec_len(p->clips);
    for (size_t i = 0; i < n; i++) {
        UwClip *c = &p->clips[i];
        f64 bs, be;
        v1_range((int)i, &bs, &be);
        UwRect b = bar_rect(bs, be, y, row->h);
        if (b.x > g_tl.x1 || b.x + b.w < g_tl.x0) continue;
        const UwAsset *as = project_find_asset(p, c->asset);
        bool has = as && as->info.has_audio;
        bool sel = E->sel == SEL_CLIP && !strcmp(E->sel_id, c->id);
        f32 a = !has ? 0.25f : (c->muted ? 0.4f : 1.0f);
        if (T.kind == TD_V1_MOVE && !strcmp(c->id, T.id)) a *= 0.5f;
        draw_bar(b, g_theme.success, sel, a);
        if (has) {
            if (fabsf(c->volume - 1.0f) > 0.02f) {   /* level line (100 % = middle, 200 % = top) - only when it is not the default */
                f32 vy = b.y + b.h * (1.0f - UW_CLAMP(c->volume, 0.0f, 2.0f) * 0.5f);
                uidraw_rect((UwRect){ b.x + DP(2), UW_CLAMP(vy, b.y + 1, b.y + b.h - 2), UW_MAX(b.w - DP(4), 1.0f), 1.0f }, ui_alpha(g_theme.success, 0.9f * a), ui_radius(0));
            }
            if (b.w > DP(28)) {
                UwRect ir = a1_icon_rect(b);
                uidraw_text_box(ir, FONT_ICON, (int)DP(12), c->muted ? ICON_VOLUME_X : ICON_VOLUME_2, -1, c->muted ? g_theme.danger : g_theme.text2, 1);
            }
        }
        if (b.w > DP(80)) {
            char tb[40];
            snprintf(tb, sizeof tb, has ? (c->muted ? "已静音" : "音量 %d%%") : "无声音", (int)lroundf(c->volume * 100));
            uidraw_push_scissor(b);
            uidraw_text_box((UwRect){ b.x + DP(22), b.y, b.w - DP(26), b.h }, FONT_REGULAR, (int)DP(10), tb, -1, g_theme.text3, 0);
            uidraw_pop_scissor();
        }
    }
}

static void draw_tc_bar(const TlRow *row, f32 y, const UwTrack *t, const UwTrackClip *c, f32 alpha, bool ghost) {
    UwProject *p = E->proj;
    bool video = t->kind == UW_TRACK_VIDEO;
    UwColor col = video ? g_theme.accent : g_theme.success;
    f64 d = project_tclip_duration(p, c);
    UwRect b = bar_rect(c->start, c->start + d, y, row->h);
    if (b.x > g_tl.x1 || b.x + b.w < g_tl.x0) return;
    bool sel = E->sel == SEL_TCLIP && !strcmp(E->sel_id, c->id);
    if ((video && t->hidden) || (!video && t->muted)) alpha *= 0.5f;
    draw_bar(b, col, sel || ghost, alpha);
    /* fades */
    if (c->fade_in > 0) {
        f32 fx = UW_MIN(tl_x(c->start + c->fade_in), b.x + b.w);
        if (fx > b.x) uidraw_rect_grad4((UwRect){ b.x, b.y, fx - b.x, b.h }, ui_alpha(g_theme.bg, 0.55f), ui_alpha(g_theme.bg, 0), ui_alpha(g_theme.bg, 0.55f), ui_alpha(g_theme.bg, 0), ui_radius(0));
    }
    if (c->fade_out > 0) {
        f32 fx = UW_MAX(tl_x(c->start + d - c->fade_out), b.x);
        if (fx < b.x + b.w) uidraw_rect_grad4((UwRect){ fx, b.y, b.x + b.w - fx, b.h }, ui_alpha(g_theme.bg, 0), ui_alpha(g_theme.bg, 0.55f), ui_alpha(g_theme.bg, 0), ui_alpha(g_theme.bg, 0.55f), ui_radius(0));
    }
    const UwAsset *as = project_find_asset(p, c->asset);
    f32 tx = DP(8);
    if (video && b.h > DP(24) && b.w > DP(90)) tx = draw_thumb(b, c->asset);
    if (!video && !c->muted && b.w > DP(10) && fabsf(c->volume - 1.0f) > 0.02f) {   /* level line */
        f32 vy = b.y + b.h * (1.0f - UW_CLAMP(c->volume, 0.0f, 2.0f) * 0.5f);
        uidraw_rect((UwRect){ b.x + DP(2), UW_CLAMP(vy, b.y + 1, b.y + b.h - 2), UW_MAX(b.w - DP(4), 1.0f), 1.0f }, ui_alpha(col, 0.8f * alpha), ui_radius(0));
    }
    char tb[32];
    fmt_time(d, tb, sizeof tb);
    bar_text(b, tx, as && as->name ? as->name : "?", tb, g_theme.text);
    if (t->locked && b.w > DP(30))
        uidraw_text_box((UwRect){ b.x + b.w - DP(20), b.y + DP(1), DP(16), DP(14) }, FONT_ICON, (int)DP(10), ICON_LOCK, -1, g_theme.text3, 1);
}

static void draw_tc_row(const TlRow *row, f32 y) {
    UwProject *p = E->proj;
    const UwTrack *t = &p->tracks[row->index];
    bool dragging = T.kind == TD_TC_MOVE || T.kind == TD_TC_TRIM_L || T.kind == TD_TC_TRIM_R;
    for (size_t k = 0; k < uw_vec_len(p->tclips); k++) {
        const UwTrackClip *c = &p->tclips[k];
        if (strcmp(c->track, t->id)) continue;
        bool is_drag = dragging && !strcmp(c->id, T.id);
        draw_tc_bar(row, y, t, c, is_drag ? 0.3f : 1.0f, false);
    }
    if (dragging && !strcmp(T.tc.track, t->id)) draw_tc_bar(row, y, t, &T.tc, 1.0f, true);
}

static void draw_bgm_row(const TlRow *row, f32 y) {
    UwProject *p = E->proj;
    UwRect b = bar_rect(0, g_tl.dur, y, row->h);
    draw_bar(b, g_theme.warning, false, 0.8f);
    const UwAsset *as = project_find_asset(p, p->bgm_asset);
    char nm[160];
    snprintf(nm, sizeof nm, "背景音乐 · %s（循环）", as && as->name ? as->name : "?");
    bar_text(b, DP(8), nm, NULL, g_theme.text2);
}

static void draw_layer_row(const TlRow *row, f32 y) {
    UwProject *p = E->proj;
    UwLayer *l = &p->walls[row->wall].layers[row->index];
    f64 s, e;
    project_layer_range(p, l, &s, &e);
    bool whole = !l->anchor_clip[0] && l->end <= l->start;
    UwRect b = bar_rect(s, e, y, row->h);
    bool sel = E->sel == SEL_LAYER && !strcmp(E->sel_id, l->id);
    UwColor col = wall_color(row->wall);
    uidraw_rect(b, ui_alpha(col, whole ? 0.12f : (sel ? 0.4f : 0.25f)), ui_radius(DP(5)));
    uidraw_border(b, ui_alpha(col, sel ? 1.0f : (whole ? 0.35f : 0.6f)), ui_radius(DP(5)), sel ? DP(1.5f) : 1.0f);
    if (l->anim_in != UW_IN_NONE && l->in_dur > 0) {
        f32 ix = tl_x(s + l->in_dur);
        uidraw_rect_grad4((UwRect){ b.x, b.y, UW_MAX(ix - b.x, 0.0f), b.h }, ui_alpha(col, 0.5f), ui_alpha(col, 0), ui_alpha(col, 0.5f), ui_alpha(col, 0), ui_radius(0));
    }
    if (whole && b.w > DP(220)) {
        uidraw_push_scissor(b);
        uidraw_text_box((UwRect){ UW_MAX(b.x, g_tl.x0) + DP(8), b.y, b.w, b.h }, FONT_REGULAR, (int)DP(10), "全程显示 · 拖动两端可设置时间范围", -1, g_theme.text3, 0);
        uidraw_pop_scissor();
    }
}

/* ---- track headers --------------------------------------------------------------------------------------------------- */
static UwRect head_btn(const TlRow *row, f32 y, int k) {   /* k = 0 rightmost: delete, lock, mute, hide */
    f32 sz = DP(18);
    return (UwRect){ g_tl.r.x + g_tl.head - DP(5) - (f32)(k + 1) * DP(20) + DP(2), y + (row->h - sz) * 0.5f, sz, sz };
}

static const char *head_btn_tip(const UwTrack *t, int k) {
    switch (k) {
    case 0: return "删除轨道（含其中的片段）";
    case 1: return t->locked ? "解锁" : "锁定（不能移动或修改其中的片段）";
    case 2: return t->muted ? "取消静音" : "静音这条轨道";
    default: return t->hidden ? "显示画面" : "隐藏画面";
    }
}

static void draw_head_cell(const TlRow *row, f32 y, bool hov) {
    UwProject *p = E->proj;
    const UiMouse *m = ui_mouse();
    UwRect cell = { g_tl.r.x + DP(4), y, g_tl.head - DP(8), row->h };
    uidraw_rect(cell, ui_alpha(g_theme.panel3, hov ? 0.95f : 0.65f), ui_radius(DP(5)));
    char code[24] = "";
    const char *sub = NULL;
    UwColor tick = g_theme.text3;
    const UwTrack *t = NULL;
    switch (row->kind) {
    case ROW_V1: snprintf(code, sizeof code, "V1"); sub = "中墙视频"; tick = g_theme.wall_center; break;
    case ROW_A1: snprintf(code, sizeof code, "A1"); sub = "视频声音"; tick = g_theme.success; break;
    case ROW_BGM: snprintf(code, sizeof code, "BGM"); sub = "背景音乐"; tick = g_theme.warning; break;
    case ROW_VT:
    case ROW_AT:
        t = &p->tracks[row->index];
        snprintf(code, sizeof code, "%c%d", t->kind == UW_TRACK_VIDEO ? 'V' : 'A', project_track_number(p, t));
        sub = t->name[0] ? t->name : NULL;
        tick = t->kind == UW_TRACK_VIDEO ? g_theme.accent : g_theme.success;
        break;
    case ROW_LAYER: {
        UwLayer *l = &p->walls[row->wall].layers[row->index];
        snprintf(code, sizeof code, "%s", l->name ? l->name : "图层");
        tick = wall_color(row->wall);
        break; }
    default: break;
    }
    uidraw_rect((UwRect){ cell.x + DP(3), y + (row->h - DP(row->kind == ROW_LAYER ? 8 : 12)) * 0.5f, DP(3), DP(row->kind == ROW_LAYER ? 8 : 12) }, tick, ui_radius(1));
    f32 right = cell.x + cell.w - DP(4);
    if (t) {
        bool vid = t->kind == UW_TRACK_VIDEO;
        for (int k = 0; k < (vid ? 4 : 3); k++) {
            bool active = (k == 1 && t->locked) || (k == 2 && t->muted) || (k == 3 && t->hidden);
            if (!hov && !active) continue;
            UwRect br = head_btn(row, y, k);
            bool over = pt_in(br, m->x, m->y);
            const char *ic = k == 0 ? ICON_X : k == 1 ? (t->locked ? ICON_LOCK : ICON_LOCK_OPEN) : k == 2 ? (t->muted ? ICON_VOLUME_X : ICON_VOLUME_2) : (t->hidden ? ICON_EYE_OFF : ICON_EYE);
            UwColor c = active ? (k == 1 ? g_theme.warning : g_theme.danger) : g_theme.text2;
            if (over) {
                uidraw_rect(br, ui_alpha(g_theme.text, 0.12f), ui_radius(DP(4)));
                snprintf(g_tip, sizeof g_tip, "%s", head_btn_tip(t, k));
                g_tip_x = m->x;
                g_tip_y = br.y;
            }
            uidraw_text_box(br, FONT_ICON, (int)DP(12.5f), ic, -1, over ? g_theme.text : c, 1);
            right = UW_MIN(right, br.x - DP(2));
        }
    }
    f32 tx = cell.x + DP(10);
    uidraw_push_scissor((UwRect){ tx, y, UW_MAX(right - tx, 1.0f), row->h });
    if (row->kind == ROW_LAYER) {
        uidraw_text_box((UwRect){ tx, y, right - tx + DP(40), row->h }, FONT_REGULAR, (int)DP(10.5f), code, -1, g_theme.text2, 0);
    } else if (sub && row->h >= DP(28)) {
        uidraw_text_box((UwRect){ tx, y + DP(2), right - tx, row->h * 0.5f }, FONT_SEMIBOLD, (int)DP(11), code, -1, g_theme.text, 0);
        uidraw_text_box((UwRect){ tx, y + row->h * 0.5f - DP(1), right - tx, row->h * 0.5f }, FONT_REGULAR, (int)DP(10), sub, -1, g_theme.text3, 0);
    } else {
        uidraw_text_box((UwRect){ tx, y, right - tx, row->h }, FONT_SEMIBOLD, (int)DP(11), code, -1, g_theme.text, 0);
        if (sub) {
            f32 cw = font_measure(FONT_SEMIBOLD, (int)DP(11), code, (int)strlen(code), 0) + DP(6);
            uidraw_text_box((UwRect){ tx + cw, y, right - tx - cw, row->h }, FONT_REGULAR, (int)DP(10), sub, -1, g_theme.text3, 0);
        }
    }
    uidraw_pop_scissor();
}

/* ---- dropping an asset from the left panel -------------------------------------------------------------------------- */
typedef struct DropT { bool inside, valid; int row, mode; f64 t; int v1_index; f64 dur; char why[96]; } DropT;   /* mode 0 playlist, 1 track, 2 new track */

static f64 snap_start(f64 start, f64 len, const char *skip_tc, const char *skip_clip);

static DropT drop_target(f32 mx, f32 my) {
    DropT d;
    memset(&d, 0, sizeof d);
    d.row = -1;
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, AD.asset);
    if (!a || !pt_in(g_tl.r, mx, my) || my < g_tl.y0) return d;
    d.inside = true;
    bool video = a->type == UW_ASSET_VIDEO, image = a->type == UW_ASSET_IMAGE, audio = a->type == UW_ASSET_AUDIO || (video && a->info.has_audio);
    d.dur = asset_len(a);
    if (d.dur <= 0) d.dur = 5;
    d.t = UW_MAX(0.0, tl_t(UW_MAX(mx, g_tl.x0)));
    if (!(ui_mods() & UW_MOD_SHIFT)) d.t = UW_MAX(0.0, snap_start(d.t, d.dur, NULL, NULL));
    for (int k = 0; k < g_nrows; k++) {
        f32 y = row_y(&g_rows[k]);
        if (my >= y && my < y + g_rows[k].h + DP(GAP_DP)) { d.row = k; break; }
    }
    if (d.row < 0) {   /* below everything: a new track */
        d.mode = 2;
        d.valid = video || image || audio;
        return d;
    }
    const TlRow *row = &g_rows[d.row];
    switch (row->kind) {
    case ROW_V1:
    case ROW_A1:
        if (video && row->kind == ROW_V1) {
            d.mode = 0;
            d.valid = true;
            int idx = 0;
            for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
                f64 cs = project_clip_start(p, (int)i), cd = project_clip_duration(p, &p->clips[i]);
                if (cs + cd * 0.5 < tl_t(mx)) idx = (int)i + 1;
            }
            d.v1_index = idx;
        } else if (row->kind == ROW_A1 && audio) {
            d.valid = true;
            d.mode = 2;                       /* no audio track yet: make one */
            for (int k = 0; k < g_nrows; k++) if (g_rows[k].kind == ROW_AT) { d.row = k; d.mode = 1; break; }
        } else snprintf(d.why, sizeof d.why, "%s", image ? "图片放到视频轨 (V2..)" : "这里只能放视频");
        break;
    case ROW_VT:
        d.mode = 1;
        d.valid = video || image;
        if (!d.valid) snprintf(d.why, sizeof d.why, "音频请放到音轨");
        break;
    case ROW_AT:
        d.mode = 1;
        d.valid = audio;
        if (!d.valid) snprintf(d.why, sizeof d.why, "音轨只能放音频或带声音的视频");
        break;
    case ROW_NEW:
        d.mode = 2;
        d.valid = video || image || audio;
        break;
    default:
        snprintf(d.why, sizeof d.why, "拖到视频轨 / 音轨上");
        break;
    }
    return d;
}

static void draw_drop_preview(void) {
    if (!AD.active) return;
    const UiMouse *m = ui_mouse();
    DropT d = drop_target(m->x, m->y);
    if (!d.inside) return;
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, AD.asset);
    if (!a) return;
    UwColor col = d.valid ? g_theme.accent : g_theme.danger;
    if (d.row >= 0) {
        const TlRow *row = &g_rows[d.row];
        f32 y = row_y(row);
        uidraw_rect((UwRect){ g_tl.x0, y, g_tl.x1 - g_tl.x0, row->h }, ui_alpha(col, 0.10f), ui_radius(DP(4)));
        if (d.valid && d.mode == 0) {
            f64 ins = 0;
            size_t n = uw_vec_len(p->clips);
            if (d.v1_index > 0 && (size_t)d.v1_index <= n) {
                int j = d.v1_index - 1;
                ins = project_clip_start(p, j) + project_clip_duration(p, &p->clips[j]);
            }
            uidraw_rect((UwRect){ roundf(tl_x(ins)) - DP(1.5f), y - DP(2), DP(3), row->h + DP(4) }, g_theme.accent, ui_radius(DP(1)));
        } else if (d.valid && d.mode == 1) {
            UwRect g = bar_rect(d.t, d.t + d.dur, y, row->h);
            uidraw_rect(g, ui_alpha(col, 0.35f), ui_radius(DP(5)));
            uidraw_border(g, col, ui_radius(DP(5)), DP(1.5f));
        } else if (d.valid && d.mode == 2 && row->kind == ROW_NEW) {
            uidraw_border((UwRect){ g_tl.x0, y, g_tl.x1 - g_tl.x0, row->h }, col, ui_radius(DP(5)), DP(1.5f));
        }
        if (row->kind == ROW_NEW) {
            const char *msg = a->type == UW_ASSET_AUDIO ? "松开创建新的音轨" : "松开创建新的视频轨";
            uidraw_text_box((UwRect){ g_tl.x0, y, g_tl.x1 - g_tl.x0, row->h }, FONT_MEDIUM, (int)DP(11), msg, -1, col, 1);
        }
    }
    if (!d.valid && d.why[0]) {
        snprintf(g_tip, sizeof g_tip, "%s", d.why);
        g_tip_x = m->x;
        g_tip_y = m->y - DP(8);
    }
}

static void draw_tip(void) {
    if (!g_tip[0]) return;
    int px = (int)DP(11);
    f32 w = font_measure(FONT_REGULAR, px, g_tip, (int)strlen(g_tip), 0) + DP(16), h = DP(22);
    f32 x = UW_CLAMP(g_tip_x - w * 0.5f, g_tl.r.x + 2, g_tl.r.x + g_tl.r.w - w - 2), y = g_tip_y - h - DP(4);
    if (y < g_tl.r.y) y = g_tip_y + DP(24);
    UwRect r = { x, y, w, h };
    uidraw_shadow(r, g_theme.shadow, DP(6), DP(8), 0, 0, DP(2));
    uidraw_rect(r, g_theme.panel3, ui_radius(DP(6)));
    uidraw_border(r, g_theme.border_strong, ui_radius(DP(6)), 1);
    uidraw_text_box(r, FONT_REGULAR, px, g_tip, -1, g_theme.text, 1);
}

static void draw_scrollbars(void) {
    f32 w = g_tl.x1 - g_tl.x0;
    if (E->pro && g_tl.pps > g_tl.fit_pps * 1.02f) {
        f32 th = DP(5), y = g_tl.r.y + g_tl.r.h - th - DP(1);
        uidraw_rect((UwRect){ g_tl.x0, y, w, th }, ui_alpha(g_theme.text, 0.06f), ui_radius(th));
        f32 tw = UW_CLAMP((f32)((w / g_tl.pps) / g_tl.span) * w, DP(24), w);
        f32 tx = g_tl.x0 + (f32)(g_tl.t0 / g_tl.span) * w;
        tx = UW_MIN(tx, g_tl.x0 + w - tw);
        uidraw_rect((UwRect){ tx, y, tw, th }, ui_alpha(g_theme.text, T.kind == TD_HSCROLL ? 0.45f : 0.28f), ui_radius(th));
    }
    f32 vh = g_tl.y1 - g_tl.y0;
    if (E->pro && g_content_h > vh + 1) {
        f32 th = DP(4), x = g_tl.r.x + g_tl.r.w - th - DP(2);
        f32 tl = UW_CLAMP(vh / g_content_h, 0.1f, 1.0f) * vh;
        f32 ty = g_tl.y0 + (g_content_h > vh ? g_tl.vs / (g_content_h - vh) : 0) * (vh - tl);
        uidraw_rect((UwRect){ x, ty, th, tl }, ui_alpha(g_theme.text, 0.28f), ui_radius(th));
    }
}

/* ---- paint ------------------------------------------------------------------------------------------------------------ */
static void tl_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    UwProject *p = E->proj;
    tl_view_update(r);
    r = g_tl.r;
    tl_build_rows();
    tl_clamp_vs();
    const UiMouse *m = ui_mouse();
    g_tip[0] = 0;
    uidraw_push_scissor(r);
    draw_ruler((UwRect){ r.x, r.y, r.w, DP(RULER_DP) });
    if (E->pro) {
        UwRect ab = add_btn_rect();
        bool over = pt_in(ab, m->x, m->y);
        uidraw_rect(ab, over ? g_theme.accent_soft : ui_alpha(g_theme.panel3, 0.9f), ui_radius(DP(5)));
        uidraw_border(ab, ui_alpha(g_theme.accent, over ? 0.7f : 0.3f), ui_radius(DP(5)), 1);
        uidraw_text_box((UwRect){ ab.x, ab.y, ab.w, ab.h }, FONT_MEDIUM, (int)DP(10.5f), "+ 添加轨道", -1, over ? g_theme.accent_text : g_theme.text2, 1);
    }
    UwRect area = { r.x, g_tl.y0 - DP(2), r.w, g_tl.y1 - g_tl.y0 + DP(2) };
    UwRect lane_clip = { g_tl.x0 - 1, area.y, g_tl.x1 - g_tl.x0 + 2, area.h };
    uidraw_push_scissor(area);
    int hov_row = -1;
    if (E->pro && m->x >= r.x && m->x < g_tl.x0 && m->y >= g_tl.y0 && m->y < g_tl.y1)
        for (int k = 0; k < g_nrows; k++) { f32 y = row_y(&g_rows[k]); if (m->y >= y && m->y < y + g_rows[k].h) hov_row = k; }
    /* lanes */
    uidraw_push_scissor(lane_clip);
    for (int k = 0; k < g_nrows; k++) {
        const TlRow *row = &g_rows[k];
        f32 y = row_y(row);
        if (y + row->h < g_tl.y0 - DP(2) || y > g_tl.y1) continue;
        if (E->pro && row->kind != ROW_LAYER && row->kind != ROW_NEW)
            uidraw_rect((UwRect){ g_tl.x0, y, g_tl.x1 - g_tl.x0, row->h }, ui_alpha(g_theme.panel2, 0.42f), ui_radius(DP(4)));
        switch (row->kind) {
        case ROW_V1: draw_v1_row(row, y); break;
        case ROW_A1: draw_a1_row(row, y); break;
        case ROW_VT:
        case ROW_AT: draw_tc_row(row, y); break;
        case ROW_BGM: draw_bgm_row(row, y); break;
        case ROW_LAYER: draw_layer_row(row, y); break;
        case ROW_NEW: if (!AD.active) break; uidraw_border((UwRect){ g_tl.x0, y, g_tl.x1 - g_tl.x0, row->h }, g_theme.border_strong, ui_radius(DP(5)), 1); break;
        }
    }
    draw_drop_preview();
    if (g_snap_on && (T.kind == TD_TC_MOVE || T.kind == TD_TC_TRIM_L || T.kind == TD_TC_TRIM_R))
        uidraw_rect((UwRect){ roundf(tl_x(g_snap_t)) - 0.5f, g_tl.y0, DP(1.5f), g_tl.y1 - g_tl.y0 }, ui_alpha(g_theme.accent, 0.9f), ui_radius(0));
    uidraw_pop_scissor();
    /* headers */
    if (E->pro) {
        for (int k = 0; k < g_nrows; k++) {
            const TlRow *row = &g_rows[k];
            if (row->kind == ROW_NEW) continue;
            f32 y = row_y(row);
            if (y + row->h < g_tl.y0 - DP(2) || y > g_tl.y1) continue;
            draw_head_cell(row, y, k == hov_row);
        }
    }
    uidraw_pop_scissor();
    f32 bottom = UW_MIN(g_tl.y0 - g_tl.vs + g_content_h + DP(4), g_tl.y1);
    uidraw_push_scissor((UwRect){ g_tl.x0 - DP(8), r.y, g_tl.x1 - g_tl.x0 + DP(16), r.h });
    draw_playhead(UW_MAX(bottom, r.y + DP(RULER_DP)));
    uidraw_pop_scissor();
    draw_scrollbars();
    draw_tip();
    uidraw_pop_scissor();
}

/* ---- hit testing -------------------------------------------------------------------------------------------------------- */
enum { H_NONE, H_RULER, H_ADD, H_HEAD, H_LANE, H_V1, H_A1, H_A1_MUTE, H_TCLIP, H_LAYER };
typedef struct TlHit { int kind, row, zone, idx, btn; } TlHit;

static TlHit tl_hit(f32 mx, f32 my) {
    TlHit h = { H_NONE, -1, 0, -1, -1 };
    UwProject *p = E->proj;
    if (!pt_in(g_tl.r, mx, my)) return h;
    if (my < g_tl.r.y + DP(RULER_DP)) {
        h.kind = H_RULER;
        if (E->pro && mx < g_tl.x0) h.kind = pt_in(add_btn_rect(), mx, my) ? H_ADD : H_NONE;
        return h;
    }
    if (my < g_tl.y0 - DP(2) || my >= g_tl.y1) {
        /* the strip under the rows: horizontal scrollbar */
        if (E->pro && my >= g_tl.y1 && mx >= g_tl.x0 && g_tl.pps > g_tl.fit_pps * 1.02f) { h.kind = H_RULER; h.zone = 3; }
        return h;
    }
    for (int k = 0; k < g_nrows; k++) {
        f32 y = row_y(&g_rows[k]);
        if (my >= y && my < y + g_rows[k].h) { h.row = k; break; }
    }
    h.kind = H_LANE;
    if (h.row < 0) return h;
    const TlRow *row = &g_rows[h.row];
    f32 y = row_y(row);
    if (mx < g_tl.x0) {
        h.kind = H_HEAD;
        if (row->kind == ROW_VT || row->kind == ROW_AT) {
            const UwTrack *t = &p->tracks[row->index];
            int nb = t->kind == UW_TRACK_VIDEO ? 4 : 3;
            for (int k = 0; k < nb; k++) if (pt_in(head_btn(row, y, k), mx, my)) { h.btn = k; break; }
        }
        return h;
    }
    switch (row->kind) {
    case ROW_V1:
    case ROW_A1:
        for (int i = (int)uw_vec_len(p->clips) - 1; i >= 0; i--) {
            f64 bs, be;
            v1_range(i, &bs, &be);
            f32 x0 = tl_x(bs), x1 = tl_x(be);
            if (mx < x0 || mx > x1) continue;
            h.idx = i;
            if (row->kind == ROW_V1) { h.kind = H_V1; h.zone = E->pro ? edge_zone(mx, x0, x1) : 0; }
            else {
                h.kind = H_A1;
                UwRect b = bar_rect(bs, be, y, row->h);
                if (b.w > DP(28) && pt_in(a1_icon_rect(b), mx, my)) h.kind = H_A1_MUTE;
            }
            return h;
        }
        break;
    case ROW_VT:
    case ROW_AT: {
        const UwTrack *t = &p->tracks[row->index];
        for (int i = (int)uw_vec_len(p->tclips) - 1; i >= 0; i--) {
            const UwTrackClip *c = &p->tclips[i];
            if (strcmp(c->track, t->id)) continue;
            f32 x0 = tl_x(c->start), x1 = tl_x(c->start + project_tclip_duration(p, c));
            if (mx < x0 || mx > x1) continue;
            h.kind = H_TCLIP;
            h.idx = i;
            h.zone = edge_zone(mx, x0, x1);
            return h;
        }
        break; }
    case ROW_LAYER: {
        UwLayer *l = &p->walls[row->wall].layers[row->index];
        f64 s, e;
        project_layer_range(p, l, &s, &e);
        h.kind = H_LAYER;
        h.idx = row->index;
        f32 xs = tl_x(s), xe = tl_x(e);
        bool whole = !l->anchor_clip[0] && l->end <= l->start;
        if (fabsf(mx - xs) < DP(6)) h.zone = 1;
        else if (fabsf(mx - xe) < DP(6)) h.zone = 2;
        else if (mx > xs && mx < xe && !whole) h.zone = 0;
        else h.zone = -1;   /* outside the bar: just selects / scrubs */
        return h;
    }
    default: break;
    }
    return h;
}

/* ---- snapping --------------------------------------------------------------------------------------------------------------- */
/* Snap a clip's start (and, for len > 0, its end) to the playhead, 0 and the edges of other clips; otherwise to the grid. */
static f64 snap_start(f64 start, f64 len, const char *skip_tc, const char *skip_clip) {
    g_snap_on = false;
    if (ui_mods() & UW_MOD_SHIFT) return start;
    UwProject *p = E->proj;
    f64 cand[520];
    int nc = 0;
    cand[nc++] = 0;
    cand[nc++] = editor_time();
    for (size_t i = 0; i < uw_vec_len(p->clips) && nc < 500; i++) {
        if (skip_clip && !strcmp(p->clips[i].id, skip_clip)) continue;
        f64 s = project_clip_start(p, (int)i);
        cand[nc++] = s;
        cand[nc++] = s + project_clip_duration(p, &p->clips[i]);
    }
    for (size_t i = 0; i < uw_vec_len(p->tclips) && nc < 510; i++) {
        const UwTrackClip *c = &p->tclips[i];
        if (skip_tc && !strcmp(c->id, skip_tc)) continue;
        cand[nc++] = c->start;
        cand[nc++] = c->start + project_tclip_duration(p, c);
    }
    f64 best = DP(8) / g_tl.pps, res = start;
    bool found = false;
    for (int i = 0; i < nc; i++) {
        f64 d1 = fabs(cand[i] - start);
        if (d1 < best) { best = d1; res = cand[i]; g_snap_t = cand[i]; found = true; }
        if (len > 0) {
            f64 d2 = fabs(cand[i] - (start + len));
            if (d2 < best) { best = d2; res = cand[i] - len; g_snap_t = cand[i]; found = true; }
        }
    }
    if (found) { g_snap_on = true; return res; }
    f64 g = tl_grid();
    return floor(start / g + 0.5) * g;
}

/* ---- actions ------------------------------------------------------------------------------------------------------------------ */
static void head_button(const TlRow *row, int btn) {
    UwTrack *t = project_find_track(E->proj, row->track, NULL);
    if (!t) return;
    switch (btn) {
    case 0:
        editor_delete_track(t->id);
        ui_toast(UI_TOAST_INFO, "已删除轨道（Ctrl+Z 可撤销）");
        break;
    case 1: t->locked = !t->locked; editor_changed(false); break;
    case 2: t->muted = !t->muted; editor_changed(false); break;
    case 3: t->hidden = !t->hidden; editor_changed(false); break;
    }
    editor_commit();
}

static void edge_autoscroll(f32 mx) {
    if (!E->pro || g_tl.pps <= g_tl.fit_pps * 1.001f) return;
    f32 edge = DP(30);
    f32 k = 0;
    if (mx > g_tl.x1 - edge) k = (mx - (g_tl.x1 - edge)) / edge;
    else if (mx < g_tl.x0 + edge) k = -((g_tl.x0 + edge) - mx) / edge;
    if (k == 0) return;
    E->tl_scroll += (f32)(UW_CLAMP(k, -1.5f, 1.5f) * DP(9) / g_tl.pps);
    if (E->tl_scroll < 0) E->tl_scroll = 0;
    ui_request_redraw();
}

static void tc_begin(const UwTrackClip *c) {
    T.tc0 = *c;
    T.tc = *c;
    snprintf(T.id, UW_ID_LEN, "%s", c->id);
    g_span_freeze = g_tl.span;
}

static void tc_update(const UiMouse *m) {
    UwProject *p = E->proj;
    const UwTrackClip *o = &T.tc0;
    const UwAsset *as = project_find_asset(p, o->asset);
    f64 d0 = project_tclip_duration(p, o);
    f64 dt = (f64)(m->x - T.mx0) / g_tl.pps;
    T.tc = *o;
    if (T.kind == TD_TC_MOVE) {
        f64 ns = snap_start(o->start + dt, d0, o->id, NULL);
        T.tc.start = UW_MAX(0.0, ns);
        /* drag onto another track of the same kind */
        const UwTrack *cur = project_find_track(p, o->track, NULL);
        for (int k = 0; k < g_nrows && cur; k++) {
            const TlRow *row = &g_rows[k];
            if ((row->kind != ROW_VT && row->kind != ROW_AT)) continue;
            f32 y = row_y(row);
            if (m->y < y - DP(1) || m->y >= y + row->h + DP(1)) continue;
            const UwTrack *t = &p->tracks[row->index];
            if (t->kind == cur->kind && !t->locked) snprintf(T.tc.track, UW_ID_LEN, "%s", t->id);
            break;
        }
    } else if (T.kind == TD_TC_TRIM_L) {
        f64 ns = snap_start(o->start + dt, 0, o->id, NULL);
        f64 delta = ns - o->start;
        delta = UW_MAX(delta, -UW_MIN(o->in, o->start));
        delta = UW_MIN(delta, d0 - 0.1);
        T.tc.start = o->start + delta;
        T.tc.in = o->in + delta;
        if (T.tc.out > 0 && T.tc.out <= T.tc.in + 0.05) T.tc.out = T.tc.in + 0.1;
        T.tc.fade_in = UW_MIN((f64)o->fade_in, d0 - delta);
    } else {   /* TRIM_R */
        f64 ne = snap_start(o->start + d0 + dt, 0, o->id, NULL);
        f64 nd = UW_MAX(ne - o->start, 0.1);
        f64 al = asset_len(as);
        if (al > 0) nd = UW_MIN(nd, al - o->in);
        nd = UW_MAX(nd, 0.1);
        T.tc.out = o->in + nd;
        T.tc.fade_out = UW_MIN((f64)o->fade_out, nd);
    }
}

static void v1_trim_update(const UiMouse *m) {
    UwProject *p = E->proj;
    int ci;
    UwClip *c = project_find_clip(p, T.id, &ci);
    if (!c) return;
    const UwAsset *as = project_find_asset(p, c->asset);
    f64 s = project_clip_start(p, ci), d = project_clip_duration(p, c);
    f64 dt = (f64)(m->x - T.mx0) / g_tl.pps;
    f64 g = tl_grid();
    if (ui_mods() & UW_MOD_SHIFT) g = 0.001;
    f64 delta;
    if (T.kind == TD_V1_TRIM_L) {
        delta = floor((s + dt) / g + 0.5) * g - s;
        delta = UW_MAX(delta, -c->in);
        delta = UW_MIN(delta, d - 0.1);
    } else {
        delta = floor((s + d + dt) / g + 0.5) * g - (s + d);
        delta = UW_MAX(delta, 0.1 - d);
        f64 al = asset_len(as);
        if (al > 0) delta = UW_MIN(delta, al - (c->in + d));
    }
    T.delta = delta;
}

static void v1_move_update(const UiMouse *m) {
    UwProject *p = E->proj;
    int ci;
    UwClip *c = project_find_clip(p, T.id, &ci);
    if (!c) return;
    f64 s = project_clip_start(p, ci), d = project_clip_duration(p, c);
    T.dt = (f64)(m->x - T.mx0) / g_tl.pps;
    f64 gc = s + T.dt + d * 0.5;
    int target = 0, k = 0;
    f64 ins = 0, last_end = 0;
    bool placed = false;
    for (int j = 0; j < (int)uw_vec_len(p->clips); j++) {
        if (j == ci) continue;
        f64 cs = project_clip_start(p, j), cd = project_clip_duration(p, &p->clips[j]);
        if (cs + cd * 0.5 < gc) target++;
        if (k == target && !placed && cs + cd * 0.5 >= gc) { ins = cs; placed = true; }
        last_end = cs + cd;
        k++;
    }
    if (!placed) ins = last_end;
    T.target = target;
    T.ins_t = ins;
}

static void finish_drag(void) {
    UwProject *p = E->proj;
    switch (T.kind) {
    case TD_LAYER_START: case TD_LAYER_END: case TD_LAYER_BODY:
        editor_commit();
        break;
    case TD_V1_PEND:
        editor_seek(UW_CLAMP(T.t_press, 0.0, g_tl.dur));
        break;
    case TD_V1_TRIM_L: case TD_V1_TRIM_R: {
        UwClip *c = project_find_clip(p, T.id, NULL);
        if (c && fabs(T.delta) > 1e-6) {
            f64 d = project_clip_duration(p, c);
            const UwAsset *as = project_find_asset(p, c->asset);
            if (T.kind == TD_V1_TRIM_L) c->in = c->in + T.delta;
            else {
                f64 out = c->in + d + T.delta;
                f64 al = asset_len(as);
                c->out = (al > 0 && out >= al - 1e-3) ? 0 : out;
            }
            editor_changed(true);
            editor_commit();
        }
        break; }
    case TD_V1_MOVE: {
        int ci;
        if (project_find_clip(p, T.id, &ci) && T.target != ci) { editor_move_clip(T.id, T.target); editor_commit(); }
        break; }
    case TD_TC_MOVE: case TD_TC_TRIM_L: case TD_TC_TRIM_R: {
        UwTrackClip *c = project_find_tclip(p, T.id, NULL);
        if (c && memcmp(&T.tc, c, sizeof *c) != 0) {
            *c = T.tc;
            editor_changed(true);
            editor_commit();
        }
        break; }
    default: break;
    }
    T.kind = TD_NONE;
    T.id[0] = 0;
    g_span_freeze = 0;
    g_snap_on = false;
}

static void press(const TlHit *h, const UiMouse *m) {
    UwProject *p = E->proj;
    T.kind = TD_NONE;
    T.id[0] = 0;
    T.mx0 = m->x;
    T.my0 = m->y;
    T.t_press = tl_t(m->x);
    T.delta = T.dt = 0;
    const TlRow *row = h->row >= 0 ? &g_rows[h->row] : NULL;
    switch (h->kind) {
    case H_ADD: {
        UwRect ab = add_btn_rect();
        ui_popup_open_at("tl-add", ab.x, ab.y + ab.h + DP(4));
        break; }
    case H_RULER:
        if (h->zone == 3) {   /* horizontal scrollbar */
            T.kind = TD_HSCROLL;
            T.scroll0 = g_tl.t0;
            f32 w = g_tl.x1 - g_tl.x0;
            E->tl_scroll = (f32)(((m->x - g_tl.x0) / w) * g_tl.span - (w / g_tl.pps) * 0.5);
        } else T.kind = TD_SEEK;
        break;
    case H_HEAD:
        if (!row) break;
        if (h->btn >= 0) head_button(row, h->btn);
        else if (row->kind == ROW_LAYER) { editor_select(SEL_LAYER, (UwWallId)row->wall, p->walls[row->wall].layers[row->index].id); E->sel_from_list = true; }
        break;
    case H_V1: {
        UwClip *c = &p->clips[h->idx];
        editor_select(SEL_CLIP, UW_WALL_CENTER, c->id);
        snprintf(T.id, UW_ID_LEN, "%s", c->id);
        if (!E->pro) { T.kind = TD_SEEK; break; }
        if (h->zone == 1) T.kind = TD_V1_TRIM_L;
        else if (h->zone == 2) T.kind = TD_V1_TRIM_R;
        else T.kind = TD_V1_PEND;
        break; }
    case H_A1: {
        editor_select(SEL_CLIP, UW_WALL_CENTER, p->clips[h->idx].id);
        T.kind = TD_SEEK;
        break; }
    case H_A1_MUTE: {
        UwClip *c = &p->clips[h->idx];
        editor_select(SEL_CLIP, UW_WALL_CENTER, c->id);
        c->muted = !c->muted;
        editor_changed(false);
        editor_commit();
        break; }
    case H_TCLIP: {
        UwTrackClip *c = &p->tclips[h->idx];
        editor_select(SEL_TCLIP, UW_WALL_CENTER, c->id);
        const UwTrack *t = project_find_track(p, c->track, NULL);
        if (!t || t->locked) break;
        T.kind = h->zone == 1 ? TD_TC_TRIM_L : h->zone == 2 ? TD_TC_TRIM_R : TD_TC_MOVE;
        tc_begin(c);
        break; }
    case H_LAYER: {
        if (!row) break;
        UwLayer *l = &p->walls[row->wall].layers[row->index];
        editor_select(SEL_LAYER, (UwWallId)row->wall, l->id);
        E->sel_from_list = true;
        if (editor_region_locked((UwWallId)row->wall) || h->zone < 0) { T.kind = TD_SEEK; break; }
        f64 ls, le;
        project_layer_range(p, l, &ls, &le);
        snprintf(T.id, UW_ID_LEN, "%s", l->id);
        T.t0 = ls;
        T.t1 = le;
        T.kind = h->zone == 1 ? TD_LAYER_START : h->zone == 2 ? TD_LAYER_END : TD_LAYER_BODY;
        break; }
    case H_LANE:
    case H_NONE:
    default:
        T.kind = h->kind == H_NONE ? TD_NONE : TD_SEEK;
        break;
    }
}

static void drag_update(const UiMouse *m) {
    UwProject *p = E->proj;
    bool shift = (ui_mods() & UW_MOD_SHIFT) != 0;
    switch (T.kind) {
    case TD_SEEK: {
        f64 t = UW_CLAMP(tl_t(m->x), 0.0, g_tl.dur);
        if (!shift) { f64 g = tl_grid(); t = floor(t / g + 0.5) * g; }
        editor_seek(UW_CLAMP(t, 0.0, g_tl.dur));
        ui_set_cursor(3);
        edge_autoscroll(m->x);
        break; }
    case TD_HSCROLL: {
        f32 w = g_tl.x1 - g_tl.x0;
        E->tl_scroll = (f32)(((m->x - g_tl.x0) / w) * g_tl.span - (w / g_tl.pps) * 0.5);
        ui_request_redraw();
        break; }
    case TD_LAYER_START: case TD_LAYER_END: case TD_LAYER_BODY: {
        f64 t = UW_CLAMP(tl_t(m->x), 0.0, g_tl.dur);
        if (!shift) { f64 g = tl_grid(); t = floor(t / g + 0.5) * g; }
        UwWallId w;
        UwLayer *l = project_find_layer(p, T.id, &w, NULL);
        if (!l) break;
        f64 base = 0;
        if (l->anchor_clip[0]) { int ci; if (project_find_clip(p, l->anchor_clip, &ci)) base = project_clip_start(p, ci); }
        f64 ns = T.t0, ne = T.t1;
        if (T.kind == TD_LAYER_START) ns = UW_MIN(t, T.t1 - 0.1);
        else if (T.kind == TD_LAYER_END) ne = UW_MAX(t, T.t0 + 0.1);
        else { f64 dt = (f64)(m->x - T.mx0) / g_tl.pps; ns = UW_MAX(0.0, T.t0 + dt); ne = ns + (T.t1 - T.t0); }
        l->start = ns - base;
        l->end = ne - base;
        editor_changed(false);
        ui_set_cursor(3);
        edge_autoscroll(m->x);
        break; }
    case TD_V1_PEND:
        if (fabsf(m->x - T.mx0) > DP(5)) {
            if (uw_vec_len(p->clips) >= 2) { T.kind = TD_V1_MOVE; v1_move_update(m); }
            else T.kind = TD_SEEK;
        }
        break;
    case TD_V1_MOVE:
        v1_move_update(m);
        ui_set_cursor(5);
        edge_autoscroll(m->x);
        break;
    case TD_V1_TRIM_L: case TD_V1_TRIM_R:
        v1_trim_update(m);
        ui_set_cursor(3);
        break;
    case TD_TC_MOVE: case TD_TC_TRIM_L: case TD_TC_TRIM_R:
        tc_update(m);
        ui_set_cursor(T.kind == TD_TC_MOVE ? 5 : 3);
        edge_autoscroll(m->x);
        break;
    default: break;
    }
    ui_request_redraw();
}

/* ---- asset dragging (left panel -> timeline) ------------------------------------------------------------------------------------ */
void editor_asset_drag_press(const char *asset_id) {
    snprintf(AD.asset, UW_ID_LEN, "%s", asset_id);
    AD.px = ui_mouse()->x;
    AD.py = ui_mouse()->y;
    AD.pressed = true;
    AD.active = false;
}

void editor_asset_drag_hold(const char *asset_id) {
    if (!AD.pressed || strcmp(AD.asset, asset_id)) return;
    const UiMouse *m = ui_mouse();
    if (!AD.active && hypotf(m->x - AD.px, m->y - AD.py) > DP(7)) AD.active = true;
    if (AD.active) { ui_request_redraw(); ui_set_cursor(5); }
}

bool editor_asset_dragging(void) { return AD.active; }

static void asset_drop(f32 mx, f32 my) {
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, AD.asset);
    if (!a) return;
    DropT d = drop_target(mx, my);
    if (!d.inside) return;
    if (!d.valid) {
        if (d.why[0]) ui_toast(UI_TOAST_WARNING, "%s", d.why);
        return;
    }
    bool audio_asset = a->type == UW_ASSET_AUDIO || (d.row >= 0 && g_rows[d.row].kind == ROW_A1);
    if (d.mode == 0) {
        UwClip *c = editor_add_clip(AD.asset, d.v1_index);
        if (c) { editor_select(SEL_CLIP, UW_WALL_CENTER, c->id); editor_commit(); }
        return;
    }
    UwId track;
    track[0] = 0;
    if (d.mode == 1) snprintf(track, UW_ID_LEN, "%s", g_rows[d.row].track);
    else {
        UwTrackKind kind = (audio_asset || a->type == UW_ASSET_AUDIO) ? UW_TRACK_AUDIO : UW_TRACK_VIDEO;
        UwTrack *t = editor_add_track(kind);
        if (!t) return;
        snprintf(track, UW_ID_LEN, "%s", t->id);
    }
    UwTrackClip *c = editor_add_tclip(track, AD.asset, d.t);
    if (c) { editor_select(SEL_TCLIP, UW_WALL_CENTER, c->id); }
    editor_commit();
}

static void asset_drag_frame(const UiMouse *m) {
    if (!AD.pressed) return;
    if (m->down[0]) return;
    bool was = AD.active;
    AD.pressed = AD.active = false;
    if (was) asset_drop(m->x, m->y);
}

/* a chip with the asset's name that follows the pointer while dragging */
void editor_asset_drag_overlay(void) {
    if (!AD.active) return;
    const UwAsset *a = project_find_asset(E->proj, AD.asset);
    if (!a) return;
    const UiMouse *m = ui_mouse();
    const char *ic = a->type == UW_ASSET_AUDIO ? ICON_MUSIC : a->type == UW_ASSET_IMAGE ? ICON_IMAGE : ICON_FILM;
    CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 400, .offset = { m->x + ui_dp(14), m->y + ui_dp(12) },
                         .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
           .layout = { .padding = UI_PAD(10, 12, 6, 6), .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER },
                       .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0) } },
           .backgroundColor = ui_col(ui_alpha(g_theme.panel3, 0.96f)), .cornerRadius = UI_RADIUS_ALL(8),
           .border = { ui_col(g_theme.accent), { 1, 1, 1, 1, 0 } } }) {
        ui_icon(ic, 14, g_theme.accent);
        ui_text(a->name ? a->name : "?", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
    }
}

/* ---- menus ------------------------------------------------------------------------------------------------------------------------ */
static struct { UwId id; UwId track; } CTX;
static char g_trk_name[32];
static bool g_trk_was_open;

static void tl_menus(void) {
    UwProject *p = E->proj;
    if (ui_popup_begin("tl-add", CLAY_ID("root"), 210)) {
        int nv = 0, na = 0;
        for (size_t i = 0; i < uw_vec_len(p->tracks); i++) { if (p->tracks[i].kind == UW_TRACK_VIDEO) nv++; else na++; }
        if (ui_menu_item("tl-add-v", ICON_FILM, ui_fmt("添加视频轨 V%d", nv + 2), NULL, true)) { editor_add_track(UW_TRACK_VIDEO); editor_commit(); }
        if (ui_menu_item("tl-add-a", ICON_MUSIC, ui_fmt("添加音轨 A%d", na + 2), NULL, true)) { editor_add_track(UW_TRACK_AUDIO); editor_commit(); }
        ui_popup_end();
    }
    if (ui_popup_begin("tl-vclip", CLAY_ID("root"), 220)) {
        int ci;
        UwClip *c = project_find_clip(p, CTX.id, &ci);
        if (c) {
            f64 s = project_clip_start(p, ci), d = project_clip_duration(p, c), t = editor_time();
            if (ui_menu_item("tl-vc-split", ICON_SCISSORS, "在播放头处拆分", "S", t > s + 0.1 && t < s + d - 0.1)) {
                UwClip *b = editor_split_clip(c->id, t);
                if (b) editor_select(SEL_CLIP, UW_WALL_CENTER, b->id);
                editor_commit();
            }
            ui_menu_separator();
            if (ui_menu_item("tl-vc-del", ICON_TRASH_2, "从播放列表移除", "Del", true)) { editor_remove_clip(c->id); editor_commit(); }
        }
        ui_popup_end();
    }
    if (ui_popup_begin("tl-tclip", CLAY_ID("root"), 220)) {
        UwTrackClip *c = project_find_tclip(p, CTX.id, NULL);
        if (c) {
            f64 d = project_tclip_duration(p, c), t = editor_time();
            if (ui_menu_item("tl-tc-split", ICON_SCISSORS, "在播放头处拆分", "S", t > c->start + 0.05 && t < c->start + d - 0.05)) {
                UwTrackClip *b = editor_split_tclip(c->id, t);
                if (b) editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id);
                editor_commit();
            }
            if (ui_menu_item("tl-tc-dup", ICON_COPY, "复制（放在后面）", "Ctrl+D", true)) {
                UwTrackClip *b = editor_duplicate_tclip(c->id);
                if (b) editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id);
                editor_commit();
            }
            ui_menu_separator();
            if (ui_menu_item("tl-tc-del", ICON_TRASH_2, "删除", "Del", true)) { editor_delete_tclip(c->id); editor_commit(); }
        }
        ui_popup_end();
    }
    bool open = ui_popup_is_open("tl-track");
    if (ui_popup_begin("tl-track", CLAY_ID("root"), 230)) {
        UwTrack *t = project_find_track(p, CTX.track, NULL);
        if (t) {
            CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(8, 8, 8, 4), .childGap = (uint16_t)ui_dp(5), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                ui_text("轨道名称", FONT_MEDIUM, UI_FS_SMALL, g_theme.text3);
                if (ui_text_input("tl-trk-name", g_trk_name, sizeof g_trk_name, project_track_label(p, t))) {
                    snprintf(t->name, sizeof t->name, "%s", g_trk_name);
                    editor_changed(false);
                }
            }
            bool vid = t->kind == UW_TRACK_VIDEO;
            if (vid && ui_menu_item("tl-trk-hide", t->hidden ? ICON_EYE : ICON_EYE_OFF, t->hidden ? "显示画面" : "隐藏画面", NULL, true)) { t->hidden = !t->hidden; editor_changed(false); editor_commit(); }
            if (ui_menu_item("tl-trk-mute", t->muted ? ICON_VOLUME_2 : ICON_VOLUME_X, t->muted ? "取消静音" : "静音", NULL, true)) { t->muted = !t->muted; editor_changed(false); editor_commit(); }
            if (ui_menu_item("tl-trk-lock", t->locked ? ICON_LOCK_OPEN : ICON_LOCK, t->locked ? "解锁" : "锁定", NULL, true)) { t->locked = !t->locked; editor_changed(false); editor_commit(); }
            ui_menu_separator();
            if (ui_menu_item("tl-trk-del", ICON_TRASH_2, "删除轨道（含片段）", NULL, true)) { editor_delete_track(t->id); editor_commit(); }
        }
        ui_popup_end();
    }
    if (g_trk_was_open && !open) editor_commit();   /* a rename is one undo step, applied when the menu closes */
    g_trk_was_open = open;
}

/* ---- interaction ---------------------------------------------------------------------------------------------------------------------- */
void editor_timeline_body(void) {
    Clay_ElementId id = CLAY_ID("timeline");
    UiState s = ui_interact(id, true);
    const UiMouse *m = ui_mouse();
    UwProject *p = E->proj;
    UwRect cur = ui_rect_of(id);
    if (cur.w > 1 && cur.h > 1) {
        tl_view_update(cur);
        tl_build_rows();
        tl_clamp_vs();
    }
    asset_drag_frame(m);

    /* wheel: Ctrl zoom, Shift (or tilt) scroll in time, plain wheel scrolls the tracks */
    if (s.hovered && (m->wheel_y != 0 || m->wheel_x != 0) && E->pro && T.kind == TD_NONE) {
        int mods = ui_mods();
        bool overflow = g_content_h > (g_tl.y1 - g_tl.y0) + 1;
        if (mods & UW_MOD_CTRL) { tl_zoom_at(m->x, powf(1.25f, m->wheel_y)); ui_consume_wheel(); }
        else if ((mods & UW_MOD_SHIFT) || m->wheel_x != 0 || (!overflow && g_tl.pps > g_tl.fit_pps * 1.02f)) {
            f32 k = m->wheel_x != 0 ? m->wheel_x : -m->wheel_y;
            E->tl_scroll = (f32)UW_MAX(0.0, (f64)E->tl_scroll + (f64)k * DP(80) / g_tl.pps);
            ui_consume_wheel();
            ui_request_redraw();
        } else if (overflow) {
            g_tl.vs -= m->wheel_y * DP(40);
            tl_clamp_vs();
            ui_consume_wheel();
            ui_request_redraw();
        }
    }

    TlHit hov = tl_hit(m->x, m->y);
    if (s.pressed && g_tl.dur > 0) {
        if (T.kind != TD_NONE) { T.kind = TD_NONE; T.id[0] = 0; g_span_freeze = 0; }   /* a release we never saw */
        TlHit h = hov;
        press(&h, m);
    }
    if (s.double_clicked && T.kind != TD_HSCROLL) {   /* double click on a clip: move the playhead to its start */
        TlHit h = hov;
        if (h.kind == H_V1 && h.idx >= 0) { editor_seek(project_clip_start(p, h.idx)); T.kind = TD_NONE; T.id[0] = 0; }
        else if (h.kind == H_TCLIP && h.idx >= 0) { editor_seek(UW_MIN(p->tclips[h.idx].start, g_tl.dur)); T.kind = TD_NONE; T.id[0] = 0; g_span_freeze = 0; }
    }
    if (s.right_clicked) {
        TlHit h = tl_hit(m->x, m->y);
        if (h.kind == H_V1 && h.idx >= 0) {
            editor_select(SEL_CLIP, UW_WALL_CENTER, p->clips[h.idx].id);
            snprintf(CTX.id, UW_ID_LEN, "%s", p->clips[h.idx].id);
            ui_popup_open_at("tl-vclip", m->x, m->y);
        } else if (h.kind == H_TCLIP && h.idx >= 0) {
            editor_select(SEL_TCLIP, UW_WALL_CENTER, p->tclips[h.idx].id);
            snprintf(CTX.id, UW_ID_LEN, "%s", p->tclips[h.idx].id);
            ui_popup_open_at("tl-tclip", m->x, m->y);
        } else if (h.kind == H_HEAD && h.row >= 0 && (g_rows[h.row].kind == ROW_VT || g_rows[h.row].kind == ROW_AT)) {
            UwTrack *t = &p->tracks[g_rows[h.row].index];
            snprintf(CTX.track, UW_ID_LEN, "%s", t->id);
            snprintf(g_trk_name, sizeof g_trk_name, "%s", t->name);
            ui_popup_open_at("tl-track", m->x, m->y);
        } else if (h.kind == H_LAYER && h.row >= 0) {
            const TlRow *row = &g_rows[h.row];
            { editor_select(SEL_LAYER, (UwWallId)row->wall, p->walls[row->wall].layers[row->index].id); E->sel_from_list = true; }
            editor_ui_context_menu(m->x, m->y);
        } else if (h.kind == H_HEAD && h.row >= 0 && g_rows[h.row].kind == ROW_LAYER) {
            const TlRow *row = &g_rows[h.row];
            { editor_select(SEL_LAYER, (UwWallId)row->wall, p->walls[row->wall].layers[row->index].id); E->sel_from_list = true; }
            editor_ui_context_menu(m->x, m->y);
        } else if (h.kind == H_RULER || h.kind == H_NONE || h.kind == H_LANE || h.kind == H_HEAD) {
            if (E->pro) ui_popup_open_at("tl-add", m->x, m->y);
        }
    }

    if (T.kind != TD_NONE) {
        if (m->down[0]) drag_update(m);
        else finish_drag();
    } else if (s.hovered) {
        if (hov.kind == H_V1 && hov.zone) ui_set_cursor(3);
        else if (hov.kind == H_TCLIP && hov.zone) ui_set_cursor(3);
        else if (hov.kind == H_LAYER && hov.zone > 0) ui_set_cursor(3);
    }

    /* follow the playhead while playing in a zoomed timeline */
    if (E->pro && E->tl_zoom > 0 && T.kind == TD_NONE && editor_playing() && g_tl.pps > 0) {
        f64 t = editor_time();
        f32 x = tl_x(t);
        if (x > g_tl.x1 - DP(10) || x < g_tl.x0) E->tl_scroll = (f32)UW_MAX(0.0, t - (f64)DP(40) / g_tl.pps);
    }

    ui_custom(id, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, tl_draw, NULL);
    if (E->pro) tl_menus();
}
