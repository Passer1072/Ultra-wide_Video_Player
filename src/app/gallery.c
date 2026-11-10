/* Widget gallery laid out like the editor - used to review the visual design (--ui-gallery / --ui-shot). */
#include "gallery.h"
#include "ui_host.h"
#include "../ui/ui_chrome.h"

typedef struct Gallery {
    int mode;           /* basic / pro */
    int tab;
    int fill;
    int fit;
    int font;
    f32 blur, bright, sat, vignette, zoom, split_l, split_r;
    bool loop, autoplay, mute, check;
    UwColor c1, c2;
    char title[128];
    char note[1024];
    int sel;
} Gallery;

static Gallery G;

static void toolbar(void *u) {
    UW_UNUSED(u);
    ui_icon_button("tb-undo", ICON_UNDO_2, "撤销 (Ctrl+Z)", false);
    ui_icon_button("tb-redo", ICON_REDO_2, "重做 (Ctrl+Y)", false);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), UI_FIT } } }) {
        static const char *modes[] = { "基础", "专业" };
        static const char *icons[] = { ICON_SPARKLES, ICON_SLIDERS_HORIZONTAL };
        ui_segmented("tb-mode", &G.mode, modes, icons, 2);
    }
    ui_spacer();
    if (ui_icon_button("tb-theme", g_theme.dark ? ICON_SUN : ICON_MOON, "切换深色 / 浅色主题", false)) ui_set_theme(!g_theme.dark);
    ui_icon_button("tb-ai", ICON_BOT, "AI 助手 (Ctrl+J)", true);
    ui_button("tb-save", ICON_SAVE, "保存", UI_BTN_SECONDARY);
    ui_button("tb-play", ICON_PLAY, "全屏播放", UI_BTN_PRIMARY);
}

static void list_item(int i, const char *icon, const char *name, const char *meta, UwColor tint) {
    Clay_ElementId id = ui_idi("g-item", i);
    UiState s = ui_interact(id, true);
    if (s.clicked) G.sel = i;
    bool sel = G.sel == i;
    UwColor bg = sel ? g_theme.accent_soft : ui_alpha(g_theme.panel3, s.hover_t * 0.7f);
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(54)) }, .padding = UI_PAD(8, 10, 0, 0),
                                 .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(bg), .cornerRadius = UI_RADIUS_ALL(8),
           .border = { ui_cola(g_theme.accent, sel ? 0.55f : 0), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(64)), CLAY_SIZING_FIXED(ui_dp(38)) },
                           .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ui_alpha(tint, 0.22f)), .cornerRadius = UI_RADIUS_ALL(6) }) {
            ui_icon(icon, 16, tint);
        }
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(3), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            ui_text(name, FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            ui_text(meta, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
    }
}

static void canvas_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    uidraw_rect(r, g_theme.canvas_bg, ui_radius(ui_dp(10)));
    f32 pad = ui_dp(16);
    f32 aw = r.w - pad * 2;
    f32 ah = aw * 1080.0f / 7680.0f;
    if (ah > r.h - pad * 2) { ah = r.h - pad * 2; aw = ah * 7680.0f / 1080.0f; }
    UwRect c = { r.x + (r.w - aw) * 0.5f, r.y + (r.h - ah) * 0.5f, aw, ah };
    f32 a = c.w * (G.split_l / 7680.0f), b = c.w * (G.split_r / 7680.0f);
    UwRect L = { c.x, c.y, a, c.h }, C = { c.x + a, c.y, b - a, c.h }, R = { c.x + b, c.y, c.w - b, c.h };
    uidraw_rect_grad4(L, uw_hex(0x1A1440, 1), uw_hex(0x261B5E, 1), uw_hex(0x0C0A20, 1), uw_hex(0x15103A, 1), ui_radius(0));
    uidraw_rect_grad4(R, uw_hex(0x2B1606, 1), uw_hex(0x40210A, 1), uw_hex(0x170B03, 1), uw_hex(0x2A1505, 1), ui_radius(0));
    uidraw_rect_grad4(C, uw_hex(0x0D2633, 1), uw_hex(0x103446, 1), uw_hex(0x08161E, 1), uw_hex(0x0C2532, 1), ui_radius(0));
    f32 vw = C.h * 16.0f / 9.0f;
    UwRect V = { C.x + (C.w - vw) * 0.5f, C.y, vw, C.h };
    uidraw_shadow(V, uw_rgba(0, 0, 0, 0.6f), 0, ui_dp(10), 0, 0, 0);
    uidraw_rect_grad4(V, uw_hex(0x2F7CFF, 1), uw_hex(0x22D3C5, 1), uw_hex(0x1A3D8F, 1), uw_hex(0x0F6E73, 1), ui_radius(0));
    int px = (int)ui_dp(11);
    uidraw_text_box((UwRect){ L.x, L.y + ui_dp(6), L.w, ui_dp(16) }, FONT_SEMIBOLD, px, "左墙", -1, ui_alpha(g_theme.wall_left, 0.95f), 1);
    uidraw_text_box((UwRect){ C.x, C.y + ui_dp(6), C.w, ui_dp(16) }, FONT_SEMIBOLD, px, "中墙", -1, uw_hex(0xFFFFFF, 0.9f), 1);
    uidraw_text_box((UwRect){ R.x, R.y + ui_dp(6), R.w, ui_dp(16) }, FONT_SEMIBOLD, px, "右墙", -1, ui_alpha(g_theme.wall_right, 0.95f), 1);
    for (int i = 0; i < 2; i++) {
        f32 x = i == 0 ? L.x + L.w : R.x;
        uidraw_rect((UwRect){ x - ui_dp(1), c.y - ui_dp(6), ui_dp(2), c.h + ui_dp(12) }, g_theme.accent, ui_radius(1));
        UwRect h = { x - ui_dp(5), c.y + c.h * 0.5f - ui_dp(12), ui_dp(10), ui_dp(24) };
        uidraw_shadow(h, uw_rgba(0, 0, 0, 0.4f), ui_dp(5), ui_dp(3), 0, 0, ui_dp(1));
        uidraw_rect(h, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(5)));
    }
    uidraw_border(c, ui_alpha(g_theme.border_strong, 0.8f), ui_radius(0), 1);
}

static void timeline_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    uidraw_rect(r, g_theme.panel, ui_radius(0));
    f32 x0 = r.x + ui_dp(90);
    int px = (int)ui_dp(10.5f);
    for (int i = 0; i <= 12; i++) {
        f32 x = x0 + (r.w - ui_dp(100)) * i / 12.0f;
        uidraw_rect((UwRect){ x, r.y, 1, ui_dp(i % 2 ? 4 : 8) }, g_theme.text3, ui_radius(0));
        if (i % 2 == 0) uidraw_text(x + ui_dp(3), r.y + ui_dp(12), FONT_REGULAR, px, ui_fmt("00:%02d", i * 5), 5, g_theme.text3, 0);
    }
    const char *tracks[] = { "中墙视频", "左墙", "右墙" };
    UwColor cols[] = { g_theme.wall_center, g_theme.wall_left, g_theme.wall_right };
    for (int t = 0; t < 3; t++) {
        f32 y = r.y + ui_dp(22) + t * ui_dp(30);
        uidraw_text_box((UwRect){ r.x + ui_dp(10), y, ui_dp(76), ui_dp(26) }, FONT_MEDIUM, (int)ui_dp(11.5f), tracks[t], -1, g_theme.text2, 0);
        f32 cx = x0;
        for (int k = 0; k < 3; k++) {
            f32 w = (r.w - ui_dp(100)) * (t == 0 ? (k == 1 ? 0.38f : 0.3f) : 0.31f);
            UwRect cl = { cx + ui_dp(1), y + ui_dp(3), w - ui_dp(2), ui_dp(22) };
            uidraw_rect(cl, ui_alpha(cols[t], 0.28f), ui_radius(ui_dp(5)));
            uidraw_border(cl, ui_alpha(cols[t], 0.75f), ui_radius(ui_dp(5)), 1);
            uidraw_text_box((UwRect){ cl.x + ui_dp(8), cl.y, cl.w, cl.h }, FONT_MEDIUM, (int)ui_dp(11), t == 0 ? ui_fmt("片段 %d.mp4", k + 1) : (k == 0 ? "企业 Logo" : "欢迎标题"), -1, g_theme.text, 0);
            cx += w;
        }
    }
    f32 ph = x0 + (r.w - ui_dp(100)) * 0.42f;
    uidraw_rect((UwRect){ ph - ui_dp(1), r.y, ui_dp(2), r.h }, g_theme.danger, ui_radius(1));
    uidraw_rect((UwRect){ ph - ui_dp(5), r.y, ui_dp(10), ui_dp(10) }, g_theme.danger, ui_radius(ui_dp(3)));
}

static void inspector(void) {
    if (ui_section_begin("sec-canvas", "画布与墙面分割", ICON_PANELS_TOP_LEFT, true)) {
        ui_prop_begin("左 | 中");
        ui_drag_float("p-split-l", &G.split_l, 4, 0, G.split_r, "%.0f px");
        ui_prop_end();
        ui_prop_begin("中 | 右");
        ui_drag_float("p-split-r", &G.split_r, 4, G.split_l, 7680, "%.0f px");
        ui_prop_end();
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized("p-preset1", NULL, "1 : 2 : 1", UI_BTN_SECONDARY, -1, 26)) { G.split_l = 1920; G.split_r = 5760; }
            if (ui_button_sized("p-preset2", NULL, "等分", UI_BTN_SECONDARY, -1, 26)) { G.split_l = 2560; G.split_r = 5120; }
            ui_button_sized("p-preset3", ICON_SCAN, "校准", UI_BTN_ACCENT_SOFT, -1, 26);
        }
        ui_section_end();
    }
    if (ui_section_begin("sec-fill", "中墙视频填充", ICON_WAND_SPARKLES, true)) {
        static const char *fills[] = { "模糊", "镜像", "边缘", "纯色" };
        ui_segmented("p-fill", &G.fill, fills, NULL, 4);
        ui_prop_begin("模糊强度"); ui_slider("p-blur", &G.blur, 0, 1, 0.65f, "%.2f"); ui_prop_end();
        ui_prop_begin("亮度"); ui_slider("p-bright", &G.bright, 0, 2, 0.72f, "%.2f"); ui_prop_end();
        ui_prop_begin("饱和度"); ui_slider("p-sat", &G.sat, 0, 2, 1.15f, "%.2f"); ui_prop_end();
        ui_prop_begin("暗角"); ui_slider("p-vig", &G.vignette, 0, 1, 0.35f, "%.2f"); ui_prop_end();
        ui_prop_begin("适配");
        static const char *fits[] = { "完整显示 (Contain)", "铺满裁切 (Cover)", "拉伸", "自定义" };
        ui_dropdown("p-fit", &G.fit, fits, 4);
        ui_prop_end();
        ui_section_end();
    }
    if (ui_section_begin("sec-text", "文字标题", ICON_TYPE, true)) {
        ui_prop_begin("内容"); ui_text_input("p-title", G.title, sizeof G.title, "输入标题，例如：欢迎莅临指导"); ui_prop_end();
        ui_prop_begin("字体");
        static const char *fonts[] = { "思源黑体 Bold", "思源黑体 Regular", "Inter SemiBold", "微软雅黑" };
        ui_dropdown("p-font", &G.font, fonts, 4);
        ui_prop_end();
        ui_prop_begin("颜色"); ui_color_button("p-c1", &G.c1); ui_prop_end();
        ui_prop_begin("渐变至"); ui_color_button("p-c2", &G.c2); ui_prop_end();
        ui_prop_begin("备注");
        ui_text_area("p-note", G.note, sizeof G.note, "多行文本，支持中文输入法与自动换行…", 52, 120, NULL);
        ui_prop_end();
        ui_section_end();
    }
    if (ui_section_begin("sec-play", "播放", ICON_PLAY, false)) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_text("循环播放", FONT_REGULAR, UI_FS_BODY, g_theme.text); ui_spacer(); ui_toggle("p-loop", &G.loop);
        }
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_text("开机自动播放", FONT_REGULAR, UI_FS_BODY, g_theme.text); ui_spacer(); ui_toggle("p-auto", &G.autoplay);
        }
        ui_checkbox("p-mute", &G.mute, "静音侧墙视频");
        ui_section_end();
    }
    CLAY({ .layout = { .padding = UI_PAD_ALL(14), .childGap = (uint16_t)ui_dp(8), .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { UI_GROW_X, UI_FIT } } }) {
        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .sizing = { UI_GROW_X, UI_FIT } } }) {
            ui_badge("基础", g_theme.accent_soft, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
            ui_badge("4K HEVC", ui_alpha(g_theme.success, 0.15f), g_theme.success);
            ui_badge("硬件解码", ui_alpha(g_theme.warning, 0.15f), g_theme.warning);
        }
        ui_progress(0.62f);
        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .sizing = { UI_GROW_X, UI_FIT } } }) {
            ui_button_sized("b-ghost", NULL, "取消", UI_BTN_GHOST, -1, 0);
            ui_button_sized("b-del", ICON_TRASH_2, "删除", UI_BTN_DANGER, -1, 0);
            if (ui_button_sized("b-ok", ICON_CHECK, "应用", UI_BTN_PRIMARY, -1, 0)) ui_toast(UI_TOAST_SUCCESS, "已应用到 3 个片段");
        }
    }
}

static void build(void *u, UwWindow *win, int w, int h) {
    UW_UNUSED(u);
    CLAY({ .id = CLAY_ID("root"), .layout = { .sizing = { CLAY_SIZING_FIXED((f32)w), CLAY_SIZING_FIXED((f32)h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .backgroundColor = ui_col(g_theme.bg) }) {
        ui_titlebar(win, "展厅主视频.uwv", true, toolbar, NULL);
        CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_GROW(0) }, .padding = UI_PAD_ALL(8), .childGap = (uint16_t)ui_dp(8) } }) {
            /* left */
            CLAY({ .id = CLAY_ID("left"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(272)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                   .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                static const char *tabs[] = { "素材", "播放列表", "图层" };
                static const char *ticons[] = { ICON_FOLDER_OPEN, ICON_LIST_VIDEO, ICON_LAYERS };
                ui_tabs("left-tabs", &G.tab, tabs, ticons, 3);
                CLAY({ .id = CLAY_ID("left-list"), .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                              .padding = UI_PAD_ALL(8), .childGap = (uint16_t)ui_dp(4) },
                       .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
                    list_item(0, ICON_FILM, "企业宣传片_2026.mp4", "1920×1080 · 03:12 · H.264", g_theme.wall_center);
                    list_item(1, ICON_FILM, "产品发布会精剪.mov", "3840×2160 · 01:45 · HEVC 10bit", g_theme.wall_center);
                    list_item(2, ICON_IMAGE, "集团 Logo 白色.png", "2400×800 · 透明背景", g_theme.wall_left);
                    list_item(3, ICON_CLAPPERBOARD, "粒子背景循环.mp4", "1920×1080 · 00:20 · 循环素材", g_theme.wall_right);
                    list_item(4, ICON_TYPE, "思源黑体 Heavy.otf", "字体 · 已嵌入", g_theme.text3);
                }
                CLAY({ .layout = { .padding = UI_PAD_ALL(10), .sizing = { UI_GROW_X, UI_FIT } }, .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } } }) {
                    ui_button_sized("left-import", ICON_PLUS, "导入素材", UI_BTN_ACCENT_SOFT, -1, 32);
                }
            }
            /* center */
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
                CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(40)) }, .padding = UI_PAD(14, 10, 0, 0), .childGap = (uint16_t)ui_dp(8),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                        ui_icon(ICON_MONITOR, 15, g_theme.text2);
                        ui_text("全景画布", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
                        ui_text("7680 × 1080", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                        ui_spacer();
                        ui_icon_button("cv-grid", ICON_SCAN, "显示安全区与参考线", true);
                        ui_icon_button("cv-fit", ICON_RECTANGLE_HORIZONTAL, "适应窗口", false);
                    }
                    ui_custom(CLAY_ID("canvas"), (Clay_Sizing){ UI_GROW_X, CLAY_SIZING_GROW(0) }, canvas_draw, NULL);
                    ui_spacer_px(8);
                }
                CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(158)) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(42)) }, .padding = UI_PAD(10, 12, 0, 0), .childGap = (uint16_t)ui_dp(4),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
                        ui_icon_button("tr-prev", ICON_SKIP_BACK, "上一段", false);
                        ui_icon_button_sized("tr-play", ICON_PLAY, "播放 / 暂停 (空格)", true, 34, 18);
                        ui_icon_button("tr-next", ICON_SKIP_FORWARD, "下一段", false);
                        ui_spacer_px(6);
                        ui_text("00:00:25:12", FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
                        ui_text("/ 00:03:12:00", FONT_REGULAR, UI_FS_BODY, g_theme.text3);
                        ui_spacer();
                        ui_icon_button("tr-loop", ICON_REPEAT, "循环", true);
                        ui_icon_button("tr-vol", ICON_VOLUME_2, "音量", false);
                    }
                    ui_custom(CLAY_ID("timeline"), (Clay_Sizing){ UI_GROW_X, CLAY_SIZING_GROW(0) }, timeline_draw, NULL);
                }
            }
            /* right */
            CLAY({ .id = CLAY_ID("right"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(318)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                   .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } },
                   .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
                CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 14, 0, 0), .childGap = (uint16_t)ui_dp(8),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
                    ui_icon(ICON_SLIDERS_HORIZONTAL, 15, g_theme.accent);
                    ui_text("属性", FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
                    ui_spacer();
                    ui_text("中墙 · 片段 1", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
                inspector();
            }
        }
    }
}

static void init_state(void) {
    memset(&G, 0, sizeof G);
    G.blur = 0.65f; G.bright = 0.72f; G.sat = 1.15f; G.vignette = 0.35f; G.zoom = 1.15f;
    G.split_l = 1920; G.split_r = 5760;
    G.loop = true;
    G.check = true;
    G.c1 = uw_hex(0xFFFFFF, 1);
    G.c2 = uw_hex(0x7FD8FF, 1);
    snprintf(G.title, sizeof G.title, "%s", "欢迎莅临 · 智慧展厅");
    snprintf(G.note, sizeof G.note, "%s", "左墙显示集团 Logo 与中文标题，右墙播放粒子循环背景，中墙两侧使用模糊延伸填充。");
}

int gallery_run(void) {
    init_state();
    UiHostCallbacks cb = { 0 };
    cb.build = build;
    return ui_host_run("UltraWall Studio - UI Gallery", &cb, 960, 600);
}

int gallery_shot(int w, int h, f32 scale, bool dark, const char *out) {
    init_state();
    ui_set_theme(dark);
    UiHostCallbacks cb = { 0 };
    cb.build = build;
    return ui_host_shot(&cb, w, h, scale, out);
}
