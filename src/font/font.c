#include "font.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef struct Face {
    FT_Face ft;
    void   *data;
    char   *path;
    int     cur_px;
} Face;

typedef struct Style {
    int faces[4];
    int nfaces;
    char *key;            /* cache key for file styles */
} Style;

typedef struct GlyphSlot {
    u64   key;            /* 0 = empty */
    Glyph g;
    u16   px_x, px_y;     /* atlas pixel position */
} GlyphSlot;

struct FontAtlas {
    int  size;
    u8  *pixels;
    GfxTexture tex;
    int  tex_size;
    int  shelf_x, shelf_y, shelf_h;
    int  dirty_x0, dirty_y0, dirty_x1, dirty_y1;
    u16  gen;
    bool reset_pending;
    GlyphSlot *slots;
    int  cap, count;
};

static FT_Library g_ft;
static Face *g_faces;          /* vec */
static Style g_styles[FONT_MAX_STYLES];
static int g_nstyles;
static FontAtlas *g_ui_atlas;
static char *g_assets;
static int g_cjk_faces[4];     /* light/regular, medium, bold, black */

/* ---- faces & styles ---------------------------------------------------------------- */
static int load_face(const char *path, int index) {
    for (size_t i = 0; i < uw_vec_len(g_faces); i++)
        if (g_faces[i].path && strcmp(g_faces[i].path, path) == 0 && g_faces[i].ft->face_index == index) return (int)i;
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) { UW_LOGW("font: cannot read %s", path); return -1; }
    FT_Face ft;
    if (FT_New_Memory_Face(g_ft, (const FT_Byte *)data, (FT_Long)size, index, &ft)) {
        UW_LOGW("font: cannot parse %s", path);
        uw_free(data);
        return -1;
    }
    FT_Select_Charmap(ft, FT_ENCODING_UNICODE);
    Face f = { ft, data, uw_strdup(path), 0 };
    uw_vec_push(g_faces, f);
    return (int)uw_vec_len(g_faces) - 1;
}

int font_add_style(const char *const *paths, int count) {
    if (g_nstyles >= FONT_MAX_STYLES) return -1;
    Style *s = &g_styles[g_nstyles];
    memset(s, 0, sizeof *s);
    for (int i = 0; i < count && s->nfaces < 4; i++) {
        int f = load_face(paths[i], 0);
        if (f >= 0) s->faces[s->nfaces++] = f;
    }
    if (!s->nfaces) return -1;
    return g_nstyles++;
}

static int add_style_faces(const int *faces, int n, const char *key) {
    if (g_nstyles >= FONT_MAX_STYLES) {
        static bool warned;
        if (!warned) { warned = true; UW_LOGW("font: style table full (%d), falling back to the default font", FONT_MAX_STYLES); }
        return 0;
    }
    Style *s = &g_styles[g_nstyles];
    memset(s, 0, sizeof *s);
    for (int i = 0; i < n && i < 4; i++) if (faces[i] >= 0) s->faces[s->nfaces++] = faces[i];
    s->key = key ? uw_strdup(key) : NULL;
    return g_nstyles++;
}

static int cjk_for_weight(int weight) {
    if (weight >= 850) return g_cjk_faces[3] >= 0 ? g_cjk_faces[3] : g_cjk_faces[2];
    if (weight >= 650) return g_cjk_faces[2];
    if (weight >= 500) return g_cjk_faces[1];
    return g_cjk_faces[0];
}

int font_style_for_file(const char *path, int weight) {
    char key[300];
    snprintf(key, sizeof key, "%s|%d", path ? path : "", weight);
    for (int i = 0; i < g_nstyles; i++)
        if (g_styles[i].key && strcmp(g_styles[i].key, key) == 0) return i;
    int idx = 0;
    char p[260];
    snprintf(p, sizeof p, "%s", path ? path : "");
    char *hash = strrchr(p, '#');
    if (hash) { idx = atoi(hash + 1); *hash = 0; }
    int faces[2] = { p[0] ? load_face(p, idx) : -1, cjk_for_weight(weight) };
    if (faces[0] < 0) faces[0] = faces[1], faces[1] = -1;
    return add_style_faces(faces, 2, key);
}

bool font_init(const char *assets_dir) {
    if (FT_Init_FreeType(&g_ft)) return false;
    g_assets = uw_strdup(assets_dir);
    char *dir = uw_path_join(assets_dir, "fonts");
    const char *latin[] = { "Inter-Regular.ttf", "Inter-Medium.ttf", "Inter-SemiBold.ttf", "Inter-Bold.ttf" };
    const char *cjk[] = { "NotoSansSC-Regular.otf", "NotoSansSC-Medium.otf", "NotoSansSC-Bold.otf", "NotoSansSC-Black.otf" };
    for (int i = 0; i < 4; i++) {
        char *p = uw_path_join(dir, cjk[i]);
        g_cjk_faces[i] = load_face(p, 0);
        uw_free(p);
    }
    if (g_cjk_faces[0] < 0) {
        /* fall back to the system's YaHei if the bundled font is missing */
        g_cjk_faces[0] = load_face("C:\\Windows\\Fonts\\msyh.ttc", 0);
        g_cjk_faces[1] = g_cjk_faces[0];
        g_cjk_faces[2] = load_face("C:\\Windows\\Fonts\\msyhbd.ttc", 0);
        g_cjk_faces[3] = g_cjk_faces[2];
    }
    int cjk_map[4] = { g_cjk_faces[0], g_cjk_faces[1], g_cjk_faces[1], g_cjk_faces[2] };
    for (int i = 0; i < 4; i++) {
        char *p = uw_path_join(dir, latin[i]);
        int faces[2] = { load_face(p, 0), cjk_map[i] };
        uw_free(p);
        if (faces[0] < 0) { faces[0] = faces[1]; faces[1] = -1; }
        add_style_faces(faces, 2, NULL);
    }
    char *ip = uw_path_join(dir, "lucide.ttf");
    int icon = load_face(ip, 0);
    uw_free(ip);
    int ifaces[2] = { icon, g_cjk_faces[0] };
    add_style_faces(ifaces, 2, NULL);
    uw_free(dir);
    g_ui_atlas = font_atlas_create(1024);
    UW_LOGI("fonts: %d faces, %d styles", (int)uw_vec_len(g_faces), g_nstyles);
    return g_nstyles >= FONT_UI_STYLE_COUNT && g_styles[0].nfaces > 0;
}

void font_shutdown(void) {
    font_atlas_destroy(g_ui_atlas);
    g_ui_atlas = NULL;
    for (size_t i = 0; i < uw_vec_len(g_faces); i++) {
        FT_Done_Face(g_faces[i].ft);
        uw_free(g_faces[i].data);
        uw_free(g_faces[i].path);
    }
    uw_vec_free(g_faces);
    for (int i = 0; i < g_nstyles; i++) uw_free(g_styles[i].key);
    g_nstyles = 0;
    FT_Done_FreeType(g_ft);
    uw_free(g_assets);
}

/* ---- atlas ---------------------------------------------------------------------------- */
FontAtlas *font_atlas_create(int size) {
    FontAtlas *a = UW_NEW(FontAtlas);
    a->size = size;
    a->pixels = (u8 *)uw_alloc((size_t)size * size);
    a->cap = 1024;
    a->slots = UW_NEW_ARRAY(GlyphSlot, a->cap);
    a->shelf_x = a->shelf_y = 1;
    a->gen = 1;
    a->dirty_x0 = a->dirty_y0 = 0;
    a->dirty_x1 = a->dirty_y1 = size;
    return a;
}

void font_atlas_destroy(FontAtlas *a) {
    if (!a) return;
    gfx_texture_release(&a->tex);
    uw_free(a->pixels);
    uw_free(a->slots);
    uw_free(a);
}

FontAtlas *font_ui_atlas(void) { return g_ui_atlas; }
u16 font_atlas_generation(FontAtlas *a) { return a->gen; }

static void atlas_reset(FontAtlas *a) {
    memset(a->pixels, 0, (size_t)a->size * a->size);
    memset(a->slots, 0, sizeof(GlyphSlot) * (size_t)a->cap);
    a->count = 0;
    a->shelf_x = a->shelf_y = 1;
    a->shelf_h = 0;
    a->gen++;
    a->dirty_x0 = a->dirty_y0 = 0;
    a->dirty_x1 = a->dirty_y1 = a->size;
    a->reset_pending = false;
}

static bool atlas_grow(FontAtlas *a) {
    if (a->size >= 4096) return false;
    int ns = a->size * 2;
    u8 *np = (u8 *)uw_alloc((size_t)ns * ns);
    for (int y = 0; y < a->size; y++) memcpy(np + (size_t)y * ns, a->pixels + (size_t)y * a->size, (size_t)a->size);
    uw_free(a->pixels);
    a->pixels = np;
    /* existing shelves keep their pixel coordinates; new space opens to the right/bottom */
    a->size = ns;
    a->dirty_x0 = a->dirty_y0 = 0;
    a->dirty_x1 = a->dirty_y1 = ns;
    return true;
}

static bool atlas_pack(FontAtlas *a, int w, int h, int *ox, int *oy) {
    for (int attempt = 0; attempt < 3; attempt++) {
        if (a->shelf_x + w + 1 > a->size) {
            a->shelf_y += a->shelf_h + 1;
            a->shelf_x = 1;
            a->shelf_h = 0;
        }
        if (a->shelf_y + h + 1 <= a->size && a->shelf_x + w + 1 <= a->size) {
            *ox = a->shelf_x;
            *oy = a->shelf_y;
            a->shelf_x += w + 1;
            if (h > a->shelf_h) a->shelf_h = h;
            return true;
        }
        if (!atlas_grow(a)) break;
    }
    a->reset_pending = true;
    return false;
}

static void map_grow(FontAtlas *a);

static GlyphSlot *map_find(FontAtlas *a, u64 key, bool insert) {
    if (insert && (a->count + 1) * 10 > a->cap * 7) map_grow(a);
    u32 mask = (u32)a->cap - 1;
    u32 h = (u32)(key ^ (key >> 29) ^ (key >> 47)) * 2654435761u;
    for (u32 i = h & mask;; i = (i + 1) & mask) {
        GlyphSlot *s = &a->slots[i];
        if (s->key == key) return s;
        if (s->key == 0) {
            if (!insert) return NULL;
            s->key = key;
            a->count++;
            return s;
        }
    }
}

static void map_grow(FontAtlas *a) {
    GlyphSlot *old = a->slots;
    int oldcap = a->cap;
    a->cap *= 2;
    a->slots = UW_NEW_ARRAY(GlyphSlot, a->cap);
    a->count = 0;
    for (int i = 0; i < oldcap; i++) {
        if (!old[i].key) continue;
        GlyphSlot *s = map_find(a, old[i].key, true);
        *s = old[i];
    }
    uw_free(old);
}

static int pick_face(const Style *st, u32 cp, FT_UInt *gi) {
    for (int i = 0; i < st->nfaces; i++) {
        FT_UInt g = FT_Get_Char_Index(g_faces[st->faces[i]].ft, cp);
        if (g) { *gi = g; return st->faces[i]; }
    }
    *gi = 0;
    return st->faces[0];
}

static void set_px(Face *f, int px) {
    if (f->cur_px != px) {
        FT_Set_Pixel_Sizes(f->ft, 0, (FT_UInt)px);
        f->cur_px = px;
    }
}

const Glyph *font_glyph(FontAtlas *a, int style, int px, u32 cp) {
    if (style < 0 || style >= g_nstyles) style = 0;
    if (px < 4) px = 4;
    if (px > 1024) px = 1024;
    u64 key = ((u64)(style + 1) << 52) | ((u64)px << 32) | (u64)cp;
    GlyphSlot *s = map_find(a, key, false);
    if (s && s->g.gen == a->gen) {
        s->g.u0 = (f32)s->px_x; s->g.v0 = (f32)s->px_y;
        s->g.u1 = (f32)(s->px_x + s->g.w); s->g.v1 = (f32)(s->px_y + s->g.h);
        return &s->g;
    }
    FT_UInt gi;
    int fi = pick_face(&g_styles[style], cp, &gi);
    Face *f = &g_faces[fi];
    set_px(f, px);
    Glyph g;
    memset(&g, 0, sizeof g);
    g.gen = a->gen;
    if (FT_Load_Glyph(f->ft, gi, FT_LOAD_TARGET_LIGHT | FT_LOAD_RENDER) != 0) {
        g.empty = true;
        g.advance = px * 0.5f;
    } else {
        FT_GlyphSlot sl = f->ft->glyph;
        g.advance = (f32)sl->advance.x / 64.0f;
        g.w = (i16)sl->bitmap.width;
        g.h = (i16)sl->bitmap.rows;
        g.bx = (i16)sl->bitmap_left;
        g.by = (i16)sl->bitmap_top;
        g.empty = g.w == 0 || g.h == 0;
    }
    u16 x = 0, y = 0;
    if (!g.empty) {
        int ox, oy;
        if (!atlas_pack(a, g.w, g.h, &ox, &oy)) {
            /* atlas full: draw nothing this frame, reset before the next one */
            static Glyph blank;
            blank = g;
            blank.empty = true;
            return &blank;
        }
        FT_Bitmap *bm = &f->ft->glyph->bitmap;
        for (int r = 0; r < g.h; r++) {
            const u8 *src = bm->buffer + (bm->pitch >= 0 ? r * bm->pitch : (g.h - 1 - r) * -bm->pitch);
            memcpy(a->pixels + (size_t)(oy + r) * a->size + ox, src, (size_t)g.w);
        }
        x = (u16)ox;
        y = (u16)oy;
        a->dirty_x0 = UW_MIN(a->dirty_x0, ox);
        a->dirty_y0 = UW_MIN(a->dirty_y0, oy);
        a->dirty_x1 = UW_MAX(a->dirty_x1, ox + g.w);
        a->dirty_y1 = UW_MAX(a->dirty_y1, oy + g.h);
    }
    s = map_find(a, key, true);
    s->g = g;
    s->px_x = x;
    s->px_y = y;
    s->g.u0 = (f32)x; s->g.v0 = (f32)y; s->g.u1 = (f32)(x + g.w); s->g.v1 = (f32)(y + g.h);
    return &s->g;
}

void font_atlas_flush(FontAtlas *a) {
    if (a->reset_pending) atlas_reset(a);
    if (!g_gfx) return;
    if (!a->tex.tex || a->tex_size != a->size) {
        gfx_texture_release(&a->tex);
        gfx_texture_create_r8(&a->tex, a->size, a->size, a->pixels, a->size);
        a->tex_size = a->size;
        a->dirty_x0 = a->dirty_y0 = a->size;
        a->dirty_x1 = a->dirty_y1 = 0;
        return;
    }
    if (a->dirty_x1 > a->dirty_x0 && a->dirty_y1 > a->dirty_y0) {
        int x0 = a->dirty_x0, y0 = a->dirty_y0;
        gfx_texture_update(&a->tex, x0, y0, a->dirty_x1 - x0, a->dirty_y1 - y0, a->pixels + (size_t)y0 * a->size + x0, a->size);
    }
    a->dirty_x0 = a->dirty_y0 = a->size;
    a->dirty_x1 = a->dirty_y1 = 0;
}

ID3D11ShaderResourceView *font_atlas_srv(FontAtlas *a) { return a->tex.srv; }

/* ---- metrics -------------------------------------------------------------------------------- */
static Face *primary(int style) {
    if (style < 0 || style >= g_nstyles) style = 0;
    return &g_faces[g_styles[style].faces[0]];
}

f32 font_ascent(int style, int px) {
    FT_Face f = primary(style)->ft;
    return (f32)f->ascender * px / (f32)f->units_per_EM;
}

f32 font_line_height(int style, int px) {
    FT_Face f = primary(style)->ft;
    return (f32)(f->ascender - f->descender) * px / (f32)f->units_per_EM;
}

f32 font_measure(int style, int px, const char *text, int len, f32 ls) {
    f32 w = 0;
    int n = 0;
    for (int i = 0; i < len;) {
        u32 cp;
        int k = uw_utf8_decode(text + i, &cp);
        i += k;
        if (cp == '\n' || cp == '\r') continue;
        const Glyph *g = font_glyph(g_ui_atlas, style, px, cp);
        w += g->advance;
        n++;
    }
    if (n > 1) w += ls * (f32)(n - 1);
    return w;
}

f32 font_x_of(int style, int px, const char *text, int len, int idx, f32 ls) {
    if (idx > len) idx = len;
    f32 x = 0;
    for (int i = 0; i < idx;) {
        u32 cp;
        int k = uw_utf8_decode(text + i, &cp);
        if (i + k > idx) break;
        i += k;
        x += font_glyph(g_ui_atlas, style, px, cp)->advance + ls;
    }
    return x;
}

int font_hit_index(int style, int px, const char *text, int len, f32 x, f32 ls) {
    f32 cx = 0;
    for (int i = 0; i < len;) {
        u32 cp;
        int k = uw_utf8_decode(text + i, &cp);
        f32 adv = font_glyph(g_ui_atlas, style, px, cp)->advance + ls;
        if (x < cx + adv * 0.5f) return i;
        cx += adv;
        i += k;
    }
    return len;
}

bool font_is_cjk(u32 cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0x20000 && cp <= 0x2FA1F);
}

static bool no_break_before(u32 cp) {
    static const u32 list[] = { 0xFF0C, 0x3002, 0x3001, 0xFF01, 0xFF1F, 0xFF1A, 0xFF1B, 0xFF09, 0x300D, 0x300F, 0x2026,
                                0x3011, 0x300B, 0xFF0E, ',', '.', '!', '?', ':', ';', ')', ']', '}', 0x201D, 0x2019 };
    for (size_t i = 0; i < UW_ARRAY_COUNT(list); i++) if (list[i] == cp) return true;
    return false;
}
static bool no_break_after(u32 cp) {
    static const u32 list[] = { 0xFF08, 0x300C, 0x300E, 0x3010, 0x300A, '(', '[', '{', 0x201C, 0x2018 };
    for (size_t i = 0; i < UW_ARRAY_COUNT(list); i++) if (list[i] == cp) return true;
    return false;
}

int font_wrap(int style, int px, const char *text, int len, f32 max_w, f32 ls, int *starts, int *lens, int max_lines) {
    int nlines = 0;
    int line_start = 0;
    f32 w = 0;
    int last_break = -1;       /* byte index where the next line may start */
    f32 w_at_break = 0;
    u32 prev = 0;
    for (int i = 0; i < len;) {
        u32 cp;
        int k = uw_utf8_decode(text + i, &cp);
        if (cp == '\n') {
            if (nlines < max_lines) { starts[nlines] = line_start; lens[nlines] = i - line_start; }
            nlines++;
            i += k;
            line_start = i;
            w = 0;
            last_break = -1;
            prev = 0;
            continue;
        }
        /* break opportunities before this character */
        if (i > line_start) {
            bool can = false;
            if (prev == ' ') can = true;
            else if ((font_is_cjk(cp) || font_is_cjk(prev)) && !no_break_before(cp) && !no_break_after(prev)) can = true;
            if (can) { last_break = i; w_at_break = w; }
        }
        f32 adv = font_glyph(g_ui_atlas, style, px, cp)->advance + ls;
        if (w + adv > max_w && i > line_start && cp != ' ') {
            int brk = last_break > line_start ? last_break : i;
            int end = brk;
            while (end > line_start && text[end - 1] == ' ') end--;
            if (nlines < max_lines) { starts[nlines] = line_start; lens[nlines] = end - line_start; }
            nlines++;
            line_start = brk;
            w = brk == i ? 0 : w - w_at_break;
            last_break = -1;
            if (brk == i) { prev = 0; continue; }
        }
        w += adv;
        prev = cp;
        i += k;
    }
    if (line_start < len || nlines == 0) {
        if (nlines < max_lines) { starts[nlines] = line_start; lens[nlines] = len - line_start; }
        nlines++;
    }
    return nlines;
}

/* ---- system fonts ------------------------------------------------------------------------------ */
static bool sfnt_name(FT_Face f, int name_id, u16 lang, char *out, size_t outn) {
    FT_UInt n = FT_Get_Sfnt_Name_Count(f);
    for (FT_UInt i = 0; i < n; i++) {
        FT_SfntName nm;
        if (FT_Get_Sfnt_Name(f, i, &nm)) continue;
        if (nm.name_id != name_id || nm.platform_id != TT_PLATFORM_MICROSOFT || nm.language_id != lang) continue;
        wchar_t buf[128];
        int cnt = UW_MIN((int)nm.string_len / 2, 127);
        for (int k = 0; k < cnt; k++) buf[k] = (wchar_t)((nm.string[k * 2] << 8) | nm.string[k * 2 + 1]);
        buf[cnt] = 0;
        char *u = uw_wide_to_utf8(buf);
        snprintf(out, outn, "%s", u);
        uw_free(u);
        return true;
    }
    return false;
}

static void scan_dir(const wchar_t *dir, FontFileInfo **out) {
    wchar_t pattern[MAX_PATH];
    swprintf(pattern, MAX_PATH, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        size_t L = wcslen(fd.cFileName);
        if (L < 5) continue;
        const wchar_t *ext = fd.cFileName + L - 4;
        if (_wcsicmp(ext, L".ttf") && _wcsicmp(ext, L".otf") && _wcsicmp(ext, L".ttc")) continue;
        wchar_t full[MAX_PATH];
        swprintf(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        char *path = uw_wide_to_utf8(full);
        FT_Face f;
        FT_Long nfaces = 1;
        for (FT_Long fi = 0; fi < nfaces && fi < 8; fi++) {
            if (FT_New_Face(g_ft, path, fi, &f)) break;
            nfaces = f->num_faces;
            FontFileInfo info;
            memset(&info, 0, sizeof info);
            if (!sfnt_name(f, TT_NAME_ID_FONT_FAMILY, 0x0804, info.family, sizeof info.family))
                snprintf(info.family, sizeof info.family, "%s", f->family_name ? f->family_name : "?");
            snprintf(info.style, sizeof info.style, "%s", f->style_name ? f->style_name : "");
            if (fi > 0) snprintf(info.path, sizeof info.path, "%s#%ld", path, (long)fi);
            else snprintf(info.path, sizeof info.path, "%s", path);
            uw_vec_push(*out, info);
            /* also findable by its English family name (templates use either) */
            char en[128] = { 0 };
            if (!sfnt_name(f, TT_NAME_ID_FONT_FAMILY, 0x0409, en, sizeof en) && f->family_name) snprintf(en, sizeof en, "%s", f->family_name);
            if (en[0] && strcmp(en, info.family)) {
                FontFileInfo alias = info;
                snprintf(alias.family, sizeof alias.family, "%s", en);
                uw_vec_push(*out, alias);
            }
            FT_Done_Face(f);
        }
        uw_free(path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

int font_list_system(FontFileInfo **out) {
    *out = NULL;
    /* fonts bundled with the app (art-text library) come first */
    wchar_t exe[MAX_PATH];
    DWORD el = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (el > 0 && el < MAX_PATH) {
        wchar_t *slash = wcsrchr(exe, L'\\');
        if (slash) {
            *slash = 0;
            wcscat(exe, L"\\assets\\fonts");
            scan_dir(exe, out);
        }
    }
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    wcscat(win, L"\\Fonts");
    scan_dir(win, out);
    wchar_t local[MAX_PATH];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) {
        wcscat(local, L"\\Microsoft\\Windows\\Fonts");
        scan_dir(local, out);
    }
    return (int)uw_vec_len(*out);
}
