#include "venue.h"
#include "project_json.h"
#include "../app/settings.h"
#include "yyjson.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

char *venue_dir(void) {
    char *s = settings_dir();
    char *d = uw_path_join(s, "venues");
    uw_mkdirs(d);
    uw_free(s);
    return d;
}

void venue_default_builtin(UwVenue *v) {
    memset(v, 0, sizeof *v);
    snprintf(v->name, sizeof v->name, "标准三面墙 7680×1080");
    v->canvas_w = 7680;
    v->canvas_h = 1080;
    v->split[0] = 1920;
    v->split[1] = 5760;
    v->safe_margin = 60;
    project_defaults_warp(&v->warp);
    snprintf(v->note, sizeof v->note, "左墙 1920 · 中墙 3840 · 右墙 1920，四台投影融合");
}

void venue_from_project(const UwProject *p, UwVenue *v) {
    memset(v, 0, sizeof *v);
    snprintf(v->name, sizeof v->name, "%s", p->title && p->title[0] ? p->title : "我的场地");
    v->canvas_w = p->canvas_w;
    v->canvas_h = p->canvas_h;
    v->split[0] = p->split[0];
    v->split[1] = p->split[1];
    v->safe_margin = p->safe_margin;
    v->bar_width = p->bar_width;
    v->corner[0] = p->corner[0];
    v->corner[1] = p->corner[1];
    v->warp = p->warp;
}

static void sanitize(const char *name, char *out, size_t n) {
    size_t k = 0;
    for (const char *s = name; *s && k + 1 < n; s++) {
        char ch = *s;
        if (strchr("\\/:*?\"<>|", ch) || (u8)ch < 32) ch = '_';
        out[k++] = ch;
    }
    out[k] = 0;
    if (!k) snprintf(out, n, "venue");
}

static void clampv(UwVenue *v) {
    v->canvas_w = UW_CLAMP(v->canvas_w, 640, 32768);
    v->canvas_h = UW_CLAMP(v->canvas_h, 240, 8192);
    v->split[0] = UW_CLAMP(v->split[0], 0, v->canvas_w);
    v->split[1] = UW_CLAMP(v->split[1], v->split[0], v->canvas_w);
    v->safe_margin = UW_CLAMP(v->safe_margin, 0, 2000);
    v->bar_width = UW_MAX(v->bar_width, 0);
    for (int i = 0; i < 2; i++) v->corner[i] = UW_CLAMP(v->corner[i], 0, v->canvas_w);
}

bool venue_load(const char *path, UwVenue *v) {
    void *data;
    size_t size;
    if (!uw_read_file(path, &data, &size)) return false;
    yyjson_doc *d = yyjson_read((const char *)data, size, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    uw_free(data);
    yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
    if (!yyjson_is_obj(r)) { if (d) yyjson_doc_free(d); return false; }
    venue_default_builtin(v);
    v->note[0] = 0;
    const char *nm = yyjson_get_str(yyjson_obj_get(r, "name"));
    if (nm) snprintf(v->name, sizeof v->name, "%s", nm);
    const char *note = yyjson_get_str(yyjson_obj_get(r, "note"));
    if (note) snprintf(v->note, sizeof v->note, "%s", note);
    yyjson_val *x;
    if ((x = yyjson_obj_get(r, "canvas_width"))) v->canvas_w = (int)yyjson_get_num(x);
    if ((x = yyjson_obj_get(r, "canvas_height"))) v->canvas_h = (int)yyjson_get_num(x);
    if ((x = yyjson_obj_get(r, "left_width"))) v->split[0] = (int)yyjson_get_num(x);
    if ((x = yyjson_obj_get(r, "right_width"))) v->split[1] = v->canvas_w - (int)yyjson_get_num(x);
    if ((x = yyjson_obj_get(r, "safe_margin"))) v->safe_margin = (int)yyjson_get_num(x);
    if ((x = yyjson_obj_get(r, "bar_width"))) v->bar_width = (int)yyjson_get_num(x);
    if (yyjson_arr_size(x = yyjson_obj_get(r, "corners")) == 2)
        for (int i = 0; i < 2; i++) v->corner[i] = (int)yyjson_get_num(yyjson_arr_get(x, (size_t)i));
    warp_from_json(&v->warp, yyjson_obj_get(r, "warp"));
    yyjson_doc_free(d);
    clampv(v);
    return true;
}

bool venue_save_to(const UwVenue *v0, const char *path) {
    UwVenue v = *v0;
    clampv(&v);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, r);
    yyjson_mut_obj_add_str(d, r, "format", "UltraWall venue");
    yyjson_mut_obj_add_int(d, r, "version", 1);
    yyjson_mut_obj_add_strcpy(d, r, "name", v.name);
    yyjson_mut_obj_add_int(d, r, "canvas_width", v.canvas_w);
    yyjson_mut_obj_add_int(d, r, "canvas_height", v.canvas_h);
    yyjson_mut_obj_add_int(d, r, "left_width", v.split[0]);
    yyjson_mut_obj_add_int(d, r, "center_width", v.split[1] - v.split[0]);
    yyjson_mut_obj_add_int(d, r, "right_width", v.canvas_w - v.split[1]);
    yyjson_mut_obj_add_int(d, r, "safe_margin", v.safe_margin);
    yyjson_mut_obj_add_int(d, r, "bar_width", v.bar_width);
    if (v.corner[0] > 0 || v.corner[1] > 0) {
        yyjson_mut_val *ca = yyjson_mut_arr(d);
        yyjson_mut_arr_add_int(d, ca, v.corner[0]);
        yyjson_mut_arr_add_int(d, ca, v.corner[1]);
        yyjson_mut_obj_add_val(d, r, "corners", ca);
    }
    yyjson_mut_obj_add_val(d, r, "warp", warp_to_json(d, &v.warp));
    yyjson_mut_obj_add_strcpy(d, r, "note", v.note);
    size_t len;
    char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(d);
    bool ok = js && uw_write_file(path, js, len);
    free(js);
    return ok;
}

static char *venue_path(const char *name) {
    char fn[96];
    sanitize(name, fn, sizeof fn - 10);
    strcat(fn, ".uwvenue");
    char *dir = venue_dir();
    char *p = uw_path_join(dir, fn);
    uw_free(dir);
    return p;
}

bool venue_save(const UwVenue *v, char *out_path, size_t n) {
    char *p = venue_path(v->name);
    bool ok = venue_save_to(v, p);
    if (out_path) snprintf(out_path, n, "%s", p);
    uw_free(p);
    return ok;
}

bool venue_delete(const char *name) {
    char *p = venue_path(name);
    wchar_t *w = uw_utf8_to_wide(p);
    bool ok = DeleteFileW(w) != 0;
    uw_free(w);
    uw_free(p);
    return ok;
}

int venue_list(UwVenue *out, int max) {
    char *dir = venue_dir();
    char *pat = uw_path_join(dir, "*.uwvenue");
    wchar_t *wp = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    int n = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char *fn = uw_wide_to_utf8(fd.cFileName);
            char *full = uw_path_join(dir, fn);
            if (n < max && venue_load(full, &out[n])) n++;
            uw_free(full);
            uw_free(fn);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(wp);
    uw_free(pat);
    uw_free(dir);
    if (n == 0 && max > 0) {
        /* first run: create the standard profile so there is always one to pick */
        venue_default_builtin(&out[0]);
        venue_save(&out[0], NULL, 0);
        n = 1;
    }
    /* stable order by name */
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n; k++)
            if (strcmp(out[k].name, out[i].name) < 0) { UwVenue t = out[i]; out[i] = out[k]; out[k] = t; }
    return n;
}

bool venue_find(const char *name, UwVenue *out) {
    if (!name || !name[0]) return false;
    UwVenue all[64];
    int n = venue_list(all, 64);
    for (int i = 0; i < n; i++) if (!strcmp(all[i].name, name)) { *out = all[i]; return true; }
    return false;
}

void venue_get_default(UwVenue *out) {
    if (venue_find(g_settings.default_venue, out)) return;
    UwVenue all[64];
    int n = venue_list(all, 64);
    if (n > 0) *out = all[0];
    else venue_default_builtin(out);
}

bool venue_matches(const UwProject *p, const UwVenue *v) {
    return p->canvas_w == v->canvas_w && p->canvas_h == v->canvas_h && p->split[0] == v->split[0] && p->split[1] == v->split[1] &&
           p->safe_margin == v->safe_margin && p->bar_width == v->bar_width &&
           p->corner[0] == v->corner[0] && p->corner[1] == v->corner[1] &&
           (v->warp.eye_dist <= 0.001f || !memcmp(&p->warp, &v->warp, sizeof p->warp));
}

void venue_describe(const UwVenue *v, char *out, size_t n) {
    snprintf(out, n, "%d×%d · 左 %d | 中 %d | 右 %d", v->canvas_w, v->canvas_h, v->split[0], v->split[1] - v->split[0], v->canvas_w - v->split[1]);
}

/* ---- retargeting ---------------------------------------------------------------------------------------- */
void layer_retarget(UwLayer *l, f32 sx, f32 sy) {
    if (sx <= 0 || sy <= 0) return;
    f32 u = UW_MIN(sx, sy);
    l->x *= sx;
    l->y *= sy;
    if (l->type == UW_LAYER_EFFECT) { l->w *= sx; l->h *= sy; }
    else { l->w *= u; l->h *= u; }
    if (l->type == UW_LAYER_TEXT) {
        l->text.size *= u;
        l->text.letter_spacing *= u;
        l->text.stroke *= u;
        l->text.shadow *= u;
        l->text.shadow_dx *= u;
        l->text.shadow_dy *= u;
    }
    if (l->type == UW_LAYER_SHAPE) l->shape_radius *= u;
    for (size_t i = 0; i < uw_vec_len(l->keys[UW_PROP_X]); i++) l->keys[UW_PROP_X][i].v *= sx;
    for (size_t i = 0; i < uw_vec_len(l->keys[UW_PROP_Y]); i++) l->keys[UW_PROP_Y][i].v *= sy;
}

void venue_apply(UwProject *p, const UwVenue *v0) {
    UwVenue v = *v0;
    clampv(&v);
    UwRect old[UW_REGION_COUNT];
    for (int w = 0; w < UW_REGION_COUNT; w++) old[w] = project_wall_rect(p, (UwWallId)w);
    p->canvas_w = v.canvas_w;
    p->canvas_h = v.canvas_h;
    p->split[0] = v.split[0];
    p->split[1] = v.split[1];
    p->safe_margin = v.safe_margin;
    p->bar_width = v.bar_width;
    p->corner[0] = v.corner[0];
    p->corner[1] = v.corner[1];
    if (v.warp.eye_dist > 0.001f) p->warp = v.warp;      /* a venue made without correction settings keeps the project's */
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        UwRect nr = project_wall_rect(p, (UwWallId)w);
        if (old[w].w < 1 || old[w].h < 1 || nr.w < 1) continue;
        f32 sx = nr.w / old[w].w, sy = nr.h / old[w].h;
        if (fabsf(sx - 1) < 1e-4f && fabsf(sy - 1) < 1e-4f) continue;
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) layer_retarget(&p->walls[w].layers[i], sx, sy);
    }
}
