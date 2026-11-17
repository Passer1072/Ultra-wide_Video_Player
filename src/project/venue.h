/*
 * Venue profiles ("场地配置"): the fixed physical geometry of an exhibition hall - canvas size, wall
 * splits, corner safe margin and the width of the centre side areas. Stored one per file
 * (%APPDATA%\UltraWall\venues\<name>.uwvenue, JSON) so it can be copied between the editing PC and the
 * exhibition PC. New projects start from the default venue; templates adapt to the current geometry.
 */
#ifndef UW_VENUE_H
#define UW_VENUE_H

#include "project.h"

typedef struct UwVenue {
    char name[64];
    int  canvas_w, canvas_h;
    int  split[2];
    int  safe_margin;
    int  bar_width;          /* 0 = auto */
    int  corner[2];          /* true wall corners (canvas x); 0 = at the split */
    UwWarp warp;             /* corner correction */
    char note[256];
} UwVenue;

char *venue_dir(void);                                   /* created on demand */
void  venue_default_builtin(UwVenue *v);                 /* 7680x1080, 1920 | 3840 | 1920 */
void  venue_from_project(const UwProject *p, UwVenue *v);
bool  venue_load(const char *path, UwVenue *v);
bool  venue_save(const UwVenue *v, char *out_path, size_t n);  /* file name from v->name */
bool  venue_save_to(const UwVenue *v, const char *path);
bool  venue_delete(const char *name);
/* All saved venues (creates the built-in one on first use). Returns count. */
int   venue_list(UwVenue *out, int max);
bool  venue_find(const char *name, UwVenue *out);
/* Default venue for new projects (settings "default_venue"); falls back to the built-in one. */
void  venue_get_default(UwVenue *out);
bool  venue_matches(const UwProject *p, const UwVenue *v);
void  venue_describe(const UwVenue *v, char *out, size_t n);  /* "7680×1080 · 左 1920 | 中 3840 | 右 1920" */

/* Apply a venue to a project, keeping every region's content in proportion (layers move / scale). */
void  venue_apply(UwProject *p, const UwVenue *v);

/* Scale a layer designed for a region of (ref_w x ref_h) to (w x h): positions follow the region,
 * sizes use the smaller factor so content never overflows. */
void  layer_retarget(UwLayer *l, f32 sx, f32 sy);

#endif
