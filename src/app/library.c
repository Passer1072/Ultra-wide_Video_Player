#include "library.h"
#include "editor_ui.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../project/venue.h"
#include "../gfx/image.h"
#include "yyjson.h"

static Library L;
static bool g_loaded;

/* ---- catalogue ---------------------------------------------------------------------------------------- */
static yyjson_doc *read_json(const char *rel) {
    char *root = library_root();
    char *p = uw_path_join(root, rel);
    void *data;
    size_t size;
    yyjson_doc *d = NULL;
    if (uw_read_file(p, &data, &size)) {
        d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
        uw_free(data);
    } else {
        UW_LOGW("library: missing %s", p);
    }
    uw_free(p);
    uw_free(root);
    return d;
}

static const char *js(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }
static f32 jf(yyjson_val *o, const char *k, f32 def) { yyjson_val *v = yyjson_obj_get(o, k); return yyjson_is_num(v) ? (f32)yyjson_get_num(v) : def; }
static UwColor jc(yyjson_val *o, const char *k, UwColor def) {
    UwColor c = def;
    const char *s = yyjson_get_str(yyjson_obj_get(o, k));
    if (s) refl_color_from_hex(s, &c);
    return c;
}
static int jenum(yyjson_val *o, const char *k, const char *const *names, int n, int def) {
    int v = refl_enum_parse(names, n, js(o, k));
    return v < 0 ? def : v;
}
#define CPY(dst, s) snprintf(dst, sizeof dst, "%s", s)

static void load_images(yyjson_val *arr, LibImage **out) {
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(arr, i, n, it) {
        LibImage e;
        memset(&e, 0, sizeof e);
        CPY(e.id, js(it, "id"));
        CPY(e.name, js(it, "name"));
        CPY(e.category, js(it, "category"));
        CPY(e.file, js(it, "file"));
        CPY(e.thumb, js(it, "thumb"));
        e.w = (int)jf(it, "w", 1920);
        e.h = (int)jf(it, "h", 1080);
        uw_vec_push(*out, e);
    }
}

static void load(void) {
    if (g_loaded) return;
    g_loaded = true;
    yyjson_doc *d = read_json("library.json");
    if (d) {
        load_images(yyjson_obj_get(yyjson_doc_get_root(d), "backgrounds"), &L.backgrounds);
        load_images(yyjson_obj_get(yyjson_doc_get_root(d), "decor"), &L.decor);
        yyjson_doc_free(d);
    }
    size_t i, n;
    yyjson_val *it;
    if ((d = read_json("effects.json"))) {
        yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "effects"), i, n, it) {
            LibEffect e;
            memset(&e, 0, sizeof e);
            CPY(e.id, js(it, "id"));
            CPY(e.name, js(it, "name"));
            CPY(e.category, js(it, "category"));
            e.effect = (UwEffect)jenum(it, "effect", ENUM_EFFECT, UW_FX_COUNT, 0);
            e.blend = (UwBlendMode)jenum(it, "blend", ENUM_BLEND, UW_BLEND_COUNT, UW_BLEND_SCREEN);
            yyjson_val *fx = yyjson_obj_get(it, "fx");
            for (int k = 0; k < 8; k++) e.fx[k] = (f32)yyjson_get_num(yyjson_arr_get(fx, (size_t)k));
            yyjson_val *cs = yyjson_obj_get(it, "colors");
            for (int k = 0; k < 4; k++) { e.colors[k] = uw_hex(0x000000, 1); const char *s = yyjson_get_str(yyjson_arr_get(cs, (size_t)k)); if (s) refl_color_from_hex(s, &e.colors[k]); }
            uw_vec_push(L.effects, e);
        }
        yyjson_doc_free(d);
    }
    if ((d = read_json("motions.json"))) {
        yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "motions"), i, n, it) {
            LibMotion m;
            memset(&m, 0, sizeof m);
            CPY(m.id, js(it, "id"));
            CPY(m.name, js(it, "name"));
            CPY(m.desc, js(it, "desc"));
            CPY(m.icon, js(it, "icon"));
            m.in = (UwAnimIn)jenum(it, "anim_in", ENUM_ANIM_IN, UW_IN_COUNT, 0);
            m.in_dur = jf(it, "in_dur", 0.8f);
            m.loop = (UwAnimLoop)jenum(it, "loop", ENUM_ANIM_LOOP, UW_LOOP_COUNT, 0);
            m.loop_speed = jf(it, "loop_speed", 1);
            m.loop_amount = jf(it, "loop_amount", 0.5f);
            m.out = (UwAnimIn)jenum(it, "anim_out", ENUM_ANIM_IN, UW_IN_COUNT, 0);
            m.out_dur = jf(it, "out_dur", 0.6f);
            uw_vec_push(L.motions, m);
        }
        yyjson_doc_free(d);
    }
    if ((d = read_json("textstyles.json"))) {
        yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "styles"), i, n, it) {
            LibTextStyle s;
            memset(&s, 0, sizeof s);
            CPY(s.id, js(it, "id"));
            CPY(s.name, js(it, "name"));
            CPY(s.category, js(it, "category"));
            CPY(s.sample, js(it, "sample"));
            CPY(s.font, js(it, "font"));
            s.weight = (int)jf(it, "weight", 700);
            s.size = jf(it, "size", 120);
            s.spacing = jf(it, "letter_spacing", 0);
            s.stroke = jf(it, "stroke", 0);
            s.shadow = jf(it, "shadow", 0);
            s.sdx = jf(it, "shadow_dx", 0);
            s.sdy = jf(it, "shadow_dy", 0);
            s.color = jc(it, "color", uw_hex(0xFFFFFF, 1));
            s.color2 = jc(it, "color2", s.color);
            s.stroke_color = jc(it, "stroke_color", uw_rgba(0, 0, 0, 0));
            s.shadow_color = jc(it, "shadow_color", uw_rgba(0, 0, 0, 0));
            s.gradient = yyjson_get_bool(yyjson_obj_get(it, "gradient"));
            s.loop = (UwAnimLoop)jenum(it, "loop", ENUM_ANIM_LOOP, UW_LOOP_COUNT, 0);
            uw_vec_push(L.styles, s);
        }
        yyjson_doc_free(d);
    }
    L.ntemplates = template_list(L.templates, 128);
    UW_LOGI("library: %d templates, %d backgrounds, %d effects, %d motions, %d text styles, %d decor", L.ntemplates,
            (int)uw_vec_len(L.backgrounds), (int)uw_vec_len(L.effects), (int)uw_vec_len(L.motions), (int)uw_vec_len(L.styles), (int)uw_vec_len(L.decor));
}

const Library *library_get(void) { load(); return &L; }

/* ---- thumbnails & previews ------------------------------------------------------------------------------- */
typedef struct LibThumb { char key[200]; GfxTexture tex; bool failed; } LThumb;
static LThumb *g_thumbs;

typedef struct Preview { GfxTarget rt; bool ready, queued, animate; u64 sig; } Preview;
static Preview g_fx[64], g_ts[64], g_tpl[128];

ID3D11ShaderResourceView *library_thumb(const char *rel, int *w, int *h) {
    for (size_t i = 0; i < uw_vec_len(g_thumbs); i++)
        if (!strcmp(g_thumbs[i].key, rel)) {
            if (g_thumbs[i].failed) return NULL;
            if (w) *w = g_thumbs[i].tex.w;
            if (h) *h = g_thumbs[i].tex.h;
            return g_thumbs[i].tex.srv;
        }
    LThumb t;
    memset(&t, 0, sizeof t);
    snprintf(t.key, sizeof t.key, "%s", rel);
    char *root = library_root();
    char r2[200];
    snprintf(r2, sizeof r2, "%s", rel);
    for (char *c = r2; *c; c++) if (*c == '/') *c = '\\';
    char *p = uw_path_join(root, r2);
    t.failed = !gfx_texture_load(&t.tex, p);
    uw_free(p);
    uw_free(root);
    uw_vec_push(g_thumbs, t);
    if (t.failed) return NULL;
    if (w) *w = t.tex.w;
    if (h) *h = t.tex.h;
    return g_thumbs[uw_vec_len(g_thumbs) - 1].tex.srv;
}

static ID3D11ShaderResourceView *preview_get(Preview *pv, int *w, int *h) {
    if (!pv->ready) { pv->queued = true; ui_request_redraw(); return NULL; }
    if (w) *w = pv->rt.w;
    if (h) *h = pv->rt.h;
    return pv->rt.srv;
}

ID3D11ShaderResourceView *library_effect_preview(int idx, bool animate, int *w, int *h) {
    if (idx < 0 || idx >= 64) return NULL;
    g_fx[idx].animate = animate;
    if (animate) { g_fx[idx].queued = true; ui_request_redraw(); }
    return preview_get(&g_fx[idx], w, h);
}
ID3D11ShaderResourceView *library_textstyle_preview(int idx, int *w, int *h) { return idx >= 0 && idx < 64 ? preview_get(&g_ts[idx], w, h) : NULL; }
ID3D11ShaderResourceView *library_template_preview(int idx, int *w, int *h) { return idx >= 0 && idx < 128 ? preview_get(&g_tpl[idx], w, h) : NULL; }

void library_invalidate_previews(void) {
    for (int i = 0; i < 128; i++) g_tpl[i].ready = false;
}

static void render_effect(int i, f64 t) {
    const LibEffect *e = &L.effects[i];
    Preview *pv = &g_fx[i];
    /* effects scale with pixel size: render at a wall-like resolution so the preview matches the real look */
    gfx_target_ensure(&pv->rt, 640, 360, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    gfx_bind_gfx_target(&pv->rt);
    gfx_clear(pv->rt.rtv, e->colors[3]);
    layers_draw_effect((UwRect){ 0, 0, 640, 360 }, e->effect, e->fx, e->colors, t, 1.0f);
    pv->ready = true;
}

static void style_to_text(const LibTextStyle *s, UwText *t, f32 size) {
    f32 k = s->size > 0 ? size / s->size : 1;
    uw_free(t->font);
    t->font = uw_strdup(s->font[0] ? s->font : "Noto Sans SC");
    t->size = size;
    t->weight = s->weight;
    t->color = s->color;
    t->gradient = s->gradient;
    t->color2 = s->color2;
    t->letter_spacing = s->spacing * k;
    t->stroke = s->stroke * k;
    t->stroke_color = s->stroke_color;
    t->shadow = s->shadow * k;
    t->shadow_color = s->shadow_color;
    t->shadow_dx = s->sdx * k;
    t->shadow_dy = s->sdy * k;
}

/* renders a tiny one-region project (text style previews) */
static void render_textstyle(int i) {
    const LibTextStyle *s = &L.styles[i];
    Preview *pv = &g_ts[i];
    const int W = 640, H = 168;
    UwProject *p = project_new();
    p->canvas_w = W;
    p->canvas_h = H;
    p->split[0] = W;
    p->split[1] = W;
    f32 lum = 0.3f * s->color.r + 0.59f * s->color.g + 0.11f * s->color.b;
    p->walls[UW_WALL_LEFT].bg.type = UW_BG_GRADIENT;
    p->walls[UW_WALL_LEFT].bg.c1 = lum < 0.45f ? uw_hex(0xF1F3F6, 1) : uw_hex(0x1A1D24, 1);
    p->walls[UW_WALL_LEFT].bg.c2 = lum < 0.45f ? uw_hex(0xE2E6EC, 1) : uw_hex(0x0D0F14, 1);
    Composer *c = composer_create();
    UwLayer l;
    project_defaults_layer(&l, UW_LAYER_TEXT);
    project_new_id(p, "L", l.id);
    l.text.text = uw_strdup(s->sample[0] ? s->sample : s->name);
    style_to_text(s, &l.text, 96);
    f32 bw, bh;
    layers_box(composer_res(c), &l, &bw, &bh);
    f32 fit = UW_MIN((W - 60) / UW_MAX(bw, 1.0f), (H - 30) / UW_MAX(bh, 1.0f));
    if (fit < 1) style_to_text(s, &l.text, 96 * fit);
    l.x = W * 0.5f;
    l.y = H * 0.5f;
    l.anim_in = UW_IN_NONE;
    uw_vec_push(p->walls[UW_WALL_LEFT].layers, l);
    GfxTarget canvas;
    memset(&canvas, 0, sizeof canvas);
    gfx_target_ensure(&canvas, W, H, UW_CANVAS_FORMAT, false);
    ComposeFrame cf;
    memset(&cf, 0, sizeof cf);
    cf.proj = p;
    cf.t = 0;
    composer_render(c, &cf, &canvas);
    gfx_target_ensure(&pv->rt, W, H, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    composer_present(&canvas, pv->rt.rtv, W, H, (UwRect){ 0, 0, (f32)W, (f32)H }, true);
    gfx_target_release(&canvas);
    composer_destroy(c);
    project_free(p);
    pv->ready = true;
}

/* ---- asset resolution ------------------------------------------------------------------------------------------- */
static const UwAsset *project_logo(void) {
    if (!E) return NULL;
    const UwAsset *first = NULL;
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        const UwAsset *a = &E->proj->assets[i];
        if (a->type != UW_ASSET_IMAGE) continue;
        if (a->name && (strstr(a->name, "logo") || strstr(a->name, "LOGO") || strstr(a->name, "Logo") || strstr(a->name, "标志"))) return a;
        if (!first && !(a->src_path && strstr(a->src_path, "assets\\library"))) first = a;
    }
    return first;
}

static void logo_placeholder(char *out, size_t n) {
    char *root = library_root();
    char *p = uw_path_join(root, "decor\\dec_logo_placeholder.png");
    snprintf(out, n, "%s", p);
    uw_free(p);
    uw_free(root);
}

/* temp projects (previews): reference the files directly */
static bool resolve_preview(void *user, const char *path, UwAssetType type, UwId out) {
    UwProject *p = (UwProject *)user;
    char buf[600];
    if (!strcmp(path, "$logo")) {
        const UwAsset *lg = project_logo();
        if (lg) {
            /* copy the asset record (works for package blobs too: same global asset source) */
            UwAsset a = *lg;
            a.name = lg->name ? uw_strdup(lg->name) : NULL;
            a.src_path = lg->src_path ? uw_strdup(lg->src_path) : NULL;
            a.blob = lg->blob ? uw_strdup(lg->blob) : NULL;
            uw_vec_push(p->assets, a);
            snprintf(out, UW_ID_LEN, "%s", a.id);
            return true;
        }
        logo_placeholder(buf, sizeof buf);
        path = buf;
        type = UW_ASSET_IMAGE;
    }
    for (size_t i = 0; i < uw_vec_len(p->assets); i++)
        if (p->assets[i].src_path && !uw_stricmp(p->assets[i].src_path, path)) { snprintf(out, UW_ID_LEN, "%s", p->assets[i].id); return true; }
    UwAsset a;
    memset(&a, 0, sizeof a);
    project_new_id(p, "lib", a.id);
    a.type = type;
    a.name = uw_strdup(uw_path_filename(path));
    a.src_path = uw_strdup(path);
    uw_vec_push(p->assets, a);
    snprintf(out, UW_ID_LEN, "%s", a.id);
    return true;
}

/* the open project: import (deduplicated by file path) */
static bool import_or_find(const char *path, UwId out) {
    for (size_t i = 0; i < uw_vec_len(E->proj->assets); i++) {
        const UwAsset *a = &E->proj->assets[i];
        if (a->src_path && !uw_stricmp(a->src_path, path)) { snprintf(out, UW_ID_LEN, "%s", a->id); return true; }
    }
    size_t before = uw_vec_len(E->proj->assets);
    char *paths[1] = { (char *)path };
    editor_import_quiet(true);
    editor_import(paths, 1, false);
    editor_import_quiet(false);
    if (uw_vec_len(E->proj->assets) <= before) return false;
    snprintf(out, UW_ID_LEN, "%s", E->proj->assets[uw_vec_len(E->proj->assets) - 1].id);
    return true;
}

static bool resolve_editor(void *user, const char *path, UwAssetType type, UwId out) {
    UW_UNUSED(user);
    UW_UNUSED(type);
    if (!strcmp(path, "$logo")) {
        const UwAsset *lg = project_logo();
        if (lg) { snprintf(out, UW_ID_LEN, "%s", lg->id); return true; }
        char buf[600];
        logo_placeholder(buf, sizeof buf);
        return import_or_find(buf, out);
    }
    return import_or_find(path, out);
}

static GfxTarget g_big;   /* full-size canvas shared by template previews */

static void render_template(int i) {
    Preview *pv = &g_tpl[i];
    UwProject *p = project_new();
    if (E) {
        UwVenue v;
        venue_from_project(E->proj, &v);
        venue_apply(p, &v);
    }
    p->walls[UW_WALL_CENTER].bg.type = UW_BG_GRADIENT;
    p->walls[UW_WALL_CENTER].bg.c1 = uw_hex(0x1F2430, 1);
    p->walls[UW_WALL_CENTER].bg.c2 = uw_hex(0x0E1117, 1);
    char err[256];
    template_apply_file(p, L.templates[i].path, resolve_preview, p, err, sizeof err);
    Composer *c = composer_create();
    gfx_target_ensure(&g_big, p->canvas_w, p->canvas_h, UW_CANVAS_FORMAT, true);
    ComposeFrame cf;
    memset(&cf, 0, sizeof cf);
    cf.proj = p;
    cf.t = 4.0;    /* entrance animations finished */
    composer_render(c, &cf, &g_big);
    ID3D11DeviceContext_GenerateMips(g_gfx->ctx, g_big.srv);
    /* two-up preview: left wall | right wall (the centre plays the user's video) */
    const int PW = 704, PH = 198, gap = 8;
    gfx_target_ensure(&pv->rt, PW, PH, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    gfx_bind_gfx_target(&pv->rt);
    gfx_clear(pv->rt.rtv, uw_hex(0x0B0D12, 1));
    f32 half = (PW - gap) * 0.5f;
    UwRect lw = project_wall_rect(p, UW_WALL_LEFT), rw = project_wall_rect(p, UW_WALL_RIGHT);
    for (int k = 0; k < 2; k++) {
        UwRect src = k == 0 ? lw : rw;
        if (src.w < 1) continue;
        /* cover-crop the wall into the half panel */
        f32 pa = half / PH, wa = src.w / src.h;
        if (wa > pa) { f32 nw = src.h * pa; src.x += (src.w - nw) * 0.5f; src.w = nw; }
        else { f32 nh = src.w / pa; src.y += (src.h - nh) * 0.5f; src.h = nh; }
        composer_present_region(&g_big, pv->rt.rtv, PW, PH, (UwRect){ k == 0 ? 0 : half + gap, 0, half, (f32)PH }, src);
    }
    composer_destroy(c);
    project_free(p);
    pv->ready = true;
}

void library_tick(void) {
    if (!g_loaded) return;
    f64 now = uw_time_now();
    int budget_tpl = 1, budget_ts = 4;
    for (int i = 0; i < (int)uw_vec_len(L.effects) && i < 64; i++) {
        Preview *pv = &g_fx[i];
        if (pv->queued || (pv->animate && pv->ready)) {
            render_effect(i, pv->animate ? fmod(now, 600.0) : 3.0);
            pv->queued = false;
        }
    }
    for (int i = 0; i < (int)uw_vec_len(L.styles) && i < 64 && budget_ts > 0; i++)
        if (g_ts[i].queued && !g_ts[i].ready) { render_textstyle(i); g_ts[i].queued = false; budget_ts--; }
    for (int i = 0; i < L.ntemplates && budget_tpl > 0; i++)
        if (g_tpl[i].queued && !g_tpl[i].ready) { render_template(i); g_tpl[i].queued = false; budget_tpl--; }
}

void library_reload_templates(void) {
    load();
    L.ntemplates = template_list(L.templates, 128);
    library_invalidate_previews();
}

void library_shutdown(void) {
    for (size_t i = 0; i < uw_vec_len(g_thumbs); i++) gfx_texture_release(&g_thumbs[i].tex);
    uw_vec_free(g_thumbs);
    for (int i = 0; i < 64; i++) { gfx_target_release(&g_fx[i].rt); gfx_target_release(&g_ts[i].rt); }
    for (int i = 0; i < 128; i++) gfx_target_release(&g_tpl[i].rt);
    gfx_target_release(&g_big);
}

/* ---- applying -------------------------------------------------------------------------------------------------- */
UwWallId library_default_target(void) {
    if (E->sel == SEL_WALL || E->sel == SEL_LAYER) {
        UwWallId w = E->sel_wall;
        if (E->sel == SEL_LAYER) project_find_layer(E->proj, E->sel_id, &w, NULL);
        return project_region_source(E->proj, w);
    }
    return project_region_source(E->proj, (UwWallId)E->focus_wall);
}

static char *lib_path(const char *rel) {
    char *root = library_root();
    char r2[200];
    snprintf(r2, sizeof r2, "%s", rel);
    for (char *c = r2; *c; c++) if (*c == '/') *c = '\\';
    char *p = uw_path_join(root, r2);
    uw_free(root);
    return p;
}

bool library_apply_background(int idx, UwWallId w) {
    load();
    if (idx < 0 || idx >= (int)uw_vec_len(L.backgrounds)) return false;
    char *p = lib_path(L.backgrounds[idx].file);
    UwId id;
    editor_txn_begin();
    bool ok = import_or_find(p, id);
    if (ok) {
        UwWallBg *bg = &E->proj->walls[w].bg;
        if (bg->type == UW_BG_VIDEO_BLUR) bg->custom_type = UW_BG_IMAGE;
        bg->type = UW_BG_IMAGE;
        bg->fit = UW_FIT_COVER;
        snprintf(bg->asset, UW_ID_LEN, "%s", id);
        editor_changed(true);
    }
    editor_txn_end();
    uw_free(p);
    if (ok) editor_status("%s 背景：%s", project_wall_name(w), L.backgrounds[idx].name);
    return ok;
}

bool library_apply_effect(int idx, UwWallId w, bool as_layer) {
    load();
    if (idx < 0 || idx >= (int)uw_vec_len(L.effects)) return false;
    const LibEffect *e = &L.effects[idx];
    editor_txn_begin();
    if (as_layer) {
        UwLayer *l = editor_add_layer(w, UW_LAYER_EFFECT, NULL, NULL);
        if (l) {
            l->effect = e->effect;
            memcpy(l->fx, e->fx, sizeof l->fx);
            memcpy(l->fx_colors, e->colors, sizeof l->fx_colors);
            l->blend = e->blend;
            uw_free(l->name);
            l->name = uw_strdup(e->name);
        }
    } else {
        UwWallBg *bg = &E->proj->walls[w].bg;
        if (bg->type == UW_BG_VIDEO_BLUR) bg->custom_type = UW_BG_EFFECT;
        bg->type = UW_BG_EFFECT;
        bg->effect = e->effect;
        memcpy(bg->fx, e->fx, sizeof bg->fx);
        memcpy(bg->fx_colors, e->colors, sizeof bg->fx_colors);
    }
    editor_changed(false);
    editor_txn_end();
    editor_status("%s：%s%s", project_wall_name(w), e->name, as_layer ? "（叠加图层）" : "（背景）");
    return true;
}

bool library_apply_motion(int idx, UwLayer *l) {
    load();
    if (!l || idx < 0 || idx >= (int)uw_vec_len(L.motions)) return false;
    const LibMotion *m = &L.motions[idx];
    l->anim_in = m->in;
    l->in_dur = m->in_dur;
    l->loop = m->loop;
    l->loop_speed = m->loop_speed;
    l->loop_amount = m->loop_amount;
    l->anim_out = m->out;
    l->out_dur = m->out_dur;
    if (m->loop == UW_LOOP_MARQUEE && l->type == UW_LAYER_TEXT && l->w < 200) {
        UwWallId w;
        project_find_layer(E->proj, l->id, &w, NULL);
        UwRect wr = project_wall_rect(E->proj, w);
        l->w = wr.w - 2.0f * E->proj->safe_margin;
    }
    editor_changed(false);
    editor_commit();
    /* replay from the start so the user sees the entrance */
    f64 s, e;
    project_layer_range(E->proj, l, &s, &e);
    editor_seek(s);
    return true;
}

UwLayer *library_apply_textstyle(int idx, UwLayer *l, UwWallId w) {
    load();
    if (idx < 0 || idx >= (int)uw_vec_len(L.styles)) return NULL;
    const LibTextStyle *s = &L.styles[idx];
    editor_txn_begin();
    if (!l || l->type != UW_LAYER_TEXT) {
        l = editor_add_layer(w, UW_LAYER_TEXT, NULL, s->sample[0] ? s->sample : "标题文字");
        if (!l) { editor_txn_end(); return NULL; }
        UwRect wr = project_wall_rect(E->proj, w);
        f32 size = s->size * UW_MIN(1.0f, wr.w / 1920.0f);
        style_to_text(s, &l->text, size);
    } else {
        style_to_text(s, &l->text, l->text.size > 0 ? l->text.size : s->size);
    }
    if (s->loop != UW_LOOP_NONE) { l->loop = s->loop; l->loop_speed = 0.5f; }
    editor_changed(false);
    editor_txn_end();
    return l;
}

bool library_add_decor(int idx, UwWallId w) {
    load();
    if (idx < 0 || idx >= (int)uw_vec_len(L.decor)) return false;
    char *p = lib_path(L.decor[idx].file);
    UwId id;
    editor_txn_begin();
    bool ok = import_or_find(p, id);
    if (ok) {
        UwLayer *l = editor_add_layer(w, UW_LAYER_IMAGE, id, NULL);
        if (l) {
            uw_free(l->name);
            l->name = uw_strdup(L.decor[idx].name);
            l->blend = strstr(L.decor[idx].id, "orb") || strstr(L.decor[idx].id, "streak") || strstr(L.decor[idx].id, "particles") ? UW_BLEND_SCREEN : UW_BLEND_NORMAL;
        }
    }
    editor_txn_end();
    uw_free(p);
    return ok;
}

bool library_apply_template(const char *path, char *err, size_t errn) {
    editor_txn_begin();
    bool ok = template_apply_file(E->proj, path, resolve_editor, NULL, err, errn);
    editor_changed(true);
    editor_txn_end();
    return ok;
}

int library_find(LibCat cat, const char *key) {
    load();
    if (!key) return -1;
    switch (cat) {
    case LIB_TEMPLATES: for (int i = 0; i < L.ntemplates; i++) if (!strcmp(L.templates[i].id, key) || !strcmp(L.templates[i].name, key)) return i; break;
    case LIB_BACKGROUNDS: for (size_t i = 0; i < uw_vec_len(L.backgrounds); i++) if (!strcmp(L.backgrounds[i].id, key) || !strcmp(L.backgrounds[i].name, key)) return (int)i; break;
    case LIB_DECOR: for (size_t i = 0; i < uw_vec_len(L.decor); i++) if (!strcmp(L.decor[i].id, key) || !strcmp(L.decor[i].name, key)) return (int)i; break;
    case LIB_EFFECTS: for (size_t i = 0; i < uw_vec_len(L.effects); i++) if (!strcmp(L.effects[i].id, key) || !strcmp(L.effects[i].name, key)) return (int)i; break;
    case LIB_MOTIONS: for (size_t i = 0; i < uw_vec_len(L.motions); i++) if (!strcmp(L.motions[i].id, key) || !strcmp(L.motions[i].name, key)) return (int)i; break;
    case LIB_TEXTSTYLES: for (size_t i = 0; i < uw_vec_len(L.styles); i++) if (!strcmp(L.styles[i].id, key) || !strcmp(L.styles[i].name, key)) return (int)i; break;
    default: break;
    }
    return -1;
}

const char *library_cat_name(LibCat c) {
    static const char *n[] = { "模板", "背景", "特效", "动效", "艺术字", "装饰" };
    return (unsigned)c < LIB_CAT_COUNT ? n[c] : "?";
}
