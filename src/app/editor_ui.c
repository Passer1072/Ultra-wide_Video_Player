/* Editor layout: title bar toolbar, left panel, centre (canvas + timeline), inspector, status bar. */
#include "editor_ui.h"
#include "app_mode.h"
#include "debug_overlay.h"
#include "../ui/ui_chrome.h"
#include "../platform/dialogs.h"
#include "../media/audio_out.h"
#include "settings.h"
#include "library.h"
#include "venue_adjust.h"
#include "live_link.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

static bool g_focus_text;
void editor_ui_focus_text(void) { g_focus_text = true; }
bool editor_ui_take_focus_text(void) { bool r = g_focus_text; g_focus_text = false; return r; }

static UwColor wall_col(int w) {
    switch (w) {
    case UW_WALL_LEFT: return g_theme.wall_left;
    case UW_WALL_CENTER: return g_theme.wall_center;
    case UW_ZONE_BAR_LEFT: return ui_mix(g_theme.wall_center, g_theme.wall_left, 0.5f);
    case UW_ZONE_BAR_RIGHT: return ui_mix(g_theme.wall_center, g_theme.wall_right, 0.5f);
    default: return g_theme.wall_right;
    }
}

/* ---- file actions ---------------------------------------------------------------------------- */
static void action_import(void) {
    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "导入素材（视频 / 图片 / 音频 / 字体）", UW_FILES_MEDIA, true);
    if (paths) {
        editor_import(paths, (int)uw_vec_len(paths), true);
        uw_free_paths(paths);
    }
}

static void action_open(void) {
    if (!editor_confirm_discard()) return;
    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "打开项目", UW_FILES_PROJECT, false);
    if (paths && uw_vec_len(paths)) editor_open(paths[0]);
    uw_free_paths(paths);
}

static const char *add_menu_types[] = { "文字", "图片 / Logo", "形状", "程序化动效" };
static const char *add_menu_icons[] = { ICON_TYPE, ICON_IMAGE, ICON_SQUARE, ICON_SPARKLES };
static const UwLayerType add_menu_kinds[] = { UW_LAYER_TEXT, UW_LAYER_IMAGE, UW_LAYER_SHAPE, UW_LAYER_EFFECT };

static void add_layer_kind(UwWallId w, int k) {
    if (!editor_region_guard(w)) return;
    if (add_menu_kinds[k] == UW_LAYER_IMAGE) {
        const UwAsset *img = NULL;
        UwAsset *sel = editor_sel_asset();
        if (sel && sel->type == UW_ASSET_IMAGE) img = sel;
        if (!img) {
            char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "选择图片 / Logo", UW_FILES_IMAGE, false);
            if (!paths) return;
            int before = (int)uw_vec_len(E->proj->assets);
            editor_import(paths, 1, false);
            uw_free_paths(paths);
            if ((int)uw_vec_len(E->proj->assets) == before) return;
            img = &E->proj->assets[uw_vec_len(E->proj->assets) - 1];
        }
        editor_add_layer(w, UW_LAYER_IMAGE, img->id, NULL);
    } else {
        editor_add_layer(w, add_menu_kinds[k], NULL, add_menu_kinds[k] == UW_LAYER_TEXT ? "新的标题" : NULL);
    }
    editor_commit();
}

/* Opens the user manual (docs\index.html next to the exe). */
void editor_open_help(void) {
    char *d = uw_exe_dir();
    char *h = uw_path_join(d, "docs\\index.html");
    if (!uw_file_exists(h)) { ui_toast(UI_TOAST_WARNING, "未找到使用手册（docs\\index.html）"); }
    else {
        wchar_t *w = uw_utf8_to_wide(h);
        uw_shell_open(w, NULL);
        uw_free(w);
    }
    uw_free(h);
    uw_free(d);
}

/* ---- title bar toolbar ------------------------------------------------------------------------------------- */
static void toolbar(void *u) {
    UW_UNUSED(u);
    Clay_ElementId mid = CLAY_ID("tb-menu");
    if (ui_button("tb-menu", ICON_MENU, "文件", UI_BTN_GHOST)) ui_popup_open("menu-file");
    if (ui_popup_begin("menu-file", mid, 230)) {
        if (ui_menu_item("mf-new", ICON_FILE_PLUS, "新建项目", "Ctrl+N", true)) editor_new();
        if (ui_menu_item("mf-open", ICON_FOLDER_OPEN, "打开项目…", "Ctrl+O", true)) action_open();
        ui_menu_separator();
        if (ui_menu_item("mf-save", ICON_SAVE, "保存", "Ctrl+S", true)) editor_save(false);
        if (ui_menu_item("mf-saveas", ICON_SAVE_ALL, "另存为…", "Ctrl+Shift+S", true)) editor_save(true);
        ui_menu_separator();
        if (ui_menu_item("mf-import", ICON_IMPORT, "导入素材…", "Ctrl+I", true)) action_import();
        ui_menu_separator();
        if (ui_menu_item("mf-play", ICON_PLAY, "全屏播放", "F5", true)) editor_play_fullscreen();
        if (ui_menu_item("mf-venue-adjust", ICON_RULER_DIMENSION_LINE, "场地调整（全屏）", "F7", true)) venue_adjust_open();
        if (ui_menu_item("mf-screen-fx", ICON_LIST_VIDEO, "切屏过渡…", "", true)) screen_fx_dialog_open();
        if (ui_menu_item("mf-live-link", ICON_CAST, live_link_connected() ? "联调预览（已连接）…" : "联调预览（局域网）…", "", true)) live_link_open_dialog();
        if (ui_menu_item("mf-export", ICON_DOWNLOAD, "导出超宽视频…", "Ctrl+E", true)) editor_export_open();
        ui_menu_separator();
        if (ui_menu_item("mf-settings", ICON_SETTINGS, "设置…", "Ctrl+,", true)) editor_open_settings(0);
        if (ui_menu_item("mf-help", ICON_CIRCLE_HELP, "使用手册", "F1", true)) editor_open_help();
        ui_menu_separator();
        /* leaving the editor: the window closes (asking about unsaved changes) and the other mode starts */
        if (ui_menu_item("mf-player", ICON_MONITOR_PLAY, "切换到播放模式", NULL, true)) { app_switch(APP_PLAYER, E->path); if (E->win) uw_window_close(E->win); }
        if (ui_menu_item("mf-home", ICON_HOUSE, "返回启动页", NULL, true)) { app_switch(APP_HOME, NULL); if (E->win) uw_window_close(E->win); }
        ui_popup_end();
    }
    if (ui_icon_button("tb-undo", ICON_UNDO_2, "撤销 (Ctrl+Z)", false)) editor_undo();
    if (ui_icon_button("tb-redo", ICON_REDO_2, "重做 (Ctrl+Y)", false)) editor_redo();
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(168)), UI_FIT } } }) {
        static const char *modes[] = { "基础", "专业" };
        static const char *icons[] = { ICON_SPARKLES, ICON_SLIDERS_HORIZONTAL };
        int m = E->pro ? 1 : 0;
        if (ui_segmented("tb-mode", &m, modes, icons, 2)) { E->pro = m == 1; g_settings.pro_mode = E->pro; settings_save(); }
    }
    ui_tooltip_for(CLAY_ID("tb-mode"), "基础模式只显示常用功能；专业模式显示多轨时间轴、关键帧、混合模式等");
    ui_spacer();
    if (ui_icon_button("tb-theme", g_theme.dark ? ICON_SUN : ICON_MOON, "切换深色 / 浅色主题", false)) { ui_set_theme(!g_theme.dark); g_settings.dark_theme = g_theme.dark; settings_save(); }
    if (ui_icon_button("tb-settings", ICON_SETTINGS, "设置 (Ctrl+,)", false)) editor_open_settings(0);
    if (ui_icon_button("tb-ai", ICON_BOT, "AI 助手 (Ctrl+J)", E->ai_open)) E->ai_open = !E->ai_open;
    if (ui_icon_button("tb-export", ICON_DOWNLOAD, editor_export_running() ? "导出中… 点击查看进度" : "导出超宽视频 (Ctrl+E)", editor_export_running())) editor_export_open();
    if (ui_button("tb-save", ICON_SAVE, "保存", UI_BTN_SECONDARY)) editor_save(false);
    if (ui_button("tb-play", ICON_PLAY, "全屏播放", UI_BTN_PRIMARY)) editor_play_fullscreen();
    ui_tooltip_for(CLAY_ID("tb-play"), "播放 (F5)：接了超宽屏直接全屏，否则开预览窗口。F11 切换全屏，连按两次 Esc 退出");
}

/* ---- left panel ---------------------------------------------------------------------------------------------- */
static void asset_meta(const UwAsset *a, char *out, size_t n) {
    char t[32];
    switch (a->type) {
    case UW_ASSET_VIDEO:
        editor_format_time(a->info.duration, t, sizeof t);
        snprintf(out, n, "%d×%d · %s · %s%s", a->info.width, a->info.height, t, a->info.vcodec, a->info.bit_depth > 8 ? " 10bit" : "");
        break;
    case UW_ASSET_IMAGE: snprintf(out, n, "图片 · %d×%d", a->img_w, a->img_h); break;
    case UW_ASSET_AUDIO: editor_format_time(a->info.duration, t, sizeof t); snprintf(out, n, "音频 · %s", t); break;
    case UW_ASSET_SCRIPT: snprintf(out, n, "互动脚本 · %d 字节", a->code ? (int)strlen(a->code) : 0); break;
    default: snprintf(out, n, "字体"); break;
    }
}

static const char *asset_icon(UwAssetType t) {
    return t == UW_ASSET_VIDEO ? ICON_FILM : t == UW_ASSET_IMAGE ? ICON_IMAGE : t == UW_ASSET_AUDIO ? ICON_MUSIC : ICON_TYPE;
}

static void thumb_box(const char *id, const UwAsset *a, f32 w, f32 h) {
    int tw = 0, th = 0;
    ID3D11ShaderResourceView *srv = (a && (a->type == UW_ASSET_VIDEO || a->type == UW_ASSET_IMAGE)) ? editor_thumb(a->id, &tw, &th) : NULL;
    if (srv) {
        ui_image_cover(ui_id(id), srv, tw, th, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(w)), CLAY_SIZING_FIXED(ui_dp(h)) }, 6);
    } else {
        UwColor c = a ? (a->type == UW_ASSET_VIDEO ? g_theme.wall_center : a->type == UW_ASSET_IMAGE ? g_theme.wall_left : g_theme.text3) : g_theme.text3;
        CLAY({ .id = ui_id(id), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(w)), CLAY_SIZING_FIXED(ui_dp(h)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ui_alpha(c, 0.18f)), .cornerRadius = UI_RADIUS_ALL(6) }) {
            ui_icon(a ? asset_icon(a->type) : ICON_FILE, 16, c);
        }
    }
}

static void row_begin(Clay_ElementId id, bool selected, f32 hover, f32 height) {
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.id = id;
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(height)) };
    d.layout.padding = UI_PAD(6, 8, 0, 0);
    d.layout.childGap = (uint16_t)ui_dp(10);
    d.layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    d.backgroundColor = ui_col(selected ? g_theme.accent_soft : ui_alpha(g_theme.panel3, hover * 0.7f));
    d.cornerRadius = UI_RADIUS_ALL(8);
    d.border = (Clay_BorderElementConfig){ ui_cola(g_theme.accent, selected ? 0.55f : 0.0f), { 1, 1, 1, 1, 0 } };
    Clay__ConfigureOpenElement(d);
}

static void empty_hint(const char *icon, const char *title, const char *sub) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(14, 14, 28, 20),
                       .childGap = (uint16_t)ui_dp(8), .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
        ui_icon(icon, 26, g_theme.text3);
        ui_text_ex(title, FONT_MEDIUM, UI_FS_BODY, g_theme.text2, CLAY_TEXT_ALIGN_CENTER, CLAY_TEXT_WRAP_WORDS);
        ui_paragraph(ui_fmt("hint-%s", title), sub, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f);
    }
}

/* put an asset on the first track of that kind (made when there is none) at the playhead */
static void add_to_track(const UwAsset *a, UwTrackKind kind) {
    UwTrack *t = editor_track_for(kind);
    if (!t) return;
    UwTrackClip *c = editor_add_tclip(t->id, a->id, editor_time());
    if (c) {
        editor_select(SEL_TCLIP, UW_WALL_CENTER, c->id);
        editor_commit();
        ui_toast(UI_TOAST_SUCCESS, "已放到%s", project_track_label(E->proj, t));
    } else ui_toast(UI_TOAST_WARNING, "这个素材不能放到%s", kind == UW_TRACK_AUDIO ? "音轨" : "视频轨");
}

static void panel_assets(void) {
    UwProject *p = E->proj;
    if (!uw_vec_len(p->assets)) empty_hint(ICON_FOLDER_OPEN, "还没有素材", "点击下方“导入素材”，或直接把视频、图片、字体文件拖到窗口中。视频会自动加入播放列表。");
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        UwAsset *a = &p->assets[i];
        if (a->type == UW_ASSET_SCRIPT) continue;          /* scripts are managed in the 互动 tab */
        Clay_ElementId rid = ui_idi("asset-row", (int)i);
        UiState s = ui_interact(rid, true);
        bool sel = E->sel == SEL_ASSET && !strcmp(E->sel_id, a->id);
        if (s.pressed) { editor_select(SEL_ASSET, UW_WALL_LEFT, a->id); if (a->type != UW_ASSET_FONT) editor_asset_drag_press(a->id); }
        if (s.active) editor_asset_drag_hold(a->id);
        if (s.double_clicked && a->type == UW_ASSET_VIDEO) { editor_add_clip(a->id, -1); editor_commit(); ui_toast(UI_TOAST_SUCCESS, "已加入播放列表"); }
        if (s.right_clicked) { editor_select(SEL_ASSET, UW_WALL_LEFT, a->id); ui_popup_open_at("asset-menu", ui_mouse()->x, ui_mouse()->y); }
        row_begin(rid, sel, s.hover_t, 54);
        thumb_box(ui_fmt("asset-th-%d", (int)i), a, 68, 40);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(3), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } },
               .clip = { .horizontal = true } }) {
            bool avail = editor_asset_available(a);
            ui_text(a->name ? a->name : "?", FONT_MEDIUM, UI_FS_BODY, avail ? g_theme.text : g_theme.danger);
            char meta[128];
            asset_meta(a, meta, sizeof meta);
            if (!avail) ui_text("找不到文件 · 右键「替换文件…」", FONT_REGULAR, UI_FS_SMALL, g_theme.danger);
            else ui_text(meta, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        Clay__CloseElement();
        ui_tooltip_for(rid, a->type == UW_ASSET_VIDEO ? "双击加入播放列表 · 拖到时间轴 · 右键更多操作" : a->type == UW_ASSET_FONT ? "右键更多操作" : "拖到时间轴 · 右键更多操作");
    }
    UwAsset *a = editor_sel_asset();
    if (ui_popup_begin("asset-menu", CLAY_ID("left"), 220) ) {
        if (a) {
            if (a->type == UW_ASSET_VIDEO) {
                if (ui_menu_item("am-clip", ICON_LIST_VIDEO, "加入中墙播放列表 (V1)", NULL, true)) { editor_add_clip(a->id, -1); editor_commit(); }
                if (ui_menu_item("am-v2", ICON_FILM, "叠加到视频轨 (播放头处)", NULL, true)) add_to_track(a, UW_TRACK_VIDEO);
                if (a->info.has_audio && ui_menu_item("am-a2", ICON_MUSIC, "只取声音放到音轨 (播放头处)", NULL, true)) add_to_track(a, UW_TRACK_AUDIO);
                if (ui_menu_item("am-vbl", ICON_WALLPAPER, "设为左墙循环背景", NULL, true)) {
                    E->proj->walls[UW_WALL_LEFT].bg.type = UW_BG_VIDEO; snprintf(E->proj->walls[UW_WALL_LEFT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
                }
                if (ui_menu_item("am-vbr", ICON_WALLPAPER, "设为右墙循环背景", NULL, true)) {
                    E->proj->walls[UW_WALL_RIGHT].bg.type = UW_BG_VIDEO; snprintf(E->proj->walls[UW_WALL_RIGHT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
                }
                if (ui_menu_item("am-vll", ICON_FILM, "作为视频图层添加到左墙", NULL, true)) { editor_add_layer(UW_WALL_LEFT, UW_LAYER_VIDEO, a->id, NULL); editor_commit(); }
                if (ui_menu_item("am-vlr", ICON_FILM, "作为视频图层添加到右墙", NULL, true)) { editor_add_layer(UW_WALL_RIGHT, UW_LAYER_VIDEO, a->id, NULL); editor_commit(); }
            }
            if (a->type == UW_ASSET_AUDIO && ui_menu_item("am-aud", ICON_MUSIC, "放到音轨 (播放头处)", NULL, true)) add_to_track(a, UW_TRACK_AUDIO);
            if (a->type == UW_ASSET_IMAGE) {
                if (ui_menu_item("am-img-v", ICON_FILM, "叠加到视频轨 (播放头处)", NULL, true)) add_to_track(a, UW_TRACK_VIDEO);
                if (ui_menu_item("am-ll", ICON_IMAGE, "添加到左墙", NULL, true)) { editor_add_layer(UW_WALL_LEFT, UW_LAYER_IMAGE, a->id, NULL); editor_commit(); }
                if (ui_menu_item("am-lr", ICON_IMAGE, "添加到右墙", NULL, true)) { editor_add_layer(UW_WALL_RIGHT, UW_LAYER_IMAGE, a->id, NULL); editor_commit(); }
                if (ui_menu_item("am-bgl", ICON_WALLPAPER, "设为左墙背景", NULL, true)) {
                    E->proj->walls[UW_WALL_LEFT].bg.type = UW_BG_IMAGE; snprintf(E->proj->walls[UW_WALL_LEFT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
                }
                if (ui_menu_item("am-bgr", ICON_WALLPAPER, "设为右墙背景", NULL, true)) {
                    E->proj->walls[UW_WALL_RIGHT].bg.type = UW_BG_IMAGE; snprintf(E->proj->walls[UW_WALL_RIGHT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
                }
            }
            ui_menu_separator();
            if (ui_menu_item("am-relink", ICON_REFRESH_CW, editor_asset_available(a) ? "替换文件…" : "替换文件…（找不到原文件）", NULL, true)) {
                UwFileKind k = a->type == UW_ASSET_VIDEO ? UW_FILES_VIDEO : a->type == UW_ASSET_IMAGE ? UW_FILES_IMAGE :
                               a->type == UW_ASSET_AUDIO ? UW_FILES_AUDIO : a->type == UW_ASSET_FONT ? UW_FILES_FONT : UW_FILES_ANY;
                char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "选择替换的文件", k, false);
                if (paths && uw_vec_len(paths)) {
                    char id[UW_ID_LEN];
                    snprintf(id, sizeof id, "%s", a->id);
                    if (editor_relink_asset(id, paths[0])) { editor_commit(); ui_toast(UI_TOAST_SUCCESS, "已替换为 %s", uw_path_filename(paths[0])); }
                    else ui_toast(UI_TOAST_ERROR, "无法使用这个文件");
                }
                uw_free_paths(paths);
            }
            if (ui_menu_item("am-del", ICON_TRASH_2, "删除素材", "Del", true)) { editor_delete_asset(a->id); editor_commit(); }
        }
        ui_popup_end();
    }
}

static void panel_playlist(void) {
    UwProject *p = E->proj;
    if (!uw_vec_len(p->clips)) empty_hint(ICON_LIST_VIDEO, "播放列表为空", "导入视频后会自动加入。一个视频即循环播放；多个视频按顺序轮播，片段之间可设置转场。");
    PlaybackStatus st;
    playback_status(E->pb, &st);
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        UwClip *c = &p->clips[i];
        const UwAsset *a = project_find_asset(p, c->asset);
        Clay_ElementId rid = ui_idi("clip-row", (int)i);
        UiState s = ui_interact(rid, true);
        bool sel = E->sel == SEL_CLIP && !strcmp(E->sel_id, c->id);
        if (s.pressed) { editor_select(SEL_CLIP, UW_WALL_CENTER, c->id); editor_seek(project_clip_start(p, (int)i)); }
        row_begin(rid, sel, s.hover_t, 58);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(16)), UI_FIT }, .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
            if (st.clip_index == (int)i && st.playing) ui_icon(ICON_VOLUME_2, 12, g_theme.accent);
            else ui_text(ui_fmt("%d", (int)i + 1), FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text3);
        }
        thumb_box(ui_fmt("clip-th-%d", (int)i), a, 72, 40);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(3), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } },
               .clip = { .horizontal = true } }) {
            ui_text(a && a->name ? a->name : "缺失的素材", FONT_MEDIUM, UI_FS_BODY, a ? g_theme.text : g_theme.danger);
            char t[32];
            editor_format_time(project_clip_duration(p, c), t, sizeof t);
            static const char *tr[] = { "硬切", "淡化", "黑场" };
            ui_text(ui_fmt("%s · 转场 %s", t, tr[UW_CLAMP((int)c->transition, 0, 2)]), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        if (s.hover_t > 0.3f || sel) {
            if (ui_icon_button_sized(ui_fmt("clip-up-%d", (int)i), ICON_CHEVRON_UP, "上移", false, 22, 13)) { editor_move_clip(c->id, (int)i - 1); editor_commit(); }
            if (ui_icon_button_sized(ui_fmt("clip-dn-%d", (int)i), ICON_CHEVRON_DOWN, "下移", false, 22, 13)) { editor_move_clip(c->id, (int)i + 1); editor_commit(); }
            if (ui_icon_button_sized(ui_fmt("clip-del-%d", (int)i), ICON_X, "从播放列表移除", false, 22, 13)) { editor_remove_clip(c->id); editor_commit(); Clay__CloseElement(); break; }
        }
        Clay__CloseElement();
    }
}

static void layer_rows(int w) {
    UwProject *p = E->proj;
    UwLayer *ls = p->walls[w].layers;
    bool linked = project_region_source(p, (UwWallId)w) != (UwWallId)w;
    static const char *wn[] = { "左墙", "中墙叠加", "右墙", "中墙左侧区域", "中墙右侧区域" };
    Clay_ElementId hid = ui_idi("lw-head", w);
    UiState hs = ui_interact(hid, true);
    if (hs.pressed) editor_select(SEL_WALL, (UwWallId)w, NULL);
    bool wsel = E->sel == SEL_WALL && (int)E->sel_wall == w;
    CLAY({ .id = hid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(32)) }, .padding = UI_PAD(8, 4, 0, 0),
                                  .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(wsel ? g_theme.accent_soft : ui_alpha(g_theme.panel3, hs.hover_t * 0.5f)), .cornerRadius = UI_RADIUS_ALL(7) }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(4)), CLAY_SIZING_FIXED(ui_dp(14)) } }, .backgroundColor = ui_col(wall_col(w)), .cornerRadius = UI_RADIUS_ALL(2) }) {}
        ui_text(wn[w], FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
        ui_text(linked ? "· 跟随左侧" : ui_fmt("· %d", (int)uw_vec_len(ls)), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        if (!linked && w != UW_WALL_CENTER && !project_region_custom(p, (UwWallId)w)) ui_badge("模糊延伸", g_theme.panel3, g_theme.text3);
        ui_spacer();
        if (!linked) {
            const char *mid = ui_fmt("lw-add-%d", w);
            if (ui_icon_button_sized(mid, ICON_PLUS, "添加图层", false, 24, 14)) ui_popup_open(ui_fmt("addm-%d", w));
            if (ui_popup_begin(ui_fmt("addm-%d", w), ui_id(mid), 190)) {
                for (int k = 0; k < 4; k++)
                    if (ui_menu_item(ui_fmt("addm-%d-%d", w, k), add_menu_icons[k], add_menu_types[k], NULL, true)) add_layer_kind((UwWallId)w, k);
                ui_popup_end();
            }
        }
    }
    if (linked) return;
    for (int i = (int)uw_vec_len(ls) - 1; i >= 0; i--) {
        UwLayer *l = &ls[i];
        Clay_ElementId rid = ui_id(ui_fmt("layer-row-%s", l->id));
        UiState s = ui_interact(rid, true);
        bool sel = E->sel == SEL_LAYER && !strcmp(E->sel_id, l->id);
        if (s.pressed) { editor_select(SEL_LAYER, (UwWallId)w, l->id); E->sel_from_list = true; }
        if (s.right_clicked) { editor_select(SEL_LAYER, (UwWallId)w, l->id); editor_ui_context_menu(ui_mouse()->x, ui_mouse()->y); }
        row_begin(rid, sel, s.hover_t, 34);
        static const char *icons[] = { ICON_IMAGE, ICON_TYPE, ICON_FILM, ICON_SPARKLES, ICON_SQUARE, ICON_MOUSE_POINTER_CLICK };
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(14)), UI_FIT } } }) {}
        ui_icon(icons[l->type], 14, l->visible ? g_theme.text2 : g_theme.text3);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(l->name ? l->name : "图层", FONT_REGULAR, UI_FS_BODY, l->visible ? g_theme.text : g_theme.text3);
        }
        if (s.hover_t > 0.3f || sel || l->locked || !l->visible) {
            if (ui_icon_button_sized(ui_fmt("lv-%s", l->id), l->visible ? ICON_EYE : ICON_EYE_OFF, "显示 / 隐藏", false, 22, 13)) { l->visible = !l->visible; editor_changed(false); editor_commit(); }
            if (ui_icon_button_sized(ui_fmt("lk-%s", l->id), l->locked ? ICON_LOCK : ICON_LOCK_OPEN, "锁定后画布上不可拖动", false, 22, 13)) { l->locked = !l->locked; editor_changed(false); editor_commit(); }
        }
        Clay__CloseElement();
    }
}

static void panel_layers(void) {
    /* spatial order, left to right */
    static const int order[] = { UW_WALL_LEFT, UW_ZONE_BAR_LEFT, UW_WALL_CENTER, UW_ZONE_BAR_RIGHT, UW_WALL_RIGHT };
    for (int i = 0; i < 5; i++) {
        if (i) ui_spacer_px(4);
        layer_rows(order[i]);
    }
}

/* --editor-shot with UW_SHOT_SCROLL=<px>: scroll the left list and the inspector (layout regression shots) */
f32 g_shot_scroll;
void editor_shot_scroll(Clay_ElementId id) {
    if (g_shot_scroll <= 0) return;
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(id);
    if (sd.found && sd.scrollPosition) sd.scrollPosition->y = -g_shot_scroll;
}

void editor_left_panel(void) {
    static const char *tabs[] = { "素材", "播放列表", "图层", "预设", "互动", "插件" };
    static const char *ticons[] = { ICON_FOLDER_OPEN, ICON_LIST_VIDEO, ICON_LAYERS, ICON_LIBRARY, ICON_MOUSE_POINTER_CLICK, ICON_PUZZLE };
    /* fixed: tabs, the preset tab's category bar, the footer buttons; scrolls: only the list in between */
    ui_tabs("left-tabs", &E->left_tab, tabs, ticons, 6);
    if (E->left_tab == 3) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(8, 8, 8, 8), .childGap = (uint16_t)ui_dp(6) },
               .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
            library_panel_header();
        }
    }
    /* one scroll position per tab (and per preset category) */
    int list_key = E->left_tab * 16 + (E->left_tab == 3 ? library_panel_category() : 0);
    editor_shot_scroll(CLAY_IDI("left-list", list_key));
    CLAY({ .id = CLAY_IDI("left-list", list_key), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                  .padding = UI_PAD_ALL(8), .childGap = (uint16_t)ui_dp(3) },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        if (E->left_tab == 0) panel_assets();
        else if (E->left_tab == 1) panel_playlist();
        else if (E->left_tab == 2) panel_layers();
        else if (E->left_tab == 4) editor_panel_interact();
        else if (E->left_tab == 5) editor_panel_plugins();
        else library_panel();
    }
    ui_scrollbar(CLAY_IDI("left-list", list_key));
    CLAY({ .layout = { .padding = UI_PAD_ALL(10), .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) },
           .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } } }) {
        if (E->left_tab == 4) {
            editor_panel_interact_footer();
        } else if (E->left_tab == 5) {
            editor_panel_plugins_footer();
        } else if (E->left_tab == 3) {
            if (ui_button_sized("left-gallery", ICON_LAYOUT_GRID, "模板库", UI_BTN_ACCENT_SOFT, -1, 32)) library_open_gallery();
            if (ui_button_sized("left-venue", ICON_RULER_DIMENSION_LINE, "场地", UI_BTN_SECONDARY, -1, 32)) editor_open_settings(SET_TAB_VENUE);
        } else if (E->left_tab == 2) {
            if (ui_button_sized("left-add-text", ICON_TYPE, "文字", UI_BTN_ACCENT_SOFT, -1, 32)) add_layer_kind(E->sel == SEL_LAYER || E->sel == SEL_WALL ? E->sel_wall : UW_WALL_LEFT, 0);
            if (ui_button_sized("left-add-img", ICON_IMAGE, "图片", UI_BTN_SECONDARY, -1, 32)) add_layer_kind(E->sel == SEL_LAYER || E->sel == SEL_WALL ? E->sel_wall : UW_WALL_LEFT, 1);
        } else {
            if (ui_button_sized("left-import", ICON_PLUS, "导入素材", UI_BTN_ACCENT_SOFT, -1, 32)) action_import();
        }
    }
}

/* ---- context menu -------------------------------------------------------------------------------------------- */
void editor_ui_context_menu(f32 x, f32 y) { ui_popup_open_at("ctx", x, y); }

static void context_menu(void) {
    if (!ui_popup_begin("ctx", CLAY_ID("root"), 220)) return;
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    UwWallId tw = E->sel == SEL_WALL || E->sel == SEL_LAYER ? E->sel_wall : (UwWallId)E->focus_wall;
    for (int k = 0; k < 4; k++)
        if (ui_menu_item(ui_fmt("ctx-add-%d", k), add_menu_icons[k], ui_fmt("添加%s到%s", add_menu_types[k], project_wall_name(tw)), NULL, true)) add_layer_kind(tw, k);
    if (l) {
        ui_menu_separator();
        if (ui_menu_item("ctx-dup", ICON_COPY, "复制图层", "Ctrl+D", true)) { editor_duplicate_layer(l->id); editor_commit(); }
        if (ui_menu_item("ctx-up", ICON_ARROW_UP, "上移一层", "Ctrl+]", true)) { editor_move_layer(l->id, 1); editor_commit(); }
        if (ui_menu_item("ctx-down", ICON_ARROW_DOWN, "下移一层", "Ctrl+[", true)) { editor_move_layer(l->id, -1); editor_commit(); }
        if (ui_menu_item("ctx-center", ICON_ALIGN_CENTER_HORIZONTAL, "水平居中到墙面", NULL, true)) {
            l->x = project_wall_rect(E->proj, w).w * 0.5f; editor_changed(false); editor_commit();
        }
        ui_menu_separator();
        {   /* move to another region (same place on the canvas) */
            static const UwWallId tgt[] = { UW_WALL_LEFT, UW_ZONE_BAR_LEFT, UW_WALL_CENTER, UW_ZONE_BAR_RIGHT, UW_WALL_RIGHT };
            for (int k = 0; k < 5; k++) {
                if (tgt[k] == w || project_region_source(E->proj, tgt[k]) != tgt[k] || project_wall_rect(E->proj, tgt[k]).w < 1) continue;
                if (ui_menu_item(ui_fmt("ctx-mv-%d", k), ICON_MOVE_HORIZONTAL, ui_fmt("移到%s", tgt[k] == UW_WALL_CENTER ? "中墙叠加" : project_wall_name(tgt[k])), NULL, true)) {
                    char id[UW_ID_LEN];
                    snprintf(id, sizeof id, "%s", l->id);
                    if (editor_move_layer_to(id, tgt[k], false)) { editor_commit(); ui_toast(UI_TOAST_SUCCESS, "已移到%s", project_wall_name(tgt[k])); }
                    l = NULL;
                    break;
                }
            }
        }
        if (l) {
        ui_menu_separator();
        if (ui_menu_item("ctx-del", ICON_TRASH_2, "删除图层", "Del", true)) { editor_delete_layer(l->id); editor_commit(); }
        }
    }
    ui_popup_end();
}

/* ---- keyboard shortcuts -------------------------------------------------------------------------------------- */
static void shortcuts(void) {
    editor_ix_keys();
    bool ctrl = (ui_mods() & UW_MOD_CTRL) != 0, shift = (ui_mods() & UW_MOD_SHIFT) != 0;
    if (ctrl && ui_key_pressed('Z')) { ui_consume_key('Z'); if (!ui_want_keyboard()) { if (shift) editor_redo(); else editor_undo(); } }
    if (ctrl && ui_key_pressed('Y')) { ui_consume_key('Y'); if (!ui_want_keyboard()) editor_redo(); }
    if (ctrl && ui_key_pressed('S')) { ui_consume_key('S'); editor_save(shift); }
    if (ctrl && ui_key_pressed('O')) { ui_consume_key('O'); action_open(); }
    if (ctrl && ui_key_pressed('N')) { ui_consume_key('N'); editor_new(); }
    if (ctrl && ui_key_pressed('I')) { ui_consume_key('I'); action_import(); }
    if (ctrl && ui_key_pressed('J')) { ui_consume_key('J'); E->ai_open = !E->ai_open; }
    if (ctrl && ui_key_pressed('E')) { ui_consume_key('E'); editor_export_open(); }
    if (ctrl && ui_key_pressed(VK_OEM_COMMA)) { ui_consume_key(VK_OEM_COMMA); editor_open_settings(0); }
    if (ui_key_pressed(VK_F1)) { ui_consume_key(VK_F1); editor_open_help(); }
    if (ui_key_pressed(VK_F12)) { ui_consume_key(VK_F12); debug_overlay_toggle(); }
    if (ui_key_pressed(VK_F5)) { ui_consume_key(VK_F5); editor_play_fullscreen(); }
    if (ui_key_pressed(VK_F7)) { ui_consume_key(VK_F7); venue_adjust_open(); }
    if (ui_want_keyboard()) return;
    if (ui_key_pressed(VK_SPACE)) { ui_consume_key(VK_SPACE); editor_toggle_play(); }
    if (ui_key_pressed(VK_HOME)) { ui_consume_key(VK_HOME); editor_seek(0); }
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    if (ui_key_pressed(VK_DELETE)) {
        ui_consume_key(VK_DELETE);
        if (l) editor_delete_layer(l->id);
        else if (E->sel == SEL_CLIP) editor_remove_clip(E->sel_id);
        else if (E->sel == SEL_ASSET) editor_delete_asset(E->sel_id);
        else if (E->sel == SEL_TCLIP) editor_delete_tclip(E->sel_id);
        editor_commit();
    }
    if (l && ctrl && ui_key_pressed('D')) { ui_consume_key('D'); editor_duplicate_layer(l->id); editor_commit(); }
    if (!l && E->sel == SEL_TCLIP && ctrl && ui_key_pressed('D')) {
        ui_consume_key('D');
        UwTrackClip *b = editor_duplicate_tclip(E->sel_id);
        if (b) editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id);
        editor_commit();
    }
    if (!ctrl && ui_key_pressed('S')) { ui_consume_key('S'); editor_split_at_playhead(); }
    if (l && ctrl && ui_key_pressed(VK_OEM_6)) { ui_consume_key(VK_OEM_6); editor_move_layer(l->id, 1); editor_commit(); }
    if (l && ctrl && ui_key_pressed(VK_OEM_4)) { ui_consume_key(VK_OEM_4); editor_move_layer(l->id, -1); editor_commit(); }
    if (ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); editor_select(SEL_NONE, UW_WALL_LEFT, NULL); }
    editor_canvas_keys();
}

/* ---- transport --------------------------------------------------------------------------------------------- */
static void transport(void) {
    PlaybackStatus st;
    playback_status(E->pb, &st);
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(42)) }, .padding = UI_PAD(10, 12, 0, 0), .childGap = (uint16_t)ui_dp(4),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        if (ui_icon_button("tr-prev", ICON_SKIP_BACK, "上一段 (PgUp)", false)) playback_step_clip(E->pb, -1);
        if (ui_icon_button_sized("tr-play", st.playing ? ICON_PAUSE : ICON_PLAY, "播放 / 暂停 (空格)", true, 34, 18)) editor_toggle_play();
        if (ui_icon_button("tr-next", ICON_SKIP_FORWARD, "下一段 (PgDn)", false)) playback_step_clip(E->pb, 1);
        ui_spacer_px(6);
        char a[32], b[32];
        editor_format_time(st.time, a, sizeof a);
        editor_format_time(st.duration, b, sizeof b);
        ui_text(a, FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
        ui_text(ui_fmt("/ %s", b), FONT_REGULAR, UI_FS_BODY, g_theme.text3);
        if (st.waiting && st.playing) ui_badge("缓冲中", ui_alpha(g_theme.warning, 0.15f), g_theme.warning);
        if (!E->pro && uw_vec_len(E->proj->tracks) && ui_rect_of(CLAY_ID("centre")).w > ui_dp(560))
            ui_badge(ui_fmt("另有 %d 条附加轨道 · 专业模式下编辑", (int)uw_vec_len(E->proj->tracks)), g_theme.panel3, g_theme.text3);
        ui_spacer();
        if (E->pro && ui_rect_of(CLAY_ID("centre")).w > ui_dp(900)) ui_help("tl-help", "拖动片段：移动；拖动片段两端：裁剪\nS：在播放头处拆分选中的片段\nCtrl+滚轮：缩放时间轴；Shift+滚轮：左右滚动\n拖动时按住 Shift：取消吸附");
        if (E->pro && ui_rect_of(CLAY_ID("centre")).w > ui_dp(540)) {
            if (ui_icon_button("tr-zout", ICON_ZOOM_OUT, "缩小时间轴 (Ctrl+滚轮)", false)) editor_timeline_zoom(-1);
            if (ui_icon_button("tr-zin", ICON_ZOOM_IN, "放大时间轴 (Ctrl+滚轮)", false)) editor_timeline_zoom(1);
            if (ui_icon_button("tr-zfit", ICON_MAXIMIZE, "时间轴适应窗口", !editor_timeline_zoomed())) editor_timeline_fit();
            ui_spacer_px(4);
        }
        if (ui_icon_button("tr-loop", ICON_REPEAT, "循环播放", E->proj->loop)) { E->proj->loop = !E->proj->loop; editor_changed(true); editor_commit(); }
        if (ui_icon_button("tr-mute", st.muted ? ICON_VOLUME_X : ICON_VOLUME_2, "静音预览", st.muted)) playback_set_muted(E->pb, !st.muted);
    }
}

/* ---- status bar ------------------------------------------------------------------------------------------------ */
static void status_bar(void) {
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(24)) }, .padding = UI_PAD(12, 12, 0, 0), .childGap = (uint16_t)ui_dp(14),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(g_theme.titlebar), .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } }, .clip = { .horizontal = true } }) {
        ui_icon(E->dirty ? ICON_CIRCLE_DOT : ICON_CIRCLE_CHECK, 11, E->dirty ? g_theme.warning : g_theme.success);
        ui_text(E->status[0] ? E->status : (E->dirty ? "有未保存的修改" : "已保存"), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        ui_spacer();
        UwProject *p = E->proj;
        ui_text(ui_fmt("画布 %d×%d  ·  左 %d / 中 %d / 右 %d px", p->canvas_w, p->canvas_h, p->split[0], p->split[1] - p->split[0], p->canvas_w - p->split[1]),
                FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        if (ui_rect_of(CLAY_ID("root")).w > ui_dp(1180)) ui_text(ui_fmt("%s", g_gfx ? g_gfx->adapter_name : ""), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        if (audio_out_active()) ui_text(ui_fmt("音频: %s", audio_out_device_name()), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
}

/* ---- main layout ----------------------------------------------------------------------------------------------------- */
void editor_build_ui(int w, int h) {
    if (venue_adjust_active() && venue_adjust_build(w, h)) return;   /* fullscreen venue adjustment page */
    shortcuts();
    f32 scale = ui_scale();
    f32 wdp = w / scale;
    f32 left_w = wdp < 1280 ? 236 : 268;
    f32 right_w = wdp < 1280 ? 290 : 318;
    f32 ai_w = wdp < 1500 ? 340 : 380;
    bool ai = E->ai_open;
    bool ai_overlay = ai && wdp < 1600;          /* narrow windows: AI panel replaces the inspector */
    /* small windows (1366x768 at 150 % = 910 dp): give some side-panel width back to the centre column so
       nothing is pushed past the window edge */
    {
        f32 side = ai_overlay ? ai_w : right_w + (ai ? ai_w + 8 : 0);
        f32 centre_dp = wdp - left_w - side - 32;
        f32 want = 380;
        if (centre_dp < want) {
            f32 need = want - centre_dp;
            f32 l_room = UW_MAX(0.0f, left_w - 200), r_room = UW_MAX(0.0f, (ai_overlay ? ai_w - 280 : right_w - 256));
            f32 room = l_room + r_room;
            if (room > 0) {
                f32 k = UW_MIN(1.0f, need / room);
                left_w -= l_room * k;
                if (ai_overlay) ai_w -= r_room * k; else right_w -= r_room * k;
            }
        }
    }
    const char *title = E->path ? uw_path_filename(E->path) : (E->proj->title ? E->proj->title : "未命名项目");
    CLAY({ .id = CLAY_ID("root"), .layout = { .sizing = { CLAY_SIZING_FIXED((f32)w), CLAY_SIZING_FIXED((f32)h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .backgroundColor = ui_col(g_theme.bg) }) {
        ui_titlebar(E->win, title, E->dirty, toolbar, NULL);
        CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_GROW(0) }, .padding = UI_PAD_ALL(8), .childGap = (uint16_t)ui_dp(8) } }) {
            CLAY({ .id = CLAY_ID("left"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(left_w)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                   .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                editor_left_panel();
            }
            /* centre */
            UwRect centre = ui_rect_of(CLAY_ID("centre"));
            f32 tl_h = E->pro ? UW_CLAMP(editor_timeline_want_h(), ui_dp(150), UW_MAX(centre.h * 0.46f, ui_dp(150))) : ui_dp(150);
            /* clip: the centre may get narrower than its toolbars - it then cuts them instead of pushing the inspector off-screen */
            bool narrow = centre.w > 0 && centre.w < ui_dp(470);
            CLAY({ .id = CLAY_ID("centre"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) },
                   .clip = { .horizontal = true } }) {
                CLAY({ .id = CLAY_ID("canvas-card"), .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.canvas_bg), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(40)) }, .padding = UI_PAD(14, 10, 0, 0), .childGap = (uint16_t)ui_dp(8),
                                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = ui_col(g_theme.panel), .cornerRadius = { ui_dp(UI_RADIUS_LG), ui_dp(UI_RADIUS_LG), 0, 0 },
                           .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
                        ui_icon(ICON_MONITOR, 15, g_theme.text2);
                        ui_text("全景画布", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
                        if (!narrow) ui_text(ui_fmt("%d × %d", E->proj->canvas_w, E->proj->canvas_h), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                        ui_spacer();
                        editor_ix_header_controls(narrow);
                        if (!narrow) ui_text("聚焦", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), UI_FIT } } }) {
                            static const char *walls[] = { "左墙", "中墙", "右墙" };
                            ui_segmented("cv-focus-wall", &E->focus_wall, walls, NULL, 3);
                        }
                        if (ui_icon_button("cv-guides", ICON_SCAN, "显示参考线、安全区与图层边框", E->show_guides)) E->show_guides = !E->show_guides;
                    }
                    UwRect card = ui_rect_of(CLAY_ID("canvas-card"));
                    editor_canvas_views(card.h > 0 ? card.h - ui_dp(48) : ui_dp(400));
                }
                CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(tl_h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    transport();
                    editor_timeline_body();
                }
            }
            if (!ai_overlay) {
                CLAY({ .id = CLAY_ID("right"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(right_w)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    editor_inspector();
                }
            }
            if (ai) {
                CLAY({ .id = CLAY_ID("ai"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(ai_w)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                       .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                    editor_ai_panel(ai_w);
                }
            }
        }
        status_bar();
    }
    debug_overlay_build();
    editor_asset_drag_overlay();
    context_menu();
    editor_settings_dialog();
    editor_export_dialog();
    library_dialogs();
    editor_script_dialogs();
}
