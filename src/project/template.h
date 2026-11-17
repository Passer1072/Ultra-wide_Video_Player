/*
 * Templates (.uwtpl, JSON): a complete look for the display regions - backgrounds, layers, wall link and
 * optionally the centre fill. Geometry is stored with the reference size of every region ("ref") and is
 * retargeted to the current venue on apply, so one template fits any wall widths.
 *
 * Asset references inside a template:
 *   "lib:<path>"   file in the built-in library (assets/library/<path>)
 *   "tpl:<name>"   file embedded in the template (base64, user templates)
 *   "file:<path>"  absolute path (large videos referenced by user templates)
 *   "$logo"        the project's logo (first image asset named like a logo), or the library placeholder
 */
#ifndef UW_TEMPLATE_H
#define UW_TEMPLATE_H

#include "project.h"

typedef struct UwTemplateInfo {
    char id[96];             /* file stem */
    char name[64];
    char category[32];
    char desc[256];
    char path[260];
    bool user;               /* saved by the user (can be deleted) */
    char palette[4][10];     /* "#RRGGBB" swatches for the gallery */
    int  npalette;
} UwTemplateInfo;

char *library_root(void);                     /* <exe>\assets\library */
char *template_user_dir(void);                /* %APPDATA%\UltraWall\templates (created) */
int   template_list(UwTemplateInfo *out, int max);
bool  template_find(const char *name_or_id, UwTemplateInfo *out);

/* Maps a resolved file path (or the special "$logo") to an asset ID in the target project. */
typedef bool (*TplAssetResolver)(void *user, const char *path, UwAssetType type, UwId out_id);

typedef struct TplApplyReport {
    u32  applied, skipped;     /* region bits; skipped = custom / locked regions */
    int  carried;              /* user texts / pictures placed into the new template */
    char unplaced[200];        /* user content the new template has no slot for ("左墙标题、右墙副标题") */
} TplApplyReport;

bool  template_apply_file(UwProject *p, const char *path, TplAssetResolver resolve, void *user, char *err, size_t errn);
/* region_mask: bit per UwWallId to apply only those regions (0 = all, plus wall link and centre fill).
   Regions in custom / locked mode are left alone. In follow regions the template's layers are replaced, the
   user's own layers stay, and the user's text / pictures move into the new template's slots of the same role. */
bool  template_apply_file_ex(UwProject *p, const char *path, u32 region_mask, TplAssetResolver resolve, void *user,
                             TplApplyReport *rep, char *err, size_t errn);
const char *template_role_label(const char *role);   /* "title" -> "标题" */
bool  template_save_from_project(const UwProject *p, const char *name, const char *category, const char *desc,
                                 char *out_path, size_t n, char *err, size_t errn);
/* Writes a user template from its JSON source (what get_template_source returns, edited). base_path: the template the
   source came from - embedded pictures the source no longer carries are taken from it. */
bool  template_write_source(const char *name, const char *json, size_t len, const char *base_path,
                            char *out_path, size_t n, char *err, size_t errn);
bool  template_delete(const char *path);
bool  template_import(const char *src_path, char *out_path, size_t n);

#endif
