#include "ui_nav.h"
#include "editor.h"
#include "editor_ui.h"
#include "library.h"
#include "settings.h"
#include "../ui/ui.h"
#include "../engine/playback.h"
#include "../project/project_json.h"
#include <string.h>
#ifdef UW_HAS_AI
#include "../ai/ai_sessions.h"
#endif

/* ---- names ---------------------------------------------------------------------------------------------------- */
static const char *const k_set_tabs[SET_TAB_COUNT] = { "venue", "output", "kiosk", "schedule", "remote", "ai", "about" };
static const char *const k_set_tab_cn[SET_TAB_COUNT] = { "场地配置", "播放输出", "展厅模式", "定时计划", "局域网遥控", "AI 助手", "关于" };
static const char *const k_left_tabs[6] = { "assets", "playlist", "layers", "presets", "interactive", "plugins" };
static const char *const k_left_tab_cn[6] = { "素材", "播放列表", "图层", "预设", "互动", "插件" };
static const char *const k_cats[LIB_CAT_COUNT] = { "templates", "backgrounds", "effects", "motions", "textstyles", "decor" };
static const char *const k_cat_cn[LIB_CAT_COUNT] = { "模板", "背景", "特效", "动效", "艺术字", "装饰" };
static const char *const k_focus[3] = { "left", "center", "right" };

static int find_name(const char *s, const char *const *names, int n) {
    if (!s) return -1;
    for (int i = 0; i < n; i++) if (!uw_stricmp(s, names[i])) return i;
    return -1;
}

const char *const UI_NAV_TARGETS_HELP =
    "uw://settings/<venue|output|kiosk|schedule|remote|ai|about> 打开设置的某一页；"
    "uw://export 导出视频对话框；uw://templates 模板库；uw://save-template 保存为模板；"
    "uw://presets/<templates|backgrounds|effects|motions|textstyles|decor> 左侧预设库的分类；"
    "uw://panel/<assets|playlist|layers|presets> 左侧面板分页；"
    "uw://select/layer/<图层ID> · uw://select/wall/<left|right|center|bar_left|bar_right> · uw://select/clip/<片段ID> · uw://select/tclip/<轨道片段ID> · uw://select/asset/<素材ID> · uw://select/canvas 选中对象（右侧显示其属性）；"
    "uw://focus/<left|center|right> 聚焦视图切换到某面墙；uw://section/<分组ID> 展开并指出属性面板的某个分组（ID 见 get_ui_state）；"
    "uw://highlight/<控件名> 闪烁指出某个按钮；uw://mode/<basic|pro>；uw://theme/<dark|light>；uw://ai 打开 AI 面板；uw://ai/session/<会话ID> 打开某个 AI 会话；uw://help 使用手册；uw://play · uw://pause";

const char *const UI_NAV_HIGHLIGHT_HELP =
    "save 保存 · export 导出 · settings 设置 · fullscreen 全屏播放 · ai AI 按钮 · undo · redo · theme 主题 · menu 文件菜单 · mode 基础/专业切换 · "
    "left_panel 左侧面板 · left_tabs 左侧分页 · inspector 右侧属性面板 · canvas 画布 · focus_wall 聚焦墙切换 · guides 参考线 · "
    "play 播放按钮 · loop 循环 · mute 静音 · import 导入素材 · add_text 添加文字 · add_image 添加图片 · template_gallery 模板库按钮 · venue 场地按钮 · ai_panel AI 面板 · "
    "preset:<分类> 预设分类按钮 · section:<分组ID> 属性分组 · layer:<图层ID> 图层列表中的一行";

/* ---- highlight ---------------------------------------------------------------------------------------------- */
static bool element_for(const char *name, Clay_ElementId *out) {
    static const char *map[][2] = {
        { "save", "tb-save" }, { "export", "tb-export" }, { "settings", "tb-settings" }, { "fullscreen", "tb-play" }, { "ai", "tb-ai" },
        { "undo", "tb-undo" }, { "redo", "tb-redo" }, { "theme", "tb-theme" }, { "menu", "tb-menu" }, { "mode", "tb-mode" },
        { "left_panel", "left" }, { "left_tabs", "left-tabs" }, { "inspector", "right" }, { "canvas", "canvas-card" },
        { "focus_wall", "cv-focus-wall" }, { "guides", "cv-guides" }, { "play", "tr-play" }, { "loop", "tr-loop" }, { "mute", "tr-mute" },
        { "import", "left-import" }, { "add_text", "left-add-text" }, { "add_image", "left-add-img" }, { "template_gallery", "left-gallery" },
        { "venue", "left-venue" }, { "ai_panel", "ai" },
    };
    for (size_t i = 0; i < UW_ARRAY_COUNT(map); i++)
        if (!strcmp(name, map[i][0])) { *out = ui_id(map[i][1]); return true; }
    if (!strncmp(name, "preset:", 7)) {
        int k = find_name(name + 7, k_cats, LIB_CAT_COUNT);
        if (k < 0) return false;
        *out = ui_idi("lib-cat", k);
        return true;
    }
    if (!strncmp(name, "section:", 8)) { *out = ui_id(name + 8); return true; }
    if (!strncmp(name, "layer:", 6)) { *out = ui_id(ui_fmt("layer-row-%s", name + 6)); return true; }
    return false;
}

bool ui_nav_highlight(const char *name, f64 seconds, char *err, size_t errn) {
    Clay_ElementId id;
    if (!name || !element_for(name, &id)) { snprintf(err, errn, "未知的控件：%s。可用：%s", name ? name : "", UI_NAV_HIGHLIGHT_HELP); return false; }
    /* make the control reachable first */
    if (!strncmp(name, "preset:", 7)) E->left_tab = 3;
    if (!strncmp(name, "layer:", 6)) E->left_tab = 2;
    if (!strcmp(name, "add_text") || !strcmp(name, "add_image")) E->left_tab = 2;
    if (!strcmp(name, "import")) E->left_tab = 0;
    if (!strcmp(name, "template_gallery") || !strcmp(name, "venue")) E->left_tab = 3;
    if (!strcmp(name, "ai_panel")) E->ai_open = true;
    if (!strncmp(name, "section:", 8)) {
        if (!ui_section_set_open(name + 8, true)) { snprintf(err, errn, "当前属性面板中没有分组 %s（先用 get_ui_state 查看 inspector.sections）", name + 8); return false; }
    }
    ui_highlight(id, seconds > 0 ? seconds : 3.0);
    return true;
}

/* ---- navigation ------------------------------------------------------------------------------------------------ */
const char *ui_nav_describe(const char *url) {
    if (!url || strncmp(url, "uw://", 5)) return "打开";
    const char *p = url + 5;
    int k;
    if (!strncmp(p, "settings", 8)) {
        k = p[8] == '/' ? find_name(p + 9, k_set_tabs, SET_TAB_COUNT) : 0;
        return ui_fmt("打开设置 › %s", k_set_tab_cn[k < 0 ? 0 : k]);
    }
    if (!strcmp(p, "export")) return "打开导出视频";
    if (!strcmp(p, "templates")) return "打开模板库";
    if (!strcmp(p, "save-template")) return "保存为模板";
    if (!strncmp(p, "presets/", 8) && (k = find_name(p + 8, k_cats, LIB_CAT_COUNT)) >= 0) return ui_fmt("预设库 › %s", k_cat_cn[k]);
    if (!strcmp(p, "presets")) return "打开预设库";
    if (!strncmp(p, "panel/", 6) && (k = find_name(p + 6, k_left_tabs, 6)) >= 0) return ui_fmt("左侧面板 › %s", k_left_tab_cn[k]);
    if (!strncmp(p, "select/wall/", 12)) { int w = wall_from_name(p + 12); return w >= 0 ? ui_fmt("选中%s", project_wall_name((UwWallId)w)) : "选中区域"; }
    if (!strncmp(p, "select/layer/", 13)) {
        UwLayer *l = E ? project_find_layer(E->proj, p + 13, NULL, NULL) : NULL;
        return l && l->name ? ui_fmt("选中图层「%s」", l->name) : "选中图层";
    }
    if (!strncmp(p, "select/tclip/", 13)) return "选中轨道片段";
    if (!strncmp(p, "select/", 7)) return "选中";
    if (!strncmp(p, "focus/", 6)) { int w = wall_from_name(p + 6); return w >= 0 ? ui_fmt("查看%s", project_wall_name((UwWallId)w)) : "切换聚焦墙"; }
    if (!strncmp(p, "section/", 8)) return "查看属性分组";
    if (!strncmp(p, "highlight/", 10)) return "指给我看";
    if (!strcmp(p, "mode/pro")) return "切换到专业模式";
    if (!strcmp(p, "mode/basic")) return "切换到基础模式";
    if (!strncmp(p, "theme/", 6)) return !strcmp(p + 6, "light") ? "切换浅色主题" : "切换深色主题";
    if (!strcmp(p, "help")) return "打开使用手册";
    if (!strcmp(p, "ai")) return "打开 AI 助手";
#ifdef UW_HAS_AI
    if (!strncmp(p, "ai/session/", 11)) {
        const AiSessionInfo *s = ai_sessions_find(p + 11);
        return s ? ui_fmt("会话「%s」", s->title) : "打开会话";
    }
#endif
    if (!strcmp(p, "play")) return "播放";
    if (!strcmp(p, "pause")) return "暂停";
    return "打开";
}

static bool fail(char *err, size_t errn, const char *msg) {
    snprintf(err, errn, "%s", msg);
    return false;
}

bool ui_nav_open(const char *url, char *err, size_t errn) {
    if (!E) return fail(err, errn, "编辑器未运行");
    if (!url || strncmp(url, "uw://", 5)) return fail(err, errn, "跳转地址需以 uw:// 开头");
    char buf[160];
    snprintf(buf, sizeof buf, "%s", url + 5);
    char *seg[4] = { buf, NULL, NULL, NULL };
    int ns = 1;
    for (char *s = buf; *s && ns < 4; s++)
        if (*s == '/') { *s = 0; seg[ns++] = s + 1; }
    const char *a = seg[0], *b = seg[1], *c = seg[2];
    int k;
    if (!strcmp(a, "settings")) {
        k = b ? find_name(b, k_set_tabs, SET_TAB_COUNT) : 0;
        if (k < 0) return fail(err, errn, "设置分页需要 venue / output / kiosk / schedule / remote / ai / about");
        editor_open_settings(k);
    } else if (!strcmp(a, "export")) {
        editor_export_open();
    } else if (!strcmp(a, "templates")) {
        library_open_gallery();
    } else if (!strcmp(a, "save-template")) {
        ui_modal_open("tpl-save");
    } else if (!strcmp(a, "presets")) {
        E->left_tab = 3;
        if (b) {
            if ((k = find_name(b, k_cats, LIB_CAT_COUNT)) < 0) return fail(err, errn, "预设分类需要 templates / backgrounds / effects / motions / textstyles / decor");
            library_ui_set_category(k);
            ui_highlight(ui_idi("lib-cat", k), 2.5);
        } else ui_highlight(ui_id("left"), 2.5);
    } else if (!strcmp(a, "panel")) {
        if ((k = find_name(b, k_left_tabs, 6)) < 0) return fail(err, errn, "面板需要 assets / playlist / layers / presets / interactive / plugins");
        E->left_tab = k;
        ui_highlight(ui_id("left"), 2.5);
    } else if (!strcmp(a, "select")) {
        if (!b) return fail(err, errn, "select 需要 layer / wall / clip / asset / canvas");
        if (!strcmp(b, "canvas")) editor_select(SEL_NONE, UW_WALL_LEFT, NULL);
        else if (!strcmp(b, "wall")) {
            int w = wall_from_name(c);
            if (w < 0) return fail(err, errn, "未知的区域");
            editor_select(SEL_WALL, (UwWallId)w, NULL);
        } else if (!strcmp(b, "layer")) {
            UwWallId w;
            if (!c || !project_find_layer(E->proj, c, &w, NULL)) return fail(err, errn, "找不到这个图层");
            editor_select(SEL_LAYER, w, c);
            if (w <= UW_WALL_RIGHT) E->focus_wall = (int)w;
        } else if (!strcmp(b, "clip")) {
            if (!c || !project_find_clip(E->proj, c, NULL)) return fail(err, errn, "找不到这个片段");
            editor_select(SEL_CLIP, UW_WALL_CENTER, c);
        } else if (!strcmp(b, "tclip")) {   /* a clip on V2.. / A2.. */
            if (!c || !project_find_tclip(E->proj, c, NULL)) return fail(err, errn, "找不到这个轨道片段");
            editor_select(SEL_TCLIP, UW_WALL_CENTER, c);
            if (!E->pro) { E->pro = true; g_settings.pro_mode = true; settings_save(); }   /* the timeline rows live in pro mode */
        } else if (!strcmp(b, "asset")) {
            if (!c || !project_find_asset(E->proj, c)) return fail(err, errn, "找不到这个素材");
            editor_select(SEL_ASSET, UW_WALL_LEFT, c);
            E->left_tab = 0;
        } else return fail(err, errn, "select 需要 layer / wall / clip / tclip / asset / canvas");
        ui_highlight(ui_id("right"), 2.0);
    } else if (!strcmp(a, "focus")) {
        if ((k = find_name(b, k_focus, 3)) < 0) return fail(err, errn, "focus 需要 left / center / right");
        E->focus_wall = k;
        ui_highlight(ui_id("canvas-card"), 2.0);
    } else if (!strcmp(a, "section")) {
        if (!b || !ui_nav_highlight(ui_fmt("section:%s", b), 3.0, err, errn)) return false;
    } else if (!strcmp(a, "highlight")) {
        if (!b) return fail(err, errn, "highlight 需要控件名");
        char name[96];
        snprintf(name, sizeof name, "%s%s%s", b, c ? "/" : "", c ? c : "");
        if (!ui_nav_highlight(name, 3.0, err, errn)) return false;
    } else if (!strcmp(a, "mode")) {
        if (!b || (strcmp(b, "pro") && strcmp(b, "basic"))) return fail(err, errn, "mode 需要 basic / pro");
        E->pro = !strcmp(b, "pro");
        g_settings.pro_mode = E->pro;
        settings_save();
    } else if (!strcmp(a, "theme")) {
        if (!b || (strcmp(b, "dark") && strcmp(b, "light"))) return fail(err, errn, "theme 需要 dark / light");
        ui_set_theme(!strcmp(b, "dark"));
        g_settings.dark_theme = !strcmp(b, "dark");
        settings_save();
    } else if (!strcmp(a, "ai")) {
        E->ai_open = true;
#ifdef UW_HAS_AI
        if (b && !strcmp(b, "session")) {
            if (!c || !ai_sessions_open(c)) return fail(err, errn, "这个会话不存在或已删除");
        }
#endif
    } else if (!strcmp(a, "help")) {
        editor_open_help();
    } else if (!strcmp(a, "play")) {
        if (!editor_playing()) editor_toggle_play();
    } else if (!strcmp(a, "pause")) {
        if (editor_playing()) editor_toggle_play();
    } else {
        return fail(err, errn, ui_fmt("未知的跳转目标。可用：%s", UI_NAV_TARGETS_HELP));
    }
    ui_request_redraw();
    return true;
}

/* ---- current screen ---------------------------------------------------------------------------------------------- */
static const char *open_dialog(void) {
    if (ui_modal_is_open("settings")) return "settings";
    if (ui_modal_is_open("export")) return "export";
    if (ui_modal_is_open("tpl-save")) return "save_template";
    if (ui_modal_is_open("tpl-gallery")) return "template_gallery";
    if (ui_modal_is_open("recover")) return "recover";
    return NULL;
}

static const char *dialog_cn(const char *d) {
    if (!d) return "无";
    if (!strcmp(d, "settings")) return ui_fmt("设置 › %s", k_set_tab_cn[UW_CLAMP(editor_settings_tab(), 0, SET_TAB_COUNT - 1)]);
    if (!strcmp(d, "export")) return "导出视频";
    if (!strcmp(d, "save_template")) return "保存为模板";
    if (!strcmp(d, "template_gallery")) return "模板库";
    return "恢复未保存的工作";
}

static const char *layer_type_cn(const UwLayer *l) {
    static const char *tn[] = { "图片", "文字", "视频", "动效", "形状", "互动组件" };
    return (unsigned)l->type < UW_ARRAY_COUNT(tn) ? tn[l->type] : "图层";
}

static void selection_text(char *out, size_t n) {
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    int ci;
    UwClip *c = editor_sel_clip(&ci);
    UwAsset *a = editor_sel_asset();
    if (l) {
        char txt[64] = "";
        if (l->type == UW_LAYER_TEXT && l->text.text) {
            snprintf(txt, sizeof txt, "%.48s", l->text.text);
            for (char *p = txt; *p; p++) if (*p == '\n') *p = ' ';
        }
        snprintf(out, n, "%s的%s图层「%s」(id %s)%s%s%s", project_wall_name(w), layer_type_cn(l), l->name ? l->name : "", l->id,
                 txt[0] ? "，内容「" : "", txt, txt[0] ? "」" : "");
    } else if (c) {
        const UwAsset *ca = project_find_asset(E->proj, c->asset);
        snprintf(out, n, "播放列表第 %d 段 (id %s, %s)", ci + 1, c->id, ca && ca->name ? ca->name : "?");
    } else if (E->sel == SEL_FILL) {
        int fi = -1;
        UwClip *fc = project_find_clip(E->proj, E->sel_id, &fi);
        const UwAsset *fa = fc ? project_find_asset(E->proj, fc->asset) : NULL;
        snprintf(out, n, "中墙的模糊扩展区域（视频画面两边的填充），属于播放列表第 %d 段 (id %s, %s)；它的样式是这段的 fill，和两侧区域的分界用插件 border_blend 融合",
                 fi + 1, E->sel_id, fa && fa->name ? fa->name : "?");
    } else if (a) {
        snprintf(out, n, "素材「%s」(id %s)", a->name ? a->name : "", a->id);
    } else if (E->sel == SEL_WALL) {
        snprintf(out, n, "%s (区域设置)", project_wall_name(E->sel_wall));
    } else {
        snprintf(out, n, "无 (属性面板显示画布与项目设置)");
    }
}

char *ui_nav_context_line(void) {
    if (!E) return uw_strdup("");
    char sel[256];
    selection_text(sel, sizeof sel);
    const UiSectionInfo *secs;
    int nsec = ui_sections_last_frame(&secs);
    char open_secs[256] = "";
    for (int i = 0, o = 0; i < nsec && o < 230; i++)
        if (secs[i].open) o += snprintf(open_secs + o, sizeof open_secs - o, "%s%s", o ? "、" : "", secs[i].title);
    const char *left = E->left_tab == 3 ? ui_fmt("预设 › %s", k_cat_cn[UW_CLAMP(library_panel_category(), 0, LIB_CAT_COUNT - 1)])
                                         : k_left_tab_cn[UW_CLAMP(E->left_tab, 0, 5)];
    return uw_fmt("[用户当前界面] 左侧面板: %s · 聚焦视图: %s · 打开的对话框: %s · 选中: %s · 属性面板展开的分组: %s · AI 面板: %s · 主题: %s",
                  left, project_wall_name((UwWallId)UW_CLAMP(E->focus_wall, 0, 2)), dialog_cn(open_dialog()), sel, open_secs[0] ? open_secs : "无",
                  E->ai_open ? "打开" : "关闭", g_theme.dark ? "深色" : "浅色");
}

void ui_nav_state_json(yyjson_mut_doc *d, yyjson_mut_val *o) {
    UwProject *p = E->proj;
    /* window */
    yyjson_mut_val *win = yyjson_mut_obj(d);
    UwRect root = ui_rect_of(CLAY_ID("root"));
    yyjson_mut_obj_add_int(d, win, "width", (int)root.w);
    yyjson_mut_obj_add_int(d, win, "height", (int)root.h);
    yyjson_mut_obj_add_real(d, win, "dpi_scale", ui_scale());
    yyjson_mut_obj_add_str(d, win, "theme", g_theme.dark ? "dark" : "light");
    yyjson_mut_obj_add_str(d, win, "mode", E->pro ? "pro" : "basic");
    yyjson_mut_obj_add_bool(d, win, "ai_panel_open", E->ai_open);
    yyjson_mut_obj_add_val(d, o, "window", win);
    /* left panel + canvas */
    yyjson_mut_val *sc = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, sc, "left_panel_tab", k_left_tabs[UW_CLAMP(E->left_tab, 0, 5)]);
    if (E->left_tab == 3) {
        yyjson_mut_obj_add_str(d, sc, "preset_category", k_cats[UW_CLAMP(library_panel_category(), 0, LIB_CAT_COUNT - 1)]);
        int t = library_ui_target();
        yyjson_mut_obj_add_str(d, sc, "preset_target", t < 0 ? "follow_selection" : ENUM_WALL[t]);
    }
    yyjson_mut_obj_add_str(d, sc, "focus_wall", k_focus[UW_CLAMP(E->focus_wall, 0, 2)]);
    yyjson_mut_obj_add_bool(d, sc, "show_guides", E->show_guides);
    yyjson_mut_obj_add_val(d, o, "screen", sc);
    /* dialog */
    const char *dlg = open_dialog();
    if (dlg) {
        yyjson_mut_val *dv = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, dv, "id", dlg);
        yyjson_mut_obj_add_strcpy(d, dv, "title", dialog_cn(dlg));
        if (!strcmp(dlg, "settings")) yyjson_mut_obj_add_str(d, dv, "tab", k_set_tabs[UW_CLAMP(editor_settings_tab(), 0, SET_TAB_COUNT - 1)]);
        if (!strcmp(dlg, "save_template")) {
            const char *n, *c, *ds;
            library_ui_template_form_get(&n, &c, &ds);
            yyjson_mut_obj_add_strcpy(d, dv, "name", n);
            yyjson_mut_obj_add_strcpy(d, dv, "category", c);
            yyjson_mut_obj_add_strcpy(d, dv, "description", ds);
        }
        yyjson_mut_obj_add_val(d, o, "dialog", dv);
    } else yyjson_mut_obj_add_null(d, o, "dialog");
    /* selection */
    yyjson_mut_val *sv = yyjson_mut_obj(d);
    char st[256];
    selection_text(st, sizeof st);
    yyjson_mut_obj_add_strcpy(d, sv, "summary", st);
    static const char *kinds[] = { "none", "wall", "clip", "layer", "asset", "track_clip" };
    yyjson_mut_obj_add_str(d, sv, "kind", kinds[UW_CLAMP((int)E->sel, 0, 5)]);
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    if (l) {
        yyjson_mut_obj_add_str(d, sv, "wall", ENUM_WALL[w]);
        yyjson_mut_obj_add_val(d, sv, "layer", layer_to_json(d, l));
    } else if (E->sel == SEL_WALL) {
        yyjson_mut_obj_add_str(d, sv, "wall", ENUM_WALL[E->sel_wall]);
    } else if (E->sel != SEL_NONE) {
        yyjson_mut_obj_add_strcpy(d, sv, "id", E->sel_id);
    }
    yyjson_mut_obj_add_val(d, o, "selection", sv);
    /* inspector sections (what the right panel shows) */
    yyjson_mut_val *ins = yyjson_mut_obj(d);
    const UiSectionInfo *secs;
    int nsec = ui_sections_last_frame(&secs);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < nsec; i++) {
        yyjson_mut_val *s = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, s, "id", secs[i].id);
        yyjson_mut_obj_add_strcpy(d, s, "title", secs[i].title);
        yyjson_mut_obj_add_bool(d, s, "open", secs[i].open);
        yyjson_mut_arr_append(arr, s);
    }
    yyjson_mut_obj_add_val(d, ins, "sections", arr);
    yyjson_mut_obj_add_val(d, o, "inspector", ins);
    /* playback */
    if (E->pb) {
        PlaybackStatus ps;
        playback_status(E->pb, &ps);
        yyjson_mut_val *pv = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, pv, "time", ps.time);
        yyjson_mut_obj_add_real(d, pv, "duration", ps.duration);
        yyjson_mut_obj_add_bool(d, pv, "playing", ps.playing);
        yyjson_mut_obj_add_int(d, pv, "clip_index", ps.clip_index);
        yyjson_mut_obj_add_real(d, pv, "volume", ps.volume);
        yyjson_mut_obj_add_bool(d, pv, "muted", ps.muted);
        yyjson_mut_obj_add_val(d, o, "playback", pv);
    }
    /* project */
    yyjson_mut_val *pj = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, pj, "file", E->path ? E->path : "");
    yyjson_mut_obj_add_bool(d, pj, "unsaved_changes", E->dirty);
    yyjson_mut_obj_add_strcpy(d, pj, "canvas", ui_fmt("%d×%d, 左墙 %d / 中墙 %d / 右墙 %d px", p->canvas_w, p->canvas_h, p->split[0], p->split[1] - p->split[0], p->canvas_w - p->split[1]));
    yyjson_mut_val *lc = yyjson_mut_obj(d);
    for (int r = 0; r < UW_REGION_COUNT; r++) yyjson_mut_obj_add_int(d, lc, ENUM_WALL[r], (int)uw_vec_len(p->walls[r].layers));
    yyjson_mut_obj_add_val(d, pj, "layers_per_region", lc);
    yyjson_mut_obj_add_int(d, pj, "assets", (int)uw_vec_len(p->assets));
    yyjson_mut_obj_add_int(d, pj, "clips", (int)uw_vec_len(p->clips));
    yyjson_mut_obj_add_val(d, o, "project", pj);
    /* export */
    if (editor_export_running()) {
        EditorExportInfo in;
        editor_export_info(&in);
        yyjson_mut_val *ev = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, ev, "progress", in.progress);
        yyjson_mut_obj_add_strcpy(d, ev, "status", in.status);
        yyjson_mut_obj_add_val(d, o, "export", ev);
    }
    yyjson_mut_obj_add_str(d, o, "navigation_targets", UI_NAV_TARGETS_HELP);
}
