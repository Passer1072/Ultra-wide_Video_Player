/* Play mode: a small player around PlayerCore - playlist, transport bar, true fullscreen (F11). */
#include "app_mode.h"
#include "player_core.h"
#include "ui_host.h"
#include "settings.h"
#include "editor_ui.h"
#include "../ui/ui_chrome.h"
#include "../platform/dialogs.h"
#include "../project/package.h"
#include "../media/media.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")

typedef struct PlayItem {
    char path[260];
    f64  duration;        /* 0 = unknown */
    bool interactive;     /* contains interactive scripts */
    bool missing;         /* file not found / unreadable */
} PlayItem;

static struct {
    UwWindow *win;
    PlayerCore core;
    PlayItem *items;      /* vec */
    int  cur;             /* index being played, -1 = nothing */
    bool end_handled;
    bool want_fullscreen; /* go fullscreen once the window exists (exhibition display attached) */
    f64  last_input;      /* mouse / key activity: the controls hide while fullscreen and idle */
    f32  last_mx, last_my;
    bool cursor_hidden;
    f64  esc_first;
    /* seek bar */
    bool seeking;
    f32  seek_t;
    f64  seek_sent;
    /* playlist drag (reorder) */
    int  drag_from, drag_to;
    bool dragging;
    f32  drag_y0;
    char hint[160];
    f64  hint_until;
    bool awake;           /* display sleep blocked while playing */
    bool ptr_down;        /* mouse pressed on an interactive picture */
    /* 开机自动播放 session: its own list (the saved playlist is left alone), its repeat mode, muted, fullscreen */
    bool session;
    bool session_mute;
    int  saved_repeat;
    bool force_fullscreen;
} P;

/* ---- helpers ------------------------------------------------------------------------------------------------- */
static void fmt_time(f64 t, char *out, size_t n) {
    if (t < 0) t = 0;
    int s = (int)(t + 0.0001);
    if (s >= 3600) snprintf(out, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

static void show_hint(f64 seconds, const char *text) {
    snprintf(P.hint, sizeof P.hint, "%s", text);
    P.hint_until = uw_time_now() + seconds;
    ui_request_redraw_at(P.hint_until);
}

static bool is_fullscreen(void) { return P.win && uw_window_is_fullscreen(P.win); }

static void probe_item(PlayItem *it) {
    it->duration = 0;
    it->interactive = false;
    it->missing = !uw_file_exists(it->path);
    if (it->missing) return;
    if (uw_str_ends_with_ci(it->path, ".uwv") || uw_str_ends_with_ci(it->path, ".json")) {
        char err[256];
        void *pk = NULL;
        UwProject *p = player_load_project(it->path, &pk, err, sizeof err);
        if (!p) { it->missing = true; return; }
        it->duration = project_timeline_duration(p);
        it->interactive = project_has_scripts(p);
        project_free(p);
        if (pk) package_close((UwPackage *)pk);
    } else {
        MediaInfo mi;
        if (media_probe(it->path, NULL, &mi)) it->duration = mi.duration;
        else it->missing = true;
    }
}

static int list_find(const char *path) {
    for (size_t i = 0; i < uw_vec_len(P.items); i++) if (!uw_stricmp(P.items[i].path, path)) return (int)i;
    return -1;
}

static void list_save(void) {
    if (P.session) return;                 /* the autoplay list is not the user's playlist */
    g_settings.nplayer_files = 0;
    for (size_t i = 0; i < uw_vec_len(P.items) && g_settings.nplayer_files < MAX_PLAYER_FILES; i++)
        snprintf(g_settings.player_files[g_settings.nplayer_files++], 260, "%s", P.items[i].path);
    settings_save();
}

static int list_add(const char *path) {
    int i = list_find(path);
    if (i >= 0) return i;
    if (uw_vec_len(P.items) >= MAX_PLAYER_FILES) { ui_toast(UI_TOAST_WARNING, "播放列表最多 %d 个文件", MAX_PLAYER_FILES); return -1; }
    PlayItem it;
    memset(&it, 0, sizeof it);
    snprintf(it.path, sizeof it.path, "%s", path);
    probe_item(&it);
    uw_vec_push(P.items, it);
    return (int)uw_vec_len(P.items) - 1;
}

/* How the file loops follows the repeat mode: one file alone or "loop one" loops inside the engine (gapless);
   otherwise it plays to its end and the list moves on. Interactive files run their own show and always loop. */
static void apply_repeat(void) {
    if (!player_core_loaded(&P.core) || P.cur < 0) return;
    bool loop = g_settings.player_repeat == 1 || (g_settings.player_repeat == 0 && uw_vec_len(P.items) <= 1) || P.items[P.cur].interactive;
    if (P.core.proj->loop != loop) {
        P.core.proj->loop = loop;
        playback_set_project(P.core.pb, P.core.proj, false);
    }
}

static bool play_index(int i) {
    if (i < 0 || i >= (int)uw_vec_len(P.items)) return false;
    PlayItem *it = &P.items[i];
    char err[256];
    if (!player_core_load(&P.core, it->path, err, sizeof err)) {
        it->missing = true;
        ui_toast(UI_TOAST_ERROR, "无法播放 %s：%s", uw_path_filename(it->path), err[0] ? err : "文件打不开");
        return false;
    }
    it->missing = false;
    it->interactive = project_has_scripts(P.core.proj);
    it->duration = project_timeline_duration(P.core.proj);
    P.cur = i;
    P.end_handled = false;
    apply_repeat();
    playback_set_volume(P.core.pb, g_settings.player_volume);
    if (P.session_mute) playback_set_muted(P.core.pb, true);
    if (uw_str_ends_with_ci(it->path, ".uwv")) settings_add_recent(it->path);
    return true;
}

/* next playable file after `from` in direction dir; -1 when there is none */
static int step_index(int from, int dir, bool wrap) {
    int n = (int)uw_vec_len(P.items);
    for (int k = 1; k <= n; k++) {
        int i = from + dir * k;
        if (wrap) i = ((i % n) + n) % n;
        else if (i < 0 || i >= n) return -1;
        if (!P.items[i].missing) return i;
    }
    return -1;
}

static void play_step(int dir) {
    if (!uw_vec_len(P.items)) return;
    int i = step_index(P.cur < 0 ? (dir > 0 ? -1 : 0) : P.cur, dir, true);
    if (i >= 0) play_index(i);
}

static void stop_playing(void) {
    player_core_unload(&P.core);
    P.cur = -1;
}

static void remove_index(int i) {
    int n = (int)uw_vec_len(P.items);
    if (i < 0 || i >= n) return;
    bool was_cur = i == P.cur;
    uw_vec_remove(P.items, (size_t)i);
    if (P.cur > i) P.cur--;
    if (was_cur) {
        stop_playing();
        if (uw_vec_len(P.items)) play_index(UW_MIN(i, (int)uw_vec_len(P.items) - 1));
    }
    apply_repeat();
    list_save();
}

static void move_index(int from, int to) {       /* `to` = insert position in the list before the move (0..n) */
    int n = (int)uw_vec_len(P.items);
    if (from < 0 || from >= n) return;
    int dst = to > from ? to - 1 : to;
    dst = UW_CLAMP(dst, 0, n - 1);
    if (dst == from) return;
    PlayItem it = P.items[from];
    uw_vec_remove(P.items, (size_t)from);
    uw_vec_insert(P.items, (size_t)dst, it);
    if (P.cur == from) P.cur = dst;
    else if (from < P.cur && dst >= P.cur) P.cur--;
    else if (from > P.cur && dst <= P.cur) P.cur++;
    list_save();
}

static void add_files(char **paths, int n, bool play_first) {
    int first = -1, skipped = 0;
    for (int i = 0; i < n; i++) {
        if (!uw_is_media_ext(paths[i], UW_FILES_PLAYABLE) && !uw_str_ends_with_ci(paths[i], ".json")) { skipped++; continue; }
        int k = list_add(paths[i]);
        if (k >= 0 && first < 0) first = k;
    }
    if (skipped) ui_toast(UI_TOAST_WARNING, "%d 个文件不是可播放的类型，已跳过", skipped);
    list_save();
    if (first >= 0 && (play_first || P.cur < 0)) play_index(first);
    else apply_repeat();
}

static void action_open(void) {
    char **paths = uw_dialog_open(P.win ? uw_window_hwnd(P.win) : NULL, "添加到播放列表", UW_FILES_PLAYABLE, true);
    if (paths) add_files(paths, (int)uw_vec_len(paths), P.cur < 0);
    uw_free_paths(paths);
}

static void set_fullscreen(bool on) {
    if (!P.win || on == uw_window_is_fullscreen(P.win)) return;
    if (on) {
        /* fullscreen goes to the exhibition output when there is one, else to the monitor the window is on */
        UwMonitor mons[16], custom;
        int nm = uw_monitors(mons, 16);
        const UwMonitor *target = NULL;
        if (g_settings.custom_rect && g_settings.rect[2] > 0 && g_settings.rect[3] > 0) {
            memset(&custom, 0, sizeof custom);
            custom.x = g_settings.rect[0]; custom.y = g_settings.rect[1]; custom.w = g_settings.rect[2]; custom.h = g_settings.rect[3];
            target = &custom;
        } else {
            int mi = g_settings.monitor >= 0 && g_settings.monitor < nm ? g_settings.monitor : uw_monitor_pick_ultrawide(mons, nm);
            if (mi >= 0) target = &mons[mi];
        }
        uw_window_enter_fullscreen(P.win, target, target != NULL);
        show_hint(2.5, "全屏 · F11 返回窗口 · 连按两次 Esc 退出全屏");
    } else {
        uw_window_exit_fullscreen(P.win, NULL);
        if (P.cursor_hidden) { uw_window_show_cursor(P.win, true); P.cursor_hidden = false; }
    }
    P.last_input = uw_time_now();
}

static void leave_to(AppMode m) {
    const char *path = NULL;
    if (m == APP_EDITOR && P.cur >= 0 && (uw_str_ends_with_ci(P.items[P.cur].path, ".uwv") || uw_str_ends_with_ci(P.items[P.cur].path, ".json")))
        path = P.items[P.cur].path;
    app_switch(m, path);
    if (P.win) uw_window_close(P.win);
}

/* ---- widgets ------------------------------------------------------------------------------------------------- */
typedef struct BarData { f32 t, hover, active; } BarData;

static void bar_draw(UwRect r, void *user) {
    BarData *d = (BarData *)user;
    f32 th = ui_dp(4.0f + 2.0f * UW_MAX(d->hover, d->active));
    f32 cy = r.y + r.h * 0.5f;
    UwRect track = { r.x, cy - th * 0.5f, r.w, th };
    uidraw_rect(track, ui_alpha(g_theme.text, 0.16f), ui_radius(th * 0.5f));
    UwRect fill = track;
    fill.w = r.w * uw_saturate(d->t);
    if (fill.w > 0.5f) uidraw_rect(fill, g_theme.accent, ui_radius(th * 0.5f));
    f32 k = UW_MAX(d->hover, d->active);
    if (k > 0.02f) {
        f32 kn = ui_dp(13) * k;
        UwRect kr = { r.x + r.w * uw_saturate(d->t) - kn * 0.5f, cy - kn * 0.5f, kn, kn };
        uidraw_rect(kr, uw_hex(0xFFFFFF, 1), ui_radius(kn * 0.5f));
        uidraw_border(kr, g_theme.accent, ui_radius(kn * 0.5f), ui_dp(1.5f));
    }
}

/* Thin progress / volume bar: *t is 0..1. Returns true while the value changes; *held = the bar is being dragged. */
static bool bar(const char *id, f32 *t, Clay_Sizing sizing, bool *held) {
    Clay_ElementId eid = ui_id(id);
    UiState s = ui_interact(eid, true);
    bool changed = false;
    if (s.active && ui_mouse()->down[0] && s.rect.w > 0) {
        f32 nt = uw_saturate((ui_mouse()->x - s.rect.x) / s.rect.w);
        if (nt != *t) { *t = nt; changed = true; }
    }
    static BarData pool[8];
    static int pn;
    BarData *d = &pool[pn++ & 7];
    d->t = *t;
    d->hover = s.hover_t;
    d->active = s.press_t;
    ui_custom(eid, sizing, bar_draw, d);
    if (s.hovered || s.active) ui_set_cursor(2);
    if (held) *held = s.active && ui_mouse()->down[0];
    return changed;
}

static void controls(void) {
    PlayerCore *c = &P.core;
    bool loaded = player_core_loaded(c);
    PlaybackStatus st;
    memset(&st, 0, sizeof st);
    if (loaded) playback_status(c->pb, &st);
    int n = (int)uw_vec_len(P.items);
    if (ui_icon_button("pl-prev", ICON_SKIP_BACK, "上一个 (PgUp)", false) && n) play_step(-1);
    if (ui_icon_button_sized("pl-play", st.playing ? ICON_PAUSE : ICON_PLAY, "播放 / 暂停 (空格)", true, 38, 20)) {
        if (loaded) playback_toggle(c->pb);
        else if (n) play_index(step_index(-1, 1, false));
        else action_open();
    }
    if (ui_icon_button("pl-next", ICON_SKIP_FORWARD, "下一个 (PgDn)", false) && n) play_step(1);
    ui_spacer_px(4);
    char a[24], b[24];
    f32 pos = st.duration > 0 ? (f32)(st.time / st.duration) : 0;
    if (P.seeking) pos = P.seek_t;
    fmt_time(P.seeking ? P.seek_t * st.duration : st.time, a, sizeof a);
    fmt_time(st.duration, b, sizeof b);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(46)), UI_FIT }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
        ui_text(a, FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
    }
    bool held = false;
    f32 t = pos;
    bool moved = bar("pl-seek", &t, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(26)) }, &held);
    if (loaded && st.duration > 0) {
        if (held) {
            P.seeking = true;
            P.seek_t = t;
            /* scrub, but not more often than the decoders can follow */
            if (moved && uw_time_now() - P.seek_sent > 0.08) { playback_seek(c->pb, t * st.duration); P.seek_sent = uw_time_now(); }
        } else if (P.seeking) {
            P.seeking = false;
            playback_seek(c->pb, UW_MIN(P.seek_t * st.duration, st.duration - 0.05));
        }
    } else P.seeking = false;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(46)), UI_FIT } } }) {
        ui_text(b, FONT_REGULAR, UI_FS_BODY, g_theme.text3);
    }
    ui_spacer_px(2);
    bool muted = loaded && st.muted;
    f32 vol = uw_saturate(g_settings.player_volume);
    if (ui_icon_button("pl-mute", muted || vol <= 0.001f ? ICON_VOLUME_X : vol < 0.5f ? ICON_VOLUME_1 : ICON_VOLUME_2, "静音 (M)", muted) && loaded)
        playback_set_muted(c->pb, !st.muted);
    if (bar("pl-vol", &vol, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(84)), CLAY_SIZING_FIXED(ui_dp(26)) }, NULL)) {
        g_settings.player_volume = vol;
        if (loaded) { playback_set_volume(c->pb, vol); if (st.muted && vol > 0) playback_set_muted(c->pb, false); }
    }
    ui_spacer_px(4);
    static const char *rep_icons[] = { ICON_REPEAT, ICON_REPEAT_1, ICON_ARROW_RIGHT_TO_LINE };
    static const char *rep_tips[] = { "列表循环：播完一个自动放下一个，放完从头再来（点击切换）", "单个循环：一直重复当前文件（点击切换）", "顺序播放：放完列表就停止（点击切换）" };
    int rp = UW_CLAMP(g_settings.player_repeat, 0, 2);
    if (ui_icon_button("pl-repeat", rep_icons[rp], rep_tips[rp], rp != 2)) {
        g_settings.player_repeat = (rp + 1) % 3;
        settings_save();
        apply_repeat();
        static const char *names[] = { "列表循环", "单个循环", "顺序播放" };
        show_hint(1.6, names[g_settings.player_repeat]);
    }
    if (ui_icon_button("pl-view", g_settings.player_view ? ICON_RECTANGLE_HORIZONTAL : ICON_GALLERY_HORIZONTAL,
                       g_settings.player_view ? "当前只显示中墙，点击显示三面墙全景" : "当前显示三面墙全景，点击只看中墙", g_settings.player_view != 0)) {
        g_settings.player_view = !g_settings.player_view;
        settings_save();
    }
    if (!is_fullscreen() && ui_icon_button("pl-list", ICON_LIST_VIDEO, "播放列表 (L)", g_settings.player_drawer)) {
        g_settings.player_drawer = !g_settings.player_drawer;
        settings_save();
    }
    if (ui_icon_button("pl-full", is_fullscreen() ? ICON_MINIMIZE : ICON_MAXIMIZE, is_fullscreen() ? "退出全屏 (F11)" : "全屏 (F11)", is_fullscreen()))
        set_fullscreen(!is_fullscreen());
}

/* ---- playlist panel ----------------------------------------------------------------------------------------- */
static void playlist_panel(void) {
    int n = (int)uw_vec_len(P.items);
    CLAY({ .id = CLAY_ID("pl-drawer"), .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(300)), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 8, 0, 0), .childGap = (uint16_t)ui_dp(6),
                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
            ui_icon(ICON_LIST_VIDEO, 15, g_theme.text2);
            ui_text("播放列表", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
            if (n) ui_text(ui_fmt("%d", n), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            ui_spacer();
            if (n && ui_icon_button_sized("pl-clear", ICON_TRASH_2, "清空播放列表", false, 26, 14)) {
                stop_playing();
                uw_vec_clear(P.items);
                list_save();
                n = 0;
            }
        }
        CLAY({ .id = CLAY_ID("pl-rows"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD_ALL(8),
                                                     .childGap = (uint16_t)ui_dp(3) },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
            if (!n) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(12, 12, 30, 12),
                                   .childGap = (uint16_t)ui_dp(8), .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
                    ui_icon(ICON_LIST_VIDEO, 26, g_theme.text3);
                    ui_text("列表是空的", FONT_MEDIUM, UI_FS_BODY, g_theme.text2);
                    ui_paragraph("pl-empty-hint", "把 .uwv 文件或普通视频拖进窗口，或点下面的“添加文件”。", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f);
                }
            }
            PlaybackStatus st;
            memset(&st, 0, sizeof st);
            if (player_core_loaded(&P.core)) playback_status(P.core.pb, &st);
            const UiMouse *m = ui_mouse();
            int insert = -1;       /* position the dragged row would be dropped at */
            if (P.dragging) {
                insert = 0;
                for (int i = 0; i < n; i++) {
                    UwRect r = ui_rect_of(ui_idi("pl-row", i));
                    if (m->y > r.y + r.h * 0.5f) insert = i + 1;
                }
                P.drag_to = insert;
            }
            for (int i = 0; i < n; i++) {
                PlayItem *it = &P.items[i];
                Clay_ElementId rid = ui_idi("pl-row", i);
                UiState s = ui_interact(rid, true);
                bool over = Clay_PointerOver(rid);
                bool cur = i == P.cur;
                if (s.pressed) { P.drag_from = i; P.drag_y0 = m->y; P.dragging = false; }
                if (s.active && m->down[0] && P.drag_from == i && fabsf(m->y - P.drag_y0) > ui_dp(6)) P.dragging = true;
                if (s.clicked && !P.dragging) play_index(i);
                f32 hv = ui_anim(rid.id, 0, over ? 1.0f : 0.0f, 16);
                bool line_above = P.dragging && insert == i, line_below = P.dragging && insert == n && i == n - 1;
                CLAY({ .id = rid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(52)) }, .padding = UI_PAD(8, 6, 0, 0), .childGap = (uint16_t)ui_dp(10),
                                              .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = ui_col(cur ? g_theme.accent_soft : ui_alpha(g_theme.panel3, hv * 0.7f)), .cornerRadius = UI_RADIUS_ALL(8),
                       .border = { ui_col(line_above || line_below ? g_theme.accent : ui_alpha(g_theme.accent, cur ? 0.55f : 0.0f)),
                                   { 1, 1, (uint16_t)(line_above ? 3 : 1), (uint16_t)(line_below ? 3 : 1), 0 } } }) {
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(18)), UI_FIT }, .childAlignment = { .x = CLAY_ALIGN_X_CENTER } } }) {
                        if (cur) ui_icon(st.playing ? ICON_VOLUME_2 : ICON_PAUSE, 13, g_theme.accent);
                        else ui_text(ui_fmt("%d", i + 1), FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text3);
                    }
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(3) }, .clip = { .horizontal = true } }) {
                        ui_text(uw_path_filename(it->path), FONT_MEDIUM, UI_FS_BODY, it->missing ? g_theme.danger : g_theme.text);
                        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                            char d[24];
                            fmt_time(it->duration, d, sizeof d);
                            ui_text(it->missing ? "文件找不到或打不开" : it->duration > 0 ? d : "—", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
                            if (it->interactive) ui_badge("互动", ui_alpha(g_theme.accent, 0.16f), g_theme.accent);
                            else if (uw_str_ends_with_ci(it->path, ".uwv")) ui_badge("超宽幕", g_theme.panel3, g_theme.text3);
                        }
                    }
                    if (over && !P.dragging) {
                        if (ui_icon_button_sized(ui_fmt("pl-rm-%d", i), ICON_X, "从列表移除", false, 24, 13)) { remove_index(i); Clay__CloseElement(); break; }
                    }
                }
                if (over && !P.dragging) ui_tooltip_for(rid, "点击播放 · 上下拖动调整顺序");
            }
            if (P.dragging && !m->down[0]) {
                move_index(P.drag_from, P.drag_to);
                P.dragging = false;
            }
        }
        CLAY({ .layout = { .padding = UI_PAD_ALL(10), .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) },
               .border = { ui_col(g_theme.border), { 0, 0, 1, 0, 0 } } }) {
            if (ui_button_sized("pl-add", ICON_PLUS, "添加文件", UI_BTN_ACCENT_SOFT, -1, 32)) action_open();
        }
    }
}

/* ---- stage --------------------------------------------------------------------------------------------------- */
static void stage_gpu(UwRect r, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, void *user) {
    UW_UNUSED(user);
    PlayerCore *c = &P.core;
    if (!player_core_loaded(c)) return;
    UwRect view;
    const UwRect *v = NULL;
    if (g_settings.player_view == 1) { view = project_wall_rect(c->proj, UW_WALL_CENTER); v = &view; }
    player_core_present(c, rtv, rt_w, rt_h, r, v);
}

static void stage(bool fs) {
    Clay_ElementId sid = CLAY_ID("pl-stage");
    UiState s = ui_interact(sid, true);
    bool ix = player_core_interactive(&P.core);
    if (ix) {
        /* interactive content: the mouse is a finger (pointer 0) */
        const UiMouse *m = ui_mouse();
        if (s.pressed) { P.ptr_down = true; player_core_pointer(&P.core, 0, 0, m->x, m->y); }
        else if (P.ptr_down && m->down[0] && (m->dx != 0 || m->dy != 0)) player_core_pointer(&P.core, 0, 1, m->x, m->y);
        if (P.ptr_down && !m->down[0]) { P.ptr_down = false; player_core_pointer(&P.core, 0, 2, m->x, m->y); }
    }
    if (s.double_clicked && !ix) set_fullscreen(!is_fullscreen());
    f32 rad = fs ? 0 : UI_RADIUS_LG;
    CLAY({ .id = sid, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
           .backgroundColor = ui_col(uw_hex(0x000000, 1)), .cornerRadius = UI_RADIUS_ALL(rad), .clip = { .horizontal = true, .vertical = true } }) {
        if (player_core_loaded(&P.core)) {
            ui_custom_gpu(CLAY_ID("pl-canvas"), (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, stage_gpu, NULL);
        } else {
            CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(12), .childAlignment = { .x = CLAY_ALIGN_X_CENTER }, .padding = UI_PAD_ALL(24) } }) {
                ui_icon(ICON_MONITOR_PLAY, 40, uw_rgba(1, 1, 1, 0.35f));
                ui_text(uw_vec_len(P.items) ? "点击播放列表里的文件开始播放" : "把 .uwv 文件或视频拖到这里", FONT_MEDIUM, UI_FS_H2, uw_rgba(1, 1, 1, 0.75f));
                ui_text("F11 全屏 · 空格 暂停 · ← → 快退快进", FONT_REGULAR, UI_FS_BODY, uw_rgba(1, 1, 1, 0.45f));
                if (ui_button_sized("pl-open-big", ICON_FOLDER_OPEN, "打开文件…", UI_BTN_PRIMARY, 0, 36)) action_open();
            }
        }
    }
}

static void toolbar(void *u) {
    UW_UNUSED(u);
    if (ui_button("pl-tb-open", ICON_FOLDER_OPEN, "打开", UI_BTN_GHOST)) action_open();
    ui_spacer();
    if (ui_button("pl-tb-edit", ICON_PENCIL_RULER, "编辑模式", UI_BTN_SECONDARY)) leave_to(APP_EDITOR);
    ui_tooltip_for(CLAY_ID("pl-tb-edit"), "切换到编辑模式（正在播放的 .uwv 会在编辑器里打开）");
    if (ui_icon_button("pl-tb-home", ICON_HOUSE, "返回启动页", false)) leave_to(APP_HOME);
    if (ui_icon_button("pl-tb-set", ICON_SETTINGS, "播放设置（开机自动播放）", false)) ui_modal_open("pl-settings");
    if (ui_icon_button("pl-tb-help", ICON_CIRCLE_HELP, "使用手册 (F1)", false)) editor_open_help();
    if (ui_icon_button("pl-tb-theme", g_theme.dark ? ICON_SUN : ICON_MOON, "切换深色 / 浅色主题", false)) {
        ui_set_theme(!g_theme.dark);
        g_settings.dark_theme = g_theme.dark;
        settings_save();
    }
}

static void keys(void) {
    PlayerCore *c = &P.core;
    bool ctrl = (ui_mods() & UW_MOD_CTRL) != 0;
    if (ui_key_pressed(VK_F11)) { ui_consume_key(VK_F11); set_fullscreen(!is_fullscreen()); }
    if (ui_key_pressed(VK_F1)) { ui_consume_key(VK_F1); editor_open_help(); }
    if (ctrl && ui_key_pressed('O')) { ui_consume_key('O'); action_open(); }
    if (ui_want_keyboard()) return;
    if (ui_key_pressed(VK_ESCAPE)) {
        ui_consume_key(VK_ESCAPE);
        f64 now = uw_time_now();
        if (is_fullscreen()) {
            /* twice within 1.5 s: leave fullscreen and stop the show; once: only a hint */
            if (P.esc_first > 0 && now - P.esc_first < 1.5) {
                set_fullscreen(false);
                if (player_core_loaded(c)) playback_pause(c->pb);
                P.esc_first = 0;
            } else { P.esc_first = now; show_hint(1.5, "再按一次 Esc 退出全屏"); }
        }
    }
    if (ui_key_pressed('L')) { g_settings.player_drawer = !g_settings.player_drawer; settings_save(); }
    if (ui_key_pressed(VK_PRIOR)) { ui_consume_key(VK_PRIOR); play_step(-1); }
    if (ui_key_pressed(VK_NEXT)) { ui_consume_key(VK_NEXT); play_step(1); }
    if (!player_core_loaded(c)) {
        if (ui_key_pressed(VK_SPACE) && uw_vec_len(P.items)) play_index(step_index(-1, 1, false));
        return;
    }
    PlaybackStatus st;
    playback_status(c->pb, &st);
    f64 step = (ui_mods() & UW_MOD_SHIFT) ? 30.0 : 5.0;
    if (ui_key_pressed(VK_SPACE)) { ui_consume_key(VK_SPACE); playback_toggle(c->pb); }
    if (ui_key_pressed(VK_LEFT)) playback_seek(c->pb, UW_MAX(st.time - step, 0.0));
    if (ui_key_pressed(VK_RIGHT)) playback_seek(c->pb, UW_MIN(st.time + step, UW_MAX(st.duration - 0.05, 0.0)));
    if (ui_key_pressed(VK_HOME)) playback_seek(c->pb, 0);
    if (ui_key_pressed('M')) playback_set_muted(c->pb, !st.muted);
    if (ui_key_pressed(VK_UP) || ui_key_pressed(VK_DOWN)) {
        g_settings.player_volume = uw_saturate(g_settings.player_volume + (ui_key_pressed(VK_UP) ? 0.05f : -0.05f));
        playback_set_volume(c->pb, g_settings.player_volume);
        show_hint(1.2, ui_fmt("音量 %d%%", (int)lroundf(g_settings.player_volume * 100)));
    }
}

static void settings_dialog(void);

static void build(void *u, UwWindow *win, int w, int h) {
    UW_UNUSED(u);
    P.win = win;
    f64 now = uw_time_now();
    if (P.want_fullscreen && win) {
        P.want_fullscreen = false;
        UwMonitor mons[16];
        int nm = uw_monitors(mons, 16);
        if (P.force_fullscreen || g_settings.custom_rect || uw_monitor_pick_ultrawide(mons, nm) >= 0) set_fullscreen(true);
    }
    keys();
    bool fs = is_fullscreen();
    /* activity keeps the controls (and the cursor) visible while fullscreen */
    const UiMouse *m = ui_mouse();
    if (m->x != P.last_mx || m->y != P.last_my || m->down[0] || m->wheel_y != 0) { P.last_mx = m->x; P.last_my = m->y; P.last_input = now; }
    bool show_controls = !fs || now - P.last_input < 2.5 || P.seeking;
    if (fs && win) {
        if (!show_controls && !P.cursor_hidden) { uw_window_show_cursor(win, false); P.cursor_hidden = true; }
        if (show_controls && P.cursor_hidden) { uw_window_show_cursor(win, true); P.cursor_hidden = false; }
        if (show_controls) ui_request_redraw_at(P.last_input + 2.6);
    }
    const char *title = P.cur >= 0 ? uw_path_filename(P.items[P.cur].path) : "播放模式";
    CLAY({ .id = CLAY_ID("root"), .layout = { .sizing = { CLAY_SIZING_FIXED((f32)w), CLAY_SIZING_FIXED((f32)h) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .backgroundColor = ui_col(fs ? uw_hex(0x000000, 1) : g_theme.bg) }) {
        if (!fs) ui_titlebar(win, title, false, toolbar, NULL);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .padding = UI_PAD_ALL(fs ? 0 : 8), .childGap = (uint16_t)ui_dp(8) } }) {
            if (!fs && g_settings.player_drawer && w / ui_scale() > 640) playlist_panel();
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
                stage(fs);
                if (!fs) {
                    CLAY({ .id = CLAY_ID("pl-controls"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(54)) }, .padding = UI_PAD(12, 12, 0, 0),
                                                                    .childGap = (uint16_t)ui_dp(4), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = ui_col(g_theme.panel), .cornerRadius = UI_RADIUS_ALL(UI_RADIUS_LG), .border = { ui_col(g_theme.border), { 1, 1, 1, 1, 0 } },
                           .clip = { .horizontal = true } }) {
                        controls();
                    }
                }
            }
        }
    }
    if (fs && show_controls) {
        f32 bw = UW_MIN(ui_dp(860), (f32)w - ui_dp(40));
        CLAY({ .id = CLAY_ID("pl-controls-fs"), .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 100,
                                                              .attachPoints = { CLAY_ATTACH_POINT_CENTER_BOTTOM, CLAY_ATTACH_POINT_CENTER_BOTTOM }, .offset = { 0, -ui_dp(26) } },
               .layout = { .sizing = { CLAY_SIZING_FIXED(bw), CLAY_SIZING_FIXED(ui_dp(56)) }, .padding = UI_PAD(14, 14, 0, 0), .childGap = (uint16_t)ui_dp(4),
                           .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_cola(g_theme.panel, 0.94f), .cornerRadius = UI_RADIUS_ALL(16), .border = { ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } },
               .clip = { .horizontal = true } }) {
            controls();
        }
    }
    f64 left = P.hint_until - now;
    if (left > 0 && P.hint[0]) {
        f32 a = (f32)UW_CLAMP(left / 0.3, 0.0, 1.0);
        CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 120, .attachPoints = { CLAY_ATTACH_POINT_CENTER_TOP, CLAY_ATTACH_POINT_CENTER_TOP },
                             .offset = { 0, ui_dp(fs ? 28 : UI_TITLEBAR_H + 20) }, .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH },
               .layout = { .padding = UI_PAD(18, 18, 9, 9) }, .backgroundColor = ui_col(uw_rgba(0, 0, 0, 0.78f * a)), .cornerRadius = UI_RADIUS_ALL(18) }) {
            ui_text(P.hint, FONT_MEDIUM, UI_FS_TITLE, uw_rgba(1, 1, 1, a));
        }
        ui_request_redraw();
    }
    settings_dialog();
}

/* ---- frame loop ---------------------------------------------------------------------------------------------- */
static void before_ui(void *u, f64 now) {
    UW_UNUSED(u);
    UW_UNUSED(now);
    PlayerCore *c = &P.core;
    if (!player_core_loaded(c)) {
        if (P.awake) { uw_prevent_sleep(false); P.awake = false; }
        return;
    }
    player_core_compose(c, true);
    PlaybackStatus st;
    playback_status(c->pb, &st);
    if (st.playing != P.awake) { uw_prevent_sleep(st.playing); P.awake = st.playing; }
    /* the file reached its end (it does not loop on its own): move on according to the repeat mode */
    if (st.ended && !P.end_handled) {
        P.end_handled = true;
        int next = step_index(P.cur, 1, g_settings.player_repeat == 0);
        if (next >= 0 && next != P.cur) play_index(next);
        else if (g_settings.player_repeat == 0 && next == P.cur) { playback_seek(c->pb, 0); playback_play(c->pb); P.end_handled = false; }
    }
    if (!st.ended) P.end_handled = false;
}

static bool wants_frame(void *u) {
    UW_UNUSED(u);
    PlayerCore *c = &P.core;
    if (!player_core_loaded(c)) return false;
    PlaybackStatus st;
    playback_status(c->pb, &st);
    /* ended && !end_handled: the audio thread finished the file between two frames - a frame must run to move on,
       otherwise the last picture stays until the mouse moves */
    return st.playing || st.waiting || !playback_all_ready(c->pb) || P.seeking || (st.ended && !P.end_handled);
}

static void on_event(void *u, const UwEvent *e) {
    UW_UNUSED(u);
    if (e->type == UW_EV_KEY_DOWN) P.last_input = uw_time_now();
    if (e->type == UW_EV_DROP_FILES && e->nfiles > 0) add_files(e->files, e->nfiles, true);
}

static void start(char **files, int nfiles) {
    memset(&P, 0, sizeof P);
    P.cur = -1;
    P.drag_from = -1;
    player_core_init(&P.core, true, g_settings.audio_device[0] ? g_settings.audio_device : NULL);
    for (int i = 0; i < g_settings.nplayer_files; i++) list_add(g_settings.player_files[i]);
    if (nfiles > 0) add_files(files, nfiles, true);
}

static void settings_dialog(void) {
    if (!ui_modal_begin("pl-settings", "播放设置", 620)) return;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8),
                       .padding = UI_PAD(20, 20, 12, 16) } }) {
        settings_autoplay_section();
    }
    ui_modal_end();
}

static void finish(void) {
    list_save();
    if (P.session) { g_settings.player_repeat = P.saved_repeat; settings_save(); }
    if (P.awake) uw_prevent_sleep(false);
    player_core_shutdown(&P.core);
    uw_vec_free(P.items);
}

int player_ui_run(char **files, int nfiles, bool auto_fullscreen) {
    ui_set_theme(g_settings.dark_theme);
    start(files, nfiles);
    P.want_fullscreen = auto_fullscreen && nfiles > 0;
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.before_ui = before_ui;
    cb.wants_frame = wants_frame;
    cb.on_event = on_event;
    int rc = ui_host_run_sized("UltraWall Studio", &cb, 560, 360, 1280, 720);
    g_settings.dark_theme = g_theme.dark;
    finish();
    return rc;
}

/* the playable files of the autoplay path (a folder: every video / project in it, by name) */
static char **autoplay_files(const char *path) {
    char **out = NULL;
    if (uw_file_exists(path)) { uw_vec_push(out, uw_strdup(path)); return out; }
    char *pat = uw_path_join(path, "*");
    wchar_t *wp = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
            char *nm = uw_wide_to_utf8(fd.cFileName);
            char *full = uw_path_join(path, nm);
            if (uw_is_media_ext(full, UW_FILES_PLAYABLE)) uw_vec_push(out, full);
            else uw_free(full);
            uw_free(nm);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(wp);
    uw_free(pat);
    /* by name, numbers in natural order (2 before 10) */
    for (size_t i = 1; i < uw_vec_len(out); i++)
        for (size_t j = i; j > 0; j--) {
            wchar_t *a = uw_utf8_to_wide(out[j - 1]), *b = uw_utf8_to_wide(out[j]);
            int c = StrCmpLogicalW(a, b);
            uw_free(a);
            uw_free(b);
            if (c <= 0) break;
            char *t = out[j - 1]; out[j - 1] = out[j]; out[j] = t;
        }
    return out;
}

/* --autoplay: what Windows starts at logon when 开机自动播放 is on */
int player_ui_autoplay(void) {
    const char *path = g_settings.autoplay_path;
    /* right after logon a USB / network drive may not be there yet: wait up to a minute */
    for (int i = 0; i < 30 && path[0] && !uw_file_exists(path) && !uw_dir_exists(path); i++) uw_sleep_ms(2000);
    char **files = path[0] ? autoplay_files(path) : NULL;
    UW_LOGI("autoplay: %s (%d files, repeat %s%s)", path[0] ? path : "(not set)", (int)uw_vec_len(files),
            g_settings.autoplay_repeat ? "one" : "list", g_settings.autoplay_mute ? ", muted" : "");
    ui_set_theme(g_settings.dark_theme);
    memset(&P, 0, sizeof P);
    P.cur = -1;
    P.drag_from = -1;
    P.session = true;
    P.session_mute = g_settings.autoplay_mute;
    P.saved_repeat = g_settings.player_repeat;
    g_settings.player_repeat = g_settings.autoplay_repeat == 1 ? 1 : 0;
    P.force_fullscreen = true;
    player_core_init(&P.core, true, g_settings.audio_device[0] ? g_settings.audio_device : NULL);
    if (uw_vec_len(files)) add_files(files, (int)uw_vec_len(files), true);
    P.want_fullscreen = uw_vec_len(files) > 0;
    if (!uw_vec_len(files))
        ui_toast(UI_TOAST_WARNING, path[0] ? "开机自动播放：找不到 %s，或里面没有可以播放的文件" : "开机自动播放：还没有设置要播放的文件%s", path);
    uw_free_paths(files);
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.before_ui = before_ui;
    cb.wants_frame = wants_frame;
    cb.on_event = on_event;
    int rc = ui_host_run_sized("UltraWall Studio", &cb, 560, 360, 1280, 720);
    g_settings.dark_theme = g_theme.dark;
    finish();
    return rc;
}

int player_ui_shot(char **files, int nfiles, int w, int h, f32 scale, bool dark, const char *out) {
    ui_set_theme(dark);
    start(files, nfiles);
    if (player_core_loaded(&P.core)) {
        /* a still frame a few seconds in, so the picture does not depend on timing */
        playback_pause(P.core.pb);
        playback_seek(P.core.pb, 3.0);
        for (int i = 0; i < 300; i++) {
            player_core_compose(&P.core, true);
            if (playback_all_ready(P.core.pb) && i > 3) break;
            uw_sleep_ms(10);
        }
    }
    UiHostCallbacks cb;
    memset(&cb, 0, sizeof cb);
    cb.build = build;
    cb.before_ui = before_ui;
    int rc = ui_host_shot(&cb, w, h, scale, out);
    player_core_shutdown(&P.core);
    uw_vec_free(P.items);
    return rc;
}
