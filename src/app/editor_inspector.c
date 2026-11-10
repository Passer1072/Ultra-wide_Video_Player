/* Contextual property inspector. Basic mode shows the essentials; pro mode adds advanced groups. */
#include "editor_ui.h"
#include "../platform/dialogs.h"
#include "../project/venue.h"
#include "settings.h"
#include "library.h"

bool editor_ui_take_focus_text(void);

static bool g_changed, g_media;
static int assets_of(UwAssetType t, const char **names, UwId *ids, int max);
#define CH(expr) do { if (expr) g_changed = true; } while (0)
#define CHM(expr) do { if (expr) { g_changed = true; g_media = true; } } while (0)

static void header(const char *icon, const char *title, const char *sub) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(44)) }, .padding = UI_PAD(14, 12, 0, 0), .childGap = (uint16_t)ui_dp(8),
                       .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .border = { ui_col(g_theme.border), { 0, 0, 0, 1, 0 } } }) {
        ui_icon(icon, 15, g_theme.accent);
        ui_text(title, FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
        ui_spacer();
        if (sub) ui_text(sub, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    }
}

static void hint(const char *text) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8) },
           .backgroundColor = ui_col(g_theme.accent_soft), .cornerRadius = UI_RADIUS_ALL(8) }) {
        ui_icon(ICON_INFO, 13, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
        ui_paragraph(ui_fmt("hint-%u", uw_hash_str(text)), text, FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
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
    header(ICON_MONITOR, "画布与项目", NULL);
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
        ui_section_end();
    }
    if (ui_section_begin("ins-split", "墙面分割", ICON_PANELS_TOP_LEFT, true)) {
        f32 a = (f32)p->split[0], b = (f32)p->split[1];
        ui_prop_begin("左墙宽度");
        if (ui_drag_float("ins-split-a", &a, 4, 0, (f32)p->split[1], "%.0f px")) editor_set_split((int)a, p->split[1]);
        ui_prop_end();
        f32 rw = (f32)(p->canvas_w - p->split[1]);
        ui_prop_begin("右墙宽度");
        if (ui_drag_float("ins-split-b", &rw, 4, 0, (f32)(p->canvas_w - p->split[0]), "%.0f px")) editor_set_split(p->split[0], p->canvas_w - (int)rw);
        ui_prop_end();
        UW_UNUSED(b);
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            if (ui_button_sized("sp-121", NULL, "1:2:1", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 4, p->canvas_w * 3 / 4); editor_commit(); }
            if (ui_button_sized("sp-111", NULL, "三等分", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 3, p->canvas_w * 2 / 3); editor_commit(); }
            if (ui_button_sized("sp-131", NULL, "1:3:1", UI_BTN_SECONDARY, -1, 26)) { editor_set_split(p->canvas_w / 5, p->canvas_w * 4 / 5); editor_commit(); }
        }
        hint("也可以直接在全景画布上拖动蓝色分割线；全屏播放时按 C 键可在真实墙面上校准。");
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

static void fx_editor(const char *pfx, UwEffect *fx, f32 *params, UwColor *cols, bool allow_ambient) {
    static const char *names[] = { "流动渐变", "粒子光斑", "光带扫光", "极光", "点阵波动", "氛围光" };
    int e = (int)*fx;
    ui_prop_begin("动效");
    if (ui_dropdown(ui_fmt("%s-fx", pfx), &e, names, allow_ambient ? 6 : 5)) { *fx = (UwEffect)e; g_changed = true; }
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

static void bar_width_editor(void) {
    UwProject *p = E->proj;
    bool aut = p->bar_width <= 0, was = aut;
    row_toggle("bar-auto", "宽度自动（16:9 视频两侧）", &aut, false);
    if (aut != was) p->bar_width = aut ? 0 : (int)project_bar_width(p);
    if (!aut) {
        UwRect C = project_wall_rect(p, UW_WALL_CENTER);
        f32 v = (f32)p->bar_width, old = v;
        slider("bar-w", "区域宽度", &v, 16, UW_MAX(C.w * 0.5f - 16, 32), project_bar_width(p), "%.0f px");
        if (v != old) p->bar_width = UW_MAX((int)v, 1);
    }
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
    header(bar ? ICON_COLUMNS_3 : ICON_PANELS_TOP_LEFT, project_wall_name(w), ui_fmt("%d × %d px", (int)wr.w, (int)wr.h));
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
            static const char *modes[] = { "视频模糊延伸", "自定义内容" };
            static const char *micons[] = { ICON_WAND_SPARKLES, ICON_PALETTE };
            int m = bg->type == UW_BG_VIDEO_BLUR ? 0 : 1;
            if (ui_segmented(ui_fmt("zmode-%d", w), &m, modes, micons, 2)) set_zone_mode(bg, m == 0);
            if (bg->type == UW_BG_VIDEO_BLUR) {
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
    if (bg->type != UW_BG_VIDEO_BLUR && ui_section_begin(ui_fmt("ins-bg-%d", w), w == UW_WALL_CENTER ? "无视频时的背景" : bar ? "区域背景" : "墙面背景", ICON_WALLPAPER, true)) {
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
            if (ui_button_sized(ui_fmt("tpl-q-%d", i), ICON_LAYOUT_TEMPLATE, lib->templates[i].name, UI_BTN_SECONDARY, -1, 30)) {
                char err[256];
                if (library_apply_template(lib->templates[i].path, err, sizeof err)) ui_toast(UI_TOAST_SUCCESS, "已套用模板「%s」，可按 Ctrl+Z 撤销", lib->templates[i].name);
                else ui_toast(UI_TOAST_ERROR, "套用失败：%s", err);
            }
        }
        if (ui_button_sized("tpl-gallery", ICON_LAYOUT_GRID, ui_fmt("打开模板库（%d 套）…", lib->ntemplates), UI_BTN_ACCENT_SOFT, -1, 32)) library_open_gallery();
        hint("模板按当前场地尺寸自动适配，套用后可随时撤销 (Ctrl+Z)。也可以把自己的设计保存为模板。");
        ui_section_end();
    }
}

/* ---- clip ---------------------------------------------------------------------------------------------------- */
static void clip_inspector(UwClip *c, int idx) {
    UwProject *p = E->proj;
    const UwAsset *a = project_find_asset(p, c->asset);
    char t[32];
    editor_format_time(project_clip_duration(p, c), t, sizeof t);
    header(ICON_FILM, ui_fmt("片段 %d", idx + 1), t);
    CLAY({ .layout = { .padding = UI_PAD(14, 14, 12, 4), .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(10), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        int tw, th;
        ID3D11ShaderResourceView *srv = editor_thumb(c->asset, &tw, &th);
        if (srv) ui_image_cover(CLAY_ID("clip-thumb"), srv, tw, th, (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(96)), CLAY_SIZING_FIXED(ui_dp(54)) }, 6);
        CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(4), .sizing = { UI_GROW_X, UI_FIT } }, .clip = { .horizontal = true } }) {
            ui_text(a && a->name ? a->name : "缺失的素材", FONT_MEDIUM, UI_FS_BODY, g_theme.text);
            if (a) ui_text(ui_fmt("%d×%d · %.2f fps · %s", a->info.width, a->info.height, a->info.fps, a->info.vcodec), FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
    }
    if (ui_section_begin("cl-fit", "中墙画面", ICON_RECTANGLE_HORIZONTAL, true)) {
        static const char *fits[] = { "完整显示", "铺满裁切", "拉伸", "自定义" };
        int f = (int)c->fit;
        if (ui_segmented("cl-fit-seg", &f, fits, NULL, 4)) { c->fit = (UwFit)f; g_changed = true; }
        if (c->fit == UW_FIT_CUSTOM) {
            slider("cl-scale", "缩放", &c->scale, 0.2f, 4, 1, "%.2fx");
            slider("cl-ox", "水平偏移", &c->offset_x, -1, 1, 0, "%.3f");
            slider("cl-oy", "垂直偏移", &c->offset_y, -1, 1, 0, "%.3f");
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
        static const char *trs[] = { "硬切", "交叉淡化", "黑场过渡" };
        int tr = (int)c->transition;
        ui_prop_begin("转场");
        if (ui_dropdown("cl-tr", &tr, trs, 3)) { c->transition = (UwTransition)tr; g_changed = true; g_media = true; }
        ui_prop_end();
        if (c->transition != UW_TR_CUT) {
            f32 d = (f32)c->transition_dur;
            ui_prop_begin("转场时长");
            if (ui_slider("cl-trd", &d, 0.1f, 5, 1, "%.1f s")) { c->transition_dur = d; g_changed = true; g_media = true; }
            ui_prop_end();
        }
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
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(2), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        for (int i = 0; i < 6; i++) {
            if (i == 3) CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(1)), CLAY_SIZING_FIXED(ui_dp(18)) } }, .backgroundColor = ui_col(g_theme.border) }) {}
            if (ui_icon_button_sized(ui_fmt("al-%d", i), icons[i], tips[i], false, 28, 15)) align_layer(l, w, i);
        }
        ui_spacer();
        static const char *refs[] = { "墙面", "安全区" };
        int rr = g_align_safe ? 1 : 0;
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(96)), UI_FIT } } }) {
            if (ui_segmented("al-ref", &rr, refs, NULL, 2)) g_align_safe = rr == 1;
        }
    }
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
    static const char *tn[] = { "图片图层", "文字图层", "视频图层", "动效图层", "形状图层" };
    static const char *ti[] = { ICON_IMAGE, ICON_TYPE, ICON_FILM, ICON_SPARKLES, ICON_SQUARE };
    header(ti[l->type], tn[l->type], project_wall_name(w));
    if (l->type == UW_LAYER_TEXT && ui_section_begin("ly-sec-text", "文字", ICON_TYPE, true)) {
        text_editor(l, w);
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
    if (l->type == UW_LAYER_SHAPE && ui_section_begin("ly-sec-shape", "形状", ICON_SQUARE, true)) {
        color("ly-shc", "填充", &l->shape_color);
        slider("ly-shr", "圆角", &l->shape_radius, 0, 400, 24, "%.0f px");
        slider("ly-w", "宽度", &l->w, 8, 8000, 400, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 300, "%.0f px");
        ui_section_end();
    }
    if (l->type == UW_LAYER_EFFECT && ui_section_begin("ly-sec-fx", "动效", ICON_SPARKLES, true)) {
        fx_editor("lyfx", &l->effect, l->fx, l->fx_colors, false);
        slider("ly-w", "宽度", &l->w, 8, 8000, 400, "%.0f px");
        slider("ly-h", "高度", &l->h, 8, 4000, 300, "%.0f px");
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
        ui_section_end();
    }
    if (E->pro && ui_section_begin("ly-sec-keys", "关键帧", ICON_DIAMOND, false)) {
        f64 ls, le;
        project_layer_range(E->proj, l, &ls, &le);
        f64 rel = UW_MAX(0.0, editor_time() - ls);
        static const char *pn[] = { "X 位置", "Y 位置", "缩放", "旋转", "不透明度" };
        f32 *vals[] = { &l->x, &l->y, &l->scale, &l->rotation, &l->opacity };
        ui_paragraph("kf-hint", ui_fmt("移动播放头到某个时间，调整上面的属性后点 ◆ 记录关键帧（当前为图层开始后 %.2f 秒）。两个关键帧之间自动平滑过渡。", rel),
                     FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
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
    static const char *tn[] = { "视频素材", "图片素材", "音频素材", "字体" };
    header(ICON_FOLDER_OPEN, tn[a->type], NULL);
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

void editor_inspector(void) {
    g_changed = g_media = false;
    CLAY({ .id = CLAY_ID("inspector"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .layoutDirection = CLAY_TOP_TO_BOTTOM },
           .clip = { .horizontal = true, .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
        UwWallId w;
        int ci;
        UwLayer *l = editor_sel_layer(&w);
        UwClip *c = editor_sel_clip(&ci);
        UwAsset *a = editor_sel_asset();
        if (l) layer_inspector(l, w);
        else if (c) clip_inspector(c, ci);
        else if (a) asset_inspector(a);
        else if (E->sel == SEL_WALL) wall_inspector(E->sel_wall);
        else canvas_inspector();
    }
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
