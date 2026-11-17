/*
 * Lightweight struct reflection: one descriptor table per model struct drives
 * JSON serialisation, property patching by path ("text.size") and JSON-Schema generation
 * for the AI tool definitions.
 */
#ifndef UW_REFL_H
#define UW_REFL_H

#include "../base/base.h"
#include "yyjson.h"

typedef enum ReflType {
    RF_BOOL, RF_INT, RF_F32, RF_F64, RF_STR, RF_ID, RF_COLOR, RF_ENUM, RF_F32ARR, RF_COLORARR, RF_STRUCT,
    RF_JSON,     /* char *: JSON text of an object (free-form data); written / read as a real JSON object */
    RF_ISTR      /* const char *: interned text (refl_intern), NULL when empty; never freed, so structs copy freely */
} ReflType;

typedef struct ReflStruct ReflStruct;

typedef struct ReflField {
    const char *name;
    ReflType    type;
    size_t      offset;
    const char *const *enums;     /* RF_ENUM: names, index = value */
    int         count;            /* enum count / array length      */
    f64         min, max;         /* numeric range (min==max: none)  */
    const ReflStruct *sub;        /* RF_STRUCT                       */
    const char *doc;              /* Chinese description (AI / docs) */
} ReflField;

struct ReflStruct {
    const char *name;
    const ReflField *fields;
    int nfields;
};

#define RF(st, fld, ty, mn, mx, doc) { #fld, ty, offsetof(st, fld), NULL, 0, mn, mx, NULL, doc }
#define RFN(st, fld, name, ty, mn, mx, doc) { name, ty, offsetof(st, fld), NULL, 0, mn, mx, NULL, doc }
#define RFE(st, fld, names, doc) { #fld, RF_ENUM, offsetof(st, fld), names, (int)(sizeof(names) / sizeof(names[0])), 0, 0, NULL, doc }
#define RFA(st, fld, ty, n, doc) { #fld, ty, offsetof(st, fld), NULL, n, 0, 0, NULL, doc }
#define RFS(st, fld, sub, doc) { #fld, RF_STRUCT, offsetof(st, fld), NULL, 0, 0, 0, sub, doc }

/* colour <-> "#RRGGBBAA" */
void  refl_color_to_hex(UwColor c, char out[10]);
bool  refl_color_from_hex(const char *s, UwColor *c);

yyjson_mut_val *refl_to_json(yyjson_mut_doc *doc, const ReflStruct *st, const void *obj);
/* Patch semantics: only keys present in `v` are applied. Unknown keys are reported in err (optional). */
bool  refl_from_json(const ReflStruct *st, void *obj, yyjson_val *v, char *err, size_t errn);
/* JSON-Schema "properties" object for the struct (all fields optional). */
yyjson_mut_val *refl_schema(yyjson_mut_doc *doc, const ReflStruct *st);
const ReflField *refl_find(const ReflStruct *st, const char *path, const ReflStruct **owner, size_t *offset);

int   refl_enum_parse(const char *const *names, int n, const char *s);
/* One shared, immortal copy per distinct text (NULL for NULL / ""). Thread-safe. */
const char *refl_intern(const char *s);

#endif
