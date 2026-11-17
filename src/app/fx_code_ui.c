/* The source editor for custom effects (HLSL): a wall background's or an effect layer's code, checked while typing. */
#include "editor.h"
#include "editor_ui.h"
#ifdef UW_HAS_AI
#include "../ai/agent.h"
#endif
#include "../compose/fxcode.h"
#include "../compose/animcode.h"

#define K_ANIM 2            /* besides FXK_EFFECT / FXK_TRANSITION: a layer's animation code (Lua) */
#define K_PLUGIN 3          /* a plugin of the project (F.layer holds its id) */
#include "plugin_lib.h"
#include "../compose/plugins.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../ui/ui.h"

static struct {
    bool  open, dirty, checked, confirm, builtin;
    int   wall;                 /* >= 0: background of this region */
    UwId  layer;                /* or this effect layer */
    UwId  clip;                 /* or the whole-screen transition after this clip */
    int   kind;                 /* FxKind */
    int   effect;               /* built-in effect / transition the code started from (complete source of it) */
    char *buf;
    char  err[700];
    int   err_line, go;
    f64   changed_t;
    char  title[96];
} F;

static const char **target(void) {
    if (F.kind == FXK_TRANSITION) {
        UwClip *c = project_find_clip(E->proj, F.clip, NULL);
        return c ? &c->screen_code : NULL;
    }
    if (F.kind == K_ANIM) {
        UwLayer *al = project_find_layer(E->proj, F.layer, NULL, NULL);
        return al ? &al->anim_code : NULL;
    }
    if (F.kind == K_PLUGIN) {
        UwPlugin *pl = editor_plugin_find(F.layer, NULL);
        return pl ? &pl->code : NULL;
    }
    if (F.wall >= 0) return &E->proj->walls[project_region_source(E->proj, (UwWallId)F.wall)].bg.fx_code;
    UwLayer *l = project_find_layer(E->proj, F.layer, NULL, NULL);
    return l && l->type == UW_LAYER_EFFECT ? &l->fx_code : NULL;
}

static void open_with(const char *code, int effect);

void fx_code_open_animation(const char *layer_id) {
    const UwLayer *l = project_find_layer(E->proj, layer_id, NULL, NULL);
    if (!l) return;
    F.kind = K_ANIM;
    F.wall = -1;
    snprintf(F.layer, UW_ID_LEN, "%s", layer_id);
    snprintf(F.title, sizeof F.title, "图层「%s」的动画", l->name ? l->name : "");
    open_with(l->anim_code && l->anim_code[0] ? l->anim_code : "-- 每一帧运行一次；直接修改 x、y、scale、rotation、opacity（写法见左上角的问号）\ny = y + sin(ft * 1.2) * 12\n", 0);
}

void fx_code_open_transition(const char *clip_id) {
    const UwClip *c = project_find_clip(E->proj, clip_id, NULL);
    if (!c) return;
    F.kind = FXK_TRANSITION;
    F.wall = -1;
    F.layer[0] = 0;
    snprintf(F.clip, UW_ID_LEN, "%s", clip_id);
    int mode = fxcode_transition_find(c->screen_fx);
    snprintf(F.title, sizeof F.title, "全屏切屏过渡「%s」", c->screen_code ? "自定义" : fxcode_transition_title(UW_MAX(mode, 0)));
    open_with(c->screen_code, UW_MAX(mode, 0));
}

void fx_code_open_plugin(const char *plugin_id) {
    UwPlugin *pl = editor_plugin_find(plugin_id, NULL);
    if (!pl) return;
    F.kind = K_PLUGIN;
    F.wall = -1;
    snprintf(F.layer, UW_ID_LEN, "%s", plugin_id);
    snprintf(F.title, sizeof F.title, "插件「%s」", pl->name ? pl->name : "");
    open_with(plugins_code(pl), 0);
    F.builtin = pl->code == NULL;
}

static void open_with(const char *code, int effect) {
    if (!F.buf) F.buf = (char *)uw_alloc(FXCODE_MAX + 1);
    F.effect = effect;
    F.buf[0] = 0;
    F.builtin = false;
    if (code && code[0]) snprintf(F.buf, FXCODE_MAX + 1, "%s", code);
    else {
        char *s = F.kind == K_ANIM || F.kind == K_PLUGIN ? NULL : fxcode_builtin_source_kind((FxKind)F.kind, effect);
        if (s) {      /* start from the built-in effect; \r\n -> \n */
            size_t k = 0;
            for (const char *p = s; *p && k < FXCODE_MAX; p++) if (*p != '\r') F.buf[k++] = *p;
            F.buf[k] = 0;
            F.builtin = true;
        }
        uw_free(s);
    }
    F.open = true;
    F.dirty = false;
    F.checked = false;
    F.confirm = false;
    F.err[0] = 0;
    F.err_line = 0;
    F.changed_t = ui_time() - 1;
    ui_code_editor_reset();
    ui_modal_open("fx-code");
}

void fx_code_open_bg(UwWallId w) {
    const UwWallBg *bg = &E->proj->walls[project_region_source(E->proj, w)].bg;
    F.kind = FXK_EFFECT;
    F.wall = (int)w;
    F.layer[0] = 0;
    snprintf(F.title, sizeof F.title, "%s的背景动效", project_wall_name(w));
    open_with(bg->fx_code, bg->effect);
}

void fx_code_open_layer(const char *layer_id) {
    const UwLayer *l = project_find_layer(E->proj, layer_id, NULL, NULL);
    if (!l) return;
    F.kind = FXK_EFFECT;
    F.wall = -1;
    snprintf(F.layer, UW_ID_LEN, "%s", layer_id);
    snprintf(F.title, sizeof F.title, "动效图层「%s」", l->name ? l->name : "");
    open_with(l->fx_code, l->effect);
}

static void check(void) {
    F.checked = true;
    F.err[0] = 0;
    F.err_line = 0;
    if (!F.buf[0]) return;
    UwPlugin *pl = F.kind == K_PLUGIN ? editor_plugin_find(F.layer, NULL) : NULL;
    if (F.kind == K_PLUGIN && !pl) { snprintf(F.err, sizeof F.err, "这个插件已经不在项目里了"); return; }
    if (!(F.kind == K_ANIM ? animcode_check(F.buf, F.err, sizeof F.err) : pl ? plugins_check(pl, F.buf, F.err, sizeof F.err) : fxcode_check_kind((FxKind)F.kind, F.buf, F.err, sizeof F.err))) {
        const char *p = strstr(F.err, "行 ");
        if (p) F.err_line = atoi(p + strlen("行 "));
    }
}

static bool apply(void) {
    check();
    if (F.err[0]) { ui_toast(UI_TOAST_ERROR, "代码有错误，没有应用"); return false; }
    const char **t = target();
    if (!t) { ui_toast(UI_TOAST_ERROR, "这个动效已经不存在"); return false; }
    if (F.kind == FXK_TRANSITION) {
        editor_clip_set_screen_fx(project_find_clip(E->proj, F.clip, NULL), "custom", F.buf);
        editor_commit();
        F.dirty = false;
        F.builtin = false;
        ui_toast(UI_TOAST_SUCCESS, "已应用自定义过渡");
        return true;
    }
    if (F.kind == K_PLUGIN) {
        UwPlugin *pl = editor_plugin_find(F.layer, NULL);
        const char *bc = pl ? plugins_builtin_code(pl->kind) : NULL;
        *t = bc && !strcmp(bc, F.buf) ? NULL : refl_intern(F.buf);     /* unchanged built-in code stays built-in */
        editor_changed(false);
        editor_commit();
        F.dirty = false;
        ui_toast(UI_TOAST_SUCCESS, "已应用插件代码");
        return true;
    }
    *t = refl_intern(F.buf);
    if (F.wall >= 0) {
        UwWallBg *bg = &E->proj->walls[project_region_source(E->proj, (UwWallId)F.wall)].bg;
        if (*t && bg->type != UW_BG_EFFECT) bg->type = UW_BG_EFFECT;
    }
    editor_changed(false);
    editor_commit();
    F.dirty = false;
    F.builtin = false;
    ui_toast(UI_TOAST_SUCCESS, *t ? "已应用自定义动效" : "已恢复内置动效");
    return true;
}

void fx_code_dialog(void) {
    if (ui_modal_is_open("fx-code") && ui_want_keyboard() && ui_key_pressed(VK_ESCAPE)) ui_consume_key(VK_ESCAPE);
    if (!ui_modal_begin("fx-code", ui_fmt("%s · %s", F.kind == FXK_TRANSITION ? "过渡源码" : F.kind == K_ANIM ? "动画源码" : F.kind == K_PLUGIN ? "插件源码" : "动效源码", F.title), 1000)) { F.open = false; return; }
    bool tr = F.kind == FXK_TRANSITION, an = F.kind == K_ANIM, pg = F.kind == K_PLUGIN;
    const char **t = target();
    f64 now = ui_time();
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        bool custom = t && *t;
        ui_badge(an ? (custom ? "自定义动画（Lua）" : "还没有自定义动画：写好后点应用") : custom ? "自定义代码" : pg ? "内置插件的源码（修改并应用后成为自定义代码）" : tr ? "内置过渡的源码（修改并应用后成为自定义过渡）" : "内置动效的源码（修改并应用后成为自定义动效）", custom ? ui_alpha(g_theme.accent, 0.18f) : g_theme.panel3, custom ? g_theme.accent : g_theme.text2);
        ui_help("fx-code-help", an ? animcode_guide() : pg ? plugins_guide() : fxcode_guide_kind((FxKind)F.kind));
        /* the complete program around the editable part: every declaration, helper and variable, editable too */
        bool full = an ? animcode_is_full(F.buf) : fxcode_is_full(F.buf);
        if (!full && F.buf[0] && ui_button_sized("fx-code-full", ICON_CODE, "展开为完整源码", UI_BTN_GHOST, 0, 24)) {
            char *s = NULL;
            if (an) s = animcode_full_source(F.buf);
            else if (pg) { UwPlugin *pl = editor_plugin_find(F.layer, NULL); s = pl ? plugins_full_source(pl, F.buf) : NULL; }
            else s = fxcode_full_source_kind((FxKind)F.kind, F.buf, F.effect);
            if (s && strlen(s) <= FXCODE_MAX) {
                size_t k = 0;
                for (const char *q = s; *q && k < FXCODE_MAX; q++) if (*q != '\r') F.buf[k++] = *q;
                F.buf[k] = 0;
                F.dirty = true;
                F.checked = false;
                F.changed_t = now - 1;
                ui_code_editor_reset();
            } else if (s) ui_toast(UI_TOAST_WARNING, "完整源码太长，编辑器放不下（AI 可以用 get_*_source 的 full_source 读取）");
            uw_free(s);
        }
        ui_spacer();
        int line, col, lines;
        ui_code_editor_info(&line, &col, &lines);
        ui_text(ui_fmt("第 %d 行，第 %d 列 · 共 %d 行", line, col, lines), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
    ui_spacer_px(6);
    if (F.go > 0) { ui_code_editor_goto("fx-code-ed", F.buf, F.go); F.go = 0; }
    bool save = false;
    f32 h = ui_modal_fit_h(ui_dp(540), ui_dp(150));
    if (ui_code_editor("fx-code-ed", F.buf, FXCODE_MAX, F.err_line, h, &save)) {
        F.dirty = true;
        F.checked = false;
        F.changed_t = now;
        F.confirm = false;
    }
    if (!F.checked && now - F.changed_t > 0.6) check();
    else if (!F.checked) ui_request_redraw_at(F.changed_t + 0.62);
    ui_spacer_px(6);
    CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIT(ui_dp(22)) }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (F.err[0]) {
            ui_icon(ICON_ALERT_CIRCLE, 14, g_theme.danger);
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) { ui_paragraph("fx-code-err", F.err, FONT_MEDIUM, UI_FS_SMALL, g_theme.danger, 1.3f); }
            if (F.err_line > 0 && ui_button_sized("fx-code-goerr", NULL, "跳到错误行", UI_BTN_GHOST, -1, 24)) F.go = F.err_line;
        } else {
            ui_icon(ICON_CIRCLE_CHECK, 14, F.checked ? g_theme.success : g_theme.text3);
            ui_text(F.checked ? (an ? "可以运行" : "可以编译") : "正在检查…", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            ui_spacer();
            ui_help("fx-code-keys", "Ctrl+S：应用\nTab：缩进\nCtrl+Z：撤销\n应用后可以用 Ctrl+Z 撤销整次修改");
        }
    }
    if (save) apply();
    ui_modal_footer(); {
        if (ui_button("fx-code-ai", ICON_BOT, "让 AI 修改", UI_BTN_SECONDARY)) {
            if (F.dirty && !F.err[0]) apply();
            ui_modal_close();
            F.open = false;
#ifdef UW_HAS_AI
            E->ai_open = true;
            ai_panel_set_input(ui_fmt("修改%s的源码（先用 %s 读取）：", F.title, pg ? "get_plugin_source" : an ? "get_animation_source" : tr ? "get_transition_source" : "get_effect_source"));
#else
            ui_toast(UI_TOAST_INFO, "这个版本没有内置 AI");
#endif
        }
        bool can_reset = t && *t && (!pg || plugins_builtin_code(editor_plugin_find(F.layer, NULL) ? editor_plugin_find(F.layer, NULL)->kind : NULL));
        if (can_reset && ui_button("fx-code-reset", ICON_ROTATE_CCW, an ? "去掉自定义动画" : pg ? "恢复内置代码" : tr ? "恢复内置过渡" : "恢复内置动效", UI_BTN_GHOST)) {
            *t = NULL;
            if (tr) { UwClip *c = project_find_clip(E->proj, F.clip, NULL); if (c) snprintf(c->screen_fx, sizeof c->screen_fx, "dissolve"); }
            editor_changed(false);
            editor_commit();
            ui_toast(UI_TOAST_SUCCESS, "已恢复内置动效");
            F.open = false;
            ui_modal_close();
        }
        ui_spacer();
        if (ui_button("fx-code-cancel", NULL, F.confirm ? "确定放弃修改" : (F.dirty ? "取消" : "关闭"), F.confirm ? UI_BTN_DANGER : UI_BTN_SECONDARY)) {
            if (F.dirty && !F.confirm) F.confirm = true;
            else { F.dirty = false; F.open = false; ui_modal_close(); }
        }
        if (ui_button("fx-code-save", ICON_CHECK, "应用", UI_BTN_PRIMARY)) { if (apply()) { F.open = false; ui_modal_close(); } }
    }
    ui_modal_end();
}
