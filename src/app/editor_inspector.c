/* Contextual property inspector. Basic mode shows the essentials; pro mode adds advanced groups. */
#include "editor_ui.h"
#include "../ai/agent.h"
#include "../compose/fxcode.h"
#include "venue_adjust.h"
#include "../platform/dialogs.h"
#include "../project/venue.h"
#include "settings.h"
#include "library.h"

bool editor_ui_take_focus_text(void);

static bool g_changed, g_media;
static int assets_of(UwAssetType t, const char **names, UwId *ids, int max);
#define CH(expr) do { if (expr) g_changed = true; } while (0)
#define CHM(expr) do { if (expr) { g_changed = true; g_media = true; } } while (0)

/* The inspector is built in two passes: the title bar (fixed, outside the scroll area) and the body (scrolls).
   Every *_inspector() starts with HEADER(...), which draws in the first pass and returns there. */
static bool g_header_pass;
static void region_template_section(UwWallId w);
static void video_frame_section(void);
static f32 asset_ar(const UwAsset *a);
static const char *ratio_label(f32 ar);
static bool rect_fields(const char *id, UwRect *r);
static bool rect_actions(const char *id, UwRect *r, f32 media_ar);
static bool locked_banner(UwWallId w);
typedef enum { SP_STYLE, SP_MOTION, SP_EFFECT } SpKind;
static void save_preset_button(const char *id, const char *label, SpKind kind, const UwLayer *l, int bg_wall);
#define HEADER(icon, title, sub) do { header(icon, title, sub); if (g_header_pass) return; } while (0)

static void header(const char *icon, const char *title, const char *sub) {
    if (!g_header_pass) return;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 12, 0, 0), .childGap = (uint16_t)ui_dp(8),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        ui_icon(icon, 15, g_theme.accent);
        ui_text(title, FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
        ui_spacer();
        if (sub) ui_text(sub, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
}

/* an explanation: a (?) that shows the text when the pointer rests on it (no paragraphs of helper text in the panel) */
static void hint(const char *text) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(12, 12, 0, 0) } }) {
        ui_help(ui_fmt("hint-%u", uw_hash_str(text)), text);
    }
}

static void row_toggle(const char *id, const char *label, bool *v, bool media) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(28)) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text(label, FONT_REGULAR, UI_FS_LABEL, g_theme.text2);
        ui_spacer();
        if (ui_toggle(id, v)) { g_changed = true; if (media) g_media = true; }
    }
}

static void slider(const char *id, const char *label, f32 *v, f32 lo, f32 hi, f32 def, const char *fmt) {
    ui_prop_begin(label);
    CH(ui_slider(id, v, lo, hi, def, fmt));
    ui_prop_end();
}

static void color(const char *id, const char *label, UwColor *c) {
    ui_prop_begin(label);
    CH(ui_color_button(id, c));
    ui_prop_end();
}

/* ---- fill (centre) --------------------------------------------------------------------------------- */
static void fill_editor(const char *pfx, UwFill *f) {
    static const char *modes[] = { "模糊", "镜像", "边缘", "纯色", "渐变", "黑色" };
    int m = (int)f->mode;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_segmented(ui_fmt("%s-mode", pfx), &m, modes, NULL, E->pro ? 6 : 4)) { f->mode = (UwFillMode)m; g_changed = true; }
    }
    if (f->mode <= UW_FILL_EDGE) {
        slider(ui_fmt("%s-blur", pfx), "模糊强度", &f->blur, 0, 1, 0.65f, "%.2f");
        slider(ui_fmt("%s-bri", pfx), "亮度", &f->brightness, 0, 2, 0.72f, "%.2f");
        slider(ui_fmt("%s-sat", pfx), "饱和度", &f->saturation, 0, 2, 1.15f, "%.2f");
        if (E->pro) {
            if (f->mode == UW_FILL_BLUR) slider(ui_fmt("%s-zoom", pfx), "背景放大", &f->zoom, 1, 3, 1.15f, "%.2fx");
            slider(ui_fmt("%s-vig", pfx), "暗角", &f->vignette, 0, 1, 0.35f, "%.2f");
            slider(ui_fmt("%s-fea", pfx), "边缘羽化", &f->feather, 0, 0.2f, 0.02f, "%.3f");
            slider(ui_fmt("%s-sha", pfx), "投影", &f->shadow, 0, 1, 0.45f, "%.2f");
            slider(ui_fmt("%s-smo", pfx), "防闪烁", &f->smooth, 0, 0.95f, 0.5f, "%.2f");
            color(ui_fmt("%s-tint", pfx), "色调叠加", &f->tint);
        }
    } else if (f->mode == UW_FILL_COLOR) {
        color(ui_fmt("%s-c1", pfx), "颜色", &f->color1);
    } else if (f->mode == UW_FILL_GRADIENT) {
        color(ui_fmt("%s-c1", pfx), "颜色 1", &f->color1);
        color(ui_fmt("%s-c2", pfx), "颜色 2", &f->color2);
        slider(ui_fmt("%s-ang", pfx), "角度", &f->angle, -180, 180, 90, "%.0f°");
    }
}

/* ---- canvas (nothing selected) -------------------------------------------------------------------------- */
static void canvas_inspector(void) {
    UwProject *p = E->proj;
    HEADER(ICON_MONITOR, "画布与项目", NULL);
    if (ui_section_begin("ins-venue", "场地", ICON_RULER_DIMENSION_LINE, true)) {
        static UwVenue vs[64];
        static int nv = -1;
        static f64 t_list;
        if (nv < 0 || ui_time() - t_list > 2.0) { nv = venue_list(vs, 64); t_list = ui_time(); }
        int cur = -1;
        for (int i = 0; i < nv; i++) if (venue_matches(p, &vs[i])) cur = i;
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) }, .clip = { .horizontal = true } }) {
                ui_text(cur >= 0 ? vs[cur].name : "自定义尺寸（未保存为场地）", FONT_MEDIUM, UI_FS_BODY, cur >= 0 ? g_theme.text : g_theme.text2);
                UwVenue tmp;
                venue_from_project(p, &tmp);
                char d[128];
                venue_describe(&tmp, d, sizeof d);
                ui_text(d, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
        }
        if (nv > 0) {
            const char *items[64];
            for (int i = 0; i < nv; i++) items[i] = vs[i].name;
            int sel = cur;
            ui_prop_begin("切换场地");
            if (ui_dropdown("ins-venue-dd", &sel, items, nv) && sel >= 0 && sel != cur) editor_apply_venue(&vs[sel]);
            ui_prop_end();
        }
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (cur < 0 && ui_button_sized("ins-venue-save", ICON_SAVE, "保存为场地", UI_BTN_SECONDARY, -1, 28)) {
                UwVenue v;
                venue_from_project(p, &v);
                snprintf(v.name, sizeof v.name, "%d×%d 场地 %d", p->canvas_w, p->canvas_h, nv + 1);
                venue_save(&v, NULL, 0);
                nv = -1;
                ui_toast(UI_TOAST_SUCCESS, "已保存场地「%s」，可在 设置 › 场地配置 中改名", v.name);
            }
            if (ui_button_sized("ins-venue-open", ICON_SETTINGS, "场地配置…", UI_BTN_GHOST, -1, 28)) editor_open_settings(SET_TAB_VENUE);
        }
        if (ui_button_sized("ins-venue-adjust", ICON_RULER_DIMENSION_LINE, "全屏调整场地 (F7)", UI_BTN_SECONDARY, -1, 28)) venue_adjust_open();
        ui_section_end();
    }
    if (ui_section_begin("ins-split", "墙面分割", ICON_PANELS_TOP_LEFT, true)) {
        f32 a = (f32)p->split[0], b = (f32)p->split[1];
        ui_prop_begin("左墙宽度");
        if (p->split_lock) ui_text(ui_fmt("%.0f px（已锁定）", a), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        else if (ui_drag_float("ins-split-a", &a, 4, 0, (f32)p->split[1], "%.0f px")) editor_set_split((int)a, p->split[1]);
        ui_prop_end();
        f32 rw = (f32)(p->canvas_w - p->split[1]);
        ui_prop_begin("右墙宽度");
        if (p->split_lock) ui_text(ui_fmt("%.0f px（已锁定）", rw), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        else if (ui_drag_float("ins-split-b", &rw, 4, 0, (f32)(p->canvas_w - p->split[0]), "%.0f px")) editor_set_split(p->split[0], p->canvas_w - (int)rw);
        ui_prop_end();
        UW_UNUSED(b);
        if (!p->split_lock)
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
                if (ui_button_sized("sp-121", NULL, "1:2:1", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 4, p->canvas_w * 3 / 4); editor_commit(); }
                if (ui_button_sized("sp-111", NULL, "三等分", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 3, p->canvas_w * 2 / 3); editor_commit(); }
                if (ui_button_sized("sp-131", NULL, "1:3:1", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 5, p->canvas_w * 4 / 5); editor_commit(); }
            }
        { bool was = p->split_lock; row_toggle("ins-split-lock", "锁定分界线（不能拖动）", &p->split_lock, false); if (was != p->split_lock) editor_commit(); }
        hint("在全景画布上拖动蓝色分界线中间的白色把手调整；分界线和橙色的真实转角线是两条独立的线，移动分界线不会带动转角。全屏播放时按 C 键可在真实墙面上校准。");
        ui_section_end();
    }
    if (ui_section_begin("ins-corner", "真实转角与畸变矫正", ICON_RULER_DIMENSION_LINE, true)) {
        ui_prop_help("墙面真正拐弯的位置，在画布上用橙色虚线表示。它和蓝色的「左墙 | 中墙」分界线是两条独立的线，可以分别调整：中墙两侧区域常常特意盖住转角。\n"
                     "拖动橙色虚线（或它顶部的小方块）调整，两条线重合时拖蓝线中间的白色把手才是调分界线；也可以在这里输入位置。\n"
                     "锁定后这两条辅助线不能再被拖动，避免误碰。畸变矫正以这两条线为中心。");
        f32 c0 = (f32)project_corner_x(p, 0), c1 = (f32)project_corner_x(p, 1);
        ui_prop_begin("左转角");
        if (p->corner_lock) ui_text(ui_fmt("%.0f px（已锁定）", c0), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        else if (ui_drag_float("ins-corner-a", &c0, 4, 1, c1 - 16, "%.0f px")) { project_detach_corners(p); editor_set_corners((int)c0, p->corner[1]); }
        ui_prop_end();
        ui_prop_begin("右转角");
        if (p->corner_lock) ui_text(ui_fmt("%.0f px（已锁定）", c1), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        else if (ui_drag_float("ins-corner-b", &c1, 4, c0 + 16, (f32)p->canvas_w - 1, "%.0f px")) { project_detach_corners(p); editor_set_corners(p->corner[0], (int)c1); }
        ui_prop_end();
        { bool was = p->corner_lock; row_toggle("ins-corner-lock", "锁定转角辅助线（不能拖动）", &p->corner_lock, false); if (was != p->corner_lock) editor_commit(); }
        bool show = !p->corner_hide, was = show;
        row_toggle("ins-corner-show", "在画布上显示辅助线", &show, false);
        if (show != was) { p->corner_hide = !show; g_changed = true; }
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if (!p->corner_lock && (project_corner_x(p, 0) != p->split[0] || project_corner_x(p, 1) != p->split[1]) &&
                ui_button_sized("ins-corner-snap", NULL, "移到分界线上", UI_BTN_SECONDARY, -1, 28)) { editor_set_corners(p->split[0], p->split[1]); editor_commit(); }
            ui_badge(p->warp.on ? "畸变矫正：已开启" : "畸变矫正：未开启", p->warp.on ? ui_alpha(g_theme.accent, 0.18f) : g_theme.panel3, p->warp.on ? g_theme.accent : g_theme.text2);
        }
        if (ui_button_sized("ins-corner-adjust", ICON_RULER_DIMENSION_LINE, "畸变矫正…（全屏调整）", UI_BTN_ACCENT_SOFT, -1, 30)) venue_adjust_open_corners();
        ui_section_end();
    }
    if (ui_section_begin("ins-link", "左右墙联动", ICON_LINK, true)) {
        static const char *links[] = { "各自独立", "右墙复制", "右墙镜像" };
        int lk = (int)p->wall_link;
        if (ui_segmented("ins-link-seg", &lk, links, NULL, 3)) { p->wall_link = (UwWallLink)lk; g_changed = true; }
        ui_section_end();
    }
    if (ui_section_begin("ins-fill", "中墙黑边填充（默认）", ICON_WAND_SPARKLES, true)) {
        fill_editor("pf", &p->fill);
        hint("普通 16:9 视频放在中墙时两侧的空白会被自动填满。单个片段可在片段属性里单独设置。");
        ui_section_end();
    }
    if (ui_section_begin("ins-play", "播放", ICON_PLAY, true)) {
        row_toggle("ins-loop", "循环播放", &p->loop, true);
        slider("ins-mvol", "总音量", &p->master_volume, 0, 2, 1, "%.2f");
        /* background music: an audio asset mixed under the clips for the whole timeline */
        const char *names[65];
        UwId ids[64];
        int n = assets_of(UW_ASSET_AUDIO, names + 1, ids, 64);
        names[0] = "无";
        int cur = 0;
        for (int i = 0; i < n; i++) if (!strcmp(ids[i], p->bgm_asset)) cur = i + 1;
        ui_prop_begin("背景音乐");
        if (ui_dropdown("ins-bgm", &cur, names, n + 1)) {
            if (cur == 0) p->bgm_asset[0] = 0;
            else snprintf(p->bgm_asset, UW_ID_LEN, "%s", ids[cur - 1]);
            g_changed = true;
            g_media = true;
        }
        ui_prop_end();
        if (p->bgm_asset[0]) slider("ins-bgmv", "音乐音量", &p->bgm_volume, 0, 2, 0.8f, "%.2f");
        else if (!n) hint("导入 MP3 / WAV 等音频素材后，可在这里设为背景音乐。");
        ui_section_end();
    }
    if (E->pro && ui_section_begin("ins-canvas", "画布尺寸", ICON_RECTANGLE_HORIZONTAL, false)) {
        f32 cw = (f32)p->canvas_w, chh = (f32)p->canvas_h, sm = (f32)p->safe_margin;
        ui_prop_begin("宽度");
        if (ui_drag_float("ins-cw", &cw, 8, 640, 16384, "%.0f px")) { p->canvas_w = (int)cw; p->split[1] = UW_MIN(p->split[1], p->canvas_w); g_changed = true; }
        ui_prop_end();
        ui_prop_begin("高度");
        if (ui_drag_float("ins-ch", &chh, 8, 240, 4320, "%.0f px")) { p->canvas_h = (int)chh; g_changed = true; }
        ui_prop_end();
        ui_prop_begin("安全边距");
        if (ui_drag_float("ins-sm", &sm, 1, 0, 600, "%.0f px")) { p->safe_margin = (int)sm; g_changed = true; }
        ui_prop_end();
        ui_section_end();
    }
}

/* ---- wall ------------------------------------------------------------------------------------------------- */
static int assets_of(UwAssetType t, const char **names, UwId *ids, int max) {
    int n = 0;
    for (size_t i = 0; i < uw_vec_len(E->proj->assets) && n < max; i++)
        if (E->proj->assets[i].type == t) { names[n] = E->proj->assets[i].name; snprintf(ids[n], UW_ID_LEN, "%s", E->proj->assets[i].id); n++; }
    return n;
}
static int image_assets(const char **names, UwId *ids, int max) { return assets_of(UW_ASSET_IMAGE, names, ids, max); }

/* the effect's source: opens the code editor (custom effects carry their own code instead of a built-in effect) */
static void fx_code_row(const char *id, bool custom, int wall, const char *layer_id) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (ui_button_sized(id, ICON_CODE, custom ? "编辑源码（自定义动效）" : "查看 / 修改源码…", custom ? UI_BTN_ACCENT_SOFT : UI_BTN_SECONDARY, -1, 30)) {
            if (wall >= 0) fx_code_open_bg((UwWallId)wall);
            else fx_code_open_layer(layer_id);
        }
        ui_help(ui_fmt("%s-help", id), custom ? "这个动效使用自定义代码，上面选择的内置动效不起作用；速度、密度、大小、强度和配色仍然有效。\n在源码窗口里可以恢复内置动效。"
                                              : "每个动效都是一小段着色器代码。打开源码可以直接修改它，做出内置动效没有的画面；也可以让 AI 助手来改。");
    }
}

static void fx_editor(const char *pfx, UwEffect *fx, f32 *params, UwColor *cols, bool allow_ambient) {
    static const char *names[] = { "流动渐变", "粒子光斑", "光带扫光", "极光波纹", "点阵波动", "星空穿梭", "粒子连线", "流光丝带", "烟雾云海",
                                   "光束圣光", "科技网格", "水波涟漪", "六边形脉冲", "彩纸花瓣", "数据流", "氛围光" };
    static const UwEffect map[] = { UW_FX_FLOW_GRADIENT, UW_FX_PARTICLES, UW_FX_LIGHT_SWEEP, UW_FX_AURORA, UW_FX_DOT_GRID, UW_FX_STARFIELD, UW_FX_PLEXUS,
                                    UW_FX_WAVES, UW_FX_SMOKE, UW_FX_RAYS, UW_FX_GRID, UW_FX_RIPPLE, UW_FX_HEX, UW_FX_CONFETTI, UW_FX_DATASTREAM, UW_FX_AMBIENT };
    int n = (int)UW_ARRAY_COUNT(map) - (allow_ambient ? 0 : 1);
    int e = 0;
    for (int i = 0; i < n; i++) if (map[i] == *fx) e = i;
    ui_prop_begin("动效");
    if (ui_dropdown(ui_fmt("%s-fx", pfx), &e, names, n)) { *fx = map[e]; g_changed = true; }
    ui_prop_end();
    slider(ui_fmt("%s-p0", pfx), "速度", &params[0], 0, 3, 1, "%.2f");
    slider(ui_fmt("%s-p1", pfx), "密度", &params[1], 0, 2, 0.5f, "%.2f");
    slider(ui_fmt("%s-p2", pfx), "大小", &params[2], 0, 2, 0.5f, "%.2f");
    slider(ui_fmt("%s-p3", pfx), "强度", &params[3], 0, 2, 0.6f, "%.2f");
    color(ui_fmt("%s-c0", pfx), "配色 1", &cols[0]);
    color(ui_fmt("%s-c1", pfx), "配色 2", &cols[1]);
    color(ui_fmt("%s-c2", pfx), "配色 3", &cols[2]);
    color(ui_fmt("%s-c3", pfx), "底色", &cols[3]);
}

static void set_zone_mode(UwWallBg *bg, bool blur) {
    if (blur && bg->type != UW_BG_VIDEO_BLUR) { bg->custom_type = bg->type; bg->type = UW_BG_VIDEO_BLUR; }
    else if (!blur && bg->type == UW_BG_VIDEO_BLUR) {
        UwBgType t = bg->custom_type;
        bg->type = (t == UW_BG_VIDEO_BLUR || (int)t < 0 || t >= UW_BG_COUNT) ? UW_BG_GRADIENT : t;
    }
    g_changed = true;
    g_media = true;
}

/* How the centre side areas react when clips have different shapes (landscape, then portrait). */
static void bars_follow_props(const char *id) {
    UwProject *p = E->proj;
    static const char *follow[] = { "宽度不变", "跟随片段比例" };
    int fm = UW_CLAMP(p->bars_follow, 0, 1);
    ui_prop_help("宽度不变：两侧区域始终填在视频画面框两边；片段比例与画面框不同（例如横屏后面接竖屏）时，空出来的部分用视频模糊延伸填充。\n"
                 "跟随片段比例：两侧区域跟着当前片段的实际画面变宽或变窄，竖屏片段两边就是更宽的两侧区域。\n"
                 "某一段不想变化时，选中这段片段，打开「两侧区域不随本段变化」。");
    ui_prop_begin("两侧区域");
    if (ui_segmented(ui_fmt("%s-follow", id), &fm, follow, NULL, 2)) {
        p->bars_follow = fm;
        if (fm && p->bars_trans_dur < 0.05f) p->bars_trans_dur = 0.8f;
        if (fm) for (size_t i = 0; i < uw_vec_len(p->clips); i++) p->clips[i].bars_keep = false;   /* every clip adapts */
        g_changed = true;
    }
    ui_prop_end();
    if (!p->bars_follow) return;
    if (p->bar_width > 0 && !project_video_frame_manual(p)) {
        ui_text("两侧区域现在是固定宽度，跟随片段比例不起作用；请先打开「宽度自动」。", FONT_REGULAR, UI_FS_SMALL, g_theme.warning);
        return;
    }
    static const char *how[] = { "随转场", "自定时长", "直接切换" };
    int tm = UW_CLAMP(p->bars_trans, 0, 2);
    ui_prop_help("随片段转场：宽度变化与两段之间的转场（交叉淡化）同步，转场多长它就多长；片段之间没有转场时直接切换。\n"
                 "自定时长：新片段开始后，用下面的时长过渡到新的宽度，与转场无关。\n直接切换：不做过渡。");
    ui_prop_begin("宽度过渡");
    if (ui_segmented(ui_fmt("%s-btrans", id), &tm, how, NULL, 3)) { p->bars_trans = tm; g_changed = true; }
    ui_prop_end();
    if (p->bars_trans == 1) {
        f32 d = p->bars_trans_dur, old = d;
        slider(ui_fmt("%s-bdur", id), "过渡时长", &d, 0.1f, 5.0f, 0.8f, "%.1f s");
        if (d != old) p->bars_trans_dur = d;
    }
    if (p->bars_trans != 2) {
        static const char *ease[] = { "平滑", "匀速", "减速", "回弹" };
        int em = UW_CLAMP(p->bars_ease, 0, 3);
        ui_prop_begin("过渡曲线");
        if (ui_segmented(ui_fmt("%s-bease", id), &em, ease, NULL, 4)) { p->bars_ease = em; g_changed = true; }
        ui_prop_end();
    }
}

static void bar_width_editor(void) {
    UwProject *p = E->proj;
    bool aut = p->bar_width <= 0, was = aut;
    row_toggle("bar-auto", "宽度自动（填满视频画面框两边）", &aut, false);
    if (aut != was) p->bar_width = aut ? 0 : (int)project_bar_width(p);
    if (!aut) {
        UwRect C = project_wall_rect(p, UW_WALL_CENTER);
        f32 v = (f32)p->bar_width, old = v;
        slider("bar-w", "区域宽度", &v, 16, UW_MAX(C.w * 0.5f - 16, 32), project_bar_width(p), "%.0f px");
        if (v != old) p->bar_width = UW_MAX((int)v, 1);
    }
    bars_follow_props("bar");
}

/* centre wall: overview of its two side areas */
static void centre_zones_section(void) {
    UwProject *p = E->proj;
    if (!ui_section_begin("ins-zones", "视频两侧区域", ICON_COLUMNS_3, true)) return;
    for (int w = UW_ZONE_BAR_LEFT; w <= UW_ZONE_BAR_RIGHT; w++) {
        bool custom = project_region_custom(p, (UwWallId)w);
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
                ui_text(w == UW_ZONE_BAR_LEFT ? "左侧区域" : "右侧区域", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
                ui_text(custom ? ui_fmt("自定义内容 · %d 个图层", (int)uw_vec_len(p->walls[w].layers)) : "视频模糊延伸", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
            if (ui_button_sized(ui_fmt("zone-edit-%d", w), ICON_PENCIL, "编辑", UI_BTN_SECONDARY, 0, 28)) editor_select(SEL_WALL, (UwWallId)w, NULL);
        }
    }
    bar_width_editor();
    hint("中墙两侧区域默认显示视频模糊延伸；改为「自定义内容」后可以像左右墙一样放背景、Logo 与文字，视频会自动缩放到两个区域之间。");
    ui_section_end();
}

static void wall_inspector(UwWallId w) {
    UwProject *p = E->proj;
    UwRect wr = project_wall_rect(p, w);
    bool bar = uw_region_is_bar(w);
    HEADER(bar ? ICON_COLUMNS_3 : ICON_PANELS_TOP_LEFT, project_wall_name(w), ui_fmt("%d × %d px", (int)wr.w, (int)wr.h));
    if (w == UW_WALL_CENTER) video_frame_section();
    region_template_section(w);
    if (editor_region_locked(w)) return;
    if (project_region_source(p, w) != w) {
        CLAY({ .layout = { .padding = UI_PAD_ALL(14), .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(10) } }) {
            hint(p->wall_link == UW_LINK_COPY ? "右侧当前复制左侧的显示方式、背景与图层（右墙跟随左墙，中墙右侧区域跟随左侧区域）。编辑左侧即可同步。"
                                              : "右侧当前镜像左侧（位置左右对称，文字方向不变）。编辑左侧即可同步。");
            if (ui_button_sized("wl-unlink", ICON_UNLINK, "取消联动，单独编辑右侧", UI_BTN_SECONDARY, -1, 30)) { p->wall_link = UW_LINK_NONE; g_changed = true; }
        }
        return;
    }
    UwWallBg *bg = &p->walls[w].bg;
    if (w != UW_WALL_CENTER) {
        if (ui_section_begin(ui_fmt("ins-mode-%d", w), "显示方式", ICON_LAYERS, true)) {
            UwWallId nb = w == UW_ZONE_BAR_LEFT ? UW_WALL_LEFT : UW_WALL_RIGHT;      /* the wall a side area can join */
            const char *modes[] = { "视频模糊延伸", "自定义内容", w == UW_ZONE_BAR_LEFT ? "与左墙联动" : "与右墙联动" };
            static const char *micons[] = { ICON_WAND_SPARKLES, ICON_PALETTE, ICON_LINK };
            bool joined = bar && p->walls[w].join;
            int m = joined ? 2 : bg->type == UW_BG_VIDEO_BLUR ? 0 : 1;
            if (ui_segmented(ui_fmt("zmode-%d", w), &m, modes, micons, bar ? 3 : 2)) {
                p->walls[w].join = bar && m == 2;
                if (m < 2) set_zone_mode(bg, m == 0);
                g_changed = true;
                g_media = true;
                joined = p->walls[w].join;
            }
            if (joined) {
                bool nb_blur = p->walls[project_region_source(p, nb)].bg.type == UW_BG_VIDEO_BLUR;
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                    ui_badge(nb_blur ? "未生效" : "已联动", nb_blur ? ui_alpha(g_theme.warning, 0.18f) : ui_alpha(g_theme.accent, 0.18f), nb_blur ? g_theme.warning : g_theme.accent);
                    ui_help(ui_fmt("zjoin-help-%d", w),
                            "这个区域和相邻的墙合成一整块画面：背景只画一次，横跨两块区域，波浪、粒子、渐变、图片都会连续地穿过交界线。\n"
                            "背景在相邻的墙上修改；这个区域自己的图层（文字、Logo）照常显示在上面，墙上的图层也可以伸到这个区域里来。\n"
                            "相邻的墙是「视频模糊延伸」时联动不起作用，请先把那面墙改为「自定义内容」。");
                }
                if (ui_button_sized(ui_fmt("zjoin-go-%d", w), ICON_WALLPAPER, nb == UW_WALL_LEFT ? "去左墙修改背景…" : "去右墙修改背景…", UI_BTN_SECONDARY, -1, 28))
                    editor_select(SEL_WALL, nb, NULL);
            } else if (!bar && bg->type != UW_BG_VIDEO_BLUR) {
                UwWallId bz = w == UW_WALL_LEFT ? UW_ZONE_BAR_LEFT : UW_ZONE_BAR_RIGHT;
                bool j = p->walls[bz].join, was = j;
                ui_prop_help("打开后，这面墙的背景会连续地延伸到旁边的中墙侧区域：两块区域合成一整块画面，同一个波浪、同一张图片横跨交界线，不再断开。\n"
                             "也可以在中墙侧区域的「显示方式」里选择「联动」。");
                row_toggle(ui_fmt("zjoin-%d", w), w == UW_WALL_LEFT ? "背景延伸到中墙左侧区域（区域联动）" : "背景延伸到中墙右侧区域（区域联动）", &j, true);
                ui_prop_help_flush();
                if (j != was) p->walls[bz].join = j;
            }
            if (!joined && bg->type == UW_BG_VIDEO_BLUR) {
                if (bar) hint("显示中墙视频的模糊延伸（与中墙填充一致）。仍可在上面叠加图层。");
                else {
                    row_toggle(ui_fmt("zmir-%d", w), "镜像衔接（墙角两侧画面连续）", &bg->blur_mirror, true);
                    hint("显示主视频的画中画模糊画面，模糊强度、亮度、饱和度跟随中墙填充设置。仍可在上面叠加 Logo、文字等图层。");
                }
                if (ui_button_sized(ui_fmt("zfill-%d", w), ICON_SLIDERS_HORIZONTAL, "调整模糊效果…", UI_BTN_GHOST, -1, 28)) editor_select(SEL_NONE, UW_WALL_LEFT, NULL);
            }
            if (bar) bar_width_editor();
            ui_section_end();
        }
    } else if (uw_vec_len(p->clips)) {
        centre_zones_section();
    }
    if (bg->type != UW_BG_VIDEO_BLUR && !(bar && p->walls[w].join) && ui_section_begin(ui_fmt("ins-bg-%d", w), w == UW_WALL_CENTER ? "无视频时的背景" : bar ? "区域背景" : "墙面背景", ICON_WALLPAPER, true)) {
        static const char *types[] = { "纯色", "渐变", "图片", "视频", "动效" };
        static const UwBgType map[] = { UW_BG_COLOR, UW_BG_GRADIENT, UW_BG_IMAGE, UW_BG_VIDEO, UW_BG_EFFECT };
        int cur = bg->type == UW_BG_EFFECT ? 4 : bg->type == UW_BG_VIDEO ? 3 : (int)bg->type;
        if (ui_segmented(ui_fmt("bgt-%d", w), &cur, types, NULL, 5)) { bg->type = map[cur]; g_changed = true; }
        if (bg->type == UW_BG_COLOR) color(ui_fmt("bgc1-%d", w), "颜色", &bg->c1);
        else if (bg->type == UW_BG_GRADIENT) {
            color(ui_fmt("bgc1-%d", w), "颜色 1", &bg->c1);
            color(ui_fmt("bgc2-%d", w), "颜色 2", &bg->c2);
            slider(ui_fmt("bgang-%d", w), "角度", &bg->angle, -180, 180, 90, "%.0f°");
        } else if (bg->type == UW_BG_IMAGE || bg->type == UW_BG_VIDEO) {
            bool vid = bg->type == UW_BG_VIDEO;
            const char *names[64];
            UwId ids[64];
            int n = assets_of(vid ? UW_ASSET_VIDEO : UW_ASSET_IMAGE, names, ids, 64);
            int sel = -1;
            for (int i = 0; i < n; i++) if (!strcmp(ids[i], bg->asset)) sel = i;
            if (n) {
                ui_prop_begin(vid ? "循环视频" : "图片");
                if (ui_dropdown(ui_fmt("bgimg-%d", w), &sel, names, n)) { snprintf(bg->asset, UW_ID_LEN, "%s", ids[sel]); g_changed = true; }
                ui_prop_end();
            }
            if (ui_button_sized(ui_fmt("bgimp-%d", w), ICON_UPLOAD, n ? (vid ? "导入其他视频…" : "导入其他图片…") : (vid ? "选择背景视频…" : "选择背景图片…"), UI_BTN_SECONDARY, -1, 28)) {
                char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, vid ? "选择循环背景视频" : "选择背景图片", vid ? UW_FILES_VIDEO : UW_FILES_IMAGE, false);
                if (paths) {
                    size_t before = uw_vec_len(p->assets);
                    editor_import(paths, 1, false);
                    if (uw_vec_len(E->proj->assets) > before) {
                        bg = &E->proj->walls[w].bg;
                        snprintf(bg->asset, UW_ID_LEN, "%s", E->proj->assets[before].id);
                        bg->type = vid ? UW_BG_VIDEO : UW_BG_IMAGE;
                        g_changed = true;
                    }
                    uw_free_paths(paths);
                }
            }
            if (vid) hint("背景视频会静音循环播放，并与时间轴同步。适合动态背景、粒子、宣传片段等素材。");
            static const char *fits[] = { "完整", "铺满", "拉伸" };
            int f = UW_MIN((int)bg->fit, 2);
            if (ui_segmented(ui_fmt("bgfit-%d", w), &f, fits, NULL, 3)) { bg->fit = (UwFit)f; g_changed = true; }
        } else {
            fx_editor(ui_fmt("bgfx-%d", w), &bg->effect, bg->fx, bg->fx_colors, false);
            fx_code_row(ui_fmt("bgfx-code-%d", w), bg->fx_code != NULL, (int)w, NULL);
            save_preset_button("sp-bgfx", "存为特效预设…", SP_EFFECT, NULL, (int)w);
        }
        ui_section_end();
    }
    if ((w == UW_WALL_LEFT || w == UW_WALL_RIGHT) && bg->type != UW_BG_VIDEO_BLUR && ui_section_begin(ui_fmt("ins-amb-%d", w), "主视频氛围光延伸", ICON_SUN, true)) {
        slider(ui_fmt("amb-%d", w), "强度", &bg->ambient, 0, 1, 0.6f, "%.2f");
        slider(ui_fmt("ambr-%d", w), "延伸距离", &bg->ambient_reach, 0.05f, 1, 0.6f, "%.2f");
        hint("把中墙视频的模糊色彩从墙角延伸到侧墙，让三面墙浑然一体。");
        ui_section_end();
    }
    if (ui_section_begin(ui_fmt("ins-add-%d", w), "添加内容", ICON_PLUS, true)) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized(ui_fmt("wadd-t-%d", w), ICON_TYPE, "文字", UI_BTN_ACCENT_SOFT, -1, 30)) { editor_add_layer(w, UW_LAYER_TEXT, NULL, "新的标题"); editor_commit(); }
            if (ui_button_sized(ui_fmt("wadd-i-%d", w), ICON_IMAGE, "Logo", UI_BTN_SECONDARY, -1, 30)) {
                const UwAsset *img = editor_asset_for_layer_default(UW_ASSET_IMAGE);
                if (img) { editor_add_layer(w, UW_LAYER_IMAGE, img->id, NULL); editor_commit(); }
                else {
                    char **paths = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "选择 Logo 图片", UW_FILES_IMAGE, false);
                    if (paths) {
                        size_t before = uw_vec_len(p->assets);
                        editor_import(paths, 1, false);
                        if (uw_vec_len(E->proj->assets) > before) { editor_add_layer(w, UW_LAYER_IMAGE, E->proj->assets[before].id, NULL); editor_commit(); }
                        uw_free_paths(paths);
                    }
                }
            }
        }
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized(ui_fmt("wadd-s-%d", w), ICON_SQUARE, "形状", UI_BTN_SECONDARY, -1, 30)) { editor_add_layer(w, UW_LAYER_SHAPE, NULL, NULL); editor_commit(); }
            if (ui_button_sized(ui_fmt("wadd-f-%d", w), ICON_SPARKLES, "动效", UI_BTN_SECONDARY, -1, 30)) { editor_add_layer(w, UW_LAYER_EFFECT, NULL, NULL); editor_commit(); }
        }
        ui_section_end();
    }
    if ((w == UW_WALL_LEFT || w == UW_WALL_RIGHT) && ui_section_begin("ins-tpl", "一键模板", ICON_LAYOUT_TEMPLATE, !E->pro)) {
        const Library *lib = library_get();
        for (int i = 0; i < lib->ntemplates && i < 4; i++) {
            if (ui_button_sized(ui_fmt("tpl-q-%d", i), ICON_LAYOUT_TEMPLATE, lib->templates[i].name, UI_BTN_SECONDARY, -1, 30))
                library_apply_template_ui(i, 1u << w);   /* only this region: mixing templates */
        }
        if (ui_button_sized("tpl-gallery", ICON_LAYOUT_GRID, ui_fmt("打开模板库（%d 套）…", lib->ntemplates), UI_BTN_ACCENT_SOFT, -1, 32)) library_open_gallery();
        hint("模板按当前场地尺寸自动适配，套用后可随时撤销 (Ctrl+Z)。也可以把自己的设计保存为模板。");
        ui_section_end();
    }
}

/* ---- image editing: cut out, recolour, crop, flip, colour ------------------------------------------------------ */
static void image_edit_section(UwLayer *l) {
    if (!ui_section_begin("ly-sec-imgedit", "图片编辑", ICON_WAND_SPARKLES, true)) return;
    static UwColor s_tint = { 1, 1, 1, 1 };
    static f32 s_tol = 0.12f;
    static char s_msg[200];
    static UwId s_msg_layer;
    UwImgAdj *a = &l->adjust;
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    int cut = -1;                         /* run after the section is closed: the cut-out replaces the layer's image */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (ui_button_sized("ie-cut", ICON_ERASER, "一键去除背景", UI_BTN_ACCENT_SOFT, -1, 30)) cut = 0;
        ui_help("ie-cut-help", "自动判断：图片四周是同一种颜色（白底、黑底、单色底的 Logo 和产品图）时按颜色去除，边缘干净；\n"
                               "背景复杂（照片、人物）时用本机的 AI 抠图模型。\n"
                               "结果是一张带透明背景的新图片，原图仍在素材里；不满意按 Ctrl+Z 撤销。下面可以指定方式和容差重做。");
    }
    if (s_msg[0] && !strcmp(s_msg_layer, l->id)) ui_text(s_msg, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (ui_button_sized("ie-cut-c", NULL, "按纯色去除", UI_BTN_SECONDARY, -1, 26)) cut = 1;
        if (ui_button_sized("ie-cut-a", NULL, "AI 抠图", UI_BTN_SECONDARY, -1, 26)) cut = 2;
    }
    {
        f32 t = s_tol * 100.0f;
        ui_prop_help("按纯色去除时，和背景颜色相差多少以内算背景。背景没去干净就调大，主体被吃掉就调小。");
        ui_prop_begin("容差");
        if (ui_slider("ie-tol", &t, 2, 45, 12, "%.0f%%")) s_tol = t / 100.0f;
        ui_prop_end();
    }
    ui_separator(false);
    /* recolour */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (ui_button_sized("ie-tint", ICON_PAINT_BUCKET, "一键换色", UI_BTN_ACCENT_SOFT, -1, 30)) { editor_layer_recolor(id, s_tint, 1.0f, -1); g_changed = true; }
        if (ui_color_button("ie-tint-c", &s_tint) && a->tint_amount > 0) { a->tint = s_tint; g_changed = true; }
        ui_help("ie-tint-help", "把图片换成右边选的颜色。带透明背景的图片（Logo、图标）整体换成这个颜色；照片则着色并保留明暗。\n"
                                "换色后可以在下面调整强度和方式，强度调到 0 即恢复原色。");
    }
    if (a->tint_amount > 0) {
        static const char *tm[] = { "整体换色", "着色（保留明暗）" };
        int m = a->tint_mode ? 1 : 0;
        if (ui_segmented("ie-tint-m", &m, tm, NULL, 2)) { a->tint_mode = m; g_changed = true; }
        color("ie-tint-cur", "颜色", &a->tint);
        slider("ie-tint-a", "换色强度", &a->tint_amount, 0, 1, 1, "%.2f");
    }
    ui_separator(false);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized("ie-fh", ICON_FLIP_HORIZONTAL, "水平翻转", a->flip_h ? UI_BTN_ACCENT_SOFT : UI_BTN_SECONDARY, -1, 28)) { a->flip_h = !a->flip_h; g_changed = true; }
        if (ui_button_sized("ie-fv", ICON_FLIP_VERTICAL, "垂直翻转", a->flip_v ? UI_BTN_ACCENT_SOFT : UI_BTN_SECONDARY, -1, 28)) { a->flip_v = !a->flip_v; g_changed = true; }
    }
    slider("ie-br", "亮度", &a->brightness, -1, 1, 0, "%.2f");
    slider("ie-co", "对比度", &a->contrast, -1, 1, 0, "%.2f");
    slider("ie-sa", "饱和度", &a->saturation, -1, 1, 0, "%.2f");
    slider("ie-hu", "色相", &a->hue, -180, 180, 0, "%.0f°");
    row_toggle("ie-inv", "反色", &a->invert, false);
    slider("ie-rad", "圆角", &a->radius, 0, 0.5f, 0, "%.2f");
    ui_separator(false);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_CROP, 14, g_theme.text2);
        ui_text("裁切", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
        ui_help("ie-crop-help", "从四边各裁掉一部分（占图片宽 / 高的比例）。裁切不改动素材，随时可以调回 0。\n"
                                "裁切后图片按图层的「完整 / 铺满 / 拉伸」方式放进图层的框里；需要时再调整图层的宽度和高度。");
    }
    slider("ie-cl", "左", &a->crop_l, 0, 0.9f, 0, "%.2f");
    slider("ie-cr", "右", &a->crop_r, 0, 0.9f, 0, "%.2f");
    slider("ie-ct", "上", &a->crop_t, 0, 0.9f, 0, "%.2f");
    slider("ie-cb", "下", &a->crop_b, 0, 0.9f, 0, "%.2f");
    static const UwImgAdj none;
    if (memcmp(a, &none, sizeof none) && ui_button_sized("ie-reset", ICON_ROTATE_CCW, "还原图片（清除全部编辑）", UI_BTN_GHOST, -1, 28)) { *a = none; g_changed = true; }
    ui_section_end();
    if (cut >= 0) {                       /* l / a are stale after this */
        char err[240] = "", sum[160] = "";
        if (editor_layer_cutout(id, cut, cut ? s_tol : 0, sum, sizeof sum, err, sizeof err)) {
            snprintf(s_msg, sizeof s_msg, "%s", sum);
            if (!cut) ui_toast(UI_TOAST_SUCCESS, "已去除背景：%s", sum);
        } else { snprintf(s_msg, sizeof s_msg, "%s", err); ui_toast(UI_TOAST_ERROR, "%s", err); }
        snprintf(s_msg_layer, UW_ID_LEN, "%s", id);
    }
}

/* ---- clip ---------------------------------------------------------------------------------------------------- */
static void clip_inspector(UwClip *c, int idx) {
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, c->asset);
    char t[32];
    editor_format_time(project_clip_duration(p, c), t, sizeof t);
    HEADER(ICON_FILM, ui_fmt("片段 %d", idx + 1), t);
    CLAY({ .layout = { .padding = UI_PAD(14, 14, 12, 4), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        int tw, th;
        ID3D11ShaderResourceView *srv = editor_thumb(c->asset, &tw, &th);
        if (srv) ui_image_cover(CLAY_ID("clip-thumb"), srv, tw, th, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(96)), CLAY_SIZING_FIXED(ui_dp(54)) }, 6);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .sizing = { UI_GROW_X, UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(a && a->name ? a->name : "缺失的素材", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            if (a) ui_text(ui_fmt("%d×%d · %.2f fps · %s", a->info.width, a->info.height, a->info.fps, a->info.vcodec), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
    }
    CLAY({ .layout = { .padding = UI_PAD(14, 14, 4, 4), .sizing = { UI_GROW_X, UI_FIT } } }) {
        if (ui_button_sized("cl-aitpl", ICON_SPARKLES, "AI 按这段视频定制模板", UI_BTN_ACCENT_SOFT, -1, 30)) ai_panel_custom_template(NULL, NULL, 1);
    }
    if (ui_section_begin("cl-fit", "中墙画面", ICON_RECTANGLE_HORIZONTAL, true)) {
        /* fit inside the video frame (or the clip's own rectangle) */
        static const char *fits[] = { "完整", "铺满", "拉伸", "原始像素" };
        static const UwFit fv[] = { UW_FIT_CONTAIN, UW_FIT_COVER, UW_FIT_STRETCH, UW_FIT_ORIGINAL };
        int f = 0;
        for (int i = 0; i < 4; i++) if (c->fit == fv[i]) f = i;
        if (ui_segmented("cl-fit-seg", &f, fits, NULL, 4)) { c->fit = fv[f]; g_changed = true; }
        if (c->fit == UW_FIT_CUSTOM) {   /* older projects */
            slider("cl-scale", "缩放", &c->scale, 0.2f, 4, 1, "%.2fx");
            slider("cl-ox", "水平偏移", &c->offset_x, -1, 1, 0, "%.3f");
            slider("cl-oy", "垂直偏移", &c->offset_y, -1, 1, 0, "%.3f");
        }
        UwRect vfr = project_video_frame(p);
        f32 car = asset_ar(a), frame_ar = vfr.w / UW_MAX(vfr.h, 1.0f);
        if (!c->own_frame && car > 0 && fabsf(car - frame_ar) > 0.02f * frame_ar)
            hint(ui_fmt("这段视频是 %s，画面框是 %s：完整 = 两侧留出填充，铺满 = 裁掉一部分，拉伸 = 变形填满；也可以给这段设置独立的位置与大小。",
                        ratio_label(car), ratio_label(frame_ar)));
        if (!c->own_frame && car > 0 && fabsf(car - frame_ar) > 0.02f * frame_ar) {
            bool adapt = p->bars_follow == 1 && !c->bars_keep, was = adapt;
            ui_prop_help("打开后，播放到这一段时中墙两侧区域会变宽或变窄，贴合这段视频的实际画面（不再用模糊延伸填充）。\n"
                         "过渡的方式、时长和曲线在「视频画面框」或两侧区域的属性里设置，对整个项目生效。");
            row_toggle("cl-bars", "两侧区域贴合这段的比例", &adapt, false);
            ui_prop_help_flush();
            if (adapt != was) {
                if (adapt) {
                    if (p->bars_follow != 1) {     /* first use: only this clip adapts, the others stay as they were */
                        p->bars_follow = 1;
                        if (p->bars_trans_dur < 0.05f) p->bars_trans_dur = 0.8f;
                        for (size_t i = 0; i < uw_vec_len(p->clips); i++) p->clips[i].bars_keep = true;
                    }
                    c->bars_keep = false;
                } else c->bars_keep = true;
                g_changed = true;
            }
        }
        bool own = c->own_frame;
        row_toggle("cl-own", "使用独立的位置与大小", &own, false);
        if (own != c->own_frame) {
            if (own) {   /* start from where the clip is drawn now */
                UwRect r = project_clip_rect(p, c, a ? a->info.width : 1920, a ? a->info.height : 1080);
                project_rect_frac(p, r, c->frame);
            }
            c->own_frame = own;
            g_changed = true;
        }
        if (c->own_frame) {
            UwRect r = project_frac_rect(p, c->frame);
            if (rect_fields("cf", &r) | rect_actions("cf", &r, car)) { project_rect_frac(p, r, c->frame); g_changed = true; }
            if (ui_button_sized("cf-reset", ICON_ROTATE_CCW, "一键还原（回到画面框）", UI_BTN_ACCENT_SOFT, -1, 30)) { c->own_frame = false; g_changed = true; }
        } else if (ui_button_sized("cf-frame", ICON_SCAN, "调整所有片段共用的画面框…", UI_BTN_GHOST, -1, 28)) {
            editor_select(SEL_WALL, UW_WALL_CENTER, NULL);
        }
        ui_section_end();
    }
    if (ui_section_begin("cl-fill", "两侧填充", ICON_WAND_SPARKLES, true)) {
        row_toggle("cl-fo", "单独设置（不跟随默认）", &c->fill_override, false);
        if (c->fill_override) fill_editor("cf", &c->fill);
        else hint("当前使用项目默认的填充效果。");
        ui_section_end();
    }
    if (ui_section_begin("cl-audio", "声音与转场", ICON_VOLUME_2, true)) {
        slider("cl-vol", "音量", &c->volume, 0, 2, 1, "%.2f");
        row_toggle("cl-mute", "静音", &c->muted, false);
        static const char *trs[] = { "硬切", "交叉淡化（仅中墙）", "黑场过渡（仅中墙）", "全屏切屏（三面墙一起）" };
        bool screen = c->screen_fx[0] || c->screen_code;
        int tr = screen ? 3 : (int)c->transition;
        ui_prop_help("切到下一段时怎样过渡。\n前三种只作用于中墙的视频，左右墙不动。\n"
                     "全屏切屏：整张画布（视频 + 三面墙的设计）一起过渡到下一段；下一段用了另一套场景时，墙面设计也在这个过渡里换过去。");
        ui_prop_begin("转场");
        if (ui_dropdown("cl-tr", &tr, trs, 4)) {
            if (tr == 3) editor_clip_set_screen_fx(c, c->screen_fx[0] ? c->screen_fx : "dissolve", c->screen_code);
            else { c->screen_fx[0] = 0; c->screen_code = NULL; c->transition = (UwTransition)tr; }
            g_changed = true;
            g_media = true;
        }
        ui_prop_end();
        if (c->screen_fx[0] || c->screen_code) {
            const char *names[40];
            int nt = fxcode_transition_count(), cur = c->screen_code ? nt : UW_MAX(fxcode_transition_find(c->screen_fx), 0);
            for (int i = 0; i < nt && i < 39; i++) names[i] = fxcode_transition_title(i);
            names[nt] = "自定义（源码）";
            ui_prop_begin("过渡效果");
            if (ui_dropdown("cl-sfx", &cur, names, c->screen_code ? nt + 1 : nt)) { editor_clip_set_screen_fx(c, fxcode_transition_name(cur), NULL); g_changed = true; }
            ui_prop_end();
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                if (ui_button_sized("cl-sfx-code", ICON_CODE, c->screen_code ? "编辑源码（自定义过渡）" : "查看 / 修改源码…", c->screen_code ? UI_BTN_ACCENT_SOFT : UI_BTN_SECONDARY, -1, 28)) fx_code_open_transition(c->id);
                if (ui_button_sized("cl-sfx-all", ICON_LIST_VIDEO, "全部片段…", UI_BTN_SECONDARY, 0, 28)) screen_fx_dialog_open();
            }
        }
        if (c->transition != UW_TR_CUT) {
            f32 d = (f32)c->transition_dur;
            ui_prop_begin("转场时长");
            if (ui_slider("cl-trd", &d, 0.1f, 5, 1, "%.1f s")) { c->transition_dur = d; g_changed = true; g_media = true; }
            ui_prop_end();
        }
        ui_section_end();
    }
    if (ui_section_begin("cl-scene", "本段的墙面设计（场景）", ICON_LAYOUT_TEMPLATE, true)) {
        ui_prop_help("每段视频可以有自己的一套墙面设计（左右墙、两侧区域的背景和图层），叫做场景。不设置时所有片段共用一套。\n"
                     "新建后，播放头在这一段时，画布显示并编辑的就是这一段的场景：套模板、改文字都只影响它。\n"
                     "配合「全屏切屏」转场，播到这一段时三面墙会连同视频一起换成它的设计。");
        int ns = project_scene_count(p);
        const char *names[33];
        int cur = UW_MAX(project_clip_scene(p, c), 0);
        if (ns) {
            for (int i = 0; i < ns && i < 32; i++) names[i] = p->scenes[i].name;
            ui_prop_begin("场景");
            if (ui_dropdown("cl-scene-dd", &cur, names, UW_MIN(ns, 32))) {
                snprintf(c->scene, UW_ID_LEN, "%s", cur == 0 ? "" : p->scenes[cur].id);
                g_changed = true;
                g_media = true;
                editor_scene_select(cur);
            }
            ui_prop_end();
            ui_prop_begin("名称");
            if (ui_text_input("cl-scene-name", p->scenes[cur].name, sizeof p->scenes[cur].name, "场景名称")) g_changed = true;
            ui_prop_end();
        } else {
            ui_prop_begin("场景");
            ui_text("全部片段共用一套设计", FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
            ui_prop_end();
        }
        ui_prop_help_flush();
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized("cl-scene-new", ICON_PLUS, "为本段新建场景", UI_BTN_ACCENT_SOFT, -1, 30)) {
                int si = editor_scene_new_for_clip(idx, ui_fmt("片段 %d 的场景", idx + 1));
                editor_seek(project_clip_start(E->proj, idx) + 0.05);
                ui_toast(UI_TOAST_SUCCESS, "已新建「%s」（当前设计的副本）。现在套模板、改内容只影响这一段", E->proj->scenes[si].name);
                ui_section_end();
                return;
            }
            if (ns && cur > 0 && ui_button_sized("cl-scene-del", ICON_TRASH_2, "删除这个场景", UI_BTN_GHOST, 0, 30)) {
                editor_commit();
                project_scene_remove(p, cur);
                editor_changed(true);
                editor_commit();
                ui_section_end();
                return;
            }
        }
        if (ns && ui_button_sized("cl-scene-tpl", ICON_LAYOUT_GRID, "给这个场景套用模板…", UI_BTN_SECONDARY, -1, 28)) { editor_scene_select(cur); library_open_gallery(); }
        ui_section_end();
    }
    if (E->pro && ui_section_begin("cl-trim", "裁剪", ICON_SCISSORS, true)) {
        f32 in = (f32)c->in, out = (f32)(c->out > 0 ? c->out : (a ? a->info.duration : 0));
        f32 maxd = a ? (f32)a->info.duration : 3600;
        ui_prop_begin("入点");
        if (ui_drag_float("cl-in", &in, 0.05f, 0, UW_MAX(out - 0.1f, 0), "%.2f s")) { c->in = in; g_changed = true; g_media = true; }
        ui_prop_end();
        ui_prop_begin("出点");
        if (ui_drag_float("cl-out", &out, 0.05f, in + 0.1f, maxd, "%.2f s")) { c->out = out >= maxd - 0.01f ? 0 : out; g_changed = true; g_media = true; }
        ui_prop_end();
        ui_section_end();
    }
    CLAY({ .layout = { .padding = UI_PAD_ALL(14), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized("cl-up", ICON_ARROW_UP, "前移", UI_BTN_SECONDARY, -1, 30)) { editor_move_clip(c->id, idx - 1); editor_commit(); return; }
        if (ui_button_sized("cl-dn", ICON_ARROW_DOWN, "后移", UI_BTN_SECONDARY, -1, 30)) { editor_move_clip(c->id, idx + 1); editor_commit(); return; }
        if (ui_button_sized("cl-del", ICON_TRASH_2, "移除", UI_BTN_DANGER, -1, 30)) { editor_remove_clip(c->id); editor_commit(); return; }
    }
}

/* ---- track clip (V2.. overlay video / A2.. audio) ---------------------------------------------------------------- */
static void tclip_inspector(UwTrackClip *c) {
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, c->asset);
    const UwTrack *tr = project_find_track(p, c->track, NULL);
    bool video = tr && tr->kind == UW_TRACK_VIDEO;
    bool still = a && (a->type == UW_ASSET_IMAGE || a->info.is_image);
    f64 dur = project_tclip_duration(p, c);
    char t[32];
    editor_format_time(dur, t, sizeof t);
    HEADER(video ? ICON_FILM : ICON_MUSIC, ui_fmt("%s 片段", tr ? ui_fmt("%s", project_track_label(p, tr)) : "轨道"), t);
    CLAY({ .layout = { .padding = UI_PAD(14, 14, 12, 4), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        int tw, th;
        ID3D11ShaderResourceView *srv = video ? editor_thumb(c->asset, &tw, &th) : NULL;
        if (srv) ui_image_cover(CLAY_ID("tc-thumb"), srv, tw, th, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(96)), CLAY_SIZING_FIXED(ui_dp(54)) }, 6);
        else CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(54)), CLAY_SIZING_FIXED(ui_dp(54)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                    .backgroundColor = ui_col(g_theme.panel3), .cornerRadius = UI_RADIUS_ALL(6) }) { ui_icon(ICON_MUSIC, 22, g_theme.text3); }
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .sizing = { UI_GROW_X, UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(a && a->name ? a->name : "缺失的素材", FONT_MEDIUM, UI_FS_BODY, a ? g_theme.text : g_theme.danger);
            if (a && a->type == UW_ASSET_VIDEO) ui_text(ui_fmt("%d×%d · %s", a->info.width, a->info.height, a->info.has_audio ? "含声音" : "无声音"), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            else if (a && a->type == UW_ASSET_IMAGE) ui_text(ui_fmt("图片 %d×%d", a->img_w, a->img_h), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            else if (a) ui_text("音频", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
    }
    f64 media_len = (a && !still) ? a->info.duration : 3600;
    if (ui_section_begin("tc-time", "时间", ICON_CLOCK, true)) {
        f32 start = (f32)c->start, d = (f32)dur, in = (f32)c->in;
        ui_prop_begin("开始");
        if (ui_drag_float("tc-start", &start, 0.05f, 0, 36000, "%.2f s")) { c->start = UW_MAX(start, 0.0f); g_changed = true; }
        ui_prop_end();
        ui_prop_begin("时长");
        if (ui_drag_float("tc-dur", &d, 0.05f, 0.1f, (f32)UW_MAX(media_len - c->in, 0.1), "%.2f s")) { c->out = c->in + d; g_changed = true; }
        ui_prop_end();
        if (E->pro && !still) {
            f32 out = (f32)(c->in + dur);
            ui_prop_begin("入点");
            if (ui_drag_float("tc-in", &in, 0.05f, 0, UW_MAX(out - 0.1f, 0), "%.2f s")) { c->in = in; c->out = out; g_changed = true; }
            ui_prop_end();
            ui_prop_begin("出点");
            if (ui_drag_float("tc-out", &out, 0.05f, in + 0.1f, (f32)media_len, "%.2f s")) { c->out = out >= media_len - 0.01 ? 0 : out; g_changed = true; }
            ui_prop_end();
        }
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized("tc-tohead", ICON_ARROW_RIGHT_TO_LINE, "移到播放头", UI_BTN_SECONDARY, -1, 28)) { c->start = editor_time(); g_changed = true; }
            if (ui_button_sized("tc-split", ICON_SCISSORS, "在播放头处拆分", UI_BTN_SECONDARY, -1, 28)) {
                UwId id;
                snprintf(id, UW_ID_LEN, "%s", c->id);
                UwTrackClip *b = editor_split_tclip(id, editor_time());
                if (b) { editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id); editor_commit(); }
                else ui_toast(UI_TOAST_INFO, "播放头不在这个片段内部");
                ui_section_end();
                return;
            }
        }
        ui_section_end();
    }
    if (video && ui_section_begin("tc-pic", "画面", ICON_RECTANGLE_HORIZONTAL, true)) {
        static const char *fits[] = { "完整", "铺满", "拉伸", "原始像素" };
        static const UwFit fv[] = { UW_FIT_CONTAIN, UW_FIT_COVER, UW_FIT_STRETCH, UW_FIT_ORIGINAL };
        int f = 0;
        for (int k = 0; k < 4; k++) if (c->fit == fv[k]) f = k;
        if (ui_segmented("tc-fit", &f, fits, NULL, 4)) { c->fit = fv[f]; g_changed = true; }
        bool own = c->frame[2] > 0.001f && c->frame[3] > 0.001f;
        bool want = own;
        row_toggle("tc-own", "使用独立的位置与大小", &want, false);
        f32 car = asset_ar(a);
        if (want != own) {
            if (want) {   /* start from where the picture is now */
                UwRect r = project_tclip_rect(p, c, a && a->type == UW_ASSET_IMAGE ? a->img_w : (a ? a->info.width : 1920), a && a->type == UW_ASSET_IMAGE ? a->img_h : (a ? a->info.height : 1080));
                project_rect_frac(p, r, c->frame);
            } else memset(c->frame, 0, sizeof c->frame);
            g_changed = true;
            own = want;
        }
        if (own) {
            UwRect r = project_frac_rect(p, c->frame);
            if (rect_fields("tf", &r) | rect_actions("tf", &r, car)) { project_rect_frac(p, r, c->frame); g_changed = true; }
            if (ui_button_sized("tf-reset", ICON_ROTATE_CCW, "还原（铺在视频画面框里）", UI_BTN_ACCENT_SOFT, -1, 30)) { memset(c->frame, 0, sizeof c->frame); g_changed = true; }
        } else hint("没有单独设置：和主视频共用视频画面框。直接在画布上拖动它的虚线框，或打开上面的开关，就可以做成画中画。");
        slider("tc-op", "不透明度", &c->opacity, 0, 1, 1, "%.2f");
        static const char *blends[] = { "正常", "叠加 (Add)", "滤色 (Screen)", "正片叠底 (Multiply)" };
        int bm = UW_CLAMP((int)c->blend, 0, 3);
        ui_prop_begin("混合模式");
        if (ui_dropdown("tc-blend", &bm, blends, 4)) { c->blend = (UwBlendMode)bm; g_changed = true; }
        ui_prop_end();
        ui_section_end();
    }
    if (!still && ui_section_begin("tc-audio", video ? "声音与淡入淡出" : "音量与淡入淡出", ICON_VOLUME_2, true)) {
        slider("tc-vol", "音量", &c->volume, 0, 2, 1, "%.2f");
        row_toggle("tc-mute", "静音", &c->muted, false);
        f32 maxf = (f32)UW_MAX(dur, 0.1);
        slider("tc-fi", "淡入", &c->fade_in, 0, maxf, 0, "%.2f s");
        slider("tc-fo", "淡出", &c->fade_out, 0, maxf, 0, "%.2f s");
        ui_section_end();
    } else if (still && ui_section_begin("tc-fade", "淡入淡出", ICON_BLEND, true)) {
        f32 maxf = (f32)UW_MAX(dur, 0.1);
        slider("tc-fi", "淡入", &c->fade_in, 0, maxf, 0, "%.2f s");
        slider("tc-fo", "淡出", &c->fade_out, 0, maxf, 0, "%.2f s");
        ui_section_end();
    }
    if (tr) {   /* move to another track of the same kind */
        const char *labels[16];
        UwId ids[16];
        int n = 0, cur = 0;
        for (size_t k = 0; k < uw_vec_len(p->tracks) && n < 16; k++) {
            if (p->tracks[k].kind != tr->kind) continue;
            labels[n] = ui_fmt("%s", project_track_label(p, &p->tracks[k]));
            snprintf(ids[n], UW_ID_LEN, "%s", p->tracks[k].id);
            if (!strcmp(p->tracks[k].id, c->track)) cur = n;
            n++;
        }
        if (n > 1 && ui_section_begin("tc-track", "所在轨道", ICON_LAYERS, true)) {
            ui_prop_begin("轨道");
            if (ui_dropdown("tc-trk", &cur, labels, n)) { snprintf(c->track, UW_ID_LEN, "%s", ids[cur]); g_changed = true; }
            ui_prop_end();
            ui_section_end();
        }
    }
    CLAY({ .layout = { .padding = UI_PAD_ALL(14), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        UwId id;
        snprintf(id, UW_ID_LEN, "%s", c->id);
        if (ui_button_sized("tc-dup", ICON_COPY, "复制", UI_BTN_SECONDARY, -1, 30)) {
            UwTrackClip *b = editor_duplicate_tclip(id);
            if (b) editor_select(SEL_TCLIP, UW_WALL_CENTER, b->id);
            editor_commit();
            return;
        }
        if (ui_button_sized("tc-del", ICON_TRASH_2, "删除", UI_BTN_DANGER, -1, 30)) { editor_delete_tclip(id); editor_commit(); return; }
    }
}

/* ---- layer ---------------------------------------------------------------------------------------------------- */
static char g_text_buf[4096];
static UwId g_text_owner;

static const char *k_fonts[] = { "思源黑体 Noto Sans SC", "Inter (英文)", "马善政楷书 (毛笔书法)", "志莽行书 (行书)", "站酷庆科黄油体 (粗标题)",
                                 "站酷小薇 (典雅)", "Orbitron (科幻英文)", "Bebas Neue (海报英文)", "Cinzel (古典英文)", "Playfair Display (衬线英文)",
                                 "微软雅黑", "黑体", "等线", "宋体", "楷体", "仿宋" };
static const char *k_font_names[] = { "Noto Sans SC", "Inter", "Ma Shan Zheng", "Zhi Mang Xing", "ZCOOL QingKe HuangYou", "ZCOOL XiaoWei", "Orbitron",
                                      "Bebas Neue", "Cinzel", "Playfair Display", "微软雅黑", "黑体", "等线", "宋体", "楷体", "仿宋" };

/* ---- alignment to the region (all layer types) ------------------------------------------------------------- */
static bool g_align_safe;

static void align_layer(UwLayer *l, UwWallId w, int mode) {
    UwRect wr = project_wall_rect(E->proj, w);
    f32 m = g_align_safe ? (f32)E->proj->safe_margin : 0.0f;
    f32 bw, bh;
    layers_box(composer_res(E->comp), l, &bw, &bh);
    f32 a = l->rotation * UW_PI / 180.0f;
    f32 hw = bw * l->scale * 0.5f, hh = bh * l->scale * 0.5f;
    f32 ex = hw * fabsf(cosf(a)) + hh * fabsf(sinf(a)), ey = hw * fabsf(sinf(a)) + hh * fabsf(cosf(a));
    switch (mode) {
    case 0: l->x = m + ex; break;                       /* left   */
    case 1: l->x = wr.w * 0.5f; break;                  /* centre */
    case 2: l->x = wr.w - m - ex; break;                /* right  */
    case 3: l->y = m + ey; break;                       /* top    */
    case 4: l->y = wr.h * 0.5f; break;                  /* middle */
    default: l->y = wr.h - m - ey; break;               /* bottom */
    }
    l->x = roundf(l->x);
    l->y = roundf(l->y);
    g_changed = true;
}

static void align_toolbar(UwLayer *l, UwWallId w) {
    static const char *icons[] = { ICON_ALIGN_START_VERTICAL, ICON_ALIGN_CENTER_VERTICAL, ICON_ALIGN_END_VERTICAL,
                                   ICON_ALIGN_START_HORIZONTAL, ICON_ALIGN_CENTER_HORIZONTAL, ICON_ALIGN_END_HORIZONTAL };
    static const char *tips[] = { "左对齐到区域", "水平居中", "右对齐到区域", "顶端对齐", "垂直居中", "底端对齐" };
    static const char *refs[] = { "墙面", "安全区" };
    int rr = g_align_safe ? 1 : 0;
    /* six buttons + the reference switch need ~310 dp: narrow inspectors put the switch on its own row */
    UwRect ir = ui_rect_of(CLAY_IDI("inspector", (int)E->sel));
    bool one_row = ir.w <= 0 || ir.w >= ui_dp(320);
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(2), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        for (int i = 0; i < 6; i++) {
            if (i == 3) CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(1)), CLAY_SIZING_FIXED(ui_dp(18)) } }, .backgroundColor = ui_col(g_theme.border) }) {}
            if (ui_icon_button_sized(ui_fmt("al-%d", i), icons[i], tips[i], false, 28, 15)) align_layer(l, w, i);
        }
        if (one_row) {
            ui_spacer();
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(96)), UI_FIT } } }) {
                if (ui_segmented("al-ref", &rr, refs, NULL, 2)) g_align_safe = rr == 1;
            }
        }
    }
    if (!one_row) {
        ui_prop_begin("对齐参照");
        if (ui_segmented("al-ref", &rr, refs, NULL, 2)) g_align_safe = rr == 1;
        ui_prop_end();
    }
}

/* ---- video rectangles (shared video frame / a clip's own frame) ------------------------------------------ */
static const char *ratio_label(f32 ar) {
    static const struct { f32 r; const char *n; } k[] = { { 16.0f / 9, "16:9" }, { 4.0f / 3, "4:3" }, { 21.0f / 9, "21:9" }, { 64.0f / 27, "21:9" },
                                                          { 1.0f, "1:1" }, { 9.0f / 16, "9:16" }, { 32.0f / 9, "32:9" }, { 3.0f / 2, "3:2" } };
    for (size_t i = 0; i < UW_ARRAY_COUNT(k); i++) if (fabsf(ar - k[i].r) < 0.015f * k[i].r) return k[i].n;
    return ui_fmt("%.2f:1", ar);
}

static f32 asset_ar(const UwAsset *a) {
    if (!a || a->info.width <= 0 || a->info.height <= 0) return 0;
    bool rot = a->info.rotation == 90 || a->info.rotation == 270;
    return rot ? (f32)a->info.height / a->info.width : (f32)a->info.width / a->info.height;
}

static bool g_lock_ratio = true;

/* X / Y / W / H in centre-wall pixels; true when changed (r updated) */
static bool rect_fields(const char *id, UwRect *r) {
    UwRect C = project_wall_rect(E->proj, UW_WALL_CENTER);
    f32 x = r->x - C.x, y = r->y - C.y, w = r->w, h = r->h, ar = r->w / UW_MAX(r->h, 1.0f);
    bool ch = false;
    ui_prop_begin("位置");
    ch |= ui_drag_float(ui_fmt("%s-x", id), &x, 1, -C.w, C.w * 2, "X %.0f");
    ch |= ui_drag_float(ui_fmt("%s-y", id), &y, 1, -C.h, C.h * 2, "Y %.0f");
    ui_prop_end();
    ui_prop_begin("大小");
    if (ui_drag_float(ui_fmt("%s-w", id), &w, 1, 16, C.w * 4, "宽 %.0f")) { ch = true; if (g_lock_ratio) h = w / ar; }
    if (ui_drag_float(ui_fmt("%s-h", id), &h, 1, 16, C.h * 4, "高 %.0f")) { ch = true; if (g_lock_ratio) w = h * ar; }
    ui_prop_end();
    if (ch) *r = (UwRect){ C.x + roundf(x), C.y + roundf(y), roundf(UW_MAX(w, 16)), roundf(UW_MAX(h, 16)) };
    return ch;
}

/* one-click actions + ratio presets; media_ar = the video's own ratio ("跟随视频") */
static bool rect_actions(const char *id, UwRect *r, f32 media_ar) {
    UwRect C = project_wall_rect(E->proj, UW_WALL_CENTER), n = *r;
    bool ch = false;
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized(ui_fmt("%s-hc", id), ICON_ALIGN_HORIZONTAL_JUSTIFY_CENTER, "水平居中", UI_BTN_SECONDARY, -1, 28)) { n.x = C.x + roundf((C.w - n.w) * 0.5f); ch = true; }
        if (ui_button_sized(ui_fmt("%s-vc", id), ICON_ALIGN_VERTICAL_JUSTIFY_CENTER, "垂直居中", UI_BTN_SECONDARY, -1, 28)) { n.y = C.y + roundf((C.h - n.h) * 0.5f); ch = true; }
    }
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized(ui_fmt("%s-fh", id), ICON_MOVE_VERTICAL, "铺满高度", UI_BTN_SECONDARY, -1, 28)) {
            f32 ar = n.w / UW_MAX(n.h, 1.0f);
            n.h = C.h; n.w = roundf(C.h * ar); n.y = C.y; n.x = C.x + roundf((C.w - n.w) * 0.5f);
            ch = true;
        }
        if (ui_button_sized(ui_fmt("%s-fw", id), ICON_MAXIMIZE, "铺满中墙", UI_BTN_SECONDARY, -1, 28)) { n = C; ch = true; }
    }
    static const char *names[] = { "跟随视频", "16:9", "4:3", "21:9", "1:1", "9:16" };
    static const f32 ratios[] = { 0, 16.0f / 9, 4.0f / 3, 21.0f / 9, 1.0f, 9.0f / 16 };
    int cur = -1;
    for (int i = 1; i < 6; i++) if (fabsf(n.w / UW_MAX(n.h, 1.0f) - ratios[i]) < 0.01f * ratios[i]) cur = i;
    ui_prop_begin("比例");
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
        int sel = cur < 0 ? 0 : cur;
        const char *items[6];
        for (int i = 0; i < 6; i++) items[i] = i == 0 ? ui_fmt("跟随视频（%s）", media_ar > 0 ? ratio_label(media_ar) : "--") : names[i];
        if (ui_dropdown(ui_fmt("%s-ratio", id), &sel, items, 6)) {
            f32 ar = sel == 0 ? (media_ar > 0 ? media_ar : 16.0f / 9) : ratios[sel];
            f32 cx = n.x + n.w * 0.5f, cy = n.y + n.h * 0.5f;
            f32 h = n.h, w = h * ar;
            if (w > C.w) { w = C.w; h = w / ar; }
            n = (UwRect){ roundf(cx - w * 0.5f), roundf(cy - h * 0.5f), roundf(w), roundf(h) };
            ch = true;
        }
    }
    ui_toggle(ui_fmt("%s-lock", id), &g_lock_ratio);
    ui_prop_end();
    ui_tooltip_for(ui_id(ui_fmt("%s-lock", id)), "锁定比例：修改宽或高时另一边一起变化");
    if (ch) *r = n;
    return ch;
}

static void video_frame_section(void) {
    UwProject *p = E->proj;
    if (!ui_section_begin("ins-vframe", "视频画面框", ICON_SCAN, true)) return;
    bool manual = project_video_frame_manual(p);
    UwRect F = project_video_frame(p);
    f32 par = project_primary_aspect(p);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(14, 14, 0, 2), .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_badge(manual ? "手动" : ui_fmt("自动 · %s", ratio_label(par)), g_theme.panel3, g_theme.text2);
        ui_help("vf-desc", "自动：按第一段视频的比例放到最大。\n手动：所有片段放进这个框里（片段也可以单独设置位置）；中墙两侧区域填满框外的空间。\n"
                           "调整：拖动画布上的虚线框，或修改下面的数值。拖四角等比缩放（按住 Shift 自由缩放），拖四边改变宽或高，"
                           "按住 Alt 以中心为基准；靠近中线、边缘和满高时会自动吸附。");
    }
    if (!p->frame_lock) {
        if (rect_fields("vf", &F)) editor_set_video_frame_rect(F);
        if (rect_actions("vf", &F, par)) editor_set_video_frame_rect(F);
        if (manual && ui_button_sized("vf-reset", ICON_ROTATE_CCW, "一键还原（自动）", UI_BTN_ACCENT_SOFT, -1, 30)) editor_set_video_frame(NULL);
    } else hint(ui_fmt("已锁定：x %.0f · y %.0f · %.0f × %.0f px。画布上的虚线框不能再被拖动。", F.x, F.y, F.w, F.h));
    { bool was = p->frame_lock; row_toggle("vf-lock", "锁定画面框（不能拖动）", &p->frame_lock, false); if (was != p->frame_lock) editor_commit(); }
    bars_follow_props("vf");
    ui_section_end();
}

/* ---- templates: how a region follows them (follow / custom / locked) ------------------------------------ */
static void region_template_section(UwWallId w) {
    UwWall *wl = &E->proj->walls[w];
    if (!ui_section_begin(ui_fmt("ins-rmode-%d", (int)w), "模板", ICON_LAYOUT_TEMPLATE, true)) return;
    static const char *modes[] = { "跟随模板", "自定义", "锁定" };
    static const char *icons[] = { ICON_LINK, ICON_PENCIL, ICON_LOCK };
    static const char *desc[] = {
        "换模板时本区域跟着换外观；你改过的文字和图片会自动放进新模板的对应位置，你自己添加的图层也会保留。",
        "以当前外观为基础自由编辑，之后换模板不会改动本区域。",
        "换模板和编辑都不会改变本区域，防止误改。" };
    int m = UW_CLAMP((int)wl->mode, 0, 2);
    if (ui_segmented(ui_fmt("rmode-%d", (int)w), &m, modes, icons, 3)) { wl->mode = (UwRegionMode)m; g_changed = true; }
    ui_help(ui_fmt("rmode-d-%d", (int)w), ui_fmt("%s：%s\n%s：%s\n%s：%s", modes[0], desc[0], modes[1], desc[1], modes[2], desc[2]));
    if (wl->tpl_name[0]) ui_text(ui_fmt("当前模板：%s", wl->tpl_name), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
    if (uw_vec_len(wl->content)) {
        char list[400] = "";
        for (size_t i = 0, o = 0; i < uw_vec_len(wl->content) && o < 360; i++) {
            const UwRoleContent *c = &wl->content[i];
            o += (size_t)snprintf(list + o, sizeof list - o, "%s%s%s%.24s%s", o ? "、" : "", template_role_label(c->role),
                                  c->text ? "「" : "", c->text ? c->text : "", c->text ? "」" : "");
        }
        ui_paragraph(ui_fmt("rmode-c-%d", (int)w), ui_fmt("换模板时会保留：%s", list), FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
        if (ui_button_sized(ui_fmt("rmode-clr-%d", (int)w), ICON_ERASER, "不再保留（下次换模板用模板自带的文字）", UI_BTN_GHOST, -1, 26)) {
            for (size_t i = 0; i < uw_vec_len(wl->content); i++) uw_free(wl->content[i].text);
            uw_vec_clear(wl->content);
            /* the current texts count as the template's own from now on */
            for (size_t i = 0; i < uw_vec_len(wl->layers); i++) wl->layers[i].tpl_sig = project_layer_content_sig(&wl->layers[i]);
            g_changed = true;
        }
    }
    ui_section_end();
}

/* locked regions: a banner instead of the editing controls */
static bool locked_banner(UwWallId w) {
    if (!editor_region_locked(w)) return false;
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 12, 12), .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8) },
               .backgroundColor = ui_col(ui_alpha(g_theme.warning, 0.12f)), .cornerRadius = UI_RADIUS_ALL(8) }) {
            ui_icon(ICON_LOCK, 13, g_theme.warning);
            ui_paragraph(ui_fmt("lockb-%d", (int)w), ui_fmt("「%s」已锁定：换模板和编辑都不会改变它。", project_wall_name(w)), FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
        }
        if (ui_button_sized(ui_fmt("unlock-%d", (int)w), ICON_LOCK_OPEN, "解锁（改为自定义）", UI_BTN_SECONDARY, -1, 30)) {
            E->proj->walls[w].mode = UW_REGION_CUSTOM;
            g_changed = true;
        }
    }
    return true;
}

static void sub_heading(const char *t) {
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(0, 0, 6, 0) } }) {
        ui_text(t, FONT_SEMIBOLD, UI_FS_SMALL, g_theme.text3);
    }
}

static void text_editor(UwLayer *l, UwWallId w) {
    UwText *t = &l->text;
    if (strcmp(g_text_owner, l->id) != 0) {
        snprintf(g_text_owner, UW_ID_LEN, "%s", l->id);
        snprintf(g_text_buf, sizeof g_text_buf, "%s", t->text ? t->text : "");
    }
    if (editor_ui_take_focus_text()) ui_request_redraw();
    if (ui_text_area("ly-text", g_text_buf, sizeof g_text_buf, "输入文字，回车换行（新段落）", 56, 140, NULL)) {
        uw_free(t->text);
        t->text = uw_strdup(g_text_buf);
        uw_free(l->name);
        char nm[48];
        int n = 0, k = 0;
        while (g_text_buf[k] && g_text_buf[k] != '\n' && n < 40) { nm[n++] = g_text_buf[k++]; }
        while (n > 0 && ((u8)nm[n] & 0xC0) == 0x80) n--;
        nm[n] = 0;
        l->name = uw_strdup(n ? nm : "文字");
        g_changed = true;
    }
    /* font + size */
    const char *fitems[24];
    int nf = (int)UW_ARRAY_COUNT(k_fonts), fi = -1;
    for (int i = 0; i < nf; i++) { fitems[i] = k_fonts[i]; if (t->font && !uw_stricmp(t->font, k_font_names[i])) fi = i; }
    if (fi < 0 && t->font && t->font[0]) { fitems[nf] = ui_fmt("%s", t->font); fi = nf++; }
    if (fi < 0) fi = 0;
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) {
            if (ui_dropdown("ly-font", &fi, fitems, nf) && fi < (int)UW_ARRAY_COUNT(k_font_names)) { uw_free(t->font); t->font = uw_strdup(k_font_names[fi]); g_changed = true; }
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(86)), UI_FIT } } }) {
            CH(ui_drag_float("ly-size", &t->size, 0.5f, 8, 1000, "%.0f px"));
        }
    }
    /* format toolbar: B I U S | left centre right justify */
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(2), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        bool bold = t->weight >= 600;
        if (ui_icon_button_sized("ly-b", ICON_BOLD, "加粗", bold, 28, 15)) { t->weight = bold ? 400 : 700; g_changed = true; }
        if (ui_icon_button_sized("ly-i", ICON_ITALIC, "倾斜", t->italic, 28, 15)) { t->italic = !t->italic; g_changed = true; }
        if (ui_icon_button_sized("ly-u", ICON_UNDERLINE, "下划线", t->underline, 28, 15)) { t->underline = !t->underline; g_changed = true; }
        if (ui_icon_button_sized("ly-s", ICON_STRIKETHROUGH, "删除线", t->strike, 28, 15)) { t->strike = !t->strike; g_changed = true; }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(1)), CLAY_SIZING_FIXED(ui_dp(18)) } }, .backgroundColor = ui_col(g_theme.border) }) {}
        static const char *ai[] = { ICON_ALIGN_LEFT, ICON_ALIGN_CENTER, ICON_ALIGN_RIGHT, ICON_ALIGN_JUSTIFY };
        static const char *at[] = { "左对齐", "居中", "右对齐", "两端对齐（需固定宽度的文本框）" };
        for (int i = 0; i < 4; i++)
            if (ui_icon_button_sized(ui_fmt("ly-al%d", i), ai[i], at[i], t->align == i, 28, 15)) {
                t->align = i;
                if (i == 3 && t->box_mode == 0) { t->box_mode = 1; if (l->w < 100) { f32 bw, bh; layers_box(composer_res(E->comp), l, &bw, &bh); l->w = bw; } }
                g_changed = true;
            }
    }
    static const char *weights[] = { "细体", "常规", "中等", "粗体", "特粗" };
    static const int wv[] = { 300, 400, 500, 700, 900 };
    int wi = 1;
    for (int i = 0; i < 5; i++) if (abs(t->weight - wv[i]) < 60) wi = i;
    ui_prop_begin("字重");
    if (ui_segmented("ly-weight", &wi, weights, NULL, 5)) { t->weight = wv[wi]; g_changed = true; }
    ui_prop_end();
    color("ly-color", "颜色", &t->color);
    row_toggle("ly-grad", "渐变色", &t->gradient, false);
    if (t->gradient) color("ly-color2", "渐变至", &t->color2);

    /* paragraph */
    sub_heading("段落");
    static const char *lhs[] = { "1.0", "1.15", "1.5", "2.0" };
    static const f32 lhv[] = { 1.0f, 1.15f, 1.5f, 2.0f };
    int li = -1;
    for (int i = 0; i < 4; i++) if (fabsf(t->line_height - lhv[i]) < 0.01f) li = i;
    ui_prop_begin("行距");
    if (ui_segmented("ly-lhp", &li, lhs, NULL, 4) && li >= 0) { t->line_height = lhv[li]; g_changed = true; }
    ui_prop_end();
    slider("ly-lh", "行距微调", &t->line_height, 0.6f, 4, 1.25f, "%.2f 倍");
    slider("ly-pb", "段前", &t->para_before, 0, 300, 0, "%.0f px");
    slider("ly-pa", "段后", &t->para_after, 0, 300, 0, "%.0f px");
    static const char *ind[] = { "无", "首行 2 字" };
    int ii = t->indent > 0.01f ? 1 : 0;
    ui_prop_begin("缩进");
    if (ui_segmented("ly-ind", &ii, ind, NULL, 2)) { t->indent = ii ? 2.0f : 0.0f; g_changed = true; }
    ui_prop_end();
    if (t->indent > 0.01f) slider("ly-indv", "首行缩进", &t->indent, 0, 8, 2, "%.1f 字");
    slider("ly-ls", "字间距", &t->letter_spacing, -20, 120, 0, "%.0f px");

    /* text box */
    sub_heading("文本框");
    static const char *boxes[] = { "自动大小", "固定宽度", "固定宽高" };
    int bm = t->box_mode;
    if (ui_segmented("ly-box", &bm, boxes, NULL, 3) && bm != t->box_mode) {
        if (t->box_mode == 0) {
            f32 bw, bh;
            layers_box(composer_res(E->comp), l, &bw, &bh);
            l->w = UW_MAX(bw * l->scale, 60.0f);
            l->h = UW_MAX(bh * l->scale, 40.0f);
            t->size *= l->scale;          /* bake the scale into the font size so the box is in real pixels */
            l->scale = 1.0f;
        }
        t->box_mode = bm;
        g_changed = true;
    }
    if (t->box_mode >= 1) {
        UwRect wr = project_wall_rect(E->proj, w);
        slider("ly-bw", "宽度", &l->w, 20, UW_MAX(wr.w, 200.0f), 800, "%.0f px");
        if (t->box_mode == 2) slider("ly-bh", "高度", &l->h, 10, UW_MAX(wr.h, 200.0f), 300, "%.0f px");
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if (ui_button_sized("ly-bfit", ICON_FRAME, "宽度 = 区域安全宽度", UI_BTN_SECONDARY, -1, 26)) {
                l->w = wr.w - 2.0f * (f32)E->proj->safe_margin;
                l->x = wr.w * 0.5f;
                g_changed = true;
            }
            if (t->box_mode == 2) {
                static const char *vi[] = { ICON_ARROW_UP_TO_LINE, ICON_ALIGN_VERTICAL_JUSTIFY_CENTER, ICON_ARROW_DOWN_TO_LINE };
                static const char *vt[] = { "顶端对齐", "垂直居中", "底端对齐" };
                for (int i = 0; i < 3; i++)
                    if (ui_icon_button_sized(ui_fmt("ly-va%d", i), vi[i], vt[i], t->valign == i, 26, 14)) { t->valign = i; g_changed = true; }
            }
        }
    }
    row_toggle("ly-vert", "竖排", &t->vertical, false);

    /* effects */
    sub_heading("效果");
    if (E->pro) {
        slider("ly-stroke", "描边", &t->stroke, 0, 20, 0, "%.1f px");
        if (t->stroke > 0) color("ly-strokec", "描边色", &t->stroke_color);
        slider("ly-shadow", "阴影 / 发光", &t->shadow, 0, 60, 0, "%.0f px");
        if (t->shadow > 0) {
            color("ly-shadowc", "阴影色", &t->shadow_color);
            slider("ly-sdx", "水平偏移", &t->shadow_dx, -40, 40, 0, "%.0f px");
            slider("ly-sdy", "垂直偏移", &t->shadow_dy, -40, 40, 4, "%.0f px");
        }
    } else {
        bool sh = t->shadow > 0;
        bool before = sh;
        row_toggle("ly-shadow-on", "柔和阴影", &sh, false);
        if (sh != before) { t->shadow = sh ? 16 : 0; t->shadow_color = uw_rgba(0, 0, 0, 0.5f); t->shadow_dy = 5; }
        bool st = t->stroke > 0, sb = st;
        row_toggle("ly-stroke-on", "描边", &st, false);
        if (st != sb) { t->stroke = st ? 4 : 0; t->stroke_color = uw_rgba(0, 0, 0, 0.8f); }
        if (t->stroke > 0) color("ly-strokec", "描边色", &t->stroke_color);
    }
}

/* "存为预设…": asks for a name and keeps this layer's art-text style / animation / effect in the preset library ("我的") */
static char g_sp_name[48];
static SpKind g_sp_kind;
static UwId g_sp_layer;
static int g_sp_wall = -1;

static void do_save_preset(void) {
    const UwLayer *l = g_sp_layer[0] ? project_find_layer(E->proj, g_sp_layer, NULL, NULL) : NULL;
    int idx = -1;
    if (g_sp_kind == SP_STYLE && l && l->type == UW_LAYER_TEXT) {
        LibTextStyle t;
        library_style_from_layer(l, &t);
        snprintf(t.name, sizeof t.name, "%s", g_sp_name);
        idx = library_user_save_style(&t);
    } else if (g_sp_kind == SP_MOTION && l) {
        LibMotion m;
        library_motion_from_layer(l, &m);
        snprintf(m.name, sizeof m.name, "%s", g_sp_name);
        idx = library_user_save_motion(&m);
    } else if (g_sp_kind == SP_EFFECT) {
        LibEffect e;
        memset(&e, 0, sizeof e);
        if (l && l->type == UW_LAYER_EFFECT) {
            e.effect = l->effect; memcpy(e.fx, l->fx, sizeof e.fx); memcpy(e.colors, l->fx_colors, sizeof e.colors); e.blend = l->blend;
        } else if (g_sp_wall >= 0 && E->proj->walls[g_sp_wall].bg.type == UW_BG_EFFECT) {
            const UwWallBg *bg = &E->proj->walls[g_sp_wall].bg;
            e.effect = bg->effect; memcpy(e.fx, bg->fx, sizeof e.fx); memcpy(e.colors, bg->fx_colors, sizeof e.colors); e.blend = UW_BLEND_SCREEN;
        } else { ui_toast(UI_TOAST_ERROR, "没有可保存的动效"); return; }
        snprintf(e.name, sizeof e.name, "%s", g_sp_name);
        idx = library_user_save_effect(&e);
    }
    if (idx >= 0) ui_toast(UI_TOAST_SUCCESS, "已保存到预设库「我的」：%s", g_sp_name);
    else ui_toast(UI_TOAST_ERROR, "保存失败");
}

static void save_preset_button(const char *id, const char *label, SpKind kind, const UwLayer *l, int bg_wall) {
    const char *pop = ui_fmt("%s-pop", id);
    if (ui_button_sized(id, ICON_BOOKMARK_PLUS, label, UI_BTN_GHOST, -1, 28)) {
        g_sp_kind = kind;
        g_sp_wall = bg_wall;
        snprintf(g_sp_layer, UW_ID_LEN, "%s", l ? l->id : "");
        snprintf(g_sp_name, sizeof g_sp_name, "%s", kind == SP_STYLE ? "我的艺术字" : kind == SP_MOTION ? "我的动效" : "我的特效");
        ui_popup_open(pop);
    }
    if (ui_popup_begin(pop, ui_id(id), 270)) {
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(10, 10, 10, 10), .childGap = (uint16_t)ui_dp(8), .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            ui_text("预设名称", FONT_MEDIUM, UI_FS_SMALL, g_theme.text3);
            ui_text_input(ui_fmt("%s-name", id), g_sp_name, sizeof g_sp_name, "给它起个名字");
            if (ui_button_sized(ui_fmt("%s-ok", id), ICON_CHECK, "保存到预设库", UI_BTN_PRIMARY, -1, 30) && g_sp_name[0]) {
                do_save_preset();
                ui_popup_close();
            }
        }
        ui_popup_end();
    }
}

static void anim_editor(UwLayer *l) {
    static const char *ins[] = { "无", "淡入", "上滑", "下滑", "左滑", "右滑", "缩放", "打字机", "模糊" };
    static const char *loops[] = { "无", "漂浮", "呼吸", "明暗脉动", "摇摆", "旋转", "跑马灯", "扫光" };
    int a = (int)l->anim_in, lp = (int)l->loop, o = (int)l->anim_out;
    ui_prop_begin("入场");
    if (ui_dropdown("ly-in", &a, ins, 9)) { l->anim_in = (UwAnimIn)a; g_changed = true; }
    ui_prop_end();
    if (l->anim_in != UW_IN_NONE) slider("ly-ind", "入场时长", &l->in_dur, 0.1f, 6, 0.8f, "%.1f s");
    ui_prop_begin("循环");
    if (ui_dropdown("ly-loop", &lp, loops, 8)) {
        l->loop = (UwAnimLoop)lp;
        if (l->loop == UW_LOOP_MARQUEE && l->type == UW_LAYER_TEXT) {
            UwRect wr = project_wall_rect(E->proj, E->sel_wall);
            l->w = UW_MAX(wr.w - 2.0f * (f32)E->proj->safe_margin, 200.0f);
            l->x = wr.w * 0.5f;
        }
        g_changed = true;
    }
    ui_prop_end();
    if (l->loop != UW_LOOP_NONE) {
        slider("ly-ls2", "速度", &l->loop_speed, 0.05f, 4, 1, "%.2f");
        if (l->loop != UW_LOOP_MARQUEE && l->loop != UW_LOOP_SHINE) slider("ly-la", "幅度", &l->loop_amount, 0, 1, 0.5f, "%.2f");
        if (l->loop == UW_LOOP_MARQUEE) slider("ly-mw", "可视宽度", &l->w, 100, 8000, 1200, "%.0f px");
    }
    if (E->pro) {
        ui_prop_begin("出场");
        if (ui_dropdown("ly-out", &o, ins, 9)) { l->anim_out = (UwAnimIn)o; g_changed = true; }
        ui_prop_end();
        if (l->anim_out != UW_IN_NONE) slider("ly-outd", "出场时长", &l->out_dur, 0.1f, 6, 0.6f, "%.1f s");
    }
}

static void layer_inspector(UwLayer *l, UwWallId w) {
    static const char *tn[] = { "图片图层", "文字图层", "视频图层", "动效图层", "形状图层", "互动组件" };
    static const char *ti[] = { ICON_IMAGE, ICON_TYPE, ICON_FILM, ICON_SPARKLES, ICON_SQUARE, ICON_MOUSE_POINTER_CLICK };
    HEADER(ti[l->type], tn[l->type], project_wall_name(w));
    if (locked_banner(w)) return;
    if (E->proj->walls[w].tpl_name[0]) {   /* the region follows a template: say what happens to this layer */
        const char *what = l->from_template && l->role[0]
                               ? ui_fmt("模板中的「%s」位置%s", template_role_label(l->role), l->type == UW_LAYER_TEXT ? "：换模板时保留你填写的文字" : (l->type == UW_LAYER_IMAGE ? "：换模板时保留你换的图片" : ""))
                               : l->from_template ? "模板装饰：换模板时会被新模板替换" : "你添加的图层：换模板时保留";
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .padding = UI_PAD(14, 14, 8, 0) } }) {
            ui_paragraph(ui_fmt("ly-role-%s", l->id), what, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f);
        }
    }
    if (l->type == UW_LAYER_TEXT && ui_section_begin("ly-sec-text", "文字", ICON_TYPE, true)) {
        text_editor(l, w);
        save_preset_button("sp-style", "存为艺术字样式…", SP_STYLE, l, -1);
        ui_section_end();
    }
    if ((l->type == UW_LAYER_IMAGE || l->type == UW_LAYER_VIDEO) && ui_section_begin("ly-sec-img", l->type == UW_LAYER_VIDEO ? "循环视频" : "图片", l->type == UW_LAYER_VIDEO ? ICON_FILM : ICON_IMAGE, true)) {
        const char *names[64];
        UwId ids[64];
        int n = assets_of(l->type == UW_LAYER_VIDEO ? UW_ASSET_VIDEO : UW_ASSET_IMAGE, names, ids, 64);
        int sel = -1;
        for (int i = 0; i < n; i++) if (!strcmp(ids[i], l->asset)) sel = i;
        ui_prop_begin("素材");
        if (n && ui_dropdown("ly-asset", &sel, names, n)) { snprintf(l->asset, UW_ID_LEN, "%s", ids[sel]); g_changed = true; }
        ui_prop_end();
        static const char *fits[] = { "完整", "铺满", "拉伸" };
        int f = UW_MIN((int)l->fit, 2);
        if (ui_segmented("ly-fit", &f, fits, NULL, 3)) { l->fit = (UwFit)f; g_changed = true; }
        slider("ly-w", "宽度", &l->w, 8, 8000, 400, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 300, "%.0f px");
        ui_section_end();
    }
    if (l->type == UW_LAYER_IMAGE) image_edit_section(l);
    if (l->type == UW_LAYER_SHAPE && ui_section_begin("ly-sec-shape", "形状", ICON_SQUARE, true)) {
        color("ly-shc", "填充", &l->shape_color);
        slider("ly-shr", "圆角", &l->shape_radius, 0, 400, 24, "%.0f px");
        slider("ly-w", "宽度", &l->w, 8, 8000, 400, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 300, "%.0f px");
        ui_section_end();
    }
    if (l->type == UW_LAYER_EFFECT && ui_section_begin("ly-sec-fx", "动效", ICON_SPARKLES, true)) {
        fx_editor("lyfx", &l->effect, l->fx, l->fx_colors, false);
        fx_code_row("lyfx-code", l->fx_code != NULL, -1, l->id);
        slider("ly-w", "宽度", &l->w, 8, 8000, 400, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 300, "%.0f px");
        save_preset_button("sp-fx", "存为特效预设…", SP_EFFECT, l, -1);
        ui_section_end();
    }
    if (l->type == UW_LAYER_SCRIPT && ui_section_begin("ly-sec-script", "互动组件", ICON_MOUSE_POINTER_CLICK, true)) {
        if (editor_script_inspector(l, w)) g_changed = true;
        slider("ly-w", "宽度", &l->w, 8, 16000, 1920, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 1080, "%.0f px");
        ui_section_end();
    }
    if (ui_section_begin("ly-sec-xf", "位置与对齐", ICON_MOVE, true)) {
        ui_prop_begin("位置");
        CH(ui_drag_float("ly-x", &l->x, 1, -20000, 20000, "X %.0f"));
        CH(ui_drag_float("ly-y", &l->y, 1, -20000, 20000, "Y %.0f"));
        ui_prop_end();
        slider("ly-scale", "缩放", &l->scale, 0.05f, 5, 1, "%.2fx");
        slider("ly-rot", "旋转", &l->rotation, -180, 180, 0, "%.0f°");
        slider("ly-op", "不透明度", &l->opacity, 0, 1, 1, "%.2f");
        ui_prop_begin("对齐");
        ui_prop_end();
        align_toolbar(l, w);
        if (E->pro) {
            static const char *blends[] = { "正常", "相加", "滤色", "正片叠底" };
            int b = (int)l->blend;
            ui_prop_begin("混合模式");
            if (ui_dropdown("ly-blend", &b, blends, 4)) { l->blend = (UwBlendMode)b; g_changed = true; }
            ui_prop_end();
        }
        ui_section_end();
    }
    if (ui_section_begin("ly-sec-anim", "动画", ICON_WAND_SPARKLES, true)) {
        anim_editor(l);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            if (ui_button_sized("ly-anim-code", ICON_CODE, l->anim_code ? "编辑动画源码（自定义动画）" : "用代码写动画…", l->anim_code ? UI_BTN_ACCENT_SOFT : UI_BTN_SECONDARY, -1, 28)) fx_code_open_animation(l->id);
            ui_help("ly-anim-code-help", "上面的入场、循环动画不够用时，可以用几行代码写自己的动画：绕圈、弹跳、抖动、按公式运动等。\n"
                                         "代码在内置动画之后运行，只由时间决定，所以拖动时间轴和导出的结果一致。也可以让 AI 助手来写。");
        }
        save_preset_button("sp-motion", "存为动效组合…", SP_MOTION, l, -1);
        ui_section_end();
    }
    if (E->pro && ui_section_begin("ly-sec-keys", "关键帧", ICON_DIAMOND, false)) {
        f64 ls, le;
        project_layer_range(E->proj, l, &ls, &le);
        f64 rel = UW_MAX(0.0, editor_time() - ls);
        static const char *pn[] = { "X 位置", "Y 位置", "缩放", "旋转", "不透明度" };
        f32 *vals[] = { &l->x, &l->y, &l->scale, &l->rotation, &l->opacity };
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(14, 14, 0, 0), .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_badge(ui_fmt("图层开始后 %.2f 秒", rel), g_theme.panel3, g_theme.text2);
            ui_help("kf-hint", "移动播放头到某个时间，调整上面的属性后点 ◆ 记录关键帧。\n两个关键帧之间自动平滑过渡。");
        }
        for (int pi = 0; pi < UW_PROP_COUNT; pi++) {
            int nk = (int)uw_vec_len(l->keys[pi]);
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(70)), UI_FIT } } }) { ui_text(pn[pi], FONT_REGULAR, UI_FS_LABEL, g_theme.text2); }
                ui_text(nk ? ui_fmt("%d 个关键帧", nk) : "—", FONT_REGULAR, UI_FS_SMALL, nk ? g_theme.text : g_theme.text3);
                ui_spacer();
                if (ui_icon_button_sized(ui_fmt("kf-add-%d", pi), ICON_DIAMOND_PLUS, "在当前时间记录关键帧", false, 26, 14)) {
                    UwKey k = { rel, *vals[pi], UW_EASE_IN_OUT };
                    size_t i = 0;
                    while (i < uw_vec_len(l->keys[pi]) && l->keys[pi][i].t < k.t - 0.02) i++;
                    if (i < uw_vec_len(l->keys[pi]) && fabs(l->keys[pi][i].t - k.t) < 0.02) l->keys[pi][i] = k;
                    else uw_vec_insert(l->keys[pi], i, k);
                    g_changed = true;
                }
                if (nk && ui_icon_button_sized(ui_fmt("kf-clr-%d", pi), ICON_X, "清除这个属性的关键帧", false, 26, 14)) { uw_vec_clear(l->keys[pi]); g_changed = true; }
            }
        }
        ui_section_end();
    }
    if (E->pro && ui_section_begin("ly-sec-time", "出现时间", ICON_CLOCK, true)) {
        bool whole = !l->anchor_clip[0] && l->end <= l->start;
        bool before = whole;
        row_toggle("ly-whole", "全程显示", &whole, false);
        if (whole != before) {
            if (whole) { l->start = 0; l->end = 0; l->anchor_clip[0] = 0; }
            else { l->start = editor_time(); l->end = l->start + 10; }
        }
        if (!whole) {
            f32 s = (f32)l->start, e = (f32)l->end;
            ui_prop_begin("开始");
            if (ui_drag_float("ly-ts", &s, 0.05f, 0, 1e6f, "%.2f s")) { l->start = s; g_changed = true; }
            ui_prop_end();
            ui_prop_begin("结束");
            if (ui_drag_float("ly-te", &e, 0.05f, s + 0.1f, 1e6f, "%.2f s")) { l->end = e; g_changed = true; }
            ui_prop_end();
            /* anchor */
            int n = (int)uw_vec_len(E->proj->clips);
            const char *names[65];
            names[0] = "不锚定（全局时间）";
            int cur = 0;
            for (int i = 0; i < n && i < 64; i++) {
                const UwAsset *a = project_find_asset(E->proj, E->proj->clips[i].asset);
                names[i + 1] = ui_fmt("片段 %d · %s", i + 1, a && a->name ? a->name : "");
                if (!strcmp(E->proj->clips[i].id, l->anchor_clip)) cur = i + 1;
            }
            ui_prop_begin("锚定");
            if (ui_dropdown("ly-anchor", &cur, names, UW_MIN(n, 64) + 1)) {
                if (cur == 0) l->anchor_clip[0] = 0;
                else snprintf(l->anchor_clip, UW_ID_LEN, "%s", E->proj->clips[cur - 1].id);
                g_changed = true;
            }
            ui_prop_end();
            hint("锚定到片段后，时间相对该片段开始计算，调整播放列表顺序时会自动跟随。");
        }
        ui_section_end();
    }
    CLAY({ .layout = { .padding = UI_PAD_ALL(14), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
        if (ui_button_sized("ly-dup", ICON_COPY, "复制", UI_BTN_SECONDARY, -1, 30)) { editor_duplicate_layer(l->id); editor_commit(); return; }
        if (ui_button_sized("ly-del", ICON_TRASH_2, "删除", UI_BTN_DANGER, -1, 30)) { editor_delete_layer(l->id); editor_commit(); return; }
    }
}

/* ---- asset ------------------------------------------------------------------------------------------------------ */
static void asset_inspector(UwAsset *a) {
    static const char *tn[] = { "视频素材", "图片素材", "音频素材", "字体", "互动脚本" };
    HEADER(ICON_FOLDER_OPEN, tn[a->type], NULL);
    CLAY({ .layout = { .padding = UI_PAD_ALL(14), .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8) } }) {
        int tw, th;
        ID3D11ShaderResourceView *srv = editor_thumb(a->id, &tw, &th);
        if (srv) ui_image_cover(CLAY_ID("asset-big"), srv, tw, th, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(150)) }, 8);
        ui_text(a->name ? a->name : "", FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
        if (a->type == UW_ASSET_VIDEO) {
            char t[32];
            editor_format_time(a->info.duration, t, sizeof t);
            ui_text(ui_fmt("%d × %d · %.3f fps · %s", a->info.width, a->info.height, a->info.fps, t), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
            ui_text(ui_fmt("视频 %s %s · 音频 %s", a->info.vcodec, a->info.pix_fmt, a->info.has_audio ? a->info.acodec : "无"), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            if (a->info.hdr) ui_badge("HDR", ui_alpha(g_theme.warning, 0.15f), g_theme.warning);
        } else if (a->type == UW_ASSET_IMAGE) {
            ui_text(ui_fmt("%d × %d", a->img_w, a->img_h), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        }
        ui_text(ui_fmt("%.1f MB · %s", a->size / 1048576.0, a->blob ? "已打包进项目" : "外部文件，保存时打包"), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        if (a->type == UW_ASSET_VIDEO) {
            if (ui_button_sized("as-clip", ICON_LIST_VIDEO, "加入中墙播放列表", UI_BTN_PRIMARY, -1, 30)) { editor_add_clip(a->id, -1); editor_commit(); }
            if (ui_button_sized("as-vbl", ICON_WALLPAPER, "设为左墙循环背景", UI_BTN_SECONDARY, -1, 30)) {
                E->proj->walls[UW_WALL_LEFT].bg.type = UW_BG_VIDEO; snprintf(E->proj->walls[UW_WALL_LEFT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
            }
            if (ui_button_sized("as-vbr", ICON_WALLPAPER, "设为右墙循环背景", UI_BTN_SECONDARY, -1, 30)) {
                E->proj->walls[UW_WALL_RIGHT].bg.type = UW_BG_VIDEO; snprintf(E->proj->walls[UW_WALL_RIGHT].bg.asset, UW_ID_LEN, "%s", a->id); editor_changed(false); editor_commit();
            }
        }
        if (a->type == UW_ASSET_IMAGE) {
            if (ui_button_sized("as-ll", ICON_IMAGE, "添加到左墙", UI_BTN_ACCENT_SOFT, -1, 30)) { editor_add_layer(UW_WALL_LEFT, UW_LAYER_IMAGE, a->id, NULL); editor_commit(); }
            if (ui_button_sized("as-lr", ICON_IMAGE, "添加到右墙", UI_BTN_SECONDARY, -1, 30)) { editor_add_layer(UW_WALL_RIGHT, UW_LAYER_IMAGE, a->id, NULL); editor_commit(); }
        }
        if (ui_button_sized("as-del", ICON_TRASH_2, "删除素材", UI_BTN_DANGER, -1, 30)) { editor_delete_asset(a->id); editor_commit(); }
    }
}

/* ---- the blur extension beside a clip's picture ------------------------------------------------------------ */
#include "plugin_lib.h"
#include "../compose/plugins.h"
static void fill_area_inspector(UwClip *c, int idx) {
    UwProject *p = E->proj;
    HEADER(ICON_WAND_SPARKLES, "模糊扩展", ui_fmt("第 %d 段视频两边", idx + 1));
    CLAY({ .layout = { .padding = UI_PAD(14, 14, 8, 4), .sizing = { UI_GROW_X, UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(6) } }) {
        ui_paragraph("fa-intro", "视频画面没有填满画面框时，两边空出来的部分用视频本身的模糊画面填充。这里调它的样子，以及它和中墙两侧区域之间的分界怎样过渡。",
                     FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
        if (ui_button_sized("fa-clip", ICON_FILM, "选中这段视频", UI_BTN_GHOST, -1, 26)) editor_select(SEL_CLIP, UW_WALL_CENTER, c->id);
    }
    if (ui_section_begin("fa-look", "填充效果", ICON_WAND_SPARKLES, true)) {
        row_toggle("fa-fo", "这一段单独设置（不跟随项目默认）", &c->fill_override, false);
        if (c->fill_override) fill_editor("fa", &c->fill);
        else {
            hint("下面改的是项目默认的填充，所有没有单独设置的片段都会跟着变。");
            fill_editor("fa-def", &p->fill);
        }
        ui_section_end();
    }
    if (ui_section_begin("fa-edge", "与两侧区域的边界", ICON_BLEND, true)) {
        UwPlugin *pl = editor_plugin_of_kind("border_blend");
        if (!pl) {
            hint("现在模糊扩展和两侧区域之间是一条硬边。「边界融合」插件让分界处柔和过渡（模糊、渐变或光带），作用于整张画面，所有片段都有效。");
            if (ui_button_sized("fa-blend-on", ICON_BLEND, "开启边界融合", UI_BTN_ACCENT_SOFT, -1, 30)) {
                UwPlugin b;
                if (plugins_builtin_find("border_blend", &b)) { editor_commit(); editor_plugin_add(&b); editor_commit(); }
            }
        } else {
            bool en = pl->enabled;
            row_toggle("fa-blend-en", "边界融合", &en, false);
            if (en != pl->enabled) { pl->enabled = en; editor_changed(false); }
            if (pl->enabled) plugin_params_ui(pl, "fa");
            hint("这些设置属于「边界融合」插件，对整个项目生效；在左侧「插件」页可以查看源码、调整顺序或让 AI 修改。");
        }
        ui_section_end();
    }
}

static void inspector_dispatch(void) {
    UwWallId w;
    int ci;
    UwLayer *l = editor_sel_layer(&w);
    UwClip *c = editor_sel_clip(&ci);
    UwTrackClip *tc = editor_sel_tclip();
    UwAsset *a = editor_sel_asset();
    int fi = -1;
    UwClip *fc = E->sel == SEL_FILL ? project_find_clip(E->proj, E->sel_id, &fi) : NULL;
    if (l) layer_inspector(l, w);
    else if (fc) fill_area_inspector(fc, fi);
    else if (c) clip_inspector(c, ci);
    else if (tc) tclip_inspector(tc);
    else if (a) asset_inspector(a);
    else if (E->sel == SEL_WALL) wall_inspector(E->sel_wall);
    else canvas_inspector();
}

void editor_inspector(void) {
    g_changed = g_media = false;
    /* fixed: title bar of the selected object */
    g_header_pass = true;
    inspector_dispatch();
    g_header_pass = false;
    /* scrolls: the property sections (one scroll position per selection kind) */
    editor_shot_scroll(CLAY_IDI("inspector", (int)E->sel));
    /* vertical only: a horizontally clipping container stretches every GROW child to the widest child's natural
       (unwrapped) width, which pushed all rows past the panel edge on narrow windows */
    CLAY({ .id = CLAY_IDI("inspector", (int)E->sel), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        inspector_dispatch();
    }
    ui_scrollbar(CLAY_IDI("inspector", (int)E->sel));
    if (g_changed) editor_changed(g_media);
}

/* AI panel placeholder until the AI module is linked in (milestone M8). */
#ifndef UW_HAS_AI
void editor_ai_panel(f32 width_dp) {
    UW_UNUSED(width_dp);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 10, 0, 0), .childGap = (uint16_t)ui_dp(8),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        ui_icon(ICON_BOT, 15, g_theme.accent);
        ui_text("AI 助手", FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
        ui_spacer();
        if (ui_icon_button("ai-close", ICON_X, "关闭 (Ctrl+J)", false)) E->ai_open = false;
    }
    CLAY({ .layout = { .padding = UI_PAD_ALL(16), .sizing = { UI_GROW_X, UI_FIT } } }) {
        ui_paragraph("ai-wip", "AI 助手模块正在开发中。", FONT_REGULAR, UI_FS_BODY, g_theme.text2, 1.4f);
    }
}
#endif
