#include "layers.h"
#include "fxcode.h"
#include "../ui/ui_draw.h"
#include "../gfx/image.h"

UwAssetSource g_asset_source;

#define HIT_MASK 32       /* alpha mask for picking: max alpha per cell of a 32×32 grid */

typedef struct ImgEntry {
    UwId id;
    char *key;           /* src path or blob id, to detect replacement */
    GfxTexture tex;
    bool failed;
    bool has_mask;
    u8   mask[HIT_MASK * HIT_MASK];
} ImgEntry;

typedef struct FamilyEntry { char family[96]; char path[260]; } FamilyEntry;

typedef struct VidEntry { UwId id; GfxTexture *tex; } VidEntry;

typedef struct AdjEntry {       /* a picture with a layer's adjustments applied */
    UwId layer;
    u32  hash;
    GfxTexture tex;
    bool failed;
    u32  used;
    bool has_mask;
    u8   mask[HIT_MASK * HIT_MASK];
} AdjEntry;

static void make_mask(const u8 *px, int w, int h, u8 *mask) {
    memset(mask, 0, HIT_MASK * HIT_MASK);
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        const u8 *row = px + (size_t)y * w * 4;
        u8 *mr = mask + (size_t)(y * HIT_MASK / h) * HIT_MASK;
        for (int x = 0; x < w; x++) {
            u8 a = row[x * 4 + 3];
            u8 *m = &mr[x * HIT_MASK / w];
            if (a > *m) *m = a;
        }
    }
}

struct LayerRes {
    FontAtlas *atlas;
    ImgEntry *images;    /* vec */
    AdjEntry *adj;       /* vec */
    u32 adj_clock;
    VidEntry vids[8];
    int nvids;
};

void layers_set_video(LayerRes *r, const char *asset_id, GfxTexture *tex) {
    for (int i = 0; i < r->nvids; i++) if (!strcmp(r->vids[i].id, asset_id)) { r->vids[i].tex = tex; return; }
    if (r->nvids < 8) { snprintf(r->vids[r->nvids].id, UW_ID_LEN, "%s", asset_id); r->vids[r->nvids++].tex = tex; }
}
void layers_clear_videos(LayerRes *r) { r->nvids = 0; }

static FontFileInfo *g_sysfonts;
static bool g_sysfonts_loaded;

bool asset_read_all(const UwAsset *a, void **data, size_t *size) {
    if (a->blob && g_asset_source.read_all && g_asset_source.read_all(g_asset_source.user, a, data, size)) return true;
    if (a->src_path) return uw_read_file(a->src_path, data, size);
    return false;
}

bool asset_media_io(const UwAsset *a, UwMediaIo *io, const char **path) {
    *path = NULL;
    if (a->blob && g_asset_source.make_io && g_asset_source.make_io(g_asset_source.user, a, io)) return true;
    *path = a->src_path;
    return a->src_path != NULL;
}

LayerRes *layers_res_create(void) {
    LayerRes *r = UW_NEW(LayerRes);
    r->atlas = font_atlas_create(2048);
    return r;
}

void layers_res_purge(LayerRes *r) {
    for (size_t i = 0; i < uw_vec_len(r->images); i++) {
        gfx_texture_release(&r->images[i].tex);
        uw_free(r->images[i].key);
    }
    uw_vec_clear(r->images);
}

void layers_res_destroy(LayerRes *r) {
    if (!r) return;
    layers_res_purge(r);
    uw_vec_free(r->images);
    font_atlas_destroy(r->atlas);
    uw_free(r);
}

FontAtlas *layers_atlas(LayerRes *r) { return r->atlas; }

GfxTexture *layers_image(LayerRes *r, const UwProject *p, const char *asset_id) {
    const UwAsset *a = project_find_asset(p, asset_id);
    if (!a) return NULL;
    if (a->type == UW_ASSET_VIDEO)
        for (int i = 0; i < r->nvids; i++) if (!strcmp(r->vids[i].id, asset_id) && r->vids[i].tex && r->vids[i].tex->srv) return r->vids[i].tex;
    const char *key = a->blob ? a->blob : (a->src_path ? a->src_path : "");
    for (size_t i = 0; i < uw_vec_len(r->images); i++) {
        ImgEntry *e = &r->images[i];
        if (strcmp(e->id, asset_id) == 0) {
            if (strcmp(e->key, key) == 0) return e->failed ? NULL : &e->tex;
            gfx_texture_release(&e->tex);
            uw_free(e->key);
            uw_vec_remove(r->images, i);
            break;
        }
    }
    ImgEntry e;
    memset(&e, 0, sizeof e);
    snprintf(e.id, UW_ID_LEN, "%s", asset_id);
    e.key = uw_strdup(key);
    void *data;
    size_t size;
    int w, h;
    u8 *px = NULL;
    if (asset_read_all(a, &data, &size)) {
        if (image_load_rgba_mem(data, size, &w, &h, &px)) {
            make_mask(px, w, h, e.mask);
            e.has_mask = true;
            image_premultiply(px, w, h);
            if (!gfx_texture_create_rgba8(&e.tex, w, h, px, w * 4, false)) e.failed = true;
            uw_free(px);
        } else {
            /* not a still image readable by stb (e.g. a video) - use a decoded thumbnail */
            u8 *rgba;
            if (a->src_path && media_thumbnail(a->src_path, NULL, 0.0, 1920, 1080, &rgba, &w, &h)) {
                gfx_texture_create_rgba8(&e.tex, w, h, rgba, w * 4, false);
                uw_free(rgba);
            } else {
                e.failed = true;
            }
        }
        uw_free(data);
    } else {
        e.failed = true;
    }
    if (e.failed) UW_LOGW("layers: cannot load image asset %s (%s)", asset_id, a->name ? a->name : "");
    uw_vec_push(r->images, e);
    return e.failed ? NULL : &r->images[uw_vec_len(r->images) - 1].tex;
}

/* ---- text ----------------------------------------------------------------------------------- */
static const char *find_family_path(const char *family) {
    if (!g_sysfonts_loaded) {
        font_list_system(&g_sysfonts);
        g_sysfonts_loaded = true;
    }
    for (size_t i = 0; i < uw_vec_len(g_sysfonts); i++)
        if (uw_stricmp(g_sysfonts[i].family, family) == 0) return g_sysfonts[i].path;
    return NULL;
}

int layers_font_style(const UwText *t) {
    const char *name = t->font && t->font[0] ? t->font : "Noto Sans SC";
    int wgt = t->weight;
    if (!uw_stricmp(name, "Inter")) {
        if (wgt >= 650) return FONT_BOLD;
        if (wgt >= 560) return FONT_SEMIBOLD;
        if (wgt >= 480) return FONT_MEDIUM;
        return FONT_REGULAR;
    }
    if (!uw_stricmp(name, "Noto Sans SC") || !strcmp(name, "思源黑体")) return font_style_for_file("", wgt);
    if (strchr(name, '\\') || strchr(name, '/')) return font_style_for_file(name, wgt);
    const char *p = find_family_path(name);
    return font_style_for_file(p ? p : "", wgt);
}

#define TL_MAX 256
typedef struct TextLayout {
    int style, px;
    int n;
    int starts[TL_MAX], lens[TL_MAX], glyphs[TL_MAX];
    f32 widths[TL_MAX];     /* natural width of the line (letter spacing included) */
    f32 xoff[TL_MAX];       /* first-line indent                                    */
    f32 ys[TL_MAX];         /* top of the line inside the block                      */
    f32 extra[TL_MAX];      /* justify: extra space per glyph gap                    */
    bool para_start[TL_MAX], para_end[TL_MAX];
    f32 w, h, lh, asc;      /* w / h = text box (fixed) or tight block               */
    f32 yoff;               /* vertical alignment inside a fixed-height box          */
} TextLayout;

static bool is_cjk(u32 c) {
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
           (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x2FA1F);
}
/* punctuation that must not start a line (kinsoku) */
static bool no_line_start(u32 c) {
    static const u32 k[] = { 0xFF0C, 0x3002, 0x3001, 0xFF1B, 0xFF1A, 0xFF01, 0xFF1F, 0xFF09, 0x300B, 0x300D, 0x300F, 0x3011, 0x3009, 0x201D, 0x2019,
                             0x2026, 0x00B7, 0x30FB, 0xFF0E, ',', '.', ';', ':', '!', '?', ')', ']', '}', '%' };
    for (size_t i = 0; i < UW_ARRAY_COUNT(k); i++) if (k[i] == c) return true;
    return false;
}

static void tl_add(TextLayout *L, int a, int b, f32 w, int g, f32 xoff, bool pstart, bool pend) {
    if (L->n >= TL_MAX) return;
    L->starts[L->n] = a;
    L->lens[L->n] = b - a;
    L->widths[L->n] = w;
    L->glyphs[L->n] = g;
    L->xoff[L->n] = xoff;
    L->para_start[L->n] = pstart;
    L->para_end[L->n] = pend;
    L->n++;
}

/* box_w > 0: wrap inside that width; box_h > 0: fixed height (vertical alignment) */
static void text_layout_box(LayerRes *r, const UwText *t, f32 box_w, f32 box_h, TextLayout *L) {
    memset(L, 0, sizeof *L);
    L->style = layers_font_style(t);
    L->px = (int)UW_CLAMP(lroundf(t->size), 6, 1000);
    const char *s = t->text ? t->text : "";
    int len = (int)strlen(s);
    L->lh = font_line_height(L->style, L->px) * UW_MAX(t->line_height, 0.5f);
    L->asc = font_ascent(L->style, L->px);
    f32 lsp = t->letter_spacing;
    f32 indent = UW_MAX(t->indent, 0.0f) * L->px;
    bool wrap = box_w > 1 && !t->vertical;
    int p0 = 0;
    for (int i = 0; i <= len; i++) {
        if (i < len && s[i] != '\n') continue;
        int p1 = i;
        /* one paragraph [p0, p1) */
        int ls = p0, lg = 0, bend = -1, bnext = -1, bg = 0;
        f32 lw = 0, bw = 0;
        bool first = true;
        int k = p0;
        while (k < p1) {
            u32 cp;
            int nb = uw_utf8_decode(s + k, &cp);
            f32 adv = font_glyph(r->atlas, L->style, L->px, cp)->advance + (lg > 0 ? lsp : 0);
            if (wrap) {
                if (lg > 0 && is_cjk(cp) && !no_line_start(cp)) { bend = k; bnext = k; bw = lw; bg = lg; }
                f32 avail = box_w - (first ? indent : 0);
                if (lg > 0 && lw + adv > avail + 0.5f) {
                    int end = k, next = k, eg = lg;
                    f32 ew = lw;
                    if (bend > ls) { end = bend; next = bnext; ew = bw; eg = bg; }
                    tl_add(L, ls, end, ew, eg, first ? indent : 0, first, false);
                    first = false;
                    while (next < p1 && s[next] == ' ') next++;
                    ls = next;
                    lw = 0;
                    lg = 0;
                    bend = -1;
                    k = next;
                    continue;
                }
            }
            lw += adv;
            lg++;
            if (cp == ' ' && wrap) { bend = k; bnext = k + nb; bw = lw - adv; bg = lg - 1; }
            k += nb;
        }
        tl_add(L, ls, p1, lw, lg, first ? indent : 0, first, true);
        p0 = i + 1;
    }
    if (t->vertical) {
        /* columns: each paragraph is a column, glyphs stacked with px spacing */
        int maxc = 0;
        for (int i = 0; i < L->n; i++) if (L->glyphs[i] > maxc) maxc = L->glyphs[i];
        L->w = L->n * L->px * UW_MAX(t->line_height, 0.5f);
        L->h = maxc * (L->px + t->letter_spacing);
        return;
    }
    /* vertical positions with paragraph spacing */
    f32 y = 0, maxw = 0;
    for (int i = 0; i < L->n; i++) {
        if (L->para_start[i] && i > 0) y += t->para_before;
        L->ys[i] = y;
        y += L->lh;
        if (L->para_end[i] && i + 1 < L->n) y += t->para_after;
        maxw = UW_MAX(maxw, L->widths[i] + L->xoff[i]);
    }
    f32 content_h = y;
    L->w = wrap ? box_w : maxw;
    L->h = box_h > 1 ? box_h : content_h;
    if (box_h > 1) L->yoff = t->valign == 1 ? (box_h - content_h) * 0.5f : t->valign == 2 ? box_h - content_h : 0;
    /* justify: stretch every line but the last one of a paragraph */
    if (t->align == 3 && wrap)
        for (int i = 0; i < L->n; i++)
            if (!L->para_end[i] && L->glyphs[i] > 1) L->extra[i] = UW_MAX(0.0f, (L->w - L->xoff[i] - L->widths[i]) / (L->glyphs[i] - 1));
}

static void text_layout(LayerRes *r, const UwText *t, TextLayout *L) { text_layout_box(r, t, 0, 0, L); }

static void layer_text_layout(LayerRes *r, const UwLayer *l, TextLayout *L) {
    const UwText *t = &l->text;
    bool box = t->box_mode >= 1 && !t->vertical && l->loop != UW_LOOP_MARQUEE;
    text_layout_box(r, t, box ? UW_MAX(l->w, 20.0f) : 0, box && t->box_mode == 2 ? UW_MAX(l->h, 10.0f) : 0, L);
}

void layers_text_size(LayerRes *r, const UwText *t, f32 *w, f32 *h) {
    TextLayout L;
    text_layout(r, t, &L);
    *w = UW_MAX(L.w, 8.0f);
    *h = UW_MAX(L.h, 8.0f);
}

void layers_box(LayerRes *r, const UwLayer *l, f32 *w, f32 *h) {
    if (l->type == UW_LAYER_TEXT && l->loop != UW_LOOP_MARQUEE) {
        TextLayout L;
        layer_text_layout(r, l, &L);
        *w = UW_MAX(L.w, 8.0f);
        *h = UW_MAX(L.h, 8.0f);
    } else if (l->type == UW_LAYER_TEXT) { f32 tw; layers_text_size(r, &l->text, &tw, h); *w = l->w; }
    else { *w = l->w; *h = l->h; }
}

static f32 line_x(const UwText *t, const TextLayout *L, int i, f32 ox) {
    f32 lw = L->widths[i] + (L->glyphs[i] > 1 ? L->extra[i] * (L->glyphs[i] - 1) : 0);
    switch (t->align) {
    case 1: return ox + L->xoff[i] + (L->w - L->xoff[i] - lw) * 0.5f;
    case 2: return ox + L->w - lw;
    default: return ox + L->xoff[i];
    }
}

static void draw_text_pass(LayerRes *r, const UwText *t, const TextLayout *L, f32 ox, f32 oy, UwColor top, UwColor bottom,
                           f32 reveal, f32 shine_x, f32 shine_w, f32 dx, f32 dy, f32 marquee, f32 box_w) {
    const char *s = t->text ? t->text : "";
    UiTextStyle ts;
    memset(&ts, 0, sizeof ts);
    ts.atlas = r->atlas;
    ts.style = L->style;
    ts.px = L->px;
    ts.ls = t->letter_spacing;
    ts.top = top;
    ts.bottom = bottom;
    ts.grad_y0 = oy + L->yoff;
    ts.grad_y1 = oy + L->yoff + (L->n ? L->ys[L->n - 1] + L->lh : L->h);
    ts.reveal = reveal;
    ts.shine_x = shine_x;
    ts.shine_w = shine_w;
    ts.shine_color = uw_rgba(1, 1, 1, 0.9f);
    ts.dx = dx;
    ts.dy = dy;
    int ci = 0;
    if (t->vertical) {
        f32 colw = L->px * UW_MAX(t->line_height, 0.5f);
        for (int i = 0; i < L->n; i++) {
            f32 cx = ox + L->w - colw * (i + 1) + (colw - L->px) * 0.5f;
            f32 y = oy;
            for (int k = L->starts[i]; k < L->starts[i] + L->lens[i];) {
                u32 cp;
                int nb = uw_utf8_decode(s + k, &cp);
                const Glyph *g = font_glyph(r->atlas, L->style, L->px, cp);
                f32 gx = cx + (L->px - g->advance) * 0.5f;
                uidraw_text_styled(&ts, gx, y + L->asc * 0.92f, s + k, nb, &ci);
                y += L->px + t->letter_spacing;
                k += nb;
            }
            if (t->underline || t->strike) {
                /* vertical text: line to the right of the column (underline) / through the middle (strike) */
                f32 lx = t->underline ? cx + L->px * 1.06f : cx + L->px * 0.47f;
                uidraw_rect((UwRect){ lx + dx, oy + dy, UW_MAX(L->px * 0.055f, 1.0f), y - oy - t->letter_spacing }, top, ui_radius(0));
            }
        }
        return;
    }
    for (int i = 0; i < L->n; i++) {
        f32 base = oy + L->yoff + L->ys[i] + (L->lh - font_line_height(L->style, L->px)) * 0.5f + L->asc;
        if (marquee > 0 || box_w > 0) {
            f32 period = L->widths[i] + UW_MAX(box_w * 0.35f, 120.0f);
            f32 off = box_w > 0 ? fmodf(marquee, period) : 0;
            f32 x = ox - off;
            uidraw_text_styled(&ts, x, base, s + L->starts[i], L->lens[i], &ci);
            int ci2 = 0;
            uidraw_text_styled(&ts, x + period, base, s + L->starts[i], L->lens[i], &ci2);
            continue;
        }
        f32 x = line_x(t, L, i, ox);
        ts.ls = t->letter_spacing + L->extra[i];
        uidraw_text_styled(&ts, x, base, s + L->starts[i], L->lens[i], &ci);
        if ((t->underline || t->strike) && L->glyphs[i] > 0) {
            f32 lw = L->widths[i] + (L->glyphs[i] > 1 ? L->extra[i] * (L->glyphs[i] - 1) : 0);
            f32 th = UW_MAX(L->px * 0.055f, 1.0f);
            f32 yy = (base - oy - L->yoff) / UW_MAX(L->h, 1.0f);
            f32 k = UW_CLAMP(yy, 0, 1);
            UwColor c = uw_rgba(uw_lerpf(top.r, bottom.r, k), uw_lerpf(top.g, bottom.g, k), uw_lerpf(top.b, bottom.b, k), uw_lerpf(top.a, bottom.a, k));
            if (t->underline) uidraw_rect((UwRect){ x + dx, base + L->px * 0.11f + dy, lw, th }, c, ui_radius(0));
            if (t->strike) uidraw_rect((UwRect){ x + dx, base - L->px * 0.30f + dy, lw, th }, c, ui_radius(0));
        }
    }
}

/* ---- geometry --------------------------------------------------------------------------------- */
static UwRect layer_wall_rect(const UwProject *p, UwWallId w) { return project_wall_rect(p, w); }

void layers_quad(LayerRes *r, const UwProject *p, UwWallId wall, const UwLayer *l, f64 t, i64 iteration, LayerQuad *q) {
    memset(q, 0, sizeof *q);
    LayerEval ev;
    anim_eval(p, l, t, iteration, &ev);
    UwRect wr = layer_wall_rect(p, wall);
    f32 bw, bh;
    layers_box(r, l, &bw, &bh);
    q->visible = ev.visible;
    q->cx = wr.x + ev.x;
    q->cy = wr.y + ev.y;
    q->w = bw;
    q->h = bh;
    q->rot = ev.rotation;
    q->scale = ev.scale;
    q->opacity = ev.opacity;
    f32 hw = bw * ev.scale * 0.5f, hh = bh * ev.scale * 0.5f;
    f32 c = fabsf(cosf(ev.rotation * UW_PI / 180.0f)), s = fabsf(sinf(ev.rotation * UW_PI / 180.0f));
    f32 ex = hw * c + hh * s, ey = hw * s + hh * c;
    q->bounds = (UwRect){ q->cx - ex, q->cy - ey, ex * 2, ey * 2 };
}

static void set_xf_shear(f32 cx, f32 cy, f32 rot_deg, f32 scale, f32 shear) {
    f32 a = rot_deg * UW_PI / 180.0f;
    f32 cs = cosf(a) * scale, sn = sinf(a) * scale;
    /* M * [1 -shear; 0 1]: synthetic italic leans the glyph tops to the right */
    f32 m[6] = { cs, sn, -sn - shear * cs, cs - shear * sn, cx, cy };
    uidraw_set_transform(m);
}
static void set_xf(f32 cx, f32 cy, f32 rot_deg, f32 scale) { set_xf_shear(cx, cy, rot_deg, scale, 0); }

static UwRect g_layer_clip;      /* what the layers of the region being drawn are clipped to */

/* ---- image adjustments ----------------------------------------------------------------------------------------- */
static bool adj_pixels_active(const UwImgAdj *a) {
    return a->crop_l > 0.0005f || a->crop_t > 0.0005f || a->crop_r > 0.0005f || a->crop_b > 0.0005f || a->flip_h || a->flip_v || a->invert ||
           fabsf(a->brightness) > 0.0005f || fabsf(a->contrast) > 0.0005f || fabsf(a->saturation) > 0.0005f || fabsf(a->hue) > 0.05f || a->tint_amount > 0.0005f;
}

u8 *layers_adjust_pixels(const u8 *src, int w, int h, const UwImgAdj *a, int *ow, int *oh) {
    f32 cl = UW_CLAMP(a->crop_l, 0.0f, 0.9f), ct = UW_CLAMP(a->crop_t, 0.0f, 0.9f);
    f32 cr = UW_CLAMP(a->crop_r, 0.0f, 0.95f - cl), cb = UW_CLAMP(a->crop_b, 0.0f, 0.95f - ct);
    int x0 = (int)(cl * w), y0 = (int)(ct * h), nw = UW_MAX(w - x0 - (int)(cr * w), 1), nh = UW_MAX(h - y0 - (int)(cb * h), 1);
    u8 *out = (u8 *)uw_alloc((size_t)nw * nh * 4);
    f32 bright = a->brightness * 0.6f, con = a->contrast >= 0 ? 1.0f + a->contrast * 2.0f : 1.0f + a->contrast, sat = 1.0f + a->saturation;
    f32 hr = a->hue * UW_PI / 180.0f, hc = cosf(hr), hs = sinf(hr);
    bool hue = fabsf(a->hue) > 0.05f;
    f32 ta = UW_CLAMP(a->tint_amount, 0.0f, 1.0f);
    for (int y = 0; y < nh; y++) {
        int sy = y0 + (a->flip_v ? nh - 1 - y : y);
        for (int x = 0; x < nw; x++) {
            int sx = x0 + (a->flip_h ? nw - 1 - x : x);
            const u8 *p = src + ((size_t)sy * w + sx) * 4;
            f32 c[3] = { p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f };
            if (a->invert) for (int k = 0; k < 3; k++) c[k] = 1.0f - c[k];
            if (hue) {      /* rotation about the grey axis (YIQ) */
                f32 yy = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2], ii = 0.596f * c[0] - 0.274f * c[1] - 0.322f * c[2], qq = 0.211f * c[0] - 0.523f * c[1] + 0.312f * c[2];
                f32 i2 = ii * hc - qq * hs, q2 = ii * hs + qq * hc;
                c[0] = yy + 0.956f * i2 + 0.621f * q2;
                c[1] = yy - 0.272f * i2 - 0.647f * q2;
                c[2] = yy - 1.106f * i2 + 1.703f * q2;
            }
            f32 l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            for (int k = 0; k < 3; k++) {
                f32 v = l + (c[k] - l) * sat;
                v = (v - 0.5f) * con + 0.5f + bright;
                c[k] = uw_saturate(v);
            }
            if (ta > 0) {
                l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                const f32 t[3] = { a->tint.r, a->tint.g, a->tint.b };
                for (int k = 0; k < 3; k++) {
                    f32 v = a->tint_mode == 1 ? (l < 0.5f ? 2.0f * l * t[k] : 1.0f - 2.0f * (1.0f - l) * (1.0f - t[k])) : t[k];
                    c[k] = c[k] + (v - c[k]) * ta;
                }
            }
            u8 *o = out + ((size_t)y * nw + x) * 4;
            o[0] = (u8)(c[0] * 255.0f + 0.5f);
            o[1] = (u8)(c[1] * 255.0f + 0.5f);
            o[2] = (u8)(c[2] * 255.0f + 0.5f);
            o[3] = p[3];
        }
    }
    *ow = nw;
    *oh = nh;
    return out;
}

/* the texture of an image layer: the plain picture, or a processed copy while it has adjustments */
static GfxTexture *layer_image(LayerRes *r, const UwProject *p, const UwLayer *l) {
    if (l->type != UW_LAYER_IMAGE || !adj_pixels_active(&l->adjust)) return layers_image(r, p, l->asset);
    const UwAsset *a = project_find_asset(p, l->asset);
    if (!a) return NULL;
    UwImgAdj key = l->adjust;
    key.radius = 0;                        /* applied when drawing */
    const char *src = a->blob ? a->blob : (a->src_path ? a->src_path : "");
    u32 hash = uw_hash_bytes(&key, sizeof key, uw_hash_str(src) ^ uw_hash_str(l->asset));
    r->adj_clock++;
    AdjEntry *e = NULL;
    for (size_t i = 0; i < uw_vec_len(r->adj); i++) if (!strcmp(r->adj[i].layer, l->id)) e = &r->adj[i];
    if (e && e->hash == hash) { e->used = r->adj_clock; return e->failed ? NULL : &e->tex; }
    if (!e) {
        if (uw_vec_len(r->adj) >= 48) {      /* drop the one unused for the longest time */
            size_t old = 0;
            for (size_t i = 1; i < uw_vec_len(r->adj); i++) if (r->adj[i].used < r->adj[old].used) old = i;
            gfx_texture_release(&r->adj[old].tex);
            uw_vec_remove(r->adj, old);
        }
        AdjEntry ne;
        memset(&ne, 0, sizeof ne);
        snprintf(ne.layer, UW_ID_LEN, "%s", l->id);
        uw_vec_push(r->adj, ne);
        e = &r->adj[uw_vec_len(r->adj) - 1];
    } else gfx_texture_release(&e->tex);
    e->hash = hash;
    e->used = r->adj_clock;
    e->failed = true;
    void *data;
    size_t size;
    int w, h;
    u8 *px = NULL;
    if (asset_read_all(a, &data, &size)) {
        if (image_load_rgba_mem(data, size, &w, &h, &px)) {
            int nw, nh;
            u8 *out = layers_adjust_pixels(px, w, h, &l->adjust, &nw, &nh);
            make_mask(out, nw, nh, e->mask);
            e->has_mask = true;
            image_premultiply(out, nw, nh);
            e->failed = !gfx_texture_create_rgba8(&e->tex, nw, nh, out, nw * 4, false);
            uw_free(out);
            uw_free(px);
        }
        uw_free(data);
    }
    return e->failed ? layers_image(r, p, l->asset) : &e->tex;
}

/* ---- backgrounds ---------------------------------------------------------------------------------- */
static void draw_fx_once(UwRect rect, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity, const char *code);

/* Shader time is a float: kept below an hour so it stays precise. At the wrap the effect cross-fades from the
   old clock to the new one for a moment instead of jumping, so a wall can run for days without a visible seam.
   opaque: the effect covers the background (old clock drawn fully, new one fades in on top). */
#define FX_WRAP 3600.0
#define FX_XFADE 1.5
static void draw_fx_ex(UwRect rect, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity, bool opaque, const char *code) {
    if (fx == UW_FX_AMBIENT && !code) return;
    f64 ph = fmod(UW_MAX(t, 0.0), FX_WRAP);
    if (t >= FX_WRAP && ph < FX_XFADE) {
        f32 a = (f32)(ph / FX_XFADE);
        a = a * a * (3 - 2 * a);
        draw_fx_once(rect, fx, params, cols, ph + FX_WRAP, opaque ? opacity : opacity * (1 - a), code);
        draw_fx_once(rect, fx, params, cols, ph, opacity * a, code);
    } else draw_fx_once(rect, fx, params, cols, ph, opacity, code);
}

static void draw_fx(UwRect rect, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity, const char *code) {
    draw_fx_ex(rect, fx, params, cols, t, opacity, false, code);
}

static GfxBlend g_fx_blend = GFX_BLEND_PREMUL;   /* effect layers: their own blend mode (backgrounds: normal) */
static bool   g_fx_quad_on;      /* joined regions: draw this quad, coordinates stay those of the effect's rect */
static UwRect g_fx_quad;

static void draw_fx_once(UwRect rect, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity, const char *code) {
    ID3D11PixelShader *custom = code ? fxcode_shader(code) : NULL;
    if (code && !custom) return;         /* does not compile: nothing (the background keeps its base colour) */
    GfxParams gp;
    gfx_params_init(&gp);
    gfx_params_rect(&gp, rect.x, rect.y, rect.w, rect.h);
    gp.p[0][0] = (f32)fx;
    gp.p[0][1] = (f32)t;
    gp.p[0][2] = UW_MAX(params[0], 0.0f);
    gp.p[0][3] = params[1];
    gp.p[1][0] = params[2];
    gp.p[1][1] = params[3];
    gp.p[1][2] = rect.w;
    gp.p[1][3] = rect.h;
    gfx_params_color(&gp, cols[0]);
    gp.color2[0] = cols[1].r; gp.color2[1] = cols[1].g; gp.color2[2] = cols[1].b; gp.color2[3] = 1;
    gp.p[2][0] = cols[2].r; gp.p[2][1] = cols[2].g; gp.p[2][2] = cols[2].b; gp.p[2][3] = 1;
    gp.p[3][0] = cols[3].r; gp.p[3][1] = cols[3].g; gp.p[3][2] = cols[3].b; gp.p[3][3] = 1;
    gp.yuv[0][0] = opacity;
    if (g_fx_quad_on) {
        gfx_params_rect(&gp, g_fx_quad.x, g_fx_quad.y, g_fx_quad.w, g_fx_quad.h);
        gp.yuv[1][0] = g_fx_quad.x - rect.x;
        gp.yuv[1][1] = g_fx_quad.y - rect.y;
        gp.yuv[1][2] = g_fx_quad.w;
        gp.yuv[1][3] = g_fx_quad.h;
    }
    if (custom) gfx_draw_custom(custom, g_fx_blend, GFX_SAMP_LINEAR_CLAMP, NULL, 0, &gp);
    else gfx_draw(GFX_PS_FX, g_fx_blend, GFX_SAMP_LINEAR_CLAMP, NULL, 0, &gp);
}

void layers_draw_effect(UwRect r, UwEffect fx, const f32 *params, const UwColor *cols, f64 t, f32 opacity) { draw_fx(r, fx, params, cols, t, opacity, NULL); }
void layers_draw_effect_code(UwRect r, UwEffect fx, const char *code, const f32 *params, const UwColor *cols, f64 t, f32 opacity) {
    draw_fx(r, fx, params, cols, t, opacity, code);
}

static void draw_solid(UwRect r, UwColor a, UwColor b, f32 angle_deg) {
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, r.x, r.y, r.w, r.h);
    gfx_params_color(&p, a);
    p.color2[0] = b.r; p.color2[1] = b.g; p.color2[2] = b.b; p.color2[3] = b.a;
    f32 rad = angle_deg * UW_PI / 180.0f;
    p.p[0][0] = cosf(rad);
    p.p[0][1] = sinf(rad);
    gfx_draw(GFX_PS_SOLID, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, NULL, 0, &p);
}

static void fit_uv(UwFit fit, f32 bw, f32 bh, f32 iw, f32 ih, UwRect *dst, f32 uv[4]) {
    uv[0] = 0; uv[1] = 0; uv[2] = 1; uv[3] = 1;
    if (fit == UW_FIT_STRETCH || iw <= 0 || ih <= 0) return;
    f32 ba = bw / UW_MAX(bh, 1.0f), ia = iw / ih;
    if (fit == UW_FIT_COVER) {
        if (ia > ba) { f32 k = ba / ia; uv[0] = 0.5f - k * 0.5f; uv[2] = 0.5f + k * 0.5f; }
        else { f32 k = ia / ba; uv[1] = 0.5f - k * 0.5f; uv[3] = 0.5f + k * 0.5f; }
    } else {
        if (ia > ba) { f32 nh = dst->w / ia; dst->y += (dst->h - nh) * 0.5f; dst->h = nh; }
        else { f32 nw = dst->h * ia; dst->x += (dst->w - nw) * 0.5f; dst->w = nw; }
    }
}

/* picking: is (lx, ly) - relative to the layer box centre, unscaled layer pixels - on a visible pixel of the layer?
   Pictures test their alpha (a transparent corner of a cut-out Logo does not catch clicks); other layers their box. */
bool layers_hit_pixel(LayerRes *r, const UwProject *p, const UwLayer *l, f32 lx, f32 ly) {
    if (l->type != UW_LAYER_IMAGE) return true;
    GfxTexture *tex = layer_image(r, p, l);
    if (!tex || tex->w <= 0) return true;
    const u8 *mask = NULL;
    for (size_t i = 0; i < uw_vec_len(r->adj) && !mask; i++) if (&r->adj[i].tex == tex && r->adj[i].has_mask) mask = r->adj[i].mask;
    for (size_t i = 0; i < uw_vec_len(r->images) && !mask; i++) if (&r->images[i].tex == tex && r->images[i].has_mask) mask = r->images[i].mask;
    if (!mask) return true;
    f32 bw, bh;
    layers_box(r, l, &bw, &bh);
    UwRect d = { -bw * 0.5f, -bh * 0.5f, bw, bh };
    f32 uv[4];
    fit_uv(l->fit, bw, bh, (f32)tex->w, (f32)tex->h, &d, uv);
    if (lx < d.x || ly < d.y || lx > d.x + d.w || ly > d.y + d.h || d.w < 1 || d.h < 1) return false;
    f32 u = uv[0] + (lx - d.x) / d.w * (uv[2] - uv[0]), v = uv[1] + (ly - d.y) / d.h * (uv[3] - uv[1]);
    int mx = UW_CLAMP((int)(u * HIT_MASK), 0, HIT_MASK - 1), my = UW_CLAMP((int)(v * HIT_MASK), 0, HIT_MASK - 1);
    return mask[my * HIT_MASK + mx] > 24;
}

void layers_draw_bg(LayerRes *r, const UwProject *p, UwWallId w, UwRect rect, f64 t, bool mirror) {
    if (rect.w < 1) return;
    UwWallId src = project_region_source(p, w);
    const UwWallBg *bg = &p->walls[src].bg;
    if (bg->type == UW_BG_VIDEO_BLUR) return;    /* drawn by the composer (needs the video frames) */
    f32 angle = bg->angle;
    if (mirror) angle = 180.0f - angle;
    switch (bg->type) {
    case UW_BG_COLOR: draw_solid(rect, bg->c1, bg->c1, 0); break;
    case UW_BG_VIDEO:
    case UW_BG_IMAGE: {
        GfxTexture *tex = layers_image(r, p, bg->asset);
        if (!tex) { draw_solid(rect, bg->c1, bg->c2, angle); break; }
        draw_solid(rect, bg->c1, bg->c1, 0);
        UwRect d = rect;
        f32 uv[4];
        fit_uv(bg->fit, rect.w, rect.h, (f32)tex->w, (f32)tex->h, &d, uv);
        if (mirror) { f32 tmp = uv[0]; uv[0] = uv[2]; uv[2] = tmp; }
        GfxParams gp;
        gfx_params_init(&gp);
        gfx_params_rect(&gp, d.x, d.y, d.w, d.h);
        gfx_params_uv(&gp, uv[0], uv[1], uv[2], uv[3]);
        gfx_draw(GFX_PS_TEX, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, &tex->srv, 1, &gp);
        break;
    }
    case UW_BG_EFFECT:
        draw_solid(rect, bg->fx_colors[3], bg->fx_colors[3], 0);
        draw_fx_ex(rect, bg->effect, bg->fx, bg->fx_colors, anim_free_time(t), 1.0f, true, bg->fx_code);
        break;
    default: draw_solid(rect, bg->c1, bg->c2, angle); break;
    }
}

void layers_draw_bg_group(LayerRes *r, const UwProject *p, UwWallId w, UwRect group, UwRect live, f64 t, bool mirror) {
    const UwWallBg *bg = &p->walls[project_region_source(p, w)].bg;
    if (bg->type != UW_BG_EFFECT) { layers_draw_bg(r, p, w, live, t, mirror); return; }
    draw_solid(live, bg->fx_colors[3], bg->fx_colors[3], 0);
    g_fx_quad_on = true;
    g_fx_quad = live;
    layers_draw_bg(r, p, w, group, t, mirror);
    g_fx_quad_on = false;
}

void layers_draw_ambient(const UwProject *p, UwWallId w, UwRect rect, ID3D11ShaderResourceView *blur, f32 bright, f32 sat, f32 vignette) {
    UwWallId src = (w == UW_WALL_RIGHT && p->wall_link != UW_LINK_NONE) ? UW_WALL_LEFT : w;
    const UwWallBg *bg = &p->walls[src].bg;
    if (bg->ambient <= 0.001f || !blur || rect.w < 1 || w == UW_WALL_CENTER) return;
    GfxParams gp;
    gfx_params_init(&gp);
    gfx_params_rect(&gp, rect.x, rect.y, rect.w, rect.h);
    gp.p[0][0] = w == UW_WALL_LEFT ? 0.01f : 0.99f;
    gp.p[0][1] = w == UW_WALL_LEFT ? -1.0f : 1.0f;
    gp.p[0][2] = bg->ambient;
    gp.p[0][3] = UW_MAX(bg->ambient_reach, 0.02f);
    gp.p[1][0] = bright;
    gp.p[1][1] = sat;
    gp.p[1][2] = vignette;
    UwRect cr = project_wall_rect(p, UW_WALL_CENTER);
    gp.p[1][3] = cr.w / UW_MAX(cr.h, 1.0f);
    gfx_draw(GFX_PS_AMBIENT, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, &blur, 1, &gp);
}

/* ---- layers ------------------------------------------------------------------------------------- */
bool (*g_layer_script_draw)(const LayerScriptDraw *d);
void (*g_layer_script_overlay)(LayerRes *res, const UwProject *p, GfxTarget *canvas);

static void script_placeholder(LayerRes *r, const UwProject *p, const UwLayer *l, f32 bw, f32 bh) {
    UwRect box = { -bw * 0.5f, -bh * 0.5f, bw, bh };
    uidraw_rect(box, uw_rgba(0.13f, 0.83f, 0.93f, 0.10f), ui_radius(16));
    uidraw_border(box, uw_rgba(0.13f, 0.83f, 0.93f, 0.65f), ui_radius(16), 3);
    const UwAsset *a = project_find_asset(p, l->asset);
    char lab[160];
    snprintf(lab, sizeof lab, "互动组件 · %s", a && a->name ? a->name : "未选择脚本");
    int px = (int)UW_CLAMP(bh * 0.08f, 18.0f, 44.0f);
    UwText t;
    memset(&t, 0, sizeof t);
    t.weight = 600;
    int style = layers_font_style(&t);
    f32 tw = font_measure(style, px, lab, (int)strlen(lab), 0);
    if (tw < bw * 0.95f)
        uidraw_text_atlas(r->atlas, -tw * 0.5f, font_ascent(style, px) * 0.5f, style, px, lab, (int)strlen(lab), uw_rgba(0.75f, 0.95f, 1.0f, 0.9f), 0);
}

static void draw_layer(LayerRes *r, const UwProject *p, const UwLayer *l, UwWallId wall, UwRect wr, f64 t, i64 it, bool mirror_x,
                       f32 xscale, GfxTarget *canvas) {
    LayerEval ev;
    anim_eval(p, l, t, it, &ev);
    if (!ev.visible || ev.opacity <= 0.002f) return;
    f32 lx = ev.x * xscale;
    if (mirror_x) lx = wr.w - lx;
    f32 cx = wr.x + lx, cy = wr.y + ev.y;
    f32 bw, bh;
    layers_box(r, l, &bw, &bh);
    uidraw_set_alpha(ev.opacity);
    uidraw_set_blend((int)l->blend);
    switch (l->type) {
    case UW_LAYER_SHAPE: {
        set_xf(cx, cy, ev.rotation, ev.scale);
        uidraw_rect((UwRect){ -bw * 0.5f, -bh * 0.5f, bw, bh }, l->shape_color, ui_radius(l->shape_radius));
        break;
    }
    case UW_LAYER_IMAGE:
    case UW_LAYER_VIDEO: {
        GfxTexture *tex = layer_image(r, p, l);
        set_xf(cx, cy, ev.rotation, ev.scale);
        if (!tex) {
            uidraw_rect((UwRect){ -bw * 0.5f, -bh * 0.5f, bw, bh }, uw_rgba(1, 1, 1, 0.08f), ui_radius(8));
            uidraw_border((UwRect){ -bw * 0.5f, -bh * 0.5f, bw, bh }, uw_rgba(1, 1, 1, 0.3f), ui_radius(8), 2);
            break;
        }
        UwRect d = { -bw * 0.5f, -bh * 0.5f, bw, bh };
        f32 uv[4];
        fit_uv(l->fit, bw, bh, (f32)tex->w, (f32)tex->h, &d, uv);
        uidraw_image(d, tex->srv, uv[0], uv[1], uv[2], uv[3], 1.0f,
                     ui_radius(l->type == UW_LAYER_IMAGE ? UW_CLAMP(l->adjust.radius, 0.0f, 0.5f) * UW_MIN(d.w, d.h) : 0));
        if (ev.shine >= 0) {
            /* shine sweep: an additive soft band clipped to the box */
            uidraw_set_blend(1);
            f32 bx = d.x + d.w * ev.shine;
            UwColor c0 = uw_rgba(1, 1, 1, 0), c1 = uw_rgba(1, 1, 1, 0.35f);
            uidraw_rect_grad4((UwRect){ bx - d.w * 0.12f, d.y, d.w * 0.12f, d.h }, c0, c1, c0, c1, ui_radius(0));
            uidraw_rect_grad4((UwRect){ bx, d.y, d.w * 0.12f, d.h }, c1, c0, c1, c0, ui_radius(0));
            uidraw_set_blend((int)l->blend);
        }
        break;
    }
    case UW_LAYER_TEXT: {
        const UwText *tx = &l->text;
        if (!tx->text || !tx->text[0]) break;
        TextLayout L;
        layer_text_layout(r, l, &L);
        set_xf_shear(cx, cy, ev.rotation, ev.scale, tx->italic ? 0.2f : 0.0f);
        bool marquee = l->loop == UW_LOOP_MARQUEE;
        f32 box_w = marquee ? bw : 0;
        f32 ox = marquee ? -bw * 0.5f : -L.w * 0.5f, oy = -L.h * 0.5f;
        if (marquee) uidraw_push_scissor((UwRect){ cx - bw * 0.5f * ev.scale, cy - L.h * 0.6f * ev.scale, bw * ev.scale, L.h * 1.2f * ev.scale });
        int nchars = 0;
        for (const char *s = tx->text; *s;) { u32 cp; s += uw_utf8_decode(s, &cp); if (cp != '\n') nchars++; }
        f32 reveal = ev.reveal >= 0 ? ev.reveal * (nchars + 0.999f) : -1.0f;
        f32 shine_x = ox + (L.w) * ev.shine, shine_w = ev.shine >= 0 ? UW_MAX(L.px * 1.2f, L.w * 0.08f) : 0;
        if (tx->shadow > 0 && tx->shadow_color.a > 0) {
            f32 b = tx->shadow;
            int taps = b > 1 ? 9 : 1;
            UwColor sc = tx->shadow_color;
            sc.a /= (f32)(taps > 1 ? 5 : 1);
            for (int k = 0; k < taps; k++) {
                f32 ang = k * 2 * UW_PI / 8.0f;
                f32 rr = k == 0 ? 0 : b * 0.5f;
                draw_text_pass(r, tx, &L, ox, oy, sc, sc, reveal, 0, 0, tx->shadow_dx + cosf(ang) * rr, tx->shadow_dy + sinf(ang) * rr,
                               ev.marquee, box_w);
            }
        }
        if (tx->stroke > 0.1f && tx->stroke_color.a > 0) {
            int taps = tx->stroke > 4 ? 16 : 8;
            for (int k = 0; k < taps; k++) {
                f32 ang = k * 2 * UW_PI / taps;
                draw_text_pass(r, tx, &L, ox, oy, tx->stroke_color, tx->stroke_color, reveal, 0, 0, cosf(ang) * tx->stroke,
                               sinf(ang) * tx->stroke, ev.marquee, box_w);
            }
        }
        UwColor bottom = tx->gradient ? tx->color2 : tx->color;
        draw_text_pass(r, tx, &L, ox, oy, tx->color, bottom, reveal, shine_x, shine_w, 0, 0, ev.marquee, box_w);
        if (marquee) uidraw_pop_scissor();
        break;
    }
    case UW_LAYER_EFFECT: {
        /* procedural effects are axis-aligned GPU passes: flush the batch to keep order */
        uidraw_set_transform(NULL);
        uidraw_flush(canvas->rtv);
        f32 w = bw * ev.scale, h = bh * ev.scale;
        UwRect rc = { cx - w * 0.5f, cy - h * 0.5f, w, h };
        gfx_bind_gfx_target(canvas);
        gfx_set_scissor((int)g_layer_clip.x, (int)g_layer_clip.y, (int)g_layer_clip.w, (int)g_layer_clip.h);
        /* the layer's blend mode: screen / add let the effect's dark base colour vanish instead of covering what is below */
        static const GfxBlend k_bm[UW_BLEND_COUNT] = { GFX_BLEND_PREMUL, GFX_BLEND_ADD, GFX_BLEND_SCREEN, GFX_BLEND_MULTIPLY };
        g_fx_blend = k_bm[UW_CLAMP((int)l->blend, 0, UW_BLEND_COUNT - 1)];
        draw_fx(rc, l->effect, l->fx, l->fx_colors, anim_free_time(t), ev.opacity, l->fx_code);
        g_fx_blend = GFX_BLEND_PREMUL;
        gfx_set_scissor(0, 0, 0, 0);
        break;
    }
    case UW_LAYER_SCRIPT: {
        f32 a = ev.rotation * UW_PI / 180.0f, cs = cosf(a) * ev.scale, sn = sinf(a) * ev.scale;
        LayerScriptDraw d;
        memset(&d, 0, sizeof d);
        d.res = r;
        d.proj = p;
        d.layer = l;
        d.wall = wall;
        /* box space (0..bw, 0..bh) -> canvas: rotate / scale around the box centre */
        d.m[0] = cs; d.m[1] = sn; d.m[2] = -sn; d.m[3] = cs;
        d.m[4] = cx - cs * bw * 0.5f + sn * bh * 0.5f;
        d.m[5] = cy - sn * bw * 0.5f - cs * bh * 0.5f;
        d.w = bw;
        d.h = bh;
        d.opacity = ev.opacity;
        d.clip = wr;
        d.canvas = canvas;
        d.t = t;
        if (!g_layer_script_draw || !g_layer_script_draw(&d)) {
            set_xf(cx, cy, ev.rotation, ev.scale);
            script_placeholder(r, p, l, bw, bh);
        }
        break;
    }
    default: break;
    }
    uidraw_set_transform(NULL);
    uidraw_set_alpha(1.0f);
    uidraw_set_blend(0);
}

void layers_render(LayerRes *r, const UwProject *p, f64 t, i64 it, GfxTarget *canvas) {
    uidraw_begin(canvas->w, canvas->h);
    /* side walls, then the centre side areas, then the centre overlay on top of everything in the centre */
    static const UwWallId order[] = { UW_WALL_LEFT, UW_WALL_RIGHT, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT, UW_WALL_CENTER };
    for (int oi = 0; oi < (int)UW_ARRAY_COUNT(order); oi++) {
        UwWallId w = order[oi];
        UwRect wr = project_wall_rect(p, w);
        if (wr.w < 1) continue;
        UwWallId src = project_region_source(p, w);
        bool mirror = project_region_mirrored(p, w);
        /* layouts are authored for the design width of their source region (linked right side = left side; side
           areas following the playing clip): positions scale with the width actually drawn */
        UwRect lr = project_wall_rect_design(p, src);
        f32 xscale = lr.w > 0 ? wr.w / lr.w : 1.0f;
        /* joined regions are one surface: their layers may run across the border */
        g_layer_clip = project_region_joined(p, w) ? project_join_rect_live(p, w) : wr;
        uidraw_push_scissor(g_layer_clip);
        const UwWall *wall = &p->walls[src];
        for (size_t i = 0; i < uw_vec_len(wall->layers); i++)
            draw_layer(r, p, &wall->layers[i], w, wr, t, it, mirror, xscale, canvas);
        uidraw_pop_scissor();
    }
    if (g_layer_script_overlay) g_layer_script_overlay(r, p, canvas);
    uidraw_flush(canvas->rtv);
}
