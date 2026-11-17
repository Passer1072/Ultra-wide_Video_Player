/*
 * UltraWall UI toolkit: immediate-mode widgets on top of Clay layout + the SDF batch renderer.
 * Sizes are given in dp and scaled by the window DPI (ui_dp). Colours come from the active theme.
 */
#ifndef UW_UI_H
#define UW_UI_H

#include "clay.h"
#include "ui_draw.h"
#include "icons.h"
#include "../platform/window.h"

/* ---- theme ----------------------------------------------------------------------- */
typedef struct UiTheme {
    bool dark;
    UwColor bg, titlebar, panel, panel2, panel3, input, border, border_strong;
    UwColor text, text2, text3, text_inv;
    UwColor accent, accent_hover, accent_press, accent_soft, accent_text;
    UwColor danger, danger_soft, success, warning, info;
    UwColor shadow, overlay, canvas_bg, selection, focus_ring;
    UwColor wall_left, wall_center, wall_right;     /* wall identity colours */
    f32 text_gamma;
} UiTheme;

extern UiTheme g_theme;
void ui_set_theme(bool dark);

/* ---- metrics ------------------------------------------------------------------------- */
#define UI_FS_SMALL   11.5f
#define UI_FS_BODY    13.0f
#define UI_FS_LABEL   12.5f
#define UI_FS_TITLE   14.0f
#define UI_FS_H2      16.0f
#define UI_FS_H1      20.0f
#define UI_CTRL_H     30.0f   /* standard control height (dp) */
#define UI_RADIUS     7.0f
#define UI_RADIUS_LG  12.0f

f32  ui_dp(f32 v);
f32  ui_scale(void);
Clay_Color ui_col(UwColor c);
Clay_Color ui_cola(UwColor c, f32 alpha_mul);
UwColor ui_mix(UwColor a, UwColor b, f32 t);
UwColor ui_alpha(UwColor c, f32 a);

/* Frame-lifetime strings & ids */
Clay_String    ui_str(const char *s);
Clay_String    ui_strf(const char *fmt, ...);
const char    *ui_fmt(const char *fmt, ...);
Clay_ElementId ui_id(const char *s);
Clay_ElementId ui_idi(const char *s, int i);

/* ---- frame ------------------------------------------------------------------------------ */
void ui_init(void);
void ui_shutdown(void);
void ui_feed_event(const UwEvent *e);
void ui_begin(UwWindow *win, int w, int h, f32 scale, f64 now);
void ui_end_and_render(ID3D11RenderTargetView *rtv);
bool ui_needs_redraw(void);             /* animations / caret / tooltips pending */
void ui_request_redraw(void);
void ui_request_redraw_at(f64 t);       /* schedule a frame (time base: uw_time_now / ui_time) */
bool ui_want_keyboard(void);            /* a text field has focus */
bool ui_has_focus(const char *id);      /* this text field / area has the keyboard */
bool ui_mouse_captured(void);           /* a widget is dragging */
f64  ui_time(void);
f32  ui_dt(void);

/* Raw input for custom widgets */
typedef struct UiMouse {
    f32 x, y, dx, dy;
    bool down[3], pressed[3], released[3];
    int clicks;
    f32 wheel_x, wheel_y;
    int mods;
} UiMouse;
const UiMouse *ui_mouse(void);
bool ui_key_pressed(int vk);            /* this frame (repeat included) */
bool ui_key_down(int vk);
int  ui_mods(void);
void ui_test_set_mods(int mods);        /* extra modifier bits (scripted --editor-shot runs) */
void ui_consume_key(int vk);
void ui_consume_wheel(void);

/* ---- interaction ------------------------------------------------------------------------------ */
typedef struct UiState {
    bool hovered;        /* pointer over (and nothing captured)          */
    bool within;         /* hovered, or the pointer is on a control inside this element (rows with buttons) */
    bool active;         /* pressed on this element and still held        */
    bool pressed;        /* went down this frame                          */
    bool clicked;        /* released over the element after pressing it   */
    bool double_clicked;
    bool right_clicked;
    f32  hover_t, press_t;   /* eased 0..1 animation values */
    UwRect rect;         /* bounding box (previous frame) */
} UiState;

UiState ui_interact(Clay_ElementId id, bool enabled);
UwRect  ui_rect_of(Clay_ElementId id);
bool    ui_is_hovered(Clay_ElementId id);
f32    *ui_anim_slot(u32 id, int slot);          /* persistent float storage per element */
f32     ui_anim(u32 id, int slot, f32 target, f32 speed);   /* exponential approach */
void    ui_set_active(u32 id);
u32     ui_active_id(void);
void    ui_set_cursor(int cursor);
void    ui_tooltip_for(Clay_ElementId id, const char *text);       /* after 0.5 s; long text wraps, "\n" starts a new line */
void    ui_tooltip_for_ex(Clay_ElementId id, const char *text, f32 delay_s);
/* A small (?) icon: the explanation shows when the pointer rests on it. Use it instead of grey helper text. */
void    ui_help(const char *id, const char *text);
/* Scrollbar for a vertical scroll container (call right after the container; shows only when the content overflows). */
bool    ui_scrollbar(Clay_ElementId scroll_id);                 /* true while the user drags it */

/* Window chrome hit testing (title bar interactive regions) */
void    ui_titlebar_set(UwRect bar);
void    ui_titlebar_interactive(Clay_ElementId id);
UwHit   ui_titlebar_hit(f32 x, f32 y);
void    ui_titlebar_buttons(Clay_ElementId min, Clay_ElementId max, Clay_ElementId close);

/* ---- elements ----------------------------------------------------------------------------- */
void ui_text(const char *s, int style, f32 size_dp, UwColor c);
void ui_text_ex(const char *s, int style, f32 size_dp, UwColor c, Clay_TextAlignment align, Clay_TextElementConfigWrapMode wrap);
void ui_icon(const char *icon, f32 size_dp, UwColor c);
/* CJK-aware wrapped paragraph that fills the parent's width. */
void ui_paragraph(const char *id, const char *s, int style, f32 size_dp, UwColor c, f32 line_spacing);
/* Texture shown with "cover" cropping inside a rounded box. */
void ui_image_cover(Clay_ElementId id, ID3D11ShaderResourceView *srv, int tex_w, int tex_h, Clay_Sizing sizing, f32 radius_dp);
void ui_spacer(void);
void ui_spacer_px(f32 dp);
void ui_separator(bool vertical);

typedef void (*UiCustomFn)(UwRect r, void *user);
/* Custom drawing in UI order (uses uidraw_*). */
void ui_custom(Clay_ElementId id, Clay_Sizing sizing, UiCustomFn fn, void *user);
/* Custom GPU drawing: the UI batch is flushed first; fn may bind its own pipeline. */
typedef void (*UiGpuFn)(UwRect r, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, void *user);
void ui_custom_gpu(Clay_ElementId id, Clay_Sizing sizing, UiGpuFn fn, void *user);

/* ---- widgets ---------------------------------------------------------------------------------- */
typedef enum UiBtnKind { UI_BTN_PRIMARY, UI_BTN_SECONDARY, UI_BTN_GHOST, UI_BTN_DANGER, UI_BTN_ACCENT_SOFT } UiBtnKind;

bool ui_button(const char *id, const char *icon, const char *label, UiBtnKind kind);
bool ui_button_sized(const char *id, const char *icon, const char *label, UiBtnKind kind, f32 width_dp, f32 height_dp);
bool ui_icon_button(const char *id, const char *icon, const char *tooltip, bool active);
bool ui_icon_button_sized(const char *id, const char *icon, const char *tooltip, bool active, f32 size_dp, f32 icon_dp);
bool ui_toggle(const char *id, bool *v);
bool ui_checkbox(const char *id, bool *v, const char *label);
bool ui_slider(const char *id, f32 *v, f32 lo, f32 hi, f32 def, const char *fmt);
bool ui_drag_float(const char *id, f32 *v, f32 speed, f32 lo, f32 hi, const char *fmt);
bool ui_segmented(const char *id, int *v, const char *const *labels, const char *const *icons, int n);
bool ui_dropdown(const char *id, int *v, const char *const *items, int n);
bool ui_text_input(const char *id, char *buf, int cap, const char *placeholder);
bool ui_text_area(const char *id, char *buf, int cap, const char *placeholder, f32 min_h_dp, f32 max_h_dp, bool *submitted);
bool ui_color_button(const char *id, UwColor *c);
/* Code editor (monospace, line numbers, Lua colouring, Tab / Shift+Tab, auto-indent, undo / redo, Ctrl+S).
   error_line > 0 is highlighted. Returns true when the text changed; *save is set on Ctrl+S. One per screen. */
bool ui_code_editor(const char *id, char *buf, int cap, int error_line, f32 height_px, bool *save);
void ui_code_editor_info(int *line, int *col, int *lines);   /* caret position of the last drawn code editor */
void ui_code_editor_goto(const char *id, const char *buf, int line);   /* caret to the start of `line` (1-based) + focus */
void ui_code_editor_reset(void);                              /* forget the undo history (a new document) */
bool ui_tabs(const char *id, int *active, const char *const *labels, const char *const *icons, int n);
bool ui_section_begin(const char *id, const char *title, const char *icon, bool default_open);
void ui_section_end(void);
void ui_prop_begin(const char *label);
void ui_prop_end(void);
void ui_prop_help(const char *text);     /* before ui_prop_begin: a (?) with this explanation at the end of that row */
void ui_prop_help_flush(void);           /* shows it right here when no property row took it */
void ui_badge(const char *text, UwColor bg, UwColor fg);
void ui_progress(f32 t);
void ui_kbd(const char *keys);

/* Popups (dropdown menus, colour picker, context menus) */
void ui_popup_open(const char *id);
void ui_popup_open_at(const char *id, f32 x, f32 y);
void ui_popup_close(void);
bool ui_popup_is_open(const char *id);
bool ui_popup_begin(const char *id, Clay_ElementId anchor, f32 width_dp);
void ui_popup_end(void);
bool ui_menu_item(const char *id, const char *icon, const char *label, const char *shortcut, bool enabled);
void ui_menu_separator(void);

/* Modal dialogs */
void ui_modal_open(const char *id);
void ui_modal_close(void);
bool ui_modal_is_open(const char *id);
/* Modal dialog: fixed title bar; the body scrolls when the dialog would not fit the window. */
/* Collapsible sections drawn in the last frame (what the inspector shows - AI / automation). */
typedef struct UiSectionInfo { char id[48]; char title[48]; bool open; } UiSectionInfo;
int  ui_sections_last_frame(const UiSectionInfo **out);
bool ui_section_set_open(const char *id, bool open);     /* false: no such section on screen */
/* Pulsing outline around an element for a few seconds - points the user at a control (AI guidance). */
void ui_highlight(Clay_ElementId id, f64 seconds);
bool ui_element_visible(Clay_ElementId id);               /* laid out in the last frame */

bool ui_modal_begin(const char *id, const char *title, f32 width_dp);
void ui_modal_end(void);
/* Height (px) a modal body can use without scrolling - for dialogs with their own inner scroll list:
   CLAY_SIZING_FIXED(ui_modal_fit_h(ui_dp(560), ui_dp(42))) where 42 dp is the fixed content above that list. */
f32  ui_modal_fit_h(f32 want_px, f32 reserved_px);
/* Ends the scrolling body and opens the fixed button row at the bottom (a left-to-right row; put ui_spacer()
   first to right-align). Nothing else may follow it before ui_modal_end(). */
void ui_modal_footer(void);

/* Toasts */
typedef enum UiToastKind { UI_TOAST_INFO, UI_TOAST_SUCCESS, UI_TOAST_WARNING, UI_TOAST_ERROR } UiToastKind;
void ui_toast(UiToastKind kind, const char *fmt, ...);
void ui_draw_toasts(void);

/* Utility layout macros */
#define UI_ROW(gap_dp) .layout = { .layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = (uint16_t)ui_dp(gap_dp), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }
#define UI_GROW_X CLAY_SIZING_GROW(0)
#define UI_FIT CLAY_SIZING_FIT(0)
#define UI_PAD(l, r, t, b) ((Clay_Padding){ (uint16_t)ui_dp(l), (uint16_t)ui_dp(r), (uint16_t)ui_dp(t), (uint16_t)ui_dp(b) })
#define UI_PAD_ALL(p) UI_PAD(p, p, p, p)
#define UI_RADIUS_ALL(r) ((Clay_CornerRadius){ ui_dp(r), ui_dp(r), ui_dp(r), ui_dp(r) })

#endif
