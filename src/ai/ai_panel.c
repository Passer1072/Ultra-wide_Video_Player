/* AI side panel: conversation, tool-call cards, confirmations, input. */
#include "agent.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../api/api.h"
#include "../ui/ui.h"


static char g_input[4096];
static int g_last_count = -1;
static size_t g_last_len;
static bool g_stick_bottom = true;

static const char *k_suggestions[] = {
    "把左墙设计成科技风的企业欢迎页",
    "用中墙视频的主色调统一左右墙配色",
    "在右墙底部加一行滚动的欢迎标语",
    "检查当前排版问题并自动修正",
    "怎么设置开机自动全屏播放？",
};

/* ---- markdown-lite --------------------------------------------------------------------------- */
static void strip_inline(char *s) {
    char *w = s;
    for (char *p = s; *p; p++) {
        if (p[0] == '*' && p[1] == '*') { p++; continue; }
        if (*p == '`') continue;
        *w++ = *p;
    }
    *w = 0;
}

static void markdown(const char *idbase, const char *text, UwColor color) {
    if (!text || !text[0]) return;
    char *copy = uw_strdup(text);
    char *line = copy;
    int li = 0;
    bool in_code = false;
    while (line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *t = line;
        while (*t == ' ') t++;
        if (!strncmp(t, "```", 3)) { in_code = !in_code; line = nl ? nl + 1 : NULL; continue; }
        if (*t) {
            strip_inline(t);
            const char *id = ui_fmt("%s-l%d", idbase, li++);
            if (in_code) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 4, 4) },
                       .backgroundColor = ui_col(g_theme.panel3), .cornerRadius = UI_RADIUS_ALL(6) }) {
                    ui_paragraph(id, t, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.35f);
                }
            } else if (t[0] == '#') {
                while (*t == '#') t++;
                while (*t == ' ') t++;
                ui_paragraph(id, t, FONT_SEMIBOLD, UI_FS_BODY, color, 1.4f);
            } else if ((t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(10)), UI_FIT }, .padding = UI_PAD(2, 0, 0, 0) } }) {
                        ui_text("•", FONT_BOLD, UI_FS_BODY, g_theme.accent);
                    }
                    ui_paragraph(id, t + 2, FONT_REGULAR, UI_FS_BODY, color, 1.5f);
                }
            } else {
                ui_paragraph(id, t, FONT_REGULAR, UI_FS_BODY, color, 1.5f);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    uw_free(copy);
}

/* ---- pieces ---------------------------------------------------------------------------------------- */
static const char *call_summary(const AiCall *c) {
    yyjson_doc *d = c->args ? yyjson_read(c->args, strlen(c->args), 0) : NULL;
    yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
    const char *keys[] = { "text", "wall", "id", "name", "kind", "preset", "source", "time", NULL };
    char out[160] = { 0 };
    for (int i = 0; keys[i] && r; i++) {
        yyjson_val *v = yyjson_obj_get(r, keys[i]);
        if (yyjson_is_str(v)) {
            const char *s = yyjson_get_str(v);
            int w = wall_from_name(s);
            snprintf(out + strlen(out), sizeof out - strlen(out), "%s%s", out[0] ? " · " : "", w >= 0 ? project_wall_name((UwWallId)w) : s);
            if (strlen(out) > 60) break;
        } else if (yyjson_is_num(v)) {
            snprintf(out + strlen(out), sizeof out - strlen(out), "%s%g", out[0] ? " · " : "", yyjson_get_num(v));
        }
    }
    if (r && !out[0]) {
        yyjson_val *ops = yyjson_obj_get(r, "operations");
        if (yyjson_is_arr(ops)) snprintf(out, sizeof out, "%d 项操作", (int)yyjson_arr_size(ops));
    }
    if (d) yyjson_doc_free(d);
    return ui_str(out).chars;
}

/* ---- plan (update_plan tool) ------------------------------------------------------------------------- */
typedef struct PlanView { int n, done, active; const char *title[12]; int status[12]; } PlanView;   /* 0 pending 1 doing 2 done 3 skipped */

/* Latest plan the model published in `turn` (strings live in the frame arena). */
static bool plan_for_turn(int turn, PlanView *pv) {
    int count;
    AiMsg *msgs = ai_messages(&count);
    memset(pv, 0, sizeof *pv);
    pv->active = -1;
    for (int i = count - 1; i >= 0; i--) {
        if (msgs[i].turn != turn) { if (msgs[i].turn < turn) break; continue; }
        for (int k = (int)uw_vec_len(msgs[i].calls) - 1; k >= 0; k--) {
            AiCall *c = &msgs[i].calls[k];
            if (strcmp(c->name, "update_plan") || c->state == CALL_DENIED || !c->args) continue;
            yyjson_doc *d = yyjson_read(c->args, strlen(c->args), 0);
            yyjson_val *steps = d ? yyjson_obj_get(yyjson_doc_get_root(d), "steps") : NULL;
            size_t si, sn;
            yyjson_val *st;
            yyjson_arr_foreach(steps, si, sn, st) {
                if (pv->n >= 12) break;
                const char *t = yyjson_get_str(yyjson_obj_get(st, "title"));
                const char *ss = yyjson_get_str(yyjson_obj_get(st, "status"));
                if (!t) continue;
                int code = !ss ? 0 : !strcmp(ss, "done") ? 2 : !strcmp(ss, "in_progress") ? 1 : !strcmp(ss, "skipped") ? 3 : 0;
                pv->title[pv->n] = ui_str(t).chars;
                pv->status[pv->n] = code;
                if (code >= 2) pv->done++;
                if (code == 1 && pv->active < 0) pv->active = pv->n;
                pv->n++;
            }
            if (d) yyjson_doc_free(d);
            if (pv->n) return true;
        }
    }
    return false;
}

static bool is_first_plan_call(int mi, int ci, int turn) {
    int count;
    AiMsg *msgs = ai_messages(&count);
    for (int i = 0; i <= mi && i < count; i++) {
        if (msgs[i].turn != turn) continue;
        int lim = i == mi ? ci : (int)uw_vec_len(msgs[i].calls);
        for (int k = 0; k < lim; k++) if (!strcmp(msgs[i].calls[k].name, "update_plan")) return false;
    }
    return true;
}

static void plan_card(int turn, bool live) {
    PlanView pv;
    if (!plan_for_turn(turn, &pv)) return;
    bool finished = pv.done == pv.n;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(12, 12, 10, 10),
                       .childGap = (uint16_t)ui_dp(7) },
           .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(10),
           .border = { ui_col(finished ? ui_alpha(g_theme.success, 0.45f) : ui_alpha(g_theme.accent, 0.45f)), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(finished ? ICON_LIST_CHECKS : ICON_LIST_TODO, 14, finished ? g_theme.success : g_theme.accent);
            ui_text(finished ? "计划已完成" : "执行计划", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
            ui_spacer();
            ui_text(ui_fmt("%d / %d", pv.done, pv.n), FONT_MEDIUM, UI_FS_SMALL, g_theme.text3);
        }
        ui_progress(pv.n ? (f32)pv.done / (f32)pv.n : 0);
        for (int i = 0; i < pv.n; i++) {
            int stt = pv.status[i];
            const char *icon = stt == 2 ? ICON_CIRCLE_CHECK : stt == 1 ? ICON_CIRCLE_DOT : stt == 3 ? ICON_CIRCLE_MINUS : ICON_CIRCLE;
            UwColor ic = stt == 2 ? g_theme.success : stt == 1 ? g_theme.accent : g_theme.text3;
            UwColor tc = stt == 1 ? g_theme.text : stt == 0 ? g_theme.text2 : g_theme.text3;
            if (stt == 1 && live) ic = ui_mix(g_theme.accent, g_theme.accent_hover, 0.5f + 0.5f * sinf((f32)ui_time() * 5.0f));
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8) } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(14)), UI_FIT }, .padding = UI_PAD(0, 0, 2, 0) } }) { ui_icon(icon, 13, ic); }
                ui_paragraph(ui_fmt("plan-%d-%d", turn, i), pv.title[i], stt == 1 ? FONT_MEDIUM : FONT_REGULAR, UI_FS_SMALL, tc, 1.4f);
            }
        }
    }
    if (live && !finished) ui_request_redraw();
}

static void tool_card(int mi, int ci, AiCall *c) {
    if (!strcmp(c->name, "update_plan")) {
        if (is_first_plan_call(mi, ci, ai_messages(&(int){ 0 })[mi].turn)) {
            int count;
            AiMsg *msgs = ai_messages(&count);
            plan_card(msgs[mi].turn, ai_busy() && mi >= count - 2);
        }
        return;
    }
    Clay_ElementId id = ui_id(ui_fmt("aic-%d-%d", mi, ci));
    UiState s = ui_interact(id, c->state != CALL_CONFIRM);
    if (s.clicked) c->expanded = !c->expanded;
    const char *icon;
    UwColor ic;
    switch (c->state) {
    case CALL_OK: icon = ICON_CIRCLE_CHECK; ic = g_theme.success; break;
    case CALL_ERROR: icon = ICON_CIRCLE_X; ic = g_theme.danger; break;
    case CALL_DENIED: icon = ICON_BAN; ic = g_theme.text3; break;
    case CALL_SKIPPED: icon = ICON_CIRCLE_MINUS; ic = g_theme.text3; break;
    case CALL_CONFIRM: icon = ICON_SHIELD_ALERT; ic = g_theme.warning; break;
    default: icon = ICON_LOADER_CIRCLE; ic = g_theme.accent; break;
    }
    bool confirm = c->state == CALL_CONFIRM;
    const ApiCmd *cmd = api_find(c->name);
    bool readonly = cmd && (cmd->flags & API_READ);
    CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(10, 10, 7, 7),
                                 .childGap = (uint16_t)ui_dp(6) },
           .backgroundColor = ui_col(confirm ? ui_alpha(g_theme.warning, 0.10f) : ui_mix(g_theme.panel2, g_theme.panel3, s.hover_t * 0.6f)),
           .cornerRadius = UI_RADIUS_ALL(8),
           .border = { ui_col(confirm ? ui_alpha(g_theme.warning, 0.6f) : g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(icon, 14, ic);
            ui_text(confirm ? ui_fmt("AI 请求执行「%s」", ai_friendly_name(c->name)) : ai_friendly_name(c->name), FONT_MEDIUM, UI_FS_LABEL,
                    readonly ? g_theme.text2 : g_theme.text);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                ui_text(call_summary(c), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
            if (!confirm) ui_icon(c->expanded ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 12, g_theme.text3);
        }
        if (confirm) {
            if (cmd) ui_paragraph(ui_fmt("aic-d-%d-%d", mi, ci), cmd->desc, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
                if (ui_button_sized(ui_fmt("aic-ok-%d-%d", mi, ci), ICON_CHECK, "允许", UI_BTN_PRIMARY, -1, 28)) ai_confirm(mi, ci, true);
                if (ui_button_sized(ui_fmt("aic-all-%d-%d", mi, ci), ICON_CHECK_CHECK, "本轮全部允许", UI_BTN_SECONDARY, -1, 28)) ai_approve_all();
                if (ui_button_sized(ui_fmt("aic-no-%d-%d", mi, ci), ICON_X, "拒绝", UI_BTN_SECONDARY, -1, 28)) ai_confirm(mi, ci, false);
            }
        }
        if (c->expanded && !confirm) {
            char buf[700];
            snprintf(buf, sizeof buf, "参数：%s", c->args ? c->args : "{}");
            ui_paragraph(ui_fmt("aic-a-%d-%d", mi, ci), buf, FONT_REGULAR, 11.5f, g_theme.text2, 1.35f);
            snprintf(buf, sizeof buf, "结果：%.600s%s", c->result ? c->result : "", c->result && strlen(c->result) > 600 ? "…" : "");
            ui_paragraph(ui_fmt("aic-r-%d-%d", mi, ci), buf, FONT_REGULAR, 11.5f, g_theme.text3, 1.35f);
        }
    }
}

static void reasoning_block(const char *id, const char *text, bool *open, bool live) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    if (s.clicked && open) *open = !*open;
    int chars = 0;
    for (const char *p = text; *p;) { u32 cp; p += uw_utf8_decode(p, &cp); chars++; }
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_BRAIN, 13, g_theme.text3);
        ui_text(live ? ui_fmt("正在思考… %d 字", chars) : ui_fmt("思考过程 · %d 字", chars), FONT_MEDIUM, UI_FS_SMALL, ui_mix(g_theme.text3, g_theme.text2, s.hover_t));
        if (!live) ui_icon(open && *open ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 12, g_theme.text3);
    }
    if (open && *open) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 4, 0, 0) },
               .border = { ui_col(g_theme.border_strong), { 2, 0, 0, 0, 0 } } }) {
            char *t = uw_strndup(text, UW_MIN(strlen(text), (size_t)4000));
            ui_paragraph(ui_fmt("%s-t", id), t, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.45f);
            uw_free(t);
        }
    }
}

static void empty_state(void) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(6, 6, 20, 10),
                       .childGap = (uint16_t)ui_dp(10), .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(52)), CLAY_SIZING_FIXED(ui_dp(52)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(g_theme.accent_soft), .cornerRadius = UI_RADIUS_ALL(16) }) {
            ui_icon(ICON_SPARKLES, 24, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
        }
        ui_text("告诉 AI 你想要的效果", FONT_SEMIBOLD, UI_FS_H2, g_theme.text);
        ui_paragraph("ai-empty-sub", "AI 会直接调用软件内部功能完成布局、配色、动画和播放列表设置，每一轮修改都可以一键撤销。", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.5f);
    }
    for (int i = 0; i < (int)UW_ARRAY_COUNT(k_suggestions); i++) {
        Clay_ElementId sid = ui_idi("ai-sug", i);
        UiState s = ui_interact(sid, true);
        if (s.clicked) snprintf(g_input, sizeof g_input, "%s", k_suggestions[i]);
        CLAY({ .id = sid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(12, 12, 9, 9), .childGap = (uint16_t)ui_dp(8),
                                      .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ui_mix(g_theme.panel2, g_theme.panel3, s.hover_t)), .cornerRadius = UI_RADIUS_ALL(10),
               .border = { ui_col(ui_mix(g_theme.border, g_theme.accent, s.hover_t * 0.6f)), { 1, 1, 1, 1, 0 } } }) {
            ui_icon(i == 4 ? ICON_CIRCLE_HELP : ICON_WAND_SPARKLES, 13, g_theme.accent);
            ui_text(k_suggestions[i], FONT_REGULAR, UI_FS_LABEL, g_theme.text2);
        }
        if (s.hovered) ui_set_cursor(2);
    }
}

/* ---- panel ------------------------------------------------------------------------------------------------------- */
void editor_ai_panel(f32 width_dp) {
    UW_UNUSED(width_dp);
    const AiProvider *p = ai_provider();
    /* header */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 8, 0, 0), .childGap = (uint16_t)ui_dp(6),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        ui_icon(ICON_BOT, 16, g_theme.accent);
        ui_text("AI 助手", FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
        ui_spacer();
        /* provider / model chooser */
        if (p && g_settings.nproviders > 0) {
            const char *items[64];
            int map_p[64], map_m[64], n = 0, cur = 0;
            for (int i = 0; i < g_settings.nproviders && n < 64; i++) {
                AiProvider *pp = &g_settings.providers[i];
                int nm = pp->nmodels > 0 ? pp->nmodels : 1;
                for (int k = 0; k < nm && n < 64; k++) {
                    const char *model = pp->nmodels > 0 ? pp->models[k] : pp->model;
                    items[n] = ui_fmt("%s · %s", pp->name, model);
                    map_p[n] = i;
                    map_m[n] = k;
                    if (i == g_settings.active_provider && !strcmp(model, pp->model)) cur = n;
                    n++;
                }
            }
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(176)), UI_FIT } } }) {
                if (ui_dropdown("ai-model", &cur, items, n) && !ai_busy()) {
                    g_settings.active_provider = map_p[cur];
                    AiProvider *pp = &g_settings.providers[map_p[cur]];
                    if (pp->nmodels > 0) snprintf(pp->model, sizeof pp->model, "%s", pp->models[map_m[cur]]);
                    settings_save();
                }
            }
        }
        if (ui_icon_button("ai-new", ICON_SQUARE_PEN, "新对话", false)) ai_new_chat();
        if (ui_icon_button("ai-set", ICON_SETTINGS, "AI 供应商设置", false)) editor_open_settings(SET_TAB_AI);
        if (ui_icon_button("ai-close", ICON_X, "关闭 (Ctrl+J)", false)) E->ai_open = false;
    }
    /* messages */
    Clay_ElementId list_id = CLAY_ID("ai-list");
    int count;
    AiMsg *msgs = ai_messages(&count);
    AiStreamView sv;
    ai_stream_view(&sv);
    size_t total_len = (sv.content ? strlen(sv.content) : 0) + (sv.reasoning ? strlen(sv.reasoning) : 0) + (size_t)sv.ncalls;
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(list_id);
    if (sd.found && sd.scrollPosition) {
        f32 maxs = UW_MAX(0.0f, sd.contentDimensions.height - sd.scrollContainerDimensions.height);
        bool at_bottom = -sd.scrollPosition->y >= maxs - ui_dp(40);
        if (count != g_last_count || total_len != g_last_len) {
            if (g_stick_bottom || count != g_last_count) sd.scrollPosition->y = -maxs - ui_dp(400);
        } else {
            g_stick_bottom = at_bottom;
        }
    }
    g_last_count = count;
    g_last_len = total_len;
    CLAY({ .id = list_id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                      .padding = UI_PAD(14, 14, 12, 12), .childGap = (uint16_t)ui_dp(12) },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        if (count == 0 && ai_state() == AI_IDLE) empty_state();
        int last_turn_shown = -1;
        for (int i = 0; i < count; i++) {
            AiMsg *m = &msgs[i];
            if (m->role == AI_USER) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_PERCENT(0.88f), UI_FIT }, .padding = UI_PAD(12, 12, 8, 8) },
                           .backgroundColor = ui_col(g_theme.accent_soft), .cornerRadius = { ui_dp(12), ui_dp(12), ui_dp(12), ui_dp(4) } }) {
                        ui_paragraph(ui_fmt("aiu-%d", i), m->content, FONT_REGULAR, UI_FS_BODY, g_theme.text, 1.5f);
                    }
                }
            } else if (m->role == AI_NOTICE) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8) },
                       .backgroundColor = ui_col(m->error ? g_theme.danger_soft : g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(8) }) {
                    ui_icon(m->error ? ICON_TRIANGLE_ALERT : ICON_INFO, 13, m->error ? g_theme.danger : g_theme.text3);
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6) } }) {
                        ui_paragraph(ui_fmt("ain-%d", i), m->content, FONT_REGULAR, UI_FS_SMALL, m->error ? g_theme.danger : g_theme.text2, 1.45f);
                        if (m->error && i == count - 1 && !ai_busy()) {
                            CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6) } }) {
                                if (ui_button_sized("ai-retry", ICON_REFRESH_CW, "重试", UI_BTN_SECONDARY, 0, 26)) ai_retry();
                                if (ui_button_sized("ai-cfg", ICON_SETTINGS, "检查设置", UI_BTN_GHOST, 0, 26)) editor_open_settings(SET_TAB_AI);
                            }
                        }
                    }
                }
            } else {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
                    if (m->reasoning && m->reasoning[0]) reasoning_block(ui_fmt("air-%d", i), m->reasoning, &m->show_reasoning, false);
                    markdown(ui_fmt("aim-%d", i), m->content, g_theme.text);
                    for (int k = 0; k < (int)uw_vec_len(m->calls); k++) tool_card(i, k, &m->calls[k]);
                }
            }
            /* undo button after the last message of the latest finished turn */
            bool last_of_turn = (i == count - 1) || (msgs[i + 1].role == AI_USER);
            if (last_of_turn && m->role != AI_USER && m->turn != last_turn_shown && ai_can_undo_turn(m->turn)) {
                last_turn_shown = m->turn;
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
                    if (ui_button_sized("ai-undo", ICON_UNDO_2, "撤销本轮修改", UI_BTN_GHOST, 0, 26)) ai_undo_turn(m->turn);
                }
            }
        }
        /* in-flight response */
        if (ai_state() == AI_REQUESTING) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
                if (sv.reasoning && sv.reasoning[0]) reasoning_block("ai-live-r", sv.reasoning, NULL, true);
                if (sv.content && sv.content[0]) markdown("ai-live", sv.content, g_theme.text);
                for (int k = 0; k < sv.ncalls; k++) {
                    if (!sv.call_names[k][0]) continue;
                    CLAY({ .layout = { .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(10, 10, 6, 6) },
                           .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(8) }) {
                        ui_icon(ICON_LOADER_CIRCLE, 13, g_theme.accent);
                        ui_text(ui_fmt("准备：%s", ai_friendly_name(sv.call_names[k])), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                    }
                }
                if ((!sv.content || !sv.content[0]) && (!sv.reasoning || !sv.reasoning[0]) && !sv.ncalls) {
                    int dots = (int)(ui_time() * 3) % 4;
                    ui_text(dots == 0 ? "正在连接" : dots == 1 ? "正在连接 ·" : dots == 2 ? "正在连接 · ·" : "正在连接 · · ·", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                }
            }
        }
    }
    ai_free_stream_view(&sv);
    /* input */
    char why[256];
    bool ready = ai_ready(why, sizeof why);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(12, 12, 10, 10),
                       .childGap = (uint16_t)ui_dp(8) }, .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } } }) {
        if (!ready) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_col(ui_alpha(g_theme.warning, 0.12f)), .cornerRadius = UI_RADIUS_ALL(8) }) {
                ui_icon(ICON_KEY_ROUND, 13, g_theme.warning);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_paragraph("ai-why", why, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f); }
                if (ui_button_sized("ai-setup", NULL, "去设置", UI_BTN_PRIMARY, 0, 26)) editor_open_settings(SET_TAB_AI);
            }
        }
        if (ai_busy() && count > 0) {
            PlanView pv;
            int turn = msgs[count - 1].turn;
            if (plan_for_turn(turn, &pv) && pv.done < pv.n) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    ui_icon(ICON_LIST_TODO, 13, g_theme.accent);
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                        ui_text(ui_fmt("计划 %d/%d · %s", pv.done, pv.n, pv.active >= 0 ? pv.title[pv.active] : "进行中"), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                    }
                }
            }
        }
        bool submitted = false;
        ui_text_area("ai-input", g_input, sizeof g_input, "描述你想要的效果，Enter 发送，Shift+Enter 换行", 44, 140, &submitted);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            /* display order 手动 / 自动 / 无需  <->  setting 2 / 1 / 0 */
            static const char *modes[] = { "手动审批", "自动审批", "无需审批" };
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                int seg = 2 - UW_CLAMP(g_settings.ai_confirm_mode, 0, 2);
                if (ui_segmented("ai-approval", &seg, modes, NULL, 3)) { g_settings.ai_confirm_mode = 2 - seg; settings_save(); }
            }
            ui_tooltip_for(CLAY_ID("ai-approval"), "手动审批：AI 的每个修改操作都需要你批准\n自动审批：常规编辑直接执行，保存、删除、导出、开机自启、定时计划、遥控等系统级操作需要你批准\n无需审批：全部直接执行（每轮修改仍可一键撤销）");
            if (ai_busy()) {
                if (ui_button_sized("ai-stop", ICON_SQUARE, "停止", UI_BTN_DANGER, 0, 30)) ai_stop();
            } else {
                bool can = ready && g_input[0];
                if ((ui_button_sized("ai-send", ICON_SEND, "发送", can ? UI_BTN_PRIMARY : UI_BTN_SECONDARY, 0, 30) || submitted) && can) {
                    if (ai_send(g_input)) g_input[0] = 0;
                    g_stick_bottom = true;
                }
            }
        }
    }
}
