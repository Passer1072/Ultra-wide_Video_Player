#include "ui.h"
#include <ctype.h>

/* internal hooks from ui.c */
int ui__take_chars(u32 *out, int max);
u32 ui__focus(void);
void ui__set_focus(u32 id);
UwWindow *ui__window(void);
u64 ui__frame(void);
extern const void *UI_SHADOW_SM;
extern const void *UI_SHADOW_MD;
extern const void *UI_SHADOW_LG;

#define FS(dp) ((uint16_t)ui_dp(dp))

/* ---- buttons ------------------------------------------------------------------------------------ */
bool ui_button_sized(const char *id, const char *icon, const char *label, UiBtnKind kind, f32 width_dp, f32 height_dp) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    UwColor bg, fg, border = uw_rgba(0, 0, 0, 0);
    f32 h = s.hover_t, p = s.press_t;
    switch (kind) {
    case UI_BTN_PRIMARY:
        bg = ui_mix(ui_mix(g_theme.accent, g_theme.accent_hover, h), g_theme.accent_press, p);
        fg = g_theme.accent_text;
        break;
    case UI_BTN_DANGER:
        bg = ui_mix(g_theme.danger_soft, g_theme.danger, h * 0.9f);
        fg = ui_mix(g_theme.danger, uw_hex(0xFFFFFF, 1), h);
        break;
    case UI_BTN_ACCENT_SOFT:
        bg = ui_mix(g_theme.accent_soft, ui_alpha(g_theme.accent, 0.28f), h);
        fg = g_theme.dark ? g_theme.accent_hover : g_theme.accent;
        break;
    case UI_BTN_GHOST:
        bg = ui_alpha(g_theme.panel3, h);
        fg = ui_mix(g_theme.text2, g_theme.text, h);
        break;
    default:
        bg = ui_mix(g_theme.panel2, g_theme.panel3, h);
        bg = ui_mix(bg, g_theme.border_strong, p * 0.5f);
        fg = g_theme.text;
        border = g_theme.border_strong;
        break;
    }
    f32 hh = height_dp > 0 ? height_dp : UI_CTRL_H;
    Clay_SizingAxis wsz = width_dp > 0 ? CLAY_SIZING_FIXED(ui_dp(width_dp)) : (width_dp < 0 ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0));
    bool only_icon = icon && (!label || !label[0]);
    CLAY({ .id = eid,
           .layout = { .sizing = { wsz, CLAY_SIZING_FIXED(ui_dp(hh)) },
                       .padding = only_icon ? UI_PAD(0, 0, 0, 0) : UI_PAD(icon ? 10 : 14, 14, 0, 0),
                       .childGap = FS(7), .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS),
           .border = { ui_col(border), { border.a > 0 ? 1 : 0, border.a > 0 ? 1 : 0, border.a > 0 ? 1 : 0, border.a > 0 ? 1 : 0, 0 } } }) {
        if (icon) ui_icon(icon, 15, fg);
        if (label && label[0]) ui_text(label, FONT_MEDIUM, UI_FS_BODY, fg);
    }
    if (s.hovered) ui_set_cursor(2);
    return s.clicked;
}

bool ui_button(const char *id, const char *icon, const char *label, UiBtnKind kind) {
    return ui_button_sized(id, icon, label, kind, 0, 0);
}

bool ui_icon_button_sized(const char *id, const char *icon, const char *tooltip, bool active, f32 size_dp, f32 icon_dp) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    f32 at = ui_anim(eid.id, 2, active ? 1.0f : 0.0f, 20.0f);
    UwColor bg = ui_mix(ui_alpha(g_theme.panel3, s.hover_t), g_theme.accent_soft, at);
    UwColor fg = ui_mix(ui_mix(g_theme.text2, g_theme.text, s.hover_t), g_theme.dark ? g_theme.accent_hover : g_theme.accent, at);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(size_dp)), CLAY_SIZING_FIXED(ui_dp(size_dp)) },
                                  .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS) }) {
        ui_icon(icon, icon_dp, fg);
    }
    ui_tooltip_for(eid, tooltip);
    return s.clicked;
}

bool ui_icon_button(const char *id, const char *icon, const char *tooltip, bool active) {
    return ui_icon_button_sized(id, icon, tooltip, active, 30, 17);
}

/* ---- toggle / checkbox ---------------------------------------------------------------------------- */
typedef struct ToggleData { f32 t, hover; } ToggleData;
static void toggle_draw(UwRect r, void *u) {
    ToggleData *d = (ToggleData *)u;
    UwColor off = g_theme.dark ? uw_hex(0x3A3F4A, 1) : uw_hex(0xD3D7DE, 1);
    UwColor track = ui_mix(off, g_theme.accent, d->t);
    uidraw_rect(r, track, ui_radius(r.h * 0.5f));
    f32 pad = ui_dp(2.5f);
    f32 kd = r.h - pad * 2;
    f32 kx = r.x + pad + (r.w - kd - pad * 2) * d->t;
    UwRect k = { kx, r.y + pad, kd, kd };
    uidraw_shadow(k, uw_rgba(0, 0, 0, 0.25f), kd * 0.5f, ui_dp(2), 0, 0, ui_dp(1));
    uidraw_rect(k, uw_hex(0xFFFFFF, 1), ui_radius(kd * 0.5f));
}

bool ui_toggle(const char *id, bool *v) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool changed = false;
    if (s.clicked) { *v = !*v; changed = true; }
    ToggleData *d;
    static ToggleData pool[256];
    static u64 pool_frame;
    static int pool_n;
    if (pool_frame != ui__frame()) { pool_frame = ui__frame(); pool_n = 0; }
    d = &pool[pool_n++ & 255];
    d->t = ui_anim(eid.id, 2, *v ? 1.0f : 0.0f, 18.0f);
    d->hover = s.hover_t;
    ui_custom(eid, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(34)), CLAY_SIZING_FIXED(ui_dp(19)) }, toggle_draw, d);
    if (s.hovered) ui_set_cursor(2);
    return changed;
}

typedef struct CheckData { f32 t, hover; } CheckData;
static void check_draw(UwRect r, void *u) {
    CheckData *d = (CheckData *)u;
    UiRadius rad = ui_radius(ui_dp(4));
    UwColor bg = ui_mix(g_theme.input, g_theme.accent, d->t);
    uidraw_rect(r, bg, rad);
    if (d->t < 0.99f) uidraw_border(r, ui_alpha(ui_mix(g_theme.border_strong, g_theme.text3, d->hover), 1 - d->t), rad, 1);
    if (d->t > 0.01f) {
        int px = (int)ui_dp(12);
        uidraw_text_box(r, FONT_ICON, px, ICON_CHECK, -1, ui_alpha(g_theme.accent_text, d->t), 1);
    }
}

bool ui_checkbox(const char *id, bool *v, const char *label) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool changed = false;
    if (s.clicked) { *v = !*v; changed = true; }
    static CheckData pool[256];
    static u64 pool_frame;
    static int pool_n;
    if (pool_frame != ui__frame()) { pool_frame = ui__frame(); pool_n = 0; }
    CheckData *d = &pool[pool_n++ & 255];
    d->t = ui_anim(eid.id, 2, *v ? 1.0f : 0.0f, 22.0f);
    d->hover = s.hover_t;
    CLAY({ .id = eid, .layout = { .childGap = FS(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_custom(ui_id(ui_fmt("%s##box", id)), (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(16)), CLAY_SIZING_FIXED(ui_dp(16)) }, check_draw, d);
        if (label) ui_text(label, FONT_REGULAR, UI_FS_BODY, g_theme.text);
    }
    if (s.hovered) ui_set_cursor(2);
    return changed;
}

/* ---- numeric editing (shared by slider value box and drag field) ------------------------------------- */
static struct { u32 id; char buf[64]; int cursor; bool select_all; } g_num;

static bool num_edit_active(u32 id) { return g_num.id == id && ui__focus() == id; }

static void num_edit_begin(u32 id, f32 v, const char *fmt) {
    g_num.id = id;
    snprintf(g_num.buf, sizeof g_num.buf, fmt, v);
    /* strip unit suffixes like "%" or "px" for editing */
    char *e = g_num.buf;
    while (*e && (isdigit((unsigned char)*e) || *e == '.' || *e == '-' || *e == '+')) e++;
    *e = 0;
    g_num.cursor = (int)strlen(g_num.buf);
    g_num.select_all = true;
    ui__set_focus(id);
}

/* returns 1 = committed, -1 = cancelled, 0 = still editing */
static int num_edit_update(f32 *v, f32 lo, f32 hi) {
    u32 chars[64];
    int n = ui__take_chars(chars, 64);
    for (int i = 0; i < n; i++) {
        u32 c = chars[i];
        if (!(isdigit((int)c) || c == '.' || c == '-' || c == '+')) continue;
        if (g_num.select_all) { g_num.buf[0] = 0; g_num.cursor = 0; g_num.select_all = false; }
        int len = (int)strlen(g_num.buf);
        if (len < 60) {
            memmove(g_num.buf + g_num.cursor + 1, g_num.buf + g_num.cursor, (size_t)(len - g_num.cursor + 1));
            g_num.buf[g_num.cursor++] = (char)c;
        }
    }
    if (ui_key_pressed(VK_BACK)) {
        ui_consume_key(VK_BACK);
        if (g_num.select_all) { g_num.buf[0] = 0; g_num.cursor = 0; g_num.select_all = false; }
        else if (g_num.cursor > 0) {
            int len = (int)strlen(g_num.buf);
            memmove(g_num.buf + g_num.cursor - 1, g_num.buf + g_num.cursor, (size_t)(len - g_num.cursor + 1));
            g_num.cursor--;
        }
    }
    if (ui_key_pressed(VK_LEFT)) { ui_consume_key(VK_LEFT); g_num.select_all = false; if (g_num.cursor > 0) g_num.cursor--; }
    if (ui_key_pressed(VK_RIGHT)) { ui_consume_key(VK_RIGHT); g_num.select_all = false; if (g_num.cursor < (int)strlen(g_num.buf)) g_num.cursor++; }
    if (ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); g_num.id = 0; ui__set_focus(0); return -1; }
    if (ui_key_pressed(VK_RETURN) || ui_key_pressed(VK_TAB)) {
        ui_consume_key(VK_RETURN);
        ui_consume_key(VK_TAB);
        f32 x = (f32)atof(g_num.buf);
        *v = UW_CLAMP(x, lo, hi);
        g_num.id = 0;
        ui__set_focus(0);
        return 1;
    }
    return 0;
}

typedef struct NumBoxData { const char *text; bool editing; int cursor; bool select_all; f32 hover; bool align_center; } NumBoxData;
static void numbox_draw(UwRect r, void *u) {
    NumBoxData *d = (NumBoxData *)u;
    int px = (int)ui_dp(UI_FS_LABEL);
    int len = (int)strlen(d->text);
    f32 tw = font_measure(FONT_MEDIUM, px, d->text, len, 0);
    f32 x = d->align_center ? r.x + (r.w - tw) * 0.5f : r.x + ui_dp(8);
    f32 lh = font_line_height(FONT_MEDIUM, px);
    f32 base = r.y + (r.h - lh) * 0.5f + font_ascent(FONT_MEDIUM, px);
    if (d->editing && d->select_all) uidraw_rect((UwRect){ x - 1, r.y + ui_dp(5), tw + 2, r.h - ui_dp(10) }, g_theme.selection, ui_radius(2));
    uidraw_text(x, base, FONT_MEDIUM, px, d->text, len, d->editing ? g_theme.text : ui_mix(g_theme.text2, g_theme.text, d->hover), 0);
    if (d->editing && !d->select_all && fmod(ui_time(), 1.0) < 0.55) {
        f32 cx = x + font_x_of(FONT_MEDIUM, px, d->text, len, d->cursor, 0);
        uidraw_rect((UwRect){ roundf(cx), r.y + ui_dp(7), ui_dp(1.2f), r.h - ui_dp(14) }, g_theme.accent, ui_radius(0));
    }
    if (d->editing) ui_request_redraw();
}

static NumBoxData *numbox_alloc(void) {
    static NumBoxData pool[256];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    return &pool[pn++ & 255];
}

bool ui_drag_float(const char *id, f32 *v, f32 speed, f32 lo, f32 hi, const char *fmt) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool changed = false;
    f32 *drag_acc = ui_anim_slot(eid.id, 3);
    f32 *dragged = ui_anim_slot(eid.id, 4);
    bool editing = num_edit_active(eid.id);
    if (editing) {
        f32 nv = *v;
        int r = num_edit_update(&nv, lo, hi);
        if (r == 1 && nv != *v) { *v = nv; changed = true; }
        editing = r == 0;
    } else {
        if (s.pressed) { *drag_acc = 0; *dragged = 0; }
        if (s.active && ui_mouse()->down[0]) {
            f32 dx = ui_mouse()->dx;
            if (fabsf(dx) > 0) {
                *drag_acc += fabsf(dx);
                if (*drag_acc > 3) {
                    *dragged = 1;
                    f32 k = (ui_mods() & UW_MOD_SHIFT) ? 0.1f : 1.0f;
                    f32 nv = UW_CLAMP(*v + dx * speed * k / ui_scale(), lo, hi);
                    if (nv != *v) { *v = nv; changed = true; }
                }
            }
        }
        if (s.clicked && *dragged < 0.5f) num_edit_begin(eid.id, *v, fmt);
        if (s.hovered || s.active) ui_set_cursor(3);
    }
    NumBoxData *d = numbox_alloc();
    d->editing = num_edit_active(eid.id);
    d->text = d->editing ? ui_str(g_num.buf).chars : ui_fmt(fmt, *v);
    d->cursor = g_num.cursor;
    d->select_all = g_num.select_all;
    d->hover = s.hover_t;
    d->align_center = false;
    UwColor bg = d->editing ? g_theme.input : ui_mix(g_theme.input, g_theme.panel3, s.hover_t * 0.6f);
    UwColor bd = d->editing ? g_theme.accent : ui_mix(g_theme.border, g_theme.border_strong, s.hover_t);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(ui_dp(56)), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H - 2)) } },
           .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(6), .border = { ui_col(bd), { 1, 1, 1, 1, 0 } } }) {
        ui_custom(ui_id(ui_fmt("%s##txt", id)), (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, numbox_draw, d);
    }
    return changed;
}

/* ---- slider -------------------------------------------------------------------------------------------- */
typedef struct SliderData { f32 t, hover, active; bool bipolar; } SliderData;
static void slider_draw(UwRect r, void *u) {
    SliderData *d = (SliderData *)u;
    f32 th = ui_dp(4);
    f32 knob = ui_dp(14) + ui_dp(2) * d->hover;
    f32 x0 = r.x + knob * 0.5f, x1 = r.x + r.w - knob * 0.5f;
    f32 cy = r.y + r.h * 0.5f;
    UwRect track = { x0, cy - th * 0.5f, x1 - x0, th };
    uidraw_rect(track, g_theme.dark ? uw_hex(0x2C3038, 1) : uw_hex(0xDDE1E7, 1), ui_radius(th * 0.5f));
    f32 kx = x0 + (x1 - x0) * d->t;
    f32 fx0 = d->bipolar ? x0 + (x1 - x0) * 0.5f : x0;
    UwRect fill = { UW_MIN(fx0, kx), cy - th * 0.5f, fabsf(kx - fx0), th };
    uidraw_rect(fill, g_theme.accent, ui_radius(th * 0.5f));
    UwRect k = { kx - knob * 0.5f, cy - knob * 0.5f, knob, knob };
    if (d->active > 0.01f) uidraw_rect((UwRect){ k.x - ui_dp(4), k.y - ui_dp(4), k.w + ui_dp(8), k.h + ui_dp(8) }, ui_alpha(g_theme.accent, 0.22f * d->active), ui_radius(knob));
    uidraw_shadow(k, uw_rgba(0, 0, 0, 0.3f), knob * 0.5f, ui_dp(2.5f), 0, 0, ui_dp(1));
    uidraw_rect(k, uw_hex(0xFFFFFF, 1), ui_radius(knob * 0.5f));
    uidraw_border(k, ui_alpha(g_theme.accent, 0.9f), ui_radius(knob * 0.5f), ui_dp(1.5f));
}

bool ui_slider(const char *id, f32 *v, f32 lo, f32 hi, f32 def, const char *fmt) {
    bool changed = false;
    Clay_ElementId tid = ui_id(ui_fmt("%s##track", id));
    UiState s = ui_interact(tid, true);
    if (s.active && ui_mouse()->down[0] && s.rect.w > 0) {
        f32 knob = ui_dp(14);
        f32 t = (ui_mouse()->x - s.rect.x - knob * 0.5f) / UW_MAX(s.rect.w - knob, 1.0f);
        if (ui_mods() & UW_MOD_SHIFT) {
            t = (*v - lo) / UW_MAX(hi - lo, 1e-6f) + ui_mouse()->dx * 0.1f / UW_MAX(s.rect.w - knob, 1.0f);
        }
        f32 nv = lo + (hi - lo) * uw_saturate(t);
        if (nv != *v) { *v = nv; changed = true; }
    }
    if (s.double_clicked) { *v = def; changed = true; }
    static SliderData pool[256];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    SliderData *d = &pool[pn++ & 255];
    d->t = uw_saturate((*v - lo) / UW_MAX(hi - lo, 1e-6f));
    d->hover = s.hover_t;
    d->active = s.press_t;
    d->bipolar = lo < 0 && hi > 0;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = FS(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_custom(tid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H - 4)) }, slider_draw, d);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(58)), CLAY_SIZING_FIT(0) } } }) {
            f32 range = hi - lo;
            if (ui_drag_float(ui_fmt("%s##val", id), v, range / 300.0f, lo, hi, fmt)) changed = true;
        }
    }
    if (s.hovered || s.active) ui_set_cursor(2);
    ui_tooltip_for(tid, NULL);
    return changed;
}

/* ---- segmented control ------------------------------------------------------------------------------------- */
bool ui_segmented(const char *id, int *v, const char *const *labels, const char *const *icons, int n) {
    bool changed = false;
    CLAY({ .id = ui_id(id), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H)) }, .padding = UI_PAD_ALL(3),
                                        .childGap = FS(2) },
           .backgroundColor = ui_col(g_theme.dark ? uw_hex(0x101216, 1) : uw_hex(0xE7EAEF, 1)), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS + 1) }) {
        for (int i = 0; i < n; i++) {
            Clay_ElementId sid = ui_idi(id, i + 1);
            UiState s = ui_interact(sid, true);
            if (s.clicked && *v != i) { *v = i; changed = true; }
            f32 sel = ui_anim(sid.id, 2, *v == i ? 1.0f : 0.0f, 22.0f);
            UwColor bg = ui_mix(ui_alpha(g_theme.panel3, s.hover_t * 0.5f), g_theme.dark ? g_theme.panel3 : uw_hex(0xFFFFFF, 1), sel);
            UwColor fg = ui_mix(ui_mix(g_theme.text3, g_theme.text2, s.hover_t), g_theme.text, sel);
            /* clip: the options share whatever width the row has instead of forcing it wider (narrow inspectors) */
            CLAY({ .id = sid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childGap = FS(6),
                                          .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(2, 2, 0, 0) },
                   .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS - 1), .clip = { .horizontal = true },
                   .userData = sel > 0.5f ? (void *)UI_SHADOW_SM : NULL }) {
                if (icons && icons[i]) ui_icon(icons[i], 14, fg);
                if (labels && labels[i]) ui_text(labels[i], sel > 0.5f ? FONT_MEDIUM : FONT_REGULAR, UI_FS_LABEL, fg);
            }
            if (s.hovered) ui_set_cursor(2);
        }
    }
    return changed;
}

/* ---- dropdown ----------------------------------------------------------------------------------------------- */
bool ui_dropdown(const char *id, int *v, const char *const *items, int n) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool open = ui_popup_is_open(id);
    if (s.clicked) { if (open) ui_popup_close(); else ui_popup_open(id); }
    UwColor bd = open ? g_theme.accent : ui_mix(g_theme.border, g_theme.border_strong, s.hover_t);
    const char *cur = (*v >= 0 && *v < n) ? items[*v] : "";
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H)) }, .padding = UI_PAD(10, 8, 0, 0),
                                  .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .childGap = FS(6) },
           .backgroundColor = ui_col(ui_mix(g_theme.input, g_theme.panel3, s.hover_t * 0.5f)), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS),
           .border = { ui_col(bd), { 1, 1, 1, 1, 0 } } }) {
        /* long labels are clipped so they never run under the chevron or neighbouring controls */
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .clip = { .horizontal = true } }) {
            ui_text(cur, FONT_REGULAR, UI_FS_BODY, g_theme.text);
        }
        ui_icon(open ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 14, g_theme.text3);
    }
    if (s.hovered) ui_set_cursor(2);
    bool changed = false;
    UwRect r = ui_rect_of(eid);
    if (ui_popup_begin(id, eid, r.w > 0 ? UW_MAX(r.w / ui_scale(), 220.0f) : 220)) {
        for (int i = 0; i < n; i++) {
            if (ui_menu_item(ui_fmt("%s##it%d", id, i), i == *v ? ICON_CHECK : NULL, items[i], NULL, true)) {
                if (*v != i) { *v = i; changed = true; }
            }
        }
        ui_popup_end();
    }
    return changed;
}

/* ---- text editing ---------------------------------------------------------------------------------------------- */
typedef struct TextState {
    u32 id;
    int cursor, anchor;
    f32 scroll;
    bool dragging;
    f64 blink0;
} TextState;
static TextState g_ts;

static int utf8_prev(const char *s, int i) { if (i <= 0) return 0; i--; while (i > 0 && ((u8)s[i] & 0xC0) == 0x80) i--; return i; }
static int utf8_next(const char *s, int len, int i) { if (i >= len) return len; i++; while (i < len && ((u8)s[i] & 0xC0) == 0x80) i++; return i; }
static bool is_word(char c) { return isalnum((unsigned char)c) || ((u8)c >= 0x80); }

static void te_delete_range(char *buf, int a, int b) {
    if (a > b) { int t = a; a = b; b = t; }
    int len = (int)strlen(buf);
    memmove(buf + a, buf + b, (size_t)(len - b + 1));
}

static bool te_insert(char *buf, int cap, int at, const char *ins, int n) {
    int len = (int)strlen(buf);
    if (len + n >= cap) return false;
    memmove(buf + at + n, buf + at, (size_t)(len - at + 1));
    memcpy(buf + at, ins, (size_t)n);
    return true;
}

/* Process keyboard for the focused field. Returns true if the text changed. */
static bool te_keys(char *buf, int cap, bool multiline, bool enter_submits, bool *submitted, int (*line_nav)(void *, int, int), void *nav_user) {
    bool changed = false;
    int len = (int)strlen(buf);
    bool shift = (ui_mods() & UW_MOD_SHIFT) != 0, ctrl = (ui_mods() & UW_MOD_CTRL) != 0;
    u32 chars[128];
    int n = ui__take_chars(chars, 128);
    for (int i = 0; i < n; i++) {
        if (ctrl && chars[i] < 128) continue;
        char enc[4];
        int k = uw_utf8_encode(chars[i], enc);
        if (g_ts.anchor != g_ts.cursor) {
            int a = UW_MIN(g_ts.anchor, g_ts.cursor);
            te_delete_range(buf, g_ts.anchor, g_ts.cursor);
            g_ts.cursor = g_ts.anchor = a;
        }
        if (te_insert(buf, cap, g_ts.cursor, enc, k)) { g_ts.cursor += k; changed = true; }
        g_ts.anchor = g_ts.cursor;
    }
    len = (int)strlen(buf);
    bool has_sel = g_ts.anchor != g_ts.cursor;
#define MOVE(to) do { g_ts.cursor = (to); if (!shift) g_ts.anchor = g_ts.cursor; } while (0)
    if (ui_key_pressed(VK_LEFT)) {
        ui_consume_key(VK_LEFT);
        if (has_sel && !shift) { int a = UW_MIN(g_ts.anchor, g_ts.cursor); g_ts.cursor = g_ts.anchor = a; }
        else {
            int c = utf8_prev(buf, g_ts.cursor);
            if (ctrl) { while (c > 0 && !is_word(buf[c])) c = utf8_prev(buf, c); while (c > 0 && is_word(buf[utf8_prev(buf, c)])) c = utf8_prev(buf, c); }
            MOVE(c);
        }
    }
    if (ui_key_pressed(VK_RIGHT)) {
        ui_consume_key(VK_RIGHT);
        if (has_sel && !shift) { int b = UW_MAX(g_ts.anchor, g_ts.cursor); g_ts.cursor = g_ts.anchor = b; }
        else {
            int c = utf8_next(buf, len, g_ts.cursor);
            if (ctrl) { while (c < len && is_word(buf[c])) c = utf8_next(buf, len, c); while (c < len && !is_word(buf[c])) c = utf8_next(buf, len, c); }
            MOVE(c);
        }
    }
    if (ui_key_pressed(VK_HOME)) { ui_consume_key(VK_HOME); MOVE(ctrl || !multiline || !line_nav ? 0 : line_nav(nav_user, g_ts.cursor, -100)); }
    if (ui_key_pressed(VK_END)) { ui_consume_key(VK_END); MOVE(ctrl || !multiline || !line_nav ? len : line_nav(nav_user, g_ts.cursor, 100)); }
    if (multiline && line_nav) {
        if (ui_key_pressed(VK_UP)) { ui_consume_key(VK_UP); MOVE(line_nav(nav_user, g_ts.cursor, -1)); }
        if (ui_key_pressed(VK_DOWN)) { ui_consume_key(VK_DOWN); MOVE(line_nav(nav_user, g_ts.cursor, 1)); }
    }
#undef MOVE
    if (ui_key_pressed(VK_BACK)) {
        ui_consume_key(VK_BACK);
        if (g_ts.anchor != g_ts.cursor) { int a = UW_MIN(g_ts.anchor, g_ts.cursor); te_delete_range(buf, g_ts.anchor, g_ts.cursor); g_ts.cursor = g_ts.anchor = a; changed = true; }
        else if (g_ts.cursor > 0) {
            int p = utf8_prev(buf, g_ts.cursor);
            if (ctrl) { while (p > 0 && !is_word(buf[p])) p = utf8_prev(buf, p); while (p > 0 && is_word(buf[utf8_prev(buf, p)])) p = utf8_prev(buf, p); }
            te_delete_range(buf, p, g_ts.cursor);
            g_ts.cursor = g_ts.anchor = p;
            changed = true;
        }
    }
    if (ui_key_pressed(VK_DELETE)) {
        ui_consume_key(VK_DELETE);
        if (g_ts.anchor != g_ts.cursor) { int a = UW_MIN(g_ts.anchor, g_ts.cursor); te_delete_range(buf, g_ts.anchor, g_ts.cursor); g_ts.cursor = g_ts.anchor = a; changed = true; }
        else if (g_ts.cursor < len) { te_delete_range(buf, g_ts.cursor, utf8_next(buf, len, g_ts.cursor)); changed = true; }
    }
    if (ctrl && ui_key_pressed('A')) { ui_consume_key('A'); g_ts.anchor = 0; g_ts.cursor = (int)strlen(buf); }
    if (ctrl && (ui_key_pressed('C') || ui_key_pressed('X')) && g_ts.anchor != g_ts.cursor) {
        int a = UW_MIN(g_ts.anchor, g_ts.cursor), b = UW_MAX(g_ts.anchor, g_ts.cursor);
        char *sel = uw_strndup(buf + a, (size_t)(b - a));
        uw_clipboard_set(sel);
        uw_free(sel);
        if (ui_key_pressed('X')) { te_delete_range(buf, a, b); g_ts.cursor = g_ts.anchor = a; changed = true; }
        ui_consume_key('C');
        ui_consume_key('X');
    }
    if (ctrl && ui_key_pressed('V')) {
        ui_consume_key('V');
        char *clip = uw_clipboard_get();
        if (clip) {
            if (!multiline) for (char *p = clip; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
            /* normalise CRLF */
            char *w = clip;
            for (char *p = clip; *p; p++) if (*p != '\r') *w++ = *p;
            *w = 0;
            if (g_ts.anchor != g_ts.cursor) { int a = UW_MIN(g_ts.anchor, g_ts.cursor); te_delete_range(buf, g_ts.anchor, g_ts.cursor); g_ts.cursor = g_ts.anchor = a; }
            int n2 = (int)strlen(clip);
            int room = cap - 1 - (int)strlen(buf);
            if (n2 > room) n2 = room;
            while (n2 > 0 && ((u8)clip[n2] & 0xC0) == 0x80) n2--;
            if (n2 > 0 && te_insert(buf, cap, g_ts.cursor, clip, n2)) { g_ts.cursor += n2; g_ts.anchor = g_ts.cursor; changed = true; }
            uw_free(clip);
        }
    }
    if (ui_key_pressed(VK_RETURN)) {
        ui_consume_key(VK_RETURN);
        if (multiline && !(enter_submits && !shift)) {
            if (te_insert(buf, cap, g_ts.cursor, "\n", 1)) { g_ts.cursor++; g_ts.anchor = g_ts.cursor; changed = true; }
        } else if (submitted) {
            *submitted = true;
        } else {
            ui__set_focus(0);
        }
    }
    if (ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); ui__set_focus(0); }
    if (changed) g_ts.blink0 = ui_time();
    return changed;
}

/* single line ------------------------------------------------------------------ */
typedef struct TextFieldData { const char *text; const char *placeholder; bool focused; int cursor, anchor; f32 *scroll; } TextFieldData;
static void textfield_draw(UwRect r, void *u) {
    TextFieldData *d = (TextFieldData *)u;
    int px = (int)ui_dp(UI_FS_BODY);
    int len = (int)strlen(d->text);
    f32 lh = font_line_height(FONT_REGULAR, px);
    f32 base = r.y + (r.h - lh) * 0.5f + font_ascent(FONT_REGULAR, px);
    uidraw_push_scissor(r);
    if (!len && d->placeholder) {
        uidraw_text(r.x, base, FONT_REGULAR, px, d->placeholder, (int)strlen(d->placeholder), g_theme.text3, 0);
    }
    f32 cx = font_x_of(FONT_REGULAR, px, d->text, len, d->cursor, 0);
    if (d->focused) {
        if (cx - *d->scroll > r.w - 4) *d->scroll = cx - r.w + 4;
        if (cx - *d->scroll < 0) *d->scroll = cx;
    } else {
        *d->scroll = 0;
    }
    f32 x0 = r.x - *d->scroll;
    if (d->focused && d->anchor != d->cursor) {
        f32 ax = font_x_of(FONT_REGULAR, px, d->text, len, d->anchor, 0);
        f32 a = UW_MIN(ax, cx), b = UW_MAX(ax, cx);
        uidraw_rect((UwRect){ x0 + a, r.y + (r.h - lh) * 0.5f, b - a, lh }, g_theme.selection, ui_radius(2));
    }
    uidraw_text(x0, base, FONT_REGULAR, px, d->text, len, g_theme.text, 0);
    if (d->focused) {
        bool on = fmod(ui_time() - g_ts.blink0, 1.06) < 0.6;
        if (on) uidraw_rect((UwRect){ roundf(x0 + cx), r.y + (r.h - lh) * 0.5f, ui_dp(1.3f), lh }, g_theme.accent, ui_radius(0));
        UwWindow *w = ui__window();
        if (w) uw_window_set_ime_pos(w, x0 + cx, r.y + (r.h + lh) * 0.5f, lh);
        ui_request_redraw();
    }
    uidraw_pop_scissor();
}

bool ui_text_input(const char *id, char *buf, int cap, const char *placeholder) {
    Clay_ElementId eid = ui_id(id);
    Clay_ElementId tid = ui_id(ui_fmt("%s##txt", id));
    UiState s = ui_interact(eid, true);
    bool focused = ui__focus() == eid.id;
    f32 *scroll = ui_anim_slot(eid.id, 3);
    int px = (int)ui_dp(UI_FS_BODY);
    UwRect tr = ui_rect_of(tid);
    if (s.pressed) {
        if (!focused || g_ts.id != eid.id) { g_ts.id = eid.id; g_ts.cursor = g_ts.anchor = (int)strlen(buf); }
        ui__set_focus(eid.id);
        focused = true;
        int idx = font_hit_index(FONT_REGULAR, px, buf, (int)strlen(buf), ui_mouse()->x - tr.x + *scroll, 0);
        g_ts.cursor = idx;
        if (!(ui_mods() & UW_MOD_SHIFT)) g_ts.anchor = idx;
        if (s.double_clicked) { g_ts.anchor = 0; g_ts.cursor = (int)strlen(buf); }
        g_ts.dragging = true;
        g_ts.blink0 = ui_time();
    }
    if (focused && g_ts.id != eid.id) { g_ts.id = eid.id; g_ts.cursor = g_ts.anchor = (int)strlen(buf); }
    if (g_ts.dragging && g_ts.id == eid.id && ui_mouse()->down[0] && !s.pressed)
        g_ts.cursor = font_hit_index(FONT_REGULAR, px, buf, (int)strlen(buf), ui_mouse()->x - tr.x + *scroll, 0);
    if (!ui_mouse()->down[0]) g_ts.dragging = false;
    bool changed = false;
    if (focused) {
        int len = (int)strlen(buf);
        g_ts.cursor = UW_CLAMP(g_ts.cursor, 0, len);
        g_ts.anchor = UW_CLAMP(g_ts.anchor, 0, len);
        changed = te_keys(buf, cap, false, false, NULL, NULL, NULL);
        focused = ui__focus() == eid.id;
    }
    static TextFieldData pool[64];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    TextFieldData *d = &pool[pn++ & 63];
    d->text = ui_str(buf).chars;
    d->placeholder = placeholder;
    d->focused = focused;
    d->cursor = g_ts.cursor;
    d->anchor = g_ts.anchor;
    d->scroll = scroll;
    f32 ft = ui_anim(eid.id, 2, focused ? 1.0f : 0.0f, 25.0f);
    UwColor bd = ui_mix(ui_mix(g_theme.border, g_theme.border_strong, s.hover_t), g_theme.accent, ft);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H)) }, .padding = UI_PAD(10, 10, 0, 0) },
           .backgroundColor = ui_col(g_theme.input), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS), .border = { ui_col(bd), { 1, 1, 1, 1, 0 } } }) {
        ui_custom(tid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, textfield_draw, d);
    }
    if (s.hovered) ui_set_cursor(1);
    return changed;
}

/* multi line --------------------------------------------------------------------- */
typedef struct TextAreaData {
    const char *text;
    const char *placeholder;
    bool focused;
    int cursor, anchor;
    f32 *scroll;
    int starts[512], lens[512];
    int nlines;
    f32 lh;
    int px;
} TextAreaData;

static int ta_line_of(TextAreaData *d, int idx) {
    for (int i = d->nlines - 1; i >= 0; i--) if (idx >= d->starts[i]) return i;
    return 0;
}

static int ta_nav(void *u, int idx, int dir) {
    TextAreaData *d = (TextAreaData *)u;
    int li = ta_line_of(d, idx);
    if (dir == -100) return d->starts[li];
    if (dir == 100) return d->starts[li] + d->lens[li];
    int nl = li + dir;
    if (nl < 0) return 0;
    if (nl >= d->nlines) return (int)strlen(d->text);
    f32 x = font_x_of(FONT_REGULAR, d->px, d->text + d->starts[li], d->lens[li], idx - d->starts[li], 0);
    return d->starts[nl] + font_hit_index(FONT_REGULAR, d->px, d->text + d->starts[nl], d->lens[nl], x, 0);
}

static void textarea_draw(UwRect r, void *u) {
    TextAreaData *d = (TextAreaData *)u;
    int len = (int)strlen(d->text);
    uidraw_push_scissor(r);
    f32 asc = font_ascent(FONT_REGULAR, d->px);
    f32 y0 = r.y - *d->scroll;
    if (!len && d->placeholder) uidraw_text(r.x, y0 + asc, FONT_REGULAR, d->px, d->placeholder, (int)strlen(d->placeholder), g_theme.text3, 0);
    int a = UW_MIN(d->anchor, d->cursor), b = UW_MAX(d->anchor, d->cursor);
    for (int i = 0; i < d->nlines; i++) {
        f32 y = y0 + i * d->lh;
        int s0 = d->starts[i], s1 = s0 + d->lens[i];
        if (d->focused && a != b && b > s0 && a <= s1) {
            int sa = UW_MAX(a, s0), sb = UW_MIN(b, s1);
            f32 xa = font_x_of(FONT_REGULAR, d->px, d->text + s0, d->lens[i], sa - s0, 0);
            f32 xb = font_x_of(FONT_REGULAR, d->px, d->text + s0, d->lens[i], sb - s0, 0);
            if (b > s1) xb += ui_dp(4);
            uidraw_rect((UwRect){ r.x + xa, y, xb - xa, d->lh }, g_theme.selection, ui_radius(2));
        }
        uidraw_text(r.x, y + asc, FONT_REGULAR, d->px, d->text + s0, d->lens[i], g_theme.text, 0);
    }
    if (d->focused) {
        int li = ta_line_of(d, d->cursor);
        f32 cx = font_x_of(FONT_REGULAR, d->px, d->text + d->starts[li], d->lens[li], d->cursor - d->starts[li], 0);
        f32 cy = y0 + li * d->lh;
        if (cy < r.y) *d->scroll -= r.y - cy;
        if (cy + d->lh > r.y + r.h) *d->scroll += cy + d->lh - (r.y + r.h);
        if (fmod(ui_time() - g_ts.blink0, 1.06) < 0.6) uidraw_rect((UwRect){ roundf(r.x + cx), cy, ui_dp(1.3f), d->lh }, g_theme.accent, ui_radius(0));
        UwWindow *w = ui__window();
        if (w) uw_window_set_ime_pos(w, r.x + cx, cy + d->lh, d->lh);
        ui_request_redraw();
    }
    uidraw_pop_scissor();
}

bool ui_text_area(const char *id, char *buf, int cap, const char *placeholder, f32 min_h_dp, f32 max_h_dp, bool *submitted) {
    Clay_ElementId eid = ui_id(id);
    Clay_ElementId tid = ui_id(ui_fmt("%s##txt", id));
    UiState s = ui_interact(eid, true);
    bool focused = ui__focus() == eid.id;
    static TextAreaData pool[8];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    TextAreaData *d = &pool[pn++ & 7];
    d->px = (int)ui_dp(UI_FS_BODY);
    d->lh = ceilf(font_line_height(FONT_REGULAR, d->px) * 1.3f);
    UwRect tr = ui_rect_of(tid);
    f32 wrap_w = tr.w > 0 ? tr.w : ui_dp(240);
    d->scroll = ui_anim_slot(eid.id, 3);
    d->text = buf;
    d->nlines = font_wrap(FONT_REGULAR, d->px, buf, (int)strlen(buf), wrap_w, 0, d->starts, d->lens, 512);
    if (d->nlines > 512) d->nlines = 512;
    if (s.pressed) {
        if (g_ts.id != eid.id) { g_ts.id = eid.id; }
        ui__set_focus(eid.id);
        focused = true;
        f32 ly = ui_mouse()->y - tr.y + *d->scroll;
        int li = UW_CLAMP((int)(ly / d->lh), 0, d->nlines - 1);
        int idx = d->starts[li] + font_hit_index(FONT_REGULAR, d->px, buf + d->starts[li], d->lens[li], ui_mouse()->x - tr.x, 0);
        g_ts.cursor = idx;
        if (!(ui_mods() & UW_MOD_SHIFT)) g_ts.anchor = idx;
        g_ts.blink0 = ui_time();
    }
    if (focused && g_ts.id != eid.id) { g_ts.id = eid.id; g_ts.cursor = g_ts.anchor = (int)strlen(buf); }
    bool changed = false;
    if (submitted) *submitted = false;
    if (focused) {
        int len = (int)strlen(buf);
        g_ts.cursor = UW_CLAMP(g_ts.cursor, 0, len);
        g_ts.anchor = UW_CLAMP(g_ts.anchor, 0, len);
        changed = te_keys(buf, cap, true, submitted != NULL, submitted, ta_nav, d);
        if (changed) d->nlines = UW_MIN(font_wrap(FONT_REGULAR, d->px, buf, (int)strlen(buf), wrap_w, 0, d->starts, d->lens, 512), 512);
        focused = ui__focus() == eid.id;
    }
    d->text = ui_str(buf).chars;
    d->placeholder = placeholder;
    d->focused = focused;
    d->cursor = g_ts.cursor;
    d->anchor = g_ts.anchor;
    f32 content_h = d->lh * UW_MAX(d->nlines, 1);
    f32 h = UW_CLAMP(content_h, ui_dp(min_h_dp), ui_dp(max_h_dp));
    f32 maxscroll = UW_MAX(0.0f, content_h - h);
    if (s.hovered && ui_mouse()->wheel_y != 0) { *d->scroll -= ui_mouse()->wheel_y * d->lh * 2; ui_consume_wheel(); }
    *d->scroll = UW_CLAMP(*d->scroll, 0.0f, maxscroll);
    f32 ft = ui_anim(eid.id, 2, focused ? 1.0f : 0.0f, 25.0f);
    UwColor bd = ui_mix(ui_mix(g_theme.border, g_theme.border_strong, s.hover_t), g_theme.accent, ft);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .padding = UI_PAD(10, 10, 8, 8) },
           .backgroundColor = ui_col(g_theme.input), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS + 2), .border = { ui_col(bd), { 1, 1, 1, 1, 0 } } }) {
        ui_custom(tid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h) }, textarea_draw, d);
    }
    if (s.hovered) ui_set_cursor(1);
    return changed;
}

/* ---- colour --------------------------------------------------------------------------------------------- */
static void rgb_to_hsv(UwColor c, f32 *h, f32 *s, f32 *v) {
    f32 mx = UW_MAX(c.r, UW_MAX(c.g, c.b)), mn = UW_MIN(c.r, UW_MIN(c.g, c.b));
    f32 d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 1e-6f) { *h = *h; return; }
    f32 hh;
    if (mx == c.r) hh = fmodf((c.g - c.b) / d, 6.0f);
    else if (mx == c.g) hh = (c.b - c.r) / d + 2.0f;
    else hh = (c.r - c.g) / d + 4.0f;
    hh /= 6.0f;
    if (hh < 0) hh += 1.0f;
    *h = hh;
}
static UwColor hsv_to_rgb(f32 h, f32 s, f32 v, f32 a) {
    f32 r, g, b;
    f32 hh = fmodf(h, 1.0f) * 6.0f;
    int i = (int)floorf(hh);
    f32 f = hh - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    return uw_rgba(r, g, b, a);
}

static void checker(UwRect r, f32 cell, UiRadius rad) {
    uidraw_rect(r, uw_hex(0xFFFFFF, 1), rad);
    uidraw_push_scissor(r);
    for (f32 y = r.y; y < r.y + r.h; y += cell)
        for (f32 x = r.x + (((int)((y - r.y) / cell)) & 1) * cell; x < r.x + r.w; x += cell * 2)
            uidraw_rect((UwRect){ x, y, cell, cell }, uw_hex(0xCDD1D8, 1), ui_radius(0));
    uidraw_pop_scissor();
}

typedef struct SwatchData { UwColor c; f32 hover; } SwatchData;
static void swatch_draw(UwRect r, void *u) {
    SwatchData *d = (SwatchData *)u;
    UiRadius rad = ui_radius(ui_dp(5));
    if (d->c.a < 0.999f) checker(r, ui_dp(5), rad);
    uidraw_rect(r, d->c, rad);
    uidraw_border(r, ui_alpha(g_theme.dark ? uw_hex(0xFFFFFF, 1) : uw_hex(0x000000, 1), 0.14f + 0.12f * d->hover), rad, 1);
}

typedef struct PickerData { f32 h, s, v, a; } PickerData;
static PickerData g_pick;
static u32 g_pick_id;

static void sv_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    UwColor hue = hsv_to_rgb(g_pick.h, 1, 1, 1);
    UiRadius rad = ui_radius(ui_dp(6));
    uidraw_rect_grad4(r, uw_hex(0xFFFFFF, 1), hue, uw_hex(0xFFFFFF, 1), hue, rad);
    uidraw_rect_grad4(r, uw_rgba(0, 0, 0, 0), uw_rgba(0, 0, 0, 0), uw_rgba(0, 0, 0, 1), uw_rgba(0, 0, 0, 1), rad);
    f32 x = r.x + g_pick.s * r.w, y = r.y + (1 - g_pick.v) * r.h;
    f32 k = ui_dp(7);
    uidraw_circle(x, y, k + ui_dp(1.5f), uw_rgba(0, 0, 0, 0.35f));
    uidraw_circle(x, y, k, uw_hex(0xFFFFFF, 1));
    uidraw_circle(x, y, k - ui_dp(2), hsv_to_rgb(g_pick.h, g_pick.s, g_pick.v, 1));
}

static void hue_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    for (int i = 0; i < 6; i++) {
        UwRect s = { r.x + r.w * i / 6.0f, r.y, r.w / 6.0f + 0.5f, r.h };
        UwColor a = hsv_to_rgb(i / 6.0f, 1, 1, 1), b = hsv_to_rgb((i + 1) / 6.0f, 1, 1, 1);
        uidraw_rect_grad4(s, a, b, a, b, ui_radius(0));
    }
    f32 x = r.x + g_pick.h * r.w;
    UwRect k = { x - ui_dp(4), r.y - ui_dp(2), ui_dp(8), r.h + ui_dp(4) };
    uidraw_shadow(k, uw_rgba(0, 0, 0, 0.4f), ui_dp(3), ui_dp(2), 0, 0, 0);
    uidraw_border(k, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(3)), ui_dp(2));
}

static void alpha_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    checker(r, ui_dp(4), ui_radius(0));
    UwColor c = hsv_to_rgb(g_pick.h, g_pick.s, g_pick.v, 1);
    uidraw_rect_grad4(r, ui_alpha(c, 0), c, ui_alpha(c, 0), c, ui_radius(0));
    f32 x = r.x + g_pick.a * r.w;
    UwRect k = { x - ui_dp(4), r.y - ui_dp(2), ui_dp(8), r.h + ui_dp(4) };
    uidraw_shadow(k, uw_rgba(0, 0, 0, 0.4f), ui_dp(3), ui_dp(2), 0, 0, 0);
    uidraw_border(k, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(3)), ui_dp(2));
}

static const u32 k_palette[] = { 0xFFFFFF, 0xE9EBEF, 0x9AA1AD, 0x2A2F3A, 0x0B1020, 0x000000, 0x4C8DFF, 0x2FB8E6,
                                 0x00D1C1, 0x2FC48D, 0xA6E22E, 0xF2C94C, 0xF2A93B, 0xFF7A45, 0xF2555A, 0xE84393,
                                 0x8A5CFF, 0xC9A27E };

bool ui_color_button(const char *id, UwColor *c) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool changed = false;
    bool open = ui_popup_is_open(id);
    if (s.clicked) {
        if (open) ui_popup_close();
        else {
            ui_popup_open(id);
            g_pick_id = eid.id;
            rgb_to_hsv(*c, &g_pick.h, &g_pick.s, &g_pick.v);
            g_pick.a = c->a;
        }
    }
    static SwatchData pool[128];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    SwatchData *sd = &pool[pn++ & 127];
    sd->c = *c;
    sd->hover = s.hover_t;
    char hex[16];
    snprintf(hex, sizeof hex, "#%02X%02X%02X", (int)lroundf(c->r * 255), (int)lroundf(c->g * 255), (int)lroundf(c->b * 255));
    UwColor bd = open ? g_theme.accent : ui_mix(g_theme.border, g_theme.border_strong, s.hover_t);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H)) }, .padding = UI_PAD(4, 10, 4, 4),
                                  .childGap = FS(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(g_theme.input), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS), .border = { ui_col(bd), { 1, 1, 1, 1, 0 } } }) {
        ui_custom(ui_id(ui_fmt("%s##sw", id)), (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(22)), CLAY_SIZING_FIXED(ui_dp(22)) }, swatch_draw, sd);
        ui_text(hex, FONT_MEDIUM, UI_FS_LABEL, g_theme.text);
        ui_spacer();
        if (c->a < 0.999f) ui_text(ui_fmt("%d%%", (int)lroundf(c->a * 100)), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
    if (s.hovered) ui_set_cursor(2);
    if (ui_popup_begin(id, eid, 248)) {
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD_ALL(7), .childGap = FS(10), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            Clay_ElementId sv = ui_id(ui_fmt("%s##sv", id));
            UiState ss = ui_interact(sv, true);
            if (ss.active && ui_mouse()->down[0]) {
                g_pick.s = uw_saturate((ui_mouse()->x - ss.rect.x) / UW_MAX(ss.rect.w, 1));
                g_pick.v = 1 - uw_saturate((ui_mouse()->y - ss.rect.y) / UW_MAX(ss.rect.h, 1));
                changed = true;
            }
            ui_custom(sv, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(150)) }, sv_draw, NULL);
            Clay_ElementId hu = ui_id(ui_fmt("%s##hue", id));
            UiState hs = ui_interact(hu, true);
            if (hs.active && ui_mouse()->down[0]) { g_pick.h = uw_saturate((ui_mouse()->x - hs.rect.x) / UW_MAX(hs.rect.w, 1)) * 0.9999f; changed = true; }
            ui_custom(hu, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(12)) }, hue_draw, NULL);
            Clay_ElementId al = ui_id(ui_fmt("%s##alpha", id));
            UiState as = ui_interact(al, true);
            if (as.active && ui_mouse()->down[0]) { g_pick.a = uw_saturate((ui_mouse()->x - as.rect.x) / UW_MAX(as.rect.w, 1)); changed = true; }
            ui_custom(al, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(12)) }, alpha_draw, NULL);
            /* hex input */
            static char hexbuf[16];
            static u32 hex_owner;
            if (hex_owner != eid.id || ui__focus() != ui_id(ui_fmt("%s##hex", id)).id) {
                UwColor cur = hsv_to_rgb(g_pick.h, g_pick.s, g_pick.v, g_pick.a);
                snprintf(hexbuf, sizeof hexbuf, "%02X%02X%02X", (int)lroundf(cur.r * 255), (int)lroundf(cur.g * 255), (int)lroundf(cur.b * 255));
                hex_owner = eid.id;
            }
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = FS(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_text("HEX", FONT_MEDIUM, UI_FS_SMALL, g_theme.text3);
                if (ui_text_input(ui_fmt("%s##hex", id), hexbuf, sizeof hexbuf, "RRGGBB")) {
                    unsigned v = 0;
                    if (strlen(hexbuf) == 6 && sscanf(hexbuf, "%06x", &v) == 1) {
                        UwColor nc = uw_hex(v, g_pick.a);
                        f32 h = g_pick.h;
                        rgb_to_hsv(nc, &h, &g_pick.s, &g_pick.v);
                        g_pick.h = h;
                        changed = true;
                    }
                }
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(64)), UI_FIT } } }) {
                    f32 ap = g_pick.a * 100;
                    if (ui_drag_float(ui_fmt("%s##a", id), &ap, 0.5f, 0, 100, "%.0f%%")) { g_pick.a = ap / 100; changed = true; }
                }
            }
            /* presets */
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = FS(6) } }) {
                for (int row = 0; row < 2; row++) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = FS(6) } }) {
                        for (int i = row * 9; i < row * 9 + 9; i++) {
                            Clay_ElementId pid = ui_idi(ui_fmt("%s##pal", id), i);
                            UiState ps = ui_interact(pid, true);
                            if (ps.clicked) {
                                UwColor nc = uw_hex(k_palette[i], g_pick.a);
                                rgb_to_hsv(nc, &g_pick.h, &g_pick.s, &g_pick.v);
                                changed = true;
                            }
                            SwatchData *pd = &pool[pn++ & 127];
                            pd->c = uw_hex(k_palette[i], 1);
                            pd->hover = ps.hover_t;
                            ui_custom(pid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(20)) }, swatch_draw, pd);
                        }
                    }
                }
            }
        }
        ui_popup_end();
        if (changed && g_pick_id == eid.id) *c = hsv_to_rgb(g_pick.h, g_pick.s, g_pick.v, g_pick.a);
    }
    return changed;
}

/* ---- tabs / sections / props ------------------------------------------------------------------------------- */
bool ui_tabs(const char *id, int *active, const char *const *labels, const char *const *icons, int n) {
    bool changed = false;
    CLAY({ .id = ui_id(id), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(38)) }, .padding = UI_PAD(8, 8, 0, 0),
                                        .childGap = FS(2) },
           .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        for (int i = 0; i < n; i++) {
            Clay_ElementId tid = ui_idi(id, i + 1);
            UiState s = ui_interact(tid, true);
            if (s.clicked && *active != i) { *active = i; changed = true; }
            f32 sel = ui_anim(tid.id, 2, *active == i ? 1.0f : 0.0f, 22.0f);
            UwColor fg = ui_mix(ui_mix(g_theme.text3, g_theme.text2, s.hover_t), g_theme.text, sel);
            bool compact = n >= 4;   /* many tabs: drop icons and tighten padding so labels fit narrow panels */
            CLAY({ .id = tid, .layout = { .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_GROW(0) }, .padding = n >= 5 ? UI_PAD(4, 4, 0, 0) : compact ? UI_PAD(7, 7, 0, 0) : UI_PAD(10, 10, 0, 0),
                                          .childGap = FS(6), .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                if (icons && icons[i] && !compact) ui_icon(icons[i], 14, fg);
                ui_text(labels[i], sel > 0.5f ? FONT_SEMIBOLD : FONT_MEDIUM, UI_FS_LABEL, fg);
                CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = { CLAY_ATTACH_POINT_CENTER_BOTTOM, CLAY_ATTACH_POINT_CENTER_BOTTOM },
                                     .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
                       .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(18) + ui_dp(10) * sel), CLAY_SIZING_FIXED(ui_dp(2)) } },
                       .backgroundColor = ui_cola(g_theme.accent, sel), .cornerRadius = UI_RADIUS_ALL(1) }) {}
            }
            if (s.hovered) ui_set_cursor(2);
        }
    }
    return changed;
}

static UiSectionInfo s_sec[64];
static int s_nsec;
static u64 s_sec_frame;

int ui_sections_last_frame(const UiSectionInfo **out) {
    *out = s_sec;
    return s_sec_frame + 1 >= ui__frame() ? s_nsec : 0;
}

bool ui_section_set_open(const char *id, bool open) {
    const UiSectionInfo *ls;
    int n = ui_sections_last_frame(&ls), i = 0;
    while (i < n && strcmp(ls[i].id, id)) i++;
    if (i == n) return false;
    Clay_ElementId hid = ui_id(id);
    *ui_anim_slot(hid.id, 5) = 1;
    *ui_anim_slot(hid.id, 4) = open ? 1.0f : 0.0f;
    ui_request_redraw();
    return true;
}

bool ui_section_begin(const char *id, const char *title, const char *icon, bool default_open) {
    Clay_ElementId hid = ui_id(id);
    f32 *init = ui_anim_slot(hid.id, 5);
    f32 *open = ui_anim_slot(hid.id, 4);
    if (*init == 0) { *init = 1; *open = default_open ? 1.0f : 0.0f; }
    UiState s = ui_interact(hid, true);
    if (s.clicked) *open = *open > 0.5f ? 0.0f : 1.0f;
    bool is_open = *open > 0.5f;
    if (s_sec_frame != ui__frame()) { s_sec_frame = ui__frame(); s_nsec = 0; }
    if (s_nsec < (int)UW_ARRAY_COUNT(s_sec)) {
        UiSectionInfo *si = &s_sec[s_nsec++];
        snprintf(si->id, sizeof si->id, "%s", id);
        snprintf(si->title, sizeof si->title, "%s", title);
        si->open = is_open;
    }
    f32 rot = ui_anim(hid.id, 2, is_open ? 1.0f : 0.0f, 20.0f);
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
    d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    d.border = (Clay_BorderElementConfig){ ui_col(g_theme.border), { 0, 0, 0, 1, 0 } };
    Clay__ConfigureOpenElement(d);
    CLAY({ .id = hid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(36)) }, .padding = UI_PAD(14, 12, 0, 0),
                                  .childGap = FS(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_cola(g_theme.panel3, s.hover_t * 0.5f) }) {
        if (icon) ui_icon(icon, 14, ui_mix(g_theme.text2, g_theme.text, s.hover_t));
        ui_text(title, FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
        ui_spacer();
        ui_icon(rot > 0.5f ? ICON_CHEVRON_DOWN : ICON_CHEVRON_RIGHT, 14, g_theme.text3);
    }
    if (s.hovered) ui_set_cursor(2);
    if (is_open) {
        Clay__OpenElement();
        memset(&d, 0, sizeof d);
        d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
        d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
        d.layout.padding = UI_PAD(14, 14, 2, 14);
        d.layout.childGap = FS(10);
        Clay__ConfigureOpenElement(d);
        return true;
    }
    Clay__CloseElement();
    return false;
}

void ui_section_end(void) {
    Clay__CloseElement();   /* content */
    Clay__CloseElement();   /* section */
}

void ui_prop_begin(const char *label) {
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(ui_dp(UI_CTRL_H)) };
    d.layout.childGap = FS(10);
    d.layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    Clay__ConfigureOpenElement(d);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(76)), CLAY_SIZING_FIT(0) } } }) {
        ui_text(label, FONT_REGULAR, UI_FS_LABEL, g_theme.text2);
    }
    Clay__OpenElement();
    memset(&d, 0, sizeof d);
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
    d.layout.childGap = FS(6);
    d.layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    Clay__ConfigureOpenElement(d);
}

/* help for the property row that follows: a (?) at the end of the row */
static const char *g_prop_help;
static u64 g_prop_help_frame;
static int g_prop_help_seq;
void ui_prop_help(const char *text) {
    if (g_prop_help_frame != ui__frame()) { g_prop_help_frame = ui__frame(); g_prop_help_seq = 0; }
    g_prop_help = text && text[0] ? ui_fmt("%s", text) : NULL;
}
static void prop_help_emit(void) {
    if (!g_prop_help || g_prop_help_frame != ui__frame()) { g_prop_help = NULL; return; }
    const char *t = g_prop_help;
    g_prop_help = NULL;
    ui_help(ui_fmt("##ph%u-%d", uw_hash_str(t), g_prop_help_seq++), t);
}
void ui_prop_help_flush(void) { prop_help_emit(); }

void ui_prop_end(void) {
    prop_help_emit();
    Clay__CloseElement();
    Clay__CloseElement();
}

void ui_badge(const char *text, UwColor bg, UwColor fg) {
    CLAY({ .layout = { .padding = UI_PAD(7, 7, 2, 2) }, .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(5) }) {
        ui_text(text, FONT_SEMIBOLD, 10.5f, fg);
    }
}

typedef struct ProgData { f32 t; } ProgData;
static void prog_draw(UwRect r, void *u) {
    ProgData *d = (ProgData *)u;
    uidraw_rect(r, g_theme.panel3, ui_radius(r.h * 0.5f));
    if (d->t < 0) {
        f32 p = (f32)fmod(ui_time() * 0.8, 1.0);
        UwRect f = { r.x + (r.w * 1.3f) * p - r.w * 0.3f, r.y, r.w * 0.3f, r.h };
        uidraw_push_scissor(r);
        uidraw_rect(f, g_theme.accent, ui_radius(r.h * 0.5f));
        uidraw_pop_scissor();
        ui_request_redraw();
    } else {
        uidraw_rect((UwRect){ r.x, r.y, r.w * uw_saturate(d->t), r.h }, g_theme.accent, ui_radius(r.h * 0.5f));
    }
}
void ui_progress(f32 t) {
    static ProgData pool[16];
    static u64 pf;
    static int pn;
    if (pf != ui__frame()) { pf = ui__frame(); pn = 0; }
    ProgData *d = &pool[pn++ & 15];
    d->t = t;
    ui_custom(ui_idi("progress", pn), (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(6)) }, prog_draw, d);
}

void ui_kbd(const char *keys) {
    CLAY({ .layout = { .padding = UI_PAD(6, 6, 2, 2) }, .backgroundColor = ui_col(g_theme.panel3), .cornerRadius = UI_RADIUS_ALL(4),
           .border = { ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } } }) {
        ui_text(keys, FONT_MEDIUM, 11, g_theme.text2);
    }
}

/* ---- code editor -------------------------------------------------------------------------------------------- */
/* One code editor is on screen at a time (the script dialog); its line table and text snapshot are module state. */
#define CODE_MAX_LINES 20000
typedef struct CodeData {
    char *text;              /* snapshot drawn this frame (owned) */
    int textcap;
    int len, nlines;
    int starts[CODE_MAX_LINES + 1];
    bool focused;
    int cursor, anchor;
    f32 sx, sy;              /* copies of the scroll for drawing */
    int style, px;
    f32 lh, gutter;
    int err_line;
} CodeData;
static CodeData g_cd;
static int g_code_style = -1;
typedef struct CodeSnap { char *text; int cursor; } CodeSnap;
static struct { u32 id; CodeSnap hist[64]; int n, pos; f64 t_last; } g_cu;

static int code_style(void) {
    if (g_code_style < 0) {
        const char *p = "C:\\Windows\\Fonts\\consola.ttf";
        g_code_style = uw_file_exists(p) ? font_style_for_file(p, 400) : FONT_REGULAR;
        if (g_code_style < 0) g_code_style = FONT_REGULAR;
    }
    return g_code_style;
}

static void code_lines(CodeData *d, const char *buf) {
    d->len = (int)strlen(buf);
    d->nlines = 1;
    d->starts[0] = 0;
    for (int i = 0; i < d->len && d->nlines < CODE_MAX_LINES; i++) if (buf[i] == '\n') d->starts[d->nlines++] = i + 1;
}
static int code_line_len(const CodeData *d, int i) {
    int s = d->starts[i], e = i + 1 < d->nlines ? d->starts[i + 1] - 1 : d->len;
    return UW_MAX(e - s, 0);
}
static int code_line_of(const CodeData *d, int idx) {
    int lo = 0, hi = d->nlines - 1;
    while (lo < hi) { int mid = (lo + hi + 1) / 2; if (d->starts[mid] <= idx) lo = mid; else hi = mid - 1; }
    return lo;
}
/* the text the line table was built from */
static const char *g_code_src;
static int code_nav(void *u, int idx, int dir) {
    CodeData *d = (CodeData *)u;
    const char *t = g_code_src;
    int li = code_line_of(d, idx);
    if (dir == -100) {                       /* Home: first non-blank, then column 0 */
        int s = d->starts[li], k = s, e = s + code_line_len(d, li);
        while (k < e && (t[k] == ' ' || t[k] == '\t')) k++;
        return idx == k ? s : k;
    }
    if (dir == 100) return d->starts[li] + code_line_len(d, li);
    int nl = li + dir;
    if (dir == -1000 || dir == 1000) nl = li + (dir < 0 ? -1 : 1) * UW_MAX(1, (int)(ui_dp(300) / d->lh));
    if (nl < 0) return 0;
    if (nl >= d->nlines) return d->len;
    f32 x = font_x_of(d->style, d->px, t + d->starts[li], code_line_len(d, li), idx - d->starts[li], 0);
    return d->starts[nl] + font_hit_index(d->style, d->px, t + d->starts[nl], code_line_len(d, nl), x, 0);
}

static bool code_word_in(const char *s, int n, const char *const *list, size_t cnt) {
    for (size_t i = 0; i < cnt; i++) if ((int)strlen(list[i]) == n && !memcmp(list[i], s, (size_t)n)) return true;
    return false;
}
static const char *const k_lua_kw[] = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
                                        "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };
static const char *const k_lua_bi[] = { "uw", "g", "self", "P", "print", "math", "string", "table", "utf8", "coroutine", "pairs", "ipairs",
                                        "tostring", "tonumber", "type", "select", "pcall", "xpcall", "error", "assert", "setmetatable",
                                        "getmetatable", "rawget", "rawset", "next", "unpack", "require",
                                        "init", "update", "draw", "on_pointer", "on_tap", "on_key", "on_event", "on_video" };

/* Scans one line for the comment / long-string state at its end. state: 0 code, 1 inside --[[ ]], 2 inside [[ ]] */
static int code_scan_state(const char *s, int n, int state) {
    for (int k = 0; k < n; k++) {
        if (state) { if (k + 1 < n && s[k] == ']' && s[k + 1] == ']') { state = 0; k++; } continue; }
        if (s[k] == '-' && k + 1 < n && s[k + 1] == '-') {
            if (k + 3 < n && s[k + 2] == '[' && s[k + 3] == '[') { state = 1; k += 3; continue; }
            break;
        }
        if (s[k] == '[' && k + 1 < n && s[k + 1] == '[') { state = 2; k++; continue; }
        if (s[k] == '"' || s[k] == '\'') { char q = s[k]; k++; while (k < n && s[k] != q) { if (s[k] == '\\') k++; k++; } }
    }
    return state;
}

static void code_draw_line(const CodeData *d, const char *s, int n, f32 x, f32 base, int *state) {
    bool dark = g_theme.dark;
    UwColor c_kw = dark ? uw_hex(0xC586C0, 1) : uw_hex(0xAF00DB, 1), c_bi = dark ? uw_hex(0x4FC1FF, 1) : uw_hex(0x0070C1, 1);
    UwColor c_str = dark ? uw_hex(0xCE9178, 1) : uw_hex(0xA31515, 1), c_com = dark ? uw_hex(0x6A9955, 1) : uw_hex(0x008000, 1);
    UwColor c_num = dark ? uw_hex(0xB5CEA8, 1) : uw_hex(0x098658, 1), c_txt = g_theme.text;
    UwColor c_pun = ui_alpha(g_theme.text, 0.75f);
    int i = 0;
    while (i < n) {
        int j = i + 1;
        UwColor c = c_txt;
        unsigned char ch = (unsigned char)s[i];
        if (*state) {
            j = n;
            for (int k = i; k + 1 < n; k++) if (s[k] == ']' && s[k + 1] == ']') { j = k + 2; break; }
            c = *state == 1 ? c_com : c_str;
            if (j < n || (j == n && n >= 2 && s[n - 2] == ']' && s[n - 1] == ']')) *state = 0;
        } else if (ch == '-' && i + 1 < n && s[i + 1] == '-') {
            c = c_com;
            if (i + 3 < n && s[i + 2] == '[' && s[i + 3] == '[') { *state = 1; j = i + 4; }
            else j = n;
        } else if (ch == '[' && i + 1 < n && s[i + 1] == '[') {
            *state = 2; j = i + 2; c = c_str;
        } else if (ch == '"' || ch == '\'') {
            j = i + 1;
            while (j < n && s[j] != (char)ch) { if (s[j] == '\\') j++; j++; }
            j = UW_MIN(j + 1, n);
            c = c_str;
        } else if (isdigit(ch) || (ch == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))) {
            while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '.')) j++;
            c = c_num;
        } else if (isalpha(ch) || ch == '_') {
            while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            if (code_word_in(s + i, j - i, k_lua_kw, UW_ARRAY_COUNT(k_lua_kw))) c = c_kw;
            else if (code_word_in(s + i, j - i, k_lua_bi, UW_ARRAY_COUNT(k_lua_bi))) c = c_bi;
        } else if (ch >= 0x80) {
            while (j < n && ((unsigned char)s[j] >= 0x80)) j++;
        } else {
            while (j < n && ispunct((unsigned char)s[j]) && s[j] != '"' && s[j] != '\'' && s[j] != '-' && s[j] != '[' && s[j] != '_') j++;
            c = (ch == ' ' || ch == '\t') ? c_txt : c_pun;
        }
        if (j > n) j = n;
        x += uidraw_text(x, base, d->style, d->px, s + i, j - i, c, 0);
        i = j;
    }
}

static void code_draw(UwRect r, void *u) {
    CodeData *d = (CodeData *)u;
    const char *t = d->text;
    if (!t) return;
    uidraw_push_scissor(r);
    uidraw_rect((UwRect){ r.x, r.y, d->gutter, r.h }, ui_alpha(g_theme.panel3, 0.55f), ui_radius(0));
    f32 asc = font_ascent(d->style, d->px);
    f32 pad_y = ui_dp(4);
    int first = UW_MAX((int)((d->sy - pad_y) / d->lh), 0), last = UW_MIN((int)((d->sy + r.h) / d->lh) + 1, d->nlines - 1);
    int state = 0;
    for (int i = 0; i < first; i++) state = code_scan_state(t + d->starts[i], code_line_len(d, i), state);
    int sa = UW_MIN(d->anchor, d->cursor), sb = UW_MAX(d->anchor, d->cursor);
    f32 tx = r.x + d->gutter + ui_dp(8) - d->sx;
    int cur_line = code_line_of(d, d->cursor);
    UwRect text_clip = { r.x + d->gutter + ui_dp(2), r.y, r.w - d->gutter - ui_dp(2), r.h };
    for (int i = first; i <= last; i++) {
        f32 y = r.y + pad_y + i * d->lh - d->sy;
        int s0 = d->starts[i], n = code_line_len(d, i);
        if (d->err_line == i + 1) uidraw_rect((UwRect){ r.x, y, r.w, d->lh }, ui_alpha(g_theme.danger, 0.20f), ui_radius(0));
        else if (d->focused && i == cur_line && sa == sb) uidraw_rect((UwRect){ r.x + d->gutter, y, r.w - d->gutter, d->lh }, ui_alpha(g_theme.text, 0.045f), ui_radius(0));
        char num[16];
        int nl = snprintf(num, sizeof num, "%d", i + 1);
        f32 nw = font_measure(d->style, d->px, num, nl, 0);
        UwColor nc = d->err_line == i + 1 ? g_theme.danger : (d->focused && i == cur_line ? g_theme.text2 : g_theme.text3);
        uidraw_text(r.x + d->gutter - ui_dp(8) - nw, y + (d->lh - font_line_height(d->style, d->px)) * 0.5f + asc, d->style, d->px, num, nl, nc, 0);
        uidraw_push_scissor(text_clip);
        if (d->focused && sa != sb && sb > s0 && sa <= s0 + n) {
            int a = UW_MAX(sa, s0), b = UW_MIN(sb, s0 + n);
            f32 xa = font_x_of(d->style, d->px, t + s0, n, a - s0, 0), xb = font_x_of(d->style, d->px, t + s0, n, b - s0, 0);
            if (sb > s0 + n) xb += ui_dp(6);
            uidraw_rect((UwRect){ tx + xa, y, xb - xa, d->lh }, g_theme.selection, ui_radius(2));
        }
        code_draw_line(d, t + s0, n, tx, y + (d->lh - font_line_height(d->style, d->px)) * 0.5f + asc, &state);
        uidraw_pop_scissor();
    }
    if (d->focused) {
        f32 cx = font_x_of(d->style, d->px, t + d->starts[cur_line], code_line_len(d, cur_line), d->cursor - d->starts[cur_line], 0);
        f32 cy = r.y + pad_y + cur_line * d->lh - d->sy;
        if (tx + cx >= text_clip.x - 1 && fmod(ui_time() - g_ts.blink0, 1.06) < 0.6)
            uidraw_rect((UwRect){ roundf(tx + cx), cy, ui_dp(1.5f), d->lh }, g_theme.accent, ui_radius(0));
        UwWindow *w = ui__window();
        if (w) uw_window_set_ime_pos(w, tx + cx, cy + d->lh, d->lh);
        ui_request_redraw();
    }
    uidraw_pop_scissor();
}

static void code_hist_reset(u32 id, const char *buf) {
    for (int i = 0; i < g_cu.n; i++) uw_free(g_cu.hist[i].text);
    memset(&g_cu, 0, sizeof g_cu);
    g_cu.id = id;
    g_cu.hist[0].text = uw_strdup(buf);
    g_cu.n = 1;
}

static void code_hist_push(const char *buf, int cursor, bool merge) {
    f64 now = ui_time();
    for (int i = g_cu.pos + 1; i < g_cu.n; i++) uw_free(g_cu.hist[i].text);
    g_cu.n = g_cu.pos + 1;
    if (merge && now - g_cu.t_last < 1.0 && g_cu.pos > 0) {   /* typing in a burst: one undo step */
        uw_free(g_cu.hist[g_cu.pos].text);
    } else {
        if (g_cu.n >= 64) { uw_free(g_cu.hist[0].text); memmove(g_cu.hist, g_cu.hist + 1, sizeof g_cu.hist[0] * 63); g_cu.n--; }
        g_cu.pos = g_cu.n++;
    }
    g_cu.hist[g_cu.pos].text = uw_strdup(buf);
    g_cu.hist[g_cu.pos].cursor = cursor;
    g_cu.t_last = now;
}

void ui_code_editor_reset(void) { code_hist_reset(0, ""); }

static void code_delete_sel(char *buf) {
    if (g_ts.anchor == g_ts.cursor) return;
    int a = UW_MIN(g_ts.anchor, g_ts.cursor);
    te_delete_range(buf, g_ts.anchor, g_ts.cursor);
    g_ts.cursor = g_ts.anchor = a;
}

bool ui_code_editor(const char *id, char *buf, int cap, int error_line, f32 height_px, bool *save) {
    Clay_ElementId eid = ui_id(id);
    Clay_ElementId tid = ui_id(ui_fmt("%s##code", id));
    UiState s = ui_interact(eid, true);
    bool focused = ui__focus() == eid.id;
    if (save) *save = false;
    CodeData *d = &g_cd;
    d->style = code_style();
    d->px = (int)ui_dp(13.5f);
    d->lh = ceilf(font_line_height(d->style, d->px) * 1.38f);
    d->err_line = error_line;
    f32 *sx = ui_anim_slot(eid.id, 3), *sy = ui_anim_slot(eid.id, 4), *last_cursor = ui_anim_slot(eid.id, 5);
    if (g_cu.id != eid.id) code_hist_reset(eid.id, buf);
    g_code_src = buf;
    code_lines(d, buf);
    char digits[16];
    int ndig = snprintf(digits, sizeof digits, "%d", UW_MAX(d->nlines, 999));
    d->gutter = font_measure(d->style, d->px, digits, ndig, 0) + ui_dp(20);
    UwRect tr = ui_rect_of(tid);
    f32 text_x0 = tr.x + d->gutter + ui_dp(8);
    f32 pad_y = ui_dp(4);
    const UiMouse *m = ui_mouse();
    bool moved_by_mouse = false;
    if (s.pressed || (s.active && focused && m->down[0])) {
        if (s.pressed) { ui__set_focus(eid.id); focused = true; g_ts.id = eid.id; g_ts.blink0 = ui_time(); }
        int li = UW_CLAMP((int)((m->y - tr.y - pad_y + *sy) / d->lh), 0, d->nlines - 1);
        int idx = d->starts[li] + font_hit_index(d->style, d->px, buf + d->starts[li], code_line_len(d, li), m->x - text_x0 + *sx, 0);
        g_ts.cursor = idx;
        if (s.pressed && !(ui_mods() & UW_MOD_SHIFT)) g_ts.anchor = idx;
        if (s.double_clicked) {                 /* select the word */
            int a = idx, b = idx;
            while (a > 0 && (isalnum((unsigned char)buf[a - 1]) || buf[a - 1] == '_')) a--;
            while (b < d->len && (isalnum((unsigned char)buf[b]) || buf[b] == '_')) b++;
            g_ts.anchor = a; g_ts.cursor = b;
        }
        moved_by_mouse = true;
    }
    if (focused && g_ts.id != eid.id) { g_ts.id = eid.id; g_ts.cursor = g_ts.anchor = 0; }
    bool changed = false;
    if (focused) {
        g_ts.cursor = UW_CLAMP(g_ts.cursor, 0, d->len);
        g_ts.anchor = UW_CLAMP(g_ts.anchor, 0, d->len);
        bool ctrl = (ui_mods() & UW_MOD_CTRL) != 0, shift = (ui_mods() & UW_MOD_SHIFT) != 0;
        bool merge = true;
        if (ctrl && ui_key_pressed('S')) { ui_consume_key('S'); if (save) *save = true; }
        if (ctrl && (ui_key_pressed('Z') || ui_key_pressed('Y'))) {
            bool redo = ui_key_pressed('Y') || shift;
            ui_consume_key('Z');
            ui_consume_key('Y');
            int to = redo ? g_cu.pos + 1 : g_cu.pos - 1;
            if (to >= 0 && to < g_cu.n) {
                g_cu.pos = to;
                snprintf(buf, (size_t)cap, "%s", g_cu.hist[to].text);
                int c = redo ? g_cu.hist[to].cursor : g_cu.hist[to + 1].cursor;
                g_ts.cursor = g_ts.anchor = UW_CLAMP(c, 0, (int)strlen(buf));
                changed = true;
            }
            g_cu.t_last = 0;
        }
        if (!changed && ui_key_pressed(VK_TAB)) {
            ui_consume_key(VK_TAB);
            int la = code_line_of(d, UW_MIN(g_ts.anchor, g_ts.cursor)), lb = code_line_of(d, UW_MAX(g_ts.anchor, g_ts.cursor));
            if (shift || la != lb) {             /* indent / outdent every selected line */
                int delta_c = 0, delta_a = 0;
                for (int li = lb; li >= la; li--) {
                    int ls = d->starts[li];
                    if (shift) {
                        int k = 0;
                        while (k < 4 && buf[ls + k] == ' ') k++;
                        if (k) { te_delete_range(buf, ls, ls + k); if (g_ts.cursor > ls) delta_c -= UW_MIN(k, g_ts.cursor - ls); if (g_ts.anchor > ls) delta_a -= UW_MIN(k, g_ts.anchor - ls); }
                    } else if (te_insert(buf, cap, ls, "    ", 4)) {
                        if (g_ts.cursor >= ls) delta_c += 4;
                        if (g_ts.anchor >= ls) delta_a += 4;
                    }
                }
                g_ts.cursor += delta_c;
                g_ts.anchor += delta_a;
            } else {
                code_delete_sel(buf);
                int col = g_ts.cursor - d->starts[la], k = 4 - col % 4;
                if (te_insert(buf, cap, g_ts.cursor, "    ", k)) { g_ts.cursor += k; g_ts.anchor = g_ts.cursor; }
            }
            changed = true;
            merge = false;
        }
        if (!changed && ui_key_pressed(VK_RETURN)) {
            ui_consume_key(VK_RETURN);
            code_delete_sel(buf);
            code_lines(d, buf);
            int li = code_line_of(d, g_ts.cursor), ls = d->starts[li];
            char ins[160];
            int k = 0;
            ins[k++] = '\n';
            for (int p = ls; p < g_ts.cursor && (buf[p] == ' ' || buf[p] == '\t') && k < 120; p++) ins[k++] = buf[p];
            /* one level deeper after then / do / else / repeat / function(...) / an opening bracket */
            int e = g_ts.cursor;
            while (e > ls && (buf[e - 1] == ' ' || buf[e - 1] == '\t')) e--;
            static const char *const openers[] = { "then", "do", "else", "repeat", "{", "(" };
            bool open = false;
            for (size_t o = 0; o < UW_ARRAY_COUNT(openers); o++) {
                int ol = (int)strlen(openers[o]);
                if (e - ls >= ol && !memcmp(buf + e - ol, openers[o], (size_t)ol)) {
                    bool word = isalpha((unsigned char)openers[o][0]);
                    if (!word || e - ls == ol || !(isalnum((unsigned char)buf[e - ol - 1]) || buf[e - ol - 1] == '_')) open = true;
                }
            }
            if (!open && e > ls && buf[e - 1] == ')')
                for (int p = ls; p + 8 <= e; p++) if (!memcmp(buf + p, "function", 8)) { open = true; break; }
            if (open) for (int q = 0; q < 4; q++) ins[k++] = ' ';
            if (te_insert(buf, cap, g_ts.cursor, ins, k)) { g_ts.cursor += k; g_ts.anchor = g_ts.cursor; changed = true; }
            merge = false;
        }
        if (ui_key_pressed(VK_PRIOR) || ui_key_pressed(VK_NEXT)) {
            int dir = ui_key_pressed(VK_PRIOR) ? -1000 : 1000;
            ui_consume_key(VK_PRIOR);
            ui_consume_key(VK_NEXT);
            code_lines(d, buf);
            g_ts.cursor = code_nav(d, g_ts.cursor, dir);
            if (!shift) g_ts.anchor = g_ts.cursor;
        }
        code_lines(d, buf);
        if (te_keys(buf, cap, true, false, NULL, code_nav, d)) changed = true;
        focused = ui__focus() == eid.id;
        if (changed) {
            code_lines(d, buf);
            code_hist_push(buf, g_ts.cursor, merge);
            g_ts.blink0 = ui_time();
        }
    }
    /* scrolling: wheel (Shift = sideways), and keep the caret in view when it moved */
    f32 view_h = UW_MAX(height_px - ui_dp(2), d->lh);
    f32 content_h = d->lh * d->nlines + pad_y * 2;
    if (s.hovered && (m->wheel_y != 0 || m->wheel_x != 0)) {
        if (ui_mods() & UW_MOD_SHIFT) *sx -= m->wheel_y * ui_dp(80);
        else *sy -= m->wheel_y * d->lh * 3;
        *sx -= m->wheel_x * ui_dp(80);
        ui_consume_wheel();
    }
    if (focused && (int)*last_cursor != g_ts.cursor) {
        int li = code_line_of(d, g_ts.cursor);
        f32 cy = pad_y + li * d->lh;
        if (cy < *sy) *sy = cy - (moved_by_mouse ? 0 : d->lh);
        if (cy + d->lh > *sy + view_h) *sy = cy + d->lh - view_h + (moved_by_mouse ? 0 : d->lh);
        f32 cx = font_x_of(d->style, d->px, buf + d->starts[li], code_line_len(d, li), g_ts.cursor - d->starts[li], 0);
        f32 vis_w = tr.w - d->gutter - ui_dp(20);
        if (vis_w > 0) {
            if (cx < *sx) *sx = UW_MAX(cx - ui_dp(60), 0.0f);
            if (cx > *sx + vis_w) *sx = cx - vis_w + ui_dp(60);
        }
        *last_cursor = (f32)g_ts.cursor;
    }
    *sy = UW_CLAMP(*sy, 0.0f, UW_MAX(0.0f, content_h - view_h));
    *sx = UW_MAX(*sx, 0.0f);
    /* snapshot for drawing (the buffer may change before the frame renders) */
    if (d->textcap < d->len + 1) { d->textcap = d->len + 1024; d->text = uw_realloc(d->text, (size_t)d->textcap); }
    memcpy(d->text, buf, (size_t)d->len + 1);
    d->focused = focused;
    d->cursor = UW_CLAMP(g_ts.cursor, 0, d->len);
    d->anchor = UW_CLAMP(g_ts.anchor, 0, d->len);
    d->sx = *sx;
    d->sy = *sy;
    f32 ft = ui_anim(eid.id, 2, focused ? 1.0f : 0.0f, 25.0f);
    UwColor bd = ui_mix(ui_mix(g_theme.border, g_theme.border_strong, s.hover_t), g_theme.accent, ft);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height_px) }, .padding = { 1, 1, 1, 1 } },
           .backgroundColor = ui_col(g_theme.dark ? uw_hex(0x101217, 1) : uw_hex(0xFBFBFC, 1)), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS),
           .border = { ui_col(bd), { 1, 1, 1, 1, 0 } }, .clip = { .horizontal = true, .vertical = true } }) {
        ui_custom(tid, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, code_draw, d);
    }
    if (s.hovered) ui_set_cursor(1);
    return changed;
}

void ui_code_editor_info(int *line, int *col, int *lines) {
    const CodeData *d = &g_cd;
    int li = d->nlines ? code_line_of(d, d->cursor) : 0;
    if (line) *line = li + 1;
    if (col) *col = d->cursor - (d->nlines ? d->starts[li] : 0) + 1;
    if (lines) *lines = d->nlines;
}

void ui_code_editor_goto(const char *id, const char *buf, int line) {
    /* put the caret at the start of `line` (1-based) and focus the editor */
    Clay_ElementId eid = ui_id(id);
    ui__set_focus(eid.id);
    g_ts.id = eid.id;
    int idx = 0;
    const char *t = buf;
    if (t) for (int l = 1; l < line && t[idx]; idx++) if (t[idx] == '\n') l++;
    g_ts.cursor = g_ts.anchor = idx;
    g_ts.blink0 = ui_time();
}
