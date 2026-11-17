/* Left panel tab 「插件」 (自定义功能区域): the plugins of the project with their parameters, the ones that can be added
   (built-in and the user's plugin library), import / export, and the way into the source of each. */
#include "editor.h"
#include "editor_ui.h"
#include "plugin_lib.h"
#include "../compose/plugins.h"
#include "../project/refl.h"
#include "../ui/ui.h"
#include "../platform/dialogs.h"
#ifdef UW_HAS_AI
#include "../ai/agent.h"
#endif

static char g_open[UW_ID_LEN];      /* the plugin whose parameters are unfolded */
/* actions that change the list run after the panel is laid out (never in the middle of a CLAY block) */
enum { ACT_NONE, ACT_SRC, ACT_UP, ACT_DOWN, ACT_DEL };
static int  g_act, g_act_idx;
static UwId g_act_id;

static void hint_text(const char *id, const char *s) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(2, 2, 0, 2) } }) {
        ui_paragraph(id, s, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
    }
}

/* sliders / switches / choices / colours of one plugin; true when something changed */
bool plugin_params_ui(UwPlugin *pl, const char *pfx) {
    bool ch = false;
    for (int i = 0; i < pl->nparams; i++) {
        UwPluginParam *pp = &pl->params[i];
        const char *id = ui_fmt("%s-%s-%d", pfx, pl->id, i);
        if (pp->type == UW_PP_TOGGLE) {
            bool v = pl->values[i] > 0.5f;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(2, 2, 2, 2) } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_text(pp->label, FONT_REGULAR, UI_FS_SMALL, g_theme.text2); }
                if (ui_toggle(id, &v)) { pl->values[i] = v ? 1.0f : 0.0f; ch = true; }
            }
        } else if (pp->type == UW_PP_CHOICE) {
            const char *items[12];
            static char opt[12][32];
            int n = 0;
            const char *o = pp->options;
            while (*o && n < 12) {
                const char *e = strchr(o, '|');
                size_t len = e ? (size_t)(e - o) : strlen(o);
                snprintf(opt[n], sizeof opt[n], "%.*s", (int)UW_MIN(len, 31), o);
                items[n] = opt[n];
                n++;
                if (!e) break;
                o = e + 1;
            }
            int v = (int)lroundf(pl->values[i]);
            ui_prop_begin(pp->label);
            if (n && ui_dropdown(id, &v, items, n)) { pl->values[i] = (f32)v; ch = true; }
            ui_prop_end();
        } else {
            f32 span = pp->max - pp->min;
            const char *fmt = span >= 20 ? "%.0f" : span >= 2 ? "%.1f" : "%.2f";
            ui_prop_begin(pp->label);
            if (ui_slider(id, &pl->values[i], pp->min, pp->max, pp->def, fmt)) ch = true;
            ui_prop_end();
        }
    }
    for (int i = 0; i < pl->ncolors; i++) {
        ui_prop_begin(pl->color_labels[i]);
        if (ui_color_button(ui_fmt("%s-%s-c%d", pfx, pl->id, i), &pl->colors[i])) ch = true;
        ui_prop_end();
    }
    if (ch) editor_changed(false);
    return ch;
}

static void ask_ai(const char *text) {
#ifdef UW_HAS_AI
    E->ai_open = true;
    ai_panel_set_input(text);
#else
    UW_UNUSED(text);
    ui_toast(UI_TOAST_INFO, "这个版本没有内置 AI");
#endif
}

static void plugin_card(UwPlugin *pl, int idx, int count) {
    bool open = !strcmp(g_open, pl->id);
    const char *err = plugins_error(pl);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(6) },
           .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(8), .border = { ui_col(open ? g_theme.accent : g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            bool en = pl->enabled;
            if (ui_toggle(ui_fmt("pl-en-%s", pl->id), &en)) { pl->enabled = en; editor_changed(false); editor_commit(); }
            Clay_ElementId hid = ui_id(ui_fmt("pl-head-%s", pl->id));
            UiState hs = ui_interact(hid, true);
            if (hs.clicked) snprintf(g_open, sizeof g_open, "%s", open ? "" : pl->id);
            CLAY({ .id = hid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM }, .clip = { .horizontal = true } }) {
                ui_text(pl->name ? pl->name : "插件", FONT_MEDIUM, UI_FS_BODY, pl->enabled ? g_theme.text : g_theme.text3);
                ui_text(err && err[0] ? "代码有错误，没有生效" : pl->code ? "自定义代码" : strcmp(pl->kind, "custom") ? "内置插件" : "自己写的插件",
                        FONT_REGULAR, UI_FS_SMALL, err && err[0] ? g_theme.danger : g_theme.text3);
            }
            ui_icon(open ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 14, g_theme.text3);
        }
        if (!open) continue;
        if (pl->desc) hint_text(ui_fmt("pl-desc-%s", pl->id), pl->desc);
        plugin_params_ui(pl, "pl");
        if (err && err[0]) CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_paragraph(ui_fmt("pl-err-%s", pl->id), err, FONT_REGULAR, UI_FS_SMALL, g_theme.danger, 1.3f); }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(4), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            UwId id;
            snprintf(id, UW_ID_LEN, "%s", pl->id);
            if (ui_button_sized(ui_fmt("pl-src-%s", id), ICON_CODE, "源码", UI_BTN_SECONDARY, 0, 26)) { g_act = ACT_SRC; snprintf(g_act_id, UW_ID_LEN, "%s", id); }
            if (ui_icon_button(ui_fmt("pl-ai-%s", id), ICON_BOT, "让 AI 修改这个插件", false))
                ask_ai(ui_fmt("修改插件「%s」（id %s，先用 get_plugin_source 读取完整源码）：", pl->name ? pl->name : "", id));
            ui_spacer();
            if (idx > 0 && ui_icon_button(ui_fmt("pl-up-%s", id), ICON_ARROW_UP, "往前（先执行）", false)) { g_act = ACT_UP; g_act_idx = idx; }
            if (idx < count - 1 && ui_icon_button(ui_fmt("pl-dn-%s", id), ICON_ARROW_DOWN, "往后（后执行）", false)) { g_act = ACT_DOWN; g_act_idx = idx; }
            if (ui_icon_button(ui_fmt("pl-save-%s", id), ICON_SAVE, "保存到插件库（其他项目也能用）", false)) {
                char path[400], e2[300];
                if (plugin_lib_save(pl, path, sizeof path, e2, sizeof e2)) ui_toast(UI_TOAST_SUCCESS, "已保存到插件库");
                else ui_toast(UI_TOAST_ERROR, "%s", e2);
            }
            if (ui_icon_button(ui_fmt("pl-exp-%s", id), ICON_DOWNLOAD, "导出为 .uwplugin 文件", false)) {
                char *f = uw_dialog_save(E->win ? uw_window_hwnd(E->win) : NULL, "导出插件", UW_FILES_PLUGIN, ui_fmt("%s.uwplugin", pl->name ? pl->name : "插件"));
                if (f) {
                    char e2[300];
                    if (plugin_lib_write(pl, f, e2, sizeof e2)) ui_toast(UI_TOAST_SUCCESS, "已导出");
                    else ui_toast(UI_TOAST_ERROR, "%s", e2);
                    uw_free(f);
                }
            }
            if (ui_icon_button(ui_fmt("pl-del-%s", id), ICON_TRASH_2, "从项目移除", false)) { g_act = ACT_DEL; snprintf(g_act_id, UW_ID_LEN, "%s", id); }
        }
    }
}

static void add_card(const UwPlugin *tmpl, const char *idp, const char *tag) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(10, 8, 7, 8), .childGap = (uint16_t)ui_dp(4) },
           .cornerRadius = UI_RADIUS_ALL(8), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(ICON_PUZZLE, 15, g_theme.accent);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                ui_text(tmpl->name ? tmpl->name : "插件", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            }
            ui_badge(tag, g_theme.panel3, g_theme.text3);
            if (ui_button_sized(idp, ICON_PLUS, "添加", UI_BTN_ACCENT_SOFT, 0, 26)) {
                UwPlugin *np = editor_plugin_add(tmpl);
                snprintf(g_open, sizeof g_open, "%s", np->id);
                editor_commit();
            }
        }
        if (tmpl->desc) CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            ui_paragraph(ui_fmt("%s-d", idp), tmpl->desc, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f);
        }
    }
}

void editor_panel_plugins(void) {
    UwProject *p = E->proj;
    hint_text("pl-intro", "插件作用于整张画面：所有墙面、视频和图层画好之后按顺序运行，编辑预览、全屏播放、展厅和导出都会带上。可以让 AI 写新的插件，也可以导入别人分享的 .uwplugin 文件。");
    ui_spacer_px(4);
    ui_text(ui_fmt("项目里的插件（%d）", (int)uw_vec_len(p->plugins)), FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
    if (!uw_vec_len(p->plugins)) hint_text("pl-none", "还没有。从下面添加一个，例如「边界融合」让模糊扩展和两侧区域的分界柔和过渡。");
    int n = (int)uw_vec_len(p->plugins);
    for (int i = 0; i < n && i < (int)uw_vec_len(p->plugins); i++) plugin_card(&p->plugins[i], i, n);
    ui_spacer_px(8);
    ui_text("可以添加", FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text2);
    for (int i = 0; i < plugins_builtin_count(); i++) {
        UwPlugin b;
        plugins_builtin(i, &b);
        add_card(&b, ui_fmt("pl-addb-%d", i), "内置");
    }
    const UwPlugin *lib;
    int nl = plugin_lib_list(&lib);
    for (int i = 0; i < nl; i++) add_card(&lib[i], ui_fmt("pl-addl-%d", i), "插件库");
    if (!nl) hint_text("pl-nolib", "插件库是空的：项目里的插件点「保存到插件库」后会出现在这里，其他项目也能用。");
    int act = g_act;
    g_act = ACT_NONE;
    UwPlugin *ps = E->proj->plugins;
    int cnt = (int)uw_vec_len(ps);
    if (act == ACT_SRC) fx_code_open_plugin(g_act_id);
    else if (act == ACT_DEL) { editor_plugin_remove(g_act_id); editor_commit(); }
    else if ((act == ACT_UP && g_act_idx > 0 && g_act_idx < cnt) || (act == ACT_DOWN && g_act_idx >= 0 && g_act_idx + 1 < cnt)) {
        int o = act == ACT_UP ? g_act_idx - 1 : g_act_idx + 1;
        UwPlugin t = ps[o]; ps[o] = ps[g_act_idx]; ps[g_act_idx] = t;
        editor_changed(false);
        editor_commit();
    }
}

void editor_panel_plugins_footer(void) {
    if (ui_button_sized("pl-import", ICON_FOLDER_INPUT, "导入", UI_BTN_SECONDARY, -1, 32)) {
        char **f = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "导入插件", UW_FILES_PLUGIN, false);
        if (f && uw_vec_len(f)) {
            UwPlugin pl;
            char err[700];
            if (plugin_lib_read(f[0], &pl, err, sizeof err)) {
                UwPlugin *np = editor_plugin_add(&pl);
                snprintf(g_open, sizeof g_open, "%s", np->id);
                editor_commit();
                ui_toast(UI_TOAST_SUCCESS, "已导入「%s」", pl.name ? pl.name : "插件");
            } else ui_toast(UI_TOAST_ERROR, "导入失败：%s", err);
        }
        if (f) uw_free_paths(f);
    }
    if (ui_button_sized("pl-ai-new", ICON_SPARKLES, "让 AI 写插件", UI_BTN_ACCENT_SOFT, -1, 32))
        ask_ai("帮我写一个插件（先用 get_plugin_source 看写法）：");
}
