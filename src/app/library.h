/* Preset library: templates, background images, effect presets, motion presets, art-text styles and
 * decorations. Catalogues live in assets/library/*.json and assets/templates/*.uwtpl. */
#ifndef UW_LIBRARY_H
#define UW_LIBRARY_H

#include "editor.h"
#include "../project/template.h"

typedef struct LibImage { char id[48]; char name[48]; char category[24]; char file[160]; char thumb[160]; int w, h; } LibImage;
typedef struct LibEffect { char id[48]; char name[48]; char category[24]; UwEffect effect; f32 fx[8]; UwColor colors[4]; UwBlendMode blend; } LibEffect;
typedef struct LibMotion {
    char id[48]; char name[48]; char desc[96]; char icon[24];
    UwAnimIn in; f32 in_dur; UwAnimLoop loop; f32 loop_speed, loop_amount; UwAnimIn out; f32 out_dur;
} LibMotion;
typedef struct LibTextStyle {
    char id[48]; char name[48]; char category[24]; char sample[80]; char font[64];
    int weight; f32 size, spacing, stroke, shadow, sdx, sdy;
    UwColor color, color2, stroke_color, shadow_color;
    bool gradient;
    UwAnimLoop loop;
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
int  library_find(LibCat cat, const char *key);   /* by id or name, -1 if missing */
const char *library_cat_name(LibCat c);

/* UI (library_ui.c) */
void library_panel(void);          /* left panel "预设" tab */
void library_dialogs(void);        /* template gallery + save-template modals */
void library_open_gallery(void);
void library_ui_set_category(int c);

#endif
