#ifndef UW_EDITOR_UI_H
#define UW_EDITOR_UI_H
#include "editor.h"
void editor_canvas_views(f32 avail_h);
void editor_canvas_keys(void);
void editor_timeline_body(void);
f32  editor_timeline_want_h(void);                 /* pro mode: height (px) that shows every track row */
void editor_timeline_zoom(int dir);                /* +1 in / -1 out, around the playhead */
void editor_timeline_fit(void);
bool editor_timeline_zoomed(void);
/* dragging an asset from the left panel onto the timeline */
void editor_asset_drag_press(const char *asset_id);
void editor_asset_drag_hold(const char *asset_id);
bool editor_asset_dragging(void);
void editor_asset_drag_overlay(void);
void editor_ui_focus_text(void);
void editor_ui_context_menu(f32 x, f32 y);
void editor_format_time(f64 t, char *out, size_t n);
/* fx_code_ui.c: the source editor of custom effects */
void fx_code_open_bg(UwWallId w);
void fx_code_open_layer(const char *layer_id);
void fx_code_open_transition(const char *clip_id);    /* the whole-screen transition after a clip */
void fx_code_open_animation(const char *layer_id);    /* a layer's animation code (Lua) */
void fx_code_open_plugin(const char *plugin_id);      /* a plugin of the project (HLSL over the whole canvas) */
void editor_panel_plugins(void);                      /* left panel tab 「插件」 (plugins_ui.c) */
void editor_panel_plugins_footer(void);
bool plugin_params_ui(UwPlugin *pl, const char *pfx); /* its sliders / switches / colours; true = changed */
void screen_fx_dialog_open(void);                     /* "切屏过渡": all clip boundaries at once */
void screen_fx_dialog(void);
void fx_code_dialog(void);
void editor_inspector(void);
void editor_left_panel(void);
/* AI side panel (implemented by the AI module; draws nothing until available) */
void editor_ai_panel(f32 width_dp);
/* Settings dialog (settings_ui.c) */
enum { SET_TAB_VENUE, SET_TAB_OUTPUT, SET_TAB_KIOSK, SET_TAB_SCHEDULE, SET_TAB_REMOTE, SET_TAB_AI, SET_TAB_LOCAL, SET_TAB_ABOUT, SET_TAB_COUNT };
void editor_open_settings(int tab);
void settings_autoplay_section(void);       /* settings_ui.c: 开机自动播放 (editor settings and play mode settings) */
void editor_settings_dialog(void);

/* Export (editor_export.c): one background job at a time, stepped from the frame loop. */
#include "../export/export.h"
typedef struct EditorExportInfo {
    bool running, finished, failed;
    f32  progress;
    f64  eta, elapsed;
    char status[128];
    char path[260];
    char error[512];
} EditorExportInfo;
void editor_export_open(void);
int  editor_settings_tab(void);
void editor_open_help(void);
void editor_export_dialog(void);
bool editor_export_start(const ExportOptions *o, char *err, size_t errn);
bool editor_export_running(void);
void editor_export_cancel(void);
void editor_export_tick(void);
void editor_export_info(EditorExportInfo *info);
void editor_export_shutdown(void);
/* Interactive content (interact_ui.c) */
void editor_panel_interact(void);                      /* left panel tab 「互动」 */
void editor_panel_interact_footer(void);
void editor_script_dialogs(void);                      /* script editor / new script dialogs (every frame) */
bool editor_script_inspector(UwLayer *l, UwWallId w);  /* inspector section of a script layer; true = changed */
void editor_script_open(const char *asset_id, int line);
UwLayer *editor_add_script_layer(UwWallId w, const char *asset_id);
int  editor_component_count(void);
const char *editor_component_info(int i, const char **title, const char **desc, const char **kind);   /* file name */
bool editor_add_component(const char *which, int region, char *out_id, size_t out_n);
void editor_ix_frame(f64 t_free);                      /* before composing the canvas */
void editor_ix_shutdown(void);
bool editor_ix_preview_active(void);
void editor_ix_preview_start(void);
void editor_ix_preview_stop(void);
bool editor_ix_preview_pointer(int view, int phase, f32 cx, f32 cy);   /* canvas px; phase 0 down 1 move 2 up */
int  editor_ix_pointer_view(void);
f32  editor_ix_black(void);
void editor_ix_header_controls(bool narrow);
void editor_ix_keys(void);
void editor_ix_sync_start(const char *dir);             /* mirror the scripts to a folder (two-way) */
void editor_ix_tick(void);                             /* every frame: script folder sync */
extern f32 g_shot_scroll;
void editor_shot_scroll(Clay_ElementId id);

#endif
