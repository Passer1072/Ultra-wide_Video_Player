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

bool  template_apply_file(UwProject *p, const char *path, TplAssetResolver resolve, void *user, char *err, size_t errn);
bool  template_save_from_project(const UwProject *p, const char *name, const char *category, const char *desc,
                                 char *out_path, size_t n, char *err, size_t errn);
bool  template_delete(const char *path);
bool  template_import(const char *src_path, char *out_path, size_t n);

#endif
