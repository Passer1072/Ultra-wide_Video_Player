/* Settings dialog: output, exhibition mode, schedule, LAN remote, AI providers, about. */
#include "editor.h"
#include "editor_ui.h"
#include "venue_adjust.h"
#include "settings.h"
#include "../ui/ui.h"
#include "../platform/dialogs.h"
#include "../platform/window.h"
#include "../media/audio_out.h"
#include "../media/media.h"
#include "../kiosk/kiosk.h"
#include "../ai/agent.h"
#include "../vision/components.h"
#include "qrcodegen.h"
#include "../project/venue.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

static int g_tab;
static int g_prov_sel;
static bool g_key_edit;
static char g_key_buf[256];
static char g_test_msg[512];
static bool g_test_ok, g_testing;
static char g_time_buf[MAX_RULES][2][8];
static bool g_time_init;
static int g_nvenues = -1;

int editor_settings_tab(void) { return g_tab; }

void editor_open_settings(int tab) {
    g_tab = tab;
    g_prov_sel = g_settings.active_provider;
    g_key_edit = false;
    g_test_msg[0] = 0;
    g_time_init = false;
    g_nvenues = -1;
    ui_modal_open("settings");
}

static void save(void) { settings_save(); }

static void section_title(const char *icon, const char *title, const char *sub) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .padding = UI_PAD(0, 0, 4, 6) } }) {
        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(icon, 16, g_theme.accent);
            ui_text(title, FONT_SEMIBOLD, UI_FS_H2, g_theme.text);
            if (sub) ui_help(ui_fmt("st-%s", title), sub);
        }
    }
}

static bool toggle_row(const char *id, const char *label, const char *sub, bool *v) {
    bool ch = false;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(12), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(0, 0, 4, 4) } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
            CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_text(label, FONT_MEDIUM, UI_FS_BODY, g_theme.text);
                if (sub) ui_help(ui_fmt("%s-sub", id), sub);
            }
        }
        ch = ui_toggle(id, v);
    }
    return ch;
}

static void path_row(const char *id, const char *label, char *buf, int cap, bool folder, UwFileKind kind) {
    ui_prop_begin(label);
    if (ui_text_input(id, buf, cap, folder ? "选择文件夹" : "选择文件")) save();
    if (ui_button_sized(ui_fmt("%s-b", id), ICON_FOLDER_OPEN, NULL, UI_BTN_SECONDARY, 30, 0)) {
        void *hw = E && E->win ? uw_window_hwnd(E->win) : NULL;
        if (folder) {
            char *p = uw_dialog_folder(hw, label);
            if (p) { snprintf(buf, (size_t)cap, "%s", p); uw_free(p); save(); }
        } else {
            char **ps = uw_dialog_open(hw, label, kind, false);
            if (ps) { snprintf(buf, (size_t)cap, "%s", ps[0]); uw_free_paths(ps); save(); }
        }
    }
    ui_prop_end();
}


/* ---- venue profiles ------------------------------------------------------------------------------------- */
static UwVenue g_venues[64];
static int g_venue_sel;
static char g_venue_orig[64];

static void venues_reload(const char *select_name) {
    g_nvenues = venue_list(g_venues, 64);
    g_venue_sel = 0;
    for (int i = 0; i < g_nvenues; i++) if (select_name && !strcmp(g_venues[i].name, select_name)) g_venue_sel = i;
    snprintf(g_venue_orig, sizeof g_venue_orig, "%s", g_nvenues ? g_venues[g_venue_sel].name : "");
}

static void venue_store(UwVenue *v) {
    if (strcmp(g_venue_orig, v->name) && g_venue_orig[0]) {
        venue_delete(g_venue_orig);
        if (!strcmp(g_settings.default_venue, g_venue_orig)) { snprintf(g_settings.default_venue, sizeof g_settings.default_venue, "%s", v->name); save(); }
    }
    venue_save(v, NULL, 0);
    snprintf(g_venue_orig, sizeof g_venue_orig, "%s", v->name);
}

typedef struct VenueDiag { UwVenue v; } VenueDiag;
static VenueDiag g_vdiag;
static void venue_diagram(UwRect r, void *u) {
    const UwVenue *v = &((VenueDiag *)u)->v;
    uidraw_rect(r, g_theme.dark ? uw_hex(0x0B0D11, 1) : uw_hex(0xEEF1F5, 1), ui_radius(ui_dp(8)));
    f32 pad = ui_dp(12);
    f32 aw = r.w - pad * 2, ah = r.h - pad * 2 - ui_dp(18);
    f32 sc = UW_MIN(aw / UW_MAX(v->canvas_w, 1), ah / UW_MAX(v->canvas_h, 1));
    f32 W = v->canvas_w * sc, H = v->canvas_h * sc;
    f32 x0 = r.x + (r.w - W) * 0.5f, y0 = r.y + pad;
    f32 xs[4] = { 0, (f32)v->split[0], (f32)v->split[1], (f32)v->canvas_w };
    UwColor cols[3] = { g_theme.wall_left, g_theme.wall_center, g_theme.wall_right };
    static const char *nm[3] = { "左墙", "中墙", "右墙" };
    for (int i = 0; i < 3; i++) {
        UwRect wr = { x0 + xs[i] * sc, y0, (xs[i + 1] - xs[i]) * sc, H };
        if (wr.w < 1) continue;
        uidraw_rect(wr, ui_alpha(cols[i], 0.22f), ui_radius(0));
        uidraw_border(wr, ui_alpha(cols[i], 0.85f), ui_radius(0), 1.5f);
        const char *lab = ui_fmt("%s %d", nm[i], (int)(xs[i + 1] - xs[i]));
        uidraw_text_box((UwRect){ wr.x, y0 + H + ui_dp(3), wr.w, ui_dp(16) }, FONT_MEDIUM, (int)ui_dp(10.5f), lab, -1, g_theme.text2, 1);
    }
    /* centre side areas */
    f32 cw = (f32)(v->split[1] - v->split[0]);
    f32 bw = v->bar_width > 0 ? (f32)v->bar_width : UW_MAX(0.0f, floorf((cw - v->canvas_h * 16.0f / 9.0f) * 0.5f));
    if (bw > 0 && bw < cw * 0.5f) {
        for (int k = 0; k < 2; k++) {
            f32 bx = x0 + (k == 0 ? v->split[0] + bw : v->split[1] - bw) * sc;
            for (f32 y = y0; y < y0 + H; y += ui_dp(5)) uidraw_rect((UwRect){ bx - 0.5f, y, 1, UW_MIN(ui_dp(2.5f), y0 + H - y) }, ui_alpha(g_theme.wall_center, 0.9f), ui_radius(0));
        }
    }
    /* safe margins */
    if (v->safe_margin > 0) {
        for (int i = 0; i < 3; i++) {
            f32 a = x0 + (xs[i] + v->safe_margin) * sc, b = x0 + (xs[i + 1] - v->safe_margin) * sc;
            if (b - a < 4) continue;
            uidraw_rect((UwRect){ a, y0 + 2, 1, H - 4 }, uw_rgba(1, 1, 1, 0.12f), ui_radius(0));
            uidraw_rect((UwRect){ b, y0 + 2, 1, H - 4 }, uw_rgba(1, 1, 1, 0.12f), ui_radius(0));
        }
    }
}

static void venue_num(const char *id, const char *label, int *v, int lo, int hi, bool *changed) {
    f32 f = (f32)*v;
    ui_prop_begin(label);
    if (ui_drag_float(id, &f, 1, (f32)lo, (f32)hi, "%.0f px")) { *v = (int)f; *changed = true; }
    ui_prop_end();
}

static void tab_venue(void) {
    if (g_nvenues < 0) venues_reload(g_settings.default_venue);
    section_title(ICON_RULER_DIMENSION_LINE, "场地配置",
                  "记录展厅固定不变的尺寸：画布、三面墙宽度、墙角安全边距、中墙两侧区域宽度。新建项目自动使用默认场地，模板会按场地尺寸自动调整。"
                  "每个场地保存为独立的 .uwvenue 配置文件，可以导出后在展示机上导入。");
    /* list */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6) } }) {
        for (int i = 0; i < g_nvenues; i++) {
            UwVenue *v = &g_venues[i];
            Clay_ElementId vid = ui_idi("venue", i);
            UiState vs = ui_interact(vid, true);
            if (vs.clicked) { g_venue_sel = i; snprintf(g_venue_orig, sizeof g_venue_orig, "%s", v->name); }
            bool sel = g_venue_sel == i;
            bool def = !strcmp(g_settings.default_venue, v->name) || (!g_settings.default_venue[0] && i == 0);
            char desc[128];
            venue_describe(v, desc, sizeof desc);
            CLAY({ .id = vid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(12, 10, 0, 0), .childGap = (uint16_t)ui_dp(10),
                                          .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_mix(g_theme.panel2, g_theme.panel3, vs.hover_t)), .cornerRadius = UI_RADIUS_ALL(9),
                   .border = { ui_cola(g_theme.accent, sel ? 0.6f : 0), { 1, 1, 1, 1, 0 } } }) {
                ui_icon(ICON_BUILDING_2, 15, sel ? g_theme.accent : g_theme.text2);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(1) }, .clip = { .horizontal = true } }) {
                    ui_text(v->name, FONT_MEDIUM, UI_FS_BODY, g_theme.text);
                    ui_text(desc, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
                if (E && venue_matches(E->proj, v)) ui_badge("当前项目", g_theme.panel3, g_theme.text2);
                if (def) ui_badge("默认", g_theme.accent_soft, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
            }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized("ven-new", ICON_PLUS, "新建场地", UI_BTN_ACCENT_SOFT, -1, 30)) {
                UwVenue v;
                venue_default_builtin(&v);
                snprintf(v.name, sizeof v.name, "新场地 %d", g_nvenues + 1);
                v.note[0] = 0;
                venue_save(&v, NULL, 0);
                venues_reload(v.name);
            }
            if (E && ui_button_sized("ven-from", ICON_COPY, "从当前项目创建", UI_BTN_SECONDARY, -1, 30)) {
                UwVenue v;
                venue_from_project(E->proj, &v);
                snprintf(v.name, sizeof v.name, "%s 的场地", E->proj->title && E->proj->title[0] ? E->proj->title : "当前项目");
                venue_save(&v, NULL, 0);
                venues_reload(v.name);
                ui_toast(UI_TOAST_SUCCESS, "已保存场地「%s」", v.name);
            }
            if (E && E->win && ui_button_sized("ven-adjust", ICON_RULER_DIMENSION_LINE, "全屏调整…", UI_BTN_SECONDARY, -1, 30)) venue_adjust_open();
            if (ui_button_sized("ven-imp", ICON_FILE_DOWN, "导入…", UI_BTN_SECONDARY, -1, 30)) {
                char **ps = uw_dialog_open(E && E->win ? uw_window_hwnd(E->win) : NULL, "导入场地配置", UW_FILES_VENUE, false);
                if (ps) {
                    UwVenue v;
                    if (venue_load(ps[0], &v)) { venue_save(&v, NULL, 0); venues_reload(v.name); ui_toast(UI_TOAST_SUCCESS, "已导入场地「%s」", v.name); }
                    else ui_toast(UI_TOAST_ERROR, "不是有效的场地配置文件");
                    uw_free_paths(ps);
                }
            }
        }
    }
    if (g_venue_sel < 0 || g_venue_sel >= g_nvenues) return;
    UwVenue *v = &g_venues[g_venue_sel];
    bool ch = false;
    ui_separator(false);
    ui_prop_begin("名称");
    if (ui_text_input("ven-name", v->name, sizeof v->name, "场地名称")) ch = v->name[0] != 0;
    ui_prop_end();
    venue_num("ven-cw", "画布宽度", &v->canvas_w, 640, 32768, &ch);
    venue_num("ven-ch", "画布高度", &v->canvas_h, 240, 8192, &ch);
    int lw = v->split[0], rw = v->canvas_w - v->split[1];
    bool sch = false;
    venue_num("ven-lw", "左墙宽度", &lw, 0, v->canvas_w, &sch);
    venue_num("ven-rw", "右墙宽度", &rw, 0, v->canvas_w, &sch);
    if (sch) {
        lw = UW_CLAMP(lw, 0, v->canvas_w);
        rw = UW_CLAMP(rw, 0, v->canvas_w - lw);
        v->split[0] = lw;
        v->split[1] = v->canvas_w - rw;
        ch = true;
    }
    if (v->split[1] > v->canvas_w || v->split[0] > v->split[1]) { v->split[0] = UW_MIN(v->split[0], v->canvas_w); v->split[1] = UW_CLAMP(v->split[1], v->split[0], v->canvas_w); }
    ui_prop_begin("中墙宽度");
    ui_text(ui_fmt("%d px（画布宽度 − 左墙 − 右墙）", v->split[1] - v->split[0]), FONT_REGULAR, UI_FS_BODY, g_theme.text2);
    ui_prop_end();
    venue_num("ven-sm", "墙角安全边距", &v->safe_margin, 0, 2000, &ch);
    bool aut = v->bar_width <= 0;
    if (toggle_row("ven-bar-auto", "中墙两侧区域宽度自动", "自动 = 填满视频画面框左右两边的空间（随视频比例和画面框变化）", &aut)) { v->bar_width = aut ? 0 : 960; ch = true; }
    if (!aut) venue_num("ven-bw", "两侧区域宽度", &v->bar_width, 1, (v->split[1] - v->split[0]) / 2, &ch);
    ui_prop_begin("备注");
    if (ui_text_input("ven-note", v->note, sizeof v->note, "例如：四台投影融合，左右墙各 1920")) ch = true;
    ui_prop_end();
    g_vdiag.v = *v;
    ui_custom(CLAY_ID("ven-diag"), (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(120)) }, venue_diagram, &g_vdiag);
    if (ch) venue_store(v);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (E && ui_button("ven-apply", ICON_CHECK, "应用到当前项目", UI_BTN_PRIMARY)) {
            editor_apply_venue(v);
            ui_toast(UI_TOAST_SUCCESS, "已按场地「%s」调整当前项目", v->name);
        }
        if (strcmp(g_settings.default_venue, v->name) && ui_button("ven-def", ICON_STAR, "设为默认", UI_BTN_SECONDARY)) {
            snprintf(g_settings.default_venue, sizeof g_settings.default_venue, "%s", v->name);
            save();
        }
        ui_spacer();
        if (ui_icon_button("ven-exp", ICON_FILE_UP, "导出为 .uwvenue 文件", false)) {
            char *path = uw_dialog_save(E && E->win ? uw_window_hwnd(E->win) : NULL, "导出场地配置", UW_FILES_VENUE, ui_fmt("%s.uwvenue", v->name));
            if (path) { if (venue_save_to(v, path)) ui_toast(UI_TOAST_SUCCESS, "已导出"); uw_free(path); }
        }
        if (g_nvenues > 1 && ui_icon_button("ven-del", ICON_TRASH_2, "删除这个场地", false)) {
            venue_delete(v->name);
            venues_reload(g_settings.default_venue);
        }
    }
}

/* ---- tabs ------------------------------------------------------------------------------------------ */
static void tab_output(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_MONITOR, "播放输出", "全屏播放时使用的显示器与声音设备。展示机通常会被自动识别为一块 7680×1080 的超宽屏。");
    UwMonitor mons[16];
    int n = uw_monitors(mons, 16);
    int uw = uw_monitor_pick_ultrawide(mons, n);
    const char *items[17];
    items[0] = uw >= 0 ? ui_fmt("自动（%s %d×%d）", mons[uw].name + 4, mons[uw].w, mons[uw].h) : "自动（未发现超宽屏，使用窗口）";
    for (int i = 0; i < n; i++) items[i + 1] = ui_fmt("%s · %d×%d @%dHz%s", mons[i].name + 4, mons[i].w, mons[i].h, mons[i].refresh, mons[i].primary ? " · 主屏" : "");
    int cur = s->monitor + 1;
    ui_prop_begin("显示器");
    if (ui_dropdown("set-mon", &cur, items, n + 1)) { s->monitor = cur - 1; save(); }
    ui_prop_end();
    if (toggle_row("set-rect", "自定义输出区域", "用于多块显示器拼接、或融合器需要偏移输出的场合", &s->custom_rect)) save();
    if (s->custom_rect) {
        f32 r[4] = { (f32)s->rect[0], (f32)s->rect[1], (f32)s->rect[2], (f32)s->rect[3] };
        static const char *lb[] = { "X %.0f", "Y %.0f", "宽 %.0f", "高 %.0f" };
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            for (int i = 0; i < 4; i++) if (ui_drag_float(ui_fmt("set-r%d", i), &r[i], 1, -20000, 20000, lb[i])) { s->rect[i] = (int)r[i]; save(); }
        }
    }
    UwAudioDevice dev[32];
    int nd = audio_out_list(dev, 32);
    const char *ditems[33];
    ditems[0] = "系统默认设备";
    int dcur = 0;
    for (int i = 0; i < nd; i++) { ditems[i + 1] = ui_str(dev[i].name).chars; if (!strcmp(dev[i].name, s->audio_device)) dcur = i + 1; }
    ui_prop_begin("声音输出");
    if (ui_dropdown("set-aud", &dcur, ditems, nd + 1)) { snprintf(s->audio_device, sizeof s->audio_device, "%s", dcur ? dev[dcur - 1].name : ""); save(); }
    ui_prop_end();
    if (toggle_row("set-hw", "显卡硬件解码", "建议开启；个别老旧驱动出现花屏时可关闭", &s->hw_decode)) { media_set_hw_allowed(s->hw_decode); save(); }
}

/* 开机自动播放: shown in the settings of the editor (展厅模式 tab) and of the play mode */
void settings_autoplay_section(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_POWER, "开机自动播放",
                  "电脑开机登录后，自动全屏播放指定的视频、.uwv 项目，或一个文件夹里的全部视频（按文件名顺序）。\n"
                  "和「开机自动进入展厅模式」二选一：打开一个会关掉另一个。");
    bool on = s->autoplay_on;
    if (toggle_row("ap-on", "开机后自动播放", "写入当前用户的开机启动项（无需管理员权限）", &on)) {
        if (sys_set_autostart_mode(on ? 2 : 0)) {
            bool was_kiosk = s->autostart;
            s->autoplay_on = on;
            if (on) s->autostart = false;
            ui_toast(UI_TOAST_SUCCESS, on ? (was_kiosk ? "已设置开机自动播放（替代了开机进入展厅模式）" : "已设置开机自动播放") : "已取消开机自动播放");
        } else ui_toast(UI_TOAST_ERROR, "设置开机启动失败");
    }
    ui_prop_begin("播放内容");
    if (ui_text_input("ap-path", s->autoplay_path, sizeof s->autoplay_path, "视频 / 项目文件，或文件夹")) save();
    void *hw = E && E->win ? uw_window_hwnd(E->win) : NULL;
    if (ui_button_sized("ap-file", ICON_FILE_VIDEO, NULL, UI_BTN_SECONDARY, 30, 0)) {
        char **ps = uw_dialog_open(hw, "选择开机播放的文件", UW_FILES_PLAYABLE, false);
        if (ps && uw_vec_len(ps)) { snprintf(s->autoplay_path, sizeof s->autoplay_path, "%s", ps[0]); save(); }
        uw_free_paths(ps);
    }
    ui_tooltip_for(ui_id("ap-file"), "选择一个文件");
    if (ui_button_sized("ap-dir", ICON_FOLDER_OPEN, NULL, UI_BTN_SECONDARY, 30, 0)) {
        char *p = uw_dialog_folder(hw, "选择开机播放的文件夹");
        if (p) { snprintf(s->autoplay_path, sizeof s->autoplay_path, "%s", p); uw_free(p); save(); }
    }
    ui_tooltip_for(ui_id("ap-dir"), "选择一个文件夹（播放里面的全部视频和项目）");
    ui_prop_end();
    if (s->autoplay_on && !s->autoplay_path[0]) ui_text("还没有选择要播放的文件或文件夹", FONT_REGULAR, UI_FS_SMALL, g_theme.warning);
    else if (s->autoplay_path[0] && !uw_file_exists(s->autoplay_path) && !uw_dir_exists(s->autoplay_path))
        ui_text("找不到这个文件或文件夹（U 盘或网络盘要在开机时能访问到）", FONT_REGULAR, UI_FS_SMALL, g_theme.warning);
    {
        static const char *opts[] = { "列表循环", "单个循环" };
        ui_prop_help("列表循环：按顺序播放全部文件，播完回到第一个。单个循环：只反复播放第一个文件。");
        ui_prop_begin("循环方式");
        if (ui_segmented("ap-rep", &s->autoplay_repeat, opts, NULL, 2)) save();
        ui_prop_end();
    }
    if (toggle_row("ap-mute", "静音播放", "开机自动播放时不出声（播放中按 M 可以临时打开声音）", &s->autoplay_mute)) save();
}

static void tab_kiosk(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_POWER, "展厅模式", "开机后自动全屏播放指定项目；程序意外退出会在 2 秒内自动重启。按住 Esc 2 秒可退出展厅模式。");
    path_row("set-kp", "播放项目", s->kiosk_project, sizeof s->kiosk_project, false, UW_FILES_PROJECT);
    path_row("set-lib", "项目库", s->library_dir, sizeof s->library_dir, true, UW_FILES_ANY);
    bool on = s->autostart;
    if (toggle_row("set-auto", "开机自动进入展厅模式", "写入当前用户的开机启动项（无需管理员权限）。和「开机自动播放」二选一。", &on)) {
        if (sys_set_autostart(on)) {
            bool was_ap = s->autoplay_on;
            s->autostart = on;
            if (on) s->autoplay_on = false;
            ui_toast(UI_TOAST_SUCCESS, on ? (was_ap ? "已设置开机进入展厅模式（替代了开机自动播放）" : "已设置开机进入展厅模式") : "已取消开机进入展厅模式");
        } else ui_toast(UI_TOAST_ERROR, "设置开机启动失败");
    }
    bool reg = sys_file_assoc_registered();
    bool elsewhere = reg && sys_file_assoc_elsewhere();
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
            ui_text("双击 .uwv 文件用这个程序打开", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            if (elsewhere) {
                char *t = sys_file_assoc_target();
                ui_paragraph("set-assoc-where", ui_fmt("现在关联到另一份程序：%s", t ? t : "?"), FONT_REGULAR, UI_FS_SMALL, g_theme.warning, 1.4f);
                uw_free(t);
            } else ui_text(reg ? "已关联到这个版本 · 右键菜单含「全屏播放」「在编辑器中打开」" : "尚未关联", FONT_REGULAR, UI_FS_SMALL, reg ? g_theme.success : g_theme.text3);
        }
        if (ui_button("set-assoc", ICON_FILE_CHECK, elsewhere ? "改为这个版本" : reg ? "重新关联" : "关联文件", elsewhere ? UI_BTN_PRIMARY : UI_BTN_SECONDARY)) {
            if (sys_register_file_assoc()) ui_toast(UI_TOAST_SUCCESS, "已关联 .uwv 文件到这个版本");
            else ui_toast(UI_TOAST_ERROR, "关联失败");
        }
    }
    {
        static const char *opts[] = { "每次询问", "播放", "编辑" };
        ui_prop_help("双击或拖到程序图标上打开 .uwv 文件时进入哪种模式。“每次询问”会先让你选择编辑还是播放。");
        ui_prop_begin("直接打开 .uwv 时");
        if (ui_segmented("set-fopen", &s->file_open_mode, opts, NULL, 3)) settings_save();
        ui_prop_end();
    }
    ui_separator(false);
    settings_autoplay_section();
    ui_separator(false);
    if (ui_button_sized("set-kiosk-now", ICON_PLAY, "立即进入展厅模式", UI_BTN_PRIMARY, -1, 34)) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        uw_shell_open(exe, L"--kiosk");
    }
}

static void fmt_hm(int m, char out[8]) { snprintf(out, 8, "%02d:%02d", (m / 60) % 24, m % 60); }
static int parse_hm(const char *s) { int h = 0, m = 0; if (sscanf(s, "%d:%d", &h, &m) < 1) return -1; return UW_CLAMP(h, 0, 24) * 60 + UW_CLAMP(m, 0, 59); }

static void tab_schedule(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_CALENDAR_CLOCK, "定时播放计划", "在展厅模式下按星期和时间段自动切换项目或黑屏待机。时间段可以跨午夜（如 22:00–06:00）。");
    if (toggle_row("set-sch", "启用定时计划", NULL, &s->sched_enabled)) save();
    static const char *acts[] = { "播放项目", "黑屏待机" };
    int da = s->sched_default == SCHED_PLAY ? 0 : 1;
    ui_prop_begin("其余时间");
    if (ui_dropdown("set-sch-def", &da, acts, 2)) { s->sched_default = da == 0 ? SCHED_PLAY : SCHED_STANDBY; save(); }
    ui_prop_end();
    if (s->sched_default == SCHED_PLAY)
        path_row("set-sch-dp", "默认项目", s->sched_default_project, sizeof s->sched_default_project, false, UW_FILES_PROJECT);
    if (!g_time_init) {
        for (int i = 0; i < s->nrules; i++) { fmt_hm(s->rules[i].start_min, g_time_buf[i][0]); fmt_hm(s->rules[i].end_min, g_time_buf[i][1]); }
        g_time_init = true;
    }
    static const char *dn[] = { "一", "二", "三", "四", "五", "六", "日" };
    for (int i = 0; i < s->nrules; i++) {
        SchedRule *r = &s->rules[i];
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD_ALL(10), .childGap = (uint16_t)ui_dp(8) },
               .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(10), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(4), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                if (ui_toggle(ui_fmt("rul-en-%d", i), &r->enabled)) save();
                ui_spacer_px(6);
                for (int d = 0; d < 7; d++) {
                    bool on = (r->days >> d) & 1;
                    Clay_ElementId did = ui_idi(ui_fmt("rul-d-%d", i), d);
                    UiState ds = ui_interact(did, true);
                    if (ds.clicked) { r->days ^= (u8)(1 << d); save(); }
                    CLAY({ .id = did, .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(26)), CLAY_SIZING_FIXED(ui_dp(26)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = ui_col(on ? g_theme.accent : ui_mix(g_theme.panel3, g_theme.border_strong, ds.hover_t)), .cornerRadius = UI_RADIUS_ALL(13) }) {
                        ui_text(dn[d], FONT_MEDIUM, UI_FS_SMALL, on ? g_theme.accent_text : g_theme.text2);
                    }
                }
                ui_spacer();
                if (ui_icon_button(ui_fmt("rul-del-%d", i), ICON_TRASH_2, "删除规则", false)) {
                    memmove(&s->rules[i], &s->rules[i + 1], sizeof(SchedRule) * (size_t)(s->nrules - i - 1));
                    s->nrules--;
                    g_time_init = false;
                    save();
                    break;
                }
            }
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(74)), UI_FIT } } }) {
                    if (ui_text_input(ui_fmt("rul-s-%d", i), g_time_buf[i][0], 8, "09:00")) { int v = parse_hm(g_time_buf[i][0]); if (v >= 0) { r->start_min = v; save(); } }
                }
                ui_text("至", FONT_REGULAR, UI_FS_BODY, g_theme.text3);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(74)), UI_FIT } } }) {
                    if (ui_text_input(ui_fmt("rul-e-%d", i), g_time_buf[i][1], 8, "18:00")) { int v = parse_hm(g_time_buf[i][1]); if (v >= 0) { r->end_min = v; save(); } }
                }
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(110)), UI_FIT } } }) {
                    int a = r->action == SCHED_PLAY ? 0 : 1;
                    if (ui_dropdown(ui_fmt("rul-a-%d", i), &a, acts, 2)) { r->action = a == 0 ? SCHED_PLAY : SCHED_STANDBY; save(); }
                }
            }
            if (r->action == SCHED_PLAY) path_row(ui_fmt("rul-p-%d", i), "项目", r->project, sizeof r->project, false, UW_FILES_PROJECT);
        }
    }
    if (s->nrules < MAX_RULES && ui_button_sized("rul-add", ICON_PLUS, "添加时间段", UI_BTN_ACCENT_SOFT, -1, 32)) {
        SchedRule *r = &s->rules[s->nrules++];
        memset(r, 0, sizeof *r);
        r->enabled = true;
        r->days = 0x1F;
        r->start_min = 9 * 60;
        r->end_min = 18 * 60;
        r->action = SCHED_PLAY;
        g_time_init = false;
        save();
    }
}

typedef struct QrData { u8 qr[qrcodegen_BUFFER_LEN_MAX]; bool ok; } QrData;
static QrData g_qr;
static char g_qr_text[128];
static void qr_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    uidraw_rect(r, uw_hex(0xFFFFFF, 1), ui_radius(ui_dp(8)));
    if (!g_qr.ok) return;
    int n = qrcodegen_getSize(g_qr.qr);
    f32 m = ui_dp(10);
    f32 cell = floorf((r.w - m * 2) / n);
    f32 ox = r.x + (r.w - cell * n) * 0.5f, oy = r.y + (r.h - cell * n) * 0.5f;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (qrcodegen_getModule(g_qr.qr, x, y)) uidraw_rect((UwRect){ ox + x * cell, oy + y * cell, cell, cell }, uw_hex(0x0E1014, 1), ui_radius(0));
}

static void tab_remote(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_WIFI, "局域网遥控", "用同一局域网内的手机或平板浏览器控制展厅播放：播放/暂停、切换片段与项目、音量、黑屏待机、测试图。仅在展厅模式下生效。");
    if (toggle_row("set-rm", "启用局域网遥控", NULL, &s->remote_enabled)) save();
    f32 port = (f32)s->remote_port;
    ui_prop_begin("端口");
    if (ui_drag_float("set-rm-port", &port, 1, 1024, 65535, "%.0f")) { s->remote_port = (int)port; save(); }
    ui_prop_end();
    ui_prop_begin("PIN 码");
    if (ui_text_input("set-rm-pin", s->remote_pin, sizeof s->remote_pin, "4~12 位数字")) save();
    ui_prop_end();
    if (s->remote_enabled && strlen(s->remote_pin) < 4)
        ui_text("请设置至少 4 位 PIN 码，否则遥控不会启动", FONT_REGULAR, UI_FS_SMALL, g_theme.warning);
    char ip[64];
    remote_lan_ip(ip, sizeof ip);
    char url[128];
    snprintf(url, sizeof url, "http://%s:%d/", ip[0] ? ip : "本机IP", s->remote_port);
    if (strcmp(url, g_qr_text)) {
        snprintf(g_qr_text, sizeof g_qr_text, "%s", url);
        u8 tmp[qrcodegen_BUFFER_LEN_MAX];
        g_qr.ok = qrcodegen_encodeText(url, tmp, g_qr.qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true);
    }
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(16), .padding = UI_PAD(0, 0, 6, 0) } }) {
        ui_custom(CLAY_ID("set-qr"), (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(150)), CLAY_SIZING_FIXED(ui_dp(150)) }, qr_draw, NULL);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
            CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_text("手机扫码或在浏览器输入", FONT_REGULAR, UI_FS_LABEL, g_theme.text2);
                ui_help("set-rm-note", "首次启动时 Windows 防火墙可能弹窗询问，请允许「专用网络」访问。\n展厅电脑建议使用有线网口，并与手机连接同一路由器。");
            }
            ui_text(url, FONT_SEMIBOLD, UI_FS_H2, g_theme.text);
        }
    }
}

/* ---- AI providers ------------------------------------------------------------------------------------------ */
typedef struct Preset { const char *name; const char *url; const char *model; bool reasoning; } Preset;
static const Preset k_presets[] = {
    { "DeepSeek 官方", "https://api.deepseek.com", "deepseek-flash", true },
    { "硅基流动 SiliconFlow", "https://api.siliconflow.cn/v1", "", false },
    { "阿里云百炼", "https://dashscope.aliyuncs.com/compatible-mode/v1", "", false },
    { "火山方舟", "https://ark.cn-beijing.volces.com/api/v3", "", false },
    { "Moonshot Kimi", "https://api.moonshot.cn/v1", "", false },
    { "智谱 GLM", "https://open.bigmodel.cn/api/paas/v4", "", false },
    { "OpenRouter", "https://openrouter.ai/api/v1", "", false },
    { "Ollama 本地", "http://localhost:11434/v1", "", false },
    { "自定义 (OpenAI 兼容)", "", "", false },
};

static void add_provider(int preset) {
    AppSettings *s = &g_settings;
    if (s->nproviders >= MAX_PROVIDERS) return;
    AiProvider *p = &s->providers[s->nproviders];
    memset(p, 0, sizeof *p);
    const Preset *pr = &k_presets[preset];
    snprintf(p->id, sizeof p->id, "p%u", (unsigned)(GetTickCount() & 0xFFFFFF));
    snprintf(p->name, sizeof p->name, "%s", pr->name);
    snprintf(p->base_url, sizeof p->base_url, "%s", pr->url);
    snprintf(p->model, sizeof p->model, "%s", pr->model);
    if (pr->model[0]) { snprintf(p->models[0], 96, "%s", pr->model); p->nmodels = 1; }
    if (preset == 0) { snprintf(p->models[1], 96, "deepseek-v4-pro"); p->nmodels = 2; }
    p->reasoning = pr->reasoning;
    p->temperature = 0.3f;
    p->max_tokens = 4096;
    p->supports_tools = true;
    p->timeout_s = 120;
    g_prov_sel = s->nproviders++;
    g_key_edit = true;
    g_key_buf[0] = 0;
    save();
}

static void tab_ai(void) {
    AppSettings *s = &g_settings;
    section_title(ICON_BOT, "AI 助手", "AI 通过软件内置的专用接口理解并执行你的需求。支持 DeepSeek 官方，以及任何 OpenAI 兼容接口的第三方或本地模型。API Key 使用 Windows 数据保护加密保存在本机，不会写入项目文件。");
    /* provider list */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
        for (int i = 0; i < s->nproviders; i++) {
            AiProvider *p = &s->providers[i];
            Clay_ElementId pid = ui_idi("prov", i);
            UiState ps = ui_interact(pid, true);
            if (ps.clicked) { g_prov_sel = i; g_key_edit = false; g_test_msg[0] = 0; }
            bool sel = g_prov_sel == i;
            CLAY({ .id = pid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(12, 10, 0, 0), .childGap = (uint16_t)ui_dp(10),
                                          .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_mix(g_theme.panel2, g_theme.panel3, ps.hover_t)), .cornerRadius = UI_RADIUS_ALL(9),
                   .border = { ui_cola(g_theme.accent, sel ? 0.6f : 0), { 1, 1, 1, 1, 0 } } }) {
                ui_icon(strstr(p->base_url, "localhost") ? ICON_SERVER : ICON_GLOBE, 15, sel ? g_theme.accent : g_theme.text2);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(1) }, .clip = { .horizontal = true } }) {
                    ui_text(p->name, FONT_MEDIUM, UI_FS_BODY, g_theme.text);
                    ui_text(ui_fmt("%s · %s", p->model[0] ? p->model : "未选择模型", p->api_key[0] || strstr(p->base_url, "localhost") ? "已配置 Key" : "未填写 Key"),
                            FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
                if (i == s->active_provider) ui_badge("当前使用", g_theme.accent_soft, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
            }
        }
        Clay_ElementId add_id = CLAY_ID("prov-add");
        if (ui_button_sized("prov-add", ICON_PLUS, "添加供应商", UI_BTN_ACCENT_SOFT, -1, 32)) ui_popup_open("prov-presets");
        if (ui_popup_begin("prov-presets", add_id, 280)) {
            for (int i = 0; i < (int)UW_ARRAY_COUNT(k_presets); i++)
                if (ui_menu_item(ui_fmt("pp-%d", i), i == 0 ? ICON_SPARKLES : ICON_GLOBE, k_presets[i].name, NULL, true)) add_provider(i);
            ui_popup_end();
        }
    }
    if (g_prov_sel < 0 || g_prov_sel >= s->nproviders) return;
    AiProvider *p = &s->providers[g_prov_sel];
    ui_separator(false);
    ui_prop_begin("名称");
    if (ui_text_input("prv-name", p->name, sizeof p->name, "供应商名称")) save();
    ui_prop_end();
    ui_prop_begin("Base URL");
    if (ui_text_input("prv-url", p->base_url, sizeof p->base_url, "https://api.example.com/v1")) save();
    ui_prop_end();
    ui_prop_begin("API Key");
    if (g_key_edit) {
        ui_text_input("prv-key", g_key_buf, sizeof g_key_buf, "粘贴 API Key (sk-...)");
        if (ui_button_sized("prv-key-ok", ICON_CHECK, NULL, UI_BTN_PRIMARY, 30, 0)) {
            snprintf(p->api_key, sizeof p->api_key, "%s", g_key_buf);
            SecureZeroMemory(g_key_buf, sizeof g_key_buf);
            g_key_edit = false;
            save();
        }
    } else {
        size_t L = strlen(p->api_key);
        const char *masked = L ? ui_fmt("%.3s••••••••%s", p->api_key, L > 4 ? p->api_key + L - 4 : "") : "未填写";
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(UI_CTRL_H)) }, .padding = UI_PAD(10, 10, 0, 0), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(g_theme.input), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
            ui_text(masked, FONT_MEDIUM, UI_FS_BODY, L ? g_theme.text : g_theme.text3);
        }
        if (ui_button("prv-key-edit", NULL, L ? "修改" : "填写", UI_BTN_SECONDARY)) { g_key_edit = true; g_key_buf[0] = 0; }
    }
    ui_prop_end();
    /* model */
    const char *mitems[17];
    int mcur = -1;
    for (int i = 0; i < p->nmodels; i++) { mitems[i] = p->models[i]; if (!strcmp(p->models[i], p->model)) mcur = i; }
    ui_prop_begin("模型");
    if (p->nmodels > 0) {
        if (mcur < 0) mcur = 0;
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            if (ui_dropdown("prv-model", &mcur, mitems, p->nmodels)) { snprintf(p->model, sizeof p->model, "%s", p->models[mcur]); save(); }
        }
    } else {
        if (ui_text_input("prv-model-t", p->model, sizeof p->model, "模型名称，或点击右侧获取列表")) save();
    }
    if (ui_icon_button("prv-models", ICON_REFRESH_CW, "从服务器获取模型列表", false) && !g_testing) {
        ai_test_start(p, true);
        g_testing = true;
        snprintf(g_test_msg, sizeof g_test_msg, "正在获取模型列表…");
    }
    ui_prop_end();
    if (p->nmodels > 0) {
        ui_prop_begin("手动模型");
        if (ui_text_input("prv-model-t2", p->model, sizeof p->model, "也可直接输入模型名称")) save();
        ui_prop_end();
    }
    if (!strncmp(p->base_url, "https://api.deepseek.com", 24)) {
        static const char *th[] = { "默认 (开启)", "开启", "关闭" };
        ui_prop_begin("思考模式");
        if (ui_segmented("prv-think", &p->thinking, th, NULL, 3)) save();
        ui_prop_end();
    }
    ui_prop_begin("代理");
    if (ui_text_input("prv-proxy", p->proxy, sizeof p->proxy, "留空使用系统代理，如 127.0.0.1:7890")) save();
    ui_prop_end();
    {
        f32 t = (f32)p->timeout_s;
        ui_prop_begin("超时");
        if (ui_drag_float("prv-timeout", &t, 1, 10, 600, "%.0f 秒")) { p->timeout_s = (int)t; save(); }
        ui_prop_end();
    }
    /* test */
    bool done_ok;
    char models[16][96];
    int nm = 0;
    if (g_testing && ai_test_poll(&done_ok, g_test_msg, sizeof g_test_msg, models, &nm)) {
        g_testing = false;
        g_test_ok = done_ok;
        if (done_ok && nm > 0) {
            p->nmodels = nm;
            memcpy(p->models, models, sizeof p->models);
            bool found = false;
            for (int i = 0; i < nm; i++) if (!strcmp(models[i], p->model)) found = true;
            if (!found) snprintf(p->model, sizeof p->model, "%s", models[0]);
            save();
        }
    }
    if (g_testing) ui_request_redraw();
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (ui_button("prv-test", ICON_PLUG, g_testing ? "测试中…" : "测试连接", UI_BTN_SECONDARY) && !g_testing) {
            ai_test_start(p, false);
            g_testing = true;
            snprintf(g_test_msg, sizeof g_test_msg, "正在连接…");
        }
        if (g_prov_sel != s->active_provider && ui_button("prv-use", ICON_CHECK, "设为当前", UI_BTN_PRIMARY)) { s->active_provider = g_prov_sel; save(); }
        ui_spacer();
        if (s->nproviders > 1 && ui_button("prv-del", ICON_TRASH_2, "删除", UI_BTN_DANGER)) {
            memmove(&s->providers[g_prov_sel], &s->providers[g_prov_sel + 1], sizeof(AiProvider) * (size_t)(s->nproviders - g_prov_sel - 1));
            s->nproviders--;
            if (s->active_provider >= s->nproviders) s->active_provider = 0;
            g_prov_sel = s->active_provider;
            save();
        }
    }
    if (g_test_msg[0]) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8) },
               .backgroundColor = ui_col(g_testing ? g_theme.panel2 : g_test_ok ? ui_alpha(g_theme.success, 0.12f) : g_theme.danger_soft), .cornerRadius = UI_RADIUS_ALL(8) }) {
            ui_icon(g_testing ? ICON_LOADER_CIRCLE : g_test_ok ? ICON_CIRCLE_CHECK : ICON_CIRCLE_X, 14, g_testing ? g_theme.accent : g_test_ok ? g_theme.success : g_theme.danger);
            ui_paragraph("prv-test-msg", g_test_msg, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
        }
    }
    ui_separator(false);
    static const char *cm[] = { "手动审批", "自动审批", "无需审批" };
    static const char *cm_desc[] = {
        "AI 的每一个修改操作都会先显示在对话中，由你点「允许」后才执行；只读查询不需要审批。",
        "常规编辑（布局、文字、配色、动画、播放列表）直接执行；保存、删除素材、导出、全屏播放、开机自启、定时计划、遥控等系统级操作需要你批准。推荐。",
        "AI 的所有操作都直接执行，适合熟练用户；每一轮修改仍可在对话中一键撤销。",
    };
    int seg = 2 - UW_CLAMP(s->ai_confirm_mode, 0, 2);
    ui_prop_help(ui_fmt("%s：%s\n%s：%s\n%s：%s", cm[0], cm_desc[0], cm[1], cm_desc[1], cm[2], cm_desc[2]));
    ui_prop_begin("审批模式");
    if (ui_segmented("ai-cm", &seg, cm, NULL, 3)) { s->ai_confirm_mode = 2 - seg; save(); }
    ui_prop_end();
    f32 steps = (f32)s->ai_max_steps;
    ui_prop_begin("单轮步数上限");
    if (ui_drag_float("ai-steps", &steps, 0.2f, 4, 100, "%.0f 步")) { s->ai_max_steps = (int)steps; save(); }
    ui_prop_end();
    ui_prop_help("AI 看懂主视频、截图查看效果时用来看画面的模型（需要支持图片输入）。\nDeepSeek 用 deepseek-flash；deepseek-v4-pro 不能看图。\n"
                 "画面截图会发送给当前供应商；讲话和画面文字在本机识别（见「本地 AI 组件」）。");
    ui_prop_begin("看图模型");
    if (ui_text_input("ai-vmodel", s->ai_vision_model, sizeof s->ai_vision_model, "deepseek-flash")) save();
    ui_prop_end();
}

/* ---- local AI components ------------------------------------------------------------------------------------- */
static int g_comp_license = -1;     /* component waiting for the user to accept its licence before downloading */

static void open_url(const char *u) {
    wchar_t *w = uw_utf8_to_wide(u);
    uw_shell_open(w, NULL);
    uw_free(w);
}

static void comp_card(CompId c) {
    CompView v;
    comp_view(c, &v);
    if (v.busy) ui_request_redraw();
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6), .padding = UI_PAD(14, 14, 12, 12) },
           .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(10), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(c == COMP_RUNTIME ? ICON_CPU : c == COMP_ASR ? ICON_AUDIO_LINES : c == COMP_MATTING ? ICON_ERASER : ICON_SCAN_TEXT, 16, g_theme.accent);
            ui_text(v.title, FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
            ui_spacer();
            if (v.status == COMP_READY)
                ui_badge(v.bundled ? "已安装 · 随软件附带" : "已安装", ui_alpha(g_theme.success, 0.15f), g_theme.success);
            else if (v.status == COMP_PARTIAL) ui_badge("不完整", ui_alpha(g_theme.warning, 0.18f), g_theme.warning);
            else ui_badge("未安装", g_theme.panel3, g_theme.text2);
        }
        ui_paragraph(ui_fmt("cmp-desc-%d", c), v.desc, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.45f);
        ui_paragraph(ui_fmt("cmp-src-%d", c), ui_fmt("大小 %.1f MB · 已有 %.1f MB · 来源：%s", v.total_bytes / 1048576.0, v.installed_bytes / 1048576.0, v.source),
                     FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
        Clay_ElementId lid = ui_idi("cmp-lic", c);
        UiState ls = ui_interact(lid, true);
        if (ls.clicked) open_url(v.license_url);
        if (ls.hovered) ui_set_cursor(2);
        CLAY({ .id = lid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(4) } }) {
            ui_paragraph(ui_fmt("cmp-lict-%d", c), ui_fmt("许可：%s  ↗", v.license), FONT_REGULAR, UI_FS_SMALL, ls.hovered ? g_theme.accent : g_theme.text3, 1.4f);
        }
        if (v.busy) {
            ui_progress(v.progress);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                ui_icon(ICON_LOADER_CIRCLE, 13, g_theme.accent);
                ui_text(ui_fmt("%s  %.0f%%", v.message, v.progress * 100), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                ui_spacer();
                if (ui_button_sized(ui_fmt("cmp-cancel-%d", c), ICON_X, "取消", UI_BTN_SECONDARY, 0, 28)) comp_cancel(c);
            }
        } else {
            if (v.message[0])   /* the row must span the card: a paragraph in a fit-width row wraps after every character */
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_TOP } } }) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(14)), UI_FIT }, .padding = UI_PAD(0, 0, 2, 0) } }) {
                        ui_icon(v.last_ok ? ICON_CIRCLE_CHECK : ICON_CIRCLE_ALERT, 13, v.last_ok ? g_theme.success : g_theme.warning);
                    }
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                        ui_paragraph(ui_fmt("cmp-msg-%d", c), v.message, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
                    }
                }
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                if (v.status != COMP_READY) {
                    const char *lab = v.status == COMP_PARTIAL ? "补齐下载" : "下载";
                    if (ui_button_sized(ui_fmt("cmp-dl-%d", c), ICON_DOWNLOAD, lab, UI_BTN_PRIMARY, 0, 30)) {
                        if (c == COMP_ASR) g_comp_license = c;          /* FunASR licence: ask first (inline - settings is the one modal) */
                        else comp_install_start(c);
                    }
                }
                if (ui_button_sized(ui_fmt("cmp-impd-%d", c), ICON_FOLDER_INPUT, "从文件夹导入", UI_BTN_SECONDARY, 0, 30)) {
                    char *dir = uw_dialog_folder(NULL, "选择包含模型文件的文件夹");
                    if (dir) { comp_import_start(c, dir); uw_free(dir); }
                }
                if (c != COMP_OCR && c != COMP_MATTING && ui_button_sized(ui_fmt("cmp-impa-%d", c), ICON_FILE_ARCHIVE, "导入压缩包", UI_BTN_SECONDARY, 0, 30)) {
                    char **f = uw_dialog_open(NULL, "选择官方发布的 .tar.bz2 压缩包", UW_FILES_ANY, false);
                    if (f && uw_vec_len(f)) comp_import_start(c, f[0]);
                    if (f) uw_free_paths(f);
                }
                ui_spacer();
                if (v.status != COMP_MISSING) {
                    if (ui_icon_button(ui_fmt("cmp-ver-%d", c), ICON_SHIELD_CHECK, "校验文件完整性", false)) comp_verify_start(c);
                    if (ui_icon_button(ui_fmt("cmp-dir-%d", c), ICON_FOLDER_OPEN, "打开文件夹", false)) { char *d = comp_dir(c); open_url(d); uw_free(d); }
                    if (!(v.bundled && c == COMP_RUNTIME) && ui_icon_button(ui_fmt("cmp-del-%d", c), ICON_TRASH_2, "删除", false)) {
                        char err[160];
                        comp_delete(c, err, sizeof err);
                    }
                }
            }
            if (g_comp_license == (int)c) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8), .padding = UI_PAD(12, 12, 10, 10) },
                       .backgroundColor = ui_col(g_theme.accent_soft), .cornerRadius = UI_RADIUS_ALL(8) }) {
                    ui_text("下载前请确认许可", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text);
                    ui_paragraph("cmp-lic-body",
                                 "SenseVoiceSmall 由 FunAudioLLM（阿里巴巴通义实验室）发布，使用《FunASR 模型开源许可协议 1.1》：可以使用、复制、修改和分享，须注明来源与作者；"
                                 "协议中注明模型“仅供参考与学习”，商业用途请自行评估。约 229 MB，下载后在本机运行，声音不会上传。",
                                 FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.5f);
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                        if (ui_button_sized("cmp-lic-read", ICON_EXTERNAL_LINK, "阅读协议全文", UI_BTN_GHOST, 0, 28)) open_url("https://github.com/modelscope/FunASR/blob/main/MODEL_LICENSE");
                        ui_spacer();
                        if (ui_button_sized("cmp-lic-no", NULL, "取消", UI_BTN_SECONDARY, 0, 28)) g_comp_license = -1;
                        if (ui_button_sized("cmp-lic-ok", ICON_DOWNLOAD, "同意并下载", UI_BTN_PRIMARY, 0, 28)) {
                            g_comp_license = -1;
                            if (!comp_install_start(c)) ui_toast(UI_TOAST_ERROR, "没能开始下载（可能已经在下载或校验中）");
                        }
                    }
                }
            }
        }
    }
}

static void tab_local(void) {
    section_title(ICON_CPU, "本地 AI 组件",
                  "AI 看懂视频时在本机运行的识别模型：把讲话转成文字、找出画面里的字，以及它们共用的运行环境。都不依赖系统自带的功能，可以单独下载、删除，"
                  "或从文件夹 / 压缩包导入（给不能联网的电脑）。每个文件下载后都会校验，通过才会使用；声音和画面在本机识别，不会上传。没有这些组件时，AI 仍然能看画面，只是对讲话和小字没那么准。");
    for (int c = 0; c < COMP_COUNT; c++) comp_card((CompId)c);
}

static void tab_about(void) {
    section_title(ICON_INFO, UW_APP_NAME " " UW_APP_VERSION, "超宽幕展厅编播器 · 纯 C 语言编写 · Direct3D 11 硬件加速");
    ui_text(ui_fmt("显卡：%s", g_gfx ? g_gfx->adapter_name : ""), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
    ui_paragraph("about-lic",
                 "开源组件：FFmpeg (LGPL 2.1，以动态库形式使用)、FreeType (FTL)、Clay (zlib)、yyjson (MIT)、miniaudio (MIT-0)、stb (MIT)、"
                 "QR Code generator (MIT)；字体：Inter、思源黑体 Noto Sans SC (SIL OFL 1.1)；图标：Lucide (ISC)。许可证全文见安装目录 licenses 文件夹。",
                 FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.5f);
    CLAY({ .layout = { .childGap = (uint16_t)ui_dp(8) } }) {
        if (ui_button("about-logs", ICON_FOLDER_OPEN, "打开日志文件夹", UI_BTN_SECONDARY)) {
            char *d = uw_localappdata_dir();
            char *l = uw_path_join(d, "logs");
            wchar_t *w = uw_utf8_to_wide(l);
            uw_shell_open(w, NULL);
            uw_free(w); uw_free(l); uw_free(d);
        }
        if (ui_button("about-help", ICON_CIRCLE_HELP, "使用手册", UI_BTN_SECONDARY)) {
            char *d = uw_exe_dir();
            char *h = uw_path_join(d, "docs\\index.html");
            wchar_t *w = uw_utf8_to_wide(h);
            uw_shell_open(w, NULL);
            uw_free(w); uw_free(h); uw_free(d);
        }
    }
}

void editor_settings_dialog(void) {
    if (!ui_modal_begin("settings", "设置", 860)) return;
    static const char *tabs[] = { "场地配置", "播放输出", "展厅模式", "定时计划", "局域网遥控", "AI 助手", "本地 AI 组件", "关于" };
    static const char *icons[] = { ICON_RULER_DIMENSION_LINE, ICON_MONITOR, ICON_POWER, ICON_CALENDAR_CLOCK, ICON_WIFI, ICON_BOT, ICON_CPU, ICON_INFO };
    /* fixed: tab list on the left; scrolls: the page on the right */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_modal_fit_h(ui_dp(560), 0)) }, .childGap = (uint16_t)ui_dp(16) } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
            for (int i = 0; i < SET_TAB_COUNT; i++) {
                Clay_ElementId tid = ui_idi("set-tab", i);
                UiState ts = ui_interact(tid, true);
                if (ts.clicked) { g_tab = i; g_time_init = false; }
                bool sel = g_tab == i;
                CLAY({ .id = tid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(36)) }, .padding = UI_PAD(12, 8, 0, 0), .childGap = (uint16_t)ui_dp(10),
                                              .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_alpha(g_theme.panel3, ts.hover_t)), .cornerRadius = UI_RADIUS_ALL(8) }) {
                    ui_icon(icons[i], 15, sel ? (g_theme.dark ? g_theme.accent_hover : g_theme.accent) : g_theme.text2);
                    ui_text(tabs[i], sel ? FONT_SEMIBOLD : FONT_REGULAR, UI_FS_BODY, sel ? g_theme.text : g_theme.text2);
                }
            }
        }
        CLAY({ .id = CLAY_IDI("set-body", g_tab), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(10),
                                                      .padding = UI_PAD(4, 10, 0, 10) },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
            switch (g_tab) {
            case SET_TAB_VENUE: tab_venue(); break;
            case SET_TAB_OUTPUT: tab_output(); break;
            case SET_TAB_KIOSK: tab_kiosk(); break;
            case SET_TAB_SCHEDULE: tab_schedule(); break;
            case SET_TAB_REMOTE: tab_remote(); break;
            case SET_TAB_AI: tab_ai(); break;
            case SET_TAB_LOCAL: tab_local(); break;
            default: tab_about(); break;
            }
        }
        ui_scrollbar(CLAY_IDI("set-body", g_tab));
    }
    ui_modal_end();
}
