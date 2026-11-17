/* Start page: choose between the play mode and the edit mode (and the switching between the application's modes). */
#include "app_mode.h"
#include "ui_host.h"
#include "settings.h"
#include "editor_ui.h"
#include "../ui/ui_chrome.h"
#include "../platform/dialogs.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ---- mode switching -------------------------------------------------------------------------------------------- */
static AppMode g_next = APP_QUIT;
static char g_next_path[260];

void app_switch(AppMode next, const char *path) {
    g_next = next;
    snprintf(g_next_path, sizeof g_next_path, "%s", path ? path : "");
}

AppMode app_take_switch(char *path, size_t n) {
    AppMode m = g_next;
    if (path && n) snprintf(path, n, "%s", g_next_path);
    g_next = APP_QUIT;
    g_next_path[0] = 0;
    return m;
}

/* ---- start page ---------------------------------------------------------------------------------------------- */
static struct {
    UwWindow *win;
    bool remember;        /* "下次直接进入所选模式" */
    char file[260];       /* a .uwv opened directly: choose how to open it */
    bool assoc_other;     /* double-clicking .uwv runs another copy of the program */
} H;

static void go(AppMode m, const char *path) {
    if (H.file[0]) g_settings.file_open_mode = H.remember ? (m == APP_PLAYER ? 1 : 2) : 0;
    else g_settings.start_mode = H.remember ? (m == APP_PLAYER ? 1 : 2) : 0;
    settings_save();
    app_switch(m, path ? path : H.file[0] ? H.file : NULL);
    if (H.win) uw_window_close(H.win);
}

/* the file association points at another copy (e.g. an old version in another folder) */
static void assoc_banner(void) {
    if (!H.assoc_other || g_settings.assoc_nag_off) return;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(14, 10, 10, 10), .childGap = (uint16_t)ui_dp(10),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(ui_alpha(g_theme.warning, 0.12f)), .cornerRadius = UI_RADIUS_ALL(10),
           .border = { ui_col(ui_alpha(g_theme.warning, 0.5f)), { 1, 1, 1, 1, 0 } } }) {
        ui_icon(ICON_TRIANGLE_ALERT, 16, g_theme.warning);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
            ui_text("双击 .uwv 文件会打开另一份 UltraWall", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            char *t = sys_file_assoc_target();
            ui_paragraph("home-assoc-path", t ? t : "", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.3f);
            uw_free(t);
        }
        if (ui_button_sized("home-assoc-fix", ICON_FILE_CHECK, "改为这个版本", UI_BTN_PRIMARY, 0, 30)) {
            if (sys_register_file_assoc()) { H.assoc_other = false; ui_toast(UI_TOAST_SUCCESS, "已改为用这个版本打开 .uwv 文件"); }
            else ui_toast(UI_TOAST_ERROR, "关联失败");
        }
        if (ui_button_sized("home-assoc-off", NULL, "不再提醒", UI_BTN_GHOST, 0, 30)) { g_settings.assoc_nag_off = true; settings_save(); }
    }
}

static void open_file(AppMode m) {
    char **paths = uw_dialog_open(H.win ? uw_window_hwnd(H.win) : NULL, m == APP_PLAYER ? "选择要播放的文件" : "打开项目",
                                  m == APP_PLAYER ? UW_FILES_PLAYABLE : UW_FILES_PROJECT, false);
    if (paths && uw_vec_len(paths)) go(m, paths[0]);
    uw_free_paths(paths);
}

static void toolbar(void *u) {
    UW_UNUSED(u);
    ui_spacer();
    if (ui_icon_button("home-help", ICON_CIRCLE_HELP, "使用手册 (F1)", false)) editor_open_help();
    if (ui_icon_button("home-theme", g_theme.dark ? ICON_SUN : ICON_MOON, "切换深色 / 浅色主题", false)) {
        ui_set_theme(!g_theme.dark);
        g_settings.dark_theme = g_theme.dark;
        settings_save();
    }
}

/* One of the two big choices. Returns true when it was chosen (card or its button). */
static bool mode_card(const char *id, const char *icon, UwColor tint, const char *title, const char *desc,
                      const char *const *points, int npoints, const char *button, const char *key) {
    Clay_ElementId cid = ui_id(id);
    UiState s = ui_interact(cid, true);
    bool over = Clay_PointerOver(cid);          /* the whole card, also while its button is the hot element */
    f32 hv = ui_anim(cid.id, 0, over ? 1.0f : 0.0f, 14);
    bool chosen = s.clicked;
    if (over) ui_set_cursor(2);
    CLAY({ .id = cid,
           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(24, 24, 24, 22),
                       .childGap = (uint16_t)ui_dp(12) },
           .backgroundColor = ui_col(ui_mix(g_theme.panel, g_theme.panel2, hv)), .cornerRadius = UI_RADIUS_ALL(16),
           .border = { ui_col(ui_mix(g_theme.border, tint, hv)), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(14), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(52)), CLAY_SIZING_FIXED(ui_dp(52)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_col(ui_alpha(tint, 0.16f + 0.10f * hv)), .cornerRadius = UI_RADIUS_ALL(14) }) {
                ui_icon(icon, 26, tint);
            }
            CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                ui_text(title, FONT_BOLD, 22, g_theme.text);
                ui_text(desc, FONT_REGULAR, UI_FS_BODY, g_theme.text2);
            }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(7), .padding = UI_PAD(2, 0, 6, 8) } }) {
            for (int i = 0; i < npoints; i++) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    ui_icon(ICON_CHECK, 13, tint);
                    ui_text(points[i], FONT_REGULAR, UI_FS_BODY, g_theme.text2);
                }
            }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if (ui_button_sized(ui_fmt("%s-go", id), ICON_ARROW_RIGHT, button, UI_BTN_PRIMARY, 0, 36)) chosen = true;
            ui_spacer();
            ui_text("快捷键", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            ui_kbd(key);
        }
    }
    return chosen;
}

static void recent_files(void) {
    int shown = 0;
    for (int i = 0; i < g_settings.nrecent && shown < 4; i++) {
        const char *path = g_settings.recent[i];
        if (!uw_file_exists(path)) continue;
        if (!shown) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(4, 0, 6, 0) } }) {
                ui_icon(ICON_HISTORY, 14, g_theme.text3);
                ui_text("最近打开", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text2);
            }
        }
        shown++;
        Clay_ElementId rid = ui_idi("home-recent", i);
        ui_interact(rid, true);
        f32 hv = ui_anim(rid.id, 0, Clay_PointerOver(rid) ? 1.0f : 0.0f, 16);
        CLAY({ .id = rid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(46)) }, .padding = UI_PAD(12, 8, 0, 0), .childGap = (uint16_t)ui_dp(12),
                                      .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ui_alpha(g_theme.panel2, 0.35f + 0.65f * hv)), .cornerRadius = UI_RADIUS_ALL(10) }) {
            ui_icon(ICON_CLAPPERBOARD, 16, g_theme.accent);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) }, .clip = { .horizontal = true } }) {
                ui_text(uw_path_filename(path), FONT_MEDIUM, UI_FS_BODY, g_theme.text);
                ui_text(path, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
            if (ui_button_sized(ui_fmt("home-rp-%d", i), ICON_PLAY, "播放", UI_BTN_SECONDARY, 0, 28)) go(APP_PLAYER, path);
            if (ui_button_sized(ui_fmt("home-re-%d", i), ICON_PENCIL, "编辑", UI_BTN_GHOST, 0, 28)) go(APP_EDITOR, path);
        }
    }
}

static void build(void *u, UwWindow *win, int w, int h) {
    UW_UNUSED(u);
    H.win = win;
    if (!ui_want_keyboard()) {
        if (ui_key_pressed('1') || ui_key_pressed('P')) go(APP_PLAYER, NULL);
        if (ui_key_pressed('2') || ui_key_pressed('E')) go(APP_EDITOR, NULL);
        if (ui_key_pressed(VK_F1)) { ui_consume_key(VK_F1); editor_open_help(); }
    }
    static const char *play_points[] = { "播放列表：.uwv 文件和普通视频都可以加入", "F11 真全屏，接了超宽屏自动铺满三面墙", "支持触摸和遥控的互动内容" };
    static const char *edit_points[] = { "三面墙排版、模板、艺术字和动效", "多轨时间轴，视频循环时两侧动效不间断", "互动组件与 AI 助手" };
    bool narrow = w / ui_scale() < 760;
    CLAY({ .id = CLAY_ID("root"), .layout = { .sizing = { CLAY_SIZING_FIXED((f32)w), CLAY_SIZING_FIXED((f32)h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .backgroundColor = ui_col(g_theme.bg) }) {
        ui_titlebar(win, NULL, false, toolbar, NULL);
        CLAY({ .id = CLAY_ID("home-scroll"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                         .padding = UI_PAD(28, 28, 26, 18), .childAlignment = { .x = CLAY_ALIGN_X_CENTER } },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0, ui_dp(920)), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(18) } }) {
                assoc_banner();
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(2, 0, 0, 2) } }) {
                    if (H.file[0]) {
                        ui_text(ui_fmt("打开「%s」", uw_path_filename(H.file)), FONT_BOLD, 26, g_theme.text);
                        ui_text("要编辑这个项目，还是全屏播放它？", FONT_REGULAR, UI_FS_TITLE, g_theme.text2);
                    } else {
                        ui_text("你想做什么？", FONT_BOLD, 26, g_theme.text);
                        ui_text("选择一个模式进入。之后可以随时在两种模式之间切换。", FONT_REGULAR, UI_FS_TITLE, g_theme.text2);
                    }
                }
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = narrow ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT, .childGap = (uint16_t)ui_dp(16) } }) {
                    if (mode_card("home-play", ICON_MONITOR_PLAY, g_theme.wall_center, "播放模式", "简洁的播放器，打开就能放", play_points, 3,
                                  H.file[0] ? "全屏播放" : "进入播放模式", "1"))
                        go(APP_PLAYER, NULL);
                    if (mode_card("home-edit", ICON_PENCIL_RULER, g_theme.accent, "编辑模式", "制作和修改超宽幕内容", edit_points, 3,
                                  H.file[0] ? "在编辑器中打开" : "进入编辑模式", "2"))
                        go(APP_EDITOR, NULL);
                }
                if (!H.file[0])
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    if (ui_button_sized("home-open-play", ICON_FOLDER_OPEN, "打开文件播放…", UI_BTN_SECONDARY, 0, 32)) open_file(APP_PLAYER);
                    if (ui_button_sized("home-open-edit", ICON_FOLDER_OPEN, "打开项目编辑…", UI_BTN_GHOST, 0, 32)) open_file(APP_EDITOR);
                    ui_spacer();
                    if (!narrow) ui_text("也可以把 .uwv 文件直接拖到这个窗口", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
                if (!H.file[0])
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4) } }) {
                    recent_files();
                }
            }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(20, 20, 0, 0), .childGap = (uint16_t)ui_dp(12),
                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(g_theme.titlebar), .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } } }) {
            if (H.file[0]) {
                if (ui_checkbox("home-remember", &H.remember, "记住我的选择：以后直接这样打开 .uwv 文件")) {
                    if (!H.remember) { g_settings.file_open_mode = 0; settings_save(); }
                }
                ui_tooltip_for(CLAY_ID("home-remember"), "勾选后点击上面的模式，以后双击 .uwv 文件就直接进入它。可以在 设置 › 展厅模式「直接打开 .uwv 时」改回“每次询问”。");
            } else {
                if (ui_checkbox("home-remember", &H.remember, "下次启动直接进入我选的模式")) {
                    if (!H.remember) { g_settings.start_mode = 0; settings_save(); }
                }
                ui_tooltip_for(CLAY_ID("home-remember"), "勾选后点击上面的模式，以后启动就不再显示这个页面。可以在菜单里选“返回启动页”回到这里取消。");
            }
            ui_spacer();
            ui_text(UW_APP_NAME " " UW_APP_VERSION, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
    }
}

static void on_event(void *u, const UwEvent *e) {
    UW_UNUSED(u);
    if (e->type != UW_EV_DROP_FILES || e->nfiles < 1) return;
    /* a dropped file is played; a project JSON has no play-only use, so it opens in the editor */
    if (uw_str_ends_with_ci(e->files[0], ".json")) go(APP_EDITOR, e->files[0]);
    else if (uw_is_media_ext(e->files[0], UW_FILES_PLAYABLE)) go(APP_PLAYER, e->files[0]);
    else ui_toast(UI_TOAST_WARNING, "这个文件不能播放：%s", uw_path_filename(e->files[0]));
}

int home_run(const char *file) {
    memset(&H, 0, sizeof H);
    if (file && file[0]) snprintf(H.file, sizeof H.file, "%s", file);
    H.remember = H.file[0] ? g_settings.file_open_mode != 0 : g_settings.start_mode != 0;
    H.assoc_other = sys_file_assoc_elsewhere();
    ui_set_theme(g_settings.dark_theme);
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.on_event = on_event;
    return ui_host_run_sized("UltraWall Studio", &cb, 620, 520, 980, 680);
}

int home_shot(int w, int h, f32 scale, bool dark, const char *out) {
    memset(&H, 0, sizeof H);
    const char *ff = getenv("UW_SHOT_HOME_FILE");      /* test hook: the chooser for a file */
    if (ff) snprintf(H.file, sizeof H.file, "%s", ff);
    H.remember = H.file[0] ? g_settings.file_open_mode != 0 : g_settings.start_mode != 0;
    H.assoc_other = getenv("UW_SHOT_ASSOC_OTHER") != NULL;
    ui_set_theme(dark);
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    return ui_host_shot(&cb, w, h, scale, out);
}
