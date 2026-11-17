/* Project <-> JSON (manifest of the .uwv package, undo snapshots, AI state). */
#ifndef UW_PROJECT_JSON_H
#define UW_PROJECT_JSON_H

#include "project.h"
#include "refl.h"

extern const ReflStruct REFL_FILL, REFL_CLIP, REFL_TEXT, REFL_LAYER, REFL_WALLBG, REFL_ADJUST;
extern const char *const ENUM_FIT[], *const ENUM_FILL[], *const ENUM_TRANSITION[], *const ENUM_LAYER_TYPE[], *const ENUM_BLEND[];
extern const char *const ENUM_ANIM_IN[], *const ENUM_ANIM_LOOP[], *const ENUM_EFFECT[], *const ENUM_BG[], *const ENUM_LINK[];
extern const char *const ENUM_ASSET[], *const ENUM_EASE[], *const ENUM_WALL[], *const ENUM_PROP[];
extern const char *const ENUM_REGION_MODE[], *const ENUM_TRACK_KIND[];
extern const ReflStruct REFL_TRACK, REFL_TCLIP;

/* Serialise. `compact` omits whitespace. Returned string must be freed with free(). */
char      *project_to_json(const UwProject *p, bool compact);
yyjson_mut_val *project_to_json_val(yyjson_mut_doc *doc, const UwProject *p);
UwProject *project_from_json(const char *json, size_t len, char *err, size_t errn);
UwProject *project_clone(const UwProject *p);

yyjson_mut_val *layer_to_json(yyjson_mut_doc *doc, const UwLayer *l);
bool       layer_from_json(UwLayer *l, yyjson_val *v, char *err, size_t errn);   /* patch */
yyjson_mut_val *clip_to_json(yyjson_mut_doc *doc, const UwClip *c);
yyjson_mut_val *asset_to_json(yyjson_mut_doc *doc, const UwAsset *a);

yyjson_mut_val *plugin_to_json(yyjson_mut_doc *doc, const UwPlugin *pl, bool with_code);
bool       plugin_from_json(UwPlugin *pl, yyjson_val *v, char *err, size_t errn);   /* a full description; pl is reset first */
yyjson_mut_val *warp_to_json(yyjson_mut_doc *doc, const UwWarp *w);
void       warp_from_json(UwWarp *w, yyjson_val *v);      /* missing fields keep their value */

bool       project_wall_replace(UwProject *p, UwWallId w, yyjson_val *src, char *err, size_t errn);

int        wall_from_name(const char *s);   /* "left"/"center"/"right" or Chinese names, -1 if unknown */

#endif
