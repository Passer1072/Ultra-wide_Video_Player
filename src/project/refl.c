#include "refl.h"
#include <ctype.h>
#include <windows.h>

void refl_color_to_hex(UwColor c, char out[10]) {
    int r = (int)lroundf(uw_saturate(c.r) * 255), g = (int)lroundf(uw_saturate(c.g) * 255);
    int b = (int)lroundf(uw_saturate(c.b) * 255), a = (int)lroundf(uw_saturate(c.a) * 255);
    if (a == 255) snprintf(out, 10, "#%02X%02X%02X", r, g, b);
    else snprintf(out, 10, "#%02X%02X%02X%02X", r, g, b, a);
}

bool refl_color_from_hex(const char *s, UwColor *c) {
    if (!s) return false;
    if (*s == '#') s++;
    size_t n = strlen(s);
    unsigned v = 0;
    if (n == 3) {
        if (sscanf(s, "%3x", &v) != 1) return false;
        *c = uw_rgba(((v >> 8) & 15) / 15.0f, ((v >> 4) & 15) / 15.0f, (v & 15) / 15.0f, 1);
        return true;
    }
    if (n != 6 && n != 8) return false;
    for (size_t i = 0; i < n; i++) if (!isxdigit((unsigned char)s[i])) return false;
    char tmp[9];
    memcpy(tmp, s, n);
    tmp[n] = 0;
    sscanf(tmp, "%x", &v);
    if (n == 6) *c = uw_hex(v, 1);
    else *c = uw_rgba(((v >> 24) & 255) / 255.0f, ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f);
    return true;
}

static char **g_interned;      /* vec */
static SRWLOCK g_intern_lock = SRWLOCK_INIT;

const char *refl_intern(const char *s) {
    if (!s || !s[0]) return NULL;
    const char *r = NULL;
    AcquireSRWLockExclusive(&g_intern_lock);
    for (size_t i = 0; i < uw_vec_len(g_interned) && !r; i++) if (!strcmp(g_interned[i], s)) r = g_interned[i];
    if (!r) { char *c = uw_strdup(s); uw_vec_push(g_interned, c); r = c; }
    ReleaseSRWLockExclusive(&g_intern_lock);
    return r;
}

int refl_enum_parse(const char *const *names, int n, const char *s) {
    if (!s) return -1;
    for (int i = 0; i < n; i++) if (names[i] && uw_stricmp(names[i], s) == 0) return i;
    return -1;
}

static yyjson_mut_val *field_to_json(yyjson_mut_doc *doc, const ReflField *f, const u8 *p) {
    char hex[10];
    switch (f->type) {
    case RF_BOOL: return yyjson_mut_bool(doc, *(const bool *)p);
    case RF_INT: return yyjson_mut_int(doc, *(const int *)p);
    case RF_F32: return yyjson_mut_real(doc, (f64)lroundf(*(const f32 *)p * 10000.0f) / 10000.0);
    case RF_F64: return yyjson_mut_real(doc, round(*(const f64 *)p * 100000.0) / 100000.0);
    case RF_STR: return yyjson_mut_strcpy(doc, *(char *const *)p ? *(char *const *)p : "");
    case RF_ISTR: return yyjson_mut_strcpy(doc, *(const char *const *)p ? *(const char *const *)p : "");
    case RF_ID: return yyjson_mut_strcpy(doc, (const char *)p);
    case RF_COLOR: refl_color_to_hex(*(const UwColor *)p, hex); return yyjson_mut_strcpy(doc, hex);
    case RF_ENUM: {
        int v = *(const int *)p;
        return yyjson_mut_str(doc, (v >= 0 && v < f->count) ? f->enums[v] : f->enums[0]);
    }
    case RF_F32ARR: {
        yyjson_mut_val *a = yyjson_mut_arr(doc);
        for (int i = 0; i < f->count; i++) yyjson_mut_arr_add_real(doc, a, (f64)lroundf(((const f32 *)p)[i] * 10000.0f) / 10000.0);
        return a;
    }
    case RF_COLORARR: {
        yyjson_mut_val *a = yyjson_mut_arr(doc);
        for (int i = 0; i < f->count; i++) {
            refl_color_to_hex(((const UwColor *)p)[i], hex);
            yyjson_mut_arr_add_strcpy(doc, a, hex);
        }
        return a;
    }
    case RF_STRUCT: return refl_to_json(doc, f->sub, p);
    case RF_JSON: {
        const char *js = *(char *const *)p;
        yyjson_mut_val *v = NULL;
        if (js && js[0]) {
            yyjson_doc *d = yyjson_read(js, strlen(js), 0);
            if (d) { v = yyjson_val_mut_copy(doc, yyjson_doc_get_root(d)); yyjson_doc_free(d); }
        }
        return v ? v : yyjson_mut_obj(doc);
    }
    }
    return yyjson_mut_null(doc);
}

yyjson_mut_val *refl_to_json(yyjson_mut_doc *doc, const ReflStruct *st, const void *obj) {
    yyjson_mut_val *o = yyjson_mut_obj(doc);
    for (int i = 0; i < st->nfields; i++) {
        const ReflField *f = &st->fields[i];
        if (f->type == RF_ISTR && !*(const char *const *)((const u8 *)obj + f->offset)) continue;   /* absent when empty */
        yyjson_mut_obj_add(o, yyjson_mut_str(doc, f->name), field_to_json(doc, f, (const u8 *)obj + f->offset));
    }
    return o;
}

static f64 clampf64(const ReflField *f, f64 v) {
    if (f->max > f->min) v = UW_CLAMP(v, f->min, f->max);
    return v;
}

static bool field_from_json(const ReflField *f, u8 *p, yyjson_val *v, char *err, size_t errn) {
    switch (f->type) {
    case RF_BOOL:
        if (!yyjson_is_bool(v)) goto bad;
        *(bool *)p = yyjson_get_bool(v);
        return true;
    case RF_INT:
        if (!yyjson_is_num(v)) goto bad;
        *(int *)p = (int)clampf64(f, yyjson_get_num(v));
        return true;
    case RF_F32:
        if (!yyjson_is_num(v)) goto bad;
        *(f32 *)p = (f32)clampf64(f, yyjson_get_num(v));
        return true;
    case RF_F64:
        if (!yyjson_is_num(v)) goto bad;
        *(f64 *)p = clampf64(f, yyjson_get_num(v));
        return true;
    case RF_STR:
        if (!yyjson_is_str(v)) goto bad;
        uw_free(*(char **)p);
        *(char **)p = uw_strdup(yyjson_get_str(v));
        return true;
    case RF_ISTR:
        if (!yyjson_is_str(v) && !yyjson_is_null(v)) goto bad;
        *(const char **)p = yyjson_is_str(v) ? refl_intern(yyjson_get_str(v)) : NULL;
        return true;
    case RF_ID:
        if (!yyjson_is_str(v) && !yyjson_is_null(v)) goto bad;
        snprintf((char *)p, 24, "%s", yyjson_is_str(v) ? yyjson_get_str(v) : "");
        return true;
    case RF_COLOR:
        if (!yyjson_is_str(v) || !refl_color_from_hex(yyjson_get_str(v), (UwColor *)p)) goto bad;
        return true;
    case RF_ENUM: {
        int e = -1;
        if (yyjson_is_str(v)) e = refl_enum_parse(f->enums, f->count, yyjson_get_str(v));
        else if (yyjson_is_int(v)) e = (int)yyjson_get_int(v);
        if (e < 0 || e >= f->count) goto bad;
        *(int *)p = e;
        return true;
    }
    case RF_F32ARR: {
        if (!yyjson_is_arr(v)) goto bad;
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(v, i, n, it) if ((int)i < f->count && yyjson_is_num(it)) ((f32 *)p)[i] = (f32)yyjson_get_num(it);
        return true;
    }
    case RF_COLORARR: {
        if (!yyjson_is_arr(v)) goto bad;
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(v, i, n, it) if ((int)i < f->count && yyjson_is_str(it)) refl_color_from_hex(yyjson_get_str(it), &((UwColor *)p)[i]);
        return true;
    }
    case RF_STRUCT:
        if (!yyjson_is_obj(v)) goto bad;
        return refl_from_json(f->sub, p, v, err, errn);
    case RF_JSON: {
        if (!yyjson_is_obj(v) && !yyjson_is_null(v)) goto bad;
        char *js = yyjson_is_obj(v) ? yyjson_val_write(v, 0, NULL) : NULL;
        uw_free(*(char **)p);
        *(char **)p = js ? uw_strdup(js) : NULL;
        free(js);
        return true;
    }
    }
bad:
    if (err && !err[0]) {
        const char *want = f->type == RF_ENUM ? "枚举值" : f->type == RF_COLOR ? "颜色 #RRGGBB[AA]" : f->type == RF_BOOL ? "布尔" :
                           (f->type == RF_STR || f->type == RF_ID || f->type == RF_ISTR) ? "字符串" : (f->type == RF_STRUCT || f->type == RF_JSON) ? "对象" : "数值";
        snprintf(err, errn, "字段 %s 需要%s", f->name, want);
        if (f->type == RF_ENUM) {
            size_t l = strlen(err);
            snprintf(err + l, errn - l, "，可选:");
            for (int i = 0; i < f->count; i++) {
                l = strlen(err);
                snprintf(err + l, errn - l, "%s%s", i ? "/" : " ", f->enums[i]);
            }
        }
    }
    return false;
}

bool refl_from_json(const ReflStruct *st, void *obj, yyjson_val *v, char *err, size_t errn) {
    if (!yyjson_is_obj(v)) return false;
    bool ok = true;
    size_t idx, max;
    yyjson_val *key, *val;
    yyjson_obj_foreach(v, idx, max, key, val) {
        const char *k = yyjson_get_str(key);
        if (!strcmp(k, "keys")) continue;   /* keyframes are handled by the owner */
        const ReflField *f = NULL;
        for (int i = 0; i < st->nfields; i++) if (strcmp(st->fields[i].name, k) == 0) { f = &st->fields[i]; break; }
        if (!f) {
            /* dotted path inside a flat object: "text.size" */
            const ReflStruct *owner;
            size_t off;
            const ReflField *df = refl_find(st, k, &owner, &off);
            if (df) {
                if (!field_from_json(df, (u8 *)obj + off, val, err, errn)) ok = false;
                continue;
            }
            if (err && !err[0]) snprintf(err, errn, "未知字段 %s", k);
            ok = false;
            continue;
        }
        if (!field_from_json(f, (u8 *)obj + f->offset, val, err, errn)) ok = false;
    }
    return ok;
}

const ReflField *refl_find(const ReflStruct *st, const char *path, const ReflStruct **owner, size_t *offset) {
    size_t off = 0;
    const char *p = path;
    for (;;) {
        const char *dot = strchr(p, '.');
        size_t n = dot ? (size_t)(dot - p) : strlen(p);
        const ReflField *f = NULL;
        for (int i = 0; i < st->nfields; i++)
            if (strlen(st->fields[i].name) == n && strncmp(st->fields[i].name, p, n) == 0) { f = &st->fields[i]; break; }
        if (!f) return NULL;
        off += f->offset;
        if (!dot) {
            if (owner) *owner = st;
            if (offset) *offset = off;
            return f;
        }
        if (f->type != RF_STRUCT) return NULL;
        st = f->sub;
        p = dot + 1;
    }
}

yyjson_mut_val *refl_schema(yyjson_mut_doc *doc, const ReflStruct *st) {
    yyjson_mut_val *props = yyjson_mut_obj(doc);
    for (int i = 0; i < st->nfields; i++) {
        const ReflField *f = &st->fields[i];
        yyjson_mut_val *s = yyjson_mut_obj(doc);
        switch (f->type) {
        case RF_BOOL: yyjson_mut_obj_add_str(doc, s, "type", "boolean"); break;
        case RF_INT: yyjson_mut_obj_add_str(doc, s, "type", "integer"); break;
        case RF_F32:
        case RF_F64: yyjson_mut_obj_add_str(doc, s, "type", "number"); break;
        case RF_STR:
        case RF_ISTR:
        case RF_ID: yyjson_mut_obj_add_str(doc, s, "type", "string"); break;
        case RF_COLOR:
            yyjson_mut_obj_add_str(doc, s, "type", "string");
            yyjson_mut_obj_add_str(doc, s, "pattern", "^#[0-9A-Fa-f]{6}([0-9A-Fa-f]{2})?$");
            break;
        case RF_ENUM: {
            yyjson_mut_obj_add_str(doc, s, "type", "string");
            yyjson_mut_val *e = yyjson_mut_arr(doc);
            for (int k = 0; k < f->count; k++) yyjson_mut_arr_add_str(doc, e, f->enums[k]);
            yyjson_mut_obj_add_val(doc, s, "enum", e);
            break;
        }
        case RF_F32ARR:
        case RF_COLORARR: {
            yyjson_mut_obj_add_str(doc, s, "type", "array");
            yyjson_mut_val *items = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, items, "type", f->type == RF_F32ARR ? "number" : "string");
            yyjson_mut_obj_add_val(doc, s, "items", items);
            yyjson_mut_obj_add_int(doc, s, "maxItems", f->count);
            break;
        }
        case RF_STRUCT:
            yyjson_mut_obj_add_str(doc, s, "type", "object");
            yyjson_mut_obj_add_val(doc, s, "properties", refl_schema(doc, f->sub));
            break;
        case RF_JSON: yyjson_mut_obj_add_str(doc, s, "type", "object"); break;
        }
        if ((f->type == RF_INT || f->type == RF_F32 || f->type == RF_F64) && f->max > f->min) {
            yyjson_mut_obj_add_real(doc, s, "minimum", f->min);
            yyjson_mut_obj_add_real(doc, s, "maximum", f->max);
        }
        if (f->doc) yyjson_mut_obj_add_str(doc, s, "description", f->doc);
        yyjson_mut_obj_add_val(doc, props, f->name, s);
    }
    return props;
}
