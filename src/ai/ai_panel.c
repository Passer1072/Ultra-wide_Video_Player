/* AI side panel: conversation, tool-call cards, confirmations, input. */
#include "agent.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../api/api.h"
#include "../ui/ui.h"
#include "../app/ui_nav.h"
#include "ai_sessions.h"
#include "../platform/window.h"
#include <time.h>
#include "../app/settings.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>


static char g_input[4096];

/* ---- attachments: files and pictures pasted / dropped / picked for the next message ------------------------------ */
#include "../platform/dialogs.h"
#include "stb_image_write.h"
typedef struct Attach { char path[600]; char name[128]; int kind; i64 size; int w, h; } Attach;   /* kind: 0 image, 1 media, 2 text, 3 other */
static Attach *g_att;     /* vec */
static bool g_sess_open;  /* the conversation list is unfolded */

static void png_sink(void *ctx, void *data, int size) {
    u8 **v = (u8 **)ctx;
    for (int i = 0; i < size; i++) uw_vec_push(*v, ((u8 *)data)[i]);
}

static bool ext_in(const char *p, const char *const *ext) { for (int i = 0; ext[i]; i++) if (uw_str_ends_with_ci(p, ext[i])) return true; return false; }
static const char *const k_text_ext[] = { ".txt", ".md", ".csv", ".json", ".lua", ".hlsl", ".hlsli", ".uwplugin", ".uwtpl", ".uwvenue", ".srt", ".ass",
                                          ".xml", ".html", ".htm", ".js", ".css", ".ini", ".log", ".yaml", ".yml", ".c", ".h", ".py", NULL };

static void attach_add(const char *path) {
    if (uw_vec_len(g_att) >= 12) { ui_toast(UI_TOAST_WARNING, "附件最多 12 个"); return; }
    for (size_t i = 0; i < uw_vec_len(g_att); i++) if (!strcmp(g_att[i].path, path)) return;
    Attach a;
    memset(&a, 0, sizeof a);
    snprintf(a.path, sizeof a.path, "%s", path);
    snprintf(a.name, sizeof a.name, "%s", uw_path_filename(path));
    a.size = uw_file_size(path);
    if (a.size < 0) { ui_toast(UI_TOAST_ERROR, "无法读取 %s", a.name); return; }
    a.kind = uw_is_media_ext(path, UW_FILES_IMAGE) ? 0 : uw_is_media_ext(path, UW_FILES_MEDIA) ? 1 : ext_in(path, k_text_ext) ? 2 : 3;
    uw_vec_push(g_att, a);
    g_sess_open = false;
    ui_request_redraw();
}

void ai_panel_attach_files(char **paths, int n) {
    for (int i = 0; i < n; i++) if (paths[i]) attach_add(paths[i]);
}

bool ai_panel_over(void) { return Clay_PointerOver(CLAY_ID("ai")); }

/* a picture on the clipboard -> a PNG next to the other analysis files */
static bool attach_clipboard_image(void) {
    u8 *px;
    int w, h;
    if (!uw_clipboard_image(&px, &w, &h)) return false;
    char *base = uw_localappdata_dir();
    char *dir = uw_path_join(base, "attachments");
    uw_mkdirs(dir);
    time_t now = time(NULL);
    struct tm tmv;
    localtime_s(&tmv, &now);
    char nm[64];
    snprintf(nm, sizeof nm, "粘贴图片_%04d%02d%02d_%02d%02d%02d.png", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    char *path = uw_path_join(dir, nm);
    /* stb writes by narrow path: encode to memory, then write the (unicode) file */
    u8 *png = NULL;
    bool ok = stbi_write_png_to_func(png_sink, &png, w, h, 4, px, w * 4) && uw_vec_len(png) && uw_write_file(path, png, uw_vec_len(png));
    uw_vec_free(png);
    if (ok) attach_add(path);
    uw_free(px);
    uw_free(path);
    uw_free(dir);
    uw_free(base);
    return ok;
}

/* what the model gets about the attachments, and the line shown in the chat */
static void attach_compose(UwStr *api, UwStr *shown) {
    if (!uw_vec_len(g_att)) return;
    uw_str_append(api, "\n\n[用户附带的文件]\n");
    uw_str_append(shown, "附件：");
    for (size_t i = 0; i < uw_vec_len(g_att); i++) {
        Attach *a = &g_att[i];
        uw_str_appendf(shown, "%s%s", i ? "、" : "", a->name);
        if (a->kind == 0) {
            uw_str_appendf(api, "- 图片「%s」：%s（%.0f KB）。看内容用 look_at {target:\"image\", path}；放到墙上先 import_files 导入。\n", a->name, a->path, a->size / 1024.0);
        } else if (a->kind == 1) {
            uw_str_appendf(api, "- 素材文件「%s」：%s（%.1f MB）。需要时用 import_files 导入。\n", a->name, a->path, a->size / 1048576.0);
        } else if (a->kind == 2) {
            void *data = NULL;
            size_t n = 0;
            if (uw_read_file(a->path, &data, &n)) {
                size_t lim = 24 * 1024;
                bool cut = n > lim;
                size_t m = cut ? lim : n;
                while (cut && m > 0 && (((u8 *)data)[m] & 0xC0) == 0x80) m--;       /* never in the middle of a character */
                uw_str_appendf(api, "- 文本文件「%s」：%s%s。内容%s：\n```\n%.*s\n```\n", a->name, a->path,
                               uw_str_ends_with_ci(a->path, ".uwplugin") ? "（插件文件，可以 import_plugin 导入）" : "",
                               cut ? "（太长，只附了前 24 KB）" : "", (int)m, (const char *)data);
                uw_free(data);
            } else uw_str_appendf(api, "- 文件「%s」：%s（读取失败）\n", a->name, a->path);
        } else {
            uw_str_appendf(api, "- 文件「%s」：%s（%.1f MB，这种类型不能直接读取内容）\n", a->name, a->path, a->size / 1048576.0);
        }
    }
}

static bool send_now(void) {
    UwStr api = { 0 }, shown = { 0 };
    attach_compose(&api, &shown);
    bool ok = ai_send_with(g_input, shown.ptr, api.ptr);
    uw_free(api.ptr);
    uw_free(shown.ptr);
    if (ok) { g_input[0] = 0; uw_vec_free(g_att); g_att = NULL; }
    return ok;
}

static void attach_row(void) {
    if (!uw_vec_len(g_att)) return;
    int del = -1;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4) } }) {
        for (size_t i = 0; i < uw_vec_len(g_att); i++) {
            Attach *a = &g_att[i];
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(28)) }, .padding = UI_PAD(8, 4, 0, 0), .childGap = (uint16_t)ui_dp(6),
                               .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                   .backgroundColor = ui_col(g_theme.panel2), .cornerRadius = UI_RADIUS_ALL(6), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
                ui_icon(a->kind == 0 ? ICON_IMAGE : a->kind == 2 ? ICON_FILE_TEXT : ICON_FILE, 13, g_theme.accent);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                    ui_text(a->name, FONT_REGULAR, UI_FS_SMALL, g_theme.text);
                }
                ui_text(a->size >= 1048576 ? ui_fmt("%.1f MB", a->size / 1048576.0) : ui_fmt("%.0f KB", a->size / 1024.0 + 0.5), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                if (ui_icon_button_sized(ui_fmt("ai-att-x-%d", (int)i), ICON_X, "移除这个附件", false, 22, 12)) del = (int)i;
            }
        }
    }
    if (del >= 0) uw_vec_remove(g_att, (size_t)del);
}
static int g_last_count = -1;
static size_t g_last_len;
static bool g_stick_bottom = true;
static int  g_snap_frames;            /* frames left in which the list is put back at its bottom */
static bool g_live_reason_open;       /* the thinking of the answer in flight is unfolded */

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

/* [label](url) -> label stays in the sentence; uw:// targets become buttons below the line (AI jump buttons).
   Other URLs keep only their label: the assistant cannot send the user to arbitrary web pages. */
typedef struct MdLink { char label[64]; char url[160]; } MdLink;

static int extract_links(char *t, MdLink *out, int max, char *rest, size_t restn) {
    int n = 0;
    char *w = t;
    size_t ro = 0;
    for (char *p = t; *p;) {
        char *close, *paren, *end;
        if (*p == '[' && (close = strchr(p + 1, ']')) && close[1] == '(' && (end = strchr(close + 2, ')'))) {
            paren = close + 2;
            size_t ll = (size_t)(close - p - 1), ul = (size_t)(end - paren);
            if (n < max && ul >= 5 && !strncmp(paren, "uw://", 5)) {
                snprintf(out[n].label, sizeof out[n].label, "%.*s", (int)UW_MIN(ll, sizeof out[n].label - 1), p + 1);
                snprintf(out[n].url, sizeof out[n].url, "%.*s", (int)UW_MIN(ul, sizeof out[n].url - 1), paren);
                n++;
            }
            memmove(w, p + 1, ll);
            w += ll;
            p = end + 1;
            continue;
        }
        if (!strncmp(p, "uw://", 5)) {   /* bare link: becomes a button, the URL itself is not shown */
            char *e = p + 5;
            while (*e && (u8)*e < 0x80 && *e != ' ' && *e != ')' && *e != ',' && *e != '\t') e++;
            if (n < max) {
                out[n].label[0] = 0;
                snprintf(out[n].url, sizeof out[n].url, "%.*s", (int)UW_MIN((size_t)(e - p), sizeof out[n].url - 1), p);
                n++;
            }
            p = e;
            continue;
        }
        if (ro + 1 < restn) rest[ro++] = *p;
        *w++ = *p++;
    }
    *w = 0;
    rest[ro] = 0;
    return n;
}

static bool only_decoration(const char *t) {
    for (const u8 *p = (const u8 *)t; *p; p++)
        if (*p > ' ' && !strchr("-*+:：，,。.、|·", *p) && *p < 0x80) return false;
        else if (*p >= 0x80) {   /* any CJK / other text */
            if (!strncmp((const char *)p, "：", 3) || !strncmp((const char *)p, "，", 3) || !strncmp((const char *)p, "。", 3) || !strncmp((const char *)p, "、", 3) || !strncmp((const char *)p, "·", 2)) {
                p += (*p >= 0xE0 ? 2 : 1);
                continue;
            }
            return false;
        }
    return true;
}

static void link_buttons(const char *id, MdLink *links, int n) {
    for (int i = 0; i < n; i += 2) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            for (int k = i; k < n && k < i + 2; k++) {
                const char *label = links[k].label[0] ? links[k].label : ui_nav_describe(links[k].url);
                if (ui_button_sized(ui_fmt("%s-a%d", id, k), ICON_ARROW_UP_RIGHT, label, UI_BTN_ACCENT_SOFT, 0, 28)) {
                    char err[512];
                    if (!ui_nav_open(links[k].url, err, sizeof err)) ui_toast(UI_TOAST_ERROR, "无法跳转：%s", err);
                }
                ui_tooltip_for(ui_id(ui_fmt("%s-a%d", id, k)), ui_nav_describe(links[k].url));
            }
        }
    }
}

/* user bubbles: cited conversations / jump links become buttons under the text */
static void paragraph_links(const char *id, const char *text, int style, f32 size, UwColor color) {
    if (!strstr(text, "uw://")) { ui_paragraph(id, text, style, size, color, 1.5f); return; }
    char *t = uw_strdup(text), rest[512];
    MdLink links[6];
    int n = extract_links(t, links, 6, rest, sizeof rest);
    if (t[0] && !only_decoration(rest)) ui_paragraph(id, t, style, size, color, 1.5f);
    link_buttons(id, links, n);
    uw_free(t);
}

/* ---- conversations ("会话") ----------------------------------------------------------------------------------- */
void ai_panel_show_sessions(bool on) { g_sess_open = on; }
void ai_panel_set_input(const char *text) { snprintf(g_input, sizeof g_input, "%s", text ? text : ""); g_sess_open = false; }

void ai_panel_custom_template(const char *brand, const char *style, int variants) {
    if (!uw_vec_len(E->proj->clips)) { ui_toast(UI_TOAST_WARNING, "播放列表里还没有视频，先把主视频加进来"); return; }
    UwStr u = { 0 };
    uw_str_append(&u, "请根据当前主视频，为左右墙和中墙两侧区域定制一套模板。");
    if (brand && brand[0]) uw_str_appendf(&u, "单位 / 品牌名称：%s。", brand);
    if (style && style[0]) uw_str_appendf(&u, "风格偏好：%s。", style);
    if (variants >= 3) uw_str_append(&u, "请做 3 个方向明显不同的方案，分别保存为模板，最后保留你最推荐的一个在画布上。");
    E->ai_open = true;
    g_sess_open = false;
    char why[256];
    if (!g_settings.ai_vision_notice)
        ui_toast(UI_TOAST_INFO, "AI 会收到从视频里挑出的十几张画面和讲话的文字稿；声音和画面文字的识别都在本机完成");
    if (ai_ready(why, sizeof why) && !ai_busy()) {
        if (ai_send(u.ptr)) { g_input[0] = 0; g_stick_bottom = true; }   /* (u: an example prompt) */
    } else {
        snprintf(g_input, sizeof g_input, "%s", u.ptr);
        ui_toast(UI_TOAST_INFO, ai_busy() ? "AI 正在工作，已把请求放进输入框" : "先在「设置 › AI 助手」里填好 Key，请求已放进输入框");
    }
    uw_free(u.ptr);
}

/* the folder or picture a finished vision call left behind ("what the AI saw") */
static bool call_seen_path(const AiCall *c, char *out, size_t n) {
    if (!c->result || (strcmp(c->name, "analyze_video") && strcmp(c->name, "look_at") && strcmp(c->name, "inspect_video") && strcmp(c->name, "review_design"))) return false;
    yyjson_doc *d = yyjson_read(c->result, strlen(c->result), 0);
    yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
    if (yyjson_obj_get(r, "result")) r = yyjson_obj_get(r, "result");
    const char *p = yyjson_get_str(yyjson_obj_get(r, "image_file"));
    if (!p) p = yyjson_get_str(yyjson_obj_get(r, "storyboard_dir"));
    if (p) snprintf(out, n, "%s", p);
    if (d) yyjson_doc_free(d);
    return p != NULL;
}
static char g_rename_id[24], g_rename_buf[64], g_del_id[24], g_drag_id[24];
static f32  g_drag_y0;
static bool g_dragging, g_just_dropped;   /* the release that ends a drag is not a click */

static const char *when_text(i64 t) {
    time_t a_t = (time_t)t, now = time(NULL);
    struct tm a, b;
    localtime_s(&a, &a_t);
    localtime_s(&b, &now);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) return ui_fmt("今天 %02d:%02d", a.tm_hour, a.tm_min);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday - 1) return ui_fmt("昨天 %02d:%02d", a.tm_hour, a.tm_min);
    if (a.tm_year == b.tm_year) return ui_fmt("%d月%d日", a.tm_mon + 1, a.tm_mday);
    return ui_fmt("%d-%02d-%02d", a.tm_year + 1900, a.tm_mon + 1, a.tm_mday);
}

static void session_bar(void) {
    const AiSessionInfo *cur = ai_sessions_find(ai_sessions_current());
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(8, 8, 6, 6), .childGap = (uint16_t)ui_dp(4),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        Clay_ElementId bid = CLAY_ID("ai-sess-bar");
        UiState s = ui_interact(bid, true);
        if (s.clicked) { g_sess_open = !g_sess_open; g_del_id[0] = 0; }
        CLAY({ .id = bid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(28)) }, .padding = UI_PAD(8, 6, 0, 0), .childGap = (uint16_t)ui_dp(6),
                                      .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(g_sess_open ? g_theme.accent_soft : ui_alpha(g_theme.panel3, s.hover_t)), .cornerRadius = UI_RADIUS_ALL(7) }) {
            ui_icon(ICON_MESSAGES_SQUARE, 13, g_theme.text2);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                ui_text(cur ? cur->title : "新对话", FONT_MEDIUM, UI_FS_LABEL, g_theme.text);
            }
            ui_icon(g_sess_open ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 13, g_theme.text3);
        }
        ui_tooltip_for(bid, "切换、重命名、复制、排序和删除会话");
        if (ui_icon_button("ai-new", ICON_SQUARE_PEN, "新会话", false)) { ai_sessions_new(); g_sess_open = false; }
    }
}

static void session_row(int i, const AiSessionInfo *s, int nrows) {
    UW_UNUSED(nrows);
    bool cur = !strcmp(s->id, ai_sessions_current());
    bool renaming = !strcmp(g_rename_id, s->id);
    Clay_ElementId rid = ui_idi("ai-sess", i), gid = ui_idi("ai-sess-grip", i);
    UiState st = ui_interact(rid, true);
    UiState gs = ui_interact(gid, true);
    if (gs.pressed) { snprintf(g_drag_id, sizeof g_drag_id, "%s", s->id); g_drag_y0 = ui_mouse()->y; }
    if (!strcmp(g_drag_id, s->id) && ui_mouse()->down[0] && fabsf(ui_mouse()->y - g_drag_y0) > ui_dp(4)) g_dragging = true;
    bool dragged = g_dragging && !strcmp(g_drag_id, s->id);
    if (st.double_clicked && !renaming) {
        snprintf(g_rename_id, sizeof g_rename_id, "%s", s->id);
        snprintf(g_rename_buf, sizeof g_rename_buf, "%s", s->title);
        renaming = true;
    } else if (st.clicked && !renaming && !g_dragging && !g_just_dropped && !gs.clicked) {
        ai_sessions_open(s->id);
        g_sess_open = false;
        g_stick_bottom = true;
    }
    bool show_actions = st.hover_t > 0.05f || cur || renaming || !strcmp(g_del_id, s->id);
    UwColor bg = cur ? g_theme.accent_soft : ui_alpha(g_theme.panel3, st.hover_t * 0.8f);
    CLAY({ .id = rid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(4, 6, 6, 6), .childGap = (uint16_t)ui_dp(4),
                                  .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(dragged ? ui_alpha(g_theme.accent, 0.18f) : bg), .cornerRadius = UI_RADIUS_ALL(8) }) {
        CLAY({ .id = gid, .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(16)), CLAY_SIZING_FIXED(ui_dp(28)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
            ui_icon(ICON_GRIP_VERTICAL, 13, gs.hover_t > 0.1f || dragged ? g_theme.text2 : g_theme.text3);
        }
        if (gs.hovered) ui_set_cursor(4);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) }, .clip = { .horizontal = true } }) {
            if (renaming) {
                ui_text_input("ai-sess-ren", g_rename_buf, sizeof g_rename_buf, "会话名称");
                if (ui_key_pressed(VK_RETURN)) { ui_consume_key(VK_RETURN); ai_sessions_rename(s->id, g_rename_buf); g_rename_id[0] = 0; }
                else if (ui_key_pressed(VK_ESCAPE)) { ui_consume_key(VK_ESCAPE); g_rename_id[0] = 0; }
            } else {
                ui_text(s->title, cur ? FONT_SEMIBOLD : FONT_REGULAR, UI_FS_LABEL, g_theme.text);
                ui_text(ui_fmt("%s · %d 条消息%s", when_text(s->updated), s->messages, cur ? " · 当前" : ""), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
        }
        if (show_actions) {
            if (renaming) {
                if (ui_icon_button_sized(ui_fmt("ai-sr-ok-%d", i), ICON_CHECK, "确定", false, 24, 13)) { ai_sessions_rename(s->id, g_rename_buf); g_rename_id[0] = 0; }
            } else if (!strcmp(g_del_id, s->id)) {
                if (ui_button_sized(ui_fmt("ai-sd-yes-%d", i), ICON_TRASH_2, "删除", UI_BTN_DANGER, 0, 24)) { ai_sessions_delete(s->id); g_del_id[0] = 0; }
                if (ui_icon_button_sized(ui_fmt("ai-sd-no-%d", i), ICON_X, "取消", false, 24, 13)) g_del_id[0] = 0;
            } else {
                if (ui_icon_button_sized(ui_fmt("ai-sr-%d", i), ICON_PENCIL, "重命名（也可双击）", false, 24, 13)) {
                    snprintf(g_rename_id, sizeof g_rename_id, "%s", s->id);
                    snprintf(g_rename_buf, sizeof g_rename_buf, "%s", s->title);
                }
                if (ui_icon_button_sized(ui_fmt("ai-sc-%d", i), ICON_COPY, "复制会话", false, 24, 13)) {
                    if (ai_sessions_duplicate(s->id)) ui_toast(UI_TOAST_SUCCESS, "已复制会话「%s」", s->title);
                }
                if (ui_icon_button_sized(ui_fmt("ai-sl-%d", i), ICON_LINK, "复制会话链接（粘贴到对话里即可引用，点击可打开）", false, 24, 13)) {
                    char *l = ai_sessions_link(s->id);
                    uw_clipboard_set(l);
                    uw_free(l);
                    ui_toast(UI_TOAST_SUCCESS, "已复制会话链接");
                }
                if (!cur && ui_icon_button_sized(ui_fmt("ai-sq-%d", i), ICON_QUOTE, "在当前对话中引用这个会话", false, 24, 13)) {
                    size_t len = strlen(g_input);
                    snprintf(g_input + len, sizeof g_input - len, "%suw://ai/session/%s ", len && g_input[len - 1] != ' ' ? " " : "", s->id);
                    g_sess_open = false;
                    ui_toast(UI_TOAST_INFO, "已在输入框中引用「%s」，AI 会参考它的内容", s->title);
                }
                if (ui_icon_button_sized(ui_fmt("ai-sd-%d", i), ICON_TRASH_2, "删除会话", false, 24, 13)) snprintf(g_del_id, sizeof g_del_id, "%s", s->id);
            }
        }
    }
}

static void drop_line(void) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(2)) } }, .backgroundColor = ui_col(g_theme.accent), .cornerRadius = UI_RADIUS_ALL(1) }) {}
}

static void sessions_view(void) {
    const AiSessionInfo *ls;
    int n = ai_sessions_list(&ls);
    /* where a dragged row would land (rects of the previous frame) */
    int drop = -1;
    g_just_dropped = false;
    if (g_dragging) {
        drop = n;
        for (int i = 0; i < n; i++) {
            UwRect r = ui_rect_of(ui_idi("ai-sess", i));
            if (ui_mouse()->y < r.y + r.h * 0.5f) { drop = i; break; }
        }
        ui_set_cursor(4);
        if (!ui_mouse()->down[0]) {
            int from = -1;
            for (int i = 0; i < n; i++) if (!strcmp(ls[i].id, g_drag_id)) from = i;
            if (from >= 0) ai_sessions_move(g_drag_id, drop > from ? drop - 1 : drop);
            g_dragging = false;
            g_just_dropped = true;
            g_drag_id[0] = 0;
            n = ai_sessions_list(&ls);
        }
    } else if (!ui_mouse()->down[0]) g_drag_id[0] = 0;
    CLAY({ .id = CLAY_ID("ai-sessions"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                     .padding = UI_PAD(10, 10, 10, 10), .childGap = (uint16_t)ui_dp(4) },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                if (ui_button_sized("ai-sess-new2", ICON_PLUS, "新建会话", UI_BTN_ACCENT_SOFT, -1, 32)) { ai_sessions_new(); g_sess_open = false; }
            }
            ui_help("ai-sess-help", "点击一个会话：打开它\n双击：重命名\n拖动左侧的把手：调整顺序\n链接按钮：复制会话链接，粘贴到对话里就能让 AI 参考那次对话");
        }
        for (int i = 0; i < n; i++) {
            if (drop == i) drop_line();
            session_row(i, &ls[i], n);
        }
        if (drop == n) drop_line();
    }
    ui_scrollbar(CLAY_ID("ai-sessions"));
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
            MdLink links[6];
            char rest[512];
            int nl_ = in_code ? 0 : extract_links(t, links, 6, rest, sizeof rest);
            /* a line that is only links (and list markers / punctuation) becomes just the buttons */
            if (nl_ && only_decoration(rest)) { link_buttons(id, links, nl_); line = nl ? nl + 1 : NULL; continue; }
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
            if (nl_) link_buttons(id, links, nl_);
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
        if (c->state == CALL_RUNNING) {          /* a long job: what it is doing right now, and a way out */
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } }, .clip = { .horizontal = true } }) {
                    ui_text(c->progress[0] ? c->progress : "正在进行…", FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                }
                if (ui_button_sized(ui_fmt("aic-cancel-%d-%d", mi, ci), ICON_X, "取消", UI_BTN_SECONDARY, 0, 24)) ai_stop();
            }
            ui_request_redraw();
        }
        char seen[600];
        if (c->state == CALL_OK && call_seen_path(c, seen, sizeof seen)) {
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                if (ui_button_sized(ui_fmt("aic-seen-%d-%d", mi, ci), ICON_IMAGES, "AI 看到的画面", UI_BTN_GHOST, 0, 24)) {
                    wchar_t *w = uw_utf8_to_wide(seen);
                    uw_shell_open(w, NULL);
                    uw_free(w);
                }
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

/* Size of a piece of text in tokens. The provider only reports totals per request, so this is its own rule of thumb:
   a Chinese character is about 0.6 token, an English letter about 0.3. */
static int approx_tokens(const char *text) {
    f64 t = 0;
    for (const u8 *p = (const u8 *)text; *p; p++) {
        if (*p < 0x80) t += 0.3;
        else if ((*p & 0xC0) != 0x80) t += 0.6;
    }
    return (int)(t + 0.5);
}

static void reasoning_block(const char *id, const char *text, bool *open, bool live) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    if (s.clicked && open) *open = !*open;
    int tok = approx_tokens(text);
    CLAY({ .id = eid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_BRAIN, 13, live ? g_theme.accent : g_theme.text3);
        ui_text(live ? ui_fmt("正在思考… 约 %d Tokens", tok) : ui_fmt("思考过程 · 约 %d Tokens", tok), FONT_MEDIUM, UI_FS_SMALL,
                ui_mix(g_theme.text3, g_theme.text2, s.hover_t));
        ui_icon(open && *open ? ICON_CHEVRON_UP : ICON_CHEVRON_DOWN, 12, g_theme.text3);
    }
    if (s.hovered) ui_set_cursor(2);
    if (open && *open) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .padding = UI_PAD(10, 4, 0, 0) },
               .border = { ui_col(g_theme.border_strong), { 2, 0, 0, 0, 0 } } }) {
            /* in flight: the latest part (it grows every frame); finished: all of it. One paragraph per line of the text. */
            const char *p = text;
            size_t n = strlen(text);
            if (live && n > 2400) {
                p = text + n - 2400;
                while (((u8)*p & 0xC0) == 0x80) p++;
                ui_text("…", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
            for (int k = 0; *p && k < 400; ) {
                const char *e = strchr(p, '\n');
                size_t len = e ? (size_t)(e - p) : strlen(p);
                if (len > 0) {
                    char *t = uw_strndup(p, len);
                    ui_paragraph(ui_fmt("%s-t%d", id, k++), t, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.45f);
                    uw_free(t);
                }
                p += len;
                if (*p == '\n') p++;
            }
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
        if (ui_icon_button("ai-set", ICON_SETTINGS, "AI 供应商设置", false)) editor_open_settings(SET_TAB_AI);
        if (ui_icon_button("ai-close", ICON_X, "关闭 (Ctrl+J)", false)) E->ai_open = false;
    }
    session_bar();
    /* messages */
    Clay_ElementId list_id = CLAY_ID("ai-list");
    int count;
    AiMsg *msgs = ai_messages(&count);
    AiStreamView sv;
    ai_stream_view(&sv);
    size_t total_len = (sv.content ? strlen(sv.content) : 0) + (sv.reasoning ? strlen(sv.reasoning) : 0) + (size_t)sv.ncalls;
    Clay_ScrollContainerData sd = Clay_GetScrollContainerData(list_id);
    bool can_jump = false;
    if (sd.found && sd.scrollPosition) {
        f32 maxs = UW_MAX(0.0f, sd.contentDimensions.height - sd.scrollContainerDimensions.height);
        bool at_bottom = -sd.scrollPosition->y >= maxs - ui_dp(40);
        bool changed = count != g_last_count || total_len != g_last_len;
        static char last_sess[24];
        const char *cur_sess = ai_sessions_current();
        bool other = cur_sess && strcmp(cur_sess, last_sess) != 0;
        if (cur_sess) snprintf(last_sess, sizeof last_sess, "%s", cur_sess);
        if (g_last_count <= 0 || count < g_last_count || other) { g_stick_bottom = true; if (other) changed = true; }   /* another conversation: show its end */
        if (ui_mouse()->wheel_y > 0 && Clay_PointerOver(list_id)) { g_stick_bottom = false; g_snap_frames = 0; }   /* scrolling up to read */
        else if (!changed && g_snap_frames == 0) g_stick_bottom = at_bottom;
        if (changed && g_stick_bottom) g_snap_frames = 3;
        /* Exactly the bottom as laid out last frame, repeated for a few frames until the new text is measured. (Going
           past the bottom "to be safe" made the whole list jump up and back on every streamed token.) */
        if (g_snap_frames > 0) { sd.scrollPosition->y = -maxs; g_snap_frames--; ui_request_redraw(); }
        can_jump = !g_stick_bottom && maxs > ui_dp(40) && !at_bottom;
    }
    g_last_count = count;
    g_last_len = total_len;
    if (g_sess_open) sessions_view();
    else CLAY({ .id = list_id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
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
                        paragraph_links(ui_fmt("aiu-%d", i), m->content, FONT_REGULAR, UI_FS_BODY, g_theme.text);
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
                if (sv.reasoning && sv.reasoning[0]) reasoning_block("ai-live-r", sv.reasoning, &g_live_reason_open, true);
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
    if (!g_sess_open) {
        if (ui_scrollbar(list_id)) { g_stick_bottom = false; g_snap_frames = 0; }
        if (can_jump) {
            CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = list_id.id, .zIndex = 21,
                                 .attachPoints = { CLAY_ATTACH_POINT_CENTER_BOTTOM, CLAY_ATTACH_POINT_CENTER_BOTTOM }, .offset = { 0, -ui_dp(10) } } }) {
                if (ui_button_sized("ai-to-bottom", ICON_ARROW_DOWN, "回到底部", UI_BTN_SECONDARY, 0, 28)) { g_stick_bottom = true; g_snap_frames = 3; }
            }
        }
    }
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
        /* Ctrl+V of files (copied in Explorer) or of a picture (screenshot): attachments instead of text */
        if (ui_has_focus("ai-input") && (ui_mods() & UW_MOD_CTRL) && ui_key_pressed('V')) {
            char **files = uw_clipboard_files();
            if (files) { ui_consume_key('V'); ai_panel_attach_files(files, (int)uw_vec_len(files)); uw_free_paths(files); }
            else if (attach_clipboard_image()) ui_consume_key('V');
        }
        attach_row();
        ui_text_area("ai-input", g_input, sizeof g_input, uw_vec_len(g_att) ? "说说要拿这些附件做什么，Enter 发送" : "描述你想要的效果，Enter 发送，Shift+Enter 换行；可以粘贴或拖入图片、文件", 44, 140, &submitted);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            /* display order 手动 / 自动 / 无需  <->  setting 2 / 1 / 0 */
            static const char *modes[] = { "手动审批", "自动审批", "无需审批" };
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
                int seg = 2 - UW_CLAMP(g_settings.ai_confirm_mode, 0, 2);
                if (ui_segmented("ai-approval", &seg, modes, NULL, 3)) { g_settings.ai_confirm_mode = 2 - seg; settings_save(); }
            }
            ui_tooltip_for(CLAY_ID("ai-approval"), "手动审批：AI 的每个修改操作都需要你批准\n自动审批：常规编辑直接执行，保存、删除、导出、开机自启、定时计划、遥控等系统级操作需要你批准\n无需审批：全部直接执行（每轮修改仍可一键撤销）");
            if (ui_icon_button("ai-attach", ICON_PAPERCLIP, "添加附件（图片、文档、视频…），也可以直接粘贴或拖进来", false)) {
                char **fs = uw_dialog_open(E && E->win ? uw_window_hwnd(E->win) : NULL, "给 AI 的附件", UW_FILES_ANY, true);
                if (fs) { ai_panel_attach_files(fs, (int)uw_vec_len(fs)); uw_free_paths(fs); }
            }
            if (ai_busy()) {
                if (ui_button_sized("ai-stop", ICON_SQUARE, "停止", UI_BTN_DANGER, 0, 30)) ai_stop();
            } else {
                bool can = ready && (g_input[0] || uw_vec_len(g_att));
                if ((ui_button_sized("ai-send", ICON_SEND, "发送", can ? UI_BTN_PRIMARY : UI_BTN_SECONDARY, 0, 30) || submitted) && can) {
                    send_now();
                    g_stick_bottom = true;
                    g_sess_open = false;
                }
            }
        }
    }
}
