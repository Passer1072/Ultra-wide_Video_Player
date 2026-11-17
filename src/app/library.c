#include "library.h"
#include <time.h>
#include "editor_ui.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../project/venue.h"
#include "../gfx/image.h"
#include "yyjson.h"
#include "stb_image_write.h"
#include "settings.h"

static Library L;
static bool g_loaded;

/* ---- catalogue ---------------------------------------------------------------------------------------- */
static yyjson_doc *read_json_path(const char *p) {
    void *data;
    size_t size;
    yyjson_doc *d = NULL;
    if (uw_read_file(p, &data, &size)) {
        d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
        uw_free(data);
    }
    return d;
}

char *library_user_dir(void) {
    char *s = settings_dir();
    char *d = uw_path_join(s, "library");
    uw_mkdirs(d);
    char *b = uw_path_join(d, "backgrounds");
    uw_mkdirs(b);
    uw_free(b);
    uw_free(s);
    return d;
}

static char *user_file(const char *name) {
    char *d = library_user_dir();
    char *p = uw_path_join(d, name);
    uw_free(d);
    return p;
}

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
#define CPY(dst, s) (snprintf(dst, sizeof dst, "%s", s), uw_utf8_cut(dst))

static void load_images(yyjson_val *arr, LibImage **out, bool user) {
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
        e.user = user;
        uw_vec_push(*out, e);
    }
}

static void parse_effects(yyjson_val *arr, bool user) {
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(arr, i, n, it) {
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
        for (int k = 0; k < 4; k++) { e.colors[k] = uw_hex(0x000000, 1); const char *c = yyjson_get_str(yyjson_arr_get(cs, (size_t)k)); if (c) refl_color_from_hex(c, &e.colors[k]); }
        e.user = user;
        uw_vec_push(L.effects, e);
    }
}

static void parse_motions(yyjson_val *arr, bool user) {
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(arr, i, n, it) {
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
        m.user = user;
        uw_vec_push(L.motions, m);
    }
}

static void parse_styles(yyjson_val *arr, bool user) {
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(arr, i, n, it) {
        LibTextStyle st;
        memset(&st, 0, sizeof st);
        CPY(st.id, js(it, "id"));
        CPY(st.name, js(it, "name"));
        CPY(st.category, js(it, "category"));
        CPY(st.sample, js(it, "sample"));
        CPY(st.font, js(it, "font"));
        st.weight = (int)jf(it, "weight", 700);
        st.size = jf(it, "size", 120);
        st.spacing = jf(it, "letter_spacing", 0);
        st.stroke = jf(it, "stroke", 0);
        st.shadow = jf(it, "shadow", 0);
        st.sdx = jf(it, "shadow_dx", 0);
        st.sdy = jf(it, "shadow_dy", 0);
        st.color = jc(it, "color", uw_hex(0xFFFFFF, 1));
        st.color2 = jc(it, "color2", st.color);
        st.stroke_color = jc(it, "stroke_color", uw_rgba(0, 0, 0, 0));
        st.shadow_color = jc(it, "shadow_color", uw_rgba(0, 0, 0, 0));
        st.gradient = yyjson_get_bool(yyjson_obj_get(it, "gradient"));
        st.italic = yyjson_get_bool(yyjson_obj_get(it, "italic"));
        st.loop = (UwAnimLoop)jenum(it, "loop", ENUM_ANIM_LOOP, UW_LOOP_COUNT, 0);
        st.user = user;
        uw_vec_push(L.styles, st);
    }
}

static void load(void) {
    if (g_loaded) return;
    g_loaded = true;
    yyjson_doc *d;
    /* the user's own presets (created in the editor or by the AI) come first in every list */
    char *p = user_file("user_library.json");
    if ((d = read_json_path(p))) {
        yyjson_val *r = yyjson_doc_get_root(d);
        load_images(yyjson_obj_get(r, "backgrounds"), &L.backgrounds, true);
        parse_effects(yyjson_obj_get(r, "effects"), true);
        parse_motions(yyjson_obj_get(r, "motions"), true);
        parse_styles(yyjson_obj_get(r, "styles"), true);
        yyjson_doc_free(d);
    }
    uw_free(p);
    if ((d = read_json("library.json"))) {
        load_images(yyjson_obj_get(yyjson_doc_get_root(d), "backgrounds"), &L.backgrounds, false);
        load_images(yyjson_obj_get(yyjson_doc_get_root(d), "decor"), &L.decor, false);
        yyjson_doc_free(d);
    }
    if ((d = read_json("effects.json"))) { parse_effects(yyjson_obj_get(yyjson_doc_get_root(d), "effects"), false); yyjson_doc_free(d); }
    if ((d = read_json("motions.json"))) { parse_motions(yyjson_obj_get(yyjson_doc_get_root(d), "motions"), false); yyjson_doc_free(d); }
    if ((d = read_json("textstyles.json"))) { parse_styles(yyjson_obj_get(yyjson_doc_get_root(d), "styles"), false); yyjson_doc_free(d); }
    L.ntemplates = template_list(L.templates, 128);
    UW_LOGI("library: %d templates, %d backgrounds, %d effects, %d motions, %d text styles, %d decor", L.ntemplates,
            (int)uw_vec_len(L.backgrounds), (int)uw_vec_len(L.effects), (int)uw_vec_len(L.motions), (int)uw_vec_len(L.styles), (int)uw_vec_len(L.decor));
}

/* ---- user presets: one JSON file, rewritten on every change ------------------------------------------------- */
static bool write_user_library(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, r);
    yyjson_mut_obj_add_int(d, r, "version", 1);
    char hx[10];
    yyjson_mut_val *bgs = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(L.backgrounds); i++) {
        const LibImage *e = &L.backgrounds[i];
        if (!e->user) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", e->id);
        yyjson_mut_obj_add_strcpy(d, o, "name", e->name);
        yyjson_mut_obj_add_strcpy(d, o, "category", e->category);
        yyjson_mut_obj_add_strcpy(d, o, "file", e->file);
        yyjson_mut_obj_add_strcpy(d, o, "thumb", e->thumb);
        yyjson_mut_obj_add_int(d, o, "w", e->w);
        yyjson_mut_obj_add_int(d, o, "h", e->h);
        yyjson_mut_arr_append(bgs, o);
    }
    yyjson_mut_obj_add_val(d, r, "backgrounds", bgs);
    yyjson_mut_val *fxs = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(L.effects); i++) {
        const LibEffect *e = &L.effects[i];
        if (!e->user) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", e->id);
        yyjson_mut_obj_add_strcpy(d, o, "name", e->name);
        yyjson_mut_obj_add_strcpy(d, o, "category", e->category);
        yyjson_mut_obj_add_str(d, o, "effect", ENUM_EFFECT[e->effect]);
        yyjson_mut_obj_add_str(d, o, "blend", ENUM_BLEND[e->blend]);
        yyjson_mut_val *fa = yyjson_mut_arr(d);
        for (int k = 0; k < 8; k++) yyjson_mut_arr_add_real(d, fa, e->fx[k]);
        yyjson_mut_obj_add_val(d, o, "fx", fa);
        yyjson_mut_val *ca = yyjson_mut_arr(d);
        for (int k = 0; k < 4; k++) { refl_color_to_hex(e->colors[k], hx); yyjson_mut_arr_add_strcpy(d, ca, hx); }
        yyjson_mut_obj_add_val(d, o, "colors", ca);
        yyjson_mut_arr_append(fxs, o);
    }
    yyjson_mut_obj_add_val(d, r, "effects", fxs);
    yyjson_mut_val *mos = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(L.motions); i++) {
        const LibMotion *m = &L.motions[i];
        if (!m->user) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", m->id);
        yyjson_mut_obj_add_strcpy(d, o, "name", m->name);
        yyjson_mut_obj_add_strcpy(d, o, "desc", m->desc);
        yyjson_mut_obj_add_str(d, o, "anim_in", ENUM_ANIM_IN[m->in]);
        yyjson_mut_obj_add_real(d, o, "in_dur", m->in_dur);
        yyjson_mut_obj_add_str(d, o, "loop", ENUM_ANIM_LOOP[m->loop]);
        yyjson_mut_obj_add_real(d, o, "loop_speed", m->loop_speed);
        yyjson_mut_obj_add_real(d, o, "loop_amount", m->loop_amount);
        yyjson_mut_obj_add_str(d, o, "anim_out", ENUM_ANIM_IN[m->out]);
        yyjson_mut_obj_add_real(d, o, "out_dur", m->out_dur);
        yyjson_mut_arr_append(mos, o);
    }
    yyjson_mut_obj_add_val(d, r, "motions", mos);
    yyjson_mut_val *sts = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(L.styles); i++) {
        const LibTextStyle *t = &L.styles[i];
        if (!t->user) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", t->id);
        yyjson_mut_obj_add_strcpy(d, o, "name", t->name);
        yyjson_mut_obj_add_strcpy(d, o, "category", t->category);
        yyjson_mut_obj_add_strcpy(d, o, "sample", t->sample);
        yyjson_mut_obj_add_strcpy(d, o, "font", t->font);
        yyjson_mut_obj_add_int(d, o, "weight", t->weight);
        yyjson_mut_obj_add_real(d, o, "size", t->size);
        yyjson_mut_obj_add_real(d, o, "letter_spacing", t->spacing);
        refl_color_to_hex(t->color, hx); yyjson_mut_obj_add_strcpy(d, o, "color", hx);
        yyjson_mut_obj_add_bool(d, o, "gradient", t->gradient);
        refl_color_to_hex(t->color2, hx); yyjson_mut_obj_add_strcpy(d, o, "color2", hx);
        yyjson_mut_obj_add_real(d, o, "stroke", t->stroke);
        refl_color_to_hex(t->stroke_color, hx); yyjson_mut_obj_add_strcpy(d, o, "stroke_color", hx);
        yyjson_mut_obj_add_real(d, o, "shadow", t->shadow);
        refl_color_to_hex(t->shadow_color, hx); yyjson_mut_obj_add_strcpy(d, o, "shadow_color", hx);
        yyjson_mut_obj_add_real(d, o, "shadow_dx", t->sdx);
        yyjson_mut_obj_add_real(d, o, "shadow_dy", t->sdy);
        yyjson_mut_obj_add_bool(d, o, "italic", t->italic);
        yyjson_mut_obj_add_str(d, o, "loop", ENUM_ANIM_LOOP[t->loop]);
        yyjson_mut_arr_append(sts, o);
    }
    yyjson_mut_obj_add_val(d, r, "styles", sts);
    size_t len;
    char *js2 = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(d);
    char *p = user_file("user_library.json");
    bool ok = js2 && uw_write_file(p, js2, len);
    uw_free(p);
    free(js2);
    return ok;
}

static void new_user_id(const char *prefix, char *out, size_t n) {
    static u32 seq;
    /* wall-clock seconds + a per-process counter: unique across sessions and within a burst of saves */
    snprintf(out, n, "u_%s_%08x%04x", prefix, (u32)time(NULL), (u32)(GetTickCount() + 0x9E37u * ++seq) & 0xFFFF);
}

static void reset_previews(void);

/* the user's own presets are listed first in every category: new ones go behind the existing user items */
static size_t nuser_effects(void) { size_t n = 0; while (n < uw_vec_len(L.effects) && L.effects[n].user) n++; return n; }
static size_t nuser_motions(void) { size_t n = 0; while (n < uw_vec_len(L.motions) && L.motions[n].user) n++; return n; }
static size_t nuser_styles(void) { size_t n = 0; while (n < uw_vec_len(L.styles) && L.styles[n].user) n++; return n; }
static size_t nuser_backgrounds(void) { size_t n = 0; while (n < uw_vec_len(L.backgrounds) && L.backgrounds[n].user) n++; return n; }

int library_user_save_effect(const LibEffect *e) {
    load();
    LibEffect c = *e;
    c.user = true;
    if (!c.category[0]) snprintf(c.category, sizeof c.category, "我的");
    int idx = -1;
    for (size_t i = 0; i < uw_vec_len(L.effects); i++)
        if (L.effects[i].user && ((c.id[0] && !strcmp(L.effects[i].id, c.id)) || !strcmp(L.effects[i].name, c.name))) idx = (int)i;
    if (idx >= 0) { if (!c.id[0]) snprintf(c.id, sizeof c.id, "%s", L.effects[idx].id); L.effects[idx] = c; }
    else { if (!c.id[0]) new_user_id("fx", c.id, sizeof c.id); idx = (int)nuser_effects(); uw_vec_insert(L.effects, (size_t)idx, c); }
    write_user_library();
    reset_previews();
    return idx;
}

int library_user_save_motion(const LibMotion *m) {
    load();
    LibMotion c = *m;
    c.user = true;
    int idx = -1;
    for (size_t i = 0; i < uw_vec_len(L.motions); i++)
        if (L.motions[i].user && ((c.id[0] && !strcmp(L.motions[i].id, c.id)) || !strcmp(L.motions[i].name, c.name))) idx = (int)i;
    if (idx >= 0) { if (!c.id[0]) snprintf(c.id, sizeof c.id, "%s", L.motions[idx].id); L.motions[idx] = c; }
    else { if (!c.id[0]) new_user_id("mo", c.id, sizeof c.id); idx = (int)nuser_motions(); uw_vec_insert(L.motions, (size_t)idx, c); }
    write_user_library();
    return idx;
}

int library_user_save_style(const LibTextStyle *t) {
    load();
    LibTextStyle c = *t;
    c.user = true;
    if (!c.category[0]) snprintf(c.category, sizeof c.category, "我的");
    int idx = -1;
    for (size_t i = 0; i < uw_vec_len(L.styles); i++)
        if (L.styles[i].user && ((c.id[0] && !strcmp(L.styles[i].id, c.id)) || !strcmp(L.styles[i].name, c.name))) idx = (int)i;
    if (idx >= 0) { if (!c.id[0]) snprintf(c.id, sizeof c.id, "%s", L.styles[idx].id); L.styles[idx] = c; }
    else { if (!c.id[0]) new_user_id("ts", c.id, sizeof c.id); idx = (int)nuser_styles(); uw_vec_insert(L.styles, (size_t)idx, c); }
    write_user_library();
    reset_previews();
    return idx;
}

/* RGBA8 image -> JPEG + 320x180 thumbnail in the user library */
int library_user_add_background(const u8 *rgba, int w, int h, const char *name, const char *category) {
    load();
    LibImage e;
    memset(&e, 0, sizeof e);
    new_user_id("bg", e.id, sizeof e.id);
    snprintf(e.name, sizeof e.name, "%s", name && name[0] ? name : "我的背景");
    snprintf(e.category, sizeof e.category, "%s", category && category[0] ? category : "我的");
    char *dir = library_user_dir();
    char fn[96], tn[96];
    snprintf(fn, sizeof fn, "backgrounds\\%s.jpg", e.id);
    snprintf(tn, sizeof tn, "backgrounds\\%s_thumb.jpg", e.id);
    char *fp = uw_path_join(dir, fn), *tp = uw_path_join(dir, tn);
    bool ok = stbi_write_jpg(fp, w, h, 4, rgba, 92) != 0;
    /* thumbnail: box filter down to 320 x 180 (cover) */
    const int TW = 320, TH = 180;
    u8 *th = (u8 *)uw_alloc((size_t)TW * TH * 4);
    f32 sc = UW_MAX((f32)TW / w, (f32)TH / h);
    f32 ox = (w * sc - TW) * 0.5f, oy = (h * sc - TH) * 0.5f;
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            int x0 = (int)((x + ox) / sc), x1 = UW_MAX(x0 + 1, (int)((x + 1 + ox) / sc));
            int y0 = (int)((y + oy) / sc), y1 = UW_MAX(y0 + 1, (int)((y + 1 + oy) / sc));
            u32 acc[4] = { 0 }, cnt = 0;
            for (int yy = UW_MAX(y0, 0); yy < UW_MIN(y1, h); yy++)
                for (int xx = UW_MAX(x0, 0); xx < UW_MIN(x1, w); xx++) {
                    const u8 *px = rgba + ((size_t)yy * w + xx) * 4;
                    for (int k = 0; k < 4; k++) acc[k] += px[k];
                    cnt++;
                }
            for (int k = 0; k < 4; k++) th[((size_t)y * TW + x) * 4 + k] = (u8)(cnt ? acc[k] / cnt : 0);
        }
    ok = ok && stbi_write_jpg(tp, TW, TH, 4, th, 85) != 0;
    uw_free(th);
    snprintf(e.file, sizeof e.file, "%s", fp);
    snprintf(e.thumb, sizeof e.thumb, "%s", tp);
    e.w = w;
    e.h = h;
    e.user = true;
    uw_free(fp);
    uw_free(tp);
    uw_free(dir);
    if (!ok) return -1;
    size_t at = nuser_backgrounds();
    uw_vec_insert(L.backgrounds, at, e);
    write_user_library();
    reset_previews();
    return (int)at;
}

bool library_user_delete(LibCat cat, const char *key) {
    int idx = library_find(cat, key);
    if (idx < 0) return false;
    switch (cat) {
    case LIB_EFFECTS: if (!L.effects[idx].user) return false; uw_vec_remove(L.effects, (size_t)idx); break;
    case LIB_MOTIONS: if (!L.motions[idx].user) return false; uw_vec_remove(L.motions, (size_t)idx); break;
    case LIB_TEXTSTYLES: if (!L.styles[idx].user) return false; uw_vec_remove(L.styles, (size_t)idx); break;
    case LIB_BACKGROUNDS: {
        if (!L.backgrounds[idx].user) return false;
        wchar_t *w1 = uw_utf8_to_wide(L.backgrounds[idx].file), *w2 = uw_utf8_to_wide(L.backgrounds[idx].thumb);
        DeleteFileW(w1);
        DeleteFileW(w2);
        uw_free(w1);
        uw_free(w2);
        uw_vec_remove(L.backgrounds, (size_t)idx);
        break;
    }
    case LIB_TEMPLATES: {
        if (!L.templates[idx].user) return false;
        template_delete(L.templates[idx].path);
        library_reload_templates();
        return true;
    }
    default: return false;
    }
    write_user_library();
    reset_previews();
    return true;
}

const Library *library_get(void) { load(); return &L; }

/* ---- thumbnails & previews ------------------------------------------------------------------------------- */
typedef struct LibThumb { char key[200]; GfxTexture tex; bool failed; } LThumb;
static LThumb *g_thumbs;

typedef struct Preview { GfxTarget rt; bool ready, queued, animate; u64 sig; } Preview;
#define MAX_PREVIEWS 256
static Preview g_fx[MAX_PREVIEWS], g_ts[MAX_PREVIEWS], g_tpl[128];

static void reset_previews(void) {
    for (int i = 0; i < MAX_PREVIEWS; i++) { g_fx[i].ready = false; g_ts[i].ready = false; }
}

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
    char r2[260];
    snprintf(r2, sizeof r2, "%s", rel);
    for (char *c = r2; *c; c++) if (*c == '/') *c = '\\';
    char *p = (r2[0] && r2[1] == ':') ? uw_strdup(r2) : uw_path_join(root, r2);   /* user items store absolute paths */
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
    if (idx < 0 || idx >= MAX_PREVIEWS) return NULL;
    g_fx[idx].animate = animate;
    if (animate) { g_fx[idx].queued = true; ui_request_redraw(); }
    return preview_get(&g_fx[idx], w, h);
}
ID3D11ShaderResourceView *library_textstyle_preview(int idx, int *w, int *h) { return idx >= 0 && idx < MAX_PREVIEWS ? preview_get(&g_ts[idx], w, h) : NULL; }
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
    /* preview in wall order: left wall | left side area | (the user's video) | right side area | right wall.
       The side areas are narrow panels cropped around their content, which sits towards the video. */
    const int PW = 704, PH = 198;
    gfx_target_ensure(&pv->rt, PW, PH, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    gfx_bind_gfx_target(&pv->rt);
    gfx_clear(pv->rt.rtv, uw_hex(0x0B0D12, 1));
    UwRect bl = project_wall_rect(p, UW_ZONE_BAR_LEFT), br = project_wall_rect(p, UW_ZONE_BAR_RIGHT);
    bool bars = bl.w >= 1 && br.w >= 1 && (project_region_custom(p, UW_ZONE_BAR_LEFT) || project_region_custom(p, UW_ZONE_BAR_RIGHT));
    const f32 gap = 4, mid = 10, barw = bars ? 84.0f : 0.0f;
    f32 wallw = bars ? (PW - 2 * barw - 2 * gap - mid) * 0.5f : (PW - 8) * 0.5f;
    struct { UwRect src; f32 x, w, focus; } panel[4] = {
        { project_wall_rect(p, UW_WALL_LEFT), 0, wallw, 0.5f },
        { bl, wallw + gap, barw, 0.56f },
        { br, wallw + gap + barw + mid, barw, 0.44f },
        { project_wall_rect(p, UW_WALL_RIGHT), PW - wallw, wallw, 0.5f },
    };
    for (int k = 0; k < 4; k++) {
        UwRect src = panel[k].src;
        if (src.w < 1 || panel[k].w < 1) continue;
        /* cover-crop the region into its panel, keeping the focus point in view */
        f32 pa = panel[k].w / PH, wa = src.w / src.h;
        if (wa > pa) {
            f32 nw = src.h * pa;
            src.x += UW_CLAMP(src.w * panel[k].focus - nw * 0.5f, 0.0f, src.w - nw);
            src.w = nw;
        } else { f32 nh = src.w / pa; src.y += (src.h - nh) * 0.5f; src.h = nh; }
        composer_present_region(&g_big, pv->rt.rtv, PW, PH, (UwRect){ panel[k].x, 0, panel[k].w, (f32)PH }, src);
    }
    composer_destroy(c);
    project_free(p);
    pv->ready = true;
}

void library_tick(void) {
    if (!g_loaded) return;
    f64 now = uw_time_now();
    int budget_tpl = 1, budget_ts = 4;
    for (int i = 0; i < (int)uw_vec_len(L.effects) && i < MAX_PREVIEWS; i++) {
        Preview *pv = &g_fx[i];
        if (pv->queued || (pv->animate && pv->ready)) {
            render_effect(i, pv->animate ? fmod(now, 600.0) : 3.0);
            pv->queued = false;
        }
    }
    for (int i = 0; i < (int)uw_vec_len(L.styles) && i < MAX_PREVIEWS && budget_ts > 0; i++)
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
    for (int i = 0; i < MAX_PREVIEWS; i++) { gfx_target_release(&g_fx[i].rt); gfx_target_release(&g_ts[i].rt); }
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
    if (rel[0] && rel[1] == ':') return uw_strdup(rel);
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
        l->text.italic = s->italic;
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

bool library_apply_template(const char *path, char *err, size_t errn) { return library_apply_template_regions(path, 0, NULL, err, errn); }

bool library_apply_template_regions(const char *path, u32 region_mask, TplApplyReport *rep, char *err, size_t errn) {
    editor_txn_begin();
    bool ok = template_apply_file_ex(E->proj, path, region_mask, resolve_editor, NULL, rep, err, errn);
    editor_changed(true);
    editor_txn_end();
    return ok;
}

static void region_list(u32 bits, bool with_mode, char *out, size_t n) {
    static const char *mn[] = { "跟随模板", "自定义", "锁定" };
    out[0] = 0;
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (!(bits & (1u << w))) continue;
        size_t l = strlen(out);
        snprintf(out + l, n - l, "%s%s%s%s%s", l ? "、" : "", project_wall_name((UwWallId)w), with_mode ? "（" : "",
                 with_mode ? mn[UW_CLAMP((int)E->proj->walls[w].mode, 0, 2)] : "", with_mode ? "）" : "");
    }
}

const char *library_template_report(const TplApplyReport *r, const char *name) {
    static char msg[640];
    char a[200], s[240];
    region_list(r->applied, false, a, sizeof a);
    region_list(r->skipped, true, s, sizeof s);
    if (!r->applied) {
        snprintf(msg, sizeof msg, "没有套用：%s不跟随模板。可在区域属性里把“模板”改为“跟随模板”。", s[0] ? s : "相关区域");
        return msg;
    }
    int o = snprintf(msg, sizeof msg, "已把「%s」套用到%s", name, a);
    if (r->carried) o += snprintf(msg + o, sizeof msg - o, "，保留了你编辑过的 %d 处文字/图片", r->carried);
    if (s[0]) o += snprintf(msg + o, sizeof msg - o, "；未改动：%s", s);
    if (r->unplaced[0]) o += snprintf(msg + o, sizeof msg - o, "；新模板里没有位置放：%s（内容已保存，换回有该位置的模板会自动恢复）", r->unplaced);
    snprintf(msg + o, sizeof msg - o, "。Ctrl+Z 可撤销");
    return msg;
}

bool library_apply_template_ui(int index, u32 region_mask) {
    if (index < 0 || index >= L.ntemplates) return false;
    char err[256];
    TplApplyReport r;
    if (!library_apply_template_regions(L.templates[index].path, region_mask, &r, err, sizeof err)) {
        ui_toast(UI_TOAST_ERROR, "套用失败：%s", err);
        return false;
    }
    ui_toast(r.applied ? UI_TOAST_SUCCESS : UI_TOAST_WARNING, "%s", library_template_report(&r, L.templates[index].name));
    return r.applied != 0;
}

#define FIND_PREFER_USER(vec, n)                                                                                           \
    for (int pass = 0; pass < 2; pass++)                                                                                   \
        for (size_t i = 0; i < (size_t)(n); i++)                                                                           \
            if ((pass || (vec)[i].user) && (!strcmp((vec)[i].id, key) || !strcmp((vec)[i].name, key))) return (int)i;

int library_find(LibCat cat, const char *key) {
    load();
    if (!key) return -1;
    switch (cat) {
    case LIB_TEMPLATES: FIND_PREFER_USER(L.templates, L.ntemplates); break;
    case LIB_BACKGROUNDS: FIND_PREFER_USER(L.backgrounds, uw_vec_len(L.backgrounds)); break;
    case LIB_EFFECTS: FIND_PREFER_USER(L.effects, uw_vec_len(L.effects)); break;
    case LIB_MOTIONS: FIND_PREFER_USER(L.motions, uw_vec_len(L.motions)); break;
    case LIB_TEXTSTYLES: FIND_PREFER_USER(L.styles, uw_vec_len(L.styles)); break;
    default: break;
    }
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

/* ---- baking: canvas region / procedural effect -> still library background ------------------------------- */
int library_bake_region(UwWallId w, bool include_layers, const char *name, char *err, size_t errn) {
    if (!E || (int)w < 0 || w >= UW_REGION_COUNT) { snprintf(err, errn, "区域无效"); return -1; }
    UwRect R = project_wall_rect(E->proj, w);
    if (R.w < 2 || R.h < 2) { snprintf(err, errn, "这个区域当前宽度为 0"); return -1; }
    /* optionally hide the region's layers so only the background is captured */
    UwWallId src = project_region_source(E->proj, w);
    UwLayer *ls = E->proj->walls[src].layers;
    bool *vis = NULL;
    if (!include_layers)
        for (size_t i = 0; i < uw_vec_len(ls); i++) { uw_vec_push(vis, ls[i].visible); ls[i].visible = false; }
    editor_render_canvas_now(true);
    int W = (int)R.w, H = (int)R.h;
    GfxTarget rt;
    memset(&rt, 0, sizeof rt);
    int idx = -1;
    if (gfx_target_ensure(&rt, W, H, DXGI_FORMAT_R8G8B8A8_UNORM, false)) {
        composer_present_region(&E->canvas, rt.rtv, W, H, (UwRect){ 0, 0, (f32)W, (f32)H }, R);
        u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
        if (gfx_readback_rgba8(&rt, px)) idx = library_user_add_background(px, W, H, name, "我的");
        uw_free(px);
    }
    gfx_target_release(&rt);
    if (!include_layers)
        for (size_t i = 0; i < uw_vec_len(ls) && i < uw_vec_len(vis); i++) ls[i].visible = vis[i];
    uw_vec_free(vis);
    E->canvas_dirty = true;
    if (idx < 0) snprintf(err, errn, "保存图片失败");
    return idx;
}

int library_generate_background(UwEffect fx, const f32 *params, const UwColor *cols, f64 t, int w, int h, const char *name) {
    w = UW_CLAMP(w, 64, 8192);
    h = UW_CLAMP(h, 64, 4320);
    GfxTarget rt;
    memset(&rt, 0, sizeof rt);
    int idx = -1;
    if (gfx_target_ensure(&rt, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, false)) {
        gfx_bind_gfx_target(&rt);
        gfx_clear(rt.rtv, cols[3]);
        layers_draw_effect((UwRect){ 0, 0, (f32)w, (f32)h }, fx, params, cols, t, 1.0f);
        u8 *px = (u8 *)uw_alloc((size_t)w * h * 4);
        if (gfx_readback_rgba8(&rt, px)) idx = library_user_add_background(px, w, h, name, "我的");
        uw_free(px);
    }
    gfx_target_release(&rt);
    return idx;
}

void library_style_from_layer(const UwLayer *l, LibTextStyle *o) {
    const UwText *t = &l->text;
    memset(o, 0, sizeof *o);
    snprintf(o->font, sizeof o->font, "%s", t->font ? t->font : "Noto Sans SC");
    snprintf(o->sample, sizeof o->sample, "%.60s", t->text ? t->text : "");
    for (char *c = o->sample; *c; c++) if (*c == '\n') *c = ' ';
    o->weight = t->weight;
    o->size = t->size * l->scale;
    o->spacing = t->letter_spacing * l->scale;
    o->stroke = t->stroke * l->scale;
    o->shadow = t->shadow * l->scale;
    o->sdx = t->shadow_dx * l->scale;
    o->sdy = t->shadow_dy * l->scale;
    o->color = t->color;
    o->color2 = t->color2;
    o->gradient = t->gradient;
    o->italic = t->italic;
    o->stroke_color = t->stroke_color;
    o->shadow_color = t->shadow_color;
    o->loop = l->loop == UW_LOOP_SHINE || l->loop == UW_LOOP_PULSE ? l->loop : UW_LOOP_NONE;
}

void library_motion_from_layer(const UwLayer *l, LibMotion *o) {
    memset(o, 0, sizeof *o);
    o->in = l->anim_in;
    o->in_dur = l->in_dur;
    o->loop = l->loop;
    o->loop_speed = l->loop_speed;
    o->loop_amount = l->loop_amount;
    o->out = l->anim_out;
    o->out_dur = l->out_dur;
}
