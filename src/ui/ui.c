#define CLAY_IMPLEMENTATION
#include "clay.h"
#include "ui.h"

UiTheme g_theme;

typedef struct AnimEntry { u32 key; f32 v[6]; } AnimEntry;
typedef struct CustomItem { UiCustomFn fn; UiGpuFn gpu; void *user; } CustomItem;
typedef struct Toast { char msg[200]; UiToastKind kind; f64 t0; } Toast;

static const int k_shadow_sm = 1, k_shadow_md = 2, k_shadow_lg = 3;
const void *UI_SHADOW_SM = &k_shadow_sm;
const void *UI_SHADOW_MD = &k_shadow_md;
const void *UI_SHADOW_LG = &k_shadow_lg;

static struct {
    Clay_Arena arena;
    Clay_Context *clay;
    UwWindow *win;
    int w, h;
    f32 scale;
    f64 now, prev;
    f32 dt;
    UiMouse m;
    bool down[3];
    bool acc_pressed[3], acc_released[3];
    int acc_clicks;
    f32 acc_wx, acc_wy;
    f32 mx, my, last_mx, last_my;
    int keys[64];
    bool key_used[64];
    int nkeys;
    int acc_keys[64];
    int acc_nkeys;
    u32 chars[128];
    int nchars;
    u32 acc_chars[128];
    int acc_nchars;
    int mods, test_mods;
    bool wheel_used;
    u32 hot, hot_next;
    u32 active;
    u32 focus;
    char *sbuf;
    size_t sused, scap;
    AnimEntry *anim;
    int anim_cap, anim_count;
    bool redraw;
    f64 redraw_at;
    int cursor;
    u32 tip_id;
    f64 tip_t0;
    const char *tip_text;
    UwRect tip_anchor;
    char popup[64];
    bool popup_at_point;
    f32 popup_x, popup_y;
    u64 popup_frame;
    UwRect popup_rect_last, popup_anchor_last;
    char modal[64];
    u64 frame;
    UwRect titlebar;
    UwRect inter[64], inter_last[64];
    int ninter, ninter_last;
    UwRect bmin, bmax, bclose;
    Toast toasts[6];
    int ntoasts;
    ID3D11RenderTargetView *rtv;
    bool clay_error_logged[16];
} G;

/* ---- theme ------------------------------------------------------------------------------- */
void ui_set_theme(bool dark) {
    UiTheme t;
    memset(&t, 0, sizeof t);
    t.dark = dark;
    if (dark) {
        t.bg = uw_hex(0x0E1014, 1);
        t.titlebar = uw_hex(0x0E1014, 1);
        t.panel = uw_hex(0x15171C, 1);
        t.panel2 = uw_hex(0x1C1F25, 1);
        t.panel3 = uw_hex(0x252930, 1);
        t.input = uw_hex(0x111317, 1);
        t.border = uw_hex(0x24272E, 1);
        t.border_strong = uw_hex(0x333843, 1);
        t.text = uw_hex(0xE9EBEF, 1);
        t.text2 = uw_hex(0xA2A8B3, 1);
        t.text3 = uw_hex(0x6A7180, 1);
        t.text_inv = uw_hex(0x0E1014, 1);
        t.accent = uw_hex(0x4C8DFF, 1);
        t.accent_hover = uw_hex(0x6AA0FF, 1);
        t.accent_press = uw_hex(0x3A78E6, 1);
        t.accent_soft = uw_hex(0x4C8DFF, 0.16f);
        t.accent_text = uw_hex(0xFFFFFF, 1);
        t.danger = uw_hex(0xF2555A, 1);
        t.danger_soft = uw_hex(0xF2555A, 0.15f);
        t.success = uw_hex(0x2FC48D, 1);
        t.warning = uw_hex(0xF2A93B, 1);
        t.info = uw_hex(0x4C8DFF, 1);
        t.shadow = uw_rgba(0, 0, 0, 0.55f);
        t.overlay = uw_rgba(0.02f, 0.03f, 0.05f, 0.62f);
        t.canvas_bg = uw_hex(0x0A0B0E, 1);
        t.selection = uw_hex(0x4C8DFF, 0.35f);
        t.focus_ring = uw_hex(0x4C8DFF, 0.55f);
        t.text_gamma = 0.82f;
    } else {
        t.bg = uw_hex(0xECEEF2, 1);
        t.titlebar = uw_hex(0xECEEF2, 1);
        t.panel = uw_hex(0xFFFFFF, 1);
        t.panel2 = uw_hex(0xF6F7F9, 1);
        t.panel3 = uw_hex(0xECEEF2, 1);
        t.input = uw_hex(0xFFFFFF, 1);
        t.border = uw_hex(0xE2E5EA, 1);
        t.border_strong = uw_hex(0xCCD1D9, 1);
        t.text = uw_hex(0x15181D, 1);
        t.text2 = uw_hex(0x4D5563, 1);
        t.text3 = uw_hex(0x9AA1AD, 1);
        t.text_inv = uw_hex(0xFFFFFF, 1);
        t.accent = uw_hex(0x2F6FEB, 1);
        t.accent_hover = uw_hex(0x4A82F0, 1);
        t.accent_press = uw_hex(0x255ED0, 1);
        t.accent_soft = uw_hex(0x2F6FEB, 0.12f);
        t.accent_text = uw_hex(0xFFFFFF, 1);
        t.danger = uw_hex(0xE5484D, 1);
        t.danger_soft = uw_hex(0xE5484D, 0.12f);
        t.success = uw_hex(0x18A874, 1);
        t.warning = uw_hex(0xD98A12, 1);
        t.info = uw_hex(0x2F6FEB, 1);
        t.shadow = uw_rgba(0.06f, 0.09f, 0.16f, 0.18f);
        t.overlay = uw_rgba(0.08f, 0.1f, 0.14f, 0.38f);
        t.canvas_bg = uw_hex(0xDADDE3, 1);
        t.selection = uw_hex(0x2F6FEB, 0.25f);
        t.focus_ring = uw_hex(0x2F6FEB, 0.45f);
        t.text_gamma = 1.0f;
    }
    t.wall_left = uw_hex(0x7C5CFF, 1);
    t.wall_center = uw_hex(0x2FB8E6, 1);
    t.wall_right = uw_hex(0xFF8A3D, 1);
    g_theme = t;
    uidraw_set_text_gamma(t.text_gamma);
    G.redraw = true;
}

/* ---- helpers ---------------------------------------------------------------------------------- */
f32 ui_dp(f32 v) { return roundf(v * (G.scale > 0 ? G.scale : 1.0f)); }
f32 ui_scale(void) { return G.scale; }
Clay_Color ui_col(UwColor c) { return (Clay_Color){ c.r * 255.0f, c.g * 255.0f, c.b * 255.0f, c.a * 255.0f }; }
Clay_Color ui_cola(UwColor c, f32 m) { return (Clay_Color){ c.r * 255.0f, c.g * 255.0f, c.b * 255.0f, c.a * m * 255.0f }; }
UwColor ui_mix(UwColor a, UwColor b, f32 t) {
    return uw_rgba(uw_lerpf(a.r, b.r, t), uw_lerpf(a.g, b.g, t), uw_lerpf(a.b, b.b, t), uw_lerpf(a.a, b.a, t));
}
UwColor ui_alpha(UwColor c, f32 a) { c.a *= a; return c; }

static char *arena_alloc(size_t n) {
    if (G.sused + n > G.scap) {
        UW_LOGW("ui string arena exhausted");
        return NULL;
    }
    char *p = G.sbuf + G.sused;
    G.sused += (n + 7) & ~(size_t)7;
    return p;
}

/* per-frame structs (custom draw data); when the arena is full they share one scratch block instead of writing out of bounds */
static void *arena_struct(size_t n) {
    char *p = arena_alloc(n);
    if (p) return p;
    static char fallback[256];
    return fallback;
}

Clay_String ui_str(const char *s) {
    size_t n = s ? strlen(s) : 0;
    char *p = arena_alloc(n + 1);
    if (!p) return (Clay_String){ .isStaticallyAllocated = true, .length = 0, .chars = "" };   /* arena full / no frame: empty, never a write */
    if (n) memcpy(p, s, n);
    p[n] = 0;
    return (Clay_String){ .isStaticallyAllocated = false, .length = (int32_t)n, .chars = p };
}

const char *ui_fmt(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return ui_str(buf).chars;
}

Clay_String ui_strf(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return ui_str(buf);
}

Clay_ElementId ui_id(const char *s) { return Clay_GetElementId(ui_str(s)); }
Clay_ElementId ui_idi(const char *s, int i) { return Clay_GetElementIdWithIndex(ui_str(s), (uint32_t)i); }

/* ---- anim storage ------------------------------------------------------------------------------ */
static AnimEntry *anim_get(u32 key) {
    if (!key) key = 1;
    if ((G.anim_count + 1) * 10 > G.anim_cap * 7) {
        AnimEntry *old = G.anim;
        int oc = G.anim_cap;
        G.anim_cap = oc ? oc * 2 : 1024;
        G.anim = UW_NEW_ARRAY(AnimEntry, G.anim_cap);
        G.anim_count = 0;
        for (int i = 0; i < oc; i++) {
            if (!old[i].key) continue;
            u32 m = (u32)G.anim_cap - 1;
            for (u32 j = (old[i].key * 2654435761u) & m;; j = (j + 1) & m)
                if (!G.anim[j].key) { G.anim[j] = old[i]; G.anim_count++; break; }
        }
        uw_free(old);
    }
    u32 m = (u32)G.anim_cap - 1;
    for (u32 j = (key * 2654435761u) & m;; j = (j + 1) & m) {
        if (G.anim[j].key == key) return &G.anim[j];
        if (!G.anim[j].key) {
            G.anim[j].key = key;
            G.anim_count++;
            return &G.anim[j];
        }
    }
}

f32 *ui_anim_slot(u32 id, int slot) { return &anim_get(id)->v[UW_CLAMP(slot, 0, 5)]; }

f32 ui_anim(u32 id, int slot, f32 target, f32 speed) {
    f32 *v = ui_anim_slot(id, slot);
    f32 k = 1.0f - expf(-speed * G.dt);
    *v += (target - *v) * k;
    if (fabsf(target - *v) < 0.002f) *v = target;
    else G.redraw = true;
    return *v;
}

/* ---- Clay glue ------------------------------------------------------------------------------- */
static Clay_Dimensions measure_text(Clay_StringSlice t, Clay_TextElementConfig *cfg, void *u) {
    UW_UNUSED(u);
    f32 w = font_measure(cfg->fontId, cfg->fontSize, t.chars, t.length, (f32)cfg->letterSpacing);
    f32 h = cfg->lineHeight ? (f32)cfg->lineHeight : ceilf(font_line_height(cfg->fontId, cfg->fontSize));
    return (Clay_Dimensions){ ceilf(w), h };
}

static void clay_error(Clay_ErrorData e) {
    int t = (int)e.errorType;
    if (t >= 0 && t < 16 && !G.clay_error_logged[t]) {
        G.clay_error_logged[t] = true;
        UW_LOGW("clay error %d: %.*s", t, (int)e.errorText.length, e.errorText.chars);
    }
}

void ui_init(void) {
    memset(&G, 0, sizeof G);
    G.scale = 1.0f;
    Clay_SetMaxElementCount(16384);
    Clay_SetMaxMeasureTextCacheWordCount(65536);
    u32 mem = Clay_MinMemorySize();
    G.arena = Clay_CreateArenaWithCapacityAndMemory(mem, uw_alloc(mem));
    G.clay = Clay_Initialize(G.arena, (Clay_Dimensions){ 1280, 720 }, (Clay_ErrorHandler){ clay_error, 0 });
    Clay_SetMeasureTextFunction(measure_text, NULL);
    G.scap = 512 * 1024;
    G.sbuf = (char *)uw_alloc(G.scap);
    G.mx = G.my = -10000;
    ui_set_theme(true);
}

void ui_shutdown(void) {
    uw_free(G.arena.memory);
    uw_free(G.sbuf);
    uw_free(G.anim);
    memset(&G, 0, sizeof G);
}

void ui_feed_event(const UwEvent *e) {
    G.redraw = true;
    switch (e->type) {
    case UW_EV_MOUSE_MOVE: G.mx = e->x; G.my = e->y; break;
    case UW_EV_MOUSE_LEAVE: if (!G.down[0]) { G.mx = -10000; G.my = -10000; } break;
    case UW_EV_MOUSE_DOWN:
        G.mx = e->x; G.my = e->y;
        if (e->button >= 0 && e->button < 3) { G.down[e->button] = true; G.acc_pressed[e->button] = true; }
        G.acc_clicks = e->clicks;
        if (G.win) uw_window_capture_mouse(G.win, true);
        break;
    case UW_EV_MOUSE_UP:
        G.mx = e->x; G.my = e->y;
        if (e->button >= 0 && e->button < 3) { G.down[e->button] = false; G.acc_released[e->button] = true; }
        if (G.win && !G.down[0] && !G.down[1] && !G.down[2]) uw_window_capture_mouse(G.win, false);
        break;
    case UW_EV_MOUSE_WHEEL: G.acc_wx += e->wheel_x; G.acc_wy += e->wheel_y; break;
    case UW_EV_KEY_DOWN: if (G.acc_nkeys < 64) G.acc_keys[G.acc_nkeys++] = e->key; break;
    case UW_EV_CHAR: if (G.acc_nchars < 128) G.acc_chars[G.acc_nchars++] = e->codepoint; break;
    case UW_EV_FOCUS:
        if (!e->focused) { G.down[0] = G.down[1] = G.down[2] = false; }
        break;
    default: break;
    }
}

const UiMouse *ui_mouse(void) { return &G.m; }
int ui_mods(void) { return G.mods; }
void ui_test_set_mods(int mods) { G.test_mods = mods; }   /* --editor-shot event scripts */
f64 ui_time(void) { return G.now; }
f32 ui_dt(void) { return G.dt; }

bool ui_key_pressed(int vk) {
    for (int i = 0; i < G.nkeys; i++) if (G.keys[i] == vk && !G.key_used[i]) return true;
    return false;
}
void ui_consume_key(int vk) {
    for (int i = 0; i < G.nkeys; i++) if (G.keys[i] == vk) G.key_used[i] = true;
}
bool ui_key_down(int vk) { return uw_key_down(vk); }
void ui_consume_wheel(void) { G.m.wheel_x = G.m.wheel_y = 0; G.wheel_used = true; }

/* chars for text input */
int ui__take_chars(u32 *out, int max) {
    int n = UW_MIN(max, G.nchars);
    memcpy(out, G.chars, sizeof(u32) * (size_t)n);
    G.nchars = 0;
    return n;
}
u32 ui__focus(void) { return G.focus; }
void ui__set_focus(u32 id) { G.focus = id; G.redraw = true; }
UwWindow *ui__window(void) { return G.win; }
u64 ui__frame(void) { return G.frame; }

void ui_begin(UwWindow *win, int w, int h, f32 scale, f64 now) {
    G.win = win;
    G.w = w;
    G.h = h;
    if (scale != G.scale) Clay_ResetMeasureTextCache();
    G.scale = scale;
    G.prev = G.now ? G.now : now - 1.0 / 60.0;
    G.now = now;
    G.dt = (f32)UW_CLAMP(now - G.prev, 0.0, 0.1);
    G.frame++;
    G.sused = 0;
    G.redraw = false;
    G.cursor = 0;
    G.tip_text = NULL;
    G.ninter = 0;

    G.m.dx = G.mx - G.last_mx;
    G.m.dy = G.my - G.last_my;
    G.last_mx = G.mx;
    G.last_my = G.my;
    G.m.x = G.mx;
    G.m.y = G.my;
    for (int b = 0; b < 3; b++) {
        G.m.pressed[b] = G.acc_pressed[b];
        G.m.released[b] = G.acc_released[b];
        G.m.down[b] = G.down[b];
        G.acc_pressed[b] = G.acc_released[b] = false;
    }
    G.m.clicks = G.acc_clicks;
    G.m.wheel_x = G.acc_wx;
    G.m.wheel_y = G.acc_wy;
    G.acc_wx = G.acc_wy = 0;
    G.mods = (uw_key_down(VK_SHIFT) ? UW_MOD_SHIFT : 0) | (uw_key_down(VK_CONTROL) ? UW_MOD_CTRL : 0) |
             (uw_key_down(VK_MENU) ? UW_MOD_ALT : 0);
    G.mods |= G.test_mods;
    G.m.mods = G.mods;
    G.nkeys = G.acc_nkeys;
    memcpy(G.keys, G.acc_keys, sizeof(int) * (size_t)G.nkeys);
    memset(G.key_used, 0, sizeof G.key_used);
    G.acc_nkeys = 0;
    G.nchars = G.acc_nchars;
    memcpy(G.chars, G.acc_chars, sizeof(u32) * (size_t)G.nchars);
    G.acc_nchars = 0;
    G.wheel_used = false;
    G.hot = G.hot_next;
    G.hot_next = 0;
    if (G.m.pressed[0] && G.focus) {
        /* clicking anywhere else removes keyboard focus (text fields re-take it if clicked) */
        G.focus = 0;
    }

    Clay_SetLayoutDimensions((Clay_Dimensions){ (f32)w, (f32)h });
    Clay_SetPointerState((Clay_Vector2){ G.mx, G.my }, G.down[0]);
    f32 wheel = (G.mods & UW_MOD_CTRL) ? 0 : G.m.wheel_y;
    Clay_UpdateScrollContainers(false, (Clay_Vector2){ G.m.wheel_x * ui_dp(60), wheel * ui_dp(60) }, G.dt);
    Clay_BeginLayout();
}

/* compare with the clock, not the last frame's time: an idle window must wake up for a scheduled redraw */
bool ui_needs_redraw(void) { return G.redraw || (G.redraw_at > 0 && uw_time_now() >= G.redraw_at); }
void ui_request_redraw(void) { G.redraw = true; }
void ui_request_redraw_at(f64 t) { if (G.redraw_at <= 0 || t < G.redraw_at) G.redraw_at = t; }
bool ui_want_keyboard(void) { return G.focus != 0; }
bool ui_has_focus(const char *id) { return G.focus != 0 && G.focus == ui_id(id).id; }
bool ui_mouse_captured(void) { return G.active != 0; }
void ui_set_active(u32 id) { G.active = id; }
u32 ui_active_id(void) { return G.active; }
void ui_set_cursor(int c) { G.cursor = c; }

UwRect ui_rect_of(Clay_ElementId id) {
    Clay_ElementData d = Clay_GetElementData(id);
    if (!d.found) return (UwRect){ 0, 0, 0, 0 };
    return (UwRect){ d.boundingBox.x, d.boundingBox.y, d.boundingBox.width, d.boundingBox.height };
}

bool ui_is_hovered(Clay_ElementId id) { return G.hot == id.id && (!G.active || G.active == id.id); }

UiState ui_interact(Clay_ElementId id, bool enabled) {
    UiState s;
    memset(&s, 0, sizeof s);
    s.rect = ui_rect_of(id);
    /* anything interactive inside the title bar must not act as a drag caption */
    if (G.titlebar.h > 0 && s.rect.w > 0 && s.rect.y < G.titlebar.y + G.titlebar.h && G.ninter < 64) G.inter[G.ninter++] = s.rect;
    bool over = enabled && Clay_PointerOver(id);
    if (over) G.hot_next = id.id;
    s.hovered = enabled && G.hot == id.id && (!G.active || G.active == id.id);
    /* a row stays "hovered" while the pointer is on one of its own buttons: otherwise controls that only show on
       hover vanish the moment the pointer reaches them, come back, vanish ... (flicker, impossible to click) */
    s.within = s.hovered;
    if (!s.within && over && G.hot && s.rect.w > 0) {
        Clay_ElementData hd = Clay_GetElementData((Clay_ElementId){ .id = G.hot });
        Clay_BoundingBox hb = hd.boundingBox;
        bool inside = hd.found && hb.x >= s.rect.x - 1 && hb.y >= s.rect.y - 1 && hb.x + hb.width <= s.rect.x + s.rect.w + 1 &&
                      hb.y + hb.height <= s.rect.y + s.rect.h + 1;
        /* not through an open menu that happens to lie over the row */
        bool in_popup = G.popup[0] && uw_rect_contains(G.popup_rect_last, hb.x + hb.width * 0.5f, hb.y + hb.height * 0.5f) &&
                        !uw_rect_contains(G.popup_rect_last, s.rect.x + 1, s.rect.y + 1);
        s.within = inside && !in_popup && (!G.active || G.active == G.hot);
    }
    if (s.hovered && G.m.pressed[0]) {
        G.active = id.id;
        s.pressed = true;
        if (G.m.clicks >= 2) s.double_clicked = true;
    }
    s.active = G.active == id.id;
    if (s.active && G.m.released[0]) {
        if (over) s.clicked = true;
    }
    if (s.hovered && G.m.pressed[1]) s.right_clicked = true;
    s.hover_t = ui_anim(id.id, 0, (s.within || s.active) ? 1.0f : 0.0f, 22.0f);
    s.press_t = ui_anim(id.id, 1, s.active ? 1.0f : 0.0f, 30.0f);
    return s;
}

void ui_tooltip_for_ex(Clay_ElementId id, const char *text, f32 delay) {
    if (!text || !text[0]) return;
    bool hovered = G.hot == id.id && !G.active && !G.m.down[0];
    /* an open menu is not covered by the tooltip of whatever lies under the pointer outside it */
    if (G.popup[0] && !uw_rect_contains(G.popup_rect_last, G.m.x, G.m.y)) hovered = false;
    if (!hovered) {
        if (G.tip_id == id.id) G.tip_id = 0;
        return;
    }
    if (G.tip_id != id.id) {
        G.tip_id = id.id;
        G.tip_t0 = G.now;
        ui_request_redraw_at(G.now + delay);
        if (delay > 0.001f) return;
    }
    if (G.now - G.tip_t0 >= delay) {
        G.tip_text = ui_str(text).chars;
        G.tip_anchor = ui_rect_of(id);
    } else {
        ui_request_redraw_at(G.tip_t0 + delay);
    }
}
void ui_tooltip_for(Clay_ElementId id, const char *text) { ui_tooltip_for_ex(id, text, 0.5f); }

void ui_help(const char *id, const char *text) {
    if (!text || !text[0]) return;
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(18)), CLAY_SIZING_FIXED(ui_dp(18)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(ui_alpha(g_theme.accent, 0.16f * s.hover_t)), .cornerRadius = UI_RADIUS_ALL(9) }) {
        ui_icon(ICON_CIRCLE_HELP, 13, ui_mix(g_theme.text3, g_theme.accent, s.hover_t));
    }
    ui_tooltip_for_ex(eid, text, 0.12f);
}

/* ---- scrollbar ------------------------------------------------------------------------------------ */
static CustomItem *new_custom(UiCustomFn fn, UiGpuFn gpu, void *user);
typedef struct SbData { f32 y, h, a; } SbData;
static void sb_draw(UwRect r, void *u) {
    SbData *d = (SbData *)u;
    f32 w = ui_dp(3.0f + 3.0f * d->a);
    UwRect t = { r.x + r.w - w - ui_dp(2), r.y + d->y, w, d->h };
    uidraw_rect(t, ui_alpha(g_theme.text3, 0.35f + 0.45f * d->a), ui_radius(w * 0.5f));
}

bool ui_scrollbar(Clay_ElementId scroll_id) {
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(scroll_id);
    if (!sd.found || !sd.scrollPosition) return false;
    f32 view = sd.scrollContainerDimensions.height, content = sd.contentDimensions.height;
    if (view < ui_dp(40) || content <= view + 1) return false;
    UwRect r = ui_rect_of(scroll_id);
    Clay_ElementId bid = ui_id(ui_fmt("##sb%u", scroll_id.id));
    UiState s = ui_interact(bid, true);
    f32 pad = ui_dp(3), track = view - pad * 2, maxs = content - view;
    f32 thumb = UW_CLAMP(track * view / content, ui_dp(28), track);
    f32 pos = UW_CLAMP(-sd.scrollPosition->y / maxs, 0.0f, 1.0f);
    f32 ty = pad + (track - thumb) * pos;
    static u32 drag_id;
    static f32 drag_off;
    if (s.pressed) {
        f32 my = G.m.y - r.y;
        drag_id = bid.id;
        drag_off = (my >= ty && my <= ty + thumb) ? my - ty : thumb * 0.5f;     /* on the track: the thumb jumps there */
    }
    if (s.active && drag_id == bid.id && track > thumb) {
        pos = UW_CLAMP((G.m.y - r.y - pad - drag_off) / (track - thumb), 0.0f, 1.0f);
        sd.scrollPosition->y = -pos * maxs;
        ty = pad + (track - thumb) * pos;
        G.redraw = true;
    }
    SbData *d = (SbData *)arena_struct(sizeof(SbData));
    d->y = ty;
    d->h = thumb;
    d->a = UW_MAX(s.hover_t, s.active ? 1.0f : 0.0f);
    CLAY({ .id = bid, .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = scroll_id.id, .zIndex = 20,
                                    .attachPoints = { CLAY_ATTACH_POINT_RIGHT_TOP, CLAY_ATTACH_POINT_RIGHT_TOP } },
           .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(12)), CLAY_SIZING_FIXED(view) } },
           .custom = { .customData = new_custom(sb_draw, NULL, d) } }) {}
    return s.active;
}

/* ---- title bar ---------------------------------------------------------------------------------- */
void ui_titlebar_set(UwRect bar) { G.titlebar = bar; }
void ui_titlebar_interactive(Clay_ElementId id) {
    if (G.ninter < 64) G.inter[G.ninter++] = ui_rect_of(id);
}
void ui_titlebar_buttons(Clay_ElementId mn, Clay_ElementId mx, Clay_ElementId cl) {
    G.bmin = ui_rect_of(mn);
    G.bmax = ui_rect_of(mx);
    G.bclose = ui_rect_of(cl);
}
UwHit ui_titlebar_hit(f32 x, f32 y) {
    if (uw_rect_contains(G.bclose, x, y)) return UW_HIT_CLOSE;
    if (uw_rect_contains(G.bmax, x, y)) return UW_HIT_MAXIMIZE;
    if (uw_rect_contains(G.bmin, x, y)) return UW_HIT_MINIMIZE;
    if (!uw_rect_contains(G.titlebar, x, y)) return UW_HIT_CLIENT;
    for (int i = 0; i < G.ninter_last; i++) if (uw_rect_contains(G.inter_last[i], x, y)) return UW_HIT_CLIENT;
    return UW_HIT_CAPTION;
}

/* ---- elements ------------------------------------------------------------------------------- */
void ui_text_ex(const char *s, int style, f32 size_dp, UwColor c, Clay_TextAlignment align, Clay_TextElementConfigWrapMode wrap) {
    CLAY_TEXT(ui_str(s), CLAY_TEXT_CONFIG({ .fontId = (uint16_t)style, .fontSize = (uint16_t)ui_dp(size_dp),
                                            .textColor = ui_col(c), .wrapMode = wrap, .textAlignment = align }));
}
void ui_text(const char *s, int style, f32 size_dp, UwColor c) { ui_text_ex(s, style, size_dp, c, CLAY_TEXT_ALIGN_LEFT, CLAY_TEXT_WRAP_NONE); }
void ui_icon(const char *icon, f32 size_dp, UwColor c) {
    CLAY_TEXT(ui_str(icon), CLAY_TEXT_CONFIG({ .fontId = FONT_ICON, .fontSize = (uint16_t)ui_dp(size_dp), .textColor = ui_col(c),
                                               .wrapMode = CLAY_TEXT_WRAP_NONE, .lineHeight = (uint16_t)ui_dp(size_dp) }));
}

void ui_spacer(void) { CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {} }
void ui_spacer_px(f32 dp) { CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(dp)), CLAY_SIZING_FIXED(ui_dp(dp)) } } }) {} }
void ui_separator(bool vertical) {
    if (vertical) CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(1), CLAY_SIZING_GROW(0) } }, .backgroundColor = ui_col(g_theme.border) }) {}
    else CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1) } }, .backgroundColor = ui_col(g_theme.border) }) {}
}

static CustomItem *new_custom(UiCustomFn fn, UiGpuFn gpu, void *user) {
    CustomItem *c = (CustomItem *)arena_struct(sizeof(CustomItem));
    c->fn = fn;
    c->gpu = gpu;
    c->user = user;
    return c;
}

void ui_custom(Clay_ElementId id, Clay_Sizing sizing, UiCustomFn fn, void *user) {
    CLAY({ .id = id, .layout = { .sizing = sizing }, .custom = { .customData = new_custom(fn, NULL, user) } }) {}
}

void ui_custom_gpu(Clay_ElementId id, Clay_Sizing sizing, UiGpuFn fn, void *user) {
    CLAY({ .id = id, .layout = { .sizing = sizing }, .custom = { .customData = new_custom(NULL, fn, user) } }) {}
}

typedef struct CoverData { ID3D11ShaderResourceView *srv; int w, h; f32 radius; } CoverData;
static void cover_draw(UwRect r, void *u) {
    CoverData *d = (CoverData *)u;
    f32 ia = (f32)d->w / UW_MAX((f32)d->h, 1.0f), ba = r.w / UW_MAX(r.h, 1.0f);
    f32 u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    if (ia > ba) { f32 k = ba / ia; u0 = 0.5f - k * 0.5f; u1 = 0.5f + k * 0.5f; }
    else { f32 k = ia / ba; v0 = 0.5f - k * 0.5f; v1 = 0.5f + k * 0.5f; }
    uidraw_image(r, d->srv, u0, v0, u1, v1, 1.0f, ui_radius(d->radius));
}
void ui_image_cover(Clay_ElementId id, ID3D11ShaderResourceView *srv, int tw, int th, Clay_Sizing sizing, f32 radius_dp) {
    CoverData *d = (CoverData *)arena_struct(sizeof(CoverData));
    d->srv = srv;
    d->w = tw;
    d->h = th;
    d->radius = ui_dp(radius_dp);
    CLAY({ .id = id, .layout = { .sizing = sizing }, .custom = { .customData = new_custom(cover_draw, NULL, d) } }) {}
}

/* Paragraph: wrapped with our CJK-aware breaker; height from last frame's width. */
typedef struct ParaData { const char *s; int len; int style, px; UwColor c; f32 lh; } ParaData;
static void para_draw(UwRect r, void *u) {
    ParaData *p = (ParaData *)u;
    int starts[256], lens[256];
    int n = font_wrap(p->style, p->px, p->s, p->len, r.w, 0, starts, lens, 256);
    f32 asc = font_ascent(p->style, p->px);
    for (int i = 0; i < n && i < 256; i++) {
        f32 y = r.y + i * p->lh;
        uidraw_text(r.x, y + (p->lh - font_line_height(p->style, p->px)) * 0.5f + asc, p->style, p->px, p->s + starts[i], lens[i], p->c, 0);
    }
}
void ui_paragraph(const char *id, const char *s, int style, f32 size_dp, UwColor c, f32 line_spacing) {
    Clay_ElementId eid = ui_id(id);
    UwRect prev = ui_rect_of(eid);
    ParaData *p = (ParaData *)arena_struct(sizeof(ParaData));
    Clay_String cs = ui_str(s);
    p->s = cs.chars;
    p->len = cs.length;
    p->style = style;
    p->px = (int)ui_dp(size_dp);
    p->c = c;
    p->lh = ceilf(font_line_height(style, p->px) * line_spacing);
    f32 w = prev.w > 0 ? prev.w : ui_dp(300);
    int starts[256], lens[256];
    int n = font_wrap(style, p->px, p->s, p->len, w, 0, starts, lens, 256);
    f32 h = p->lh * (f32)UW_MAX(n, 1);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h) } },
           .custom = { .customData = new_custom(para_draw, NULL, p) } }) {}
}

/* ---- popups -------------------------------------------------------------------------------------- */
void ui_popup_open(const char *id) {
    snprintf(G.popup, sizeof G.popup, "%s", id);
    G.popup_at_point = false;
    G.popup_frame = G.frame;
    G.redraw = true;
}
void ui_popup_open_at(const char *id, f32 x, f32 y) {
    ui_popup_open(id);
    G.popup_at_point = true;
    G.popup_x = x;
    G.popup_y = y;
}
void ui_popup_close(void) { G.popup[0] = 0; G.redraw = true; }
bool ui_popup_is_open(const char *id) { return G.popup[0] && strcmp(G.popup, id) == 0; }

bool ui_popup_begin(const char *id, Clay_ElementId anchor, f32 width_dp) {
    if (!ui_popup_is_open(id)) return false;
    Clay_ElementId pid = ui_id(ui_fmt("%s##popup", id));
    UwRect pr = ui_rect_of(pid);
    G.popup_rect_last = pr;
    UwRect ar = G.popup_at_point ? (UwRect){ 0, 0, 0, 0 } : ui_rect_of(anchor);
    if (G.frame > G.popup_frame + 1) {
        bool outside = !uw_rect_contains(pr, G.m.x, G.m.y) && !uw_rect_contains(ar, G.m.x, G.m.y);
        if ((G.m.pressed[0] || G.m.pressed[1]) && outside) { ui_popup_close(); return false; }
        if (ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); ui_popup_close(); return false; }
    }
    Clay_FloatingElementConfig fl;
    memset(&fl, 0, sizeof fl);
    fl.zIndex = 200;
    bool unmeasured = pr.w <= 0 || pr.h <= 0;       /* first frame: size unknown, so it cannot be placed yet */
    if (unmeasured) G.redraw = true;
    if (G.popup_at_point) {
        f32 x = G.popup_x, y = G.popup_y;
        if (pr.w > 0 && x + pr.w > G.w - 4) x = G.w - 4 - pr.w;
        if (pr.h > 0 && y + pr.h > G.h - 4) y = UW_MAX(4, G.h - 4 - pr.h);
        fl.attachTo = CLAY_ATTACH_TO_ROOT;
        fl.offset = (Clay_Vector2){ x, y };
    } else {
        fl.attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID;
        fl.parentId = anchor.id;
        fl.attachPoints = (Clay_FloatingAttachPoints){ CLAY_ATTACH_POINT_LEFT_TOP, CLAY_ATTACH_POINT_LEFT_BOTTOM };
        fl.offset = (Clay_Vector2){ 0, ui_dp(4) };
        if (pr.h > 0 && ar.y + ar.h + pr.h + ui_dp(8) > G.h) {
            fl.attachPoints = (Clay_FloatingAttachPoints){ CLAY_ATTACH_POINT_LEFT_BOTTOM, CLAY_ATTACH_POINT_LEFT_TOP };
            fl.offset = (Clay_Vector2){ 0, -ui_dp(4) };
        }
        if (pr.w > 0 && ar.x + pr.w > G.w - 4) fl.offset.x = (G.w - 4) - (ar.x + pr.w);
    }
    /* laid out off screen once to learn its size: a popup near the window edge would otherwise show in the wrong
       place for one frame and then jump (seen as a flash) */
    if (unmeasured) { fl.attachTo = CLAY_ATTACH_TO_ROOT; fl.parentId = 0; fl.offset = (Clay_Vector2){ -20000, -20000 }; }
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.id = pid;
    d.floating = fl;
    /* width_dp is the least width: a longer item widens the popup instead of running over its edge */
    d.layout.sizing.width = CLAY_SIZING_FIT(ui_dp(width_dp > 0 ? width_dp : 160), UW_MAX(ui_dp(160), (f32)G.w - 8));
    d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    d.layout.padding = UI_PAD_ALL(5);
    d.layout.childGap = (uint16_t)ui_dp(1);
    d.backgroundColor = ui_col(g_theme.panel2);
    d.cornerRadius = UI_RADIUS_ALL(9);
    d.border = (Clay_BorderElementConfig){ ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } };
    d.userData = (void *)UI_SHADOW_LG;
    Clay__ConfigureOpenElement(d);
    return true;
}
void ui_popup_end(void) { Clay__CloseElement(); }

bool ui_menu_item(const char *id, const char *icon, const char *label, const char *shortcut, bool enabled) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, enabled);
    UwColor bg = ui_alpha(g_theme.accent, s.hover_t * 0.9f);
    UwColor fg = enabled ? ui_mix(g_theme.text, g_theme.accent_text, s.hover_t) : g_theme.text3;
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(30)) }, .padding = UI_PAD(10, 10, 0, 0),
                                  .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(6) }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(16)), CLAY_SIZING_FIT(0) } } }) {
            if (icon) ui_icon(icon, 15, enabled ? ui_mix(g_theme.text2, g_theme.accent_text, s.hover_t) : g_theme.text3);
        }
        ui_text(label, FONT_REGULAR, UI_FS_BODY, fg);
        ui_spacer();
        if (shortcut) ui_text(shortcut, FONT_REGULAR, UI_FS_SMALL, ui_mix(g_theme.text3, g_theme.accent_text, s.hover_t * 0.8f));
    }
    if (s.clicked && enabled) { ui_popup_close(); return true; }
    return false;
}

void ui_menu_separator(void) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(9)) }, .padding = UI_PAD(6, 6, 4, 4) } }) {
        ui_separator(false);
    }
}

/* ---- modals ------------------------------------------------------------------------------------------ */
void ui_modal_open(const char *id) { snprintf(G.modal, sizeof G.modal, "%s", id); G.redraw = true; }
void ui_modal_close(void) { G.modal[0] = 0; G.redraw = true; }
bool ui_modal_is_open(const char *id) { return G.modal[0] && strcmp(G.modal, id) == 0; }

bool ui_modal_begin(const char *id, const char *title, f32 width_dp) {
    if (!ui_modal_is_open(id)) return false;
    if (ui_key_pressed(VK_ESCAPE) && !G.popup[0]) { ui_consume_key(VK_ESCAPE); ui_modal_close(); return false; }
    Clay_ElementId bid = ui_id(ui_fmt("%s##backdrop", id));
    f32 appear = ui_anim(bid.id, 2, 1.0f, 20.0f);
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.id = bid;
    d.floating.attachTo = CLAY_ATTACH_TO_ROOT;
    d.floating.zIndex = 150;
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_FIXED((f32)G.w), CLAY_SIZING_FIXED((f32)G.h) };
    d.layout.childAlignment = (Clay_ChildAlignment){ CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER };
    d.backgroundColor = ui_cola(g_theme.overlay, appear);
    Clay__ConfigureOpenElement(d);
    Clay_ElementId did = ui_id(ui_fmt("%s##dialog", id));
    Clay__OpenElement();
    memset(&d, 0, sizeof d);
    d.id = did;
    /* never larger than the window: narrow / short windows (1366x768 at 150 %) get a scrolling body instead */
    f32 margin = ui_dp(16);
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_FIXED(UW_MAX(ui_dp(280), UW_MIN(ui_dp(width_dp), (f32)G.w - 2 * margin))),
                                     CLAY_SIZING_FIT(0, UW_MAX(ui_dp(200), (f32)G.h - 2 * margin)) };
    d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    d.layout.padding = UI_PAD(22, 22, 18, 20);
    d.layout.childGap = (uint16_t)ui_dp(14);
    d.backgroundColor = ui_col(g_theme.panel);
    d.cornerRadius = UI_RADIUS_ALL(14);
    d.border = (Clay_BorderElementConfig){ ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } };
    d.userData = (void *)UI_SHADOW_LG;
    Clay__ConfigureOpenElement(d);
    /* header */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text(title, FONT_SEMIBOLD, UI_FS_H2, g_theme.text);
        ui_spacer();
        if (ui_icon_button_sized(ui_fmt("%s##close", id), ICON_X, NULL, false, 28, 16)) ui_modal_close();
    }
    /* body (same open -> scroll offset -> configure order as the CLAY() macro) */
    Clay__OpenElement();
    memset(&d, 0, sizeof d);
    d.id = ui_id(ui_fmt("%s##body", id));
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
    d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    d.layout.childGap = (uint16_t)ui_dp(14);
    d.clip.vertical = true;
    d.clip.childOffset = Clay_GetScrollOffset();
    Clay__ConfigureOpenElement(d);
    return true;
}

static bool s_modal_footer;

void ui_modal_footer(void) {
    if (s_modal_footer) return;
    Clay__CloseElement();   /* body */
    s_modal_footer = true;
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
    d.layout.childGap = (uint16_t)ui_dp(8);
    d.layout.childAlignment = (Clay_ChildAlignment){ CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER };
    d.layout.padding = UI_PAD(0, 0, 2, 0);
    Clay__ConfigureOpenElement(d);
}

void ui_modal_end(void) {
    s_modal_footer = false;
    Clay__CloseElement();   /* body or footer */
    Clay__CloseElement();   /* dialog   */
    Clay__CloseElement();   /* backdrop */
}

f32 ui_modal_fit_h(f32 want_px, f32 reserved_px) {
    /* window - outer margins - dialog padding - title bar - gap */
    f32 avail = (f32)G.h - 2 * ui_dp(16) - ui_dp(18 + 20) - ui_dp(28) - ui_dp(14) - reserved_px;
    return UW_MAX(ui_dp(160), UW_MIN(want_px, avail));
}

/* ---- toasts ------------------------------------------------------------------------------------------- */
void ui_toast(UiToastKind kind, const char *fmt, ...) {
    if (G.ntoasts == (int)UW_ARRAY_COUNT(G.toasts)) {
        memmove(G.toasts, G.toasts + 1, sizeof(Toast) * (UW_ARRAY_COUNT(G.toasts) - 1));
        G.ntoasts--;
    }
    Toast *t = &G.toasts[G.ntoasts++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->msg, sizeof t->msg, fmt, ap);
    va_end(ap);
    t->kind = kind;
    t->t0 = G.now;
    G.redraw = true;
}

void ui_draw_toasts(void) {
    int w = 0;
    for (int i = 0; i < G.ntoasts; i++) if (G.now - G.toasts[i].t0 < 4.0) G.toasts[w++] = G.toasts[i];
    G.ntoasts = w;
    if (!w) return;
    G.redraw = true;
    CLAY({ .id = CLAY_ID("toasts"), .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 300,
                                                   .attachPoints = { CLAY_ATTACH_POINT_CENTER_BOTTOM, CLAY_ATTACH_POINT_CENTER_BOTTOM },
                                                   .offset = { 0, -ui_dp(56) }, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
           .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
        for (int i = 0; i < G.ntoasts; i++) {
            Toast *t = &G.toasts[i];
            f32 age = (f32)(G.now - t->t0);
            f32 a = UW_MIN(age / 0.18f, 1.0f) * UW_MIN((4.0f - age) / 0.4f, 1.0f);
            a = uw_saturate(a);
            static const char *icons[] = { ICON_INFO, ICON_CIRCLE_CHECK, ICON_TRIANGLE_ALERT, ICON_CIRCLE_X };
            UwColor ic = t->kind == UI_TOAST_SUCCESS ? g_theme.success : t->kind == UI_TOAST_WARNING ? g_theme.warning
                       : t->kind == UI_TOAST_ERROR ? g_theme.danger : g_theme.accent;
            CLAY({ .layout = { .padding = UI_PAD(14, 16, 10, 10), .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_cola(g_theme.panel2, a), .cornerRadius = UI_RADIUS_ALL(10),
                   .border = { ui_cola(g_theme.border_strong, a), { 1, 1, 1, 1, 0 } }, .userData = (void *)UI_SHADOW_MD }) {
                ui_icon(icons[t->kind], 16, ui_alpha(ic, a));
                ui_text(t->msg, FONT_MEDIUM, UI_FS_BODY, ui_alpha(g_theme.text, a));
            }
        }
    }
}

/* ---- render ------------------------------------------------------------------------------------------- */
static UwColor from_clay(Clay_Color c) { return uw_rgba(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f); }
static UiRadius rad_from(Clay_CornerRadius r) { return (UiRadius){ r.topLeft, r.topRight, r.bottomRight, r.bottomLeft }; }

static void draw_shadow_for(const void *ud, UwRect r, f32 radius) {
    if (ud == UI_SHADOW_SM) uidraw_shadow(r, ui_alpha(g_theme.shadow, 0.6f), radius, ui_dp(3), 0, 0, ui_dp(1));
    else if (ud == UI_SHADOW_MD) uidraw_shadow(r, g_theme.shadow, radius, ui_dp(8), 0, 0, ui_dp(4));
    else if (ud == UI_SHADOW_LG) uidraw_shadow(r, g_theme.shadow, radius, ui_dp(18), ui_dp(2), 0, ui_dp(10));
}

static void draw_tooltip(void) {
    if (!G.tip_text) return;
    int px = (int)ui_dp(UI_FS_SMALL + 0.5f);
    /* lines: "\n" breaks, long lines wrap at 340 dp */
    enum { MAXL = 40 };
    const char *ls[MAXL];
    int ll[MAXL], nl = 0;
    f32 maxw = UW_MIN(ui_dp(340), (f32)G.w - ui_dp(40)), tw = 0;
    for (const char *p = G.tip_text; *p && nl < MAXL;) {
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        int starts[MAXL], lens[MAXL];
        int n = len ? font_wrap(FONT_MEDIUM, px, p, len, maxw, 0, starts, lens, MAXL) : 0;
        if (!len) { ls[nl] = p; ll[nl++] = 0; }
        for (int i = 0; i < n && i < MAXL && nl < MAXL; i++) {
            ls[nl] = p + starts[i];
            ll[nl] = lens[i];
            tw = UW_MAX(tw, font_measure(FONT_MEDIUM, px, ls[nl], ll[nl], 0));
            nl++;
        }
        p += len;
        if (*p == '\n') p++;
    }
    if (!nl) return;
    f32 lh = ceilf(font_line_height(FONT_MEDIUM, px) * 1.3f);
    f32 pw = tw + ui_dp(20), ph = nl == 1 ? ui_dp(26) : lh * nl + ui_dp(14);
    f32 x = G.tip_anchor.x + (G.tip_anchor.w - pw) * 0.5f;
    f32 y = G.tip_anchor.y + G.tip_anchor.h + ui_dp(6);
    if (y + ph > G.h - 4) y = G.tip_anchor.y - ph - ui_dp(6);
    x = UW_CLAMP(x, 4.0f, UW_MAX(4.0f, (f32)G.w - pw - 4.0f));
    y = UW_MAX(y, 4.0f);
    UwRect r = { roundf(x), roundf(y), roundf(pw), roundf(ph) };
    UwColor bg = g_theme.dark ? uw_hex(0xF2F4F7, 1) : uw_hex(0x1B1E24, 1);
    UwColor fg = g_theme.dark ? uw_hex(0x15181D, 1) : uw_hex(0xF2F4F7, 1);
    uidraw_shadow(r, g_theme.shadow, ui_dp(6), ui_dp(6), 0, 0, ui_dp(2));
    uidraw_rect(r, bg, ui_radius(ui_dp(6)));
    if (nl == 1) { uidraw_text_box(r, FONT_MEDIUM, px, ls[0], ll[0], fg, 1); return; }
    f32 asc = font_ascent(FONT_MEDIUM, px);
    for (int i = 0; i < nl; i++) {
        f32 ly = r.y + ui_dp(7) + i * lh;
        uidraw_text(r.x + ui_dp(10), ly + (lh - font_line_height(FONT_MEDIUM, px)) * 0.5f + asc, FONT_MEDIUM, px, ls[i], ll[i], fg, 0);
    }
}

static void layout_debug_walk(Clay_LayoutElement *e, f32 limit, int depth, const char *named) {
    Clay_Context *ctx = Clay_GetCurrentContext();
    Clay_LayoutElementHashMapItem *hm = Clay__GetHashMapItem(e->id);
    char nm[96];
    snprintf(nm, sizeof nm, "%s", named);
    if (hm && hm->elementId.stringId.length) snprintf(nm, sizeof nm, "%.*s", (int)hm->elementId.stringId.length, hm->elementId.stringId.chars);
    bool text = Clay__ElementHasConfig(e, CLAY__ELEMENT_CONFIG_TYPE_TEXT);
    static int yaxis = -1;
    if (yaxis < 0) yaxis = getenv("UW_LAYOUT_DEBUG_Y") != NULL;
    if (yaxis) {   /* UW_LAYOUT_DEBUG_Y=1: the same walk for minimum heights */
        if (e->minDimensions.height > limit)
            UW_LOGI("layout: min height %.0f (h %.0f) > %.0f  depth %d  [%s] %s pad %d+%d gap %d kids %d %.*s", e->minDimensions.height, e->dimensions.height, limit, depth, nm,
                    e->layoutConfig->layoutDirection == CLAY_LEFT_TO_RIGHT ? "row" : "col", e->layoutConfig->padding.top, e->layoutConfig->padding.bottom,
                    e->layoutConfig->childGap, text ? 0 : e->childrenOrTextContent.children.length,
                    text ? (int)UW_MIN(60, e->childrenOrTextContent.textElementData->text.length) : 0, text ? e->childrenOrTextContent.textElementData->text.chars : "");
    } else if (e->minDimensions.width > limit) {
        char kids[256] = "";
        if (!text)
            for (int i = 0, o = 0; i < e->childrenOrTextContent.children.length && i < 10 && o < 240; i++) {
                Clay_LayoutElement *c = Clay_LayoutElementArray_Get(&ctx->layoutElements, e->childrenOrTextContent.children.elements[i]);
                o += snprintf(kids + o, sizeof kids - o, " %.0f", c->minDimensions.width);
            }
        UW_LOGI("layout: min width %.0f > %.0f  depth %d  [%s] %s pad %d+%d gap %d kids:%s %.*s", e->minDimensions.width, limit, depth, nm,
                e->layoutConfig->layoutDirection == CLAY_LEFT_TO_RIGHT ? "row" : "col", e->layoutConfig->padding.left, e->layoutConfig->padding.right,
                e->layoutConfig->childGap, kids,
                text ? (int)UW_MIN(60, e->childrenOrTextContent.textElementData->text.length) : 0, text ? e->childrenOrTextContent.textElementData->text.chars : "");
    }
    if (text || depth > 40) return;
    for (int i = 0; i < e->childrenOrTextContent.children.length; i++)
        layout_debug_walk(Clay_LayoutElementArray_Get(&ctx->layoutElements, e->childrenOrTextContent.children.elements[i]), limit, depth + 1, nm);
}

static Clay_ElementId s_hl;
static f64 s_hl_start, s_hl_until;

void ui_highlight(Clay_ElementId id, f64 seconds) {
    s_hl = id;
    s_hl_start = G.now;
    s_hl_until = G.now + seconds;
    ui_request_redraw();
}

bool ui_element_visible(Clay_ElementId id) {
    Clay_ElementData ed = Clay_GetElementData(id);
    return ed.found && ed.boundingBox.width > 0 && ed.boundingBox.height > 0;
}

static void draw_highlight(void) {
    if (G.now >= s_hl_until) return;
    Clay_ElementData ed = Clay_GetElementData(s_hl);
    if (!ed.found) return;
    f32 t = (f32)(G.now - s_hl_start);
    f32 pulse = 0.5f + 0.5f * sinf(t * 6.0f);
    f32 fade = uw_saturate((f32)(s_hl_until - G.now) / 0.4f) * uw_saturate(t / 0.15f);
    f32 g = ui_dp(3) + ui_dp(3) * pulse;
    UwRect r = { ed.boundingBox.x - g, ed.boundingBox.y - g, ed.boundingBox.width + 2 * g, ed.boundingBox.height + 2 * g };
    UwColor fill = g_theme.accent, line = g_theme.accent;
    fill.a = 0.10f * fade;
    line.a = (0.55f + 0.45f * pulse) * fade;
    uidraw_rect(r, fill, ui_radius(ui_dp(8)));
    uidraw_border(r, line, ui_radius(ui_dp(8)), ui_dp(2.5f));
    ui_request_redraw();
}

void ui_end_and_render(ID3D11RenderTargetView *rtv) {
    ui_draw_toasts();
    Clay_RenderCommandArray cmds = Clay_EndLayout();
    /* UW_LAYOUT_DEBUG=<element id>: log the descendants whose minimum width is larger than that element - the rows
       that make a fixed-width panel overflow (in a clipped container every GROW sibling then stretches to them) */
    static const char *dbg = (const char *)-1;
    if (dbg == (const char *)-1) dbg = getenv("UW_LAYOUT_DEBUG");
    if (dbg && dbg[0]) {
        Clay_ElementId pid = Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(dbg), .chars = dbg });
        Clay_LayoutElementHashMapItem *hm = Clay__GetHashMapItem(pid.id);
        static int frames;
        if (hm && hm->layoutElement && ++frames >= 6) {   /* after a few frames: adaptive layouts use last frame's rects */
            const char *lim = getenv("UW_LAYOUT_DEBUG_LIMIT");
            layout_debug_walk(hm->layoutElement, lim ? (f32)atof(lim) : hm->boundingBox.width - 2, 0, dbg);
            dbg = NULL;   /* one frame is enough */
        }
    }
    G.rtv = rtv;
    uidraw_begin(G.w, G.h);
    for (int i = 0; i < cmds.length; i++) {
        Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&cmds, i);
        Clay_BoundingBox b = c->boundingBox;
        UwRect r = { b.x, b.y, b.width, b.height };
        switch (c->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
            Clay_RectangleRenderData *d = &c->renderData.rectangle;
            if (c->userData) draw_shadow_for(c->userData, r, d->cornerRadius.topLeft);
            uidraw_rect(r, from_clay(d->backgroundColor), rad_from(d->cornerRadius));
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_BORDER: {
            Clay_BorderRenderData *d = &c->renderData.border;
            Clay_BorderWidth w = d->width;
            UwColor col = from_clay(d->color);
            if (w.left == w.right && w.left == w.top && w.left == w.bottom && w.left > 0) {
                uidraw_border(r, col, rad_from(d->cornerRadius), (f32)w.left);
            } else {
                if (w.left) uidraw_rect((UwRect){ r.x, r.y, w.left, r.h }, col, ui_radius(0));
                if (w.right) uidraw_rect((UwRect){ r.x + r.w - w.right, r.y, w.right, r.h }, col, ui_radius(0));
                if (w.top) uidraw_rect((UwRect){ r.x, r.y, r.w, w.top }, col, ui_radius(0));
                if (w.bottom) uidraw_rect((UwRect){ r.x, r.y + r.h - w.bottom, r.w, w.bottom }, col, ui_radius(0));
            }
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_TEXT: {
            Clay_TextRenderData *d = &c->renderData.text;
            int style = d->fontId;
            int px = d->fontSize;
            f32 lh = font_line_height(style, px);
            f32 base = r.y + (r.h - lh) * 0.5f + font_ascent(style, px);
            if (style == FONT_ICON) base = r.y + r.h * 0.5f + px * 0.5f - px * 0.08f;
            uidraw_text(r.x, base, style, px, d->stringContents.chars, d->stringContents.length, from_clay(d->textColor), (f32)d->letterSpacing);
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
            Clay_ImageRenderData *d = &c->renderData.image;
            uidraw_image(r, (ID3D11ShaderResourceView *)d->imageData, 0, 0, 1, 1, 1.0f, rad_from(d->cornerRadius));
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: uidraw_push_scissor(r); break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END: uidraw_pop_scissor(); break;
        case CLAY_RENDER_COMMAND_TYPE_CUSTOM: {
            CustomItem *it = (CustomItem *)c->renderData.custom.customData;
            if (!it) break;
            if (it->gpu) {
                uidraw_flush(rtv);
                it->gpu(r, rtv, G.w, G.h, it->user);
            } else if (it->fn) {
                it->fn(r, it->user);
            }
            break;
        }
        default: break;
        }
    }
    draw_highlight();
    draw_tooltip();
    uidraw_flush(rtv);

    if (!G.m.down[0] && !G.m.pressed[0]) G.active = 0;
    memcpy(G.inter_last, G.inter, sizeof(UwRect) * (size_t)G.ninter);
    G.ninter_last = G.ninter;
    if (G.win) uw_window_set_cursor(G.win, G.cursor);
    if (G.redraw_at > 0 && G.now >= G.redraw_at) G.redraw_at = 0;
}
