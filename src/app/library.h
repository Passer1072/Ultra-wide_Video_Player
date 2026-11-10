/* Preset library: templates, background images, effect presets, motion presets, art-text styles and
 * decorations. Catalogues live in assets/library/*.json and assets/templates/*.uwtpl. */
#ifndef UW_LIBRARY_H
#define UW_LIBRARY_H

#include "editor.h"
#include "../project/template.h"

typedef struct LibImage { char id[48]; char name[48]; char category[24]; char file[260]; char thumb[260]; int w, h; bool user; } LibImage;
typedef struct LibEffect { char id[48]; char name[48]; char category[24]; UwEffect effect; f32 fx[8]; UwColor colors[4]; UwBlendMode blend; bool user; } LibEffect;
typedef struct LibMotion {
    char id[48]; char name[48]; char desc[96]; char icon[24];
    UwAnimIn in; f32 in_dur; UwAnimLoop loop; f32 loop_speed, loop_amount; UwAnimIn out; f32 out_dur;
    bool user;
} LibMotion;
typedef struct LibTextStyle {
    char id[48]; char name[48]; char category[24]; char sample[80]; char font[64];
    int weight; f32 size, spacing, stroke, shadow, sdx, sdy;
    UwColor color, color2, stroke_color, shadow_color;
    bool gradient, italic;
    UwAnimLoop loop;
    bool user;
} LibTextStyle;

typedef enum LibCat { LIB_TEMPLATES, LIB_BACKGROUNDS, LIB_EFFECTS, LIB_MOTIONS, LIB_TEXTSTYLES, LIB_DECOR, LIB_CAT_COUNT } LibCat;

typedef struct Library {
    LibImage *backgrounds, *decor;        /* vecs */
    LibEffect *effects;
    LibMotion *motions;
    LibTextStyle *styles;
    UwTemplateInfo templates[128];
    int ntemplates;
} Library;

const Library *library_get(void);
void library_reload_templates(void);
void library_shutdown(void);

/* previews (UI thread). NULL until ready; requesting queues the render for the next frame. */
ID3D11ShaderResourceView *library_thumb(const char *rel_path, int *w, int *h);
ID3D11ShaderResourceView *library_effect_preview(int idx, bool animate, int *w, int *h);
ID3D11ShaderResourceView *library_textstyle_preview(int idx, int *w, int *h);
ID3D11ShaderResourceView *library_template_preview(int idx, int *w, int *h);
void library_tick(void);                     /* call before the UI pass: renders queued previews */
void library_invalidate_previews(void);      /* venue / logo changed */

/* applying (editor, one undo step each) */
UwWallId library_default_target(void);       /* selected region, or the focused wall */
bool library_apply_background(int idx, UwWallId w);
bool library_apply_effect(int idx, UwWallId w, bool as_layer);
bool library_apply_motion(int idx, UwLayer *l);
UwLayer *library_apply_textstyle(int idx, UwLayer *l, UwWallId w);   /* l == NULL: new text layer */
bool library_add_decor(int idx, UwWallId w);
bool library_apply_template(const char *path, char *err, size_t errn);
bool library_apply_template_regions(const char *path, u32 region_mask, TplApplyReport *rep, char *err, size_t errn);
const char *library_template_report(const TplApplyReport *r, const char *name);   /* one sentence for the user */
bool library_apply_template_ui(int index, u32 region_mask);                          /* apply + toast */
int  library_find(LibCat cat, const char *key);   /* by id or name, -1 if missing */
const char *library_cat_name(LibCat c);

/* the user's own presets (%APPDATA%\\UltraWall\\library\\user_library.json); return the item index */
char *library_user_dir(void);
int  library_user_save_effect(const LibEffect *e);        /* add, or replace the user item with the same id / name */
int  library_user_save_motion(const LibMotion *m);
int  library_user_save_style(const LibTextStyle *t);
int  library_user_add_background(const u8 *rgba, int w, int h, const char *name, const char *category);
bool library_user_delete(LibCat cat, const char *id_or_name);   /* user items only */
/* bake a region of the current canvas (as shown) into a library background image; -1 on failure */
int  library_bake_region(UwWallId w, bool include_layers, const char *name, char *err, size_t errn);
/* render a procedural effect into a still library background (w x h) */
int  library_generate_background(UwEffect fx, const f32 *params, const UwColor *cols, f64 t, int w, int h, const char *name);
/* style / motion / effect captured from an existing layer */
void library_style_from_layer(const UwLayer *l, LibTextStyle *out);
void library_motion_from_layer(const UwLayer *l, LibMotion *out);

/* UI (library_ui.c) */
void library_panel_header(void);   /* left panel "预设" tab: fixed part (categories, target, hint) */
void library_panel(void);          /* left panel "预设" tab: scrolling item list */
int  library_panel_category(void);
int  library_ui_target(void);                 /* preset target region, -1 = follow the selection */
void library_ui_set_target(int region);
void library_ui_template_form(const char *name, const char *category, const char *desc);   /* NULL = keep */
void library_ui_template_form_get(const char **name, const char **category, const char **desc);
bool library_ui_template_form_submit(char *err, size_t errn);
void library_dialogs(void);        /* template gallery + save-template modals */
void library_open_gallery(void);
void library_ui_set_category(int c);

#endif
