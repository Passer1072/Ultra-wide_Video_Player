#include "ui_chrome.h"
#include "../gfx/image.h"

static GfxTexture g_icon;

bool ui_chrome_init(const char *assets_dir) {
    char *p = uw_path_join(assets_dir, "images\\app_icon.png");
    bool ok = gfx_texture_load(&g_icon, p);
    uw_free(p);
    return ok;
}

void ui_chrome_shutdown(void) { gfx_texture_release(&g_icon); }
ID3D11ShaderResourceView *ui_app_icon(void) { return g_icon.srv; }

static bool caption_button(const char *id, const char *icon, bool is_close, Clay_ElementId *out) {
    Clay_ElementId eid = ui_id(id);
    *out = eid;
    UiState s = ui_interact(eid, true);
    UwColor bg = is_close ? ui_alpha(uw_hex(0xE5484D, 1), s.hover_t) : ui_alpha(g_theme.panel3, s.hover_t);
    UwColor fg = is_close ? ui_mix(g_theme.text2, uw_hex(0xFFFFFF, 1), s.hover_t) : ui_mix(g_theme.text2, g_theme.text, s.hover_t);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(46)), CLAY_SIZING_GROW(0) },
                                  .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(bg) }) {
        ui_icon(icon, 15, fg);
    }
    return s.clicked;
}

void ui_titlebar(UwWindow *win, const char *subtitle, bool dirty, void (*toolbar)(void *), void *user) {
    Clay_ElementId bar = CLAY_ID("titlebar");
    ui_titlebar_set(ui_rect_of(bar));
    bool maxed = win && uw_window_is_maximized(win);
    Clay_ElementId bmin, bmax, bclose;
    CLAY({ .id = bar, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_TITLEBAR_H)) },
                                  .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(12, 0, 0, 0), .childGap = (uint16_t)ui_dp(10) },
           .backgroundColor = ui_col(g_theme.titlebar), .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        /* identity */
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(20)), CLAY_SIZING_FIXED(ui_dp(20)) } },
               .image = { .imageData = g_icon.srv }, .cornerRadius = UI_RADIUS_ALL(4) }) {}
        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_text("UltraWall", FONT_BOLD, UI_FS_TITLE, g_theme.text);
            ui_text("Studio", FONT_REGULAR, UI_FS_TITLE, g_theme.text2);
        }
        if (subtitle) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(ui_dp(16)) } }, .backgroundColor = ui_col(g_theme.border_strong) }) {}
            CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_text(subtitle, FONT_MEDIUM, UI_FS_BODY, g_theme.text2);
                if (dirty) CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(6)), CLAY_SIZING_FIXED(ui_dp(6)) } },
                                  .backgroundColor = ui_col(g_theme.warning), .cornerRadius = UI_RADIUS_ALL(3) }) {}
            }
        }
        CLAY({ .id = CLAY_ID("titlebar-toolbar"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) },
                                                              .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .childGap = (uint16_t)ui_dp(6),
                                                              .padding = UI_PAD(10, 10, 0, 0) } }) {
            if (toolbar) toolbar(user);
        }
        if (win) {
            if (caption_button("cap-min", ICON_MINUS, false, &bmin)) uw_window_minimize(win);
            if (caption_button("cap-max", maxed ? ICON_COPY : ICON_SQUARE, false, &bmax)) uw_window_toggle_maximize(win);
            if (caption_button("cap-close", ICON_X, true, &bclose)) uw_window_close(win);
            ui_titlebar_buttons(bmin, bmax, bclose);
        }
    }
}
