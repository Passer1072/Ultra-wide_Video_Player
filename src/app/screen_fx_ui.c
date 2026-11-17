/* "切屏过渡": every clip boundary of the playlist in one place - which transition, how long, the scene each clip
   shows - with one-click presets for all of them and the way into the source of a transition. */
#include "editor.h"
#include "editor_ui.h"
#include "../compose/fxcode.h"
#include "../ui/ui.h"

static struct {
    int  all_fx;        /* preset picked for "apply to all" */
    f32  all_dur;
} S = { 0, 1.0f };

void screen_fx_dialog_open(void) { ui_modal_open("screen-fx"); }

void screen_fx_dialog(void) {
    if (!ui_modal_begin("screen-fx", "切屏过渡", 880)) return;
    UwProject *p = E->proj;
    int n = (int)uw_vec_len(p->clips), nt = fxcode_transition_count();
    const char *names[40];
    for (int i = 0; i < nt && i < 38; i++) names[i] = fxcode_transition_title(i);
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_LIST_VIDEO, 15, g_theme.accent);
        ui_text("每段视频播完后怎样切到下一段", FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
        ui_help("sfx-help", "全屏切屏：整张画布（视频 + 三面墙的设计）一起过渡到下一段，下一段用了另一套场景时墙面设计也在过渡里换过去。\n"
                            "只换中墙：硬切、交叉淡化、黑场过渡只作用于中墙的视频。\n"
                            "每一行是一段视频到下一段的过渡；最后一段只有在项目循环播放时才有过渡。\n"
                            "「源码」可以查看和修改这个过渡的着色器代码，也可以让 AI 助手写一个新的。");
    }
    ui_spacer_px(8);
    /* one setting for all boundaries */
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(10, 10, 8, 8) },
           .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(8) }) {
        ui_text("全部片段", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(190)), UI_FIT } } }) { ui_dropdown("sfx-all", &S.all_fx, names, nt); }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(120)), UI_FIT } } }) { ui_drag_float("sfx-all-d", &S.all_dur, 0.05f, 0.2f, 5.0f, "%.1f 秒"); }
        ui_spacer();
        if (ui_button_sized("sfx-all-go", ICON_CHECK, "全部用这个全屏过渡", UI_BTN_PRIMARY, 0, 28)) {
            editor_commit();
            for (int i = 0; i < n; i++) { editor_clip_set_screen_fx(&p->clips[i], fxcode_transition_name(S.all_fx), NULL); p->clips[i].transition_dur = S.all_dur; }
            editor_commit();
            ui_toast(UI_TOAST_SUCCESS, "已把 %d 段的转场设为全屏「%s」", n, fxcode_transition_title(S.all_fx));
        }
        if (ui_button_sized("sfx-all-off", NULL, "全部改回硬切", UI_BTN_GHOST, 0, 28)) {
            editor_commit();
            for (int i = 0; i < n; i++) { p->clips[i].screen_fx[0] = 0; p->clips[i].screen_code = NULL; p->clips[i].transition = UW_TR_CUT; }
            editor_changed(true);
            editor_commit();
        }
    }
    ui_spacer_px(8);
    if (!n) ui_text("播放列表里还没有视频。", FONT_REGULAR, UI_FS_BODY, g_theme.text3);
    f32 list_h = ui_modal_fit_h(ui_dp(44) * (f32)UW_MIN(n, 9), ui_dp(190));
    CLAY({ .id = CLAY_ID("sfx-list"), .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(list_h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4) },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        static const char *kinds[] = { "硬切", "交叉淡化（仅中墙）", "黑场过渡（仅中墙）", "全屏切屏" };
        for (int i = 0; i < n; i++) {
            UwClip *c = &p->clips[i];
            const UwAsset *a = project_find_asset(p, c->asset);
            bool last = i == n - 1, active = !last || p->loop;
            int sc = project_clip_scene(p, c);
            CLAY({ .layout = { .sizing = { UI_GROW_X, CLAY_SIZING_FIXED(ui_dp(40)) }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(8, 8, 0, 0) },
                   .backgroundColor = ui_col(i & 1 ? g_theme.panel : g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(6) }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM } }) {
                    ui_text(ui_fmt("%d → %d  %s", i + 1, last ? 1 : i + 2, a && a->name ? a->name : "片段"), FONT_MEDIUM, UI_FS_SMALL, active ? g_theme.text : g_theme.text3);
                    ui_text(sc >= 0 ? ui_fmt("场景：%s", p->scenes[sc].name) : "共用一套设计", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
                if (!active) { ui_text("最后一段，项目没有开启循环：没有过渡", FONT_REGULAR, UI_FS_SMALL, g_theme.text3); continue; }
                bool screen = c->screen_fx[0] || c->screen_code;
                int k = screen ? 3 : (int)c->transition;
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), UI_FIT } } }) {
                    if (ui_dropdown(ui_fmt("sfx-k-%d", i), &k, kinds, 4)) {
                        if (k == 3) editor_clip_set_screen_fx(c, c->screen_fx[0] ? c->screen_fx : fxcode_transition_name(S.all_fx), c->screen_code);
                        else { c->screen_fx[0] = 0; c->screen_code = NULL; c->transition = (UwTransition)k; editor_changed(true); }
                        screen = c->screen_fx[0] || c->screen_code;
                    }
                }
                if (screen) {
                    const char *nm2[40];
                    for (int j = 0; j < nt && j < 38; j++) nm2[j] = names[j];
                    nm2[nt] = "自定义（源码）";
                    int cur = c->screen_code ? nt : UW_MAX(fxcode_transition_find(c->screen_fx), 0);
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(150)), UI_FIT } } }) {
                        if (ui_dropdown(ui_fmt("sfx-f-%d", i), &cur, nm2, c->screen_code ? nt + 1 : nt) && cur < nt) editor_clip_set_screen_fx(c, fxcode_transition_name(cur), NULL);
                    }
                }
                if (screen || c->transition != UW_TR_CUT) {
                    f32 d = (f32)c->transition_dur;
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(84)), UI_FIT } } }) {
                        if (ui_drag_float(ui_fmt("sfx-d-%d", i), &d, 0.05f, 0.1f, 5.0f, "%.1f 秒")) { c->transition_dur = d; editor_changed(true); }
                    }
                }
                ui_spacer();
                if (screen && ui_button_sized(ui_fmt("sfx-c-%d", i), ICON_CODE, "源码", c->screen_code ? UI_BTN_ACCENT_SOFT : UI_BTN_GHOST, 0, 26)) {
                    UwId id;
                    snprintf(id, UW_ID_LEN, "%s", c->id);
                    ui_modal_close();
                    fx_code_open_transition(id);
                }
            }
        }
    }
    ui_scrollbar(CLAY_ID("sfx-list"));
    ui_modal_footer(); {
        ui_spacer();
        if (ui_button("sfx-close", NULL, "完成", UI_BTN_PRIMARY)) { editor_commit(); ui_modal_close(); }
    }
    ui_modal_end();
}
