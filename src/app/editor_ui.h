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
void editor_inspector(void);
void editor_left_panel(void);
/* AI side panel (implemented by the AI module; draws nothing until available) */
void editor_ai_panel(f32 width_dp);
/* Settings dialog (settings_ui.c) */
enum { SET_TAB_VENUE, SET_TAB_OUTPUT, SET_TAB_KIOSK, SET_TAB_SCHEDULE, SET_TAB_REMOTE, SET_TAB_AI, SET_TAB_ABOUT, SET_TAB_COUNT };
void editor_open_settings(int tab);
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
extern f32 g_shot_scroll;
void editor_shot_scroll(Clay_ElementId id);

#endif
