#include "template.h"
#include "project_json.h"
#include "refl.h"
#include "venue.h"
#include "../app/settings.h"
#include "../compose/layers.h"
#include "yyjson.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

char *library_root(void) {
    char *d = uw_exe_dir();
    char *r = uw_path_join(d, "assets\\library");
    uw_free(d);
    return r;
}

char *template_user_dir(void) {
    char *s = settings_dir();
    char *d = uw_path_join(s, "templates");
    uw_mkdirs(d);
    uw_free(s);
    return d;
}

static char *builtin_dir(void) {
    char *d = uw_exe_dir();
    char *r = uw_path_join(d, "assets\\templates");
    uw_free(d);
    return r;
}

/* ---- base64 ------------------------------------------------------------------------------------------ */
static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *b64_encode(const u8 *d, size_t n) {
    char *out = (char *)uw_alloc((n + 2) / 3 * 4 + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i += 3) {
        u32 v = (u32)d[i] << 16 | (i + 1 < n ? (u32)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out[k++] = k_b64[(v >> 18) & 63];
        out[k++] = k_b64[(v >> 12) & 63];
        out[k++] = i + 1 < n ? k_b64[(v >> 6) & 63] : '=';
        out[k++] = i + 2 < n ? k_b64[v & 63] : '=';
    }
    out[k] = 0;
    return out;
}

static u8 *b64_decode(const char *s, size_t *out_n) {
    static int8_t rev[256];
    static bool init;
    if (!init) { memset(rev, -1, sizeof rev); for (int i = 0; i < 64; i++) rev[(u8)k_b64[i]] = (int8_t)i; init = true; }
    size_t n = strlen(s);
    u8 *out = (u8 *)uw_alloc(n / 4 * 3 + 3);
    size_t k = 0;
    u32 acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int v = rev[(u8)s[i]];
        if (v < 0) continue;
        acc = acc << 6 | (u32)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out[k++] = (u8)(acc >> bits); }
    }
    *out_n = k;
    return out;
}

/* ---- listing ------------------------------------------------------------------------------------------- */
static bool read_info(const char *path, UwTemplateInfo *t, bool user) {
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) return false;
    /* only the header matters: stop parsing large embedded payloads early is not possible with yyjson, fine */
    yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
    if (!yyjson_is_obj(r) || !yyjson_is_obj(yyjson_obj_get(r, "regions"))) { if (d) yyjson_doc_free(d); return false; }
    memset(t, 0, sizeof *t);
    const char *fn = uw_path_filename(path);
    snprintf(t->id, sizeof t->id, "%s", fn);
    char *dot = strrchr(t->id, '.');
    if (dot) *dot = 0;
    const char *s;
    snprintf(t->name, sizeof t->name, "%s", (s = yyjson_get_str(yyjson_obj_get(r, "name"))) ? s : t->id);
    snprintf(t->category, sizeof t->category, "%s", (s = yyjson_get_str(yyjson_obj_get(r, "category"))) ? s : (user ? "我的模板" : "其他"));
    snprintf(t->desc, sizeof t->desc, "%s", (s = yyjson_get_str(yyjson_obj_get(r, "description"))) ? s : "");
    snprintf(t->path, sizeof t->path, "%s", path);
    t->user = user;
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(yyjson_obj_get(r, "palette"), i, n, it) if (t->npalette < 4 && yyjson_is_str(it)) snprintf(t->palette[t->npalette++], 10, "%s", yyjson_get_str(it));
    yyjson_doc_free(d);
    return true;
}

static void scan(const char *dir, bool user, UwTemplateInfo *out, int max, int *n) {
    char *pat = uw_path_join(dir, "*.uwtpl");
    wchar_t *wp = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (*n >= max) break;
            char *fn = uw_wide_to_utf8(fd.cFileName);
            char *full = uw_path_join(dir, fn);
            if (read_info(full, &out[*n], user)) (*n)++;
            uw_free(full);
            uw_free(fn);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(wp);
    uw_free(pat);
}

int template_list(UwTemplateInfo *out, int max) {
    int n = 0;
    char *b = builtin_dir();
    scan(b, false, out, max, &n);
    uw_free(b);
    int nb = n;
    /* built-ins are numbered ("01_xxx.uwtpl"): keep file order */
    for (int i = 0; i < nb; i++)
        for (int k = i + 1; k < nb; k++)
            if (strcmp(out[k].id, out[i].id) < 0) { UwTemplateInfo t = out[i]; out[i] = out[k]; out[k] = t; }
    char *u = template_user_dir();
    scan(u, true, out, max, &n);
    uw_free(u);
    return n;
}

bool template_find(const char *key, UwTemplateInfo *out) {
    if (!key || !key[0]) return false;
    UwTemplateInfo all[128];
    int n = template_list(all, 128);
    for (int i = 0; i < n; i++)
        if (!strcmp(all[i].name, key) || !strcmp(all[i].id, key)) { *out = all[i]; return true; }
    return false;
}

/* ---- apply ---------------------------------------------------------------------------------------------- */
static UwAssetType guess_type(const char *path) {
    if (uw_str_ends_with_ci(path, ".png") || uw_str_ends_with_ci(path, ".jpg") || uw_str_ends_with_ci(path, ".jpeg") ||
        uw_str_ends_with_ci(path, ".webp") || uw_str_ends_with_ci(path, ".bmp") || uw_str_ends_with_ci(path, ".gif"))
        return UW_ASSET_IMAGE;
    if (uw_str_ends_with_ci(path, ".ttf") || uw_str_ends_with_ci(path, ".otf")) return UW_ASSET_FONT;
    if (uw_str_ends_with_ci(path, ".mp3") || uw_str_ends_with_ci(path, ".wav") || uw_str_ends_with_ci(path, ".m4a") || uw_str_ends_with_ci(path, ".aac"))
        return UW_ASSET_AUDIO;
    return UW_ASSET_VIDEO;
}

/* ref -> absolute file path (or "$logo"); embedded files are materialised in a cache directory */
static bool resolve_ref(const char *ref, yyjson_val *embedded, u32 tpl_hash, char *out, size_t n) {
    if (!ref || !ref[0]) return false;
    if (!strcmp(ref, "$logo")) { snprintf(out, n, "$logo"); return true; }
    if (!strncmp(ref, "lib:", 4)) {
        char *lib = library_root();
        char rel[260];
        snprintf(rel, sizeof rel, "%s", ref + 4);
        for (char *c = rel; *c; c++) if (*c == '/') *c = '\\';
        char *p = uw_path_join(lib, rel);
        snprintf(out, n, "%s", p);
        uw_free(p);
        uw_free(lib);
        return uw_file_exists(out);
    }
    if (!strncmp(ref, "file:", 5)) { snprintf(out, n, "%s", ref + 5); return uw_file_exists(out); }
    if (!strncmp(ref, "tpl:", 4)) {
        const char *b64 = yyjson_get_str(yyjson_obj_get(embedded, ref + 4));
        if (!b64) return false;
        char *base = uw_localappdata_dir();
        char *dir = uw_path_join(base, "tplcache");
        uw_mkdirs(dir);
        char fn[160];
        snprintf(fn, sizeof fn, "%08x_%s", tpl_hash, ref + 4);
        char *p = uw_path_join(dir, fn);
        if (!uw_file_exists(p)) {
            size_t len;
            u8 *bytes = b64_decode(b64, &len);
            uw_write_file(p, bytes, len);
            uw_free(bytes);
        }
        snprintf(out, n, "%s", p);
        uw_free(p);
        uw_free(dir);
        uw_free(base);
        return true;
    }
    return false;
}

static u32 fnv(const char *s) { u32 h = 2166136261u; for (; *s; s++) h = (h ^ (u8)*s) * 16777619u; return h; }

bool template_apply_file(UwProject *p, const char *path, TplAssetResolver resolve, void *user, char *err, size_t errn) {
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) { snprintf(err, errn, "无法读取模板文件"); return false; }
    yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
    yyjson_val *regions = r ? yyjson_obj_get(r, "regions") : NULL;
    if (!yyjson_is_obj(regions)) { if (d) yyjson_doc_free(d); snprintf(err, errn, "不是有效的模板文件"); return false; }
    yyjson_val *embedded = yyjson_obj_get(r, "embedded");
    u32 h = fnv(path) ^ (u32)size;

    const char *link = yyjson_get_str(yyjson_obj_get(r, "wall_link"));
    int lk = link ? refl_enum_parse(ENUM_LINK, 3, link) : 0;
    p->wall_link = (UwWallLink)(lk < 0 ? 0 : lk);
    yyjson_val *fill = yyjson_obj_get(r, "fill");
    if (yyjson_is_obj(fill)) refl_from_json(&REFL_FILL, &p->fill, fill, NULL, 0);

    size_t ri, rn;
    yyjson_val *rk, *rv;
    yyjson_obj_foreach(regions, ri, rn, rk, rv) {
        int w = wall_from_name(yyjson_get_str(rk));
        if (w < 0) continue;
        UwRect cur = project_wall_rect(p, (UwWallId)w);
        yyjson_val *ref = yyjson_obj_get(rv, "ref");
        f32 rw = yyjson_is_arr(ref) ? (f32)yyjson_get_num(yyjson_arr_get(ref, 0)) : cur.w;
        f32 rh = yyjson_is_arr(ref) ? (f32)yyjson_get_num(yyjson_arr_get(ref, 1)) : cur.h;
        f32 sx = rw > 0 && cur.w > 0 ? cur.w / rw : 1, sy = rh > 0 ? cur.h / rh : 1;
        UwWall *wall = &p->walls[w];
        yyjson_val *bg = yyjson_obj_get(rv, "bg");
        if (yyjson_is_obj(bg)) {
            project_defaults_wallbg(&wall->bg);
            if (w == UW_ZONE_BAR_LEFT || w == UW_ZONE_BAR_RIGHT) wall->bg.type = UW_BG_VIDEO_BLUR;
            refl_from_json(&REFL_WALLBG, &wall->bg, bg, NULL, 0);
            const char *aref = yyjson_get_str(yyjson_obj_get(bg, "asset"));
            wall->bg.asset[0] = 0;
            char fp[600];
            if (aref && resolve_ref(aref, embedded, h, fp, sizeof fp)) {
                UwAssetType t = !strcmp(fp, "$logo") ? UW_ASSET_IMAGE : guess_type(fp);
                if (!resolve(user, fp, t, wall->bg.asset)) wall->bg.asset[0] = 0;
            }
            if ((wall->bg.type == UW_BG_IMAGE || wall->bg.type == UW_BG_VIDEO) && !wall->bg.asset[0]) wall->bg.type = UW_BG_GRADIENT;
        }
        yyjson_val *layers = yyjson_obj_get(rv, "layers");
        if (!yyjson_is_arr(layers)) continue;
        for (size_t i = 0; i < uw_vec_len(wall->layers); i++) project_layer_free(&wall->layers[i]);
        uw_vec_clear(wall->layers);
        if (cur.w < 1) continue;
        size_t li, ln;
        yyjson_val *lj;
        yyjson_arr_foreach(layers, li, ln, lj) {
            int ti = refl_enum_parse(ENUM_LAYER_TYPE, UW_LAYER_TYPE_COUNT, yyjson_get_str(yyjson_obj_get(lj, "type")));
            if (ti < 0) continue;
            UwLayer l;
            project_defaults_layer(&l, (UwLayerType)ti);
            layer_from_json(&l, lj, NULL, 0);
            project_new_id(p, "L", l.id);
            l.asset[0] = 0;
            const char *aref = yyjson_get_str(yyjson_obj_get(lj, "asset"));
            char fp[600];
            if (aref && resolve_ref(aref, embedded, h, fp, sizeof fp)) {
                UwAssetType t = !strcmp(fp, "$logo") ? UW_ASSET_IMAGE : guess_type(fp);
                resolve(user, fp, t, l.asset);
            }
            if ((l.type == UW_LAYER_IMAGE || l.type == UW_LAYER_VIDEO) && !l.asset[0]) { project_layer_free(&l); continue; }
            layer_retarget(&l, sx, sy);
            uw_vec_push(wall->layers, l);
        }
    }
    yyjson_doc_free(d);
    return true;
}

/* ---- save ------------------------------------------------------------------------------------------------ */
static const char *ext_for(const UwAsset *a) {
    const char *src = a->src_path ? a->src_path : a->name;
    const char *dot = src ? strrchr(src, '.') : NULL;
    if (dot && strlen(dot) <= 5) return dot;
    return a->type == UW_ASSET_IMAGE ? ".png" : a->type == UW_ASSET_FONT ? ".ttf" : ".mp4";
}

static const char *asset_ref(const UwProject *p, const char *id, yyjson_mut_doc *doc, yyjson_mut_val *emb, char *buf, size_t n) {
    const UwAsset *a = project_find_asset(p, id);
    if (!a) return NULL;
    if (a->type == UW_ASSET_VIDEO || a->type == UW_ASSET_AUDIO) {
        /* large media: reference the file instead of embedding it */
        if (a->src_path && uw_file_exists(a->src_path)) { snprintf(buf, n, "file:%s", a->src_path); return buf; }
        void *data;
        size_t size;
        if (!asset_read_all(a, &data, &size)) return NULL;
        char *dir = template_user_dir();
        char *media = uw_path_join(dir, "media");
        uw_mkdirs(media);
        char fn[96];
        snprintf(fn, sizeof fn, "%08x%s", a->crc ? a->crc : fnv(a->id), ext_for(a));
        char *fp = uw_path_join(media, fn);
        if (!uw_file_exists(fp)) uw_write_file(fp, data, size);
        snprintf(buf, n, "file:%s", fp);
        uw_free(fp);
        uw_free(media);
        uw_free(dir);
        uw_free(data);
        return buf;
    }
    char key[96];
    snprintf(key, sizeof key, "%s%s", a->id, ext_for(a));
    if (!yyjson_mut_obj_get(emb, key)) {
        void *data;
        size_t size;
        if (!asset_read_all(a, &data, &size)) return NULL;
        char *b64 = b64_encode((const u8 *)data, size);
        /* obj_add_strcpy copies only the value: the key (a stack buffer) must be copied too */
        yyjson_mut_obj_add(emb, yyjson_mut_strcpy(doc, key), yyjson_mut_strcpy(doc, b64));
        uw_free(b64);
        uw_free(data);
    }
    snprintf(buf, n, "tpl:%s", key);
    return buf;
}

static void sanitize(const char *name, char *out, size_t n) {
    size_t k = 0;
    for (const char *s = name; *s && k + 1 < n; s++) out[k++] = (strchr("\\/:*?\"<>|", *s) || (u8)*s < 32) ? '_' : *s;
    out[k] = 0;
    if (!k) snprintf(out, n, "template");
}

bool template_save_from_project(const UwProject *p, const char *name, const char *category, const char *desc,
                                char *out_path, size_t n, char *err, size_t errn) {
    if (!name || !name[0]) { snprintf(err, errn, "模板名称不能为空"); return false; }
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, r);
    yyjson_mut_obj_add_str(doc, r, "format", "UltraWall template");
    yyjson_mut_obj_add_int(doc, r, "version", 1);
    yyjson_mut_obj_add_strcpy(doc, r, "name", name);
    yyjson_mut_obj_add_strcpy(doc, r, "category", category && category[0] ? category : "我的模板");
    yyjson_mut_obj_add_strcpy(doc, r, "description", desc ? desc : "");
    yyjson_mut_obj_add_str(doc, r, "wall_link", ENUM_LINK[p->wall_link]);
    yyjson_mut_obj_add_val(doc, r, "fill", refl_to_json(doc, &REFL_FILL, &p->fill));
    yyjson_mut_val *pal = yyjson_mut_arr(doc);
    yyjson_mut_val *emb = yyjson_mut_obj(doc);
    yyjson_mut_val *regions = yyjson_mut_obj(doc);
    static const UwWallId order[] = { UW_WALL_LEFT, UW_WALL_RIGHT, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT, UW_WALL_CENTER };
    for (int oi = 0; oi < 5; oi++) {
        UwWallId w = order[oi];
        const UwWall *wall = &p->walls[w];
        if (w == UW_WALL_CENTER && !uw_vec_len(wall->layers)) continue;
        UwRect rc = project_wall_rect(p, w);
        yyjson_mut_val *ro = yyjson_mut_obj(doc);
        yyjson_mut_val *ref = yyjson_mut_arr(doc);
        yyjson_mut_arr_add_int(doc, ref, (i64)lroundf(UW_MAX(rc.w, 1)));
        yyjson_mut_arr_add_int(doc, ref, (i64)lroundf(rc.h));
        yyjson_mut_obj_add_val(doc, ro, "ref", ref);
        yyjson_mut_val *bg = refl_to_json(doc, &REFL_WALLBG, &wall->bg);
        char buf[600];
        if (wall->bg.asset[0]) {
            const char *ar = asset_ref(p, wall->bg.asset, doc, emb, buf, sizeof buf);
            yyjson_mut_obj_remove_key(bg, "asset");
            if (ar) yyjson_mut_obj_add_strcpy(doc, bg, "asset", ar);
        }
        yyjson_mut_obj_add_val(doc, ro, "bg", bg);
        if (yyjson_mut_arr_size(pal) < 4 && w != UW_WALL_CENTER && wall->bg.type != UW_BG_VIDEO_BLUR) {
            char hx[10];
            refl_color_to_hex(wall->bg.type == UW_BG_EFFECT ? wall->bg.fx_colors[0] : wall->bg.c1, hx);
            yyjson_mut_arr_add_strcpy(doc, pal, hx);
        }
        yyjson_mut_val *ls = yyjson_mut_arr(doc);
        for (size_t i = 0; i < uw_vec_len(wall->layers); i++) {
            const UwLayer *l = &wall->layers[i];
            yyjson_mut_val *lo = layer_to_json(doc, l);
            yyjson_mut_obj_remove_key(lo, "id");
            yyjson_mut_obj_remove_key(lo, "anchor_clip");
            if (l->asset[0]) {
                const char *ar = asset_ref(p, l->asset, doc, emb, buf, sizeof buf);
                yyjson_mut_obj_remove_key(lo, "asset");
                if (!ar) continue;
                yyjson_mut_obj_add_strcpy(doc, lo, "asset", ar);
            }
            yyjson_mut_arr_append(ls, lo);
        }
        yyjson_mut_obj_add_val(doc, ro, "layers", ls);
        yyjson_mut_obj_add_val(doc, regions, ENUM_WALL[w], ro);
    }
    yyjson_mut_obj_add_val(doc, r, "palette", pal);
    yyjson_mut_obj_add_val(doc, r, "regions", regions);
    yyjson_mut_obj_add_val(doc, r, "embedded", emb);
    size_t len;
    char *js = yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(doc);
    char fn[120];
    sanitize(name, fn, sizeof fn - 8);
    strcat(fn, ".uwtpl");
    char *dir = template_user_dir();
    char *path = uw_path_join(dir, fn);
    bool ok = js && uw_write_file(path, js, len);
    if (!ok) snprintf(err, errn, "写入模板失败");
    if (out_path) snprintf(out_path, n, "%s", path);
    free(js);
    uw_free(path);
    uw_free(dir);
    return ok;
}

bool template_delete(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    bool ok = DeleteFileW(w) != 0;
    uw_free(w);
    return ok;
}

bool template_import(const char *src, char *out_path, size_t n) {
    UwTemplateInfo t;
    if (!read_info(src, &t, true)) return false;
    char *dir = template_user_dir();
    char *dst = uw_path_join(dir, uw_path_filename(src));
    wchar_t *ws = uw_utf8_to_wide(src), *wd = uw_utf8_to_wide(dst);
    bool ok = CopyFileW(ws, wd, FALSE) != 0;
    if (out_path) snprintf(out_path, n, "%s", dst);
    uw_free(ws);
    uw_free(wd);
    uw_free(dst);
    uw_free(dir);
    return ok;
}
